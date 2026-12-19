#include "sequence_monitor.hpp"
#include "state_transition.hpp"
#include "../source_manager/platform_support.hpp"

#include <algorithm>
#include <charconv>
#include <map>
#include <set>
#include <tuple>
#include <unordered_set>

namespace q3a::lowering {
namespace {
constexpr std::size_t kMaxMonitorSignals = 8192;
constexpr std::uint64_t kMaximumCompactCoverOffset = 1024;

struct CoverWindow {
    std::uint64_t minimum;
    std::uint64_t maximum;
};

std::optional<CoverWindow> cover_window(const TIRProperty& property) {
    const auto& sequence = property.antecedent;
    if (property.kind != "cover" || property.consequent || sequence.terms.size() != 3 ||
        sequence_paths(sequence).size() != 1) return std::nullopt;
    const auto& first = sequence.terms[0];
    const auto& gap = sequence.terms[1];
    const auto& last = sequence.terms[2];
    const auto scalar = [](const TIRSequenceTerm& term) {
        return term.delay_from_previous == 0 && term.repeat_min == 1 && term.repeat_max == 1;
    };
    if (!scalar(first) || !scalar(last) || first.predicate.kind == "event_sequence_composition" ||
        gap.repeat_min != 1 || gap.repeat_max <= 1 ||
        gap.predicate.kind != "literal" || gap.predicate.value != "1'b1" ||
        gap.delay_from_previous > kMaximumCompactCoverOffset ||
        gap.repeat_max - 1 > kMaximumCompactCoverOffset - gap.delay_from_previous) return std::nullopt;
    return CoverWindow{gap.delay_from_previous, gap.delay_from_previous + gap.repeat_max - 1};
}

std::optional<std::uint64_t> fixed_sequence_horizon(const lowering::TIRSequence& sequence) {
    const auto horizon = lowering::bounded_scalar_sequence_horizon(sequence);
    if (!horizon || lowering::sequence_paths(sequence).size() != 1 ||
        std::any_of(sequence.terms.begin(), sequence.terms.end(),
            [](const auto& term) { return term.repeat_min != term.repeat_max; })) {
        return std::nullopt;
    }
    return horizon;
}

const TypedExpression& sequence_predicate(const TypedExpression& predicate) {
    return predicate.kind == "event_sequence_composition" ? predicate.operands.front() : predicate;
}

const TypedExpression* occurrence_repetition(const TypedExpression& predicate) {
    const auto& term = sequence_predicate(predicate);
    return term.kind == "event_occurrence_repetition" ? &term : nullptr;
}

bool history_guarded_predicate(const TypedExpression& value) {
    return value.kind == "event_history_ready" ||
        std::any_of(value.operands.begin(), value.operands.end(), history_guarded_predicate);
}

bool has_runtime_history(const TIRSequence& sequence) {
    return std::any_of(sequence.terms.begin(), sequence.terms.end(), [](const auto& term) {
        return history_guarded_predicate(term.predicate);
    });
}

bool has_counted_group(const TIRSequence& sequence) {
    return std::any_of(sequence.terms.begin(), sequence.terms.end(), [](const auto& term) {
        return sequence_predicate(term.predicate).kind == "event_counted_group";
    });
}

std::uint64_t metadata_number(const TypedExpression& value) {
    std::uint64_t number = 0;
    const auto* const end = value.value.data() + value.value.size();
    const auto parsed = std::from_chars(value.value.data(), end, number);
    if (parsed.ec != std::errc{} || parsed.ptr != end)
        throw std::logic_error("invalid counted sequence metadata");
    return number;
}

using CaptureField = std::pair<bool, std::uint64_t>;
using CaptureBit = std::pair<CaptureField, std::uint64_t>;

struct CaptureSlice {
    CaptureField field;
    std::uint64_t offset;
    std::uint64_t width;
};

// The frontend has already converted packed indices into zero-based
// offsets. Follow only static selects whose complete source is a capture.
std::optional<CaptureSlice> capture_slice(const TypedExpression& value) {
    if (value.kind == "sva_handoff_capture" || value.kind == "sva_stage_capture")
        return CaptureSlice{{value.kind == "sva_stage_capture", metadata_number(value)}, 0, value.width};
    if (value.kind != "select" || (value.value != "bit" && value.value != "part") ||
        value.operands.size() != 2 || value.operands[1].kind != "constant") return std::nullopt;
    const auto source = capture_slice(value.operands.front());
    if (!source || value.width > source->width) return std::nullopt;
    const auto& position = value.operands[1].value;
    std::uint64_t offset = 0;
    const auto end = position.data() + position.size();
    const auto parsed = std::from_chars(position.data(), end, offset);
    if (parsed.ec != std::errc{} || parsed.ptr != end || offset > source->width - value.width)
        return std::nullopt;
    return CaptureSlice{source->field, source->offset + offset, value.width};
}

struct CaptureProjection {
    std::map<CaptureBit, std::size_t> positions;

    void include(const CaptureBit& bit, const frontend::SourceLocation& location) {
        const auto [entry, inserted] = positions.try_emplace(bit, positions.size());
        if (inserted && entry->second >= 6)
            throw LoweringError(location, "cross-clock SVA capture assumptions support at most six referenced payload bits",
                                frontend::InputDiagnosticKind::Unsupported);
    }

    void collect(const TypedExpression& value) {
        if (const auto slice = capture_slice(value)) {
            for (std::uint64_t bit = 0; bit < slice->width; ++bit)
                include({slice->field, slice->offset + bit}, value.location);
            return;
        }
        for (const auto& child : value.operands) collect(child);
    }

    void substitute(TypedExpression& value, std::uint64_t configuration) const {
        if (const auto slice = capture_slice(value)) {
            std::uint64_t bits = 0;
            for (std::uint64_t bit = 0; bit < slice->width; ++bit) {
                const auto position = positions.at({slice->field, slice->offset + bit});
                bits |= ((configuration >> position) & 1U) << bit;
            }
            value.kind = "constant";
            value.value = std::to_string(bits);
            value.operands.clear();
            return;
        }
        for (auto& child : value.operands) substitute(child, configuration);
    }

    std::size_t width() const { return positions.size(); }
    std::uint64_t configurations() const { return std::uint64_t{1} << width(); }
};

std::uint64_t bounded_term_offset(const TypedExpression& expression, std::uint64_t repetitions) {
    const auto& predicate = sequence_predicate(expression);
    if (occurrence_repetition(predicate)) return 0;
    const bool stage = predicate.kind == "event_handoff_stage";
    if (!stage && predicate.kind != "event_counted_group") return repetitions - 1;
    std::uint64_t maximum = 0;
    const auto operands = stage ? 1 : predicate.operands.size();
    for (std::size_t i = 0; i < operands; ++i) {
        const auto& operand = predicate.operands[i];
        for (const auto& path : operand.operands) {
            std::uint64_t offset = 0;
            for (const auto& term : path.operands) {
                const auto delay = metadata_number(term);
                const auto suffix = bounded_term_offset(term.operands[0], metadata_number(term.operands[2]));
                if (delay > 10000 - offset || suffix > 10000 - offset - delay) return 10001;
                offset += delay + suffix;
            }
            maximum = std::max(offset, maximum);
        }
    }
    return maximum;
}

bool has_occurrence_repetition(const TIRSequence& sequence) {
    return has_counted_group(sequence) ||
        std::any_of(sequence.terms.begin(), sequence.terms.end(),
            [](const auto& term) { return occurrence_repetition(term.predicate) != nullptr; });
}

std::optional<std::uint64_t> finite_offset(const TIRSequence& sequence, bool counted) {
    if (!counted) return bounded_scalar_sequence_horizon(sequence);
    std::uint64_t maximum = 0;
    for (const auto& path : sequence_paths(sequence)) {
        std::uint64_t offset = 0;
        for (auto i = path.begin; i < path.end; ++i) {
            const auto& term = sequence.terms[i];
            const auto repetitions = bounded_term_offset(term.predicate, term.repeat_max);
            if (term.delay_from_previous > 10000 - offset ||
                repetitions > 10000 - offset - term.delay_from_previous) return std::nullopt;
            offset += term.delay_from_previous + repetitions;
        }
        maximum = std::max(offset, maximum);
    }
    return maximum;
}

struct OccurrenceCursor {
    std::size_t term;
    std::uint64_t wait;
    std::uint64_t count;
    std::vector<OccurrenceCursor> left{};
    std::vector<OccurrenceCursor> right{};
    bool started = false;
    bool left_matched = false;
    bool right_matched = false;

