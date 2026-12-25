#include "transition_encoder.hpp"
#include "../lowering/packed_value.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <limits>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace q3a::sat {

Status TransitionCnfEncoder::assertion_activity(
    const AssertionQuery& query, const std::vector<std::int8_t>& feasible_assignment) {
    if (query.always_active) return Status::Satisfiable;
    if (query.activation_literals.empty()) return Status::Unsatisfiable;
    const auto active = std::any_of(query.activation_literals.begin(),
        query.activation_literals.end(), [&](Literal literal) {
            const auto variable = static_cast<std::size_t>(
                literal < 0 ? -static_cast<std::int64_t>(literal) : literal);
            return feasible_assignment.at(variable) == (literal > 0 ? 1 : 0);
        });
    if (active) return Status::Satisfiable;
    return solver_.solve_with_temporary_clause(query.activation_literals).status;
}
namespace {

constexpr std::uint64_t kMaximumTransitions = 10000;
constexpr std::size_t kMaximumSequenceExpansions = 4096;
constexpr std::uint64_t kMaximumSequencePredicateEvaluations = 1000000;

bool is_state_role(const std::string& role) {
    return role == "state" || role == "history_data" ||
        role == "history_valid";
}

std::string source_prefix(const frontend::SourceLocation& location) {
    if (location.file.empty()) return {};
    return location.file + ":" + std::to_string(location.line) + ":" +
        std::to_string(location.column) + ": ";
}

} // namespace

TransitionCnfEncoder::TransitionCnfEncoder(
    Solver& solver, const lowering::TIRModule& module)
    : solver_(solver), module_(module) {
    if (module_.semantic_profile == frontend::kFourStateProfile) {
        throw std::invalid_argument("four-state models require the development evaluator");
    }
    if (module_.clocks.size() > 1) {
        throw std::invalid_argument(
            "transition CNF supports exactly one synchronous clock domain");
    }
    for (const auto& signal : module_.signals) {
        if (signal.name.empty() || signal.width == 0 ||
            signal.width > lowering::PackedValue::max_storage_width) {
            throw std::invalid_argument(source_prefix(signal.location) +
                "signal has an empty name or width outside the packed profile: " + signal.name);
        }
        if (signal.role != "input" && signal.role != "output" && signal.role != "initial_predicate" &&
            signal.role != "internal" && !is_state_role(signal.role)) {
            throw std::invalid_argument(source_prefix(signal.location) +
                "unsupported T-IR signal role '" + signal.role + "'");
        }
    }
    constexpr std::uint64_t index_estimate_bytes_per_signal = 64;
    const auto signal_count = static_cast<std::uint64_t>(module_.signals.size());
    if (signal_count > std::numeric_limits<std::uint64_t>::max() /
            index_estimate_bytes_per_signal) {
        throw std::length_error("transition signal-index estimate overflows byte accounting");
    }
    solver_.preflight_memory(signal_count * index_estimate_bytes_per_signal);
    signal_indices_.reserve(module_.signals.size());
    for (std::size_t index = 0; index < module_.signals.size(); ++index) {
        const auto& signal = module_.signals[index];
        if (!signal_indices_.emplace(signal.name, index).second) {
            throw std::invalid_argument(source_prefix(signal.location) +
                "duplicate TIR signal: " + signal.name);
        }
    }
    validate();
}

void TransitionCnfEncoder::release_frame_storage() noexcept {
    symbolic_memories_.clear();
    std::vector<FrameSignals>().swap(frames_);
    std::vector<std::unique_ptr<TirBitBlaster>>().swap(bitblasters_);
    decltype(signal_indices_)().swap(signal_indices_);
    frame_local_predicate_ = nullptr;
    std::vector<Literal>().swap(frame_local_literals_);
}

Literal TransitionCnfEncoder::encode_query_predicate(
    std::size_t frame, const lowering::TypedExpression& predicate) {
    if (&predicate == frame_local_predicate_ && !frame_local_literals_.empty())
        return frame_local_literals_.at(frame);
    return bitblasters_[frame]->encode_predicate(predicate);
}

TransitionCnfEncoder::FrameSignals::FrameSignals(
    const std::vector<lowering::TIRSignal>& signals,
    const std::unordered_map<std::string_view, std::size_t>& indices,
    const TirBitBlaster::SignalVariables& values)
    : signals_(&signals), indices_(&indices), values_(&values) {}

TransitionCnfEncoder::LiteralView TransitionCnfEncoder::FrameSignals::at(
    std::string_view name) const {
    const auto found = indices_->find(name);
    if (found == indices_->end()) throw std::out_of_range("encoded frame has no signal '" + std::string(name) + "'");
    return at_index(found->second);
}

TransitionCnfEncoder::LiteralView TransitionCnfEncoder::FrameSignals::at_index(
    std::size_t signal_index) const {
    if (signal_index >= signals_->size()) {
        throw std::out_of_range("encoded frame omits signal index " + std::to_string(signal_index));
    }
    const auto found = values_->find(signals_->at(signal_index).name);
    if (found == values_->end()) {
        throw std::out_of_range("encoded frame omits signal '" +
            signals_->at(signal_index).name + "'");
    }
    return LiteralView(found->second.data(), found->second.size());
}

bool TransitionCnfEncoder::FrameSignals::contains(std::string_view name) const {
    const auto found = indices_->find(name);
    if (found == indices_->end()) return false;
    return values_->find(signals_->at(found->second).name) != values_->end();
}

void TransitionCnfEncoder::validate() const {
    constexpr std::uint8_t kInitialValue = 1U << 0;
    constexpr std::uint8_t kCombinationalDriver = 1U << 1;
    constexpr std::uint8_t kNextStateDriver = 1U << 2;
    solver_.preflight_memory(static_cast<std::uint64_t>(module_.signals.size()));
    std::vector<std::uint8_t> signal_flags(module_.signals.size(), 0);

    for (const auto& initial : module_.initial_values) {
        const auto found = signal_indices_.find(initial.signal);
        if (found == signal_indices_.end()) {
            throw std::invalid_argument(source_prefix(initial.location) +
                "T-IR initial value must uniquely constrain an input or state signal at its declared width: '" +
                initial.signal + "'");
        }
        const auto index = found->second;
        const auto& signal = module_.signals[index];
        const bool reset_predicate = signal.role == "initial_predicate" && signal.width == 1 &&
            !signal.is_signed && initial.value.width() == 1 && initial.value.bit(0);
        if ((signal.role != "input" && !is_state_role(signal.role) && !reset_predicate) ||
            initial.value.width() != signal.width || !initial.value.fits(signal.width) ||
            (signal_flags[index] & kInitialValue) != 0) {
            throw std::invalid_argument(source_prefix(initial.location) +
                "T-IR initial value must uniquely constrain an input or state signal at its declared width: '" +
                initial.signal + "'");
        }
        signal_flags[index] |= kInitialValue;
    }

    for (const auto& guard : module_.history_guards) {
        for (const auto& name : guard.state_chain) {
            const auto found = signal_indices_.find(name);
            if (found == signal_indices_.end()) {
                throw std::invalid_argument(
                    "history guard references a missing or invalid one-bit state: '" + name + "'");
            }
            const auto& signal = module_.signals[found->second];
            if (signal.role != "history_valid" || signal.width != 1) {
                throw std::invalid_argument(
                    "history guard references a missing or invalid one-bit state: '" + name + "'");
            }
        }
    }

    const std::function<void(const lowering::TypedExpression&)> validate_expression =
        [&](const lowering::TypedExpression& expression) {
            if (expression.kind == "signal") {
                const auto found = signal_indices_.find(expression.value);
                if (found == signal_indices_.end()) {
                    throw std::invalid_argument(source_prefix(expression.location) +
                        "T-IR expression references unknown signal '" + expression.value + "'");
                }
                const auto& signal = module_.signals[found->second];
                if (expression.width != signal.width || expression.is_signed != signal.is_signed) {
                    throw std::invalid_argument(source_prefix(expression.location) +
                        "T-IR expression type disagrees with signal '" + expression.value + "'");
                }
            }
            for (const auto& operand : expression.operands) validate_expression(operand);
        };

    for (const auto& equation : module_.combinational_equations) {
        const auto found = signal_indices_.find(equation.target);
        if (found == signal_indices_.end()) {
            throw std::invalid_argument(source_prefix(equation.location) +
                "combinational equation targets unknown signal '" + equation.target + "'");
        }
        const auto index = found->second;
        const auto& target = module_.signals[index];
        if (target.role == "input" || is_state_role(target.role)) {
            throw std::invalid_argument(source_prefix(equation.location) +
                "combinational equation cannot drive " + target.role +
                " signal '" + equation.target + "'");
        }
        if ((signal_flags[index] & kCombinationalDriver) != 0) {
            throw std::invalid_argument(source_prefix(equation.location) +
                "multiple combinational drivers for '" + equation.target + "'");
        }
        if (equation.target_width != target.width || equation.expression.width != target.width) {
            throw std::invalid_argument(source_prefix(equation.location) +
                "combinational equation width mismatch for '" + equation.target + "'");
        }
        signal_flags[index] |= kCombinationalDriver;
        validate_expression(equation.expression);
    }

    for (const auto& equation : module_.next_state_equations) {
        const auto found = signal_indices_.find(equation.target);
        if (found == signal_indices_.end()) {
            throw std::invalid_argument(source_prefix(equation.location) +
                "next-state equation targets unknown signal '" + equation.target + "'");
        }
        const auto index = found->second;
        const auto& target = module_.signals[index];
        if (!is_state_role(target.role)) {
            throw std::invalid_argument(source_prefix(equation.location) +
                "next-state equation target is not state: '" + equation.target + "'");
        }
        if ((signal_flags[index] & kNextStateDriver) != 0) {
            throw std::invalid_argument(source_prefix(equation.location) +
                "multiple next-state drivers for '" + equation.target + "'");
        }
        if (equation.target_width != target.width || equation.expression.width != target.width) {
            throw std::invalid_argument(source_prefix(equation.location) +
                "next-state equation width mismatch for '" + equation.target + "'");
        }
        signal_flags[index] |= kNextStateDriver;
        validate_expression(equation.expression);
    }

    for (std::size_t index = 0; index < module_.signals.size(); ++index) {
        const auto& signal = module_.signals[index];
        const auto flags = signal_flags[index];
        if (signal.role == "initial_predicate" &&
            (flags & (kInitialValue | kCombinationalDriver)) != (kInitialValue | kCombinationalDriver)) {
            throw std::invalid_argument(source_prefix(signal.location) +
                "startup reset predicate requires a combinational driver and frame-zero constraint");
        }
        if (is_state_role(signal.role) && (flags & kNextStateDriver) == 0) {
            throw std::invalid_argument(source_prefix(signal.location) +
                "state signal has no next-state equation: '" + signal.name + "'");
        }
        if (signal.role == "output" &&
            (flags & (kCombinationalDriver | kNextStateDriver)) == 0) {
            throw std::invalid_argument(source_prefix(signal.location) +
                "output has no driver in the lowered transition model: '" + signal.name + "'");
        }
    }
}

