#include "proof.hpp"
#include "../replay/replay_timing.hpp"
#include <iostream>

#include "encode.hpp"
#include "sequence.hpp"
#include "../bundle/windows_file_path.hpp"
#include "../source_manager/platform_support.hpp"
#include "../source_manager/vcd_import.hpp"
#include "../source_manager/write_locked_input.hpp"
#include "../../checker/proof_artifact.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <set>
#include <stdexcept>

namespace q3a::four_state {
namespace {

constexpr auto query_kind = "four-state-exact";
constexpr auto cover_witness_name = "cover.q3awitness";
constexpr auto counterexample_witness_name = "counterexample.q3awitness";
using lowering::TypedExpression;
using Rails = std::map<std::string, EncodedWord>;

EncodedWord resized(Encoder& encoder, EncodedWord value, std::size_t width, bool sign_extend) {
    if (width == 0 || width > Word::max_width || value.empty()) throw std::invalid_argument("invalid symbolic packed width");
    const auto pad = sign_extend ? value.back() : encoder.constant(Word(1, 0, 0)).front();
    value.resize(width, pad);
    return value;
}

[[noreturn]] void unsupported(const TypedExpression& expression) {
    throw lowering::LoweringError(expression.location, "operator outside the four-state SAT profile: " +
        expression.kind + " " + expression.value, frontend::InputDiagnosticKind::Unsupported);
}

EncodedWord encode_expression(Encoder& encoder, const TypedExpression& expression, const Rails& signals) {
    const auto& operands = expression.operands;
    const auto& kind = expression.kind;
    const auto& op = expression.value;
    const auto operand = [&](std::size_t index) { return encode_expression(encoder, operands.at(index), signals); };
    const auto width = static_cast<std::size_t>(expression.width);
    if (kind == "signal" || kind == "history_ref") return signals.at(op);
    if (kind == "literal" || kind == "constant") return encoder.constant(decode_literal(expression));
    if (kind == "isunknown") {
        auto result = encoder.constant(Word(1, 0, 0)).front();
        for (const auto bit : operand(0)) result.data = encoder.disjunction(result.data, bit.meta);
        return {result};
    }
    if (kind == "bit_vector_function") {
        const auto bits = operand(0);
        const auto zero = encoder.constant(Word(1, 0, 0)).front();
        if (op == "$countones") {
            std::size_t count_width = 1;
            for (auto maximum = bits.size(); maximum > 1; maximum >>= 1) ++count_width;
            EncodedWord count(count_width, zero);
            EncodedWord increment(count_width, zero);
            for (const auto bit : bits) {
                increment.front().data = encoder.conjunction(bit.data, -bit.meta);
                count = encoder.add_subtract(count, increment, false);
            }
            return resized(encoder, std::move(count), 32, false);
        }
        if (op != "$onehot" && op != "$onehot0") unsupported(expression);
        auto seen = zero.data;
        auto multiple = zero.data;
        for (const auto bit : bits) {
            const auto one = encoder.conjunction(bit.data, -bit.meta);
            multiple = encoder.disjunction(multiple, encoder.conjunction(seen, one));
            seen = encoder.disjunction(seen, one);
        }
        return {{zero.meta, op == "$onehot" ? encoder.conjunction(seen, -multiple) : -multiple}};
    }
    if (kind == "assignment_resize") return resized(encoder, operand(0), width, operands.at(0).is_signed);
    if (kind == "indexed_bit" || kind == "indexed_part" || kind == "indexed_element") {
        const auto stride = kind == "indexed_element" ? static_cast<unsigned>(width) :
            (operands.size() == 5 ? static_cast<unsigned>(std::stoul(operands.at(4).value)) : 1U);
        return encoder.indexed_read(operand(0), operand(1), operands.at(1).is_signed,
            std::stoll(operands.at(2).value), std::stoll(operands.at(3).value),
            static_cast<unsigned>(width), op != "-:", stride);
    }
    if (kind == "select") {
        const auto offset = decode_literal(operands.at(1));
        const auto& input = operands.front();
        const auto computed = input.kind == "signal" || input.kind == "history_ref"
            ? std::optional<EncodedWord>{} : std::optional<EncodedWord>{operand(0)};
        const auto& source = computed ? *computed : signals.at(input.value);
        if (offset.meta().any() || !offset.data().fits(64)) unsupported(expression);
        const auto start = offset.data().to_uint64();
        if (start >= source.size() || width > source.size() - start) unsupported(expression);
        return {source.begin() + start, source.begin() + start + width};
    }
    if (kind == "casez_match" && op == "four-state-z-wildcard") {
        return {encoder.wildcard_case(operand(0), operand(1), false)};
    }
    if (kind == "casex_match" && op == "four-state-xz-wildcard") {
        return {encoder.wildcard_case(operand(0), operand(1), true)};
    }
    if (kind == "concatenation") {
        EncodedWord word;
        if (width == 0 || width > lowering::PackedValue::max_storage_width) unsupported(expression);
        word.reserve(width);
        for (std::size_t index = operands.size(); index != 0; --index) {
            const auto part = operand(index - 1);
            word.insert(word.end(), part.begin(), part.end());
        }
        return word;
    }
    if (kind == "conditional") {
        if (width > Word::max_width) {
            if (op != "if" || operands.at(1).width != width || operands.at(2).width != width)
                unsupported(expression);
            const auto condition = encoder.procedural_true(operand(0)).data;
            auto when_true = operand(1);
            auto when_false = operand(2);
            return encoder.select_storage(condition, when_true, when_false);
        }
        const bool sign = operands.at(1).is_signed && operands.at(2).is_signed;
        auto condition = operand(0);
        auto when_true = resized(encoder, operand(1), width, sign);
        auto when_false = resized(encoder, operand(2), width, sign);
        if (op == "if") condition = {encoder.procedural_true(condition)};
        return encoder.select(condition, when_true, when_false);
    }
    if (kind == "unary") {
        if (op == "~") return encoder.bit_not(resized(encoder, operand(0), width, operands.at(0).is_signed));
        if (op == "!") return {encoder.logical_not(operand(0))};
        if (op == "-") {
            return encoder.add_subtract(encoder.constant(Word(static_cast<unsigned>(width), 0, 0)),
                resized(encoder, operand(0), width, operands.at(0).is_signed), true);
        }
        if (frontend::is_reduction_operator(op)) {
            const auto reduction = op == "&" || op == "~&" ? Binary::And :
                op == "|" || op == "~|" ? Binary::Or : Binary::Xor;
            const auto result = encoder.reduce(reduction, operand(0));
            return {op.size() == 1 ? result : encoder.logical_not({result})};
        }
        unsupported(expression);
    }
    if (kind == "binary") {
        auto a = operand(0);
        auto b = operand(1);
        if (op == "&&" || op == "||") {
            return {encoder.logical_binary(op == "&&" ? Binary::And : Binary::Or, a, b)};
        }
        if (frontend::is_shift_operator(op)) {
            const auto direction = op.front() == '<' ? Shift::Left :
                op == ">>>" && expression.is_signed ? Shift::ArithmeticRight : Shift::Right;
            return encoder.shift(resized(encoder, std::move(a), width, expression.is_signed), b, direction);
        }
        const bool bitwise = op == "&" || op == "|" || op == "^" || op == "~^" || op == "^~";
        const bool arithmetic = op == "+" || op == "-" || op == "*" || op == "/" || op == "%";
        const auto common = bitwise || arithmetic ? width : std::max(a.size(), b.size());
        const bool sign = operands.at(0).is_signed && operands.at(1).is_signed;
        a = resized(encoder, std::move(a), common, sign);
        b = resized(encoder, std::move(b), common, sign);
        if (op == "*") return encoder.multiply(a, b);
        if (op == "/" || op == "%") return encoder.divide(a, b, sign, op == "%");
        if (arithmetic) return encoder.add_subtract(a, b, op == "-");
        if (op == "<") return {encoder.less_than(a, b, sign)};
        if (op == ">") return {encoder.less_than(b, a, sign)};
        if (op == "<=") return {encoder.logical_not({encoder.less_than(b, a, sign)})};
        if (op == ">=") return {encoder.logical_not({encoder.less_than(a, b, sign)})};
        if (bitwise) {
            const auto binary = op == "&" ? Binary::And : op == "|" ? Binary::Or : Binary::Xor;
            auto result = encoder.bitwise(binary, a, b);
            return op == "~^" || op == "^~" ? encoder.bit_not(result) : result;
        }
        if (op == "==?" || op == "!=?") {
            const auto result = encoder.wildcard_equality(a, b);
            return {op == "!=?" ? encoder.logical_not({result}) : result};
        }
        if (op == "==" || op == "!=" || op == "===" || op == "!==") {
            const auto result = encoder.equality(a, b, op.size() == 3);
            return {op.front() == '!' ? encoder.logical_not({result}) : result};
        }
    }
    unsupported(expression);
}

Word decoded(const EncodedWord& rails, const sat::Result& solved) {
    lowering::PackedValue meta(rails.size(), 0), data(rails.size(), 0);
    const auto value = [&](sat::Literal literal) {
        const auto index = static_cast<std::size_t>(literal > 0 ? literal : -static_cast<std::int64_t>(literal));
        const auto bit = solved.assignment.at(index);
        if (bit < 0) throw std::runtime_error("four-state SAT model has an unassigned rail");
        return static_cast<std::uint64_t>((bit != 0) == (literal > 0));
    };
    for (std::size_t bit = 0; bit < rails.size(); ++bit) {
        if (value(rails[bit].meta)) meta.set_bit(bit);
        if (value(rails[bit].data)) data.set_bit(bit);
    }
    return Word(static_cast<unsigned>(rails.size()), std::move(meta), std::move(data));
}

ProofResult verify(const std::filesystem::path& owner, const checker::ArtifactMetadata& meta,
                   const MemoryBudget& budget) {
    WriteLockedInput cnf(owner / "query.cnf");
    if (sha256_stream(cnf.stream()) != meta.query_sha256) {
        throw std::invalid_argument("four-state certificate query differs from the regenerated query");
    }
    cnf.rewind();
    WriteLockedInput proof(owner / "proof.q3adrat");
    auto limits = checker::artifact_checker_limits(meta.query_kind);
    limits.check_memory = [&](std::uint64_t extra) { budget.check(extra); };
    const auto checked = checker::verify_drat_artifact(cnf.stream(), proof.stream(), meta, limits);
    if (checked.resource_limited) throw MemoryBudgetExceeded(checked.message);
    if (!checked.accepted) throw std::invalid_argument("four-state certificate rejected: " + checked.message);
    proof.rewind();
    auto digest = sha256_stream(proof.stream());
    budget.check();
    return {ProofOutcome::Revalidated, meta.model_sha256, meta.query_sha256, std::move(digest), {}};
}

struct SequenceEncoding {
    SequenceExpansion expansion;
    std::vector<std::vector<sat::Literal>> predicates;
};

struct Failure {
    std::size_t start;
    std::size_t antecedent_end;
    std::size_t goal_start;
    std::size_t deadline;
    sat::Literal literal;
};

void encode_predicates(SequenceEncoding& encoded, const lowering::TIRSequence& sequence,
    Encoder& encoder, const Rails& signals, const MemoryBudget& budget) {
    std::vector<sat::Literal> row;
    row.reserve(sequence.terms.size());
    for (const auto& term : sequence.terms) {
        budget.check();
        row.push_back(encoder.procedural_true(encode_expression(encoder, term.predicate, signals)).data);
    }
    encoded.predicates.push_back(std::move(row));
}

std::vector<std::optional<sat::Literal>> encode_matches(const SequenceEncoding& sequence,
    std::size_t start, Encoder& encoder, sat::Literal always, std::size_t& work, const MemoryBudget& budget) {
    const auto last = sequence.predicates.size() - 1;
    std::vector<std::optional<sat::Literal>> ends(last + 1);
    for (const auto& path : sequence.expansion.paths) {
        const auto end = start + path.back().offset;
        if (end > last) continue;
        auto match = always;
        if (path.size() > 1000000 - work) throw MemoryBudgetExceeded("four-state sequence encoding term budget exceeded");
        work += path.size();
        budget.check();
        for (const auto& term : path) {
            match = encoder.conjunction(match, sequence.predicates[start + term.offset][term.term]);
        }
        ends[end] = ends[end] ? encoder.disjunction(*ends[end], match) : match;
    }
    return ends;
}

std::vector<Failure> assertion_failures(const SequenceEncoding& antecedent,
    const std::optional<SequenceEncoding>& consequent, std::size_t alignment, Encoder& encoder,
    sat::Literal always, const MemoryBudget& budget) {
    const auto last = antecedent.predicates.size() - 1;
    std::size_t work = 0;
    const auto match = [&](const SequenceEncoding& sequence, std::size_t start) {
        auto any = -always;
        for (const auto end : encode_matches(sequence, start, encoder, always, work, budget)) {
            if (end) any = encoder.disjunction(any, *end);
        }
        return any;
    };
    std::vector<Failure> failures;
    std::map<std::size_t, sat::Literal> resolved;
    for (std::size_t start = 0; start <= last; ++start) {
        if (!consequent) {
            if (start + antecedent.expansion.horizon <= last) {
                failures.push_back({start, start, start, start + antecedent.expansion.horizon,
                                    -match(antecedent, start)});
            }
            continue;
        }
        const auto ends = encode_matches(antecedent, start, encoder, always, work, budget);
        for (auto end = start; end <= last; ++end) {
            const auto goal_start = end + alignment;
            const auto deadline = goal_start + consequent->expansion.horizon;
            if (!ends[end] || deadline > last) continue;
            auto known = resolved.find(goal_start);
            if (known == resolved.end()) {
                known = resolved.emplace(goal_start, match(*consequent, goal_start)).first;
            }
            failures.push_back({start, end, goal_start, deadline,
                encoder.conjunction(*ends[end], -known->second)});
        }
    }
    return failures;
}

// A cover must have an actual sequence match. A false antecedent contributes no hit.
sat::Literal cover_hit_literal(const SequenceEncoding& antecedent,
    const std::optional<SequenceEncoding>& consequent, std::size_t alignment,
    const std::vector<sat::Literal>& active_attempts,
    const std::vector<sat::Literal>& disabled_intervals, bool stateful_disable,
    bool reset_marker_present, Encoder& encoder, sat::Literal always, const MemoryBudget& budget,
    const std::function<sat::Literal(std::size_t, std::size_t)>& custom_enabled = {},
    bool exact_enabled_end = false) {
    const auto last = antecedent.predicates.size() - 1;
    std::size_t work = 0;
    auto hit = -always;
    std::map<std::size_t, sat::Literal> consequent_matches;
    std::map<std::size_t, std::optional<std::size_t>> consequent_first_match;
    const auto starts = custom_enabled ? last + 1 : stateful_disable && reset_marker_present ? disabled_intervals.size() :
        active_attempts.empty() ? last + 1 : active_attempts.size();
    const auto enabled = [&](std::size_t start, std::size_t end) {
        if (custom_enabled) return custom_enabled(start, end);
        if (!stateful_disable) {
            return active_attempts.empty() ? always : active_attempts.at(start);
        }
        auto active = always;
        for (auto sample = start; sample <= end; ++sample) {
            if (reset_marker_present) {
                active = encoder.conjunction(active, -disabled_intervals.at(sample));
            } else {
                active = encoder.conjunction(active, active_attempts.at(sample));
            }
        }
        return active;
    };
    for (std::size_t start = 0; start < starts; ++start) {
        const auto ends = encode_matches(antecedent, start, encoder, always, work, budget);
        for (auto end = start; end <= last; ++end) {
            if (!ends[end]) continue;
            if (!consequent) {
                const auto matched = encoder.conjunction(*ends[end], enabled(start, end));
                hit = encoder.disjunction(hit, matched);
                continue;
            }
            const auto next = end + alignment;
            if (next > last) continue;
            if (exact_enabled_end) {
                const auto matches = encode_matches(*consequent, next, encoder, always, work, budget);
                for (auto sample = next; sample < matches.size(); ++sample) {
                    if (matches[sample]) {
                        hit = encoder.disjunction(hit, encoder.conjunction(*ends[end],
                            encoder.conjunction(*matches[sample], enabled(start, sample))));
                    }
                }
                continue;
            }
            auto [found, inserted] = consequent_matches.emplace(next, -always);
            if (inserted) {
                const auto matches = encode_matches(*consequent, next, encoder, always, work, budget);
                for (std::size_t sample = next; sample < matches.size(); ++sample) {
                    if (!matches[sample]) continue;
                    found->second = encoder.disjunction(found->second, *matches[sample]);
                    if (!consequent_first_match[next]) consequent_first_match[next] = sample;
                }
            }
            auto matched = encoder.conjunction(*ends[end], found->second);
            if (consequent_first_match[next]) {
                matched = encoder.conjunction(matched, enabled(start, *consequent_first_match[next]));
            }
            hit = encoder.disjunction(hit, matched);
        }
    }
    return hit;
}

struct EdgeSample {
    sat::Literal present;
    EncodedWord disable_epoch_before;
    EncodedWord disable_epoch_after;
    sat::Literal disabled;
};

struct EncodedProperty {
    const lowering::TIRProperty& property;
    SequenceEncoding antecedent;
    std::optional<SequenceEncoding> consequent;
    std::vector<Failure> failures;
    std::string reset_marker;
    std::vector<sat::Literal> disabled_intervals;
    std::vector<sat::Literal> active_attempts;
    bool stateful_disable = false;
    std::vector<sat::Literal> mixed_disabled_now{};
    std::vector<sat::Literal> mixed_disabled_interval{};
    std::vector<sat::Literal> clock_rank{};
    std::vector<EdgeSample> edge_samples{};
    EncodedWord disable_epoch{};