    bool operator<(const OccurrenceCursor& other) const {
        return std::tie(term, wait, count, started, left_matched, right_matched, left, right) <
            std::tie(other.term, other.wait, other.count, other.started, other.left_matched,
                     other.right_matched, other.left, other.right);
    }
};

using OccurrenceAttempt = std::set<OccurrenceCursor>;

enum class CountedGroup { None, First, And, Intersect, Within, Throughout, Segment, ImpliesCover, ImpliesFailure };

CountedGroup counted_group(std::string_view op) {
    if (op == "first_match") return CountedGroup::First;
    if (op == "and") return CountedGroup::And;
    if (op == "intersect") return CountedGroup::Intersect;
    if (op == "within") return CountedGroup::Within;
    if (op == "throughout") return CountedGroup::Throughout;
    throw std::logic_error("invalid counted sequence operator");
}

struct OccurrenceTerm {
    std::uint64_t delay;
    std::uint64_t minimum;
    std::uint64_t maximum;
    std::size_t predicate = 0;
    std::optional<std::size_t> readiness = std::nullopt;
    std::string_view repetition;
    std::optional<std::size_t> next;
    CountedGroup group = CountedGroup::None;
    OccurrenceAttempt left{};
    OccurrenceAttempt right{};
    std::optional<std::size_t> edge = std::nullopt;
    bool strict_entry = false;
};

struct OccurrenceStep {
    OccurrenceAttempt pending;
    std::optional<std::size_t> missing_predicate;
    bool matched = false;
    bool history_unavailable = false;
};

OccurrenceStep step_occurrence_attempt(const OccurrenceAttempt& attempt,
    const std::vector<OccurrenceTerm>& terms, const std::vector<int>& values,
    bool stop_at_match, bool guarded_history);

OccurrenceStep step_counted_group(OccurrenceCursor cursor, const OccurrenceTerm& term,
    const std::vector<OccurrenceTerm>& terms, const std::vector<int>& values, bool guarded_history) {
    const auto advance = [&](bool left, bool restart, bool stop_at_match) {
        const auto& initial = left ? term.left : term.right;
        const auto& previous = left ? cursor.left : cursor.right;
        OccurrenceAttempt live(previous.begin(), previous.end());
        if (!cursor.started || restart) live.insert(initial.begin(), initial.end());
        return step_occurrence_attempt(live, terms, values, stop_at_match, guarded_history);
    };
    const auto op = term.group;
    if (op == CountedGroup::ImpliesCover || op == CountedGroup::ImpliesFailure) {
        const auto left = cursor.left_matched ? OccurrenceStep{} : advance(true, false, true);
        if (left.missing_predicate || left.history_unavailable) return left;
        cursor.left_matched |= left.matched;
        if (!cursor.left_matched && left.pending.empty()) return {};
        const auto right = cursor.right_matched ? OccurrenceStep{} : advance(false, false, true);
        if (right.missing_predicate || right.history_unavailable) return right;
        cursor.right_matched |= right.matched;
        const bool cover = op == CountedGroup::ImpliesCover;
        const bool right_missed = !cursor.right_matched && right.pending.empty();
        if (cover ? right_missed : cursor.right_matched) return {};
        OccurrenceStep result;
        result.matched = cursor.left_matched && (cover ? cursor.right_matched : right_missed);
        if (!result.matched) {
            cursor.started = true;
            if (!cursor.left_matched) cursor.left.assign(left.pending.begin(), left.pending.end());
            else cursor.left.clear();
            if (!cursor.right_matched) cursor.right.assign(right.pending.begin(), right.pending.end());
            else cursor.right.clear();
            result.pending.insert(std::move(cursor));
        }
        return result;
    }
    if (op == CountedGroup::First || op == CountedGroup::Segment) {
        const bool first = op == CountedGroup::First;
        auto step = advance(true, false, first);
        if (first && step.matched) step.pending.clear();
        if (!step.missing_predicate && !step.pending.empty()) {
            cursor.started = true;
            cursor.left.assign(step.pending.begin(), step.pending.end());
            step.pending = {std::move(cursor)};
        }
        return step;
    }

    OccurrenceStep result;
    OccurrenceStep right;
    if (op == CountedGroup::Within) {
        right = advance(false, false, false);
        if (right.missing_predicate || right.history_unavailable ||
            (!right.matched && right.pending.empty())) return right;
    }
    if (op != CountedGroup::Within || !cursor.left_matched) {
        result = advance(true, op == CountedGroup::Within || op == CountedGroup::Throughout,
                         op == CountedGroup::Within);
        if (result.missing_predicate || result.history_unavailable) return result;
    }
    if (op == CountedGroup::Throughout && !result.matched) return {};
    if ((op == CountedGroup::And || op == CountedGroup::Intersect) &&
        !cursor.left_matched && !result.matched && result.pending.empty()) return {};

    if (op != CountedGroup::Within) {
        right = advance(false, false, false);
        if (right.missing_predicate || right.history_unavailable) return right;
    }
    const bool left_now = result.matched;
    const bool right_now = right.matched;
    bool live = false;
    switch (op) {
    case CountedGroup::And:
        // A previous endpoint can pair with a new endpoint from the other operand.
        cursor.left_matched |= left_now;
        cursor.right_matched |= right_now;
        result.matched = (left_now && cursor.right_matched) || (right_now && cursor.left_matched);
        live = (cursor.left_matched || !result.pending.empty()) &&
            (cursor.right_matched || !right.pending.empty()) &&
            (!result.pending.empty() || !right.pending.empty());
        break;
    case CountedGroup::Intersect:
        result.matched = left_now && right_now;
        live = !result.pending.empty() && !right.pending.empty();
        break;
    case CountedGroup::Within:
        // Each sample in the outer interval admits a fresh inner start.
        cursor.left_matched |= left_now;
        result.matched = cursor.left_matched && right_now;
        live = !right.pending.empty();
        if (cursor.left_matched) result.pending.clear();
        break;
    case CountedGroup::Throughout:
        result.matched = right_now;
        live = !right.pending.empty();
        break;
    default:
        throw std::logic_error("invalid counted sequence group");
    }
    if (live) {
        cursor.started = true;
        cursor.left.assign(result.pending.begin(), result.pending.end());
        cursor.right.assign(right.pending.begin(), right.pending.end());
    }
    result.pending.clear();
    if (live) result.pending.insert(std::move(cursor));
    return result;
}

// Advance the alternatives for one attempt under a partial predicate valuation.
// A nonconsecutive match can move on during a gap after its required hits.
OccurrenceStep step_occurrence_attempt(const OccurrenceAttempt& attempt,
    const std::vector<OccurrenceTerm>& terms, const std::vector<int>& values,
    bool stop_at_match, bool guarded_history) {
    OccurrenceStep result;
    std::vector<OccurrenceCursor> ready(attempt.begin(), attempt.end());
    for (std::size_t i = 0; i < ready.size(); ++i) {
        auto cursor = ready[i];
        const auto& term = terms[cursor.term];
        if (term.edge) {
            const auto event = values[*term.edge];
            if (event < 0) {
                result.missing_predicate = term.edge;
                return result;
            }
            if (event == 0) {
                result.pending.insert(std::move(cursor));
                continue;
            }
        }
        if (cursor.wait != 0) {
            --cursor.wait;
            result.pending.insert(cursor);
            continue;
        }
        if (term.group != CountedGroup::None) {
            auto step = step_counted_group(std::move(cursor), term, terms, values, guarded_history);
            if (step.history_unavailable) return step;
            if (step.missing_predicate) {
                result.missing_predicate = step.missing_predicate;
                return result;
            }
            result.pending.merge(step.pending);
            if (!step.matched) continue;
        } else {
            if (term.readiness) {
                const auto ready = values[*term.readiness];
                if (ready < 0) {
                    result.missing_predicate = term.readiness;
                    return result;
                }
                if (ready == 0) {
                    result.history_unavailable = true;
                    return result;
                }
            }
            const auto predicate = values[term.predicate];
            if (predicate < 0) {
                result.missing_predicate = term.predicate;
                return result;
            }
            const bool seen = predicate != 0;
            if (!seen && term.repetition.empty()) continue;
            if (seen) ++cursor.count;
            if (cursor.count > term.maximum) continue;
            if (cursor.count < term.maximum || term.repetition == "=")
                result.pending.insert(cursor);
            if (cursor.count < term.minimum || (!seen && term.repetition == "->")) continue;
        }
        if (!term.next) {
            result.matched = true;
            if (stop_at_match && !guarded_history) return result;
            continue;
        }
        const auto next = *term.next;
        const auto wait = terms[next].delay;
        if (terms[next].strict_entry) result.pending.insert({next, wait, 0});
        else if (wait == 0) ready.push_back({next, 0, 0});
        else result.pending.insert({next, wait - 1, 0});
    }
    return result;
}

class SequenceMonitor {
public:
    SequenceMonitor(lowering::TIRModule& model, lowering::TIRProperty& property,
                    std::size_t& generated, std::string_view sample_enable, std::string* boundary_pending)
        : model_(model), property_(property), generated_(generated), sample_enable_(sample_enable), boundary_pending_(boundary_pending) {
        for (const auto& signal : model.signals) names_.insert(signal.name);
    }

    static TIRSequence unpack(TypedExpression& packed) {
        TIRSequence sequence;
        for (auto& path : packed.operands) {
            sequence.path_lengths.push_back(path.operands.size());
            for (auto& term : path.operands) {
                sequence.terms.push_back({metadata_number(term), metadata_number(term.operands[1]),
                    metadata_number(term.operands[2]), std::move(term.operands[0]), term.location});
            }
        }
        build_sva_sequence_automaton(sequence);
        return sequence;
    }

    std::uint64_t lower_capture_implication(TypedExpression marker, std::uint64_t offset_limit) {
        const bool cover = property_.kind == "cover";
        std::vector<TypedExpression> verdicts;
        std::uint64_t horizon = 0;
        assembling_capture_lanes_ = true;
        for (std::size_t index = 0; index < marker.operands.size(); index += 2) {
            property_.antecedent = unpack(marker.operands[index]);
            property_.consequent = unpack(marker.operands[index + 1]);
            property_.implication = marker.value;
            const auto left = bounded_scalar_sequence_horizon(property_.antecedent);
            const auto right = bounded_scalar_sequence_horizon(*property_.consequent);
            const auto delta = property_.implication == "nonoverlapped" ? 1U : 0U;
            if (!left || !right || *left + *right + delta > offset_limit)
                throw LoweringError(marker.location, "SVA capture implication exceeds the finite sample offset limit",
                                    frontend::InputDiagnosticKind::Unsupported);
            horizon = std::max(horizon, *left + *right + delta);
            if (!cover && fixed_sequence_horizon(*property_.consequent)) lower(*left, *right);
            else lower_ranges(*left, *right);
            auto verdict = std::move(property_.antecedent.terms.front().predicate);
            verdicts.push_back(cover ? std::move(verdict) : negate(std::move(verdict)));
        }
        assembling_capture_lanes_ = false;
        auto any = disjunction(std::move(verdicts));
        replace_property(cover ? std::move(any) : negate(std::move(any)));
        return horizon;
    }

    void lower(std::uint64_t antecedent_horizon, std::uint64_t consequent_horizon) {
        const auto antecedent_guard = guard(lowering::antecedent_history_guard(property_));
        auto match = sequence_end(property_.antecedent, antecedent_guard, property_.consequent.has_value() || property_.kind == "cover");
        if (property_.consequent) {
            const auto delta = property_.implication == "nonoverlapped" ? 1U : 0U;
            auto trigger = delay(std::move(match), delta + consequent_horizon, true);
            const auto& guard_name = lowering::consequent_history_guard(property_);
            if (!guard_name.empty()) {
                trigger = binary("&&", std::move(trigger), delay(guard(guard_name), consequent_horizon));
            }
            match = sequence_end(*property_.consequent, guard(""));
            match = property_.kind != "cover"
                ? implication(std::move(trigger), std::move(match))
                : binary("&&", std::move(trigger), std::move(match));
        } else if (property_.kind != "cover") {
            match = implication(delay(antecedent_guard, antecedent_horizon, true), std::move(match));
        }
        replace_property(std::move(match));
    }

    void lower_ranges(std::uint64_t antecedent_horizon, std::uint64_t consequent_horizon) {
        const auto antecedent_guard = guard(lowering::antecedent_history_guard(property_));
        const bool obligation = property_.kind != "cover";
        if (property_.consequent) {
            const auto delta = property_.implication == "nonoverlapped" ? 1U : 0U;
            // At each sample, all antecedents ending there launch the same
            // consequent, even when they started at different samples.
            auto trigger = delay(matches(property_.antecedent, antecedent_guard, std::nullopt, true), delta, true);
            const auto& guard_name = lowering::consequent_history_guard(property_);
            if (!guard_name.empty()) {
                trigger = binary("&&", std::move(trigger), guard(guard_name));
            }
            if (obligation) {
                replace_property(implication(delay(std::move(trigger), consequent_horizon, true),
                    matches(*property_.consequent, guard(""), consequent_horizon)));
            } else {
                replace_property(matches(*property_.consequent, std::move(trigger), std::nullopt, true));
            }
        } else if (obligation) {
            replace_property(implication(delay(antecedent_guard, antecedent_horizon, true),
                matches(property_.antecedent, antecedent_guard, antecedent_horizon)));
        } else {
            replace_property(matches(property_.antecedent, antecedent_guard, std::nullopt, true));
        }
    }