void TransitionCnfEncoder::equate(
    LiteralView left,
    const std::vector<Literal>& right,
    const lowering::TIREquation& equation) {
    if (left.size() != right.size()) {
        throw std::invalid_argument(source_prefix(equation.location) +
            "bit-blasted equation width mismatch for '" + equation.target + "'");
    }
    for (std::size_t bit = 0; bit < left.size(); ++bit) {
        solver_.add_clause({static_cast<Literal>(-left[bit]), right[bit]});
        solver_.add_clause({left[bit], static_cast<Literal>(-right[bit])});
    }
}

void TransitionCnfEncoder::validate_property_clock_and_guard(
    const lowering::TIRProperty& property) const {
    if (frames_.empty()) {
        throw std::logic_error("encode transition frames before compiling properties");
    }
    if (module_.clocks.size() != 1 || property.clock != module_.clocks.front()) {
        throw std::invalid_argument(source_prefix(property.location) +
            "bounded property clock must match the module's single clock");
    }
    for (const auto* guard_name : {&property.history_guard_signal,
             &lowering::antecedent_history_guard(property),
             &lowering::consequent_history_guard(property)}) {
        if (guard_name->empty()) continue;
        if (!frames_.front().contains(*guard_name) ||
            frames_.front().at(*guard_name).size() != 1) {
            throw std::invalid_argument(source_prefix(property.location) +
                "property history guard is missing or is not one bit");
        }
    }
}

void TransitionCnfEncoder::validate_property_expression(
    const lowering::TypedExpression& expression) const {
    if (expression.kind == "signal" || expression.kind == "history_ref") {
        const auto found = signal_indices_.find(expression.value);
        if (found == signal_indices_.end()) {
            throw std::invalid_argument(source_prefix(expression.location) +
                "property references missing or type-mismatched signal '" +
                expression.value + "'");
        }
        const auto& signal = module_.signals[found->second];
        if (signal.width != expression.width || signal.is_signed != expression.is_signed) {
            throw std::invalid_argument(source_prefix(expression.location) +
                "property references missing or type-mismatched signal '" +
                expression.value + "'");
        }
    }
    for (const auto& operand : expression.operands) {
        validate_property_expression(operand);
    }
}

std::uint64_t TransitionCnfEncoder::sequence_max_offset(
    const lowering::TIRSequence& sequence) const {
    for (const auto& transition : sequence.automaton.transitions) {
        validate_property_expression(transition.predicate);
    }
    return lowering::sequence_maximum_offset(sequence);
}

Literal TransitionCnfEncoder::make_and(Literal left, Literal right) {
    if (left == 0) return right;
    if (right == 0) return left;
    if (left == right) return left;
    const auto result = static_cast<Literal>(solver_.new_variable());
    solver_.add_clause({static_cast<Literal>(-result), left});
    solver_.add_clause({static_cast<Literal>(-result), right});
    solver_.add_clause({result, static_cast<Literal>(-left),
                        static_cast<Literal>(-right)});
    return result;
}

Literal TransitionCnfEncoder::make_or(Literal left, Literal right) {
    if (left == 0) return right;
    if (right == 0) return left;
    if (left == right) return left;
    const auto result = static_cast<Literal>(solver_.new_variable());
    solver_.add_clause({static_cast<Literal>(-left), result});
    solver_.add_clause({static_cast<Literal>(-right), result});
    solver_.add_clause({static_cast<Literal>(-result), left, right});
    return result;
}

std::vector<TransitionCnfEncoder::SequenceMatch>
TransitionCnfEncoder::sequence_matches(
    const lowering::TIRSequence& sequence,
    std::size_t start_frame,
    std::uint64_t& predicate_budget) {
    std::vector<SequenceMatch> matches;
    const auto last_frame = frames_.size() - 1;
    const auto paths = lowering::sequence_paths(sequence);
    for (const auto& path : paths) {
        std::vector<SequenceMatch> partial{{start_frame, 0}};
        for (auto index = path.begin; index < path.end; ++index) {
            const auto& transition = sequence.automaton.transitions[index];
            std::vector<SequenceMatch> next;
            const bool can_converge = partial.size() > 1 &&
                transition.repeat_min != transition.repeat_max;
            std::unordered_map<std::size_t, std::size_t> endpoint_slots;
            for (const auto& previous : partial) {
                if (transition.delay_cycles > last_frame - previous.end_frame) continue;
                const auto term_start = previous.end_frame +
                    static_cast<std::size_t>(transition.delay_cycles);
                const auto fitting = std::min<std::uint64_t>(transition.repeat_max, frames_.size() - term_start);
                if (fitting < transition.repeat_min) continue;
                Literal term_match = 0;
                for (std::uint64_t repeat = 1; repeat <= fitting; ++repeat) {
                    if (predicate_budget == 0) {
                        throw std::invalid_argument(
                            "sequence predicate expansion exceeds the BMC budget of 1000000 evaluations");
                    }
                    --predicate_budget;
                    const auto sample = term_start + static_cast<std::size_t>(repeat - 1);
                    term_match = make_and(term_match,
                        encode_query_predicate(sample, transition.predicate));
                    if (repeat < transition.repeat_min) continue;
                    const auto match_literal = make_and(previous.match_literal, term_match);
                    // All continuations from this automaton state and end frame
                    // see the same samples. Their enabling conditions can be ORed.
                    if (can_converge) {
                        const auto [slot, inserted] = endpoint_slots.try_emplace(sample, next.size());
                        if (!inserted) {
                            auto& merged = next[slot->second].match_literal;
                            merged = make_or(merged, match_literal);
                            continue;
                        }
                    }
                    next.push_back(SequenceMatch{sample, match_literal});
                    if (next.size() > kMaximumSequenceExpansions) {
                        throw std::invalid_argument(
                            "sequence match count exceeds the BMC limit of 4096 paths");
                    }
                }
            }
            partial = std::move(next);
            if (partial.empty()) break;
        }
        if (paths.size() == 1) return partial;
        matches.insert(matches.end(), partial.begin(), partial.end());
    }
    return matches;
}

void TransitionCnfEncoder::constrain_assumptions() {
    if (frames_.empty()) {
        throw std::logic_error("encode transition frames before compiling properties");
    }
    constrain_assumptions(frames_.size() - 1, false);
}

void TransitionCnfEncoder::constrain_assumptions(
    std::size_t last_relevant_frame) {
    constrain_assumptions(last_relevant_frame, true);
}

