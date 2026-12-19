#include "source.hpp"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <set>
#include <stdexcept>
#include <utility>

namespace q3a::four_state {
namespace {

using lowering::TypedExpression;

Word scalar(Logic value) {
    const auto code = static_cast<unsigned>(value);
    return Word(1, code >> 1, code & 1);
}

Logic invert(Logic value) {
    if (value == Logic::Zero) return Logic::One;
    if (value == Logic::One) return Logic::Zero;
    return Logic::X;
}

[[noreturn]] void unsupported(const TypedExpression& expression) {
    throw lowering::LoweringError(expression.location,
        "operator outside the four-state combinational profile: " + expression.kind + " " + expression.value,
        frontend::InputDiagnosticKind::Unsupported);
}

bool ready(const TypedExpression& expression, const std::set<std::string>& available) {
    if (expression.kind == "signal" || expression.kind == "history_ref") return available.count(expression.value) != 0;
    for (const auto& operand : expression.operands) {
        if (!ready(operand, available)) return false;
    }
    return true;
}

Word evaluate(const TypedExpression& expression, const Frame& frame) {
    const auto& operands = expression.operands;
    const auto width = static_cast<unsigned>(expression.width);
    const auto& kind = expression.kind;
    const auto& op = expression.value;
    const auto operand = [&](std::size_t index) { return evaluate(operands.at(index), frame); };
    if (kind == "signal" || kind == "history_ref") return frame.at(op);
    if (kind == "literal" || kind == "constant") return decode_literal(expression);
    if (kind == "isunknown") return Word(1, 0, operand(0).meta().any());
    if (kind == "bit_vector_function") {
        const auto value = operand(0);
        const auto count = (value.data() & ~value.meta()).count_ones();
        if (op == "$countones") return Word(32, 0, count);
        if (op == "$onehot") return Word(1, 0, count == 1);
        if (op == "$onehot0") return Word(1, 0, count <= 1);
        unsupported(expression);
    }
    if (kind == "assignment_resize") return operand(0).resized(width, operands.at(0).is_signed);
    if (kind == "indexed_bit" || kind == "indexed_part" || kind == "indexed_element") {
        const auto& source = operands.front();
        const auto temporary = source.kind == "signal" || source.kind == "history_ref"
            ? std::optional<Word>{} : std::optional<Word>{operand(0)};
        const auto& value = temporary ? *temporary : frame.at(source.value);
        const auto base = operand(1);
        const frontend::PackedBounds bounds{std::stoll(operands.at(2).value), std::stoll(operands.at(3).value)};
        lowering::PackedValue meta(width, 0), data(width, 0);
        const auto lower = std::min(bounds.first, bounds.second);
        const auto upper = std::max(bounds.first, bounds.second);
        const auto stride = kind == "indexed_element" ? width :
            (operands.size() == 5 ? static_cast<unsigned>(std::stoul(operands.at(4).value)) : 1U);
        if (stride == 0 || width % stride != 0 || value.width() % stride != 0)
            throw std::invalid_argument("invalid packed element width");
        for (unsigned bit = 0; bit < width; ++bit) {
            const auto delta = indexed_result_delta(bounds.first >= bounds.second, op != "-:",
                width / stride, bit / stride);
            const auto index = offset_packed_index(base, operands.at(1).is_signed, delta);
            if (!index || *index < lower || *index > upper) {
                meta.set_bit(bit);
                continue;
            }
            const auto element = frontend::resolve_packed_select(bounds, value.width() / stride, *index, std::nullopt);
            const auto offset = element.offset * stride + bit % stride;
            const auto selected = value.slice(static_cast<unsigned>(offset), 1);
            if (selected.meta().any()) meta.set_bit(bit);
            if (selected.data().any()) data.set_bit(bit);
        }
        return Word(width, std::move(meta), std::move(data));
    }
    if (kind == "select") {
        const auto offset = operand(1);
        if (offset.meta().any() || !offset.data().fits(64) ||
            offset.data().to_uint64() >= lowering::PackedValue::max_storage_width) unsupported(expression);
        const auto low = static_cast<unsigned>(offset.data().to_uint64());
        const auto& source = operands.front();
        if (source.kind == "signal" || source.kind == "history_ref") {
            return frame.at(source.value).slice(low, width);
        }
        return operand(0).slice(low, width);
    }
    if (kind == "casez_match" && op == "four-state-z-wildcard") {
        return Word(1, 0, case_match(operand(0), operand(1), CaseMode::ZWildcard));
    }
    if (kind == "casex_match" && op == "four-state-xz-wildcard") {
        return Word(1, 0, case_match(operand(0), operand(1), CaseMode::XZWildcard));
    }
    if (kind == "concatenation") {
        if (operands.size() <= 2 && width <= Word::max_width) {
            auto high = operand(0);
            if (operands.size() == 1) return high;
            return concatenate(std::move(high), operand(1));
        }
        if (width == 0 || width > lowering::PackedValue::max_storage_width) unsupported(expression);
        lowering::PackedValue meta(width, 0), data(width, 0);
        auto offset = width;
        for (std::size_t index = 0; index < operands.size(); ++index) {
            const auto part = operand(index);
            if (part.width() > offset) unsupported(expression);
            offset -= part.width();
            for (unsigned bit = 0; bit < part.width(); ++bit) {
                if (part.meta().bit(bit)) meta.set_bit(offset + bit);
                if (part.data().bit(bit)) data.set_bit(offset + bit);
            }
        }
        if (offset != 0) unsupported(expression);
        return Word::storage(width, std::move(meta), std::move(data));
    }
    if (kind == "conditional") {
        if (op == "if") return operand(truth(operand(0)) == Logic::One ? 1 : 2);
        const auto signed_branches = operands.at(1).is_signed && operands.at(2).is_signed;
        return conditional(operand(0), operand(1).resized(width, signed_branches),
                           operand(2).resized(width, signed_branches));
    }
    if (kind == "unary") {
        if (op == "+") return operand(0).resized(width, operands.at(0).is_signed);
        if (op == "~") return bit_not(operand(0).resized(width, operands.at(0).is_signed));
        if (op == "!") return scalar(logical_not(operand(0)));
        if (op == "-") {
            return add_subtract(Word(width, 0, 0), operand(0).resized(width, operands.at(0).is_signed), true);
        }
        if (frontend::is_reduction_operator(op)) {
            const auto value = operand(0);
            const auto result = op == "&" || op == "~&" ? reduce_and(value) :
                op == "|" || op == "~|" ? reduce_or(value) : reduce_xor(value);
            return scalar(op.size() == 1 ? result : invert(result));
        }
        unsupported(expression);
    }
    if (kind == "binary") {
        const auto a = operand(0);
        const auto b = operand(1);
        if (op == "&&") return scalar(logical_and(a, b));
        if (op == "||") return scalar(logical_or(a, b));
        if (frontend::is_shift_operator(op)) {
            const auto direction = op.front() == '<' ? Shift::Left :
                op == ">>>" && expression.is_signed ? Shift::ArithmeticRight : Shift::Right;
            return shift(a.resized(width, expression.is_signed), b, direction);
        }
        const bool bitwise = op == "&" || op == "|" || op == "^" || op == "~^" || op == "^~";
        const bool arithmetic = op == "+" || op == "-" || op == "*" || op == "/" || op == "%";
        const auto common = bitwise || arithmetic ? width : std::max(a.width(), b.width());
        const bool sign_extend = operands.at(0).is_signed && operands.at(1).is_signed;
        const auto left = a.resized(common, sign_extend);
        const auto right = b.resized(common, sign_extend);
        if (op == "*") return multiply(left, right);
        if (op == "/" || op == "%") return divide(left, right, sign_extend, op == "%");
        if (arithmetic) return add_subtract(left, right, op == "-");
        if (op == "<") return scalar(less_than(left, right, sign_extend));
        if (op == ">") return scalar(less_than(right, left, sign_extend));
        if (op == "<=") return scalar(invert(less_than(right, left, sign_extend)));
        if (op == ">=") return scalar(invert(less_than(left, right, sign_extend)));
        if (op == "&") return bit_and(left, right);
        if (op == "|") return bit_or(left, right);
        if (op == "^") return bit_xor(left, right);
        if (op == "~^" || op == "^~") return bit_not(bit_xor(left, right));
        if (op == "==?") return scalar(wildcard_equal(left, right));
        if (op == "!=?") return scalar(invert(wildcard_equal(left, right)));
        if (op == "==") return scalar(equal(left, right));
        if (op == "!=") return scalar(invert(equal(left, right)));
        if (op == "===") return Word(1, 0, case_match(left, right));
        if (op == "!==") return Word(1, 0, !case_match(left, right));
    }
    unsupported(expression);
}

lowering::PackedValue decimal(std::string_view text, unsigned width) {
    if (!text.empty() && text.front() == '-') {
        std::int64_t value = 0;
        const auto end = text.data() + text.size();
        const auto result = std::from_chars(text.data(), end, value);
        if (result.ec == std::errc{} && result.ptr == end) {
            return lowering::PackedValue::from_signed(width, value);
        }
        throw std::invalid_argument("invalid signed decimal value in four-state literal");
    }
    return lowering::PackedValue::parse_unsigned(std::max(64U, width), text, 10).resized(width);
}

} // namespace

void require_combinational_project(const std::vector<frontend::SyntaxUnit>& units,
                                   const elaboration::ElaboratedModule& top, bool sampled, bool assertions) {
    std::map<std::string, const frontend::ParsedModule*> modules;
    for (const auto& unit : units) {
        if (!unit.binds.empty() || !unit.standalone_checks.empty() || !unit.standalone_declarations.empty()) {
            throw std::invalid_argument("standalone assertions and binds are outside the four-state evaluator");
        }
        for (const auto& candidate : unit.modules) {
            auto [entry, inserted] = modules.emplace(candidate.name, &candidate);
            if (!inserted) entry->second = nullptr;
        }
    }
    const auto supported = [](const auto& self, const frontend::StatementSyntax& statement, bool sequential) -> bool {
        using frontend::StatementKind;
        if (statement.kind == StatementKind::Assignment) return statement.nonblocking == sequential;
        // The lowerer checks task timing, copy-out destinations, and definite assignment.
        if (statement.kind == StatementKind::TaskCall) return true;
        const auto nested = [&](const auto& child) { return self(self, child, sequential); };
        if (statement.kind == StatementKind::Case || statement.kind == StatementKind::CaseZ ||
            statement.kind == StatementKind::CaseX) {
            return std::all_of(statement.case_items.begin(), statement.case_items.end(), [&](const auto& arm) {
                return std::all_of(arm.statements.begin(), arm.statements.end(), nested);
            });
        }
        // The lowerer evaluates loop controls statically and enforces its expansion budget.
        if (statement.kind != StatementKind::If && statement.kind != StatementKind::Block &&
            statement.kind != StatementKind::For) return false;
        return std::all_of(statement.body.begin(), statement.body.end(), nested) &&
            std::all_of(statement.else_body.begin(), statement.else_body.end(), nested);
    };
    const auto logic = [](const auto& signal) { return signal.type == frontend::ScalarType::Logic; };
    const auto variable = [&](const auto& signal) {
        return logic(signal) || signal.type == frontend::ScalarType::Integer;
    };
    bool has_clocked_process = false;
    const auto static_generate = [&](const auto& self, const frontend::GenerateSyntax& item) -> bool {
        using frontend::GenerateKind;
        if (item.kind == GenerateKind::Instance) return true;
        if (item.kind == GenerateKind::Other) {
            if (item.property_check && !assertions) return false;
            if (item.process) {
                const bool clocked = item.process->kind == frontend::ProcessKind::AlwaysFF;
                if ((clocked ? !sampled : item.process->kind != frontend::ProcessKind::AlwaysComb) ||
                    !supported(supported, item.process->body, clocked)) return false;
                has_clocked_process |= clocked;
            }
            return std::all_of(item.declarations.begin(), item.declarations.end(), variable);
        }
        if (item.kind != GenerateKind::Block && item.kind != GenerateKind::Conditional &&
            item.kind != GenerateKind::Case && item.kind != GenerateKind::Loop) return false;
        const auto nested = [&](const auto& child) { return self(self, child); };
        return std::all_of(item.body.begin(), item.body.end(), nested) &&
            std::all_of(item.else_body.begin(), item.else_body.end(), nested);
    };
    std::set<std::string> active_modules{top.name};
    const auto collect_instances = [&](const auto& self, const auto& instances) -> void {
        for (const auto& instance : instances) {
            active_modules.insert(instance.module_type);
            self(self, instance.child_instances);
        }
    };
    collect_instances(collect_instances, top.instances);
    for (const auto& name : active_modules) {
        const auto found = modules.find(name);
        if (found == modules.end() || !found->second) {
            throw std::invalid_argument("four-state module must resolve uniquely: " + name);
        }
        const auto& module = *found->second;
        if (!module.memories.empty() || !std::all_of(module.generate_items.begin(), module.generate_items.end(),
                [&](const auto& item) { return static_generate(static_generate, item); }) ||
            (!assertions && (!module.property_checks.empty() || !module.property_declarations.empty() ||
                             !module.sequence_declarations.empty()))) {
            throw std::invalid_argument("unsupported four-state memory, generate, or property in module: " + name);
        }
        if (!std::all_of(module.ports.begin(), module.ports.end(), logic) ||
            !std::all_of(module.signals.begin(), module.signals.end(), variable)) {
            throw std::invalid_argument("four-state ports require logic and internal signals require logic or integer: " + name);
        }
        for (const auto& process : module.processes) {
            const bool clocked = process.kind == frontend::ProcessKind::AlwaysFF;
            if (clocked && !sampled) {
                throw std::invalid_argument("four-state clocked processes require a sampled command with --steps: " + name);
            }
            if ((!clocked && process.kind != frontend::ProcessKind::AlwaysComb) ||
                !supported(supported, process.body, clocked)) {
                throw std::invalid_argument("four-state processes require supported always_comb or sampled always_ff statements: " + name);
            }
            has_clocked_process |= clocked;
        }
    }
    if (sampled && !assertions && !has_clocked_process) {
        throw std::invalid_argument("sampled four-state output checking requires an always_ff process");
    }
}

Word evaluate_constant(const TypedExpression& expression) {
    return evaluate(expression, {});
}

Word decode_literal(const TypedExpression& expression) {
    const auto width = static_cast<unsigned>(expression.width);
    std::string text;
    for (unsigned char ch : expression.value) {
        if (ch != '_') text += static_cast<char>(std::tolower(ch));
    }
    const auto quote = text.find('\'');
    if (quote == text.npos) return Word(width, 0, decimal(text, width));
    if (quote == 0 && text.size() == 2) return Word::parse(text.substr(1)).resized(width, true);
    auto base = quote + 1;
    if (text.at(base) == 's') ++base;
    const auto radix = text.at(base);
    if (radix == 'd') {
        const auto digits = std::string_view(text).substr(base + 1);
        if (digits == "x") return Word::parse("x").resized(width, true);
        if (digits == "z" || digits == "?") return Word::parse("z").resized(width, true);
        return Word(width, 0, decimal(digits, width));
    }
    const unsigned digit_width = radix == 'b' ? 1 : radix == 'o' ? 3 : radix == 'h' ? 4 : 0;
    if (digit_width == 0 || base + 1 == text.size()) throw std::invalid_argument("invalid four-state radix");
    std::string bits;
    for (auto index = base + 1; index < text.size(); ++index) {
        const auto digit = text[index];
        if (digit == 'x' || digit == 'z' || digit == '?') {
            bits.append(digit_width, digit == '?' ? 'z' : digit);
            continue;
        }
        const auto data = std::string_view("0123456789abcdef").find(digit);
        if (data == std::string_view::npos || data >= (1U << digit_width)) {
            throw std::invalid_argument("digit outside the four-state radix");
        }
        for (auto bit = digit_width; bit > 0; --bit) bits += ((data >> (bit - 1)) & 1) != 0 ? '1' : '0';
    }
    if (bits.size() < width) {
        const auto pad = bits.front() == 'x' || bits.front() == 'z' ? bits.front() : '0';
        bits.insert(0, width - bits.size(), pad);
    }
    return Word::parse(std::string_view(bits).substr(bits.size() - width));
}

void prune_unused_undriven_storage(lowering::TIRModule& model) {
    std::set<std::string> retained(model.clocks.begin(), model.clocks.end());
    const auto collect_reads = [&](const auto& self, const TypedExpression& expression) -> void {
        if (expression.kind == "signal" || expression.kind == "history_ref") retained.insert(expression.value);
        for (const auto& operand : expression.operands) self(self, operand);
    };
    const auto retain_equations = [&](const auto& equations) {
        for (const auto& equation : equations) {
            retained.insert(equation.target);
            collect_reads(collect_reads, equation.expression);
        }
    };
    const auto retain_sequence = [&](const auto& sequence) {
        for (const auto& term : sequence.terms) collect_reads(collect_reads, term.predicate);
        for (const auto& transition : sequence.automaton.transitions)
            collect_reads(collect_reads, transition.predicate);
    };
    retain_equations(model.combinational_equations);
    retain_equations(model.next_state_equations);
    for (const auto& item : model.properties) {
        retained.insert(item.history_guard_signal);
        retained.insert(item.antecedent_history_guard_signal);
        retained.insert(item.consequent_history_guard_signal);
        retain_sequence(item.antecedent);
        if (item.consequent) retain_sequence(*item.consequent);
        if (item.disable_iff) collect_reads(collect_reads, *item.disable_iff);
    }
    for (const auto& guard : model.history_guards) {
        retained.insert(guard.valid_signal);
        retained.insert(guard.state_chain.begin(), guard.state_chain.end());
    }
    model.signals.erase(std::remove_if(model.signals.begin(), model.signals.end(), [&](const auto& signal) {
        return signal.role == "internal" && !retained.count(signal.name);
    }), model.signals.end());
}

std::vector<const lowering::TIREquation*> schedule_combinational(const lowering::TIRModule& model) {
    if (model.semantic_profile != frontend::kFourStateProfile ||
        (!model.next_state_equations.empty() && model.clocks.empty()) ||
        !model.history_guards.empty()) {
        throw std::invalid_argument("expected a supported four-state model");
    }
    if (!model.clocks.empty()) {
        std::map<std::string, const TypedExpression*> drivers;
        for (const auto& equation : model.combinational_equations)
            drivers.emplace(equation.target, &equation.expression);
        std::set<std::string> visited;
        const auto references_clock = [&](const auto& self, const TypedExpression& expression) -> bool {
            if (expression.kind == "signal") {
                if (std::find(model.clocks.begin(), model.clocks.end(), expression.value) != model.clocks.end()) return true;
                const auto driver = drivers.find(expression.value);
                return driver != drivers.end() && visited.insert(expression.value).second &&
                    self(self, *driver->second);
            }
            return std::any_of(expression.operands.begin(), expression.operands.end(),
                [&](const auto& item) { return self(self, item); });
        };
        const auto uses_clock = [&](const auto& equations) {
            return std::any_of(equations.begin(), equations.end(),
                [&](const auto& equation) { return references_clock(references_clock, equation.expression); });
        };
        const auto sequence_uses_clock = [&](const auto& sequence) {
            return std::any_of(sequence.terms.begin(), sequence.terms.end(),
                [&](const auto& term) { return references_clock(references_clock, term.predicate); });
        };
        const bool property_uses_clock = std::any_of(model.properties.begin(), model.properties.end(),
            [&](const auto& property) {
                return sequence_uses_clock(property.antecedent) ||
                    (property.consequent && sequence_uses_clock(*property.consequent)) ||
                    (property.disable_iff && references_clock(references_clock, *property.disable_iff));
            });
        const bool output_uses_clock = std::any_of(model.signals.begin(), model.signals.end(), [&](const auto& signal) {
            if (signal.role != "output") return false;
            const auto driver = drivers.find(signal.name);
            return driver != drivers.end() && references_clock(references_clock, *driver->second);
        });
        if (output_uses_clock || uses_clock(model.next_state_equations) || property_uses_clock) {
            throw std::invalid_argument("four-state sampling clock cannot also be used as data");
        }
    }
    std::set<std::string> available;
    for (const auto& signal : model.signals) {
        if (signal.role == "input" || signal.role == "state" || signal.role == "history_data") available.insert(signal.name);
    }
    std::vector<const lowering::TIREquation*> pending, ordered;
    for (const auto& equation : model.combinational_equations) pending.push_back(&equation);
    while (!pending.empty()) {
        auto next = std::remove_if(pending.begin(), pending.end(), [&](const auto* equation) {
            if (!ready(equation->expression, available)) return false;
            if (!available.insert(equation->target).second) {
                throw std::invalid_argument("duplicate four-state equation target");
            }
            ordered.push_back(equation);
            return true;
        });
        if (next == pending.end()) throw std::invalid_argument("unresolved four-state signal dependency");
        pending.erase(next, pending.end());
    }
    for (const auto& signal : model.signals) {
        if (!available.count(signal.name)) throw std::invalid_argument("undriven four-state signal: " + signal.name);
    }
    return ordered;
}

Frame initialized_state(const lowering::TIRModule& model) {
    Frame state;
    for (const auto& signal : model.signals) {
        if (signal.role == "state" || signal.role == "history_data") {
            const auto width = static_cast<unsigned>(signal.width);
            auto unknown = lowering::PackedValue::all_ones(width);
            state.emplace(signal.name, signal.unpacked_array ? Word::storage(width, std::move(unknown), 0)
                                                              : Word(width, std::move(unknown), 0));
        }
    }
    return state;
}

Frame evaluate_sample(const lowering::TIRModule& model,
                      const std::vector<const lowering::TIREquation*>& ordered,
                      Frame inputs, const Frame& state) {
    std::size_t expected = 0;
    for (const auto& signal : model.signals) {
        if (signal.role != "input") continue;
        ++expected;
        const auto provided = inputs.find(signal.name);
        if (provided == inputs.end() || provided->second.width() != signal.width) {
            throw std::invalid_argument("missing or width-mismatched four-state input: " + signal.name);
        }
        if (lowering::four_state_binary_input(model, signal.name) && provided->second.meta().any()) {
            throw std::invalid_argument("X/Z supplied for binary four-state reset or interval input: " + signal.name);
        }
    }
    if (inputs.size() != expected) throw std::invalid_argument("unknown or non-input four-state signal supplied");
    auto frame = std::move(inputs);
    frame.insert(state.begin(), state.end());
    for (const auto* equation : ordered) {
        auto value = evaluate(equation->expression, frame);
        if (value.width() != equation->target_width) {
            throw std::invalid_argument("invalid four-state equation width");
        }
        frame.emplace(equation->target, std::move(value));
    }
    return frame;
}

bool predicate_true(const lowering::TypedExpression& predicate, const Frame& frame) {
    return truth(evaluate(predicate, frame)) == Logic::One;
}

std::string disable_reset_marker(const lowering::TIRModule& model, const lowering::TIRProperty& property) {
    if (!property.disable_iff) return {};
    const auto& guard = *property.disable_iff;
    std::set<std::string> inputs;
    const auto collect = [&](const auto& self, const auto& expression) -> void {
        if (expression.kind == "signal") inputs.insert(expression.value);
        for (const auto& operand : expression.operands) self(self, operand);
    };
    collect(collect, guard);
    std::set<std::string> state_reads;
    for (const auto& name : inputs) {
        const auto found = std::find_if(model.signals.begin(), model.signals.end(), [&](const auto& signal) {
            return signal.name == name;
        });
        if (found != model.signals.end() && found->role == "state") state_reads.insert(name);
    }
    if (property.implication != "nonoverlapped") {
        for (const auto& name : inputs) {
            const auto found = std::find_if(model.signals.begin(), model.signals.end(), [&](const auto& signal) {
                return signal.name == name;
            });
            if (found == model.signals.end() || (found->role != "input" && found->role != "state"))
                throw lowering::LoweringError(guard.location,
                    "four-state disable iff must resolve to primary inputs or clocked state",
                    frontend::InputDiagnosticKind::Unsupported);
        }
        return {};
    }
    if (!state_reads.empty()) {
        const auto& antecedent = property.antecedent;
        const bool leading_delay = antecedent.terms.size() == 2 &&
            antecedent.path_lengths.size() <= 1 &&
            antecedent.terms[0].delay_from_previous == 0 &&
            antecedent.terms[0].repeat_min == 1 && antecedent.terms[0].repeat_max == 1 &&
            antecedent.terms[0].predicate.kind == "literal" &&
            antecedent.terms[0].predicate.value == "1'b1" &&
            antecedent.terms[1].delay_from_previous > 0 &&
            antecedent.terms[1].repeat_min == 1 && antecedent.terms[1].repeat_max == 1;
        if (!leading_delay) {
            throw lowering::LoweringError(guard.location,
                "four-state stateful disable iff with |=> requires a single leading antecedent delay",
                frontend::InputDiagnosticKind::Unsupported);
        }
        Frame reset_inactive;
        for (const auto& name : inputs) {
            const auto found = std::find_if(model.signals.begin(), model.signals.end(), [&](const auto& signal) {
                return signal.name == name;
            });
            if (found == model.signals.end() || (found->role != "input" && found->role != "state")) {
                throw lowering::LoweringError(guard.location,
                    "four-state disable iff must resolve to primary inputs or clocked state",
                    frontend::InputDiagnosticKind::Unsupported);
            }
            reset_inactive.emplace(name, Word(static_cast<unsigned>(found->width), 0, 0));
        }
        std::vector<std::pair<std::string, bool>> reset_candidates;
        for (const auto& [reset, active_high] : model.four_state_async_resets) {
            if (inputs.count(reset)) reset_candidates.emplace_back(reset, active_high);
        }
        if (reset_candidates.size() == 1) {
            const auto& [reset, active_high] = reset_candidates.front();
            const auto found = std::find_if(model.signals.begin(), model.signals.end(), [&](const auto& signal) {
                return signal.name == reset;
            });
            if (found != model.signals.end() && found->role == "input" && found->width == 1) {
                auto asserted = reset_inactive;
                asserted.at(reset) = Word(1, 0, active_high);
                auto deasserted = reset_inactive;
                deasserted.at(reset) = Word(1, 0, !active_high);
                if (predicate_true(guard, asserted) && !predicate_true(guard, deasserted)) {
                    return lowering::four_state_reset_marker(reset);
                }
            }
        }
        throw lowering::LoweringError(guard.location,
            "four-state stateful disable iff with |=> requires one modeled binary asynchronous reset",
            frontend::InputDiagnosticKind::Unsupported);
    }
    if (inputs.size() == 1) {
        const auto reset = model.four_state_async_resets.find(*inputs.begin());
        if (reset != model.four_state_async_resets.end()) {
            const auto active = reset->second;
            if (predicate_true(guard, {{reset->first, Word(1, 0, active)}}) &&
                !predicate_true(guard, {{reset->first, Word(1, 0, !active)}})) {
                return lowering::four_state_reset_marker(reset->first);
            }
        }
    }
    throw lowering::LoweringError(guard.location,
        "four-state multi-sample disable iff must match one modeled binary asynchronous reset",
        frontend::InputDiagnosticKind::Unsupported);
}

bool clock_edge(const Frame& previous, const Frame& current, const std::string& clock, bool falling) {
    const auto edge_level = falling ? Logic::Zero : Logic::One;
    const auto prior_level = falling ? Logic::One : Logic::Zero;
    return truth(previous.at(clock)) == prior_level && truth(current.at(clock)) == edge_level;
}

Frame advance_state(const lowering::TIRModule& model, const Frame& sample, const Frame* previous) {
    Frame next;
    const bool explicit_clocks = model.clocks.size() > 1;
    if (explicit_clocks && !previous) throw std::invalid_argument("four-state replay requires previous clock levels");
    const auto mixed = !explicit_clocks && model.four_state_mixed_edges();
    const bool falling = mixed && truth(sample.at(model.clocks.front())) == Logic::Zero;
    for (const auto& equation : model.next_state_equations) {
        const auto& reset = equation.four_state_async_reset;
        const bool asynchronous = mixed && reset &&
            (truth(sample.at(reset->signal)) == (reset->active_high ? Logic::One : Logic::Zero) ||
             truth(sample.at(lowering::four_state_reset_marker(reset->signal))) == Logic::One);
        bool triggered = !mixed || equation.falling_edge == falling || asynchronous;
        if (explicit_clocks) {
            triggered = clock_edge(*previous, sample, equation.four_state_clock, equation.falling_edge);
            if (reset) {
                const auto active = reset->active_high ? Logic::One : Logic::Zero;
                const auto reset_edge = truth(previous->at(reset->signal)) != active &&
                    truth(sample.at(reset->signal)) == active;
                const auto pulse = truth(sample.at(lowering::four_state_reset_marker(reset->signal))) == Logic::One;
                triggered = triggered || reset_edge || pulse;
            }
        }
        auto value = triggered ? evaluate(equation.expression, sample) : sample.at(equation.target);
        if (value.width() != equation.target_width || !next.emplace(equation.target, std::move(value)).second) {
            throw std::invalid_argument("invalid four-state next-state equation");
        }
    }
    return next;
}

bool post_clock_predicate_true(const lowering::TIRModule& model,
                               const lowering::TypedExpression& predicate, const Frame& sample) {
    const auto reads_updated_state = [&](const auto& self, const auto& node) -> bool {
        if (node.kind == "signal" || node.kind == "history_ref") {
            return std::any_of(model.next_state_equations.begin(), model.next_state_equations.end(),
                [&](const auto& equation) { return equation.target == node.value; });
        }
        return std::any_of(node.operands.begin(), node.operands.end(),
            [&](const auto& operand) { return self(self, operand); });
    };
    if (!reads_updated_state(reads_updated_state, predicate)) return predicate_true(predicate, sample);
    auto frame = sample;
    for (const auto& [reset, polarity] : model.four_state_async_resets)
        frame.at(lowering::four_state_reset_marker(reset)) = Word(1, 0, 0);
    const auto updated_state = advance_state(model, frame);
    for (const auto& [reset, polarity] : model.four_state_async_resets) {
        const auto marker = lowering::four_state_reset_marker(reset);
        frame.at(marker) = sample.at(marker);
    }
    for (const auto& [name, value] : updated_state) frame.at(name) = value;
    return predicate_true(predicate, frame);
}

Frame evaluate_combinational(const lowering::TIRModule& model, Frame inputs) {
    if (!model.clocks.empty()) throw std::invalid_argument("concrete combinational evaluation has no sampling clock");
    return evaluate_sample(model, schedule_combinational(model), std::move(inputs), {});
}

} // namespace q3a::four_state