    void lower_clock_handoff(std::string_view destination_event,
                             std::vector<TypedExpression> later_stages,
                             const std::vector<TypedExpression>& source_stages) {
        const auto& location = property_.location;
        const auto source_event = sample_enable_;
        const auto source = guard(std::string(source_event));
        const auto eligible = guard(lowering::antecedent_history_guard(property_));
        if (!source_stages.empty()) sample_enable_ = {};
        if (!property_.consequent) {
            const bool obligation = property_.kind != "cover";
            auto endpoint = monitor_attempts(property_.antecedent, binary("&&", source, eligible), obligation,
                                             source_stages, source_event);
            replace_property(obligation ? negate(std::move(endpoint)) : std::move(endpoint));
            return;
        }
        std::vector<TypedExpression> captured;
        std::optional<TypedExpression> lane_select;
        auto& first = property_.antecedent.terms.front().predicate;
        if (first.kind == "event_capture_handoff") {
            if (property_.kind == "assume") {
                auto fields = std::move(first.operands);
                const bool multiple = !first.value.empty();
                first = std::move(fields.front());
                lower_capture_assumption(source, eligible, destination_event, later_stages, fields, multiple);
                return;
            }
            if (!first.value.empty()) {
                const auto count = metadata_number(first);
                std::uint64_t width = 1;
                for (auto maximum = (count - 1) >> 1; maximum; maximum >>= 1) ++width;
                lane_select = TypedExpression{"signal", new_signal("input", width), width, false, location, {}};
            }
            captured = std::move(first.operands);
            first = std::move(captured.front());
            if (lane_select) {
                const auto rewrite = [&](const auto& self, TypedExpression& value) -> void {
                    if (value.kind == "sva_handoff_lane") {
                        TypedExpression lane{"constant", value.value, lane_select->width, false, value.location, {}};
                        value = binary("==", *lane_select, std::move(lane));
                        return;
                    }
                    for (auto& child : value.operands) self(self, child);
                };
                for (auto& term : property_.antecedent.terms) rewrite(rewrite, term.predicate);
            }
            build_sva_sequence_automaton(property_.antecedent);
        }
        auto launch = source_stages.empty()
            ? share(binary("&&", source, matches(property_.antecedent, eligible, std::nullopt, true)))
            : share(monitor_attempts(property_.antecedent, binary("&&", source, eligible), false,
                                     source_stages, source_event));
        if (!captured.empty())
            launch = select_handoff_capture(std::move(launch), captured, lane_select, later_stages);
        if (has_stage_capture(later_stages)) {
            lower_mutable_handoff(std::move(launch), destination_event, std::move(later_stages));
            return;
        }
        if (!captured.empty()) materialize_destination_history(destination_event, later_stages);
        lower_handoff_destination(std::move(launch), destination_event, later_stages);
    }

    void rewrite_destination_history(TypedExpression& value, std::string_view event) {
        for (auto& child : value.operands) rewrite_destination_history(child, event);
        if (value.kind != "sva_destination_past" && value.kind != "first_match_past") return;
        const auto cycles = metadata_number(value);
        if (!cycles || cycles > 128 || value.operands.size() != 1)
            throw LoweringError(value.location, "invalid destination capture sample offset");
        auto sampled = std::move(value.operands.front());
        auto key = std::make_pair(std::string(event), expression_semantic_key(sampled));
        auto& chain = destination_histories_[std::move(key)];
        const auto sample = guard(std::string(event));
        while (chain.size() < cycles) {
            const auto name = new_signal("history_data", sampled.width);
            model_.signals.back().is_signed = sampled.is_signed;
            model_.initial_values.emplace_back(name, PackedValue(sampled.width, 0), value.location);
            auto next = chain.empty() ? sampled : chain.back();
            model_.next_state_equations.push_back(sampled_assignment(
                model_.signals.back(), sample, std::move(next), value.location));
            chain.push_back({"signal", name, sampled.width, sampled.is_signed, value.location, {}});
        }
        auto history = chain[static_cast<std::size_t>(cycles - 1)];
        history.location = value.location;
        history.enum_type = value.enum_type;
        value = std::move(history);
    }

    void materialize_destination_history(std::string_view destination_event, std::vector<TypedExpression>& stages) {
        const auto has_write_history = [](const auto& self, const TypedExpression& value) -> bool {
            if (value.kind == "sva_destination_past") return true;
            return std::any_of(value.operands.begin(), value.operands.end(),
                [&](const auto& child) { return self(self, child); });
        };
        const auto& terms = property_.consequent->terms;
        const bool has_histories = std::any_of(terms.begin(), terms.end(), [&](const auto& term) {
            return has_write_history(has_write_history, term.predicate);
        }) || std::any_of(stages.begin(), stages.end(), [&](const auto& stage) {
            return has_write_history(has_write_history, stage);
        });
        if (!has_histories) return;

        for (auto& term : property_.consequent->terms) rewrite_destination_history(term.predicate, destination_event);
        build_sva_sequence_automaton(*property_.consequent);
        for (auto& stage : stages) rewrite_destination_history(stage.operands[0], stage.operands[1].value);
    }

    TypedExpression handoff_start(TypedExpression launch, std::string_view destination_event, bool overlap) {
        const auto& location = property_.location;
        const auto destination = guard(std::string(destination_event));

        // Pending source endpoints share their first subsequent destination
        // event. A coincident source event can join it only for overlap.
        const auto name = new_signal("history_valid");
        model_.history_guards.push_back({property_.clock, 1, name, {name}});
        auto waiting = guard(name);
        auto start = overlap ? share(binary("||", waiting, launch)) : waiting;
        auto keep = binary("&&", negate(destination), overlap ? start : waiting);
        if (!overlap) keep = binary("||", std::move(keep), std::move(launch));
        auto stored = share(std::move(keep));
        model_.next_state_equations.push_back({name, 1, stored, location});
        pending_terms_.push_back(stored);

        return start;
    }

    void lower_handoff_destination(TypedExpression launch, std::string_view destination_event,
                                   const std::vector<TypedExpression>& later_stages) {
        auto start = handoff_start(std::move(launch), destination_event, property_.implication == "overlapped");
        const auto destination = guard(std::string(destination_event));
        if (!later_stages.empty()) {
            start = share(binary("&&", std::move(start), destination));
            sample_enable_ = {};
            const bool obligation = property_.kind != "cover";
            auto endpoint = monitor_attempts(*property_.consequent, std::move(start), obligation,
                                             later_stages, destination_event);
            replace_property(obligation ? negate(std::move(endpoint)) : std::move(endpoint));
            return;
        }
        sample_enable_ = destination_event;
        auto endpoint = property_.kind == "cover"
            ? matches(*property_.consequent, start, std::nullopt, true)
            : negate(monitor_attempts(*property_.consequent, std::move(start), true));
        replace_property(std::move(endpoint));
    }

    bool has_stage_capture(const std::vector<TypedExpression>& stages) const {
        if (property_.consequent->terms.front().predicate.kind == "event_stage_capture") return true;
        return std::any_of(stages.begin(), stages.end(), [](const auto& stage) {
            return stage.operands[0].operands.front().operands.front().operands.front().kind == "event_stage_capture";
        });
    }

    void lower_mutable_handoff(TypedExpression launch, std::string_view destination_event,
                               std::vector<TypedExpression> stages) {
        const bool obligation = property_.kind != "cover";
        auto start = handoff_start(std::move(launch), destination_event, property_.implication == "overlapped");
        auto sequence = std::move(*property_.consequent);
        std::map<std::string, TypedExpression> transfers;
        std::vector<TypedExpression> failures;
        auto event = destination_event;
        for (auto it = stages.begin();; ++it) {
            const auto substitute = [&](const auto& self, TypedExpression& value) -> void {
                if (value.kind == "sva_stage_capture") {
                    const auto reference = transfers.find(value.value);
                    if (reference == transfers.end())
                        throw LoweringError(value.location, "SVA capture referenced before its stage transfer");
                    const auto enum_type = value.enum_type;
                    value = reference->second;
                    value.enum_type = enum_type;
                    return;
                }
                for (auto& child : value.operands) self(self, child);
            };
            for (auto& term : sequence.terms) {
                substitute(substitute, term.predicate);
                rewrite_destination_history(term.predicate, event);
            }
            std::vector<TypedExpression> values;
            auto& first = sequence.terms.front().predicate;
            if (first.kind == "event_stage_capture") {
                values = std::move(first.operands);
                first = std::move(values.front());
            }
            build_sva_sequence_automaton(sequence);
            sample_enable_ = event;
            const auto edge = guard(std::string(event));
            if (obligation) failures.push_back(binary("&&", edge,
                monitor_attempts(sequence, start, true)));
            if (it == stages.end()) {
                auto outcome = obligation ? negate(disjunction(std::move(failures)))
                    : binary("&&", edge, matches(sequence, start, std::nullopt, true));
                sample_enable_ = {};
                replace_property(std::move(outcome));
                return;
            }
            auto complete = share(binary("&&", edge, matches(sequence, start, std::nullopt, !obligation)));
            for (auto index = std::size_t{1}; index < values.size(); ++index) {
                auto& field = values[index];
                auto next = hold_capture(complete, std::move(field.operands.front()), field.location);
                transfers.emplace(field.value, std::move(next));
            }
            event = it->operands[1].value;
            start = handoff_start(std::move(complete), event, it->operands[2].value == "1'b0");
            sequence = unpack(it->operands[0]);
        }
    }

    struct ProjectedSource {
        std::vector<TypedExpression> launches;
        std::vector<TypedExpression> payloads;
    };