void TransitionCnfEncoder::constrain_assumptions(
    std::size_t last_relevant_frame,
    bool truncate_open_temporal_tail,
    std::size_t first_start) {
    if (frames_.empty()) {
        throw std::logic_error("encode transition frames before compiling properties");
    }
    const auto last_frame = std::min(frames_.size() - 1, last_relevant_frame);
    assumptions_boundary_incomplete_ = false;
    for (const auto& property : module_.properties) {
        if (property.kind != "assume") continue;
        validate_property_clock_and_guard(property);
        if (property.implication.empty() || property.implication == "sequence") {
            const auto assumption_horizon =
                lowering::bounded_scalar_sequence_horizon(property.antecedent);
            if (property.consequent.has_value() || !assumption_horizon.has_value()) {
                throw std::invalid_argument(source_prefix(property.location) +
                    "assumption constraint requires a bounded linear sequence");
            }
            for (const auto& transition : property.antecedent.automaton.transitions) {
                validate_property_expression(transition.predicate);
            }
            if (truncate_open_temporal_tail &&
                *assumption_horizon > last_frame) {
                continue;
            }
            const auto last_assumption_start = truncate_open_temporal_tail
                ? last_frame - static_cast<std::size_t>(*assumption_horizon)
                : last_frame;
            auto predicate_budget = kMaximumSequencePredicateEvaluations;
            for (std::size_t start = first_start; start <= last_assumption_start; ++start) {
                if (*assumption_horizon > last_frame - start) {
                    assumptions_boundary_incomplete_ = true;
                    continue;
                }
                const auto matches = sequence_matches(
                    property.antecedent, start, predicate_budget);
                if (matches.empty()) {
                    throw std::logic_error(
                        "complete assumption horizon produced no sequence expansion");
                }
                Literal sequence_match = 0;
                for (const auto& match : matches) {
                    sequence_match = make_or(sequence_match, match.match_literal);
                }
                const auto& guard_name =
                    lowering::antecedent_history_guard(property);
                if (guard_name.empty()) {
                    solver_.add_clause({sequence_match});
                } else {
                    const auto guard = frames_[start].at(
                        guard_name).front();
                    solver_.add_clause({static_cast<Literal>(-guard), sequence_match});
                }
            }
            continue;
        }
        if (property.implication == "overlapped" &&
            property.consequent.has_value() &&
            lowering::is_same_sample_sequence(property.antecedent) &&
            lowering::is_same_sample_sequence(*property.consequent)) {
            std::vector<Literal> antecedent_values;
            antecedent_values.reserve(property.antecedent.automaton.transitions.size());
            for (const auto& transition : property.antecedent.automaton.transitions) {
                validate_property_expression(transition.predicate);
            }
            for (const auto& transition : property.consequent->automaton.transitions) {
                validate_property_expression(transition.predicate);
            }
            for (std::size_t frame = first_start; frame <= last_frame; ++frame) {
                antecedent_values.clear();
                for (const auto& transition : property.antecedent.automaton.transitions) {
                    antecedent_values.push_back(
                        encode_query_predicate(frame, transition.predicate));
                }
                for (const auto& transition : property.consequent->automaton.transitions) {
                    std::vector<Literal> clause;
                    clause.reserve(antecedent_values.size() + 3);
                    const auto& antecedent_guard =
                        lowering::antecedent_history_guard(property);
                    const auto& consequent_guard =
                        lowering::consequent_history_guard(property);
                    if (!antecedent_guard.empty()) {
                        const auto guard = frames_[frame].at(
                            antecedent_guard).front();
                        clause.push_back(static_cast<Literal>(-guard));
                    }
                    if (!consequent_guard.empty()) {
                        const auto guard = frames_[frame].at(
                            consequent_guard).front();
                        clause.push_back(static_cast<Literal>(-guard));
                    }
                    for (const auto antecedent_value : antecedent_values) {
                        clause.push_back(static_cast<Literal>(-antecedent_value));
                    }
                    clause.push_back(encode_query_predicate(frame, transition.predicate));
                    solver_.add_clause(std::move(clause));
                }
            }
            continue;
        }
        if ((property.implication != "overlapped" &&
             property.implication != "nonoverlapped") ||
            !property.consequent.has_value()) {
            throw std::invalid_argument(source_prefix(property.location) +
                "unsupported assumption property form");
        }
        const auto consequent_offset = sequence_max_offset(*property.consequent);
        const auto antecedent_offset = sequence_max_offset(property.antecedent);
        auto predicate_budget = kMaximumSequencePredicateEvaluations;
        auto last_assumption_start = last_frame;
        if (truncate_open_temporal_tail) {
            const auto delta = property.implication == "nonoverlapped"
                ? std::uint64_t{1} : 0;
            if (antecedent_offset > std::numeric_limits<std::uint64_t>::max() - delta ||
                consequent_offset > std::numeric_limits<std::uint64_t>::max() - delta -
                    antecedent_offset) {
                throw std::invalid_argument(source_prefix(property.location) +
                    "assumption horizon overflows the supported range");
            }
            const auto assumption_horizon = antecedent_offset + delta + consequent_offset;
            if (assumption_horizon > last_frame) continue;
            last_assumption_start = last_frame -
                static_cast<std::size_t>(assumption_horizon);
        }
        for (std::size_t start = 0; start <= last_assumption_start; ++start) {
            if (antecedent_offset > last_frame - start) {
                assumptions_boundary_incomplete_ = true;
            }
            const auto antecedent_matches = sequence_matches(
                property.antecedent, start, predicate_budget);
            for (const auto& antecedent : antecedent_matches) {
                const auto delta = property.implication == "nonoverlapped" ? 1U : 0U;
                if (delta > last_frame ||
                    antecedent.end_frame > last_frame - delta) {
                    assumptions_boundary_incomplete_ = true;
                    continue;
                }
                const auto consequent_start = antecedent.end_frame + delta;
                if (consequent_offset > last_frame - consequent_start) {
                    assumptions_boundary_incomplete_ = true;
                    continue;
                }
                const auto consequent_matches = sequence_matches(
                    *property.consequent, consequent_start, predicate_budget);
                if (consequent_matches.empty()) {
                    throw std::logic_error(
                        "complete consequent horizon produced no sequence expansion");
                }
                Literal consequent_match = 0;
                for (const auto& match : consequent_matches) {
                    consequent_match = make_or(consequent_match, match.match_literal);
                }
                auto antecedent_match = antecedent.match_literal;
                const auto& antecedent_guard =
                    lowering::antecedent_history_guard(property);
                const auto& consequent_guard =
                    lowering::consequent_history_guard(property);
                if (!antecedent_guard.empty()) {
                    antecedent_match = make_and(antecedent_match,
                        frames_[start].at(antecedent_guard).front());
                }
                if (!consequent_guard.empty()) {
                    antecedent_match = make_and(antecedent_match,
                        frames_[consequent_start].at(consequent_guard).front());
                }
                solver_.add_clause({static_cast<Literal>(-antecedent_match),
                                    consequent_match});
            }
        }
    }
}

const lowering::TIRProperty* TransitionCnfEncoder::bounded_property(
    const std::string& name, std::string_view kind) const {
    if (frames_.empty()) {
        throw std::logic_error("encode transition frames before compiling properties");
    }
    bool named = false;
    for (const auto& property : module_.properties) {
        if (property.name != name) continue;
        named = true;
        if (property.kind != kind) continue;
        validate_property_clock_and_guard(property);
        return &property;
    }
    if (named) {
        throw std::invalid_argument("bounded query target must have kind '" + std::string(kind) + "'");
    }
    const std::string role = kind == "assert" ? "assertion" : "cover";
    throw std::invalid_argument("unknown " + role + " property name '" + name + "'");
}

template<class Visitor>
void TransitionCnfEncoder::visit_implication_matches(
    const lowering::TIRProperty& property, bool cover,
    bool skip_closed_attempts, bool& boundary, Visitor visit) {
    // Preserve assertion and cover validation order for unsupported sequences.
    const auto first_offset = sequence_max_offset(cover ? property.antecedent : *property.consequent);
    const auto second_offset = sequence_max_offset(cover ? *property.consequent : property.antecedent);
    const auto antecedent_offset = cover ? first_offset : second_offset;
    const auto consequent_offset = cover ? second_offset : first_offset;
    const auto delta = property.implication == "nonoverlapped" ? 1U : 0U;
    const auto last_frame = frames_.size() - 1;
    auto predicate_budget = kMaximumSequencePredicateEvaluations;
    const auto window = static_cast<std::uint64_t>(last_frame);
    const auto total_offset = std::min(antecedent_offset, window) + delta +
        std::min(consequent_offset, window);
    // A closed attempt's goal was unreachable in the previous prefix.
    // Appending a transition only strengthens that prefix's constraints.
    const auto first_start = skip_closed_attempts && last_frame > total_offset
        ? last_frame - static_cast<std::size_t>(total_offset) : 0;
    for (std::size_t start = first_start; start < frames_.size(); ++start) {
        boundary |= antecedent_offset > last_frame - start;
        for (const auto& antecedent : sequence_matches(property.antecedent, start, predicate_budget)) {
            if (delta > last_frame || antecedent.end_frame > last_frame - delta) {
                boundary = true;
                continue;
            }
            const auto consequent_start = antecedent.end_frame + delta;
            const bool incomplete = consequent_offset > last_frame - consequent_start;
            boundary |= incomplete;
            // A cover can hit on a shorter consequent within an incomplete window.
            if (incomplete && !cover) continue;
            const auto matches = sequence_matches(*property.consequent, consequent_start, predicate_budget);
            if (matches.empty() && !incomplete) {
                throw std::logic_error(cover ? "complete cover consequent horizon produced no sequence expansion"
                                             : "complete consequent horizon produced no sequence expansion");
            }
            visit(start, antecedent, consequent_start, matches);
        }
    }
}

