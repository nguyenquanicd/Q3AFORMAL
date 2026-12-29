#include "event_mask_source.hpp"
#include "state_transition.hpp"
#include "sequence_monitor.hpp"
#include "../frontend/packed_select.hpp"

#include <algorithm>
#include <set>
#include <tuple>

namespace q3a::lowering {
namespace {

const TypedExpression* first_clock_read(const TypedExpression& expression,
                                       const std::set<std::string>& clocks) {
    if (expression.kind == "signal" && clocks.count(expression.value)) return &expression;
    if (is_event_sequence_method(expression)) return first_clock_read(expression.operands[0], clocks);
    if (expression.kind == "event_handoff" || expression.kind == "event_handoff_stage") {
        if (const auto* read = first_clock_read(expression.operands[0], clocks)) return read;
        if (expression.kind == "event_handoff") {
            for (auto i = std::size_t{2}; i < expression.operands.size(); ++i)
                if (const auto* read = first_clock_read(expression.operands[i], clocks)) return read;
        }
        return nullptr;
    }
    for (const auto& operand : expression.operands) {
        if (const auto* read = first_clock_read(operand, clocks)) return read;
    }
    return nullptr;
}

const TypedExpression* first_clock_read(const TIRModule& model,
                                       const std::set<std::string>& clocks) {
    for (const auto* equations : {&model.combinational_equations, &model.next_state_equations}) {
        for (const auto& equation : *equations) {
            if (const auto* read = first_clock_read(equation.expression, clocks)) return read;
        }
    }
    for (const auto& property : model.properties) {
        if (property.disable_iff) {
            if (const auto* read = first_clock_read(*property.disable_iff, clocks)) return read;
        }
        for (const auto* sequence : {&property.antecedent,
                                     property.consequent ? &*property.consequent : nullptr}) {
            if (!sequence) continue;
            for (const auto& term : sequence->terms) {
                if (const auto* read = first_clock_read(term.predicate, clocks)) return read;
            }
            for (const auto& transition : sequence->automaton.transitions) {
                if (const auto* read = first_clock_read(transition.predicate, clocks)) return read;
            }
        }
    }
    return nullptr;
}

struct RegisteredReset {
    TypedExpression expression;
    std::string source;
    bool has_input = false;
};

struct ResetSources {
    std::map<std::string, std::string> aliases;
    std::map<std::string, RegisteredReset> registered;
};

struct WireSlice {
    std::string signal;
    std::uint64_t offset;
};

// Recognize unchanged wiring even when generate lowering assembles the public
// vector from separately owned storage slices.
template <typename Definition>
std::optional<WireSlice> wire_slice(const TypedExpression& value, std::uint64_t offset,
    std::uint64_t width, const Definition& definition, std::set<std::string>& visiting) {
    if (offset >= value.width || width > value.width - offset) return std::nullopt;
    if (value.kind == "signal") {
        const auto* driver = definition(value.value);
        if (!driver) return WireSlice{value.value, offset};
        if (driver->width != value.width || !visiting.insert(value.value).second) return std::nullopt;
        auto slice = wire_slice(*driver, offset, width, definition, visiting);
        visiting.erase(value.value);
        return slice;
    }
    if (value.kind == "assignment_resize" && value.width == value.operands.front().width)
        return wire_slice(value.operands.front(), offset, width, definition, visiting);
    if (value.kind == "select" && value.operands[1].kind == "constant")
        return wire_slice(value.operands.front(), offset + std::stoull(value.operands[1].value),
            width, definition, visiting);
    if (value.kind != "concatenation") return std::nullopt;
    std::uint64_t position = 0;
    std::optional<WireSlice> origin;
    for (auto it = value.operands.rbegin(); it != value.operands.rend(); ++it) {
        const auto start = std::max(position, offset);
        const auto end = std::min(position + it->width, offset + width);
        if (end > start) {
            auto part = wire_slice(*it, start - position, end - start, definition, visiting);
            if (!part) return std::nullopt;
            if (!origin) origin = std::move(part);
            else if (part->signal != origin->signal || part->offset != origin->offset + start - offset)
                return std::nullopt;
        }
        position += it->width;
        if (position >= offset + width) break;
    }
    return origin;
}

ResetSources resolve_reset_aliases(EventMaskModel& model, const std::set<std::string>& clocks,
    const std::map<std::string, TIRSignal>& signals, bool allow_registered) {
    std::map<std::string, const TypedExpression*> definitions;
    for (const auto& equation : model.transition.combinational_equations) {
        definitions.emplace(equation.target, &equation.expression);
    }
    const auto driver = [&](const std::string& name) -> const TypedExpression* {
        const auto it = definitions.find(name);
        return it == definitions.end() ? nullptr : it->second;
    };
    ResetSources sources;
    const auto unwrap = [](const TypedExpression* value) {
        while (value->kind == "assignment_resize" && value->width == value->operands.front().width)
            value = &value->operands.front();
        return value;
    };
    const auto is_register = [&](const std::string& name) {
        const auto domain = model.state_domains.find(name);
        return domain != model.state_domains.end() && domain->second != kGlobalEventStep &&
            signals.at(name).role == "state";
    };
    std::map<std::string, bool> reset_inputs;
    const auto boolean_operator = [](const TypedExpression& value) {
        return value.kind == "assignment_resize" || value.kind == "conditional" ||
            (value.kind == "unary" && (value.value == "!" || value.value == "~")) ||
            (value.kind == "binary" && (value.value == "&" || value.value == "&&" ||
                value.value == "|" || value.value == "||" || value.value == "^" ||
                value.value == "~^" || value.value == "^~"));
    };
    const auto input_boolean = [&](const auto& self, const TypedExpression& value) -> bool {
        if (value.width != 1) return false;
        if (value.kind == "signal") {
            if (clocks.count(value.value) || model.state_domains.count(value.value)) return false;
            if (signals.at(value.value).role == "input") return true;
            const auto [entry, inserted] = reset_inputs.try_emplace(value.value, false);
            if (inserted) {
                const auto* expression = driver(value.value);
                entry->second = expression && self(self, *expression);
            }
            return entry->second;
        }
        if (value.kind == "constant" || value.kind == "literal") return true;
        return boolean_operator(value) && std::all_of(value.operands.begin(), value.operands.end(),
            [&](const auto& operand) { return self(self, operand); });
    };
    const auto normalize = [&](const auto& self, const TypedExpression& value,
                               RegisteredReset& reset, std::set<std::string>& visiting)
        -> std::optional<TypedExpression> {
        if (value.width != 1) return std::nullopt;
        if (value.kind == "constant" || value.kind == "literal") return value;
        if (value.kind == "signal" || value.kind == "select") {
            std::set<std::string> aliases;
            const auto bit = wire_slice(value, 0, 1, driver, aliases);
            if (bit && !clocks.count(bit->signal)) {
                const auto& signal = signals.at(bit->signal);
                if (signal.role == "input") {
                    reset.has_input = true;
                } else if (is_register(signal.name)) {
                    if (!reset.source.empty() && reset.source != signal.name) return std::nullopt;
                    reset.source = signal.name;
                } else if (value.kind == "signal" && visiting.insert(value.value).second) {
                    const auto* expression = driver(value.value);
                    auto result = expression ? self(self, *expression, reset, visiting) : std::nullopt;
                    visiting.erase(value.value);
                    return result;
                } else {
                    return std::nullopt;
                }
                TypedExpression leaf{"signal", signal.name, signal.width, signal.is_signed, value.location, {}};
                if (signal.width == 1) return leaf;
                return TypedExpression{"select", "bit", 1, false, value.location,
                    {std::move(leaf), {"constant", std::to_string(bit->offset), 32, false, value.location, {}}}};
            }
            if (value.kind != "signal" || clocks.count(value.value) || !visiting.insert(value.value).second)
                return std::nullopt;
            const auto* expression = driver(value.value);
            auto result = expression ? self(self, *expression, reset, visiting) : std::nullopt;
            visiting.erase(value.value);
            return result;
        }
        if (!boolean_operator(value)) return std::nullopt;
        auto result = value;
        for (auto& operand : result.operands) {
            auto normalized = self(self, operand, reset, visiting);
            if (!normalized) return std::nullopt;
            operand = std::move(*normalized);
        }
        return result;
    };
    const auto resolve = [&](frontend::AsyncResetSyntax& reset) {
        std::set<std::string> visited;
        auto name = reset.signal;
        while (!sources.aliases.count(name)) {
            const auto& signal = signals.at(name);
            if (signal.width != 1 || clocks.count(name) || !visited.insert(name).second) {
                throw LoweringError(signal.location, "asynchronous reset requires a distinct one-bit non-clock source",
                    frontend::InputDiagnosticKind::Unsupported);
            }
            if (signal.role == "input") break;
            if (allow_registered && is_register(name)) {
                sources.registered.emplace(name, RegisteredReset{
                    {"signal", name, 1, signal.is_signed, signal.location, {}}, name});
                break;
            }
            const auto definition = definitions.find(name);
            const auto* value = definition == definitions.end() ? nullptr : unwrap(definition->second);
            if (value && value->width == 1 && value->kind == "signal" && signals.count(value->value)) {
                name = value->value;
                continue;
            }
            if (allow_registered && value) {
                if (input_boolean(input_boolean, *value)) break;
                RegisteredReset registered;
                std::set<std::string> visiting{name};
                if (auto normalized = normalize(normalize, *value, registered, visiting)) {
                    if (!registered.source.empty()) {
                        registered.expression = std::move(*normalized);
                        sources.registered.emplace(name, std::move(registered));
                    }
                    break;
                }
            }
            throw LoweringError(signal.location,
                "asynchronous reset requires a one-bit non-clock alias or a Boolean expression "
                "over input bits and bits of at most one clocked register: " + name,
                frontend::InputDiagnosticKind::Unsupported);
        }
        if (sources.aliases.count(name)) name = sources.aliases.at(name);
        for (const auto& alias : visited) sources.aliases.emplace(alias, name);
        reset.signal = name;
    };
    for (auto& [target, controls] : model.async_resets) {
        (void)target;
        for (auto& control : controls) resolve(control);
    }
    return sources;
}

// Evaluate only the reset branch. A generated reset is a second event after
// the clock updates. Inputs still have their current values, but a held slice
// retains the target's value after its first update.
template <typename Definition>
TypedExpression registered_reset_image(const TypedExpression& source, const ResetSources& sources,
    const frontend::AsyncResetSyntax& reset, const std::map<std::string, TIRSignal>& signals,
    const TIRSignal& target, const std::string& updated_target, const Definition& definition,
    bool& uses_updated_target) {
    const auto reset_level = [&](const auto& self, const TypedExpression& expression) -> std::optional<bool> {
        if (expression.width != 1) return std::nullopt;
        if (expression.kind == "signal") {
            const auto alias = sources.aliases.find(expression.value);
            if (alias != sources.aliases.end() && alias->second == reset.signal) return reset.active_high;
        }
        if (expression.kind == "assignment_resize") return self(self, expression.operands.front());
        if (expression.kind == "unary" && (expression.value == "!" || expression.value == "~")) {
            const auto operand = self(self, expression.operands.front());
            if (operand) return !*operand;
        }
        return std::nullopt;
    };
    const auto image = [&](const auto& self, const TypedExpression& expression) -> TypedExpression {
        if (expression.kind == "conditional") {
            if (const auto level = reset_level(reset_level, expression.operands.front())) {
                auto selected = self(self, expression.operands[*level ? 1 : 2]);
                if (selected.width != expression.width || selected.is_signed != expression.is_signed)
                    return {"assignment_resize", "", expression.width, expression.is_signed,
                        expression.location, {std::move(selected)}};
                return selected;
            }
        }
        if (const auto level = reset_level(reset_level, expression))
            return {"constant", *level ? "1" : "0", 1, expression.is_signed, expression.location, {}};
        if (expression.kind == "signal" || expression.kind == "select") {
            std::set<std::string> visiting;
            const auto part = wire_slice(expression, 0, expression.width, definition, visiting);
            if (part && part->signal == target.name) {
                uses_updated_target = true;
                TypedExpression held{"signal", updated_target, target.width, target.is_signed, expression.location, {}};
                if (part->offset || expression.width != target.width)
                    return {"select", expression.width == 1 ? "bit" : "part", expression.width,
                        expression.is_signed, expression.location,
                        {std::move(held), {"constant", std::to_string(part->offset), 32, false, expression.location, {}}}};
                if (expression.is_signed != target.is_signed)
                    return {"assignment_resize", "", target.width, expression.is_signed, expression.location, {std::move(held)}};
                return held;
            }
            if (expression.kind == "signal" && signals.at(expression.value).role != "input")
                throw LoweringError(expression.location,
                    "registered asynchronous reset of " + target.name + " reads changing RTL data: " + expression.value,
                    frontend::InputDiagnosticKind::Unsupported);
        }
        TypedExpression result{expression.kind, expression.value, expression.width, expression.is_signed,
            expression.location, {}};
        result.operands.reserve(expression.operands.size());
        for (const auto& operand : expression.operands) result.operands.push_back(self(self, operand));
        return result;
    };
    return image(image, source);
}

// Resolve identity aliases without erasing the one-bit clock image.
const TypedExpression& clock_expression(const TypedExpression& source,
    const std::map<std::string, const TypedExpression*>& definitions) {
    auto* value = &source;
    std::set<const TypedExpression*> visited;
    while (visited.insert(value).second) {
        if (value->kind == "assignment_resize" && value->width == 1 && value->operands.front().width == 1) {
            value = &value->operands.front();
        } else if (value->kind == "signal" && definitions.count(value->value)) {
            value = definitions.at(value->value);
        } else {
            return *value;
        }
    }
    return *value;
}

// Aliases must share the parent's history even in the unconstrained first
// frame. A one-bit inversion swaps the two edge polarities.
std::map<std::string, std::string> canonicalize_clock_edges(EventMaskModel& model) {
    auto& transition = model.transition;
    std::map<std::string, const TypedExpression*> definitions;
    for (const auto& equation : transition.combinational_equations)
        if (equation.target_width == 1) definitions.emplace(equation.target, &equation.expression);
    using Edge = std::pair<std::string, bool>;
    std::map<std::string, Edge> resolved;
    const auto resolve = [&](const auto& self, const std::string& name) -> const Edge& {
        const auto [entry, inserted] = resolved.try_emplace(name, name, false);
        if (!inserted) return entry->second;
        const auto definition = definitions.find(name);
        if (definition == definitions.end()) return entry->second;
        const auto* expression = definition->second;
        bool inverted = false;
        for (;;) {
            if (expression->width != 1) return entry->second;
            if (expression->kind == "signal") {
                const auto& [clock, falling] = self(self, expression->value);
                entry->second = {clock, inverted != falling};
                return entry->second;
            }
            if (expression->kind == "unary" && (expression->value == "~" || expression->value == "!")) {
                inverted = !inverted;
            } else if (expression->kind != "assignment_resize") {
                return entry->second;
            }
            expression = &expression->operands.front();
        }
    };
    std::vector<std::string> clocks;
    for (const auto& domain : transition.clocks) {
        const auto& root = resolve(resolve, domain).first;
        if (std::find(clocks.begin(), clocks.end(), root) == clocks.end()) clocks.push_back(root);
    }
    for (auto& [target, domain] : model.state_domains) {
        if (domain == kGlobalEventStep) continue;
        const auto& [root, inverted] = resolve(resolve, domain);
        if (inverted && !model.falling_edge_states.erase(target)) model.falling_edge_states.insert(target);
        domain = root;
    }
    const auto rewrite_destination = [&](const auto& self, TypedExpression& expression) -> void {
        if ((expression.kind == "event_handoff" || expression.kind == "event_handoff_stage" ||
             is_event_sequence_method(expression)) && expression.operands.size() > 1) {
            auto& clock = expression.operands[1];
            const auto& [destination, flipped] = resolve(resolve, clock.value);
            const bool falling = (expression.value == "negedge") != flipped;
            expression.value = falling ? "negedge" : "posedge";
            clock.value = destination;
        }
        for (auto& operand : expression.operands) self(self, operand);
    };
    const auto rewrite = [&](TIRSequence& sequence) {
        for (auto& term : sequence.terms) rewrite_destination(rewrite_destination, term.predicate);
        for (auto& transition : sequence.automaton.transitions)
            rewrite_destination(rewrite_destination, transition.predicate);
    };
    for (auto& equation : transition.next_state_equations)
        rewrite_destination(rewrite_destination, equation.expression);
    for (auto& property : transition.properties) {
        const auto& [root, inverted] = resolve(resolve, property.clock);
        property.clock = root;
        property.falling_edge = property.falling_edge != inverted;
        rewrite(property.antecedent);
        if (property.consequent) rewrite(*property.consequent);
    }
    transition.clocks = std::move(clocks);
    std::map<std::string, std::string> roots;
    for (const auto& [name, edge] : resolved) {
        roots.emplace(name, edge.first);
        if (name == edge.first) continue;
        const auto falling = "negedge " + edge.first;
        model.clock_domain_aliases.emplace(name, edge.second ? falling : edge.first);
        model.clock_domain_aliases.emplace("negedge " + name, edge.second ? edge.first : falling);
    }
    return roots;
}

void validate_derived_clocks(EventMaskModel& model, const std::map<std::string, TIRSignal>& signals) {
    std::map<std::string, const TypedExpression*> definitions;
    for (const auto& equation : model.transition.combinational_equations)
        definitions.emplace(equation.target, &equation.expression);

    std::map<std::string, const TypedExpression*> latch_storage;
    for (const auto& equation : model.transition.next_state_equations) {
        if (model.state_domains.at(equation.target) == kGlobalEventStep &&
            equation.expression.kind == "signal" && definitions.count(equation.expression.value) &&
            definitions.at(equation.expression.value)->kind == "conditional") {
            const auto& visible = *definitions.at(equation.expression.value);
            const auto& hold = visible.operands[2];
            if (hold.kind == "signal" && hold.value == equation.target) latch_storage.emplace(equation.target, &visible);
        }
    }
    std::map<std::string, bool> stable_symbols;
    const auto stable = [&](const auto& self, const TypedExpression& expression) -> bool {
        if (expression.kind == "signal") {
            const auto& name = expression.value;
            if (model.state_domains.count(name)) return latch_storage.count(name) != 0;
            if (!definitions.count(name)) return signals.at(name).role == "input";
            auto [entry, inserted] = stable_symbols.try_emplace(name, false);
            if (inserted) entry->second = self(self, *definitions.at(name));
            return entry->second;
        }
        return std::all_of(expression.operands.begin(), expression.operands.end(),
            [&](const auto& operand) { return self(self, operand); });
    };

    std::set<std::string> roots;
    std::map<const TypedExpression*, bool> validated_clocks;
    const auto is_clock = [&](const auto& self, const TypedExpression& input) -> bool {
        const auto& clock = clock_expression(input, definitions);
        if (clock.width != 1) return false;
        if (clock.kind == "signal" && signals.at(clock.value).role == "input") {
            roots.insert(clock.value);
            return true;
        }
        auto [entry, inserted] = validated_clocks.try_emplace(&clock, false);
        if (!inserted) return entry->second;
        // Compare the previous and current settled mux output, including
        // edges caused by select changes while both input clocks hold.
        if (clock.kind == "conditional" && clock.value == "?:") {
            entry->second = stable(stable, clock.operands[0]) &&
                self(self, clock.operands[1]) && self(self, clock.operands[2]);
            return entry->second;
        }
        if (clock.kind == "unary" && (clock.value == "~" || clock.value == "!")) {
            entry->second = self(self, clock.operands.front());
            return entry->second;
        }
        if (clock.kind != "binary" || (clock.value != "&" && clock.value != "&&")) return false;
        for (std::size_t side = 0; side != 2; ++side) {
            const auto& gate = clock_expression(clock.operands[1 - side], definitions);
            if (gate.kind != "conditional" || gate.width != 1) continue;
            const auto& hold = gate.operands[2];
            if (hold.kind != "signal" || !latch_storage.count(hold.value) || latch_storage.at(hold.value) != &gate) continue;
            const auto& guard = clock_expression(gate.operands[0], definitions);
            if (guard.kind != "unary" || guard.value != "!") continue;
            const auto& parent = clock_expression(clock.operands[side], definitions);
            const auto& gate_clock = clock_expression(guard.operands.front(), definitions);
            if (expression_semantic_key(parent) != expression_semantic_key(gate_clock)) continue;
            if (self(self, clock.operands[side]) && stable(stable, gate.operands[1])) {
                entry->second = true;
                return true;
            }
        }
        return false;
    };
    for (const auto& domain : model.transition.clocks) {
        const auto& clock = signals.at(domain);
        if (clock.role == "input") continue;
        TypedExpression expression{"signal", domain, 1, false, clock.location, {}};
        if (!is_clock(is_clock, expression)) {
            throw LoweringError(clock.location, "derived clock must be a one-bit input, alias, inversion, low-transparent "
                "latch-and gate, or mux of supported clocks with select independent of edge-triggered state: " + domain,
                frontend::InputDiagnosticKind::Unsupported);
        }
    }
    for (const auto& root : roots) {
        if (std::find(model.transition.clocks.begin(), model.transition.clocks.end(), root) ==
            model.transition.clocks.end()) model.transition.clocks.push_back(root);
    }
}

template <typename Visit>
void visit_model_expressions(TIRModule& model, const Visit& visit) {
    for (auto* equations : {&model.combinational_equations, &model.next_state_equations}) {
        for (auto& equation : *equations) visit(equation.expression, equation.target);
    }
    const auto sequence = [&](TIRSequence& value, std::string_view scope) {
        for (auto& term : value.terms) visit(term.predicate, scope);
        for (auto& transition : value.automaton.transitions) visit(transition.predicate, scope);
    };
    for (auto& property : model.properties) {
        if (property.disable_iff) visit(*property.disable_iff, property.name);
        sequence(property.antecedent, property.name);
        if (property.consequent) sequence(*property.consequent, property.name);
    }
}

void lower_product_arithmetic_exceptions(TIRModule& model) {
    const auto replace = [&](const auto& self, TypedExpression& expression, std::string_view scope) -> void {
        for (auto& operand : expression.operands) self(self, operand, scope);
        if (expression.kind != "binary" ||
            (expression.value != "/" && expression.value != "%" && expression.value != "**")) return;
        if (fold_product_static_arithmetic(expression)) return;
        const bool power = expression.value == "**";
        const auto& rhs = expression.operands[1];
        if (power && !rhs.is_signed) return;
        const auto location = expression.location;
        const auto site = std::string(scope) + ":" + location.file + ":" +
            std::to_string(location.line) + ":" + std::to_string(location.column) + expression.value;
        auto defined = rhs;
        if (power) {
            auto negative = TypedExpression{"binary", "<", 1, false, location,
                {rhs, {"constant", "0", rhs.width, true, location, {}}}};
            auto zero_base = TypedExpression{"unary", "!", 1, false, location, {expression.operands[0]}};
            TypedExpression undefined{"binary", "&&", 1, false, location, {std::move(negative), std::move(zero_base)}};
            defined = {"unary", "!", 1, false, location, {std::move(undefined)}};
        }
        TypedExpression invalid{"packed_invalid", site + (power ? ":zero-negative-power" : ":zero-divisor"), expression.width,
            expression.is_signed, location, expression.operands};
        expression = {"conditional", "?:", expression.width, expression.is_signed, location,
            {std::move(defined), std::move(expression), std::move(invalid)}};
    };
    visit_model_expressions(model, [&](auto& expression, auto scope) { replace(replace, expression, scope); });
}

void mark_product_arithmetic_validity(TIRModule& model) {
    const auto mark = [&](const auto& self, TypedExpression& expression, std::string_view scope) -> void {
        for (auto& operand : expression.operands) self(self, operand, scope);
        if (expression.kind != "binary" ||
            (!frontend::is_shift_operator(expression.value) && expression.value != "**")) return;
        const auto location = expression.location;
        const bool power = expression.value == "**";
        const auto key = std::string(scope) + ":" + location.file + ":" +
            std::to_string(location.line) + ":" + std::to_string(location.column) +
            (power ? ":unknown-power-operands" : ":unknown-shift-count");
        auto inputs = expression.operands[1];
        if (power) {
            inputs = {"concatenation", "{}", expression.operands[0].width + inputs.width, false, location,
                {expression.operands[0], std::move(inputs)}};
        }
        expression = {"packed_indexed_read", key, expression.width, expression.is_signed, location,
            {std::move(inputs), std::move(expression)}};
    };
    visit_model_expressions(model, [&](auto& expression, auto scope) { mark(mark, expression, scope); });
}

void resolve_product_validity(TIRModule& model) {
    using SignalGraph = std::map<std::string, std::set<std::string>>;
    std::map<std::string, const TypedExpression*> drivers;
    for (const auto& equation : model.combinational_equations)
        drivers.emplace(equation.target, &equation.expression);
    SignalGraph dependencies, consumers;
    std::set<std::string> invalid_sources, validity_roots;
    const auto arithmetic = [](const TypedExpression& value) {
        return (value.kind == "unary" || value.kind == "binary") &&
            (value.value == "+" || value.value == "-" ||
             (value.kind == "binary" && (value.value == "*" || value.value == "/" || value.value == "%")));
    };
    const auto collect = [&](const auto& self, const TypedExpression& value, std::set<std::string>& reads) -> bool {
        if (packed_index_has_controlling_constant(value)) return false;
        bool invalid = value.kind == "packed_invalid";
        if (value.kind == "signal") reads.insert(value.value);
        for (const auto& operand : value.operands) invalid |= self(self, operand, reads);
        return invalid;
    };
    for (const auto* equations : {&model.combinational_equations, &model.next_state_equations}) {
        for (const auto& equation : *equations) {
            auto& reads = dependencies[equation.target];
            if (collect(collect, equation.expression, reads)) invalid_sources.insert(equation.target);
            for (const auto& read : reads) consumers[read].insert(equation.target);
        }
    }
    if (!invalid_sources.empty()) {
        const auto find_validity_reads = [&](const auto& self, const TypedExpression& value) -> void {
            if (value.kind == "packed_indexed_read" || value.kind == "packed_write_enable")
                collect(collect, value.operands[0], validity_roots);
            if (arithmetic(value)) {
                for (const auto& operand : value.operands) collect(collect, operand, validity_roots);
            }
            for (const auto& operand : value.operands) self(self, operand);
        };
        visit_model_expressions(model, [&](const auto& expression, auto) { find_validity_reads(find_validity_reads, expression); });
    }
    const auto reachable = [](const SignalGraph& graph, std::set<std::string> visited) {
        std::vector<std::string> pending(visited.begin(), visited.end());
        while (!pending.empty()) {
            const auto edges = graph.find(pending.back());
            pending.pop_back();
            if (edges == graph.end()) continue;
            for (const auto& signal : edges->second) {
                if (visited.insert(signal).second) pending.push_back(signal);
            }
        }
        return visited;
    };
    const auto candidate_states = reachable(consumers, std::move(invalid_sources));
    const auto validity_cone = reachable(dependencies, std::move(validity_roots));
    std::set<std::string> names;
    for (const auto& signal : model.signals) names.insert(signal.name);
    std::map<std::string, const TIREquation*> indexed_state;
    for (const auto& equation : model.next_state_equations) {
        if (candidate_states.count(equation.target) && validity_cone.count(equation.target))
            indexed_state.emplace(equation.target, &equation);
    }
    const auto may_be_unknown = [&](const auto& self, const TypedExpression& value) -> bool {
        if (value.kind == "packed_invalid") return true;
        if (value.kind == "packed_write_enable" || packed_index_has_controlling_constant(value)) return false;
        if (value.kind == "signal") return candidate_states.count(value.value) != 0;
        return std::any_of(value.operands.begin(), value.operands.end(),
            [&](const auto& operand) { return self(self, operand); });
    };
    // The validity predicate is exact for values whose bits are either all known
    // or all unknown. Other expressions can mask an unknown bit or drop it.
    std::set<std::string> uniform_states;
    for (const auto& [signal, equation] : indexed_state) {
        (void)equation;
        uniform_states.insert(signal);
    }
    std::map<std::string, bool> uniform_drivers;
    const auto uniform = [&](const auto& self, const TypedExpression& value) -> bool {
        if (!may_be_unknown(may_be_unknown, value) || value.kind == "packed_invalid") return true;
        if (value.kind == "signal") {
            const auto driver = drivers.find(value.value);
            if (driver == drivers.end()) return uniform_states.count(value.value) != 0;
            const auto [entry, inserted] = uniform_drivers.try_emplace(value.value, false);
            if (inserted) entry->second = self(self, *driver->second);
            return entry->second;
        }
        if (value.kind == "conditional")
            return !may_be_unknown(may_be_unknown, value.operands[0]) &&
                self(self, value.operands[1]) && self(self, value.operands[2]);
        if (value.kind == "select" || value.kind == "packed_element")
            return self(self, value.operands[0]) && !may_be_unknown(may_be_unknown, value.operands[1]);
        if (value.kind == "packed_indexed_read")
            return self(self, value.operands[0]) && self(self, value.operands[1]);
        return value.kind == "assignment_resize" && value.width <= value.operands[0].width &&
            self(self, value.operands[0]);
    };
    for (bool changed = true; changed;) {
        changed = false;
        uniform_drivers.clear();
        for (const auto& equation : model.next_state_equations) {
            if (uniform_states.count(equation.target) && !uniform(uniform, equation.expression)) {
                uniform_states.erase(equation.target);
                changed = true;
            }
        }
    }
    const auto mark_exact_write = [&](const auto& self, TypedExpression& value) -> void {
        if (value.kind == "packed_write_enable") {
            auto* index = &value.operands[0];
            while (index->kind == "assignment_resize" && index->width >= index->operands[0].width)
                index = &index->operands[0];
            if (uniform(uniform, *index)) value.value = "exact_index_validity";
        }
        for (auto& operand : value.operands) self(self, operand);
    };
    using Selection = frontend::PackedSelection;
    using ValidityKey = std::tuple<std::string, std::uint64_t, std::uint64_t>;
    const auto whole = [](const TypedExpression& expression) { return Selection{0, expression.width}; };
    struct RequestedValidity {
        const TIREquation* equation;
        Selection range;
        std::string flag;
    };
    std::vector<RequestedValidity> requests;
    std::map<ValidityKey, std::string> state_validity;
    std::map<ValidityKey, std::optional<TypedExpression>> cached;
    const auto known = [&](const auto& self, const TypedExpression& value,
                           Selection range) -> std::optional<TypedExpression> {
        if (range.offset >= value.width || range.width > value.width - range.offset) range = whole(value);
        const auto boolean = [&](bool bit) {
            return TypedExpression{"literal", bit ? "1'b1" : "1'b0", 1, false, value.location, {}};
        };
        const auto join = [&](std::optional<TypedExpression> lhs, std::optional<TypedExpression> rhs) {
            if (!lhs) return rhs;
            if (!rhs) return lhs;
            return std::optional{TypedExpression{"binary", "&&", 1, false, value.location,
                {std::move(*lhs), std::move(*rhs)}}};
        };
        if (value.kind == "packed_invalid") return boolean(false);
        if (value.kind == "packed_write_enable" || packed_index_has_controlling_constant(value)) return std::nullopt;
        if (value.kind == "signal") {
            const auto state = indexed_state.find(value.value);
            const ValidityKey key{value.value, range.offset, range.width};
            if (state != indexed_state.end()) {
                const auto [entry, inserted] = state_validity.try_emplace(key);
                if (inserted) {
                    auto flag = "__q3a_packed_index_valid_" + std::to_string(requests.size());
                    const auto& location = state->second->location;
                    if (!names.insert(flag).second)
                        throw LoweringError(location, "packed index validity signal name conflicts with RTL");
                    entry->second = flag;
                    requests.push_back({state->second, range, flag});
                    model.signals.emplace_back(flag, 1, false, "state", location);
                    // The product permits arbitrary binary RTL state at frame zero.
                    model.initial_values.emplace_back(flag, 1, location);
                }
                return TypedExpression{"signal", entry->second, 1, false, value.location, {}};
            }
            const auto driver = drivers.find(value.value);
            if (driver == drivers.end()) return std::nullopt;
            const auto [entry, inserted] = cached.try_emplace(key);
            if (inserted) entry->second = self(self, *driver->second, range);
            return entry->second;
        }
        if (value.kind == "select" && value.operands[1].kind == "constant") {
            range.offset += std::stoull(value.operands[1].value);
            return self(self, value.operands[0], range);
        }
        if (value.kind == "concatenation") {
            std::optional<TypedExpression> valid;
            std::uint64_t offset = 0;
            for (auto part = value.operands.rbegin(); part != value.operands.rend(); ++part) {
                const auto start = std::max(offset, range.offset);
                const auto end = std::min(offset + part->width, range.offset + range.width);
                if (start < end)
                    valid = join(std::move(valid), self(self, *part, {start - offset, end - start}));
                offset += part->width;
                if (offset >= range.offset + range.width) break;
            }
            return valid;
        }
        if (value.kind == "assignment_resize") {
            const auto& input = value.operands[0];
            if (range.offset >= input.width) {
                if (!input.is_signed) return std::nullopt;
                return self(self, input, {input.width - 1, 1});
            }
            range.width = std::min(range.width, input.width - range.offset);
            return self(self, input, range);
        }
        if (value.kind == "conditional") {
            auto guard = self(self, value.operands[0], whole(value.operands[0]));
            auto yes = self(self, value.operands[1], range);
            auto no = self(self, value.operands[2], range);
            if (!yes && !no) return guard;
            return join(std::move(guard), TypedExpression{"conditional", "?:", 1, false, value.location,
                {value.operands[0], yes ? std::move(*yes) : boolean(true), no ? std::move(*no) : boolean(true)}});
        }
        if (value.kind == "packed_indexed_read") {
            return join(self(self, value.operands[0], whole(value.operands[0])),
                        self(self, value.operands[1], range));
        }
        if (value.kind == "packed_element") {
            const auto& storage = value.operands[0];
            const auto& selector = value.operands[1];
            auto selector_valid = self(self, selector, whole(selector));
            if (!may_be_unknown(may_be_unknown, storage)) return selector_valid;
            const auto count = storage.width / value.width;
            const auto capacity = std::uint64_t{1} << selector.width;
            std::vector<TypedExpression> lanes;
            lanes.reserve(capacity);
            bool needs_validity = false;
            for (auto lane = capacity; lane-- > 0;) {
                // Unused lanes in the offset form read as constant zero.
                auto valid = lane < count ? self(self, storage, {lane * value.width + range.offset, range.width}) :
                    std::nullopt;
                needs_validity |= valid.has_value();
                lanes.push_back(valid ? std::move(*valid) : boolean(true));
            }
            if (!needs_validity) return selector_valid;
            TypedExpression lane_bits{"concatenation", "{}", capacity, false, value.location, std::move(lanes)};
            return join(std::move(selector_valid), TypedExpression{"packed_element", value.value, 1, false,
                value.location, {std::move(lane_bits), selector}});
        }
        std::optional<TypedExpression> valid;
        for (const auto& operand : value.operands)
            valid = join(std::move(valid), self(self, operand, whole(operand)));
        return valid;
    };
    visit_model_expressions(model, [&](auto& expression, auto) { mark_exact_write(mark_exact_write, expression); });
    const auto replace = [&](const auto& self, TypedExpression& expression, std::string_view scope) -> void {
        if (expression.kind == "packed_write_enable") {
            auto guard = known(known, expression.operands[0], whole(expression.operands[0]));
            if (guard && expression.value == "exact_index_validity") {
                expression = std::move(*guard);
            } else if (guard) {
                auto choice = std::move(expression.operands[1]);
                expression = {"binary", "||", 1, false, expression.location,
                    {std::move(*guard), std::move(choice)}};
            } else {
                expression = {"literal", "1'b1", 1, false, expression.location, {}};
            }
        } else if (expression.kind == "packed_indexed_read") {
            auto guard = known(known, expression.operands[0], whole(expression.operands[0]));
            auto selected = std::move(expression.operands[1]);
            if (guard) {
                TypedExpression invalid{"packed_invalid", expression.value, expression.width, false,
                    expression.location, {std::move(expression.operands[0])}};
                expression = {"conditional", "?:", expression.width, expression.is_signed, expression.location,
                    {std::move(*guard), std::move(selected), std::move(invalid)}, expression.enum_type};
            } else {
                selected.enum_type = expression.enum_type;
                expression = std::move(selected);
            }
        }
        for (auto& operand : expression.operands) self(self, operand, scope);
        if (!arithmetic(expression) || !may_be_unknown(may_be_unknown, expression)) return;
        auto defined = known(known, expression, whole(expression));
        if (!defined) return;
        self(self, *defined, scope);
        const auto location = expression.location;
        const auto key = std::string(scope) + ":" + location.file + ":" +
            std::to_string(location.line) + ":" + std::to_string(location.column) +
            ":unknown-arithmetic:" + expression.value;
        TypedExpression invalid{"packed_invalid", key, expression.width, expression.is_signed, location, expression.operands};
        expression = {"conditional", "?:", expression.width, expression.is_signed, location,
            {std::move(*defined), std::move(expression), std::move(invalid)}};
    };
    visit_model_expressions(model, [&](auto& expression, auto scope) { replace(replace, expression, scope); });
    // Evaluating one slice can request validity for an upstream register slice.
    std::vector<TIREquation> validity_equations;
    for (std::size_t i = 0; i < requests.size(); ++i) {
        const auto request = requests[i];
        const auto& location = request.equation->location;
        auto value = known(known, request.equation->expression, request.range);
        auto expression = value ? std::move(*value) :
            TypedExpression{"literal", "1'b1", 1, false, location, {}};
        replace(replace, expression, request.flag);
        validity_equations.push_back({request.flag, 1, std::move(expression), location});
    }
    for (auto& equation : validity_equations) model.next_state_equations.push_back(std::move(equation));
}


TypedExpression memory_bound(std::int64_t index, const frontend::SourceLocation& location) {
    std::string bits = "65'sb";
    bits += index < 0 ? '1' : '0';
    const auto value = static_cast<std::uint64_t>(index);
    for (int bit = 63; bit >= 0; --bit) bits += (value >> bit) & 1 ? '1' : '0';
    return {"literal", std::move(bits), TIRSymbolicMemory::address_bits, true, location, {}};
}

TypedExpression add_memory_wire(TIRModule& model, const std::string& name, TypedExpression expression,
                                const char* role = "internal") {
    if (std::any_of(model.signals.begin(), model.signals.end(),
        [&](const auto& signal) { return signal.name == name; })) {
        throw LoweringError(expression.location, "symbolic memory port name conflicts with RTL: " + name);
    }
    TypedExpression wire{"signal", name, expression.width, expression.is_signed, expression.location, {}};
    model.signals.emplace_back(name, wire.width, wire.is_signed, role, wire.location);
    if (std::string_view(role) != "input")
        model.combinational_equations.push_back({name, wire.width, std::move(expression), wire.location});
    return wire;
}

TIRMemoryPort materialize_memory_port(TIRModule& model, const TIRSymbolicMemory& memory,
                                     const std::string& prefix, TypedExpression address,
                                     TypedExpression data, TypedExpression enabled, bool read) {
    const auto location = address.location;
    if (address.width > 64) {
        throw LoweringError(location, "symbolic memory address exceeds 64 bits: " + memory.name,
                            frontend::InputDiagnosticKind::Unsupported);
    }
    auto index = add_memory_wire(model, prefix + "_address",
        {"assignment_resize", "", TIRSymbolicMemory::address_bits, true, location, {std::move(address)}});
    TypedExpression lower{"binary", ">=", 1, false, location, {index, memory_bound(memory.shape.first, location)}};
    TypedExpression upper{"binary", "<=", 1, false, location, {index, memory_bound(memory.shape.last, location)}};
    TypedExpression in_range{"binary", "&&", 1, false, location, {std::move(lower), std::move(upper)}};
    auto active = add_memory_wire(model, prefix + "_enabled",
        {"binary", "&&", 1, false, location, {std::move(enabled), std::move(in_range)}});
    auto value = add_memory_wire(model, prefix + "_data", std::move(data), read ? "input" : "internal");
    return {std::move(index.value), std::move(value.value), std::move(active.value)};
}

void materialize_symbolic_reads(TIRModule& model) {
    std::map<std::string, std::size_t> indices;
    for (const auto& signal : model.signals) {
        if (!signal.unpacked_memory || !signal.unpacked_memory->symbolic_address) continue;
        indices.emplace(signal.name, model.symbolic_memories.size());
        model.symbolic_memories.push_back({signal.name, *signal.unpacked_memory, {}, {}});
    }
    if (indices.empty()) return;

    // Visiting expressions can hold references to equations. Stage port
    // equations separately so that creating a port cannot invalidate them.
    TIRModule ports;
    ports.signals = model.signals;
    std::map<std::pair<std::string, std::string>, std::string> choices;
    const auto replace = [&](const auto& self, TypedExpression& expression) -> void {
        for (auto& operand : expression.operands) self(self, operand);
        if (expression.kind != "symbolic_memory_read") return;
        const auto name = expression.value.substr(0, expression.value.rfind('.'));
        const auto index = indices.at(name);
        auto& memory = model.symbolic_memories[index];
        auto key = std::make_pair(expression.value, expression_semantic_key(expression.operands.front()));
        auto [entry, added] = choices.try_emplace(std::move(key));
        if (added) {
            const auto prefix = "__q3a_symbolic_memory_" + std::to_string(index) + "_read_" +
                std::to_string(memory.reads.size());
            auto port = materialize_memory_port(ports, memory, prefix, std::move(expression.operands.front()),
                {"signal", "", expression.width, expression.is_signed, expression.location, {}},
                {"literal", "1'b1", 1, false, expression.location, {}}, true);
            entry->second = port.data;
            memory.reads.push_back(std::move(port));
        }
        expression.kind = "signal";
        expression.value = entry->second;
        expression.operands.clear();
    };
    visit_model_expressions(model, [&](auto& expression, auto) { replace(replace, expression); });
    for (auto position = model.signals.size(); position < ports.signals.size(); ++position)
        model.signals.push_back(std::move(ports.signals[position]));
    for (auto& equation : ports.combinational_equations)
        model.combinational_equations.push_back(std::move(equation));
}

void materialize_symbolic_writes(TIRModule& model, EventMaskModel& event_model) {
    if (model.symbolic_memories.empty()) return;
    std::set<std::string> memory_names;
    for (std::size_t index = 0; index < model.symbolic_memories.size(); ++index) {
        auto& memory = model.symbolic_memories[index];
        memory_names.insert(memory.name);
        const auto equation = std::find_if(model.next_state_equations.begin(), model.next_state_equations.end(),
            [&](const auto& candidate) { return candidate.target == memory.name; });
        const auto declaration = std::find_if(model.signals.begin(), model.signals.end(),
            [&](const auto& signal) { return signal.name == memory.name; });
        if (std::any_of(model.initial_values.begin(), model.initial_values.end(),
                [&](const auto& initial) { return initial.signal == memory.name; }) ||
            std::any_of(model.combinational_equations.begin(), model.combinational_equations.end(),
                [&](const auto& candidate) { return candidate.target == memory.name; })) {
            throw LoweringError(declaration->location, "symbolic memory requires unconstrained initial storage and clocked writes: " +
                memory.name, frontend::InputDiagnosticKind::Unsupported);
        }
        const auto collect = [&](const auto& self, const TypedExpression& value, const TypedExpression& active) -> void {
            if (value.kind == "signal" && value.value == memory.name) return;
            if (value.kind == "symbolic_memory_store" && value.value == memory.name) {
                self(self, value.operands.at(2), active);
                const auto prefix = "__q3a_symbolic_memory_" + std::to_string(index) + "_write_" +
                    std::to_string(memory.writes.size());
                memory.writes.push_back(materialize_memory_port(model, memory, prefix,
                    value.operands.at(0), value.operands.at(1), active, false));
                return;
            }
            if (value.kind == "conditional" && value.operands.size() == 3) {
                const auto& predicate = value.operands[0];
                self(self, value.operands[2],
                    {"binary", "&&", 1, false, value.location, {active,
                        {"unary", "!", 1, false, value.location, {predicate}}}});
                self(self, value.operands[1],
                    {"binary", "&&", 1, false, value.location, {active, predicate}});
                return;
            }
            throw LoweringError(value.location, "symbolic memory requires whole-element nonblocking writes: " + memory.name,
                                frontend::InputDiagnosticKind::Unsupported);
        };
        if (equation != model.next_state_equations.end()) {
            collect(collect, equation->expression, {"literal", "1'b1", 1, false, equation->location, {}});
        }
        event_model.state_domains.erase(memory.name);
        event_model.falling_edge_states.erase(memory.name);
        event_model.async_resets.erase(memory.name);
    }
    model.next_state_equations.erase(std::remove_if(model.next_state_equations.begin(), model.next_state_equations.end(),
        [&](const auto& equation) { return memory_names.count(equation.target) != 0; }), model.next_state_equations.end());
    const auto check = [&](const auto& self, const TypedExpression& value) -> void {
        if ((value.kind == "signal" && memory_names.count(value.value)) ||
            value.kind == "symbolic_memory_store") {
            throw LoweringError(value.location, "symbolic memory requires an indexed element access: " + value.value,
                                frontend::InputDiagnosticKind::Unsupported);
        }
        for (const auto& operand : value.operands) self(self, operand);
    };
    visit_model_expressions(model, [&](const auto& expression, auto) { check(check, expression); });
    model.signals.erase(std::remove_if(model.signals.begin(), model.signals.end(),
        [&](const auto& signal) { return memory_names.count(signal.name) != 0; }), model.signals.end());
}

void materialize_invalid_reads(TIRModule& model, EventMaskModel* event_model) {
    std::map<std::pair<std::string, std::string>, std::string> choices;
    std::set<std::string> names;
    for (const auto& signal : model.signals) names.insert(signal.name);
    const auto replace = [&](const auto& self, TypedExpression& expression) -> void {
        for (auto& operand : expression.operands) self(self, operand);
        const bool packed = expression.kind == "packed_invalid" || expression.kind == "packed_write_choice";
        const bool undriven = expression.kind == "undriven_packed";
        const bool abstract = expression.kind == "abstract_memory_read";
        if (!packed && (!event_model || (!undriven && !abstract && expression.kind != "memory_invalid"))) return;
        // A source read can be copied into the sequence and its automaton.
        // Give both forms the same free sample while keeping separate read sites free.
        const auto key = std::make_pair(abstract ? "abstract:" + expression.value : expression.value,
            packed || undriven ? expression_semantic_key(expression)
                               : expression_semantic_key(expression.operands.front()));
        auto [entry, added] = choices.try_emplace(key);
        if (added) {
            const auto prefix = undriven ? "__q3a_undriven_packed_"
                : packed ? "__q3a_packed_invalid_"
                : abstract ? "__q3a_abstract_memory_read_" : "__q3a_memory_invalid_";
            entry->second = prefix + std::to_string(choices.size());
            if (!names.insert(entry->second).second) {
                throw LoweringError(expression.location, "invalid-read input name conflicts with RTL");
            }
            model.signals.emplace_back(entry->second, expression.width, expression.is_signed, "input", expression.location);
            if (undriven) {
                event_model->undriven_packed.push_back({expression.value, entry->second,
                    std::stoull(expression.operands.front().value), expression.width, expression.location});
            }
        }
        expression.kind = "signal";
        expression.value = entry->second;
        expression.operands.clear();
    };
    visit_model_expressions(model, [&](auto& expression, auto) { replace(replace, expression); });
}

} // namespace

void materialize_product_packed_reads(TIRModule& model) {
    lower_product_arithmetic_exceptions(model);
    mark_product_arithmetic_validity(model);
    resolve_product_validity(model);
    materialize_invalid_reads(model, nullptr);
}

EventMaskModel lower_free_event_mask(const std::vector<frontend::SyntaxUnit>& units,
                                    const elaboration::ElaborationResult& design, std::string_view cnf_encoding,
                                    const std::function<void()>& checkpoint,
                                    std::optional<std::string_view> liveness_target) {
    EventMaskModel result;
    auto& model = result.transition;
    auto packed_reads = PackedReadEncoding::Legacy;
    if (cnf_encoding == "compact-v5") packed_reads = PackedReadEncoding::Complete;
    if (cnf_encoding == "compact-v6" || cnf_encoding == "compact-v7") packed_reads = PackedReadEncoding::Checked;
    try {
        model = lower_event_domain_equations(units, design, result, packed_reads, checkpoint);
    } catch (const ProcessExpansionLimit&) {
        if (!frontend::is_event_mask_synthesis_profile(design.profile_id)) throw;
        // Keep the original TIR for designs that the previous lowering could accept.
        const auto aligned = packed_reads == PackedReadEncoding::Checked ? PackedReadEncoding::CheckedAligned :
            packed_reads == PackedReadEncoding::Complete ? PackedReadEncoding::CompleteAligned :
            PackedReadEncoding::LegacyAligned;
        result = EventMaskModel{};
        try {
            model = lower_event_domain_equations(units, design, result, aligned, checkpoint);
        } catch (const ProcessExpansionLimit&) {
            // Recover exact equations up to the hard model limit. The caller
            // checks which goals depend on the recorded over-budget outputs.
            result = EventMaskModel{};
            model = lower_event_domain_equations(units, design, result, aligned, checkpoint, true);
        }
    }
    if (checkpoint) checkpoint();
    model.cnf_encoding = cnf_encoding;
    result.fixed_inputs = design.event_fixed_inputs;
    result.abstract_memories = design.event_abstract_memories;
    if (!result.abstract_memories.empty()) {
        // The storage placeholder is only used for source typing.
        // Check that it never enters the transition system.
        for (const auto& name : result.abstract_memories) {
            const auto find_driver = [&](const auto& equations) {
                return std::any_of(equations.begin(), equations.end(), [&](const auto& equation) {
                    return equation.target == name;
                });
            };
            if (find_driver(model.combinational_equations) || find_driver(model.next_state_equations))
                throw std::invalid_argument("abstract_memory supports clocked nonblocking element writes: " + name);
        }
        const auto check = [&](const auto& self, const TypedExpression& node) -> void {
            if (node.kind == "signal" && result.abstract_memories.count(node.value))
                throw LoweringError(node.location, "abstract_memory requires indexed element reads: " + node.value,
                    frontend::InputDiagnosticKind::Unsupported);
            for (const auto& operand : node.operands) self(self, operand);
        };
        visit_model_expressions(model, [&](const auto& expression, auto) { check(check, expression); });
        model.signals.erase(std::remove_if(model.signals.begin(), model.signals.end(), [&](const auto& signal) {
            return result.abstract_memories.count(signal.name) != 0;
        }), model.signals.end());
    }
    materialize_symbolic_reads(model);
    materialize_invalid_reads(result.transition, &result);
    for (const auto& [name, value] : design.event_fixed_inputs) {
        const auto signal = std::find_if(model.signals.begin(), model.signals.end(),
            [&](const auto& declared) { return declared.name == name; });
        if (signal == model.signals.end() || signal->role != "input" || signal->width != 1)
            throw std::invalid_argument("constant must name a one-bit top-level input: " + name);
        if (std::find(model.clocks.begin(), model.clocks.end(), name) != model.clocks.end())
            throw LoweringError(signal->location, "constant cannot fix a clock input: " + name,
                frontend::InputDiagnosticKind::Unsupported);
        signal->role = "internal";
        model.combinational_equations.push_back({name, 1,
            {"literal", value ? "1'b1" : "1'b0", 1, false, signal->location, {}}, signal->location});
    }
    const auto clock_roots = frontend::is_event_mask_synthesis_profile(design.profile_id)
        ? canonicalize_clock_edges(result) : std::map<std::string, std::string>{};
    if (model.clocks.empty()) {
        frontend::SourceLocation location{std::string{}, 1, 1, 0};
        for (const auto& unit : units) {
            for (const auto& module : unit.modules) {
                if (module.name == design.top.name) location = module.location;
            }
        }
        throw LoweringError(location, "module '" + design.top.name +
            "' has no clock for Event Mask verification. Add a clock input and a clocked property",
            frontend::InputDiagnosticKind::Unsupported);
    }
    if (model.next_state_equations.size() != result.state_domains.size()) {
        throw std::invalid_argument("event-mask RTL needs a unique clock owner per state equation");
    }
    std::map<std::string, TIRSignal> signals;
    for (const auto& signal : model.signals) signals.emplace(signal.name, signal);
    const bool derived_clocks = std::any_of(model.clocks.begin(), model.clocks.end(),
        [&](const auto& clock) { return signals.at(clock).role != "input"; });
    if (derived_clocks) validate_derived_clocks(result, signals);
    const std::set<std::string> clocks(model.clocks.begin(), model.clocks.end());
    const auto* clock_read = first_clock_read(model, clocks);
    if (clock_read && !frontend::is_event_mask_synthesis_profile(design.profile_id)) {
        throw LoweringError(clock_read->location,
            "event-mask clock cannot also be read as data: " + clock_read->value,
            frontend::InputDiagnosticKind::Unsupported);
    }

    const auto reset_sources = resolve_reset_aliases(result, clocks, signals,
        frontend::is_event_mask_synthesis_profile(design.profile_id));
    if (signals.count(kGlobalEventStep)) {
        throw std::invalid_argument("the global event step name conflicts with an RTL signal");
    }
    std::set<std::string> falling_clocks;
    for (const auto& state : result.falling_edge_states)
        falling_clocks.insert(result.state_domains.at(state));
    const auto visit = [&](const auto& self, const TypedExpression& expression) -> void {
        if ((expression.kind == "event_handoff" || expression.kind == "event_handoff_stage" ||
             is_event_sequence_method(expression)) && expression.operands.size() > 1 &&
            expression.value == "negedge")
            falling_clocks.insert(expression.operands[1].value);
        for (const auto& operand : expression.operands) self(self, operand);
    };
    for (const auto& equation : model.next_state_equations) visit(visit, equation.expression);
    const auto include = [&](const TIRSequence& sequence) {
        for (const auto& term : sequence.terms) visit(visit, term.predicate);
    };
    for (const auto& property : model.properties) {
        if (property.falling_edge) falling_clocks.insert(property.clock);
        include(property.antecedent);
        if (property.consequent) include(*property.consequent);
    }
    const bool physical_clocks = derived_clocks || clock_read != nullptr || !falling_clocks.empty();
    if (physical_clocks && !model.symbolic_memories.empty())
        throw std::invalid_argument("symbolic memory requires Event Mask inputs with logical clock edges");
    const auto falling_domain = [](const std::string& clock) { return "negedge " + clock; };
    if (!physical_clocks) {
        model.signals.erase(std::remove_if(model.signals.begin(), model.signals.end(),
            [&](const auto& signal) { return clocks.count(signal.name) != 0; }), model.signals.end());
    }
    std::map<std::string, std::size_t> definitions;
    if (physical_clocks || !reset_sources.registered.empty() ||
        std::any_of(model.properties.begin(), model.properties.end(),
            [](const auto& property) { return property.disable_iff.has_value(); })) {
        for (std::size_t index = 0; index < model.combinational_equations.size(); ++index)
            definitions.emplace(model.combinational_equations[index].target, index);
    }
    const auto add_signal = [&](TIRSignal signal) {
        if (!signals.emplace(signal.name, signal).second) {
            throw LoweringError(signal.location, "generated event signal name conflicts with RTL: " + signal.name);
        }
        model.signals.push_back(std::move(signal));
    };
    const auto driver = [&](const std::string& name) -> const TypedExpression* {
        const auto it = definitions.find(name);
        return it == definitions.end() ? nullptr : &model.combinational_equations[it->second].expression;
    };

    for (const auto& domain : model.clocks) {
        const auto& clock = signals.at(domain);
        const auto edge_name = "__q3a_event_" + domain;
        result.edge_signals.emplace(domain, edge_name);
        if (!physical_clocks && signals.count(edge_name)) {
            throw LoweringError(clock.location, "event input name conflicts with an RTL signal: " + edge_name);
        }
        add_signal({edge_name, 1, false, physical_clocks ? "internal" : "input", clock.location});
        if (physical_clocks) {
            const auto history = "__q3a_clock_previous_" + domain;
            add_signal({history, 1, clock.is_signed, "state", clock.location});
            result.clock_history.emplace(domain, history);
            TypedExpression current{"signal", domain, 1, clock.is_signed, clock.location, {}};
            TypedExpression previous{"signal", history, 1, clock.is_signed, clock.location, {}};
            if (falling_clocks.count(domain)) {
                const auto falling_name = "__q3a_event_negedge_" + domain;
                add_signal({falling_name, 1, false, "internal", clock.location});
                result.edge_signals.emplace(falling_domain(domain), falling_name);
                TypedExpression is_low{"unary", "!", 1, false, clock.location, {current}};
                TypedExpression falling{"binary", "&&", 1, false, clock.location,
                    {previous, std::move(is_low)}};
                model.combinational_equations.push_back({falling_name, 1, std::move(falling), clock.location});
            }
            TypedExpression was_low{"unary", "!", 1, false, clock.location, {std::move(previous)}};
            TypedExpression rising{"binary", "&&", 1, false, clock.location,
                {std::move(current), std::move(was_low)}};
            model.combinational_equations.push_back({edge_name, 1, std::move(rising), clock.location});
        }
    }

    // Clock-dependent combinational values need separate preponed equations
    // for assertion operands and for history captured on the same event.
    std::map<std::string, bool> clock_dependencies;
    const auto reads_clock = [&](const auto& self, const TypedExpression& expression) -> bool {
        if (expression.kind == "signal") {
            if (clocks.count(expression.value)) return true;
            const auto definition = definitions.find(expression.value);
            if (definition == definitions.end()) return false;
            auto [entry, inserted] = clock_dependencies.try_emplace(expression.value, false);
            if (inserted) entry->second =
                self(self, model.combinational_equations[definition->second].expression);
            return entry->second;
        }
        return std::any_of(expression.operands.begin(), expression.operands.end(),
            [&](const auto& operand) { return self(self, operand); });
    };
    auto preponed_signals = result.clock_history;
    const auto sample_preponed = [&](const auto& self, TypedExpression& expression) -> void {
        while (expression.kind == "sampled") {
            auto value = std::move(expression.operands.front());
            expression = std::move(value);
        }
        // An endpoint method samples its own source sequence during lowering.
        // Its clock operand is event metadata and must retain its original name.
        if (is_event_sequence_method(expression)) return;
        if (expression.kind == "signal" && reads_clock(reads_clock, expression)) {
            const auto& name = expression.value;
            auto found = preponed_signals.find(name);
            if (found == preponed_signals.end()) {
                auto equation = model.combinational_equations[definitions.at(name)];
                self(self, equation.expression);
                const auto& original = signals.at(name);
                equation.target = "__q3a_preponed_" + name;
                add_signal({equation.target, original.width, original.is_signed, "internal", original.location});
                found = preponed_signals.emplace(name, equation.target).first;
                model.combinational_equations.push_back(std::move(equation));
            }
            expression.value = found->second;
            return;
        }
        for (auto& operand : expression.operands) self(self, operand);
    };
    const auto check_rtl_clock_reads = [&](const auto& self, const TypedExpression& expression,
                                           const std::string& domain) -> void {
        const auto root = clock_roots.find(expression.value);
        if (expression.kind == "signal" && expression.value != domain &&
            (root == clock_roots.end() || root->second != domain) && reads_clock(reads_clock, expression)) {
            throw LoweringError(expression.location,
                "clock-dependent RTL state must read its own clock directly; sampling another clock or "
                "combinational clock logic requires a delta-cycle model: " + expression.value,
                frontend::InputDiagnosticKind::Unsupported);
        }
        for (const auto& operand : expression.operands) self(self, operand, domain);
    };
    std::map<std::string, TIRSignal> reset_history;
    std::map<std::string, TypedExpression> late_reset_images;
    std::set<std::string> late_reset_holds;
    for (auto& equation : model.next_state_equations) {
        if (checkpoint) checkpoint();
        const auto& domain = result.state_domains.at(equation.target);
        const auto& location = equation.location;
        if (physical_clocks) {
            if (signals.at(equation.target).role == "history_data")
                sample_preponed(sample_preponed, equation.expression);
            else if (!derived_clocks || domain != kGlobalEventStep)
                check_rtl_clock_reads(check_rtl_clock_reads, equation.expression, domain);
        }
        if (domain == kGlobalEventStep) continue;
        const auto event_domain = result.falling_edge_states.count(equation.target) ? falling_domain(domain) : domain;
        TypedExpression enable{"signal", result.edge_signals.at(event_domain), 1, false,
            signals.at(domain).location, {}};
        const auto found = result.async_resets.find(equation.target);
        if (found != result.async_resets.end()) {
            // The body keeps the RTL if/else priority. Any listed assertion
            // edge runs the full body. Releasing a control supplies no edge.
            for (const auto& reset : found->second) {
                const auto registered = reset_sources.registered.find(reset.signal);
                if (registered != reset_sources.registered.end()) {
                    if (found->second.size() != 1) {
                        throw LoweringError(location,
                            "multiple asynchronous controls cannot include a registered source: " + reset.signal,
                            frontend::InputDiagnosticKind::Unsupported);
                    }
                    bool uses_updated_target = false;
                    const auto updated_target = "__q3a_before_reset_" + equation.target;
                    auto image = registered_reset_image(equation.expression, reset_sources, reset, signals,
                        signals.at(equation.target), updated_target, driver, uses_updated_target);
                    if (image.kind != "signal" || image.value != updated_target) {
                        late_reset_images.emplace(equation.target, std::move(image));
                        if (uses_updated_target) late_reset_holds.insert(equation.target);
                    }
                    if (!registered->second.has_input) continue;
                }
                // A compound registered reset can also assert when its input
                // changes before the register updates in this transition.
                const auto& input = signals.at(reset.signal);
                const auto name = "__q3a_reset_previous_" + reset.signal;
                if (signals.count(name)) {
                    throw LoweringError(input.location, "reset history name conflicts with an RTL signal: " + name);
                }
                reset_history.try_emplace(reset.signal, TIRSignal{name, 1, false, "state", input.location});
                TypedExpression current{"signal", reset.signal, 1, false, location, {}};
                TypedExpression previous{"signal", name, 1, false, location, {}};
                auto& inactive = reset.active_high ? previous : current;
                inactive = {"unary", "!", 1, false, location, {std::move(inactive)}};
                TypedExpression reset_assertion{"binary", "&&", 1, false, location,
                    {std::move(current), std::move(previous)}};
                enable = {"binary", "||", 1, false, location, {std::move(enable), std::move(reset_assertion)}};
            }
        }
        equation = sampled_assignment(signals.at(equation.target), std::move(enable),
                                      std::move(equation.expression), location);
    }
    std::map<std::string, TypedExpression> settled_resets;
    if (!reset_sources.registered.empty()) {
        std::map<std::string, TIREquation*> updates;
        for (auto& equation : model.next_state_equations) updates.emplace(equation.target, &equation);
        std::set<std::string> cascaded_sources;
        for (const auto& [name, image] : late_reset_images) {
            const auto& reset = result.async_resets.at(name).front();
            const auto& source = reset_sources.registered.at(reset.signal).source;
            if (late_reset_images.count(source)) cascaded_sources.insert(source);
        }
        std::map<std::string, std::string> updated_registers;
        const auto updated_register = [&](const std::string& source) -> const std::string& {
            auto [updated, first_use] = updated_registers.try_emplace(source, "__q3a_reset_source_next_" + source);
            if (first_use) {
                const auto& reg = signals.at(source);
                add_signal({updated->second, reg.width, reg.is_signed, "internal", reg.location});
                model.combinational_equations.push_back(
                    {updated->second, reg.width, updates.at(source)->expression, reg.location});
            }
            return updated->second;
        };
        const auto reset_image = [](const RegisteredReset& reset, const std::string& replacement) {
            auto expression = reset.expression;
            const auto rewrite = [&](const auto& self, TypedExpression& node) -> void {
                if (node.kind == "signal" && node.value == reset.source) node.value = replacement;
                for (auto& operand : node.operands) self(self, operand);
            };
            rewrite(rewrite, expression);
            return expression;
        };
        std::map<std::pair<std::string, bool>, std::string> assertions;
        std::set<std::string> pending, completed;
        const auto apply = [&](const auto& self, TIREquation& equation) -> void {
            if (checkpoint) checkpoint();
            const auto image = late_reset_images.find(equation.target);
            if (image == late_reset_images.end() || completed.count(equation.target)) return;
            const auto& location = equation.location;
            if (!pending.insert(equation.target).second) {
                throw LoweringError(location, "cyclic registered asynchronous reset dependency: " + equation.target,
                    frontend::InputDiagnosticKind::Unsupported);
            }
            const auto& reset = result.async_resets.at(equation.target).front();
            const auto& target = signals.at(equation.target);
            const auto& registered = reset_sources.registered.at(reset.signal);
            const auto& source = registered.source;
            const bool cascaded = cascaded_sources.count(source);
            if (cascaded) self(self, *updates.at(source));
            auto [assertion, inserted] = assertions.try_emplace({reset.signal, reset.active_high},
                "__q3a_registered_reset_" + std::to_string(assertions.size()));
            if (inserted) {
                auto after = reset_image(registered, updated_register(source));
                const auto event = [&](TypedExpression before, TypedExpression after) {
                    auto& inactive = reset.active_high ? before : after;
                    inactive = {"unary", "!", 1, false, location, {std::move(inactive)}};
                    return TypedExpression{"binary", "&&", 1, false, location,
                        {std::move(before), std::move(after)}};
                };
                TypedExpression before{"signal", reset.signal, 1, false, location, {}};
                auto edge = event(before, after);
                if (cascaded) {
                    auto between = reset_image(registered, "__q3a_before_reset_" + source);
                    // A cascaded reset source can change at the main edge
                    // and again on its own asynchronous reset. Both
                    // transitions may affect the downstream reset input.
                    edge = {"binary", "||", 1, false, location,
                        {event(std::move(before), between), event(between, std::move(after))}};
                }
                add_signal({assertion->second, 1, false, "internal", location});
                model.combinational_equations.push_back({assertion->second, 1, std::move(edge), location});
            }
            auto first_update = std::move(equation.expression);
            if (late_reset_holds.count(equation.target) || cascaded_sources.count(equation.target)) {
                const auto name = "__q3a_before_reset_" + equation.target;
                add_signal({name, target.width, target.is_signed, "internal", location});
                model.combinational_equations.push_back({name, target.width, std::move(first_update), location});
                first_update = {"signal", name, target.width, target.is_signed, location, {}};
            }
            equation.expression = {"conditional", "?:", target.width, target.is_signed, location,
                {{"signal", assertion->second, 1, false, location, {}},
                 std::move(image->second), std::move(first_update)}};
            pending.erase(equation.target);
            completed.insert(equation.target);
        };
        for (auto& equation : model.next_state_equations) apply(apply, equation);
        for (const auto& [name, reset] : reset_sources.registered) {
            if (reset.has_input) settled_resets.emplace(name, reset_image(reset, updated_register(reset.source)));
        }
    }
    if (derived_clocks) {
        // Edge events use settled pre-NBA clocks. Open latches also see
        // data changed by those edge-triggered variable updates.
        std::map<std::string, const TIREquation*> edge_updates;
        for (const auto& equation : model.next_state_equations) {
            if (result.state_domains.at(equation.target) != kGlobalEventStep &&
                signals.at(equation.target).role != "history_data")
                edge_updates.emplace(equation.target, &equation);
        }
        std::map<std::string, std::string> after_nba;
        const auto settled = [&](const auto& self, TypedExpression& expression) -> bool {
            if (expression.kind != "signal") {
                bool changed = false;
                for (auto& operand : expression.operands) changed |= self(self, operand);
                return changed;
            }
            const auto name = expression.value;
            if (const auto existing = after_nba.find(name); existing != after_nba.end()) {
                expression.value = existing->second;
                return name != expression.value;
            }
            const auto update = edge_updates.find(name);
            const auto definition = definitions.find(name);
            if (clocks.count(name) || (update == edge_updates.end() && definition == definitions.end())) return false;
            auto equation = update != edge_updates.end() ? *update->second :
                model.combinational_equations[definition->second];
            if (update == edge_updates.end() && !self(self, equation.expression)) {
                after_nba.emplace(name, name);
                return false;
            }
            equation.target = "__q3a_nba_" + name;
            const auto& original = signals.at(name);
            add_signal({equation.target, original.width, original.is_signed, "internal", original.location});
            expression.value = equation.target;
            after_nba.emplace(name, equation.target);
            model.combinational_equations.push_back(std::move(equation));
            return true;
        };
        for (auto& equation : model.next_state_equations) {
            if (checkpoint) checkpoint();
            if (result.state_domains.at(equation.target) != kGlobalEventStep) continue;
            const auto& visible = model.combinational_equations[definitions.at(equation.expression.value)].expression;
            auto guard = visible.operands.front();
            if (settled(settled, guard)) {
                throw LoweringError(guard.location, "latch guard can change during edge-triggered updates",
                    frontend::InputDiagnosticKind::Unsupported);
            }
            settled(settled, equation.expression);
        }
    }
    const auto history_equations = model.next_state_equations.size();
    for (const auto& [clock, history] : result.clock_history) {
        const auto& source = signals.at(clock);
        model.next_state_equations.push_back({history, 1,
            TypedExpression{"signal", clock, 1, source.is_signed, source.location, {}}, source.location});
        result.state_domains.emplace(history, kGlobalEventStep);
    }
    // Track the reset input on every global transition, including steps
    // without clock edges. The previous level at frame zero is unconstrained.
    for (auto& [input, history] : reset_history) {
        const auto& location = history.location;
        auto settled = settled_resets.find(input);
        auto expression = settled == settled_resets.end() ?
            TypedExpression{"signal", input, 1, false, location, {}} : std::move(settled->second);
        model.next_state_equations.push_back({history.name, 1, std::move(expression), location});
        result.state_domains.emplace(history.name, kGlobalEventStep);
        model.signals.push_back(std::move(history));
    }
    std::set<std::string> checked_disable_inputs;
    const auto check_disable_input = [&](const auto& self, const TypedExpression& expression) -> void {
        if (expression.kind == "sampled") return;
        if (expression.kind == "signal" && checked_disable_inputs.insert(expression.value).second) {
            if (result.state_domains.count(expression.value)) {
                throw LoweringError(expression.location,
                    "disable iff dependence on RTL state requires post-update scheduling: " + expression.value,
                    frontend::InputDiagnosticKind::Unsupported);
            }
            if (const auto definition = definitions.find(expression.value); definition != definitions.end())
                self(self, model.combinational_equations[definition->second].expression);
        }
        for (const auto& operand : expression.operands) self(self, operand);
    };
    const auto lower_sampled_disable = [&](const auto& self, TypedExpression& expression) -> void {
        if (expression.kind == "sampled") {
            sample_preponed(sample_preponed, expression);
            return;
        }
        for (auto& operand : expression.operands) self(self, operand);
    };
    std::size_t monitor_signals = 0;
    std::map<std::pair<std::string, std::string>, TypedExpression> source_endpoints;
    std::map<std::pair<std::string, std::string>, TypedExpression> matched_endpoints;
    const auto method_domain = [&](const TypedExpression& marker) {
        const auto& clock = marker.operands[1].value;
        return marker.value == "negedge" ? falling_domain(clock) : clock;
    };
    const auto lower_methods = [&](const auto& self, TypedExpression& expression,
                                   const std::string& domain) -> void {
        if (expression.kind == "event_handoff" || expression.kind == "event_handoff_stage") {
            self(self, expression.operands[0], method_domain(expression));
            for (auto i = std::size_t{2}; i < expression.operands.size(); ++i)
                self(self, expression.operands[i], domain);
            return;
        }
        if (!is_event_sequence_method(expression)) {
            for (auto& operand : expression.operands) self(self, operand, domain);
            return;
        }
        const auto source = expression.operands.size() > 1 ? method_domain(expression) : domain;
        const bool triggered = expression.kind == "event_sequence_triggered";
        if (triggered && source != domain) {
            throw LoweringError(expression.location,
                "sequence .triggered requires the endpoint clock to match the consuming clock",
                frontend::InputDiagnosticKind::Unsupported);
        }
        const auto location = expression.location;
        auto sequence = std::move(expression.operands.front());
        const auto source_key = std::make_pair(source, expression_semantic_key(sequence));
        auto endpoint = source_endpoints.find(source_key);
        if (endpoint == source_endpoints.end()) {
            self(self, sequence, source);
            if (physical_clocks) sample_preponed(sample_preponed, sequence);
            const auto first_state = model.next_state_equations.size();
            const auto name = "__q3a_sequence_endpoint_" + std::to_string(source_endpoints.size());
            auto pulse = lower_event_sequence_endpoint(model, std::move(sequence), name, monitor_signals,
                                                       result.edge_signals.at(source));
            add_signal({name, 1, false, "internal", location});
            model.combinational_equations.push_back({name, 1, std::move(pulse), location});
            for (auto i = first_state; i < model.next_state_equations.size(); ++i)
                result.state_domains.emplace(model.next_state_equations[i].target, source);
            endpoint = source_endpoints.emplace(source_key,
                TypedExpression{"signal", name, 1, false, location, {}}).first;
        }
        if (triggered) {
            expression = endpoint->second;
            return;
        }
        const auto matched_key = std::make_pair(domain, endpoint->second.value);
        auto matched = matched_endpoints.find(matched_key);
        if (matched == matched_endpoints.end()) {
            const auto name = "__q3a_sequence_match_" + std::to_string(matched_endpoints.size());
            const TypedExpression pending{"signal", name, 1, false, location, {}};
            const TypedExpression no_destination_edge{"unary", "!", 1, false, location,
                {{"signal", result.edge_signals.at(domain), 1, false, location, {}}}};
            const TypedExpression retain{"binary", "&&", 1, false, location, {pending, no_destination_edge}};
            // A coincident source hit starts a new transfer. The destination
            // samples the previous transfer bit before this global update.
            add_signal({name, 1, false, "state", location});
            model.initial_values.emplace_back(name, 0, location);
            model.next_state_equations.push_back({name, 1,
                {"binary", "||", 1, false, location, {endpoint->second, retain}}, location});
            result.state_domains.emplace(name, kGlobalEventStep);
            matched = matched_endpoints.emplace(matched_key, pending).first;
        }
        expression = matched->second;
    };
    for (std::size_t index = 0; index < history_equations; ++index) {
        const auto& equation = model.next_state_equations[index];
        if (signals.at(equation.target).role != "history_data") continue;
        const auto& clock = result.state_domains.at(equation.target);
        const auto domain = result.falling_edge_states.count(equation.target) ? falling_domain(clock) : clock;
        // Resolving an endpoint can append monitor state and move the vector's storage.
        auto value = std::move(model.next_state_equations[index].expression);
        lower_methods(lower_methods, value, domain);
        model.next_state_equations[index].expression = std::move(value);
    }
    const auto discharge_guard = [&](TIRProperty& property) -> std::optional<TypedExpression> {
        if (!property.disable_iff) return std::nullopt;
        check_disable_input(check_disable_input, *property.disable_iff);
        lower_sampled_disable(lower_sampled_disable, *property.disable_iff);
        const auto& location = property.location;
        const auto name = "__q3a_disable_" + property.name;
        add_signal({name, 1, false, "internal", location});
        model.combinational_equations.push_back({name, 1, std::move(*property.disable_iff), location});
        property.disable_iff.reset();
        return TypedExpression{"signal", name, 1, false, location, {}};
    };

    if (liveness_target) {
        // Unrelated assertions impose no constraints. Avoid adding their free
        // observers to the reachable graph or exporting them in a witness.
        model.properties.erase(std::remove_if(model.properties.begin(), model.properties.end(),
            [&](const auto& property) {
                if (property.name == *liveness_target || !is_eventual_response(property)) return false;
                const auto& response = property.consequent->terms.front().predicate;
                if (response.kind != "event_handoff") return false;
                const auto& body = response.operands.front().kind;
                return body == "event_liveness_delay" || body == "event_liveness_weak" ||
                       body == "event_liveness_always" || body == "event_liveness_s_always";
            }), model.properties.end());
    }
    for (auto& property : model.properties) {
        if (checkpoint) checkpoint();
        const auto domain = property.falling_edge ? falling_domain(property.clock) : property.clock;
        const auto lower_sequence_methods = [&](TIRSequence& sequence) {
            const auto& first = sequence.terms.front().predicate;
            const auto sampling = first.kind == "event_handoff" ? method_domain(first) : domain;
            for (auto& term : sequence.terms) lower_methods(lower_methods, term.predicate, sampling);
            for (auto& transition : sequence.automaton.transitions)
                lower_methods(lower_methods, transition.predicate, sampling);
        };
        lower_sequence_methods(property.antecedent);
        if (property.consequent) lower_sequence_methods(*property.consequent);
        const auto take_handoffs = [&](TIRSequence& operand, std::vector<TypedExpression>& stages,
                                       std::string& end_domain) -> std::optional<std::string> {
            auto& first = operand.terms.front().predicate;
            if (first.kind != "event_handoff") return std::nullopt;
            const auto edge_of = [&](const TypedExpression& marker) {
                const auto& named = marker.operands[1].value;
                return marker.value == "negedge" ? falling_domain(named) : named;
            };
            const auto initial_domain = edge_of(first);
            end_domain = initial_domain;
            for (auto i = std::size_t{2}; i < first.operands.size(); ++i) {
                auto stage = std::move(first.operands[i]);
                end_domain = edge_of(stage);
                stage.operands[1].value = result.edge_signals.at(end_domain);
                if (physical_clocks) sample_preponed(sample_preponed, stage.operands[0]);
                stages.push_back(std::move(stage));
            }
            const auto unwrap = [](TypedExpression& expression) {
                if (expression.kind == "event_handoff") {
                    auto predicate = std::move(expression.operands[0]);
                    expression = std::move(predicate);
                }
            };
            unwrap(first);
            for (auto& transition : operand.automaton.transitions) unwrap(transition.predicate);
            return initial_domain;
        };
        std::vector<TypedExpression> source_stages;
        std::vector<TypedExpression> later_stages;
        std::string end_domain = domain;
        take_handoffs(property.antecedent, source_stages, end_domain);
        std::optional<std::string> destination;
        if (property.consequent) destination = take_handoffs(*property.consequent, later_stages, end_domain);
        if (is_eventual_response(property)) {
            const auto& location = property.location;
            if (property.kind != "assert" || !destination || !source_stages.empty() || !later_stages.empty() ||
                property.antecedent_history_guard_delay || property.consequent_history_guard_delay)
                throw LoweringError(location, "unsupported Event Mask liveness assertion operands",
                                    frontend::InputDiagnosticKind::Unsupported);
            const auto disabled = discharge_guard(property);
            TIRProperty trigger;
            trigger.name = property.name;
            trigger.kind = "cover";
            trigger.clock = property.clock;
            trigger.location = location;
            trigger.implication = "sequence";
            trigger.antecedent = std::move(property.antecedent);
            auto& response = property.consequent->terms.front().predicate;
            const bool always = response.kind == "event_liveness_always";
            const bool strong_always = response.kind == "event_liveness_s_always";
            const bool weak = response.kind == "event_liveness_weak";
            const bool timed_response = weak || always || strong_always || response.kind == "event_liveness_delay";
            unsigned long response_delay = 0;
            std::optional<unsigned long> response_deadline;
            if (timed_response) {
                response_delay = std::stoul(response.value);
                if (response.operands.size() == 2)
                    response_deadline = std::stoul(response.operands[1].value);
                auto predicate = std::move(response.operands.front());
                response = std::move(predicate);
            }
            if (physical_clocks) {
                for (auto& term : trigger.antecedent.terms) sample_preponed(sample_preponed, term.predicate);
                for (auto& edge : trigger.antecedent.automaton.transitions)
                    sample_preponed(sample_preponed, edge.predicate);
                sample_preponed(sample_preponed, response);
            }
            const auto first_state = model.next_state_equations.size();
            lower_sequence_monitor(model, trigger, monitor_signals, 128, result.edge_signals.at(domain));
            for (auto i = first_state; i < model.next_state_equations.size(); ++i) {
                auto& equation = model.next_state_equations[i];
                if (disabled) {
                    const auto width = equation.target_width;
                    equation.expression = {"conditional", "?:", width, false, location,
                        {*disabled, {"literal", "'0", width, false, location, {}}, std::move(equation.expression)}};
                }
                result.state_domains.emplace(equation.target, disabled ? kGlobalEventStep : domain);
            }
            property.antecedent = std::move(trigger.antecedent);
            const TypedExpression edge{"signal", result.edge_signals.at(*destination), 1, false, location, {}};
            auto& request = property.antecedent.terms.front().predicate;
            auto discharge = disabled;
            if (timed_response) {
                const auto prefix = "__q3a_liveness_" + property.name;
                const auto add_state = [&](const std::string& name, std::size_t width) {
                    add_signal({name, width, false, "state", location});
                    model.initial_values.emplace_back(name, PackedValue(width, 0), location);
                    result.state_domains.emplace(name, kGlobalEventStep);
                    return TypedExpression{"signal", name, width, false, location, {}};
                };
                const auto update = [&](const TypedExpression& state, TypedExpression next) {
                    model.next_state_equations.push_back({state.value, state.width, std::move(next), location});
                };
                const auto logical = [&](std::string op, TypedExpression lhs, TypedExpression rhs) {
                    return TypedExpression{"binary", std::move(op), 1, false, location,
                        {std::move(lhs), std::move(rhs)}};
                };
                const auto not_set = [&](TypedExpression value) {
                    return TypedExpression{"unary", "!", 1, false, location, {std::move(value)}};
                };
                const auto select = prefix + "_select";
                add_signal({select, 1, false, "input", location});
                const auto chosen = add_state(prefix + "_chosen", 1);
                // A free selector observes one attempt per execution. Any failing attempt
                // can be selected even when younger attempts continually arrive.
                request = logical("&&", std::move(request), logical("&&", not_set(chosen),
                    {"signal", select, 1, false, location, {}}));
                if (disabled) request = logical("&&", not_set(*disabled), std::move(request));
                update(chosen, logical("||", chosen, request));

                const auto saturation = response_deadline ? *response_deadline + 1 : response_delay;
                std::size_t width = 1;
                for (auto limit = saturation >> 1; limit != 0; limit >>= 1) ++width;
                const auto age = add_state(prefix + "_age", width);
                const auto constant = [&](unsigned long value) {
                    return TypedExpression{"literal", std::to_string(width) + "'d" + std::to_string(value),
                        width, false, location, {}};
                };
                auto saturated = logical("==", age, constant(saturation));
                auto mature = saturated;
                if (response_deadline) {
                    auto before_expiry = not_set(saturated);
                    mature = logical("&&", logical(">=", age, constant(response_delay)), before_expiry);
                    // An asynchronous abort before or at the deadline discharges
                    // the attempt. A later abort cannot erase a completed miss.
                    if (discharge) discharge = logical("&&", *discharge, std::move(before_expiry));
                }
                const auto strict = property.implication == "nonoverlapped-eventual";
                auto active = strict ? chosen : logical("||", chosen, request);
                if (response_delay == 0 && strict) mature = logical("&&", chosen, std::move(mature));
                auto advance = logical("&&", edge, logical("&&", active, not_set(saturated)));
                TypedExpression increment{"binary", "+", width, false, location, {age, constant(1)}};
                update(age, {"conditional", "?:", width, false, location, {advance, std::move(increment), age}});
                property.implication = "overlapped-eventual";
                if (always || strong_always) {
                    const auto in_window = logical("&&", active, std::move(mature));
                    auto bad_sample = logical("&&", edge, logical("&&", in_window, not_set(response)));
                    if (discharge) bad_sample = logical("&&", not_set(*discharge), std::move(bad_sample));
                    if (always) {
                        if (discharge) {
                            const auto aborted = add_state(prefix + "_aborted", 1);
                            auto abort_now = logical("&&", *discharge, logical("||", chosen, request));
                            update(aborted, logical("||", aborted, std::move(abort_now)));
                            bad_sample = logical("&&", not_set(aborted), std::move(bad_sample));
                        }
                        request = std::move(bad_sample);
                        response = {"literal", "1'b0", 1, false, location, {}};
                        discharge.reset();
                    } else {
                        const auto failed = add_state(prefix + "_failed", 1);
                        update(failed, logical("||", failed, std::move(bad_sample)));
                        response = logical("&&", logical("&&", in_window,
                            logical("==", age, constant(*response_deadline))),
                            logical("&&", not_set(failed), std::move(response)));
                        if (discharge) discharge = logical("&&", *discharge, not_set(failed));
                    }
                } else {
                    response = logical("&&", std::move(mature), std::move(response));
                }
                if (weak) {
                    // Weak eventually has a finite bad prefix only if the final
                    // destination tick exists and no eligible response occurred.
                    const auto satisfied = add_state(prefix + "_satisfied", 1);
                    auto accepted = logical("&&", edge, response);
                    if (discharge) accepted = logical("||", *discharge, std::move(accepted));
                    accepted = logical("&&", logical("||", chosen, request), std::move(accepted));
                    update(satisfied, logical("||", satisfied, accepted));
                    request = logical("&&", logical("&&", std::move(advance),
                        logical("==", age, constant(*response_deadline))),
                        not_set(logical("||", satisfied, std::move(accepted))));
                    response = {"literal", "1'b0", 1, false, location, {}};
                    discharge.reset();
                }
                // Strong eventual starts at the source match, so starvation
                // leaves the obligation pending even before the window opens.
            }
            response = {"binary", "&&", 1, false, location, {edge, std::move(response)}};
            if (disabled && !timed_response) {
                TypedExpression enabled{"unary", "!", 1, false, location, {*disabled}};
                request = {"binary", "&&", 1, false, location, {std::move(enabled), std::move(request)}};
            }
            if (discharge) response = {"binary", "||", 1, false, location, {std::move(*discharge), std::move(response)}};
            if (disabled || timed_response) build_sva_sequence_automaton(property.antecedent);
            build_sva_sequence_automaton(*property.consequent);
            property.clock = kGlobalEventStep;
            result.property_domains.emplace(property.name, domain);
            continue;
        }
        const bool handoff = destination.has_value() || !source_stages.empty();
        const auto contains_async = [](const TIRSequence& operand, bool rejection) {
            const auto has_abort = [&](const auto& self, const TypedExpression& expression) -> bool {
                if (expression.kind == "event_asynchronous_abort" && !rejection) return true;
                if (expression.kind == "event_abort_condition" && expression.value == "reject_on") return true;
                return std::any_of(expression.operands.begin(), expression.operands.end(),
                    [&](const auto& child) { return self(self, child); });
            };
            return std::any_of(operand.terms.begin(), operand.terms.end(),
                [&](const auto& term) { return has_abort(has_abort, term.predicate); });
        };
        const auto any_async = [&](bool rejection) {
            return contains_async(property.antecedent, rejection) ||
                (property.consequent && contains_async(*property.consequent, rejection));
        };
        const bool asynchronous = any_async(false);
        const bool global_verdict = property.kind != "cover" &&
            ((asynchronous && any_async(true)) ||
             !later_stages.empty() || (!property.consequent && !source_stages.empty()));
        result.property_domains.emplace(property.name, global_verdict ? kGlobalEventStep : end_domain);
        auto& sequence = property.antecedent;
        if (physical_clocks) {
            for (auto* operand : {&sequence, property.consequent ? &*property.consequent : nullptr}) {
                if (!operand) continue;
                for (auto& term : operand->terms) sample_preponed(sample_preponed, term.predicate);
                for (auto& transition : operand->automaton.transitions)
                    sample_preponed(sample_preponed, transition.predicate);
            }
        }
        const auto& location = property.location;
        const auto disabled = discharge_guard(property);
        const auto gate = [&](TypedExpression predicate, bool cover) {
            if (!disabled) return predicate;
            if (!cover) {
                return TypedExpression{"binary", "||", 1, false, location, {*disabled, std::move(predicate)}};
            }
            TypedExpression enabled{"unary", "!", 1, false, location, {*disabled}};
            return TypedExpression{"binary", "&&", 1, false, location, {std::move(enabled), std::move(predicate)}};
        };
        const auto& first_predicate = sequence.terms.front().predicate.kind;
        if (handoff || property.consequent || !is_same_sample_sequence(sequence) ||
            first_predicate == "event_sequence_composition" ||
            first_predicate == "event_occurrence_repetition" || first_predicate == "event_counted_group" ||
            first_predicate == "event_capture_implication" || first_predicate == "event_negated_strong" ||
            first_predicate == "event_sequence_strength" || first_predicate == "event_synchronous_abort" ||
            first_predicate == "event_asynchronous_abort" || first_predicate == "event_property_if" ||
            first_predicate == "event_property_implies" || first_predicate == "event_property_until") {
            property.clock = kGlobalEventStep;
            const auto start = model.next_state_equations.size();
            std::string pending;
            if (handoff) {
                const std::string_view destination_event = destination
                    ? std::string_view(result.edge_signals.at(*destination)) : std::string_view{};
                lower_clock_handoff_monitor(model, property, monitor_signals, result.edge_signals.at(domain),
                                            destination_event, pending, later_stages, source_stages);
            } else {
                lower_sequence_monitor(model, property, monitor_signals, 128, result.edge_signals.at(domain), &pending,
                                       cnf_encoding == "compact-v4" || cnf_encoding == "compact-v5" ||
                                       cnf_encoding == "compact-v6" || cnf_encoding == "compact-v7");
            }
            if (disabled) {
                auto& lowered = property.antecedent;
                auto predicate = gate(std::move(lowered.terms.front().predicate), property.kind == "cover");
                lowered.terms.front().predicate = predicate;
                lowered.automaton.transitions.front().predicate = std::move(predicate);
                if (!pending.empty()) {
                    const auto name = "__q3a_pending_enabled_" + property.name;
                    add_signal({name, 1, false, "internal", location});
                    model.combinational_equations.push_back({name, 1,
                        gate({"signal", pending, 1, false, location, {}}, true), location});
                    pending = name;
                }
            }
            if (!pending.empty()) result.pending_at_boundary.emplace(property.name, std::move(pending));
            for (std::size_t i = start; i < model.next_state_equations.size(); ++i) {
                auto& equation = model.next_state_equations[i];
                if (disabled) {
                    // Abort between clock events too. The reset is outside
                    // the monitor's sample-enable hold mux.
                    const auto width = equation.target_width;
                    equation.expression = {"conditional", "?:", width, false, location,
                        {*disabled, {"literal", "'0", width, false, location, {}}, std::move(equation.expression)}};
                }
                result.state_domains.emplace(equation.target, handoff || asynchronous ? kGlobalEventStep : domain);
            }
            continue;
        }
        auto predicate = std::move(sequence.terms.front().predicate);
        for (std::size_t index = 1; index < sequence.terms.size(); ++index) {
            auto term = std::move(sequence.terms[index].predicate);
            predicate = {"binary", "&&", 1, false, property.location, {std::move(predicate), std::move(term)}};
        }
        TypedExpression event{"signal", result.edge_signals.at(domain), 1, false, property.location, {}};
        const char* operation = "&&";
        if (property.kind != "cover") {
            event = {"unary", "!", 1, false, property.location, {std::move(event)}};
            operation = "||";
        }
        predicate = {"binary", operation, 1, false, property.location, {std::move(event), std::move(predicate)}};
        predicate = gate(std::move(predicate), property.kind == "cover");
        sequence.terms = {{0, 1, 1, predicate, property.location}};
        sequence.automaton = {2, 0, 1, {{0, 1, 0, 1, 1, std::move(predicate), property.location}}};
        sequence.path_lengths = {1};
        property.clock = kGlobalEventStep;
    }
    // Cross witness attribution must use the same pre-edge veto as the cover predicate.
    for (auto& cross : model.coverage_crosses) {
        for (auto& veto : cross.tuple_vetoes) {
            const auto sampled = preponed_signals.find(veto);
            if (sampled != preponed_signals.end()) veto = sampled->second;
        }
    }
    for (auto& guard : model.history_guards) guard.clock = kGlobalEventStep;
    for (const auto& state : result.falling_edge_states) {
        auto& domain = result.state_domains.at(state);
        domain = falling_domain(domain);
    }
    model.semantic_profile = frontend::is_event_mask_synthesis_profile(design.profile_id)
        ? design.profile_id : kFreeEventMaskProfile;
    model.clocks.assign(1, kGlobalEventStep);
    materialize_symbolic_writes(model, result);
    return result;
}

} // namespace q3a::lowering