    ProjectedSource project_source(const TypedExpression& source_event, const TypedExpression& eligible,
                                    const std::vector<TypedExpression>& fields, bool multiple,
                                    const CaptureProjection& layout) {
        const auto& location = property_.location;
        build_sva_sequence_automaton(property_.antecedent);
        const auto paths = sequence_paths(property_.antecedent);
        ProjectedSource projected;
        const auto width = layout.width();
        const auto constant = [&](std::uint64_t value, std::uint64_t bits, bool sign) {
            return TypedExpression{"constant", std::to_string(value), bits, sign, location, {}};
        };
        const auto remove_lane = [&](const auto& self, TypedExpression& value) -> void {
            if (value.kind == "sva_handoff_lane") {
                value = {"literal", "1'b1", 1, false, value.location, {}};
                return;
            }
            for (auto& child : value.operands) self(self, child);
        };
        for (const auto& path : paths) {
            TIRSequence sequence;
            for (auto index = path.begin; index < path.end; ++index) {
                auto term = property_.antecedent.terms[index];
                remove_lane(remove_lane, term.predicate);
                sequence.terms.push_back(std::move(term));
            }
            build_sva_sequence_automaton(sequence);
            projected.launches.push_back(share(binary("&&", source_event, matches(sequence, eligible, std::nullopt, true))));
            if (!width) continue;
            std::vector<TypedExpression> bits(width);
            std::map<std::uint64_t, TypedExpression> sampled_fields;
            for (const auto& [key, position] : layout.positions) {
                const auto& [field, bit] = key;
                if (field.first) throw std::logic_error("updated capture is live before its source stage");
                auto found = sampled_fields.find(field.second);
                if (found == sampled_fields.end()) {
                    const auto& captured = fields.at(field.second + 1);
                    const auto& source = multiple ? captured.operands.at(projected.launches.size() - 1) : captured;
                    found = sampled_fields.emplace(field.second, sampled_predicate(source)).first;
                }
                bits[width - 1 - position] = {"select", "bit", 1, false, location,
                    {found->second, constant(bit, 32, false)}};
            }
            if (width == 1) projected.payloads.push_back(share(std::move(bits.front())));
            else projected.payloads.push_back(share({"concatenation", "", width, false, location, std::move(bits)}));
        }

        return projected;
    }

    TypedExpression projected_launch(const ProjectedSource& source, std::size_t width, std::uint64_t value) {
        const auto& location = property_.location;
        std::vector<TypedExpression> starts;
        for (std::size_t index = 0; index < source.launches.size(); ++index) {
            auto start = source.launches[index];
            if (width)
                start = binary("&&", std::move(start), binary("==", source.payloads[index],
                    {"constant", std::to_string(value), width, false, location, {}}));
            starts.push_back(std::move(start));
        }
        return share(disjunction(std::move(starts)));
    }

    void lower_capture_assumption(const TypedExpression& source_event, const TypedExpression& eligible,
                                  std::string_view destination_event,
                                  const std::vector<TypedExpression>& later_stages,
                                  const std::vector<TypedExpression>& fields, bool multiple) {
        if (has_stage_capture(later_stages)) {
            lower_mutable_assumption(source_event, eligible, destination_event, later_stages, fields, multiple);
            return;
        }
        CaptureProjection layout;
        for (const auto& term : property_.consequent->terms) layout.collect(term.predicate);
        for (const auto& stage : later_stages) layout.collect(stage);
        const auto source = project_source(source_event, eligible, fields, multiple, layout);
        const auto consequent = *property_.consequent;
        const auto implication_kind = property_.implication;
        std::vector<TypedExpression> violations;
        assembling_capture_lanes_ = true;
        for (std::uint64_t value = 0; value < layout.configurations(); ++value) {
            auto launch = projected_launch(source, layout.width(), value);
            property_.consequent = consequent;
            property_.implication = implication_kind;
            for (auto& term : property_.consequent->terms) layout.substitute(term.predicate, value);
            build_sva_sequence_automaton(*property_.consequent);
            auto stages = later_stages;
            for (auto& stage : stages) layout.substitute(stage, value);
            materialize_destination_history(destination_event, stages);
            lower_handoff_destination(std::move(launch), destination_event, stages);
            violations.push_back(negate(std::move(property_.antecedent.terms.front().predicate)));
        }
        assembling_capture_lanes_ = false;
        replace_property(negate(disjunction(std::move(violations))));
    }

    void lower_mutable_assumption(const TypedExpression& source_event, const TypedExpression& eligible,
                                  std::string_view destination_event, std::vector<TypedExpression> later_stages,
                                  const std::vector<TypedExpression>& fields, bool multiple) {
        struct Stage {
            TIRSequence sequence;
            std::string event;
            bool overlap;
            std::map<CaptureField, TypedExpression> updates{};
            CaptureProjection input{};
        };
        std::vector<Stage> stages;
        stages.push_back({*property_.consequent, std::string(destination_event), property_.implication == "overlapped"});
        for (auto& later : later_stages)
            stages.push_back({unpack(later.operands[0]), later.operands[1].value, later.operands[2].value == "1'b0"});
        for (auto& stage : stages) {
            auto& first = stage.sequence.terms.front().predicate;
            if (first.kind != "event_stage_capture") continue;
            auto operands = std::move(first.operands);
            first = std::move(operands.front());
            for (auto i = std::size_t{1}; i < operands.size(); ++i) {
                auto& field = operands[i];
                stage.updates.emplace(CaptureField{true, metadata_number(field)}, std::move(field.operands.front()));
            }
        }

        // Work backwards from observations to carry only the bits live
        // on each handoff. New values are computed at the stage endpoint.
        for (auto i = stages.size(); i-- > 0;) {
            auto& stage = stages[i];
            if (i + 1 < stages.size()) {
                std::set<CaptureField> used_updates;
                for (const auto& [bit, position] : stages[i + 1].input.positions) {
                    if (const auto found = stage.updates.find(bit.first); found != stage.updates.end()) {
                        if (used_updates.insert(bit.first).second) stage.input.collect(found->second);
                    } else {
                        stage.input.include(bit, stage.sequence.terms.front().location);
                    }
                }
            }
            for (const auto& term : stage.sequence.terms) stage.input.collect(term.predicate);
        }
        const auto& incoming = stages.front().input;
        const auto source = project_source(source_event, eligible, fields, multiple, incoming);
        std::vector<TypedExpression> launches;
        for (std::uint64_t value = 0; value < incoming.configurations(); ++value)
            launches.push_back(projected_launch(source, incoming.width(), value));
        const auto& location = property_.location;
        std::vector<TypedExpression> failures;
        for (std::size_t i = 0; i < stages.size(); ++i) {
            const auto& stage = stages[i];
            sample_enable_ = stage.event;
            const auto edge = guard(stage.event);
            const auto* next = i + 1 < stages.size() ? &stages[i + 1].input : nullptr;
            std::vector<std::vector<TypedExpression>> arrivals(next ? next->configurations() : 0);
            for (std::uint64_t value = 0; value < launches.size(); ++value) {
                auto sequence = stage.sequence;
                for (auto& term : sequence.terms) {
                    stage.input.substitute(term.predicate, value);
                    rewrite_destination_history(term.predicate, stage.event);
                }
                build_sva_sequence_automaton(sequence);
                auto start = handoff_start(std::move(launches[value]), stage.event, stage.overlap);
                failures.push_back(binary("&&", edge, monitor_attempts(sequence, start, true)));
                if (!next) continue;
                auto complete = share(binary("&&", edge, matches(sequence, start, std::nullopt)));
                std::map<CaptureField, TypedExpression> produced;
                std::uint64_t retained = 0;
                std::vector<std::size_t> changed;
                std::vector<TypedExpression> bits;
                for (const auto& [bit, position] : next->positions) {
                    if (const auto updated = stage.updates.find(bit.first); updated != stage.updates.end()) {
                        auto [it, inserted] = produced.try_emplace(bit.first, updated->second);
                        if (inserted) {
                            stage.input.substitute(it->second, value);
                            rewrite_destination_history(it->second, stage.event);
                        }
                        changed.push_back(position);
                        bits.push_back({"select", "bit", 1, false, location, {it->second,
                            {"constant", std::to_string(bit.second), 32, false, location, {}}}});
                    } else {
                        auto from = stage.input.positions.at(bit);
                        retained |= ((value >> from) & 1U) << position;
                    }
                }
                if (bits.empty()) {
                    arrivals[retained].push_back(std::move(complete));
                    continue;
                }
                const auto width = bits.size();
                std::reverse(bits.begin(), bits.end());
                auto packed = bits.size() == 1 ? std::move(bits.front())
                    : TypedExpression{"concatenation", "", width, false, location, std::move(bits)};
                packed = share(std::move(packed));
                for (std::uint64_t choice = 0; choice < (std::uint64_t{1} << width); ++choice) {
                    auto outgoing = retained;
                    for (std::size_t bit = 0; bit < changed.size(); ++bit)
                        outgoing |= ((choice >> bit) & 1U) << changed[bit];
                    auto matches_choice = binary("==", packed,
                        {"constant", std::to_string(choice), width, false, location, {}});
                    arrivals[outgoing].push_back(binary("&&", complete, std::move(matches_choice)));
                }
            }
            launches.clear();
            for (auto& arrivals_with_value : arrivals)
                launches.push_back(share(disjunction(std::move(arrivals_with_value))));
        }
        sample_enable_ = {};
        replace_property(negate(disjunction(std::move(failures))));
    }

    TypedExpression hold_capture(const TypedExpression& enable, TypedExpression sampled,
                                 const frontend::SourceLocation& location) {
        const auto width = sampled.width;
        const auto sign = sampled.is_signed;
        const auto storage = new_signal("history_data", width);
        model_.signals.back().is_signed = sign;
        model_.initial_values.emplace_back(storage, PackedValue(width, 0), location);
        TypedExpression saved{"signal", storage, width, sign, location, {}};
        // Coincident destination edges observe the transfer before its register updates.
        auto current = share({"conditional", "?:", width, sign, location, {enable, std::move(sampled), saved}});
        current.is_signed = sign;
        model_.signals.back().is_signed = sign;
        model_.next_state_equations.push_back({storage, width, current, location});
        return current;
    }

    TypedExpression select_handoff_capture(TypedExpression launch, std::vector<TypedExpression>& captured,
                                           const std::optional<TypedExpression>& lane_select,
                                           std::vector<TypedExpression>& later_stages) {
        const auto& location = property_.location;
        const auto select = new_signal("input");
        const auto taken = new_signal("history_valid");
        model_.history_guards.push_back({property_.clock, 1, taken, {taken}});
        // A proof quantifies over all choices of the selected launch, and a
        // failing assertion or cover witness can select any one launch.
        launch = share(binary("&&", std::move(launch),
                              binary("&&", guard(select), negate(guard(taken)))));
        model_.next_state_equations.push_back({taken, 1, binary("||", guard(taken), launch), location});

        const auto select_field = [&](const auto& self, TypedExpression& field, std::size_t first,
                                      std::size_t stop) -> TypedExpression {
            if (first + 1 == stop) return sampled_predicate(field.operands[first]);
            const auto middle = first + (stop - first) / 2;
            TypedExpression threshold{"constant", std::to_string(middle), lane_select->width, false, location, {}};
            return {"conditional", "?:", field.width, field.is_signed, location,
                {binary("<", *lane_select, std::move(threshold)), self(self, field, first, middle),
                 self(self, field, middle, stop)}, field.enum_type};
        };
        std::map<std::uint64_t, TypedExpression> replacements;
        const auto rewrite = [&](const auto& self, TypedExpression& expression) -> void {
            if (expression.kind != "sva_handoff_capture") {
                for (auto& operand : expression.operands) self(self, operand);
                return;
            }
            const auto field = metadata_number(expression);
            auto found = replacements.find(field);
            if (found == replacements.end()) {
                auto& source = captured.at(field + 1);
                auto sampled = lane_select ? select_field(select_field, source, 0, source.operands.size())
                                           : sampled_predicate(source);
                found = replacements.emplace(field, hold_capture(launch, std::move(sampled), location)).first;
            }
            const auto enum_type = expression.enum_type;
            expression = found->second;
            expression.enum_type = enum_type;
        };
        for (auto& term : property_.consequent->terms) rewrite(rewrite, term.predicate);
        for (auto& stage : later_stages) rewrite(rewrite, stage);
        build_sva_sequence_automaton(*property_.consequent);
        return launch;
    }