Literal TransitionCnfEncoder::apply_implication_guards(const lowering::TIRProperty& property,
    Literal match, std::size_t start, std::size_t consequent_start) {
    const auto& antecedent_guard = lowering::antecedent_history_guard(property);
    const auto& consequent_guard = lowering::consequent_history_guard(property);
    if (!antecedent_guard.empty()) match = make_and(match, frames_[start].at(antecedent_guard).front());
    if (!consequent_guard.empty()) match = make_and(match, frames_[consequent_start].at(consequent_guard).front());
    return match;
}

TransitionCnfEncoder::AssertionQuery TransitionCnfEncoder::add_assertion_violation(
    const std::string& property_name, bool skip_closed_attempts) {
    const auto* property = bounded_property(property_name, "assert");
    AssertionQuery query;
    if (property->implication.empty() || property->implication == "sequence") {
        if (property->consequent.has_value()) {
            throw std::invalid_argument(source_prefix(property->location) +
                "standalone sequence assertion cannot have a consequent");
        }
        const auto sequence_horizon =
            lowering::bounded_scalar_sequence_horizon(property->antecedent);
        if (!sequence_horizon.has_value()) {
            throw std::invalid_argument(source_prefix(property->location) +
                "bounded sequence assertion requires a supported linear sequence");
        }
        for (const auto& transition : property->antecedent.automaton.transitions) {
            validate_property_expression(transition.predicate);
        }
        const auto& antecedent_guard =
            lowering::antecedent_history_guard(*property);
        auto predicate_budget = kMaximumSequencePredicateEvaluations;
        const auto last_frame = frames_.size() - 1;
        query.always_active = antecedent_guard.empty() && *sequence_horizon <= last_frame;
        const auto first_start = skip_closed_attempts && last_frame > *sequence_horizon
            ? last_frame - static_cast<std::size_t>(*sequence_horizon) : 0;
        for (std::size_t start = first_start; start < frames_.size(); ++start) {
            if (*sequence_horizon > last_frame - start) {
                query.boundary_incomplete = true;
                continue;
            }
            const auto matches = sequence_matches(
                property->antecedent, start, predicate_budget);
            if (matches.empty()) {
                throw std::logic_error(
                    "complete assertion horizon produced no sequence expansion");
            }
            Literal sequence_match = 0;
            for (const auto& match : matches) {
                sequence_match = make_or(sequence_match, match.match_literal);
            }
            if (antecedent_guard.empty()) {
                query.violation_literals.push_back(
                    static_cast<Literal>(-sequence_match));
            } else {
                const auto guard = frames_[start].at(
                    antecedent_guard).front();
                query.activation_literals.push_back(guard);
                query.violation_literals.push_back(make_and(
                    guard, static_cast<Literal>(-sequence_match)));
            }
            query.violation_frames.push_back(start);
        }
        return query;
    }

    if ((property->implication != "overlapped" &&
         property->implication != "nonoverlapped") ||
        !property->consequent.has_value()) {
        throw std::invalid_argument(source_prefix(property->location) +
            "unsupported assertion implication form");
    }
    visit_implication_matches(*property, false, skip_closed_attempts, query.boundary_incomplete,
        [&](std::size_t start, const SequenceMatch& antecedent, std::size_t consequent_start,
            const std::vector<SequenceMatch>& consequent_matches) {
            Literal consequent_match = 0;
            for (const auto& match : consequent_matches) {
                consequent_match = make_or(consequent_match, match.match_literal);
            }
            const auto active = apply_implication_guards(*property, antecedent.match_literal,
                                                         start, consequent_start);
            query.activation_literals.push_back(active);
            query.violation_literals.push_back(make_and(active, static_cast<Literal>(-consequent_match)));
            query.violation_frames.push_back(consequent_start);
        });
    return query;
}

std::vector<Literal> TransitionCnfEncoder::encode_induction_obligation(
    const lowering::TIRProperty& property, std::uint64_t depth, bool base) {
    const auto horizon = lowering::bounded_induction_property_horizon(property);
    if (property.kind != "assert" || !horizon || depth == 0 ||
        *horizon > 10000 || depth > 10000 - *horizon) {
        throw std::invalid_argument("unsupported induction target or depth");
    }
    for (const auto& assumption : module_.properties) {
        if (assumption.kind == "assume" &&
            !lowering::bounded_induction_property_horizon(assumption)) {
            throw std::invalid_argument("unsupported induction assumption");
        }
    }
    const auto final_frame = static_cast<std::size_t>(depth - (base ? 1 : 0) + *horizon);
    encode(final_frame, base);
    constrain_assumptions(final_frame);
    if (assumptions_boundary_incomplete()) {
        throw std::invalid_argument("induction obligation has an incomplete assumption boundary");
    }

    std::vector<Literal> property_values;
    property_values.reserve(static_cast<std::size_t>(depth + (base ? 0 : 1)));
    if (base) {
        std::vector<Literal> violations;
        violations.reserve(static_cast<std::size_t>(depth));
        for (std::uint64_t frame = 0; frame < depth; ++frame) {
            const auto value = encode_induction_assertion_at_frame(property.name, frame);
            property_values.push_back(value);
            violations.push_back(-value);
        }
        solver_.add_clause(violations);
    } else {
        for (std::uint64_t frame = 0; frame < depth; ++frame) {
            const auto value = encode_induction_assertion_at_frame(property.name, frame);
            property_values.push_back(value);
            solver_.add_clause({value});
        }
        const auto next = encode_induction_assertion_at_frame(property.name, depth);
        property_values.push_back(next);
        solver_.add_clause({-next});
    }
    return property_values;
}

Literal TransitionCnfEncoder::encode_induction_assertion_at_frame(
    const std::string& property_name, std::size_t frame) {
    if (frames_.empty()) {
        throw std::logic_error("encode transition frames before compiling properties");
    }
    if (frame >= frames_.size()) {
        throw std::out_of_range("induction property frame is outside the encoded model");
    }
    const auto property = std::find_if(
        module_.properties.begin(), module_.properties.end(),
        [&](const lowering::TIRProperty& candidate) {
            return candidate.name == property_name && candidate.kind == "assert";
        });
    if (property == module_.properties.end()) {
        throw std::invalid_argument(
            "induction target must be an assertion property");
    }
    if (!lowering::bounded_induction_property_horizon(*property).has_value()) {
        throw std::invalid_argument(source_prefix(property->location) +
            "unsupported assertion or implication form for k-induction");
    }
    Literal predicate = 0;
    if (!property->consequent.has_value()) {
        validate_property_clock_and_guard(*property);
        for (const auto& transition : property->antecedent.automaton.transitions) {
            validate_property_expression(transition.predicate);
        }
        auto predicate_budget = kMaximumSequencePredicateEvaluations;
        const auto matches = sequence_matches(
            property->antecedent, frame, predicate_budget);
        if (matches.empty()) {
            throw std::logic_error(
                "complete induction horizon produced no scalar sequence expansion");
        }
        for (const auto& match : matches) {
            predicate = make_or(predicate, match.match_literal);
        }
        const auto& antecedent_guard =
            lowering::antecedent_history_guard(*property);
        if (!antecedent_guard.empty()) {
            predicate = make_or(static_cast<Literal>(-
                frames_[frame].at(antecedent_guard).front()), predicate);
        }
    } else if ((property->implication == "overlapped" ||
                property->implication == "nonoverlapped") &&
               property->consequent.has_value()) {
        validate_property_clock_and_guard(*property);
        for (const auto& transition : property->antecedent.automaton.transitions) {
            validate_property_expression(transition.predicate);
        }
        for (const auto& transition : property->consequent->automaton.transitions) {
            validate_property_expression(transition.predicate);
        }
        const auto& antecedent_guard =
            lowering::antecedent_history_guard(*property);
        const auto& consequent_guard =
            lowering::consequent_history_guard(*property);
        auto predicate_budget = kMaximumSequencePredicateEvaluations;
        const auto antecedent_matches = sequence_matches(
            property->antecedent, frame, predicate_budget);
        const auto last_frame = frames_.size() - 1;
        const auto delta = property->implication == "nonoverlapped"
            ? std::size_t{1} : std::size_t{0};
        for (const auto& antecedent : antecedent_matches) {
            if (delta > last_frame || antecedent.end_frame > last_frame - delta) {
                throw std::out_of_range(
                    "induction implication exceeds the encoded sample window");
            }
            const auto consequent_start = antecedent.end_frame + delta;
            const auto consequent_matches = sequence_matches(
                *property->consequent, consequent_start, predicate_budget);
            if (consequent_matches.empty()) {
                throw std::logic_error(
                    "complete induction horizon produced no consequent sequence expansion");
            }
            Literal consequent_match = 0;
            for (const auto& match : consequent_matches) {
                consequent_match = make_or(consequent_match, match.match_literal);
            }
            auto obligation = make_or(
                static_cast<Literal>(-antecedent.match_literal),
                consequent_match);
            if (!antecedent_guard.empty()) {
                obligation = make_or(static_cast<Literal>(-
                    frames_[frame].at(antecedent_guard).front()), obligation);
            }
            if (!consequent_guard.empty()) {
                obligation = make_or(static_cast<Literal>(-
                    frames_[consequent_start].at(consequent_guard).front()),
                    obligation);
            }
            predicate = make_and(predicate, obligation);
        }
    } else {
        throw std::invalid_argument(source_prefix(property->location) +
            "unsupported assertion or implication form for k-induction");
    }
    if (property->split_history_guards ||
        property->history_guard_signal.empty()) return predicate;

    const auto guard = frames_[frame].at(property->history_guard_signal).front();
    return make_or(static_cast<Literal>(-guard), predicate);
}