    std::size_t alignment() const { return property.implication == "nonoverlapped" ? 1 : 0; }
    bool post_clock_guard() const { return property.disable_iff && (reset_marker.empty() || stateful_disable); }
    std::size_t reset_window() const { return antecedent.expansion.horizon + alignment(); }
};

EncodedProperty prepare(const lowering::TIRModule& model, const lowering::TIRProperty& property, std::size_t last_sample,
                        const MemoryBudget& budget) {
    const bool shape = property.consequent
        ? property.implication == "overlapped" || property.implication == "nonoverlapped"
        : property.implication.empty() || property.implication == "sequence";
    if (!shape || property.history_guard_delay != 0) {
        throw std::invalid_argument("four-state SVA requires finite scalar sequences and default-sampled history: " + property.name);
    }
    bool stateful_disable = false;
    if (property.disable_iff) {
        std::set<std::string> names;
        const auto collect = [&](const auto& self, const TypedExpression& expression) -> void {
            if (expression.kind == "signal" || expression.kind == "history_ref") names.insert(expression.value);
            for (const auto& operand : expression.operands) self(self, operand);
        };
        collect(collect, *property.disable_iff);
        for (const auto& signal : model.signals) {
            if (signal.role == "state" && names.count(signal.name)) stateful_disable = true;
        }
    }
    EncodedProperty result{
        property, {expand_sequence(property.antecedent, last_sample, budget), {}}, std::nullopt, {},
        disable_reset_marker(model, property), {}, {}, stateful_disable};
    if (property.consequent) {
        result.consequent.emplace(SequenceEncoding{
            expand_sequence(*property.consequent, last_sample, budget), {}});
    }
    return result;
}

void collect_signals(const TypedExpression& expression, std::set<std::string>& names) {
    if (expression.kind == "signal" || expression.kind == "history_ref") names.insert(expression.value);
    for (const auto& operand : expression.operands) collect_signals(operand, names);
}

std::optional<Word> constant_assumption_value(const TypedExpression& expression) {
    if (expression.kind == "literal" || expression.kind == "constant") return decode_literal(expression);
    if (expression.kind != "concatenation") return std::nullopt;
    std::optional<Word> value;
    for (const auto& operand : expression.operands) {
        const auto part = constant_assumption_value(operand);
        if (!part) return std::nullopt;
        value = value ? concatenate(*value, *part) : *part;
    }
    return value;
}

void bind_fixed_inputs(const TypedExpression& target, const Word& value, Frame& fixed) {
    if (target.width != value.width()) return;
    if (target.kind == "signal") {
        // Keep the original assumptions in the query to detect conflicting bindings.
        fixed.emplace(target.value, value);
    } else if (target.kind == "concatenation") {
        unsigned offset = value.width();
        for (const auto& operand : target.operands) {
            offset -= operand.width;
            bind_fixed_inputs(operand, value.slice(offset, operand.width), fixed);
        }
    }
}

struct AssumedInputs {
    Frame fixed;
    std::set<std::string> known;
};

void collect_known_inputs(const TypedExpression& expression, std::set<std::string>& names) {
    if (expression.kind == "signal") names.insert(expression.value);
    if (expression.kind == "concatenation") {
        for (const auto& operand : expression.operands) collect_known_inputs(operand, names);
    }
}

void collect_assumed_inputs(const TypedExpression& predicate, AssumedInputs& inputs) {
    if (predicate.kind == "unary" && predicate.value == "!") {
        const auto& operand = predicate.operands.at(0);
        if (operand.kind == "isunknown") collect_known_inputs(operand.operands.at(0), inputs.known);
        return;
    }
    if (predicate.kind != "binary") return;
    const auto& left = predicate.operands.at(0);
    const auto& right = predicate.operands.at(1);
    if (predicate.value == "&&") {
        collect_assumed_inputs(left, inputs);
        collect_assumed_inputs(right, inputs);
        return;
    }
    if (predicate.value != "===" || left.width != right.width) return;
    if (const auto value = constant_assumption_value(right)) bind_fixed_inputs(left, *value, inputs.fixed);
    if (const auto value = constant_assumption_value(left)) bind_fixed_inputs(right, *value, inputs.fixed);
}

AssumedInputs assumed_inputs(const std::vector<EncodedProperty>& assumptions) {
    AssumedInputs inputs;
    for (const auto& assumption : assumptions) {
        const auto& sequence = assumption.property.antecedent;
        const auto& expansion = assumption.antecedent.expansion;
        const auto& paths = expansion.paths;
        // The bounded path list can omit an alternative beyond the query.
        if (assumption.property.disable_iff || assumption.consequent || expansion.horizon != 0 || paths.size() != 1 ||
            paths.front().size() != 1 || paths.front().front().offset != 0) continue;
        collect_assumed_inputs(sequence.terms.at(paths.front().front().term).predicate, inputs);
    }
    return inputs;
}

std::vector<std::set<std::string>> query_cone(const lowering::TIRModule& model,
    const std::vector<const lowering::TIREquation*>& ordered, const Claim& claim,
    const std::optional<EncodedProperty>& goal, const std::vector<EncodedProperty>& assumptions,
    const std::set<std::string>& guard_signals, std::size_t last, const MemoryBudget& budget) {
    std::set<std::string> sampled;
    const auto add_sequence = [&](const auto& sequence) {
        for (const auto& term : sequence.terms) collect_signals(term.predicate, sampled);
    };
    const auto add_property = [&](const EncodedProperty& item) {
        add_sequence(item.property.antecedent);
        if (item.property.consequent) add_sequence(*item.property.consequent);
        if (item.property.disable_iff) collect_signals(*item.property.disable_iff, sampled);
        if (!item.reset_marker.empty()) sampled.insert(item.reset_marker);
    };
    if (goal) add_property(*goal);
    for (const auto& assumption : assumptions) add_property(assumption);
    if (!guard_signals.empty()) {
        // The guard sees updated direct state references, but pre-update combinational values.
        for (const auto& equation : model.next_state_equations) {
            if (guard_signals.count(equation.target)) collect_signals(equation.expression, sampled);
        }
    }

    std::vector<std::set<std::string>> needed(last + 1);
    if (claim.expected) needed.back().insert(claim.signal);
    for (auto remaining = needed.size(); remaining != 0; --remaining) {
        const auto sample = remaining - 1;
        budget.check();
        auto& names = needed[sample];
        names.insert(sampled.begin(), sampled.end());
        for (auto it = ordered.rbegin(); it != ordered.rend(); ++it) {
            if (names.count((*it)->target)) collect_signals((*it)->expression, names);
        }
        if (sample == 0) break;
        for (const auto& equation : model.next_state_equations) {
            if (!names.count(equation.target)) continue;
            collect_signals(equation.expression, needed[sample - 1]);
            if (model.four_state_mixed_edges()) needed[sample - 1].insert(equation.target);
        }
    }
    return needed;
}

void encode_property_sample(EncodedProperty& item, Encoder& encoder, const Rails& signals, const Rails& post_clock,
                            const MemoryBudget& budget) {
    encode_predicates(item.antecedent, item.property.antecedent, encoder, signals, budget);
    if (item.consequent) {
        encode_predicates(*item.consequent, *item.property.consequent, encoder, signals, budget);
    }
    if (!item.reset_marker.empty()) {
        const auto& guard_signals = item.stateful_disable ? post_clock : signals;
        const auto disable = encoder.procedural_true(
            encode_expression(encoder, *item.property.disable_iff, guard_signals)).data;
        if (item.stateful_disable) {
            item.disabled_intervals.push_back(
                encoder.disjunction(disable, signals.at(item.reset_marker).front().data));
            return;
        }
        const auto sample = item.disabled_intervals.size();
        const auto window = item.reset_window();
        if (sample >= window) {
            auto cancelled = disable;
            for (auto prior = sample - window; prior < sample; ++prior)
                cancelled = encoder.disjunction(cancelled, item.disabled_intervals[prior]);
            item.active_attempts.push_back(-cancelled);
        }
        item.disabled_intervals.push_back(
            encoder.disjunction(disable, signals.at(item.reset_marker).front().data));
    } else if (item.post_clock_guard()) {
        const auto disable = encoder.procedural_true(
            encode_expression(encoder, *item.property.disable_iff, post_clock)).data;
        item.active_attempts.push_back(-disable);
    }
}

void encode_mixed_property_frame(EncodedProperty& item, Encoder& encoder, const Rails& signals,
    const Rails& post_clock, bool falling, const MemoryBudget& budget) {
    if (item.property.falling_edge == falling) {
        encode_predicates(item.antecedent, item.property.antecedent, encoder, signals, budget);
        if (item.consequent)
            encode_predicates(*item.consequent, *item.property.consequent, encoder, signals, budget);
    }
    if (!item.property.disable_iff) return;
    const auto disable = encoder.procedural_true(encode_expression(encoder, *item.property.disable_iff,
        item.post_clock_guard() ? post_clock : signals)).data;
    item.mixed_disabled_now.push_back(disable);
    const auto interval = item.reset_marker.empty() ? disable :
        encoder.disjunction(disable, signals.at(item.reset_marker).front().data);
    item.mixed_disabled_interval.push_back(interval);
}

sat::Literal mixed_attempt_active(const EncodedProperty& item, std::size_t start, std::size_t end,
    Encoder& encoder, sat::Literal always) {
    if (!item.property.disable_iff) return always;
    const auto offset = item.property.falling_edge ? 1 : 0;
    const auto first = start * 2 + offset;
    if (!item.stateful_disable && item.reset_marker.empty()) return -item.mixed_disabled_now.at(first);
    const auto final = (item.stateful_disable ? end : start + item.reset_window()) * 2 + offset;
    if (final >= item.mixed_disabled_now.size()) return -always;
    auto active = item.stateful_disable ? always : -item.mixed_disabled_now.at(final);
    const auto limit = final + (item.stateful_disable ? 1 : 0);
    for (auto frame = first; frame < limit; ++frame)
        active = encoder.conjunction(active, -item.mixed_disabled_interval.at(frame));
    return active;
}

void encode_explicit_property_frame(EncodedProperty& item, Encoder& encoder,
    const Rails& previous_inputs, const Rails& before_update, const Rails& after_update,
    std::size_t slots, unsigned epoch_width, sat::Literal always, const MemoryBudget& budget) {
    const auto prior = previous_inputs.at(item.property.clock).front().data;
    const auto now = before_update.at(item.property.clock).front().data;
    const auto edge = item.property.falling_edge ? encoder.conjunction(prior, -now)
                                                : encoder.conjunction(-prior, now);
    if (item.clock_rank.empty()) {
        item.clock_rank.push_back(always);
        item.edge_samples.reserve(slots);
        for (auto i = std::size_t{0}; i < slots; ++i) {
            item.edge_samples.push_back({-always, {}, {}, -always});
        }
        item.antecedent.predicates.assign(slots,
            std::vector<sat::Literal>(item.property.antecedent.terms.size(), -always));
        if (item.consequent) {
            item.consequent->predicates.assign(slots,
                std::vector<sat::Literal>(item.property.consequent->terms.size(), -always));
        }
        if (item.property.disable_iff && (item.stateful_disable || !item.reset_marker.empty())) {
            item.disable_epoch = encoder.constant(Word(epoch_width, 0, 0));
            for (auto& sample : item.edge_samples) {
                sample.disable_epoch_before = item.disable_epoch;
                sample.disable_epoch_after = item.disable_epoch;
            }
        }
    }
    auto disabled = -always;
    if (item.property.disable_iff) {
        disabled = encoder.procedural_true(encode_expression(encoder, *item.property.disable_iff,
            item.post_clock_guard() ? after_update : before_update)).data;
    }
    auto next_epoch = item.disable_epoch;
    if (!next_epoch.empty()) {
        const auto cancelled = item.reset_marker.empty() ? disabled :
            encoder.disjunction(disabled, before_update.at(item.reset_marker).front().data);
        auto increment = encoder.constant(Word(epoch_width, 0, 0));
        increment.front().data = cancelled;
        next_epoch = encoder.add_subtract(item.disable_epoch, increment, false);
    }
    const auto encode_terms = [&](const auto& sequence) {
        std::vector<sat::Literal> values;
        values.reserve(sequence.terms.size());
        for (const auto& term : sequence.terms) {
            budget.check();
            values.push_back(encoder.procedural_true(encode_expression(encoder, term.predicate, before_update)).data);
        }
        return values;
    };
    const auto antecedent = encode_terms(item.property.antecedent);
    const auto consequent = item.consequent ? encode_terms(*item.property.consequent) : std::vector<sat::Literal>{};

    // rank[i] identifies i prior samples of this clock. A selected global row
    // contributes only to the slot it occupies on that clock's own timeline.
    const auto populated = item.clock_rank.size();
    if (populated <= slots) item.clock_rank.push_back(-always);
    const auto collect = [&](auto& row, const auto& values, sat::Literal selected) {
        for (std::size_t term = 0; term < row.size(); ++term)
            row[term] = encoder.disjunction(row[term], encoder.conjunction(selected, values[term]));
    };
    for (auto index = populated; index > 0; --index) {
        const auto slot = index - 1;
        const auto selected = encoder.conjunction(item.clock_rank[slot], edge);
        if (slot < slots) {
            budget.check();
            auto& sample = item.edge_samples[slot];
            sample.present = encoder.disjunction(sample.present, selected);
            sample.disabled = encoder.disjunction(sample.disabled, encoder.conjunction(selected, disabled));
            if (!next_epoch.empty()) {
                const EncodedWord selector{{-always, selected}};
                sample.disable_epoch_before = encoder.select(selector, item.disable_epoch, sample.disable_epoch_before);
                sample.disable_epoch_after = encoder.select(selector, next_epoch, sample.disable_epoch_after);
            }
            collect(item.antecedent.predicates[slot], antecedent, selected);
            if (item.consequent) collect(item.consequent->predicates[slot], consequent, selected);
        }
        if (index < item.clock_rank.size()) {
            item.clock_rank[index] = encoder.disjunction(selected, encoder.conjunction(item.clock_rank[index], -edge));
        }
    }
    item.clock_rank.front() = encoder.conjunction(item.clock_rank.front(), -edge);
    item.disable_epoch = std::move(next_epoch);
}

sat::Literal explicit_attempt_active(const EncodedProperty& item, std::size_t start, std::size_t end,
    Encoder& encoder, sat::Literal always) {
    const auto& first = item.edge_samples.at(start);
    const auto& last = item.edge_samples.at(end);
    if (!item.property.disable_iff) return last.present;
    if (!item.stateful_disable && item.reset_marker.empty())
        return encoder.conjunction(last.present, -first.disabled);
    if (item.stateful_disable) {
        const auto clear = encoder.equality(first.disable_epoch_before, last.disable_epoch_after, true);
        return encoder.conjunction(last.present, clear.data);
    }
    const auto reset_end = start + item.reset_window();
    if (reset_end >= item.edge_samples.size()) return -always;
    const auto& boundary = item.edge_samples[reset_end];
    const auto clear = encoder.equality(first.disable_epoch_before, boundary.disable_epoch_before, true);
    return encoder.conjunction(last.present,
        encoder.conjunction(boundary.present, encoder.conjunction(clear.data, -boundary.disabled)));
}

bool attempt_active(const lowering::TIRModule& model, const EncodedProperty& item,
                    const SampledTrace& trace, std::size_t start, std::size_t end) {
    const auto disable_after_update = [&](std::size_t frame) {
        if (const auto* observed = trace.post_edge_frame(frame))
            return predicate_true(*item.property.disable_iff, *observed);
        return post_clock_predicate_true(model, *item.property.disable_iff, trace.frame(frame));
    };
    if (item.stateful_disable) {
        if (end >= trace.size()) return false;
        for (auto frame = trace.frame_index(start); frame <= trace.frame_index(end); ++frame) {
            if (disable_after_update(frame)) return false;
            if (!item.reset_marker.empty() &&
                truth(trace.frame(frame).at(item.reset_marker)) == Logic::One) return false;
        }
        return true;
    }
    if (item.post_clock_guard()) return !disable_after_update(trace.frame_index(start));
    if (item.reset_marker.empty()) return true;
    const auto reset_end = start + item.reset_window();
    if (reset_end >= trace.size()) return false;
    const auto final_frame = trace.frame_index(reset_end);
    for (auto frame = trace.frame_index(start); frame <= final_frame; ++frame) {
        const auto& value = trace.frame(frame);
        if (predicate_true(*item.property.disable_iff, value) ||
            (frame < final_frame && truth(value.at(item.reset_marker)) == Logic::One))
            return false;
    }
    return true;
}

SampledTrace property_samples(const lowering::TIRModule& model, const lowering::TIRProperty& property,
    const std::vector<Frame>& trace, const std::vector<Frame>& pre_edge_frames) {
    if (model.clocks.size() > 1) return SampledTrace(pre_edge_frames, trace, property.clock, property.falling_edge);
    return SampledTrace(trace, model.four_state_mixed_edges(), property.falling_edge);
}

Frame replay_sample(const lowering::TIRModule& model,
    const std::vector<const lowering::TIREquation*>& ordered, Frame input, Frame& state, const Frame* previous,
    std::vector<Frame>* pre_edge_frames) {
    if (model.clocks.size() > 1 && (previous || pre_edge_frames)) {
        auto before_edge = evaluate_sample(model, ordered, input, state);
        if (previous) state = advance_state(model, before_edge, previous);
        if (pre_edge_frames) pre_edge_frames->push_back(std::move(before_edge));
    }
    return evaluate_sample(model, ordered, std::move(input), state);
}

std::vector<Frame> replay_trace(const lowering::TIRModule& model,
    const std::vector<const lowering::TIREquation*>& ordered, const std::vector<Rails>& inputs,
    const sat::Result& solved, const MemoryBudget& budget,
    std::vector<Frame>* pre_edge_frames = nullptr) {
    std::vector<Frame> trace;
    auto state = initialized_state(model);
    for (std::size_t frame = 0; frame < inputs.size(); ++frame) {
        budget.check();
        Frame input;
        for (const auto& [name, rails] : inputs[frame]) input.emplace(name, decoded(rails, solved));
        trace.push_back(replay_sample(model, ordered, std::move(input), state,
            trace.empty() ? nullptr : &trace.back(), pre_edge_frames));
        if (model.clocks.size() <= 1 && frame + 1 < inputs.size()) state = advance_state(model, trace.back());
    }
    return trace;
}

const Failure* replay_failures(const lowering::TIRModule& model, const EncodedProperty& item,
    const SampledTrace& trace,
    const sat::Result* solved, sat::Literal zero, const MemoryBudget& budget) {
    using Matches = std::map<std::size_t, std::vector<bool>>;
    Matches antecedent, consequent;
    const auto ends = [&](Matches& cache, const auto& sequence, std::size_t start) -> const auto& {
        auto seen = cache.find(start);
        if (seen == cache.end()) seen = cache.emplace(start, matched_ends(sequence, trace, start, budget)).first;
        return seen->second;
    };
    const Failure* first_failure = nullptr;
    for (const auto& candidate : item.failures) {
        const auto encoded_failure = [&] {
            return solved && decoded({{zero, candidate.literal}}, *solved).data() != 0;
        };
        if (candidate.deadline >= trace.size()) {
            if (encoded_failure()) throw std::logic_error("four-state SVA refers to an unsampled clock edge");
            continue;
        }
        const auto& first = ends(antecedent, item.property.antecedent, candidate.start);
        const bool triggered = !item.property.consequent || first[candidate.antecedent_end];
        const auto& target = item.property.consequent
            ? ends(consequent, *item.property.consequent, candidate.goal_start) : first;
        const bool replayed = triggered && attempt_active(model, item, trace, candidate.start, candidate.deadline) &&
            std::none_of(target.begin(), target.end(), [](bool matched) {
            return matched;
        });
        if (solved && encoded_failure() != replayed) {
            throw std::logic_error("four-state SVA disagrees with source replay");
        }
        if (replayed && (!first_failure || candidate.deadline < first_failure->deadline)) first_failure = &candidate;
    }
    return first_failure;
}

struct CoverMatch {
    std::size_t start;
    std::size_t end;
    std::optional<std::size_t> antecedent_end;
};

std::optional<CoverMatch> replay_cover(const lowering::TIRModule& model, const EncodedProperty& item,
                                      const SampledTrace& trace,
                                      const MemoryBudget& budget) {
    std::optional<CoverMatch> earliest;
    std::map<std::size_t, std::optional<std::size_t>> consequent_matches;
    for (std::size_t start = 0; start < trace.size(); ++start) {
        if (!item.stateful_disable && !attempt_active(model, item, trace, start, start)) continue;
        const auto ends = matched_ends(item.property.antecedent, trace, start, budget);
        for (auto end = start; end < trace.size(); ++end) {
            if (!ends[end]) continue;
            if (!item.property.consequent) {
                if (attempt_active(model, item, trace, start, end) &&
                    (!earliest || end < earliest->end)) earliest = CoverMatch{start, end, std::nullopt};
                break;
            }
            const auto next = end + item.alignment();
            if (next >= trace.size()) continue;
            auto [found, inserted] = consequent_matches.emplace(next, std::nullopt);
            if (inserted) {
                const auto matches = matched_ends(*item.property.consequent, trace, next, budget);
                const auto first = std::find(matches.begin(), matches.end(), true);
                if (first != matches.end()) found->second = static_cast<std::size_t>(first - matches.begin());
            }
            if (found->second && attempt_active(model, item, trace, start, *found->second) &&
                (!earliest || *found->second < earliest->end)) {
                earliest = CoverMatch{start, *found->second, end};
            }
        }
    }
    return earliest;
}

void require_output(std::ofstream& out) {
    out.close();
    if (!out) throw std::runtime_error("cannot write staged four-state evidence");
}

std::string witness_header(const checker::ArtifactMetadata& meta, bool cover) {
    const auto* version = cover ? "Q3A_FOUR_STATE_COVER_WITNESS_1\n" : "Q3A_FOUR_STATE_COUNTEREXAMPLE_WITNESS_1\n";
    return version + meta.model_sha256 + "\n" + meta.query_sha256 + "\n";
}

// Use the source model and caller's bound to determine the width and number of rows.
std::vector<Frame> read_sampled_trace(std::istream& in, const std::string& label,
    const lowering::TIRModule& model, const std::vector<const lowering::TIREquation*>& ordered,
    std::size_t last, const MemoryBudget& budget, const replay::ReplayTiming* timing,
    replay::ReplayTiming::Duration& decode, replay::ReplayTiming::Duration& evaluate,
    std::vector<Frame>* pre_edge_frames = nullptr) {
    using Duration = replay::ReplayTiming::Duration;
    const auto start = [&] { return timing ? timing->start() : replay::ReplayTiming::Clock::time_point{}; };
    const auto elapsed = [&](auto since) { return timing ? timing->elapsed(since) : Duration{}; };
    auto since = start();
    const bool explicit_clocks = model.clocks.size() > 1;
    const auto clock = model.clocks.size() == 1 ? model.clocks.front() : std::string{};
    std::array<char, Word::max_width> bits{};
    std::vector<const lowering::TIRSignal*> inputs;
    std::size_t row_width = 0;
    for (const auto& signal : model.signals) {
        if (signal.role != "input" || signal.name == clock) continue;
        if (signal.width == 0 || signal.width > bits.size()) {
            throw std::invalid_argument("invalid " + label + " input width for " + signal.name);
        }
        inputs.push_back(&signal);
        row_width += signal.width;
    }
    std::vector<Frame> trace;
    auto state = initialized_state(model);
    decode += elapsed(since);
    for (std::size_t sample = 0; sample <= last; ++sample) {
        since = start();
        budget.check();
        Frame input;
        if (!clock.empty()) {
            const bool falling = model.four_state_mixed_edges() ? sample % 2 != 0 : model.four_state_falling_edge;
            input.emplace(clock, Word(1, 0, !falling));
        }
        for (const auto* signal : inputs) {
            const auto width = signal->width;
            if (!in.read(bits.data(), static_cast<std::streamsize>(width)) ||
                std::string_view(bits.data(), width).find('\n') != std::string_view::npos) {
                throw std::invalid_argument("truncated " + label + " at sample " + std::to_string(sample) +
                    " while reading " + signal->name + " (expected " + std::to_string(row_width) + " bits per sample)");
            }
            const auto word = Word::parse(std::string_view(bits.data(), width));
            if (word.bits() != std::string_view(bits.data(), width)) {
                throw std::invalid_argument("noncanonical " + label + " value");
            }
            if (explicit_clocks && word.meta().any() &&
                std::find(model.clocks.begin(), model.clocks.end(), signal->name) != model.clocks.end()) {
                throw std::invalid_argument("four-state replay clock level must be binary: " + signal->name);
            }
            input.emplace(signal->name, word);
        }
        if (in.get() != '\n') {
            throw std::invalid_argument("invalid " + label + " sample boundary at sample " +
                std::to_string(sample) + " (expected newline after " + std::to_string(row_width) + " bits)");
        }
        decode += elapsed(since);
        since = start();
        trace.push_back(replay_sample(model, ordered, std::move(input), state,
            trace.empty() ? nullptr : &trace.back(), pre_edge_frames));
        if (!explicit_clocks && sample < last) state = advance_state(model, trace.back());
        evaluate += elapsed(since);
    }
    since = start();
    if (in.peek() != std::char_traits<char>::eof() || in.bad()) {
        throw std::invalid_argument("unexpected data following " + label);
    }
    decode += elapsed(since);
    return trace;
}

void check_trace_assumptions(const lowering::TIRModule& model,
    const std::vector<EncodedProperty>& assumptions, const std::vector<Frame>& trace,
    const std::vector<Frame>& pre_edge_frames, const std::string& label, const MemoryBudget& budget) {
    for (const auto& assumption : assumptions) {
        const auto samples = property_samples(model, assumption.property, trace, pre_edge_frames);
        if (replay_failures(model, assumption, samples, nullptr, 0, budget)) {
            throw std::invalid_argument(label + " violates an assumption");
        }
    }
}

TraceAssertionResult check_concrete_property(const lowering::TIRModule& model, const EncodedProperty& item,
    const SampledTrace& trace, const MemoryBudget& budget) {
    const auto any_match = [](const auto& ends) {
        return std::find(ends.begin(), ends.end(), true) != ends.end();
    };
    TraceAssertionResult result{item.property.name, 0, 0, std::nullopt};
    const auto fail_at = [&](std::size_t sample) {
        const auto frame = trace.frame_index(sample);
        if (!result.first_failure_sample || frame < *result.first_failure_sample)
            result.first_failure_sample = frame;
    };
    std::map<std::size_t, bool> consequent_matches;
    for (std::size_t start = 0; start < trace.size(); ++start) {
        budget.check();
        if (!item.stateful_disable && !item.reset_marker.empty() && start + item.reset_window() >= trace.size()) {
            ++result.pending_attempts;
            continue;
        }
        if (!item.stateful_disable && !attempt_active(model, item, trace, start, start)) continue;
        const auto antecedent_deadline = start + item.antecedent.expansion.horizon;
        if (!item.consequent) {
            if (antecedent_deadline >= trace.size()) {
                ++result.pending_attempts;
            } else {
                if (!attempt_active(model, item, trace, start, antecedent_deadline)) continue;
                ++result.checked_obligations;
                if (!any_match(matched_ends(item.property.antecedent, trace, start, budget)))
                    fail_at(antecedent_deadline);
            }
            continue;
        }
        bool pending = antecedent_deadline >= trace.size();
        const auto ends = matched_ends(item.property.antecedent, trace, start, budget);
        for (auto end = start; end < trace.size(); ++end) {
            if (!ends[end]) continue;
            const auto next = end + item.alignment();
            const auto deadline = next + item.consequent->expansion.horizon;
            if (deadline >= trace.size()) {
                pending = true;
                continue;
            }
            if (!attempt_active(model, item, trace, start, deadline)) continue;
            ++result.checked_obligations;
            auto [found, inserted] = consequent_matches.emplace(next, false);
            if (inserted)
                found->second = any_match(matched_ends(*item.property.consequent, trace, next, budget));
            if (!found->second) fail_at(deadline);
        }
        if (pending) ++result.pending_attempts;
    }
    return result;
}

ProofResult verify_witness(const std::filesystem::path& path, const checker::ArtifactMetadata& meta,
    const lowering::TIRModule& model, const std::vector<const lowering::TIREquation*>& ordered,
    const EncodedProperty* goal, const Claim& claim, const std::vector<EncodedProperty>& assumptions,
    std::size_t last, bool cover, bool boundary_open, const MemoryBudget& budget,
    const replay::ReplayTiming* timing) {
    const auto start = [&] { return timing ? timing->start() : replay::ReplayTiming::Clock::time_point{}; };
    const auto elapsed = [&](auto since) { return timing ? timing->elapsed(since) : replay::ReplayTiming::Duration{}; };
    auto since = start();
    WriteLockedInput artifact(path);
    auto& in = artifact.stream();
    const std::string label = cover ? "four-state cover witness" : "four-state counterexample witness";
    for (const auto ch : witness_header(meta, cover)) {
        if (in.get() != ch) throw std::invalid_argument(label + " identity differs from the regenerated query");
    }
    auto decode = elapsed(since);
    replay::ReplayTiming::Duration evaluate{};
    std::vector<Frame> pre_edge_frames;
    const bool use_explicit_samples = model.clocks.size() > 1 && (goal || !assumptions.empty());
    auto trace = read_sampled_trace(in, label, model, ordered, last, budget, timing, decode, evaluate,
        use_explicit_samples ? &pre_edge_frames : nullptr);
    since = start();
    check_trace_assumptions(model, assumptions, trace, pre_edge_frames, label, budget);
    std::optional<std::size_t> attempt, failure, antecedent_end, match_sample;
    if (cover) {
        const auto samples = property_samples(model, goal->property, trace, pre_edge_frames);
        const auto match = replay_cover(model, *goal, samples, budget);
        if (!match) throw std::invalid_argument(label + " does not reach the selected property");
        attempt = samples.frame_index(match->start);
        if (match->antecedent_end) antecedent_end = samples.frame_index(*match->antecedent_end);
        match_sample = samples.frame_index(match->end);
    } else if (goal) {
        const auto samples = property_samples(model, goal->property, trace, pre_edge_frames);
        const auto* violation = replay_failures(model, *goal, samples, nullptr, 0, budget);
        if (!violation) throw std::invalid_argument(label + " does not violate the selected assertion");
        attempt = samples.frame_index(violation->start);
        failure = samples.frame_index(violation->deadline);
        if (goal->consequent) antecedent_end = samples.frame_index(violation->antecedent_end);
    } else if (case_match(trace.back().at(claim.signal), *claim.expected)) {
        throw std::invalid_argument(label + " agrees with the claimed output");
    }
    const auto property = elapsed(since);
    since = start();
    artifact.rewind();
    auto hash = sha256_stream(in);
    budget.check();
    if (timing) {
        const auto digest = elapsed(since);
        timing->write(std::cerr, "witness_decode", decode);
        timing->write(std::cerr, "rtl_evaluation", evaluate);
        timing->write(std::cerr, "property_check", property);
        timing->write(std::cerr, "witness_digest", digest);
    }
    return {cover ? ProofOutcome::CoverHit : ProofOutcome::Counterexample,
        meta.model_sha256, meta.query_sha256, {}, std::move(trace), attempt, failure,
        antecedent_end, boundary_open, match_sample, cover, std::move(hash), true};
}

template <typename Stage>
ProofResult publish_evidence(const std::filesystem::path& directory, Stage stage) {
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto staging = directory.parent_path() /
        (".q3a-four-" + std::to_string(q3a::process_id()) + "-" + std::to_string(nonce));
    if (!std::filesystem::create_directory(staging)) throw std::runtime_error("cannot stage four-state evidence");
    try {
        auto result = stage(staging);
        if (q3a::publish_no_replace(staging, directory)) throw std::runtime_error("cannot publish four-state evidence");
        return result;
    } catch (...) {
        std::error_code ignored;
        for (const auto* name : {"query.cnf", "proof.q3adrat", cover_witness_name, counterexample_witness_name}) {
            std::filesystem::remove(staging / name, ignored);
        }
        std::filesystem::remove(staging, ignored);
        throw;
    }
}

} // namespace

ProofResult check_exact(const lowering::TIRModule& model, const Claim& claim,
    std::string_view model_identity, const std::filesystem::path& evidence,
    const MemoryBudget& budget, bool reopen, bool save_counterexample, const replay::ReplayTiming* timing) {
    const bool explicit_clocks = model.clocks.size() > 1;
    const bool mixed = !explicit_clocks && model.four_state_mixed_edges();
    const auto started = timing ? timing->start() : replay::ReplayTiming::Clock::time_point{};
    if (!explicit_clocks && std::any_of(model.signals.begin(), model.signals.end(), [](const auto& signal) {
            return signal.unpacked_array && signal.width > Word::max_width;
        })) throw std::invalid_argument("four-state proof storage exceeds the SAT encoding width; use stimulus replay");
    const auto ordered = schedule_combinational(model);
    if (claim.sample.has_value() != !model.clocks.empty()) {
        throw std::invalid_argument("a sample bound is required for clocked four-state models only");
    }
    const auto last = claim.sample.value_or(0);
    if (last > kMaximumSampleIndex) throw std::invalid_argument("four-state sample index exceeds profile limit");
    const auto slots = (last + 1) / 2;
    unsigned epoch_width = 1;
    for (auto n = last; n > 1; n /= 2) ++epoch_width;
    const auto last_sample_for = [&](const lowering::TIRProperty& property) {
        if (explicit_clocks) return slots - 1;
        return mixed ? (last - static_cast<std::size_t>(property.falling_edge)) / 2 : last;
    };

    std::optional<EncodedProperty> goal;
    bool cover = false;
    std::vector<EncodedProperty> assumptions;
    bool assumption_boundary_open = false;
    for (const auto& item : model.properties) {
        if (item.kind != "assume") continue;
        if (model.clocks.empty() || (!explicit_clocks && item.clock != model.clocks.front())) {
            throw std::invalid_argument("four-state assumptions must use the project sampling clock");
        }
        if (last == 0 && (explicit_clocks || (mixed && item.falling_edge))) continue;
        auto assumption = prepare(model, item, last_sample_for(item), budget);
        assumption_boundary_open |= assumption.alignment() != 0 ||
            assumption.antecedent.expansion.horizon != 0 ||
            (assumption.consequent && assumption.consequent->expansion.horizon != 0);
        assumptions.push_back(std::move(assumption));
    }
    if (claim.expected) {
        const auto target = std::find_if(model.signals.begin(), model.signals.end(), [&](const auto& signal) {
            return signal.name == claim.signal &&
                (signal.role == "output" || (claim.sample && signal.role == "state"));
        });
        if (target == model.signals.end() || target->width != claim.expected->width()) {
            throw std::invalid_argument("four-state claim requires an output with the exact expected width");
        }
    } else {
        const auto found = std::find_if(model.properties.begin(), model.properties.end(),
            [&](const auto& item) { return item.name == claim.signal; });
        if (found == model.properties.end() || (found->kind != "assert" && found->kind != "cover") ||
            model.clocks.empty() || (!explicit_clocks && found->clock != model.clocks.front())) {
            throw std::invalid_argument("expected a named assertion or cover on the four-state sampling clock");
        }
        cover = found->kind == "cover";
        if (explicit_clocks && slots == 0)
            throw std::invalid_argument("no explicit clock edge is possible within the bound");
        if (mixed && found->falling_edge && last == 0)
            throw std::invalid_argument("no falling-edge sample exists within the bound");
        goal.emplace(prepare(model, *found, last_sample_for(*found), budget));
    }
    sat::Solver solver([&](std::uint64_t extra) { budget.check(extra); }, claim.sample.has_value());
    Encoder encoder(solver);
    Rails state;
    for (const auto& [name, word] : initialized_state(model)) state.emplace(name, encoder.constant(word));
    std::vector<Rails> inputs(last + 1);
    Rails signals;
    std::set<std::string> guard_signals;
    for (const auto& assumption : assumptions) {
        if (assumption.post_clock_guard()) collect_signals(*assumption.property.disable_iff, guard_signals);
    }
    if (goal && goal->post_clock_guard()) collect_signals(*goal->property.disable_iff, guard_signals);
    const auto needed = explicit_clocks ? std::vector<std::set<std::string>>{} :
        query_cone(model, ordered, claim, goal, assumptions, guard_signals, last, budget);
    // An assumption on one edge must leave the opposite edge's inputs unconstrained.
    const auto restrictions = mixed || explicit_clocks ? AssumedInputs{} : assumed_inputs(assumptions);
    const bool explicit_properties = explicit_clocks && (goal || !assumptions.empty());
    std::set<std::string> explicit_outputs;
    if (explicit_clocks) {
        explicit_outputs.insert(claim.signal);
        for (auto equation = ordered.rbegin(); equation != ordered.rend(); ++equation) {
            if (explicit_outputs.count((*equation)->target))
                collect_signals((*equation)->expression, explicit_outputs);
        }
    }
    const auto always = encoder.constant(Word(1, 0, 1)).front();
    for (std::size_t frame = 0; frame <= last; ++frame) {
        budget.check();
        const bool falling = mixed ? frame % 2 != 0 : model.four_state_falling_edge;
        for (const auto& signal : model.signals) {
            if (signal.role != "input") continue;
            const bool clock = !explicit_clocks && claim.sample && signal.name == model.clocks.front();
            const bool explicit_clock = explicit_clocks &&
                std::find(model.clocks.begin(), model.clocks.end(), signal.name) != model.clocks.end();
            const auto assigned = restrictions.fixed.find(signal.name);
            const bool has_value = assigned != restrictions.fixed.end() && assigned->second.width() == signal.width;
            EncodedWord rails;
            if (clock) {
                rails = encoder.constant(Word(1, 0, !falling));
            } else if (explicit_clock) {
                rails = {{always.meta, static_cast<sat::Literal>(solver.new_variable())}};
            } else if (has_value) {
                rails = encoder.constant(assigned->second);
            } else if (restrictions.known.count(signal.name)) {
                rails.reserve(signal.width);
                for (std::size_t bit = 0; bit < signal.width; ++bit) {
                    rails.push_back({-always.data, static_cast<sat::Literal>(solver.new_variable())});
                }
            } else {
                rails = encoder.fresh(static_cast<unsigned>(signal.width));
            }
            if (lowering::four_state_binary_input(model, signal.name))
                solver.add_clause({-rails.front().meta});
            inputs[frame].emplace(signal.name, std::move(rails));
        }
        const auto evaluate_rails = [&](bool final_sample = false) {
            signals = inputs[frame];
            signals.insert(state.begin(), state.end());
            for (const auto* equation : ordered) {
                if ((!explicit_clocks && !needed[frame].count(equation->target)) ||
                    (explicit_clocks && final_sample && !explicit_outputs.count(equation->target))) continue;
                budget.check();
                auto rails = encode_expression(encoder, equation->expression, signals);
                if (rails.size() != equation->target_width) throw std::invalid_argument("four-state SAT equation width mismatch");
                signals.emplace(equation->target, std::move(rails));
            }
        };
        if (!explicit_clocks || frame != 0 || last == 0) evaluate_rails(explicit_clocks && last == 0);
        if (explicit_clocks) {
            if (frame != 0) {
                Rails next;
                for (const auto& equation : model.next_state_equations) {
                    if (frame == last && !explicit_properties && !explicit_outputs.count(equation.target)) continue;
                    budget.check();
                    auto before = inputs[frame - 1].at(equation.four_state_clock).front().data;
                    auto now = inputs[frame].at(equation.four_state_clock).front().data;
                    auto edge = equation.falling_edge ? encoder.conjunction(before, -now)
                                                       : encoder.conjunction(-before, now);
                    if (equation.four_state_async_reset) {
                        const auto& reset = *equation.four_state_async_reset;
                        auto before_reset = inputs[frame - 1].at(reset.signal).front().data;
                        auto now_reset = inputs[frame].at(reset.signal).front().data;
                        if (!reset.active_high) {
                            before_reset = -before_reset;
                            now_reset = -now_reset;
                        }
                        const auto pulse = inputs[frame].at(lowering::four_state_reset_marker(reset.signal)).front().data;
                        edge = encoder.disjunction(edge, encoder.disjunction(encoder.conjunction(-before_reset, now_reset), pulse));
                    }
                    const auto* update = &equation.expression;
                    if (equation.target_width > Word::max_width && update->kind == "conditional" &&
                        update->value == "if" && update->operands.size() == 3) {
                        const auto& hold = update->operands[2];
                        if (hold.kind == "signal" && hold.value == equation.target && hold.width == equation.target_width &&
                            update->operands[1].width == equation.target_width) {
                            const auto enable = encoder.procedural_true(encode_expression(encoder, update->operands[0], signals));
                            edge = encoder.conjunction(edge, enable.data);
                            update = &update->operands[1];
                        }
                    }
                    auto value = encode_expression(encoder, *update, signals);
                    if (value.size() != equation.target_width)
                        throw std::invalid_argument("four-state next-state width mismatch");
                    const auto& held = state.at(equation.target);
                    next.emplace(equation.target, value.size() > Word::max_width
                        ? encoder.select_storage(edge, value, held)
                        : encoder.select({{always.meta, edge}}, value, held));
                }
                if (explicit_properties) {
                    Rails observed = inputs[frame];
                    observed.insert(next.begin(), next.end());
                    const auto sample = [&](EncodedProperty& item) {
                        encode_explicit_property_frame(item, encoder, inputs[frame - 1], signals, observed,
                            slots, epoch_width, always.data, budget);
                    };
                    if (goal) sample(*goal);
                    for (auto& assumption : assumptions) sample(assumption);
                }
                state = std::move(next);
                if (frame == last) evaluate_rails(true);
            }
            continue;
        }
        const auto encode_next = [&](const lowering::TIREquation& equation, const Rails& current) {
            if (!mixed || equation.falling_edge == falling)
                return encode_expression(encoder, equation.expression, current);
            const auto& prior = current.at(equation.target);
            if (!equation.four_state_async_reset) return prior;
            const auto& reset = *equation.four_state_async_reset;
            const auto bit = current.at(reset.signal).front().data;
            const auto asserted = reset.active_high ? bit : -bit;
            const auto pulse = current.at(lowering::four_state_reset_marker(reset.signal)).front().data;
            const EncodedWord enable{{always.meta, encoder.disjunction(asserted, pulse)}};
            return encoder.select(enable, encode_expression(encoder, equation.expression, current), prior);
        };
        Rails post_clock;
        if (!guard_signals.empty()) {
            post_clock = signals;
            for (const auto& [reset, polarity] : model.four_state_async_resets) {
                const auto marker = post_clock.find(lowering::four_state_reset_marker(reset));
                if (marker != post_clock.end()) marker->second = encoder.constant(Word(1, 0, 0));
            }
            Rails updated;
            for (const auto& equation : model.next_state_equations) {
                if (guard_signals.count(equation.target)) {
                    budget.check();
                    updated.emplace(equation.target, encode_next(equation, post_clock));
                }
            }
            for (const auto& [reset, polarity] : model.four_state_async_resets) {
                const auto marker = lowering::four_state_reset_marker(reset);
                const auto prior = signals.find(marker);
                if (prior != signals.end()) post_clock.at(marker) = prior->second;
            }
            for (auto& [name, value] : updated) post_clock.at(name) = std::move(value);
        }
        const auto sample_property = [&](EncodedProperty& item) {
            if (mixed) encode_mixed_property_frame(item, encoder, signals, post_clock, falling, budget);
            else encode_property_sample(item, encoder, signals, post_clock, budget);
        };
        if (goal) sample_property(*goal);
        for (auto& assumption : assumptions) sample_property(assumption);
        if (frame == last) break;
        state.clear();
        for (const auto& equation : model.next_state_equations) {
            if (!needed[frame + 1].count(equation.target)) continue;
            budget.check();
            auto rails = encode_next(equation, signals);
            if (rails.size() != equation.target_width) throw std::invalid_argument("four-state next-state width mismatch");
            state.emplace(equation.target, std::move(rails));
        }
    }
    const auto binding = sha256_hex(std::string(goal ? "Q3A-FOUR-STATE-SVA-1\n" : "Q3A-FOUR-STATE-EXACT-1\n") +
        std::string(model_identity) + "\n" + claim.signal + "\n" +
        (claim.expected ? claim.expected->bits() : cover ? "cover" : "assertion") +
        (claim.sample ? "\nsampled " + std::to_string(last) : "") +
        (explicit_clocks ? "\nexplicit-clock-levels-v1" : mixed ? "\nalternating-edges-v1" : ""));
    const auto digest_query = [&] {
        return sha256_generated([&](auto& out) { solver.write_dimacs(out); });
    };
    const auto check_environment = [&](const auto& trace, const auto& pre_edge_frames, const auto& solved) {
        for (const auto& assumption : assumptions) {
            const auto samples = property_samples(model, assumption.property, trace, pre_edge_frames);
            if (replay_failures(model, assumption, samples, &solved, always.meta, budget)) {
                throw std::logic_error("four-state sample violates an environment assumption");
            }
        }
    };
    const auto encode_failures = [&](EncodedProperty& item) {
        item.failures = assertion_failures(item.antecedent, item.consequent, item.alignment(), encoder, always.data, budget);
        if (explicit_clocks || item.property.disable_iff) {
            for (auto& failure : item.failures) {
                auto active = always.data;
                if (explicit_clocks) {
                    active = explicit_attempt_active(item, failure.start, failure.deadline, encoder, always.data);
                } else if (mixed) {
                    active = mixed_attempt_active(item, failure.start, failure.deadline, encoder, always.data);
                } else if (item.stateful_disable) {
                    for (auto sample = failure.start; sample <= failure.deadline; ++sample) {
                        if (!item.reset_marker.empty()) {
                            active = encoder.conjunction(active, -item.disabled_intervals.at(sample));
                        } else {
                            active = encoder.conjunction(active, item.active_attempts.at(sample));
                        }
                    }
                } else {
                    active = item.active_attempts.at(failure.start);
                }
                failure.literal = encoder.conjunction(failure.literal, active);
            }
        }
    };
    for (auto& item : assumptions) {
        encode_failures(item);
        for (const auto& failure : item.failures) solver.add_clause({-failure.literal});
    }
    std::function<sat::Literal(std::size_t, std::size_t)> cover_enabled;
    if (cover && (explicit_clocks || mixed)) {
        cover_enabled = [&](auto start, auto end) {
            return explicit_clocks ? explicit_attempt_active(*goal, start, end, encoder, always.data) :
                                     mixed_attempt_active(*goal, start, end, encoder, always.data);
        };
    }
    const auto hit = cover ? cover_hit_literal(goal->antecedent, goal->consequent, goal->alignment(),
        goal->active_attempts, goal->disabled_intervals, goal->stateful_disable,
        !goal->reset_marker.empty(), encoder, always.data, budget, cover_enabled, explicit_clocks) : -always.data;
    if (goal && !cover) {
        encode_failures(*goal);
        if (goal->failures.empty()) throw std::invalid_argument("no assertion attempt completes within the sample bound");
    }
    const auto query_type = cover ? "four-state-sampled-cover" : goal ? "four-state-sampled-sva" :
        claim.sample ? "four-state-sampled-exact" : query_kind;
    const auto directory = bundle::detail::absolute_windows_file_path(evidence);
    const auto add_goal_clause = [&] {
        if (cover) {
            solver.add_clause({hit});
        } else if (goal) {
            std::vector<sat::Literal> clause;
            for (const auto& failure : goal->failures) clause.push_back(failure.literal);
            solver.add_clause(clause);
        } else {
            const auto matches = encoder.equality(signals.at(claim.signal), encoder.constant(*claim.expected), true);
            solver.add_clause({-matches.data});
        }
    };
    const auto* witness_name = cover ? cover_witness_name : counterexample_witness_name;
    const auto replay_saved = [&](const auto& path, const auto& meta) {
        return verify_witness(path, meta, model, ordered, goal ? &*goal : nullptr, claim, assumptions,
            last, cover, assumption_boundary_open, budget, timing);
    };
    if (reopen) {
        const auto* other = cover ? counterexample_witness_name : cover_witness_name;
        if (std::filesystem::exists(directory / other)) {
            throw std::invalid_argument("four-state evidence contains a witness of another claim kind");
        }
        if (std::filesystem::exists(directory / witness_name)) {
            if (std::filesystem::exists(directory / "query.cnf") || std::filesystem::exists(directory / "proof.q3adrat")) {
                throw std::invalid_argument("ambiguous four-state witness evidence directory");
            }
            add_goal_clause();
            const checker::ArtifactMetadata meta{query_type, checker::kCheckerId, binding, digest_query()};
            solver = sat::Solver{};
            if (timing) timing->write(std::cerr, "query_regeneration", timing->elapsed(started));
            return replay_saved(directory / witness_name, meta);
        }
    }

    sat::Limits limits;
    limits.decisions = 1000000;
    if (!assumptions.empty()) {
        const auto environment = solver.solve(limits);
        if (environment.status != sat::Status::Satisfiable) {
            const auto outcome = environment.status == sat::Status::Unsatisfiable
                ? ProofOutcome::Inconsistent : ProofOutcome::Unknown;
            ProofResult result{outcome, binding, digest_query(), {}, {}};
            result.cover = cover;
            return result;
        }
        std::vector<Frame> pre_edge_frames;
        const auto trace = replay_trace(model, ordered, inputs, environment, budget,
            explicit_properties ? &pre_edge_frames : nullptr);
        check_environment(trace, pre_edge_frames, environment);
    }
    add_goal_clause();
    const auto query_hash = digest_query();
    const checker::ArtifactMetadata meta{query_type, checker::kCheckerId, binding, query_hash};
    if (reopen) {
        solver = sat::Solver{};
        inputs.clear();
        signals.clear();
        state.clear();
        auto result = verify(directory, meta, budget);
        result.cover = cover;
        return result;
    }
    if (std::filesystem::exists(directory)) throw std::invalid_argument("four-state evidence directory already exists");

    limits.record_drat_proof = true;
    limits.proof_records = 250000;
    auto solved = solver.solve(limits);
    if (solved.status == sat::Status::Unknown) {
        ProofResult result{ProofOutcome::Unknown, binding, query_hash, {}, {}};
        result.cover = cover;
        return result;
    }
    if (solved.status == sat::Status::Satisfiable) {
        solver = sat::Solver{};
        std::vector<Frame> pre_edge_frames;
        auto trace = replay_trace(model, ordered, inputs, solved, budget,
            explicit_properties ? &pre_edge_frames : nullptr);
        check_environment(trace, pre_edge_frames, solved);
        const auto save_witness = [&] {
            return publish_evidence(directory, [&](const auto& staged) {
                const auto path = staged / witness_name;
                std::ofstream artifact(path, std::ios::binary);
                artifact << witness_header(meta, cover);
                const auto clock = model.clocks.size() == 1 ? model.clocks.front() : std::string{};
                for (const auto& frame : trace) {
                    budget.check();
                    for (const auto& signal : model.signals) {
                        if (signal.role == "input" && signal.name != clock) {
                            artifact << frame.at(signal.name).bits();
                        }
                    }
                    artifact << '\n';
                }
                require_output(artifact);
                trace.clear();
                auto result = replay_saved(path, meta);
                result.witness_revalidated = false;
                return result;
            });
        };
        if (cover) return save_witness();
        std::optional<std::size_t> attempt, failure, antecedent_end;
        if (goal) {
            const auto samples = property_samples(model, goal->property, trace, pre_edge_frames);
            const auto* witness = replay_failures(model, *goal, samples, &solved, always.meta, budget);
            if (!witness) throw std::logic_error("four-state assertion violation failed source replay");
            attempt = samples.frame_index(witness->start);
            failure = samples.frame_index(witness->deadline);
            if (goal->consequent) antecedent_end = samples.frame_index(witness->antecedent_end);
        } else {
            const auto actual = trace.back().at(claim.signal);
            if (case_match(actual, *claim.expected) ||
                !case_match(actual, decoded(signals.at(claim.signal), solved))) {
                throw std::logic_error("four-state counterexample failed independent source replay");
            }
        }
        budget.check();
        if (save_counterexample) return save_witness();
        return {ProofOutcome::Counterexample, binding, query_hash, {}, std::move(trace),
            attempt, failure, antecedent_end, assumption_boundary_open};
    }

    return publish_evidence(directory, [&](const auto& staging) {
        std::ofstream query(staging / "query.cnf", std::ios::binary);
        solver.write_dimacs(query);
        require_output(query);
        solver = sat::Solver{};
        {
            std::ofstream artifact(staging / "proof.q3adrat", std::ios::binary);
            checker::ProofResult proof{checker::ProofStatus::Unsatisfiable, 0, std::move(solved.drat_additions), {}};
            if (!checker::write_drat_artifact(proof, meta, artifact).accepted) {
                throw std::logic_error("cannot create four-state proof artifact");
            }
            require_output(artifact);
        }
        inputs.clear();
        signals.clear();
        state.clear();
        auto result = verify(staging, meta, budget);
        result.outcome = ProofOutcome::Proven;
        result.cover = cover;
        return result;
    });
}

ProofResult replay_stimulus(const lowering::TIRModule& model, std::optional<std::string_view> cover,
    std::size_t last, const std::filesystem::path& stimulus, const MemoryBudget& budget,
    std::vector<TraceAssertionResult>* assertions) {
    if (model.clocks.empty() || last > kMaximumSampleIndex)
        throw std::invalid_argument("stimulus replay requires clocked RTL and a supported sample bound");
    const bool explicit_clocks = model.clocks.size() > 1;
    auto goal = model.properties.end();
    if (cover) {
        goal = std::find_if(model.properties.begin(), model.properties.end(), [&](const auto& item) {
            return item.kind == "cover" && item.name == *cover &&
                (explicit_clocks || item.clock == model.clocks.front());
        });
        if (goal == model.properties.end())
            throw std::invalid_argument("stimulus replay requires a cover on the sampling clock");
    } else if (!assertions && !explicit_clocks) {
        throw std::invalid_argument("single-clock stimulus replay requires a cover or assertion checking");
    }
    WriteLockedInput input(stimulus);
    auto& stream = input.stream();
    const bool mixed = model.four_state_mixed_edges();
    const std::string_view header = explicit_clocks ? "Q3A_FOUR_STATE_STIMULUS_3\n" :
        mixed ? "Q3A_FOUR_STATE_STIMULUS_2\n" : "Q3A_FOUR_STATE_STIMULUS_1\n";
    for (const auto ch : header) {
        if (stream.get() != ch) throw std::invalid_argument("invalid four-state stimulus header");
    }
    replay::ReplayTiming::Duration decode{}, evaluate{};
    std::vector<Frame> pre_edge_frames;
    auto trace = read_sampled_trace(stream, "four-state stimulus", model, schedule_combinational(model),
        last, budget, nullptr, decode, evaluate, explicit_clocks && !model.properties.empty() ? &pre_edge_frames : nullptr);
    const auto samples_for = [&](const lowering::TIRProperty& property) {
        return property_samples(model, property, trace, pre_edge_frames);
    };
    bool boundary_open = false;
    for (const auto& item : model.properties) {
        if (item.kind != "assume") continue;
        if (!explicit_clocks && item.clock != model.clocks.front())
            throw std::invalid_argument("stimulus assumptions must use the sampling clock");
        const auto samples = samples_for(item);
        if (samples.size() == 0) continue;
        const auto assumption = prepare(model, item, samples.size() - 1, budget);
        boundary_open |= assumption.alignment() != 0 ||
            assumption.antecedent.expansion.horizon != 0 ||
            (assumption.consequent && assumption.consequent->expansion.horizon != 0);
        if (check_concrete_property(model, assumption, samples, budget).first_failure_sample)
            throw std::invalid_argument("four-state stimulus violates assumption: " + item.name);
    }
    std::optional<std::size_t> first_failure;
    if (assertions) {
        for (const auto& item : model.properties) {
            if (item.kind != "assert") continue;
            if (!explicit_clocks && item.clock != model.clocks.front())
                throw std::invalid_argument("stimulus assertions must use the sampling clock");
            const auto samples = samples_for(item);
            if (samples.size() == 0) {
                assertions->push_back({item.name, 0, 0, std::nullopt});
                continue;
            }
            auto check = check_concrete_property(model, prepare(model, item, samples.size() - 1, budget), samples, budget);
            if (check.first_failure_sample && (!first_failure || *check.first_failure_sample < *first_failure))
                first_failure = check.first_failure_sample;
            assertions->push_back(std::move(check));
        }
    }
    std::optional<CoverMatch> match;
    if (cover) {
        const auto samples = samples_for(*goal);
        if (samples.size() != 0) {
            match = replay_cover(model, prepare(model, *goal, samples.size() - 1, budget), samples, budget);
            if (match) {
                match->start = samples.frame_index(match->start);
                match->end = samples.frame_index(match->end);
                if (match->antecedent_end) match->antecedent_end = samples.frame_index(*match->antecedent_end);
            }
        }
    }
    input.rewind();
    auto digest = sha256_stream(stream);
    budget.check();
    return {match ? ProofOutcome::CoverHit : ProofOutcome::Unknown, {}, {}, {}, std::move(trace),
        match ? std::optional{match->start} : std::nullopt, first_failure,
        match ? match->antecedent_end : std::nullopt, boundary_open,
        match ? std::optional{match->end} : std::nullopt, cover.has_value(), std::move(digest), false};
}

std::string save_waveform(const std::filesystem::path& path, const lowering::TIRModule& model,
                          const ProofResult& result, const MemoryBudget& budget) {
    const auto target = bundle::detail::absolute_windows_file_path(path);
    if (!target.has_filename() || std::filesystem::exists(target) || result.trace.empty()) {
        throw std::invalid_argument("four-state waveform requires a replayed trace and an unused output path");
    }

    std::string scope = "__q3a_diagnostic";
    const auto occupied = [&](const std::string& name) {
        return std::any_of(model.signals.begin(), model.signals.end(), [&](const auto& signal) {
            return signal.name == name || signal.name.compare(0, name.size() + 1, name + ".") == 0;
        });
    };
    for (std::size_t suffix = 1; occupied(scope); ++suffix) scope = "__q3a_diagnostic_" + std::to_string(suffix);

    std::vector<lowering::TIRSignal> markers;
    std::map<std::string, std::size_t> marker_samples;
    const auto add_marker = [&](const char* name, const auto& sample) {
        if (!sample) return;
        auto full_name = scope + "." + name;
        marker_samples.emplace(full_name, *sample);
        markers.emplace_back(std::move(full_name), 1, false, "diagnostic", frontend::SourceLocation{});
    };
    add_marker("attempt_sample", result.attempt_sample);
    add_marker("antecedent_end_sample", result.antecedent_end_sample);
    add_marker("match_sample", result.match_sample);
    add_marker("failure_sample", result.failure_sample);

    trace::CaptureSignals emitted;
    for (const auto& signal : model.signals) {
        if (model.clocks.size() > 1 || model.four_state_mixed_edges() ||
            std::find(model.clocks.begin(), model.clocks.end(), signal.name) == model.clocks.end()) {
            emitted.push_back(&signal);
        }
    }
    for (const auto& marker : markers) emitted.push_back(&marker);
    constexpr std::uint64_t maximum_payload = 128 * 1024 * 1024;
    std::uint64_t bytes_per_sample = 32 + 16 * model.clocks.size();
    for (const auto* signal : emitted) bytes_per_sample += signal->width + 24;
    if (emitted.size() + model.clocks.size() > 100000 ||
        result.trace.size() > maximum_payload / bytes_per_sample) {
        throw MemoryBudgetExceeded("four-state waveform exceeds the export size limit");
    }

    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto staging = target.parent_path() /
        (".q3a-four-vcd-" + std::to_string(q3a::process_id()) + "-" + std::to_string(nonce));
    if (!std::filesystem::create_directory(staging)) throw std::runtime_error("cannot stage four-state waveform");
    const auto file = staging / "result.vcd";
    try {
        std::ofstream out(file, std::ios::binary);
        trace::write_logic_vcd(out, model, result.trace.size(), emitted, [&](std::size_t sample, const auto& signal) {
            if (&signal == emitted.front()) budget.check();
            if (signal.role == "diagnostic") {
                return std::string(1, marker_samples.at(signal.name) == sample ? '1' : '0');
            }
            return result.trace.at(sample).at(signal.name).bits();
        });
        require_output(out);
        std::string digest;
        {
            WriteLockedInput checked(file);
            digest = sha256_stream(checked.stream());
        }
        budget.check();
        if (q3a::publish_no_replace(file, target)) throw std::runtime_error("cannot publish four-state waveform");
        std::error_code ignored;
        std::filesystem::remove(staging, ignored);
        return digest;
    } catch (...) {
        std::error_code ignored;
        std::filesystem::remove(file, ignored);
        std::filesystem::remove(staging, ignored);
        throw;
    }
}

} // namespace q3a::four_state