    TypedExpression consequent_start() {
        const auto antecedent_guard = guard(lowering::antecedent_history_guard(property_));
        const auto delta = property_.implication == "nonoverlapped" ? 1U : 0U;
        auto start = delay(matches(property_.antecedent, antecedent_guard, std::nullopt, true), delta, true);
        const auto& history = lowering::consequent_history_guard(property_);
        if (!history.empty()) start = binary("&&", std::move(start), guard(history));
        return start;
    }

    void lower_dynamic_consequent() {
        auto start = consequent_start();
        replace_property(negate(monitor_attempts(*property_.consequent, std::move(start), true)));
    }

    void lower_guarded_sequence() {
        auto start = guard(lowering::antecedent_history_guard(property_));
        replace_property(negate(monitor_attempts(property_.antecedent, std::move(start), true)));
    }

    std::uint64_t lower_wrapped_sequence(std::uint64_t limit) {
        auto& operand = property_.consequent ? *property_.consequent : property_.antecedent;
        const bool cover = property_.kind == "cover";
        auto start = property_.consequent ? consequent_start() : guard(lowering::antecedent_history_guard(property_));
        auto result = wrapped_sequence_outcome(operand, std::move(start), cover, limit);
        replace_property(cover ? std::move(result.first) : negate(std::move(result.first)));
        return result.second;
    }

    struct AbortGates {
        TypedExpression clear;
        TypedExpression reject;
    };

    AbortGates abort_gates(const TypedExpression& wrapper, bool between_edges = false) {
        TypedExpression clear{"literal", "1'b0", 1, false, wrapper.location, {}};
        auto reject = clear;
        for (std::size_t i = 1; i < wrapper.operands.size(); ++i) {
            const auto& abort = wrapper.operands[i];
            const bool asynchronous = abort.value == "accept_on" || abort.value == "reject_on";
            if (between_edges && !asynchronous) continue;
            auto condition = share(sampled_predicate(abort.operands.front()));
            if (abort.value == "sync_reject_on" || abort.value == "reject_on") {
                auto wins = binary("&&", condition, negate(clear));
                reject = share(binary("||", std::move(reject), std::move(wins)));
            }
            clear = share(binary("||", std::move(clear), std::move(condition)));
        }
        return {std::move(clear), std::move(reject)};
    }

    std::pair<TypedExpression, std::uint64_t> wrapped_sequence_outcome(
        TIRSequence& sequence, TypedExpression start, bool cover, std::uint64_t limit) {
        auto& first = sequence.terms.front().predicate;
        std::optional<AbortGates> abort;
        std::optional<AbortGates> between_edges;
        if (first.kind == "event_synchronous_abort" || first.kind == "event_asynchronous_abort") {
            abort.emplace(abort_gates(first));
            if (first.kind == "event_asynchronous_abort") between_edges.emplace(abort_gates(first, true));
            auto sequence_operand = std::move(first.operands.front());
            first = std::move(sequence_operand);
        }
        const bool negated = first.kind == "event_negated_strong" ||
            (first.kind == "event_sequence_strength" && first.value == "not weak");
        if (first.kind == "event_negated_strong" || first.kind == "event_sequence_strength") {
            auto sequence_operand = std::move(first.operands.front());
            first = std::move(sequence_operand);
        }
        build_sva_sequence_automaton(sequence);
        const auto horizon = bounded_scalar_sequence_horizon(sequence);
        if (!horizon || *horizon > limit || has_occurrence_repetition(sequence))
            throw LoweringError(first.location, "abort and explicit sequence strength require a finite sequence within the Event Mask sample offset limit",
                                frontend::InputDiagnosticKind::Unsupported);
        return {monitor_attempts(sequence, std::move(start), cover == negated, {}, {}, true,
            abort ? &*abort : nullptr, !cover, between_edges ? &*between_edges : nullptr), *horizon};
    }

    void lower_until(const TypedExpression& predicate) {
        const bool cover = property_.kind == "cover";
        auto start = property_.consequent ? consequent_start() : guard(lowering::antecedent_history_guard(property_));
        auto result = until_outcome(predicate, std::move(start), cover);
        replace_property(cover ? std::move(result) : negate(std::move(result)));
    }

    TypedExpression until_outcome(const TypedExpression& predicate, TypedExpression start, bool cover) {
        const bool inclusive = predicate.value == "until_with";
        auto hold = share(sampled_predicate(predicate.operands[0]));
        auto done = share(sampled_predicate(predicate.operands[1]));
        const auto name = new_signal("history_valid");
        model_.history_guards.push_back({property_.clock, 1, name, {name}});
        TIRSignal waiting{name, 1, false, "history_valid", predicate.location};
        auto active = share(binary("||", std::move(start), guard(name)));
        // Every live attempt shares the same future and ends together.
        auto next_pending = binary("&&", active, binary("&&", hold, negate(done)));
        auto next = sampled_assignment(waiting, guard(std::string(sample_enable_)),
            std::move(next_pending), predicate.location);
        if (boundary_pending_) {
            auto stored = share(std::move(next.expression));
            pending_terms_.push_back(stored);
            next.expression = std::move(stored);
        }
        model_.next_state_equations.push_back(std::move(next));

        if (cover) {
            auto matched = inclusive ? binary("&&", std::move(done), std::move(hold)) : std::move(done);
            return binary("&&", std::move(active), std::move(matched));
        }
        auto failure = negate(std::move(hold));
        if (!inclusive) failure = binary("&&", std::move(failure), negate(std::move(done)));
        return binary("&&", std::move(active), std::move(failure));
    }

    std::uint64_t lower_logical_implication(TypedExpression predicate, std::uint64_t maximum_offset) {
        const bool cover = property_.kind == "cover";
        auto start = property_.consequent ? consequent_start() : guard(lowering::antecedent_history_guard(property_));
        auto result = logical_implication_outcome(std::move(predicate), std::move(start), cover, maximum_offset);
        replace_property(cover ? std::move(result.first) : negate(std::move(result.first)));
        return result.second;
    }

    std::pair<TypedExpression, std::uint64_t> logical_implication_outcome(
        TypedExpression predicate, TypedExpression start, bool cover, std::uint64_t limit) {
        std::uint64_t horizon = 0;
        for (const auto& operand : predicate.operands) {
            auto copy = operand;
            const auto sequence = unpack(copy);
            const auto offset = bounded_scalar_sequence_horizon(sequence);
            if (!offset || *offset > limit || has_occurrence_repetition(sequence))
                throw LoweringError(predicate.location, "implies requires finite sequence operands within the sample offset limit",
                                    frontend::InputDiagnosticKind::Unsupported);
            horizon = std::max(horizon, *offset);
        }
        predicate.value = cover ? "cover" : "failure";
        auto location = predicate.location;
        TIRSequence sequence;
        sequence.terms.push_back({0, 1, 1, std::move(predicate), std::move(location)});
        build_sva_sequence_automaton(sequence);
        return {monitor_attempts(sequence, std::move(start), false, {}, {}, true), horizon};
    }

    std::uint64_t lower_conditional_property(TypedExpression conditional, std::uint64_t maximum_offset) {
        auto start = property_.consequent ? consequent_start() : guard(lowering::antecedent_history_guard(property_));
        const bool cover = property_.kind == "cover";
        const auto result = conditional_outcome(std::move(conditional), std::move(start), cover, maximum_offset);
        replace_property(cover ? result.first : negate(result.first));
        return result.second;
    }

    std::pair<TypedExpression, std::uint64_t> conditional_outcome(
        TypedExpression conditional, TypedExpression start, bool cover, std::uint64_t limit) {
        const auto& predicate = conditional.operands.front();
        const auto* selected = &predicate;
        if (predicate.kind == "event_history_ready") {
            auto ready = share(sampled_predicate(predicate.operands.front()));
            record_unavailable_history(binary("&&", start, negate(ready)));
            start = share(binary("&&", std::move(start), std::move(ready)));
            selected = &predicate.operands[1];
        }
        auto selector = share(sampled_predicate(*selected));
        auto pass_start = share(binary("&&", start, selector));
        auto yes = branch_outcome(conditional.operands[1], std::move(pass_start), cover, limit);
        if (conditional.operands.size() == 2) return yes;
        auto fail_start = share(binary("&&", std::move(start), negate(std::move(selector))));
        auto no = branch_outcome(conditional.operands[2], std::move(fail_start), cover, limit);
        return {share(binary("||", std::move(yes.first), std::move(no.first))), std::max(yes.second, no.second)};
    }

    std::pair<TypedExpression, std::uint64_t> branch_outcome(
        TypedExpression& branch, TypedExpression start, bool cover, std::uint64_t limit) {
        const auto require_offset = [&](const TIRSequence& sequence, std::uint64_t available, bool counted) {
            const auto offset = finite_offset(sequence, counted);
            if (!offset || *offset > available)
                throw LoweringError(branch.location, "conditional property exceeds the Event Mask sample offset limit",
                                    frontend::InputDiagnosticKind::Unsupported);
            return *offset;
        };
        auto sequence = unpack(branch.operands.front());
        std::uint64_t onset = 0;
        if (branch.operands.size() == 2) {
            const auto shift = branch.value == "nonoverlapped" ? 1U : 0U;
            onset = require_offset(sequence, limit, has_occurrence_repetition(sequence)) + shift;
            if (onset > limit)
                throw LoweringError(branch.location, "conditional implication exceeds the Event Mask sample offset limit",
                                    frontend::InputDiagnosticKind::Unsupported);
            start = delay(matches(sequence, start, std::nullopt, true), shift, true);
            sequence = unpack(branch.operands[1]);
        }
        auto& first = sequence.terms.front().predicate;
        if (first.kind == "event_property_if") {
            auto result = conditional_outcome(std::move(first), std::move(start), cover, limit - onset);
            result.second += onset;
            return result;
        }
        if (first.kind == "event_property_until")
            return {until_outcome(first, std::move(start), cover), onset};
        if (first.kind == "event_property_implies") {
            auto result = logical_implication_outcome(std::move(first), std::move(start), cover, limit - onset);
            result.second += onset;
            return result;
        }
        if (first.kind == "event_negated_strong" || first.kind == "event_sequence_strength" ||
            first.kind == "event_synchronous_abort" || first.kind == "event_asynchronous_abort") {
            auto result = wrapped_sequence_outcome(sequence, std::move(start), cover, limit - onset);
            result.second += onset;
            return result;
        }
        const auto horizon = require_offset(sequence, limit - onset, has_occurrence_repetition(sequence));
        return {monitor_attempts(sequence, std::move(start), !cover, {}, {}, true), onset + horizon};
    }