TransitionCnfEncoder::CoverQuery TransitionCnfEncoder::add_cover_hit(
    const std::string& property_name, bool skip_closed_attempts) {
    return add_sequence_hit(*bounded_property(property_name, "cover"), skip_closed_attempts);
}

TransitionCnfEncoder::CoverQuery TransitionCnfEncoder::add_assertion_endpoint(
    const std::string& property_name) {
    return add_sequence_hit(*bounded_property(property_name, "assert"), false);
}

TransitionCnfEncoder::CoverQuery TransitionCnfEncoder::add_sequence_hit(
    const lowering::TIRProperty& selected, bool skip_closed_attempts) {
    const auto* property = &selected;
    const bool implication_cover = property->implication == "overlapped" ||
        property->implication == "nonoverlapped";
    if ((implication_cover != property->consequent.has_value()) ||
        (!implication_cover && !property->implication.empty() &&
         property->implication != "sequence")) {
        throw std::invalid_argument(source_prefix(property->location) +
            "bounded match query supports scalar, linear sequence, and linear implication goals");
    }

    CoverQuery query;
    const auto last_frame = frames_.size() - 1;
    auto predicate_budget = kMaximumSequencePredicateEvaluations;
    if (implication_cover) {
        visit_implication_matches(*property, true, skip_closed_attempts, query.boundary_limited,
            [&](std::size_t start, const SequenceMatch& antecedent, std::size_t consequent_start,
                const std::vector<SequenceMatch>& consequent_matches) {
                for (const auto& consequent : consequent_matches) {
                    const auto hit = make_and(antecedent.match_literal, consequent.match_literal);
                    query.hit_literals.push_back(apply_implication_guards(*property, hit, start,
                                                                         consequent_start));
                    query.hit_frames.push_back(consequent.end_frame);
                }
            });
        return query;
    }

    const auto& automaton = property->antecedent.automaton;
    if (automaton.transitions.size() == 1) {
        const auto& transition = automaton.transitions.front();
        if (transition.delay_cycles == 0 && transition.repeat_min == 1 &&
            transition.repeat_max == 1) {
            validate_property_expression(transition.predicate);
            const auto& antecedent_guard =
                lowering::antecedent_history_guard(*property);
            const auto first_frame = skip_closed_attempts ? last_frame : 0;
            for (std::size_t frame = first_frame; frame < frames_.size(); ++frame) {
                auto hit = encode_query_predicate(frame, transition.predicate);
                if (!antecedent_guard.empty()) {
                    hit = make_and(hit, frames_[frame].at(
                        antecedent_guard).front());
                }
                query.hit_literals.push_back(hit);
                query.hit_frames.push_back(frame);
            }
            return query;
        }
    }

    const auto maximum_offset = sequence_max_offset(property->antecedent);
    const auto first_start = skip_closed_attempts && last_frame > maximum_offset
        ? last_frame - static_cast<std::size_t>(maximum_offset) : 0;
    for (std::size_t start = first_start; start < frames_.size(); ++start) {
        if (maximum_offset > last_frame - start) query.boundary_limited = true;
        const auto matches = sequence_matches(
            property->antecedent, start, predicate_budget);
        for (const auto& match : matches) {
            auto hit = match.match_literal;
            const auto& antecedent_guard =
                lowering::antecedent_history_guard(*property);
            if (!antecedent_guard.empty()) {
                hit = make_and(hit, frames_[start].at(
                    antecedent_guard).front());
            }
            query.hit_literals.push_back(hit);
            query.hit_frames.push_back(match.end_frame);
        }
    }
    return query;
}

void TransitionCnfEncoder::encode(
    std::uint64_t transition_count, bool initialize_history_validity, bool compact_bounded_frames,
    StartupFrameUse startup, const std::vector<std::string_view>& retained_frame_signals,
    const AllocationMasks& allocation_masks, lowering::TIRModule* consume,
    const InputPatterns& input_patterns, const InputSeed& input_seed,
    std::string_view frame_local_assertion) {
    if (incremental_) throw std::logic_error("cannot replace an incremental transition encoding");
    if (startup != StartupFrameUse::EveryFrame && (!initialize_history_validity || !compact_bounded_frames ||
                                  !frontend::is_event_mask_synthesis_profile(module_.semantic_profile)))
        throw std::logic_error("frame-zero startup storage requires a compact event synthesis base query");
    if (!allocation_masks.empty() && startup != StartupFrameUse::ReducedQuery)
        throw std::logic_error("projected signal allocation requires reduced event search");
    if (consume && (consume != &module_ || startup == StartupFrameUse::EveryFrame))
        throw std::logic_error("only an owned frame-zero startup model can consume startup equations");
    for (const auto& [name, pattern] : input_patterns) {
        const auto found = signal_indices_.find(name);
        if (!initialize_history_validity || found == signal_indices_.end() ||
            module_.signals[found->second].role != "input" || module_.signals[found->second].width != 1 ||
            pattern.empty() || pattern.find_first_not_of("01?") != std::string::npos) {
            throw std::invalid_argument("invalid bounded one-bit input pattern for '" + name + "'");
        }
    }
    for (const auto& [name, values] : input_seed) {
        const auto found = signal_indices_.find(name);
        if (startup != StartupFrameUse::FullTrace || found == signal_indices_.end() ||
            module_.signals[found->second].role != "input" || values.size() != transition_count + 1 ||
            std::any_of(values.begin(), values.end(), [&](const auto& value) {
                return value.width() != module_.signals[found->second].width;
            })) {
            throw std::invalid_argument("invalid packed cover seed for '" + name + "'");
        }
    }
    frame_local_predicate_ = nullptr;
    frame_local_literals_.clear();
    if (compact_bounded_frames && !frame_local_assertion.empty()) {
        const auto assertion = std::find_if(module_.properties.begin(), module_.properties.end(),
            [&](const auto& check) { return check.name == frame_local_assertion && check.kind == "assert"; });
        if (assertion != module_.properties.end() &&
            (assertion->implication.empty() || assertion->implication == "sequence") &&
            !assertion->consequent && assertion->antecedent.automaton.transitions.size() == 1 &&
            lowering::bounded_scalar_sequence_horizon(assertion->antecedent) == 0) {
            frame_local_predicate_ = &assertion->antecedent.automaton.transitions.front().predicate;
        }
    }
    encode_frames(transition_count, initialize_history_validity, compact_bounded_frames, false,
        startup, retained_frame_signals, allocation_masks, consume, input_patterns, input_seed);
}

void TransitionCnfEncoder::extend_bounded(std::uint64_t transition_count, const InputPatterns& input_patterns) {
    if ((!frames_.empty() && !incremental_) || transition_count != frames_.size()) {
        throw std::logic_error("incremental BMC requires successive bounds starting at zero");
    }
    if (transition_count == 0) {
        for (const auto& [name, pattern] : input_patterns) {
            const auto found = signal_indices_.find(name);
            if (found == signal_indices_.end() || module_.signals[found->second].role != "input" ||
                module_.signals[found->second].width != 1 || pattern.empty() ||
                pattern.find_first_not_of("01?") != std::string::npos) {
                throw std::invalid_argument("invalid bounded one-bit input pattern for '" + name + "'");
            }
        }
        for (const auto& property : module_.properties) {
            if (property.kind != "assume") continue;
            const bool local = (property.implication.empty() || property.implication == "sequence")
                ? !property.consequent &&
                    lowering::bounded_scalar_sequence_horizon(property.antecedent) == 0
                : property.implication == "overlapped" && property.consequent &&
                    lowering::is_same_sample_sequence(property.antecedent) &&
                    lowering::is_same_sample_sequence(*property.consequent);
            if (!local) {
                throw std::invalid_argument(source_prefix(property.location) +
                    "incremental BMC supports only same-sample assumptions; use prove --engine bmc");
            }
        }
        incremental_ = true;
    }
    encode_frames(transition_count, transition_count == 0, true, true, StartupFrameUse::EveryFrame,
                  {}, {}, nullptr, input_patterns);
    constrain_assumptions(static_cast<std::size_t>(transition_count), false,
                          static_cast<std::size_t>(transition_count));
}

