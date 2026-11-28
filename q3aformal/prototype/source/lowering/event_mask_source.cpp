#include "event_mask_source.hpp"
#include "state_transition.hpp"
#include "sequence_monitor.hpp"

#include <algorithm>
#include <set>

namespace q3a::lowering {
namespace {

const TypedExpression* first_clock_read(const TypedExpression& expression,
                                       const std::set<std::string>& clocks) {
    if (expression.kind == "signal" && clocks.count(expression.value)) return &expression;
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

void resolve_reset_aliases(EventMaskModel& model, const std::set<std::string>& clocks,
    const std::map<std::string, TIRSignal>& signals) {
    std::map<std::string, const TypedExpression*> definitions;
    for (const auto& equation : model.transition.combinational_equations) {
        definitions.emplace(equation.target, &equation.expression);
    }
    std::map<std::string, std::string> resolved;
    for (auto& [target, reset] : model.async_resets) {
        auto [entry, inserted] = resolved.try_emplace(reset.signal, reset.signal);
        if (inserted) {
            std::set<std::string> visited;
            auto& name = entry->second;
            while (signals.at(name).role != "input") {
                const auto definition = definitions.find(name);
                if (!visited.insert(name).second || definition == definitions.end() ||
                    definition->second->kind != "signal" || definition->second->width != 1 ||
                    !signals.count(definition->second->value)) {
                    throw LoweringError(signals.at(name).location,
                        "asynchronous reset must resolve to a one-bit input through direct wire aliases",
                        frontend::InputDiagnosticKind::Unsupported);
                }
                name = definition->second->value;
            }
            if (signals.at(name).width != 1 || clocks.count(name)) {
                throw LoweringError(signals.at(name).location,
                    "asynchronous reset must resolve to a distinct one-bit non-clock input",
                    frontend::InputDiagnosticKind::Unsupported);
            }
        }
        reset.signal = entry->second;
    }
}

// Resolve identity aliases without erasing the one-bit clock image.
const TypedExpression& clock_expression(const TypedExpression& source,
    const std::map<std::string, const TypedExpression*>& definitions) {
    auto* value = &source;
    for (;;) {
        if (value->kind == "assignment_resize" && value->width == 1 && value->operands.front().width == 1) {
            value = &value->operands.front();
        } else if (value->kind == "signal" && definitions.count(value->value)) {
            value = definitions.at(value->value);
        } else {
            return *value;
        }
    }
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
    const auto is_clock = [&](const auto& self, const TypedExpression& input) -> bool {
        const auto& clock = clock_expression(input, definitions);
        if (clock.width != 1) return false;
        if (clock.kind == "signal" && signals.at(clock.value).role == "input") {
            roots.insert(clock.value);
            return true;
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
            if (self(self, clock.operands[side]) && stable(stable, gate.operands[1])) return true;
        }
        return false;
    };
    for (const auto& domain : model.transition.clocks) {
        const auto& clock = signals.at(domain);
        if (clock.role == "input") continue;
        TypedExpression expression{"signal", domain, 1, false, clock.location, {}};
        if (!is_clock(is_clock, expression)) {
            throw LoweringError(clock.location, "derived clock requires a direct alias or a low-transparent "
                "latch-and clock gate with data independent of edge-triggered state: " + domain,
                frontend::InputDiagnosticKind::Unsupported);
        }
    }
    for (const auto& root : roots) {
        if (std::find(model.transition.clocks.begin(), model.transition.clocks.end(), root) ==
            model.transition.clocks.end()) model.transition.clocks.push_back(root);
    }
}

void materialize_invalid_reads(EventMaskModel& event_model) {
    auto& model = event_model.transition;
    std::map<std::pair<std::string, std::string>, std::string> choices;
    std::set<std::string> names;
    for (const auto& signal : model.signals) names.insert(signal.name);
    const auto replace = [&](const auto& self, TypedExpression& expression) -> void {
        for (auto& operand : expression.operands) self(self, operand);
        const bool packed = expression.kind == "packed_invalid";
        const bool undriven = expression.kind == "undriven_packed";
        if (!packed && !undriven && expression.kind != "memory_invalid") return;
        const auto key = std::make_pair(expression.value, packed || undriven
            ? expression_semantic_key(expression)
            : expression_semantic_key(expression.operands.front()));
        auto [entry, added] = choices.try_emplace(key);
        if (added) {
            const auto prefix = undriven ? "__q3a_undriven_packed_"
                : packed ? "__q3a_packed_invalid_" : "__q3a_memory_invalid_";
            entry->second = prefix + std::to_string(choices.size());
            if (!names.insert(entry->second).second) {
                throw LoweringError(expression.location, "invalid-read input name conflicts with RTL");
            }
            model.signals.emplace_back(entry->second, expression.width, expression.is_signed, "input", expression.location);
            if (undriven) {
                event_model.undriven_packed.push_back({expression.value, entry->second,
                    std::stoull(expression.operands.front().value), expression.width, expression.location});
            }
        }
        expression.kind = "signal";
        expression.value = entry->second;
        expression.operands.clear();
    };
    for (auto* equations : {&model.combinational_equations, &model.next_state_equations}) {
        for (auto& equation : *equations) replace(replace, equation.expression);
    }
    const auto sequence = [&](TIRSequence& value) {
        for (auto& term : value.terms) replace(replace, term.predicate);
        for (auto& transition : value.automaton.transitions) replace(replace, transition.predicate);
    };
    for (auto& property : model.properties) {
        if (property.disable_iff) replace(replace, *property.disable_iff);
        sequence(property.antecedent);
        if (property.consequent) sequence(*property.consequent);
    }
}

} // namespace

EventMaskModel lower_free_event_mask(const std::vector<frontend::SyntaxUnit>& units,
                                    const elaboration::ElaborationResult& design, std::string_view cnf_encoding) {
    EventMaskModel result;
    auto& model = result.transition;
    auto packed_reads = PackedReadEncoding::Legacy;
    if (cnf_encoding == "compact-v5") packed_reads = PackedReadEncoding::Complete;
    if (cnf_encoding == "compact-v6") packed_reads = PackedReadEncoding::Checked;
    model = lower_event_domain_equations(units, design, result, packed_reads);
    model.cnf_encoding = cnf_encoding;
    materialize_invalid_reads(result);
    if (model.clocks.empty() || model.next_state_equations.size() != result.state_domains.size()) {
        throw std::invalid_argument("event-mask RTL needs clocked state with a unique owner per equation");
    }
    std::map<std::string, TIRSignal> signals;
    for (const auto& signal : model.signals) signals.emplace(signal.name, signal);
    const bool derived_clocks = std::any_of(model.clocks.begin(), model.clocks.end(),
        [&](const auto& clock) { return signals.at(clock).role != "input"; });
    if (derived_clocks) validate_derived_clocks(result, signals);
    const std::set<std::string> clocks(model.clocks.begin(), model.clocks.end());
    const auto* clock_read = first_clock_read(model, clocks);
    if (clock_read && design.profile_id != frontend::kEventMaskSynthesisProfile) {
        throw LoweringError(clock_read->location,
            "event-mask clock cannot also be read as data: " + clock_read->value,
            frontend::InputDiagnosticKind::Unsupported);
    }

    resolve_reset_aliases(result, clocks, signals);
    if (signals.count(kGlobalEventStep)) {
        throw std::invalid_argument("the global event step name conflicts with an RTL signal");
    }
    const bool physical_clocks = derived_clocks || clock_read != nullptr;
    if (!physical_clocks) {
        model.signals.erase(std::remove_if(model.signals.begin(), model.signals.end(),
            [&](const auto& signal) { return clocks.count(signal.name) != 0; }), model.signals.end());
    }
    std::map<std::string, std::size_t> definitions;
    if (physical_clocks || std::any_of(model.properties.begin(), model.properties.end(),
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
        if (expression.kind == "signal" && expression.value != domain && reads_clock(reads_clock, expression)) {
            throw LoweringError(expression.location,
                "clock-dependent RTL state must read its own clock directly; sampling another clock or "
                "combinational clock logic requires a delta-cycle model: " + expression.value,
                frontend::InputDiagnosticKind::Unsupported);
        }
        for (const auto& operand : expression.operands) self(self, operand, domain);
    };
    std::map<std::string, TIRSignal> reset_history;
    for (auto& equation : model.next_state_equations) {
        const auto& domain = result.state_domains.at(equation.target);
        const auto& location = equation.location;
        if (physical_clocks) {
            if (signals.at(equation.target).role == "history_data")
                sample_preponed(sample_preponed, equation.expression);
            else if (!derived_clocks || domain != kGlobalEventStep)
                check_rtl_clock_reads(check_rtl_clock_reads, equation.expression, domain);
        }
        if (domain == kGlobalEventStep) continue;
        TypedExpression enable{"signal", result.edge_signals.at(domain), 1, false,
            signals.at(domain).location, {}};
        const auto found = result.async_resets.find(equation.target);
        if (found != result.async_resets.end()) {
            const auto& reset = found->second;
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
        equation = sampled_assignment(signals.at(equation.target), std::move(enable),
                                      std::move(equation.expression), location);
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
        model.next_state_equations.push_back({history.name, 1,
            TypedExpression{"signal", input, 1, false, location, {}}, location});
        result.state_domains.emplace(history.name, kGlobalEventStep);
        model.signals.push_back(std::move(history));
    }
    std::set<std::string> checked_disable_inputs;
    const auto check_disable_input = [&](const auto& self, const TypedExpression& expression) -> void {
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
    std::size_t monitor_signals = 0;
    for (auto& property : model.properties) {
        const auto domain = property.clock;
        result.property_domains.emplace(property.name, domain);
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
        std::optional<TypedExpression> disabled;
        if (property.disable_iff) {
            // The supported guards settle from inputs without a post-NBA
            // RTL state update changing the observed disable condition.
            check_disable_input(check_disable_input, *property.disable_iff);
            const auto name = "__q3a_disable_" + property.name;
            add_signal({name, 1, false, "internal", location});
            model.combinational_equations.push_back({name, 1, std::move(*property.disable_iff), location});
            property.disable_iff.reset();
            disabled = TypedExpression{"signal", name, 1, false, location, {}};
        }
        const auto gate = [&](TypedExpression predicate, bool cover) {
            if (!disabled) return predicate;
            if (!cover) {
                return TypedExpression{"binary", "||", 1, false, location, {*disabled, std::move(predicate)}};
            }
            TypedExpression enabled{"unary", "!", 1, false, location, {*disabled}};
            return TypedExpression{"binary", "&&", 1, false, location, {std::move(enabled), std::move(predicate)}};
        };
        if (property.consequent || !is_same_sample_sequence(sequence)) {
            property.clock = kGlobalEventStep;
            const auto start = model.next_state_equations.size();
            std::string pending;
            lower_sequence_monitor(model, property, monitor_signals, 128, result.edge_signals.at(domain), &pending,
                                   cnf_encoding == "compact-v4" || cnf_encoding == "compact-v5" ||
                                   cnf_encoding == "compact-v6");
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
                result.state_domains.emplace(equation.target, domain);
            }
            continue;
        }
        auto predicate = std::move(sequence.terms.front().predicate);
        for (std::size_t index = 1; index < sequence.terms.size(); ++index) {
            auto term = std::move(sequence.terms[index].predicate);
            predicate = {"binary", "&&", 1, false, property.location, {std::move(predicate), std::move(term)}};
        }
        TypedExpression event{"signal", result.edge_signals.at(property.clock), 1, false, property.location, {}};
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
    for (auto& guard : model.history_guards) guard.clock = kGlobalEventStep;
    model.semantic_profile = design.profile_id == frontend::kEventMaskSynthesisProfile
        ? frontend::kEventMaskSynthesisProfile : kFreeEventMaskProfile;
    model.clocks.assign(1, kGlobalEventStep);
    return result;
}

} // namespace q3a::lowering