    TypedExpression monitor_attempts(const TIRSequence& sequence, TypedExpression start, bool obligation,
        const std::vector<TypedExpression>& later_stages = {}, std::string_view first_event = {},
        bool stop_on_match = false, const AbortGates* abort = nullptr, bool report_rejection = false,
        const AbortGates* between_edges = nullptr) {
        std::map<std::string, std::size_t> alphabet;
        std::vector<TypedExpression> predicates;
        std::vector<OccurrenceTerm> terms;
        const auto add_predicate = [&](const TypedExpression& expression) {
            auto value = sampled_predicate(expression);
            const auto [entry, inserted] = alphabet.try_emplace(expression_semantic_key(value), predicates.size());
            if (inserted) predicates.push_back(std::move(value));
            return entry->second;
        };
        const auto append = [&](const auto& self, const TypedExpression& expression, std::uint64_t delay,
                                std::uint64_t minimum, std::uint64_t maximum) -> std::size_t {
            const auto& predicate = sequence_predicate(expression);
            OccurrenceTerm term{delay, minimum, maximum, 0, std::nullopt, {}, {}};
            if (predicate.kind == "event_counted_group" || predicate.kind == "event_handoff_stage" ||
                predicate.kind == "event_property_implies") {
                const bool stage = predicate.kind == "event_handoff_stage";
                if (stage) term.group = CountedGroup::Segment;
                else if (predicate.kind == "event_property_implies")
                    term.group = predicate.value == "cover" ? CountedGroup::ImpliesCover : CountedGroup::ImpliesFailure;
                else term.group = counted_group(predicate.value);
                if (stage) {
                    term.edge = add_predicate(predicate.operands[1]);
                    term.strict_entry = predicate.operands[2].value == "1'b1";
                }
                const auto operands = stage ? 1 : predicate.operands.size();
                for (std::size_t side = 0; side < operands; ++side) {
                    auto& initial = side == 0 ? term.left : term.right;
                    for (const auto& path : predicate.operands[side].operands) {
                        std::optional<std::size_t> previous;
                        for (const auto& operand : path.operands) {
                            const auto id = self(self, operand.operands[0], metadata_number(operand),
                                metadata_number(operand.operands[1]), metadata_number(operand.operands[2]));
                            if (previous) terms[*previous].next = id;
                            else initial.insert({id, terms[id].delay, 0});
                            previous = id;
                        }
                    }
                }
            } else {
                const auto* repetition = occurrence_repetition(predicate);
                const auto& atom = repetition ? repetition->operands.front() : predicate;
                if (atom.kind == "event_history_ready") {
                    term.readiness = add_predicate(atom.operands[0]);
                    term.predicate = add_predicate(atom.operands[1]);
                } else {
                    term.predicate = add_predicate(atom);
                }
                if (repetition) term.repetition = repetition->value;
            }
            const auto id = terms.size();
            terms.push_back(std::move(term));
            return id;
        };
        OccurrenceAttempt initial;
        for (const auto& path : sequence_paths(sequence)) {
            std::optional<std::size_t> previous;
            for (auto i = path.begin; i < path.end; ++i) {
                const auto& term = sequence.terms[i];
                const auto id = append(append, term.predicate, term.delay_from_previous,
                    term.repeat_min, term.repeat_max);
                if (previous) terms[*previous].next = id;
                else initial.insert({id, terms[id].delay, 0});
                previous = id;
            }
        }
        if (!later_stages.empty()) {
            OccurrenceTerm first{0, 1, 1, 0, std::nullopt, {}, {}};
            first.group = CountedGroup::Segment;
            first.left = std::move(initial);
            first.edge = add_predicate(guard(std::string(first_event)));
            auto previous = terms.size();
            initial = {{previous, 0, 0}};
            terms.push_back(std::move(first));
            for (const auto& stage : later_stages) {
                const auto id = append(append, stage, 0, 1, 1);
                terms[previous].next = id;
                previous = id;
            }
        }
        std::vector<int> values;
        values.reserve(predicates.size());
        for (auto& predicate : predicates) {
            if (predicate.kind == "literal" && predicate.value == "1'b0") values.push_back(0);
            else if (predicate.kind == "literal" && predicate.value == "1'b1") values.push_back(1);
            else {
                values.push_back(-1);
                predicate = share(std::move(predicate));
            }
        }
        struct ActiveAttempt {
            OccurrenceAttempt alternatives;
            TypedExpression state;
            std::vector<TypedExpression> incoming;
        };
        std::vector<ActiveAttempt> attempts;
        std::map<OccurrenceAttempt, std::size_t> attempt_ids;
        std::vector<TypedExpression> endpoints;
        std::vector<TypedExpression> unavailable;
        const bool guarded_history = has_runtime_history(sequence) ||
            std::any_of(later_stages.begin(), later_stages.end(), history_guarded_predicate);
        constexpr std::size_t maximum_attempt_states = 256;
        constexpr std::size_t maximum_decision_nodes = 2048;
        std::size_t decisions = 0;
        const auto check_limit = [&](bool exceeded) {
            if (exceeded)
                throw LoweringError(property_.location,
                    "Event Mask sequence exceeds the attempt monitor limit for " + property_.name,
                    frontend::InputDiagnosticKind::Unsupported);
        };
        const auto record_transition = [&](const auto& self, const OccurrenceAttempt& attempt,
                                           TypedExpression active) -> void {
            check_limit(++decisions > maximum_decision_nodes);
            auto step = step_occurrence_attempt(attempt, terms, values, obligation, guarded_history);
            if (step.history_unavailable) {
                unavailable.push_back(std::move(active));
                return;
            }
            if (step.missing_predicate) {
                const auto id = *step.missing_predicate;
                values[id] = 0;
                self(self, attempt, share(binary("&&", active, negate(predicates[id]))));
                values[id] = 1;
                self(self, attempt, share(binary("&&", std::move(active), predicates[id])));
                values[id] = -1;
                return;
            }
            if (obligation && step.matched) return;
            if (step.matched || (obligation && step.pending.empty()))
                endpoints.push_back(active);
            if (!step.pending.empty() && !(stop_on_match && step.matched)) {
                const auto [entry, inserted] = attempt_ids.try_emplace(step.pending, attempts.size());
                if (inserted) {
                    check_limit(attempts.size() >= maximum_attempt_states);
                    const auto name = new_signal("history_valid");
                    model_.history_guards.push_back({property_.clock, 1, name, {name}});
                    attempts.push_back({std::move(step.pending), guard(name), {}});
                }
                attempts[entry->second].incoming.push_back(std::move(active));
            }
        };
        const auto evaluate = [&](const OccurrenceAttempt& attempt, TypedExpression active) {
            if (abort) {
                if (report_rejection)
                    endpoints.push_back(share(binary("&&", active, abort->reject)));
                active = share(binary("&&", std::move(active), negate(abort->clear)));
            }
            record_transition(record_transition, attempt, std::move(active));
        };
        // Equal alternative sets have identical futures, so a bit per set is
        // enough even when several independently launched attempts reach it.
        if (!later_stages.empty()) {
            // The launch expression already requires this first edge.
            const auto first_clock = *terms[initial.begin()->term].edge;
            values[first_clock] = 1;
            evaluate(initial, std::move(start));
            values[first_clock] = -1;
        } else {
            evaluate(initial, std::move(start));
        }
        for (std::size_t index = 0; index < attempts.size(); ++index) {
            const auto alternatives = attempts[index].alternatives;
            evaluate(alternatives, attempts[index].state);
        }
        const auto sample = guard(std::string(sample_enable_));
        for (auto& attempt : attempts) {
            TIRSignal bit{attempt.state.value, 1, false, "history_valid", property_.location};
            auto next = sampled_assignment(bit, sample, disjunction(std::move(attempt.incoming)), property_.location);
            if (between_edges) {
                // The pulse invalidates stored attempts even on a global step
                // at which the property clock does not have a sampling edge.
                next.expression = binary("&&", negate(between_edges->clear), std::move(next.expression));
                if (report_rejection)
                    off_edge_rejection_.push_back(binary("&&", attempt.state, between_edges->reject));
            }
            if (boundary_pending_) {
                auto stored = share(std::move(next.expression));
                pending_terms_.push_back(stored);
                next.expression = std::move(stored);
            }
            model_.next_state_equations.push_back(std::move(next));
        }
        if (boundary_pending_ && !unavailable.empty())
            record_unavailable_history(disjunction(std::move(unavailable)));
        return disjunction(std::move(endpoints));
    }

    void record_unavailable_history(TypedExpression unavailable) {
        if (!boundary_pending_) return;
        // A canceled attempt leaves an unchecked interval until disabled.
        const auto name = new_signal("history_valid");
        model_.history_guards.push_back({property_.clock, 1, name, {name}});
        TIRSignal bit{name, 1, false, "history_valid", property_.location};
        auto next = sampled_assignment(bit, guard(std::string(sample_enable_)),
            binary("||", guard(name), std::move(unavailable)), property_.location);
        auto stored = share(std::move(next.expression));
        pending_terms_.push_back(stored);
        next.expression = std::move(stored);
        model_.next_state_equations.push_back(std::move(next));
    }