static SymbolicMemoryWindow::Encoding memory_window_encoding(const lowering::UnpackedMemoryShape& shape) {
    // Keep the full-address, chronological encoding for negative bounds.
    // Its signed range and alias clauses propagate better in incremental queries.
    return shape.first < 0 ? SymbolicMemoryWindow::Encoding::LatestAccess
                           : SymbolicMemoryWindow::Encoding::LatestWrite;
}

static std::size_t memory_address_key_bits(const lowering::UnpackedMemoryShape& shape) {
    if (memory_window_encoding(shape) == SymbolicMemoryWindow::Encoding::LatestAccess)
        return lowering::TIRSymbolicMemory::address_bits;
    // In-range indices lie in a consecutive interval. The low bits are
    // injective on that interval, including across zero for signed bounds.
    auto distance = static_cast<std::uint64_t>(shape.last) - static_cast<std::uint64_t>(shape.first);
    std::size_t width = 1;
    while ((distance >>= 1) != 0) ++width;
    return width;
}

void TransitionCnfEncoder::encode_frames(
    std::uint64_t transition_count, bool initialize_history_validity,
    bool compact_frames, bool incremental, StartupFrameUse startup,
    const std::vector<std::string_view>& retained_frame_signals, const AllocationMasks& allocation_masks,
    lowering::TIRModule* consume, const InputPatterns& input_patterns, const InputSeed& input_seed) {
    const bool frame_zero_startup_only = startup != StartupFrameUse::EveryFrame;
    const bool retire_frames = startup == StartupFrameUse::ReducedQuery;
    if (transition_count > kMaximumTransitions) {
        throw std::invalid_argument("transition count exceeds safety limit 10000");
    }
    const auto frame_count = static_cast<std::size_t>(transition_count + 1);
    if (!incremental) {
        symbolic_memories_.clear();
        frames_.clear();
        bitblasters_.clear();
        deferred_startup_ = {};
        completed_frames_ = 0;
    }
    const auto first_frame = frames_.size();
    if (first_frame == 0) {
        for (const auto& memory : module_.symbolic_memories) {
            symbolic_memories_.emplace_back(solver_, memory_address_key_bits(memory.shape),
                                            memory.shape.element_width, memory_window_encoding(memory.shape));
        }
    }
    const auto added_frames = frame_count - first_frame;
    constexpr auto max_bytes = std::numeric_limits<std::uint64_t>::max();
    constexpr auto per_frame_metadata_bytes = sizeof(FrameSignals) +
        sizeof(std::unique_ptr<TirBitBlaster>) + sizeof(TirBitBlaster);
    const bool deep_cofactors = module_.cnf_encoding == "compact-v8";
    const bool cofactored_parity = deep_cofactors || module_.cnf_encoding == "compact-v7";
    const bool canonical_parity = cofactored_parity || module_.cnf_encoding == "compact-v2" ||
        module_.cnf_encoding == "compact-v3" || module_.cnf_encoding == "compact-v4" ||
        module_.cnf_encoding == "compact-v5" || module_.cnf_encoding == "compact-v6";
    constexpr std::uint8_t kCombinationalTarget = 1U << 0;
    constexpr std::uint8_t kNextStateTarget = 1U << 1;
    constexpr std::uint8_t kInitialFrameOnly = 1U << 2;
    std::vector<std::uint8_t> local_target_flags;
    auto& compact_target_flags = incremental ? incremental_target_flags_ : local_target_flags;
    if (compact_frames && first_frame == 0) {
        solver_.preflight_memory(static_cast<std::uint64_t>(module_.signals.size()));
        compact_target_flags.assign(module_.signals.size(), 0);
        for (const auto& equation : module_.combinational_equations) {
            const auto found = signal_indices_.find(equation.target);
            if (found != signal_indices_.end()) {
                compact_target_flags[found->second] |= kCombinationalTarget;
            }
        }
        for (const auto& equation : module_.next_state_equations) {
            const auto found = signal_indices_.find(equation.target);
            if (found != signal_indices_.end()) {
                compact_target_flags[found->second] |= kNextStateTarget;
            }
        }
    }
    std::unordered_set<std::string_view> query_signals;
    if (frame_zero_startup_only) {
        constexpr std::string_view prefix = "__q3a_startup_reset_";
        for (std::size_t i = 0; i < module_.signals.size(); ++i) {
            const auto& signal = module_.signals[i];
            if (!is_state_role(signal.role) && signal.role != "output" &&
                signal.name.size() > prefix.size() && signal.name.compare(0, prefix.size(), prefix) == 0 &&
                signal.name.find_first_not_of("0123456789", prefix.size()) == std::string::npos)
                compact_target_flags[i] |= kInitialFrameOnly;
        }
        std::vector<const lowering::TypedExpression*> drivers(module_.signals.size(), nullptr);
        for (const auto& equation : module_.combinational_equations)
            drivers[signal_indices_.at(equation.target)] = &equation.expression;
        std::vector<const lowering::TypedExpression*> pending;
        const auto keep_signal = [&](std::string_view name) {
            const auto signal = signal_indices_.find(name);
            if (signal == signal_indices_.end()) return;
            auto& flags = compact_target_flags[signal->second];
            if (!(flags & kInitialFrameOnly)) return;
            flags &= static_cast<std::uint8_t>(~kInitialFrameOnly);
            if (const auto* driver = drivers[signal->second]) pending.push_back(driver);
        };
        const auto remember = [&](std::string_view name) {
            if (const auto signal = signal_indices_.find(name); signal != signal_indices_.end()) {
                if (retire_frames) query_signals.insert(signal->first);
                keep_signal(signal->first);
            }
        };
        const auto visit = [&](const auto& self, const lowering::TypedExpression& expression,
                               const auto& on_signal) -> void {
            if (expression.kind == "signal" || expression.kind == "history_ref") on_signal(expression.value);
            for (const auto& operand : expression.operands) self(self, operand, on_signal);
        };
        for (const auto root : retained_frame_signals) remember(root);
        for (const auto& name : module_.clocks) remember(name);
        for (const auto& guard : module_.history_guards) {
            remember(guard.clock);
            remember(guard.valid_signal);
        }
        const auto keep_sequence = [&](const lowering::TIRSequence& sequence) {
            for (const auto& term : sequence.terms) visit(visit, term.predicate, remember);
            for (const auto& edge : sequence.automaton.transitions) visit(visit, edge.predicate, remember);
        };
        for (const auto& property : module_.properties) {
            remember(property.clock);
            remember(property.history_guard_signal);
            remember(lowering::antecedent_history_guard(property));
            remember(lowering::consequent_history_guard(property));
            if (property.disable_iff) visit(visit, *property.disable_iff, remember);
            keep_sequence(property.antecedent);
            if (property.consequent) keep_sequence(*property.consequent);
        }
        for (const auto& equation : module_.next_state_equations) visit(visit, equation.expression, keep_signal);
        for (const auto& equation : module_.combinational_equations) {
            if (!(compact_target_flags[signal_indices_.at(equation.target)] & kInitialFrameOnly))
                visit(visit, equation.expression, keep_signal);
        }
        // Any remaining startup equation is internal to the initialization
        // image. Later frames can extend arbitrary runtime valuations to it.
        while (!pending.empty()) {
            const auto* expression = pending.back();
            pending.pop_back();
            visit(visit, *expression, keep_signal);
        }
    }
    std::unordered_set<std::string_view> initial_query_signals;
    if (retire_frames && std::any_of(module_.properties.begin(), module_.properties.end(),
            [](const auto& property) { return property.kind == "cover"; })) {
        initial_query_signals = query_signals;
        for (const auto& signal : module_.signals)
            if (is_state_role(signal.role)) initial_query_signals.insert(signal.name);
    }
    // Signal values live only in each bit-blaster's ordered signal cache. FrameSignals
    // is a non-owning view, so charge the cache payload and a conservative map-node,
    // string-allocation and vector-allocation overhead before any frame is built.
    constexpr std::uint64_t signal_entry_overhead_bytes = 160;
    std::uint64_t signal_cache_bytes = 0;
    std::uint64_t startup_cache_bytes = 0;
    std::uint64_t retained_cache_bytes = 0;
    std::uint64_t initial_extra_bytes = 0;
    for (std::size_t i = 0; i < module_.signals.size(); ++i) {
        const auto& signal = module_.signals[i];
        const auto name_bytes = static_cast<std::uint64_t>(signal.name.size());
        const auto literal_count = static_cast<std::uint64_t>(signal.width);
        if (name_bytes > max_bytes - signal_entry_overhead_bytes ||
            literal_count > (max_bytes - signal_entry_overhead_bytes - name_bytes) /
                sizeof(Literal)) {
            throw std::length_error("transition signal-cache estimate overflows byte accounting");
        }
        const auto entry_bytes = signal_entry_overhead_bytes + name_bytes +
            literal_count * sizeof(Literal);
        if (entry_bytes > max_bytes - signal_cache_bytes) {
            throw std::length_error("transition signal-cache estimate overflows byte accounting");
        }
        signal_cache_bytes += entry_bytes;
        if (frame_zero_startup_only && (compact_target_flags[i] & kInitialFrameOnly))
            startup_cache_bytes += entry_bytes;
        if (query_signals.count(signal.name)) retained_cache_bytes += entry_bytes;
        else if (initial_query_signals.count(signal.name)) initial_extra_bytes += entry_bytes;
    }
    if (signal_cache_bytes > max_bytes - per_frame_metadata_bytes) {
        throw std::length_error("transition frame storage estimate overflows byte accounting");
    }
    const auto frame_bytes = signal_cache_bytes - startup_cache_bytes + per_frame_metadata_bytes;
    const auto retained_frame_bytes = retained_cache_bytes + per_frame_metadata_bytes;
    const auto live_frames = retire_frames ? std::min<std::size_t>(added_frames, 2) : added_frames;
    const auto retired_frames = added_frames - live_frames;
    if (live_frames > (max_bytes - startup_cache_bytes) / frame_bytes) {
        throw std::length_error("transition frame storage estimate overflows byte accounting");
    }
    const auto live_bytes = static_cast<std::uint64_t>(live_frames) * frame_bytes + startup_cache_bytes;
    if (retired_frames > (max_bytes - live_bytes) / retained_frame_bytes) {
        throw std::length_error("retained transition frame storage estimate overflows byte accounting");
    }
    const bool defer_full_frame_preflight = consume && startup == StartupFrameUse::FullTrace &&
        added_frames > 1;
    if (defer_full_frame_preflight) {
        // The runtime frames follow the release of the frame-zero expressions.
        solver_.preflight_memory(frame_bytes + startup_cache_bytes);
    } else {
        const auto estimate = live_bytes + static_cast<std::uint64_t>(retired_frames) * retained_frame_bytes;
        if (initial_extra_bytes > max_bytes - estimate)
            throw std::length_error("initial transition frame storage estimate overflows byte accounting");
        solver_.preflight_memory(estimate + initial_extra_bytes);
    }
    if (!incremental) {
        bitblasters_.reserve(frame_count);
        frames_.reserve(frame_count);
    }
    const auto mux_shapes = cofactored_parity ? std::make_shared<TirBitBlaster::MuxShapes>() : nullptr;
    if (deep_cofactors) mux_shapes->depth = 24;
    const bool runtime_shifts = frontend::is_event_mask_synthesis_profile(module_.semantic_profile) ||
        module_.semantic_profile == frontend::kExpandedTwoStateProfile;
    const auto allocate_frame = [&](std::size_t frame) {
        auto bitblaster = std::make_unique<TirBitBlaster>(solver_, !module_.cnf_encoding.empty(),
            runtime_shifts, canonical_parity, mux_shapes);
        FrameSignals signals(module_.signals, signal_indices_, bitblaster->signal_variables());
        for (std::size_t signal_index = 0; signal_index < module_.signals.size(); ++signal_index) {
            const auto& signal = module_.signals[signal_index];
            std::uint8_t flags = 0;
            if (!compact_target_flags.empty()) flags = compact_target_flags[signal_index];
            if ((flags & kCombinationalTarget) != 0 ||
                (frame != 0 && (flags & (kNextStateTarget | kInitialFrameOnly)) != 0)) {
                continue;
            }
            if (!input_patterns.empty()) {
                const auto pattern = input_patterns.find(signal.name);
                if (pattern != input_patterns.end()) {
                    const auto bit = pattern->second[frame % pattern->second.size()];
                    if (bit != '?') {
                        bitblaster->bind_binary_input(signal.name, bit == '1');
                        continue;
                    }
                }
            }
            if (!input_seed.empty()) {
                const auto seeded = input_seed.find(signal.name);
                if (seeded != input_seed.end()) {
                    bitblaster->bind_packed_input(signal.name, seeded->second[frame]);
                    continue;
                }
            }
            const auto mask = allocation_masks.find(signal.name);
            bitblaster->encode_signal(signal.name, signal.width, signal.is_signed, signal.location,
                mask == allocation_masks.end() ? nullptr : &mask->second);
        }
        bitblasters_.push_back(std::move(bitblaster));
        frames_.push_back(std::move(signals));
    };
    for (std::size_t frame = first_frame;
         frame < (frame_zero_startup_only ? std::size_t{1} : frame_count); ++frame) {
        allocate_frame(frame);
    }

    // Base queries start from T-IR initial values and initialized history
    // validity. An induction step is intentionally unconstrained at frame
    // zero, including those initial constraints, so it covers every state
    // satisfying the induction hypothesis.
    const auto constrain_initial_values = [&](bool combinational_aliases) {
        for (const auto& initial : module_.initial_values) {
            const bool aliased = compact_frames &&
                (compact_target_flags[signal_indices_.at(initial.signal)] & kCombinationalTarget) != 0;
            if (aliased != combinational_aliases) continue;
            const auto& signal = frames_.front().at(initial.signal);
            if (signal.size() != initial.value.width()) {
                throw std::invalid_argument("T-IR initial value width does not match signal '" +
                                            initial.signal + "'");
            }
            for (std::size_t bit = 0; bit < signal.size(); ++bit) {
                const auto literal = signal[bit];
                solver_.add_clause({initial.value.bit(bit) ? literal :
                    static_cast<Literal>(-literal)});
            }
        }
    };
    if (initialize_history_validity) {
        constrain_initial_values(false);
        for (const auto& guard : module_.history_guards) {
            for (const auto& name : guard.state_chain) {
                solver_.add_clause({static_cast<Literal>(-frames_.front().at(name).front())});
            }
        }
    }

    // Continuous equations hold within each sample frame.
    std::vector<const lowering::TIREquation*> local_equation_order;
    auto& equation_order = incremental ? incremental_equation_order_ : local_equation_order;
    if (first_frame == 0 && (canonical_parity || compact_frames) &&
        !module_.combinational_equations.empty()) {
        const auto& equations = module_.combinational_equations;
        constexpr auto max_bytes = std::numeric_limits<std::uint64_t>::max();
        constexpr auto per_equation_bytes = 5 * sizeof(std::size_t) +
            sizeof(std::uint8_t) + sizeof(const lowering::TIREquation*);
        const auto signal_count = static_cast<std::uint64_t>(module_.signals.size());
        const auto equation_count = static_cast<std::uint64_t>(equations.size());
        if (signal_count > max_bytes / sizeof(std::size_t)) {
            throw std::length_error("combinational dependency estimate overflows byte accounting");
        }
        const auto driver_bytes = signal_count * sizeof(std::size_t);
        if (equation_count > (max_bytes - sizeof(std::size_t)) / per_equation_bytes) {
            throw std::length_error("combinational dependency estimate overflows byte accounting");
        }
        const auto equation_bytes = equation_count * per_equation_bytes + sizeof(std::size_t);
        if (driver_bytes > max_bytes - equation_bytes) {
            throw std::length_error("combinational dependency estimate overflows byte accounting");
        }
        solver_.preflight_memory(driver_bytes + equation_bytes);
        equation_order.reserve(equations.size());
        constexpr auto no_driver = std::numeric_limits<std::size_t>::max();
        std::vector<std::size_t> drivers(module_.signals.size(), no_driver);
        for (std::size_t i = 0; i < equations.size(); ++i) {
            const auto found = signal_indices_.find(equations[i].target);
            if (found != signal_indices_.end()) drivers[found->second] = i;
        }
        std::vector<std::size_t> unencoded_dependencies(equations.size());
        std::vector<std::size_t> consumer_counts(equations.size(), 0);
        std::vector<std::uint8_t> dependency_marks(equations.size(), 0);
        std::vector<std::size_t> ready;
        ready.reserve(equations.size());
        std::vector<std::size_t> dependencies;
        dependencies.reserve(equations.size());
        const auto append_dependency = [&](std::size_t driver) {
            if (dependency_marks[driver] == 0) {
                dependency_marks[driver] = 1;
                dependencies.push_back(driver);
            }
        };
        for (std::size_t i = 0; i < equations.size(); ++i) {
            dependencies.clear();
            const auto visit_operands = [&](const auto& walk, const lowering::TypedExpression& expression) -> void {
                if (expression.kind == "signal" || expression.kind == "history_ref") {
                    const auto signal = signal_indices_.find(expression.value);
                    if (signal != signal_indices_.end()) {
                        const auto driver = drivers[signal->second];
                        if (driver != no_driver) append_dependency(driver);
                    }
                }
                for (const auto& operand : expression.operands) walk(walk, operand);
            };
            visit_operands(visit_operands, equations[i].expression);
            std::sort(dependencies.begin(), dependencies.end());
            unencoded_dependencies[i] = dependencies.size();
            for (const auto driver : dependencies) ++consumer_counts[driver];
            if (dependencies.empty()) ready.push_back(i);
            for (const auto driver : dependencies) dependency_marks[driver] = 0;
        }

        std::vector<std::size_t> consumer_offsets(equations.size() + 1, 0);
        std::size_t edge_count = 0;
        for (std::size_t driver = 0; driver < equations.size(); ++driver) {
            if (consumer_counts[driver] > std::numeric_limits<std::size_t>::max() - edge_count) {
                throw std::length_error("combinational dependency edge count overflows size_t");
            }
            consumer_offsets[driver] = edge_count;
            edge_count += consumer_counts[driver];
            consumer_counts[driver] = consumer_offsets[driver];
        }
        consumer_offsets.back() = edge_count;
        if (edge_count > max_bytes / sizeof(std::size_t)) {
            throw std::length_error("combinational dependency edge storage overflows byte accounting");
        }
        const auto edge_bytes = static_cast<std::uint64_t>(edge_count) * sizeof(std::size_t);
        const auto offset_bytes = equation_count + 1 > max_bytes / sizeof(std::size_t)
            ? max_bytes
            : (equation_count + 1) * sizeof(std::size_t);
        if (offset_bytes == max_bytes || edge_bytes > max_bytes - offset_bytes) {
            throw std::length_error("combinational dependency storage overflows byte accounting");
        }
        solver_.preflight_memory(edge_bytes);
        std::vector<std::size_t> consumers(edge_count);
        for (std::size_t i = 0; i < equations.size(); ++i) {
            dependencies.clear();
            const auto visit_operands = [&](const auto& walk, const lowering::TypedExpression& expression) -> void {
                if (expression.kind == "signal" || expression.kind == "history_ref") {
                    const auto signal = signal_indices_.find(expression.value);
                    if (signal != signal_indices_.end()) {
                        const auto driver = drivers[signal->second];
                        if (driver != no_driver) append_dependency(driver);
                    }
                }
                for (const auto& operand : expression.operands) walk(walk, operand);
            };
            visit_operands(visit_operands, equations[i].expression);
            std::sort(dependencies.begin(), dependencies.end());
            for (const auto driver : dependencies) consumers[consumer_counts[driver]++] = i;
            for (const auto driver : dependencies) dependency_marks[driver] = 0;
        }
        for (std::size_t i = 0; i < ready.size(); ++i) {
            const auto current = ready[i];
            equation_order.push_back(&equations[current]);
            for (auto edge = consumer_offsets[current]; edge < consumer_offsets[current + 1]; ++edge) {
                const auto consumer = consumers[edge];
                if (--unencoded_dependencies[consumer] == 0) ready.push_back(consumer);
            }
        }
        if (equation_order.size() != equations.size()) {
            throw std::invalid_argument("combinational dependencies contain a cycle");
        }
    } else if (first_frame == 0 && !canonical_parity) {
        equation_order.reserve(module_.combinational_equations.size());
        for (const auto& equation : module_.combinational_equations) equation_order.push_back(&equation);
    }
    const auto bind_frame_value = [&](std::size_t frame, const lowering::TIREquation& equation,
                                      std::vector<Literal> rhs) {
        if (rhs.size() != equation.target_width) {
            throw std::invalid_argument(source_prefix(equation.location) +
                "bit-blasted equation width mismatch for '" + equation.target + "'");
        }
        // Keep each named value for trace decoding, including negated literals.
        const auto target = signal_indices_.find(equation.target);
        if (target == signal_indices_.end()) {
            throw std::logic_error("validated transition target is missing from the signal index");
        }
        bitblasters_[frame]->bind_combinational_signal(equation.target, std::move(rhs));
    };
    const auto encode_next_state = [&](std::size_t frame) {
        for (const auto& equation : module_.next_state_equations) {
            auto rhs = bitblasters_[frame]->encode_bits(equation.expression);
            if (compact_frames) {
                bind_frame_value(frame + 1, equation, std::move(rhs));
            } else {
                equate(frames_[frame + 1].at(equation.target), rhs, equation);
            }
        }
    };
    if (first_frame != 0) {
        encode_next_state(first_frame - 1);
        bitblasters_[first_frame - 1]->release_gate_caches();
    }
    std::vector<const lowering::TIREquation*> runtime_equation_order;
    if (frame_zero_startup_only) {
        for (const auto* equation : equation_order) {
            if (!(compact_target_flags[signal_indices_.at(equation->target)] & kInitialFrameOnly)) {
                runtime_equation_order.push_back(equation);
            } else if (startup == StartupFrameUse::FullTrace) {
                deferred_startup_.equations.push_back(equation);
            }
        }
        if (startup == StartupFrameUse::FullTrace) {
            deferred_startup_.expressions_consumed = consume != nullptr;
            for (std::size_t i = 0; i < module_.signals.size(); ++i) {
                const auto flags = compact_target_flags[i];
                if ((flags & kInitialFrameOnly) && !(flags & kCombinationalTarget))
                    deferred_startup_.free_signals.push_back(&module_.signals[i]);
            }
        }
    }
    for (std::size_t frame = first_frame; frame < frame_count; ++frame) {
        auto& bitblaster = *bitblasters_[frame];
        const auto& active_equations = frame_zero_startup_only && frame != 0
            ? runtime_equation_order : equation_order;
        for (const auto* equation : active_equations) {
            auto rhs = bitblaster.encode_bits(equation->expression);
            if (module_.cnf_encoding == "compact-range-v1") {
                bitblaster.constrain_unsigned_sum(equation->expression, rhs);
            }
            if (compact_frames) {
                bind_frame_value(frame, *equation, std::move(rhs));
            } else {
                equate(frames_[frame].at(equation->target), rhs, *equation);
                if (canonical_parity) bitblaster.bind_combinational_signal(equation->target, std::move(rhs));
            }
            if (consume && frame == 0 &&
                (compact_target_flags[signal_indices_.at(equation->target)] & kInitialFrameOnly)) {
                const auto index = equation - module_.combinational_equations.data();
                consume->combinational_equations[static_cast<std::size_t>(index)].expression = {};
            }
        }
        for (std::size_t i = 0; i < symbolic_memories_.size(); ++i) {
            auto& history = symbolic_memories_[i];
            const auto& memory = module_.symbolic_memories[i];
            const auto word = [&](const std::string& signal, std::size_t width) {
                const auto bits = frames_[frame].at(signal);
                if (bits.size() < width) throw std::logic_error("missing symbolic memory port bits");
                solver_.preflight_memory(width * sizeof(Literal));
                return SymbolicMemoryWindow::Word(bits.begin(), bits.begin() + width);
            };
            const auto key_bits = memory_address_key_bits(memory.shape);
            std::vector<SymbolicMemoryWindow::Access> reads;
            solver_.preflight_memory(memory.reads.size() * sizeof(SymbolicMemoryWindow::Access));
            reads.reserve(memory.reads.size());
            for (const auto& port : memory.reads) {
                reads.push_back({word(port.address, key_bits), frames_[frame].at(port.enabled).front(),
                                 word(port.data, memory.shape.element_width)});
            }
            // Share the SAT equality literals with any property that
            // compares these words in the same frame.
            history.read_frame(std::move(reads), [&](const auto& left, const auto& right) {
                return bitblaster.equal_bits(left, right);
            });
            for (const auto& port : memory.writes)
                history.write(word(port.address, key_bits), frames_[frame].at(port.enabled).front(),
                              word(port.data, memory.shape.element_width));
        }
        if (compact_frames) {
            // Share the frame's gates with a same-sample assertion before
            // discarding the transition-expression caches.
            if (frame_local_predicate_)
                frame_local_literals_.push_back(bitblaster.encode_predicate(*frame_local_predicate_));
            // Constrain frame-zero aliases after their combinational drivers bind them.
            if (frame == 0 && initialize_history_validity) constrain_initial_values(true);
            if (frame < transition_count) {
                if (defer_full_frame_preflight && frame == 0)
                    solver_.preflight_memory(static_cast<std::uint64_t>(added_frames - 1) * frame_bytes);
                if (frame_zero_startup_only) allocate_frame(frame + 1);
                encode_next_state(frame);
            }
            if (!incremental || frame < transition_count) bitblaster.release_gate_caches();
            if (retire_frames) bitblaster.retain_signal_values(frame == 0 && !initial_query_signals.empty()
                ? initial_query_signals : query_signals);
        }
        ++completed_frames_;
    }

    // Preserve the original order for persisted proof obligations.
    if (!compact_frames) {
        for (std::size_t frame = 0; frame < transition_count; ++frame) encode_next_state(frame);
    }
}

} // namespace q3a::sat