    void lower_cover_window(CoverWindow window) {
        const auto& location = property_.location;
        auto trigger = binary("&&", guard(lowering::antecedent_history_guard(property_)),
                              property_.antecedent.terms.front().predicate);
        const auto immediate = trigger;
        if (window.minimum > 1) trigger = delay(std::move(trigger), window.minimum - 1, true);

        // For existential cover, the latest eligible trigger dominates every
        // earlier one. Store its remaining number of eligible samples.
        const auto lifetime = window.maximum - (window.minimum ? window.minimum - 1 : 0);
        std::uint64_t width = 0;
        for (auto value = lifetime; value; value >>= 1) ++width;
        std::vector<std::string> names;
        std::vector<TypedExpression> bits;
        for (std::uint64_t bit = 0; bit < width; ++bit) {
            names.push_back(new_signal("history_valid"));
            bits.push_back(guard(names.back()));
            model_.history_guards.push_back({property_.clock, 1, names.back(), {names.back()}});
        }
        const auto remaining = share({"concatenation", "{}", width, false, location, std::move(bits)});
        const auto constant = [&](std::uint64_t value) {
            return TypedExpression{"constant", std::to_string(value), width, false, location, {}};
        };
        const auto active = binary("!=", remaining, constant(0));
        const auto sample = guard(std::string(sample_enable_));
        const auto next = share({"conditional", "if", width, false, location,
            {trigger, constant(lifetime), {"conditional", "if", width, false, location,
                {active, {"binary", "-", width, false, location, {remaining, constant(1)}}, constant(0)}}}});
        for (std::uint64_t position = 0; position < width; ++position) {
            const auto& name = names[static_cast<std::size_t>(position)];
            TIRSignal bit{name, 1, false, "history_valid", location};
            TypedExpression value{"select", "bit", 1, false, location,
                {next, {"constant", std::to_string(width - position - 1), 32, false, location, {}}}};
            model_.next_state_equations.push_back(sampled_assignment(bit, sample, std::move(value), location));
        }

        if (boundary_pending_) {
            // The last eligible sample remains pending until a clock event
            // actually consumes it. Earlier opportunities remain pending
            // regardless of the current event or the closing predicate.
            TypedExpression no_sample{"unary", "!", 1, false, location, {sample}};
            pending_terms_.push_back(binary("&&", sample, trigger));
            pending_terms_.push_back(binary(">", remaining, constant(1)));
            pending_terms_.push_back(binary("&&", std::move(no_sample), active));
        }
        auto start_available = window.minimum == 0 ? binary("||", immediate, active) : active;
        replace_property(binary("&&", std::move(start_available), property_.antecedent.terms.back().predicate));
    }

private:
    TypedExpression disjunction(std::vector<TypedExpression> terms) const {
        if (terms.empty()) return {"literal", "1'b0", 1, false, property_.location, {}};
        while (terms.size() > 1) {
            std::vector<TypedExpression> next;
            for (std::size_t i = 0; i < terms.size(); i += 2) {
                auto left = std::move(terms[i]);
                if (i + 1 < terms.size())
                    left = binary("||", std::move(left), std::move(terms[i + 1]));
                next.push_back(std::move(left));
            }
            terms = std::move(next);
        }
        return std::move(terms.front());
    }

    void replace_property(TypedExpression match) {
        if (boundary_pending_ && !assembling_capture_lanes_ && !pending_terms_.empty())
            *boundary_pending_ = share(disjunction(std::move(pending_terms_))).value;
        const auto& location = property_.location;
        if (!sample_enable_.empty() && !assembling_capture_lanes_) {
            auto enable = guard(std::string(sample_enable_));
            match = property_.kind == "cover" ? binary("&&", std::move(enable), std::move(match))
                                               : implication(std::move(enable), std::move(match));
        }
        if (!off_edge_rejection_.empty()) {
            auto idle = negate(guard(std::string(sample_enable_)));
            auto rejection = binary("&&", std::move(idle), disjunction(std::move(off_edge_rejection_)));
            match = binary("&&", std::move(match), negate(std::move(rejection)));
        }
        property_.antecedent = {{{0, 1, 1, match, location}},
                                {2, 0, 1, {{0, 1, 0, 1, 1, std::move(match), location}}},
                                {1}};
        property_.consequent.reset();
        property_.implication.clear();
        property_.history_guard_delay = 0;
        property_.history_guard_signal.clear();
        property_.antecedent_history_guard_delay = 0;
        property_.antecedent_history_guard_signal.clear();
        property_.consequent_history_guard_delay = 0;
        property_.consequent_history_guard_signal.clear();
    }

    TypedExpression guard(const std::string& name) const {
        if (name.empty()) return {"literal", "1'b1", 1, false, property_.location, {}};
        return {"signal", name, 1, false, property_.location, {}};
    }

    TypedExpression binary(const char* op, TypedExpression left, TypedExpression right) const {
        return {"binary", op, 1, false, property_.location, {std::move(left), std::move(right)}};
    }

    TypedExpression negate(TypedExpression value) const {
        return {"unary", "!", 1, false, property_.location, {std::move(value)}};
    }

    TypedExpression implication(TypedExpression trigger, TypedExpression match) const {
        return binary("||", negate(std::move(trigger)), std::move(match));
    }

    std::string new_signal(const char* role, std::uint64_t width = 1) {
        if (generated_++ >= kMaxMonitorSignals) {
            throw MemoryBudgetExceeded("PDR monitor signal limit reached");
        }
        std::string name;
        do {
            name = "__q3a_pdr_monitor_" + std::to_string(next_name_++);
        } while (!names_.insert(name).second);
        model_.signals.emplace_back(name, width, false, role, property_.location);
        return name;
    }

    TypedExpression share(TypedExpression value) {
        const auto width = value.width;
        const auto name = new_signal("internal", width);
        model_.combinational_equations.push_back({name, width, std::move(value), property_.location});
        return {"signal", name, width, false, property_.location, {}};
    }

    TypedExpression delay(TypedExpression value, std::uint64_t cycles, bool track = false) {
        if (cycles == 0) return value;
        // A zero-filled delay line never invents a match before the first
        // source sample. Reuse the T-IR initializer for generated scalar state.
        const bool record_pending = boundary_pending_ && track;
        const auto sample = guard(std::string(sample_enable_));
        if (record_pending) pending_terms_.push_back(binary("&&", sample, value));
        lowering::TIRHistoryGuard initial{property_.clock, cycles, {}, {}};
        initial.state_chain.reserve(static_cast<std::size_t>(cycles));
        for (std::uint64_t cycle = 0; cycle < cycles; ++cycle) {
            const auto name = new_signal("history_valid");
            if (sample_enable_.empty()) {
                model_.next_state_equations.push_back({name, 1, std::move(value), property_.location});
            } else {
                model_.next_state_equations.push_back(sampled_assignment(model_.signals.back(),
                    guard(std::string(sample_enable_)), std::move(value), property_.location));
            }
            initial.state_chain.push_back(name);
            value = guard(name);
            if (record_pending) {
                if (cycle + 1 < cycles) pending_terms_.push_back(value);
                else {
                    TypedExpression inactive{"unary", "!", 1, false, property_.location, {sample}};
                    pending_terms_.push_back(binary("&&", std::move(inactive), value));
                }
            }
        }
        initial.valid_signal = initial.state_chain.back();
        model_.history_guards.push_back(std::move(initial));
        return value;
    }

    TypedExpression sampled_predicate(const TypedExpression& value) {
        if (value.kind == "event_sequence_composition") return sampled_predicate(value.operands.front());
        if (value.kind == "first_match_past") {
            const auto key = std::string(sample_enable_) + "\n" + expression_semantic_key(value);
            const auto prior = sampled_predicates_.find(key);
            if (prior != sampled_predicates_.end()) return prior->second;
            std::uint64_t cycles = 0;
            const auto end = value.value.data() + value.value.size();
            const auto parsed = std::from_chars(value.value.data(), end, cycles);
            if (parsed.ec != std::errc{} || parsed.ptr != end ||
                cycles == 0 || cycles > 128 || value.operands.size() != 1) {
                throw lowering::LoweringError(value.location, "invalid first_match sample offset");
            }
            auto history = delay(sampled_predicate(value.operands.front()), cycles);
            sampled_predicates_.emplace(key, history);
            return history;
        }
        auto result = value;
        for (auto& operand : result.operands) operand = sampled_predicate(operand);
        return result;
    }

    TypedExpression sequence_end(const lowering::TIRSequence& sequence, TypedExpression active, bool track = false) {
        for (const auto& term : sequence.terms) {
            auto predicate = sampled_predicate(term.predicate);
            active = binary("&&", delay(std::move(active), term.delay_from_previous, track), predicate);
            for (std::uint64_t repeat = 1; repeat < term.repeat_min; ++repeat) {
                active = binary("&&", delay(std::move(active), 1, track), predicate);
            }
        }
        return active;
    }

    TypedExpression occurrence_match(TypedExpression start, const TIRSequenceTerm& term,
                                     const TypedExpression& repetition, bool track) {
        const auto seen = share(sampled_predicate(repetition.operands.front()));
        const auto missed = TypedExpression{"unary", "!", 1, false, property_.location, {seen}};
        const bool retain_last_count = repetition.value == "=";
        const auto state_count = term.repeat_max + (retain_last_count ? 1 : 0);
        const auto first_state = model_.signals.size();
        std::vector<TypedExpression> counts;
        counts.reserve(static_cast<std::size_t>(state_count));
        for (std::uint64_t i = 0; i < state_count; ++i) {
            const auto name = new_signal("history_valid");
            counts.push_back(guard(name));
            model_.history_guards.push_back({property_.clock, 1, name, {name}});
        }
        auto zero = share(binary("||", counts.front(), std::move(start)));
        const auto sample = guard(std::string(sample_enable_));
        std::optional<TypedExpression> matched;
        for (std::uint64_t count = 0; count <= term.repeat_max; ++count) {
            const auto& previous = count <= 1 ? zero : counts[count - 1];
            auto entered = count == 0
                ? TypedExpression{"literal", "1'b0", 1, false, property_.location, {}}
                : binary("&&", seen, previous);
            if (count < state_count) {
                const auto& waiting = count == 0 ? zero : counts[count];
                auto current = share(binary("||", entered, binary("&&", missed, waiting)));
                if (retain_last_count) entered = current;
                auto next = sampled_assignment(model_.signals[first_state + count], sample,
                                               std::move(current), property_.location);
                if (track && boundary_pending_) {
                    auto stored = share(std::move(next.expression));
                    pending_terms_.push_back(stored);
                    next.expression = std::move(stored);
                }
                model_.next_state_equations.push_back(std::move(next));
            }
            if (count >= term.repeat_min) {
                matched = matched ? share(binary("||", std::move(*matched), std::move(entered)))
                                  : std::move(entered);
            }
        }
        return std::move(*matched);
    }

    TypedExpression matches(const lowering::TIRSequence& sequence, const TypedExpression& active,
                            std::optional<std::uint64_t> decision_offset, bool track = false) {
        if (has_counted_group(sequence) || has_runtime_history(sequence)) {
            if (decision_offset) throw std::logic_error("a sampled sequence requires attempt tracking");
            return monitor_attempts(sequence, active, false);
        }
        std::optional<TypedExpression> any_match;
        const auto paths = lowering::sequence_paths(sequence);
        const bool share_prefixes = paths.size() > 1 &&
            sequence.terms.front().predicate.kind == "event_sequence_composition";
        std::map<std::pair<std::string, std::uint64_t>, TypedExpression> shared_delays;
        std::map<std::pair<std::string, std::string>, TypedExpression> shared_matches;
        const auto advance = [&](TypedExpression start, std::uint64_t cycles) {
            if (!share_prefixes || cycles == 0) return delay(std::move(start), cycles, track);
            auto key = std::make_pair(expression_semantic_key(start), cycles);
            const auto found = shared_delays.find(key);
            if (found != shared_delays.end()) return found->second;
            auto value = delay(std::move(start), cycles, track);
            shared_delays.emplace(std::move(key), value);
            return value;
        };
        const auto require = [&](TypedExpression start, const TypedExpression& predicate) {
            if (!share_prefixes) return share(binary("&&", std::move(start), predicate));
            auto key = std::make_pair(expression_semantic_key(start), expression_semantic_key(predicate));
            const auto found = shared_matches.find(key);
            if (found != shared_matches.end()) return found->second;
            auto value = share(binary("&&", std::move(start), predicate));
            shared_matches.emplace(std::move(key), value);
            return value;
        };
        for (const auto& path : paths) {
            std::map<std::uint64_t, TypedExpression> endpoints{{0, active}};
            for (auto index = path.begin; index < path.end; ++index) {
                const auto& term = sequence.terms[index];
                std::map<std::uint64_t, TypedExpression> next;
                if (const auto* repetition = occurrence_repetition(term.predicate)) {
                    if (decision_offset) throw std::logic_error("occurrence match cannot align to a finite horizon");
                    // The monitor tracks all possible starts. Absolute ages
                    // are irrelevant once a suffix only needs their endpoints.
                    auto start = std::move(endpoints.begin()->second);
                    for (auto it = std::next(endpoints.begin()); it != endpoints.end(); ++it) {
                        start = share(binary("||", std::move(start), std::move(it->second)));
                    }
                    next.emplace(0, occurrence_match(advance(std::move(start), term.delay_from_previous),
                                                     term, *repetition, track));
                    endpoints = std::move(next);
                    continue;
                }
                for (auto& [offset, partial] : endpoints) {
                    auto match = advance(std::move(partial), term.delay_from_previous);
                    const auto predicate = sampled_predicate(term.predicate);
                    for (std::uint64_t repeat = 1; repeat <= term.repeat_max; ++repeat) {
                        match = require(std::move(match), predicate);
                        if (repeat >= term.repeat_min) {
                            const auto end = offset + term.delay_from_previous + repeat - 1;
                            auto [slot, inserted] = next.try_emplace(end, match);
                            if (!inserted) slot->second = share(binary("||", std::move(slot->second), match));
                        }
                        if (repeat < term.repeat_max) match = advance(std::move(match), 1);
                    }
                }
                endpoints = std::move(next);
            }
            for (auto& [offset, match] : endpoints) {
                // Assertions decide after the longest alternative. A cover
                // can report each hit at its actual end sample.
                if (decision_offset) match = delay(std::move(match), *decision_offset - offset);
                any_match = any_match
                    ? share(binary("||", std::move(*any_match), std::move(match)))
                    : std::move(match);
            }
        }
        if (!any_match) throw std::logic_error("PDR monitor has no sequence endpoints");
        return std::move(*any_match);
    }

    lowering::TIRModule& model_;
    lowering::TIRProperty& property_;
    std::unordered_set<std::string> names_;
    std::size_t next_name_ = 0;
    std::size_t& generated_;
    std::string_view sample_enable_;
    std::string* boundary_pending_;
    std::vector<TypedExpression> pending_terms_;
    std::vector<TypedExpression> off_edge_rejection_;
    bool assembling_capture_lanes_ = false;
    std::map<std::string, TypedExpression> sampled_predicates_;
    std::map<std::pair<std::string, std::string>, std::vector<TypedExpression>> destination_histories_;
};

} // namespace

std::uint64_t lower_sequence_monitor(TIRModule& model, TIRProperty& property,
    std::size_t& generated_signals, std::uint64_t maximum_offset, std::string_view sample_enable,
    std::string* boundary_pending, bool compact_cover_windows) {
    auto& first = property.antecedent.terms.front().predicate;
    if (first.kind == "event_capture_implication") {
        SequenceMonitor monitor(model, property, generated_signals, sample_enable, boundary_pending);
        return monitor.lower_capture_implication(std::move(first), maximum_offset);
    }
    auto& negated = property.consequent ? *property.consequent : property.antecedent;
    auto& negation = negated.terms.front().predicate;
    if (negation.kind == "event_property_if" || negation.kind == "event_property_implies" ||
        negation.kind == "event_property_until") {
        const auto trigger = property.consequent
            ? finite_offset(property.antecedent, has_occurrence_repetition(property.antecedent))
            : std::optional<std::uint64_t>(0);
        const auto shift = property.implication == "nonoverlapped" ? 1U : 0U;
        if (!trigger || *trigger + shift > maximum_offset)
            throw LoweringError(property.location, "property antecedent exceeds the Event Mask sample offset limit",
                                frontend::InputDiagnosticKind::Unsupported);
        const auto onset = *trigger + shift;
        SequenceMonitor monitor(model, property, generated_signals, sample_enable, boundary_pending);
        if (negation.kind == "event_property_until") {
            monitor.lower_until(negation);
            return onset;
        }
        return onset + (negation.kind == "event_property_if"
            ? monitor.lower_conditional_property(std::move(negation), maximum_offset - onset)
            : monitor.lower_logical_implication(std::move(negation), maximum_offset - onset));
    }
    if (negation.kind == "event_negated_strong" || negation.kind == "event_sequence_strength" ||
        negation.kind == "event_synchronous_abort" || negation.kind == "event_asynchronous_abort") {
        const auto preceding = property.consequent
            ? finite_offset(property.antecedent, has_occurrence_repetition(property.antecedent))
            : std::optional<std::uint64_t>(0);
        const auto delta = property.implication == "nonoverlapped" ? 1U : 0U;
        if (!preceding || *preceding + delta > maximum_offset)
            throw lowering::LoweringError(property.location,
                "antecedent exceeds the Event Mask sample offset limit", frontend::InputDiagnosticKind::Unsupported);
        const auto onset = *preceding + delta;
        SequenceMonitor monitor(model, property, generated_signals, sample_enable, boundary_pending);
        return onset + monitor.lower_wrapped_sequence(maximum_offset - onset);
    }
    const bool counted_antecedent = has_occurrence_repetition(property.antecedent);
    const bool counted_consequent = property.consequent && has_occurrence_repetition(*property.consequent);
    const bool counted = counted_antecedent || counted_consequent;
    const bool guarded_antecedent = has_runtime_history(property.antecedent);
    const bool guarded_consequent = property.consequent && has_runtime_history(*property.consequent);
    const bool dynamic = counted || guarded_antecedent || guarded_consequent;
    if (counted && (sample_enable.empty() ||
        (property.kind != "cover" && !property.consequent && !guarded_antecedent))) {
        throw lowering::LoweringError(property.location,
            "occurrence repetition requires an Event Mask cover or implication",
            frontend::InputDiagnosticKind::Unsupported);
    }
    const auto antecedent = finite_offset(property.antecedent, counted_antecedent || guarded_antecedent);
    const auto consequent = property.consequent
        ? finite_offset(*property.consequent, counted_consequent || guarded_consequent)
        : std::optional<std::uint64_t>(0);
    const auto delta = property.implication == "nonoverlapped" ? 1U : 0U;
    const bool valid_implication = property.consequent
        ? property.implication == "overlapped" || property.implication == "nonoverlapped"
        : property.implication.empty() || property.implication == "sequence";
    const auto window = compact_cover_windows && !dynamic ? cover_window(property) : std::nullopt;
    const auto offset_limit = window ? std::max(maximum_offset, kMaximumCompactCoverOffset) : maximum_offset;
    if (!antecedent || !consequent || !valid_implication ||
        *antecedent + *consequent + delta > offset_limit ||
        (!property.split_history_guards && !property.history_guard_signal.empty())) {
        throw lowering::LoweringError(property.location,
            "PDR requires a finite sequence goal or assumption with a final sample offset of at most " +
                std::to_string(offset_limit) + ": " + property.name,
            frontend::InputDiagnosticKind::Unsupported);
    }
    SequenceMonitor monitor(model, property, generated_signals, sample_enable, boundary_pending);
    const bool cover_with_trigger = boundary_pending && property.kind == "cover" && property.consequent;
    if (window) {
        monitor.lower_cover_window(*window);
    } else if ((counted_consequent || guarded_consequent) && property.kind != "cover") {
        monitor.lower_dynamic_consequent();
    } else if (guarded_antecedent && !property.consequent && property.kind != "cover") {
        monitor.lower_guarded_sequence();
    } else if (!dynamic && !cover_with_trigger && fixed_sequence_horizon(property.antecedent) &&
        (!property.consequent || fixed_sequence_horizon(*property.consequent))) {
        monitor.lower(*antecedent, *consequent);
    } else {
        monitor.lower_ranges(*antecedent, *consequent);
    }
    return *antecedent + *consequent + delta;
}

TypedExpression lower_event_sequence_endpoint(TIRModule& model, TypedExpression sequence,
    std::string name, std::size_t& generated_signals, std::string_view sample_enable) {
    TIRProperty monitor;
    monitor.name = std::move(name);
    monitor.kind = "cover";
    monitor.implication = "sequence";
    monitor.location = sequence.location;
    monitor.antecedent = SequenceMonitor::unpack(sequence);
    lower_sequence_monitor(model, monitor, generated_signals, 128, sample_enable);
    return std::move(monitor.antecedent.terms.front().predicate);
}

void lower_clock_handoff_monitor(TIRModule& model, TIRProperty& property,
    std::size_t& generated_signals, std::string_view source_event, std::string_view destination_event,
    std::string& boundary_pending, const std::vector<TypedExpression>& later_stages,
    const std::vector<TypedExpression>& source_stages) {
    const auto valid = [&](const TIRSequence& sequence) {
        const auto offset = finite_offset(sequence, has_occurrence_repetition(sequence) || has_runtime_history(sequence));
        return offset && *offset <= 128;
    };
    const auto too_long = [](const auto& stage) { return bounded_term_offset(stage, 1) > 128; };
    if (!valid(property.antecedent) || (property.consequent && !valid(*property.consequent)) ||
        std::any_of(later_stages.begin(), later_stages.end(), too_long) ||
        std::any_of(source_stages.begin(), source_stages.end(), too_long)) {
        throw LoweringError(property.location, "clock handoff operands require a fixed sample offset of at most 128",
                            frontend::InputDiagnosticKind::Unsupported);
    }
    SequenceMonitor monitor(model, property, generated_signals, source_event, &boundary_pending);
    monitor.lower_clock_handoff(destination_event, later_stages, source_stages);
}

} // namespace q3a::lowering
