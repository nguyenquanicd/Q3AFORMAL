#include "source_graph.hpp"

#include "../lowering/sequence_monitor.hpp"
#include "../replay/property_replay.hpp"
#include "../source_manager/platform_support.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>

namespace q3a::liveness {
namespace {

using replay::Frame;
using lowering::TIREquation;
using lowering::TypedExpression;

bool inputs_ready(const TypedExpression& expression, const std::set<std::string>& available) {
    if (expression.kind == "signal") return available.count(expression.value) != 0;
    for (const auto& operand : expression.operands) {
        if (!inputs_ready(operand, available)) return false;
    }
    return true;
}

std::vector<const TIREquation*> sorted_combinational(const lowering::TIRModule& model,
                                                    std::set<std::string> available) {
    std::vector<const TIREquation*> result;
    while (result.size() < model.combinational_equations.size()) {
        const auto before = result.size();
        for (const auto& equation : model.combinational_equations) {
            if (available.count(equation.target) == 0 && inputs_ready(equation.expression, available)) {
                result.push_back(&equation);
                available.insert(equation.target);
            }
        }
        if (before == result.size()) throw std::invalid_argument("unresolved combinational equation in liveness model");
    }
    return result;
}

using Layout = std::vector<const lowering::TIRSignal*>;

std::size_t bit_count(const Layout& layout) {
    std::size_t count = 0;
    for (const auto* signal : layout) {
        if (signal->width == 0 || signal->width > 64) throw std::invalid_argument("invalid liveness signal width");
        if (signal->width > lowering::PackedValue::max_width - count)
            throw MemoryBudgetExceeded("liveness packed layout exceeds 8192 bits");
        count += static_cast<std::size_t>(signal->width);
    }
    return count;
}

void decode(Frame& frame, const Layout& layout, const std::uint64_t* packed) {
    std::size_t offset = 0;
    for (const auto* signal : layout) {
        const auto word = offset / 64;
        const auto shift = offset % 64;
        auto value = packed[word] >> shift;
        if (signal->width > 64 - shift) value |= packed[word + 1] << (64 - shift);
        frame.at(signal->name) = lowering::PackedValue(signal->width, value);
        offset += signal->width;
    }
}

// Each field is written once into a zeroed packed state.
void deposit(std::vector<std::uint64_t>& packed, std::size_t offset, std::size_t width, std::uint64_t value) {
    const auto word = offset / 64;
    const auto shift = offset % 64;
    if (width < 64) value &= (std::uint64_t{1} << width) - 1;
    packed[word] |= value << shift;
    if (width > 64 - shift) packed[word + 1] |= value >> (64 - shift);
}

bool allowed_sample(const std::vector<const lowering::TIRProperty*>& assumptions, const Frame& frame) {
    for (const auto* property : assumptions) {
        const auto& guard = lowering::antecedent_history_guard(*property);
        if (!guard.empty() && frame.at(guard) == 0) continue;
        for (const auto& term : property->antecedent.terms) {
            if (replay::evaluate_word(term.predicate, frame) == 0) return false;
        }
    }
    return true;
}

struct SampledAbort {
    TypedExpression stop;
    std::optional<TypedExpression> reject;
};

std::optional<SampledAbort> unwrap_abort(lowering::TIRModule& model, TypedExpression& response,
                                        const char* kind, const std::string& prefix) {
    if (response.kind != kind) return std::nullopt;
    auto wrapper = std::move(response);
    const auto capture = [&](std::string name, TypedExpression predicate) {
        const auto stem = name;
        for (std::size_t suffix = 1; std::any_of(model.signals.begin(), model.signals.end(),
            [&](const auto& signal) { return signal.name == name; }); ++suffix)
            name = stem + "_" + std::to_string(suffix);
        model.signals.push_back({name, 1, false, "internal", wrapper.location});
        model.combinational_equations.push_back({name, 1, std::move(predicate), wrapper.location});
        return TypedExpression{"signal", std::move(name), 1, false, wrapper.location, {}};
    };
    SampledAbort guard{capture(prefix + "abort", std::move(wrapper.operands[0])), std::nullopt};
    if (wrapper.value == "reject")
        guard.reject = capture(prefix + "reject", std::move(wrapper.operands[1]));
    response = std::move(wrapper.operands[2]);
    return guard;
}

// Sticky failures need a fair infinite suffix just like an unanswered request.
void lower_liveness_consequent(lowering::TIRModule& model, lowering::TIRProperty& target,
                                const std::optional<SampledAbort>& outer,
                                std::optional<SampledAbort> inner) {
    auto& consequent = target.consequent->terms.front().predicate;
    const auto is_windowed = [](const TypedExpression& predicate) {
        return predicate.kind == "liveness_always" || predicate.kind == "liveness_bounded_eventual";
    };
    const bool composed = consequent.kind == "liveness_shift";
    if (!composed && !is_windowed(consequent) && consequent.kind != "liveness_until" && !outer) return;
    const auto location = consequent.location;
    const auto op = [&](const char* symbol, TypedExpression a, TypedExpression b) {
        return TypedExpression{"binary", symbol, 1, false, location, {std::move(a), std::move(b)}};
    };
    const auto negate = [&](TypedExpression value) {
        return TypedExpression{"unary", "!", 1, false, location, {std::move(value)}};
    };
    std::set<std::string> used;
    for (const auto& signal : model.signals) used.insert(signal.name);
    for (const auto& parameter : model.parameters) used.insert(parameter.name);
    const auto fresh = [&](const std::string& stem) {
        auto name = stem;
        for (std::size_t suffix = 1; !used.insert(name).second; ++suffix)
            name = stem + "_" + std::to_string(suffix);
        return name;
    };
    const auto add_state = [&](const std::string& stem, std::size_t width = 1) {
        auto name = fresh(stem);
        if (width == 1) {
            model.signals.push_back({name, width, false, "history_valid", location});
            model.history_guards.push_back({target.clock, 1, name, {name}});
        } else {
            model.signals.push_back({name, width, false, "state", location});
            model.initial_values.emplace_back(name, lowering::PackedValue(width, 0), location);
        }
        return TypedExpression{"signal", std::move(name), width, false, location, {}};
    };
    const auto combined_stop = [&]() -> std::optional<TypedExpression> {
        if (outer && inner) return op("||", outer->stop, inner->stop);
        if (outer) return outer->stop;
        if (inner) return inner->stop;
        return std::nullopt;
    };
    auto stop = combined_stop();
    const auto before_consequent = [&](TypedExpression expression) {
        return outer ? op("&&", negate(outer->stop), std::move(expression)) : std::move(expression);
    };
    const auto enabled = [&](TypedExpression expression) {
        return stop ? op("&&", negate(*stop), std::move(expression)) : std::move(expression);
    };
    const auto discharged = [&](TypedExpression expression) {
        return stop ? op("||", std::move(expression), *stop) : std::move(expression);
    };
    std::optional<TypedExpression> prefix_failure;
    const auto record_failure = [&](TypedExpression failed) {
        if (prefix_failure) failed = op("||", std::move(failed), *prefix_failure);
        if (outer && outer->reject)
            failed = op("||", std::move(failed), *outer->reject);
        const auto violated = add_state("__q3a_until_violated");
        auto violation = op("||", violated, std::move(failed));
        model.next_state_equations.push_back({violated.value, 1, violation, location});
        return violation;
    };
    const auto rebuild = [&] {
        lowering::build_sva_sequence_automaton(target.antecedent);
        lowering::build_sva_sequence_automaton(*target.consequent);
    };
    auto& trigger = target.antecedent.terms.front().predicate;
    if (!composed && !is_windowed(consequent) && consequent.kind != "liveness_until") {
        trigger = enabled(std::move(trigger));
        consequent = discharged(std::move(consequent));
        if (outer->reject) {
            auto violation = record_failure({"literal", "1'b0", 1, false, location, {}});
            trigger = op("||", std::move(trigger), violation);
            consequent = op("&&", std::move(consequent), negate(std::move(violation)));
        }
        rebuild();
        return;
    }
    const auto* leaf = &consequent;
    bool has_local_reject = inner && inner->reject;
    while (leaf->kind == "liveness_shift" || leaf->kind == "liveness_sampled_abort") {
        has_local_reject |= leaf->kind == "liveness_sampled_abort" && leaf->value == "reject";
        leaf = &leaf->operands.back();
    }
    if (is_windowed(*leaf) && !has_local_reject) {
        const auto& done = leaf->operands[0];
        if ((done.kind == "literal" || done.kind == "constant") && replay::evaluate_word(done, {}) != 0) {
            // A constant true predicate satisfies the window on a fair
            // infinite run. Only an outer rejection can still fail it.
            TypedExpression no_failure{"literal", "1'b0", 1, false, location, {}};
            trigger = outer && outer->reject ? record_failure(no_failure) : no_failure;
            consequent = std::move(no_failure);
            target.implication = "overlapped-eventual";
            rebuild();
            return;
        }
    }
    auto start = trigger;
    if (target.implication == "nonoverlapped-eventual") {
        auto delayed = add_state("__q3a_until_start");
        model.next_state_equations.push_back({delayed.value, 1, before_consequent(std::move(start)), location});
        start = std::move(delayed);
        target.implication = "overlapped-eventual";
    }
    const auto record_inner_reject = [&](TypedExpression failure, TypedExpression pending) {
        if (!inner || !inner->reject) return failure;
        auto rejected = before_consequent(op("&&", std::move(pending), *inner->reject));
        return op("||", std::move(failure), std::move(rejected));
    };
    std::size_t prefix_age = 0;
    while (consequent.kind == "liveness_shift") {
        auto shift = std::move(consequent);
        const auto ticks = std::stoull(shift.operands[0].value);
        for (std::size_t age = 0; age < ticks; ++age) {
            if (inner && inner->reject) {
                auto rejected = before_consequent(op("&&", start, *inner->reject));
                prefix_failure = prefix_failure ? op("||", std::move(*prefix_failure), std::move(rejected))
                    : std::move(rejected);
            }
            auto next = add_state("__q3a_liveness_shift_" + std::to_string(++prefix_age));
            model.next_state_equations.push_back({next.value, 1, enabled(std::move(start)), shift.location});
            start = std::move(next);
        }
        consequent = std::move(shift.operands[1]);
        if (auto nested = unwrap_abort(model, consequent, "liveness_sampled_abort", "__q3a_liveness_shift_")) {
            if (inner) {
                if (nested->reject) {
                    auto reject = op("&&", negate(inner->stop), std::move(*nested->reject));
                    inner->reject = inner->reject ? op("||", std::move(*inner->reject), std::move(reject))
                        : std::move(reject);
                }
                inner->stop = op("||", std::move(inner->stop), std::move(nested->stop));
            } else {
                inner = std::move(nested);
            }
            stop = combined_stop();
        }
    }
    if (is_windowed(consequent)) {
        const bool always = consequent.kind == "liveness_always";
        const auto minimum = std::stoull(consequent.operands[1].value);
        const bool finite = consequent.operands.size() == 3;
        const auto& done = consequent.operands[0];
        auto mature = std::move(start);
        std::optional<TypedExpression> young;
        for (std::size_t age = 0; age < minimum; ++age) {
            if (inner && inner->reject)
                young = young ? op("||", std::move(*young), mature) : mature;
            auto next = add_state("__q3a_liveness_window_" + std::to_string(age + 1));
            model.next_state_equations.push_back({next.value, 1, enabled(std::move(mature)), location});
            mature = std::move(next);
        }
        auto due = mature;
        auto active = mature;
        const auto window = finite ? std::stoull(consequent.operands[2].value) - minimum : 0;
        if (!finite) {
            const auto holding = add_state("__q3a_liveness_always_active");
            active = op("||", mature, holding);
            model.next_state_equations.push_back({holding.value, 1, enabled(active), location});
        } else if (window != 0) {
            // Eligible attempts see the same predicate. Always needs the
            // youngest age (any active attempt), whereas eventually needs
            // the oldest age (the first deadline among unfinished attempts).
            std::size_t width = 1;
            for (auto rest = window; rest > 1; rest >>= 1) ++width;
            const auto count = add_state(always ? "__q3a_liveness_always_age" : "__q3a_liveness_response_age", width);
            const auto literal = [&](std::uint64_t value) {
                return TypedExpression{"constant", std::to_string(value), width, false, location, {}};
            };
            due = op("==", count, literal(window));
            const auto waiting = op("!=", count, literal(0));
            active = op("||", mature, waiting);
            const auto increment = TypedExpression{"binary", "+", width, false, location, {count, literal(1)}};
            const auto select = [&](TypedExpression condition, TypedExpression yes, TypedExpression no) {
                return TypedExpression{"conditional", "?:", width, false, location,
                    {std::move(condition), std::move(yes), std::move(no)}};
            };
            if (always) {
                auto retain = enabled(op("&&", waiting, negate(due)));
                auto next = select(enabled(mature), literal(1), select(std::move(retain), increment, literal(0)));
                model.next_state_equations.push_back({count.value, width, std::move(next), location});
            } else {
                const auto advance = enabled(op("&&", active, negate(done)));
                auto next = select(advance, select(due, count, increment), literal(0));
                model.next_state_equations.push_back({count.value, width, std::move(next), location});
            }
        }
        auto miss = enabled(op("&&", always ? active : std::move(due), negate(done)));
        auto missed = fresh(always ? "__q3a_liveness_always_miss" : "__q3a_liveness_deadline_miss");
        model.signals.push_back({missed, 1, false, "internal", location});
        model.combinational_equations.push_back({missed, 1, std::move(miss), location});

        if (young) active = op("||", std::move(active), std::move(*young));
        trigger = record_failure(record_inner_reject({"signal", std::move(missed), 1, false, location, {}},
                                                      std::move(active)));
        consequent = {"literal", "1'b0", 1, false, location, {}};
        rebuild();
        return;
    }
    auto eligible = start;
    std::optional<TypedExpression> too_early;
    if (consequent.operands.size() == 3) {
        const auto delay = std::stoull(consequent.operands[2].value);
        for (std::size_t age = 0; age < delay; ++age) {
            // Requests younger than the minimum must still satisfy hold even
            // if the same response can close an older request on this sample.
            too_early = too_early ? op("||", std::move(*too_early), eligible) : eligible;
            auto next = add_state("__q3a_until_age_" + std::to_string(age + 1));
            model.next_state_equations.push_back({next.value, 1, enabled(std::move(eligible)), location});
            eligible = std::move(next);
        }
    }
    const auto waiting = add_state("__q3a_until_waiting");
    const auto& hold = consequent.operands[0];
    const auto& done = consequent.operands[1];
    const auto active = op("||", eligible, waiting);
    auto failed = negate(hold);
    if (consequent.value == "s_until" || consequent.value == "until")
        failed = op("&&", std::move(failed), negate(done));
    auto active_failed = op("&&", active, std::move(failed));
    if (too_early)
        active_failed = op("||", std::move(active_failed), op("&&", *too_early, negate(hold)));
    model.next_state_equations.push_back({waiting.value, 1,
        enabled(op("&&", active, op("&&", hold, negate(done)))), location});
    active_failed = enabled(std::move(active_failed));
    if (inner && inner->reject) {
        // The guard cannot reject unstarted consequents or ones that
        // completed on an earlier sample. The outer guard wins ties.
        auto outstanding = too_early ? op("||", active, std::move(*too_early)) : active;
        active_failed = record_inner_reject(std::move(active_failed), std::move(outstanding));
    }
    const auto violation = record_failure(std::move(active_failed));
    // Weak until can remain active forever if hold never fails. Arm the
    // lasso obligation only for a latched violation in that case.
    const bool weak = consequent.value == "until" || consequent.value == "until_with";
    trigger = weak ? violation : op("||", enabled(std::move(eligible)), violation);
    auto response = op("&&", discharged(done), negate(violation));
    consequent = std::move(response);
    rebuild();
}

} // namespace

void prepare_source_model(lowering::TIRModule& model, const Query& query) {
    if (query.property.empty()) return;
    const auto selected = std::find_if(model.properties.begin(), model.properties.end(),
        [&](const auto& property) {
            return property.name == query.property && property.kind == "assert" &&
                lowering::is_eventual_response(property);
        });
    if (selected == model.properties.end()) return;

    auto& response = selected->consequent->terms.front().predicate;
    const auto outer = unwrap_abort(model, response, "liveness_sampled_abort", "__q3a_liveness_");
    const auto inner = unwrap_abort(model, response, "liveness_consequent_abort", "__q3a_liveness_consequent_");

    if (selected->antecedent.terms.size() != 1 || !lowering::is_same_sample_sequence(selected->antecedent)) {
        // Each endpoint triggers an obligation. A sequence-cover monitor
        // provides the pulse while retaining all live alternatives.
        lowering::TIRProperty trigger;
        trigger.name = selected->name;
        trigger.kind = "cover";
        trigger.clock = selected->clock;
        trigger.location = selected->location;
        trigger.implication = "sequence";
        trigger.antecedent = std::move(selected->antecedent);
        std::size_t generated = 0;
        const auto first_equation = model.next_state_equations.size();
        lowering::lower_sequence_monitor(model, trigger, generated, 128);
        if (outer) {
            // Clear active antecedent and delay paths before any can cross the abort.
            for (std::size_t i = first_equation; i < model.next_state_equations.size(); ++i) {
                auto& equation = model.next_state_equations[i];
                auto value = std::move(equation.expression);
                equation.expression = {"conditional", "?:", value.width, value.is_signed, equation.location,
                    {outer->stop, {"constant", "0", value.width, value.is_signed, equation.location, {}}, std::move(value)}};
            }
        }
        selected->antecedent = std::move(trigger.antecedent);
    }
    lower_liveness_consequent(model, *selected, outer, inner);
}

ResolvedQuery resolve_query(const lowering::TIRModule& model, const Query& query) {
    if (model.clocks.size() > 1 || query.justice.size() > 64)
        throw std::invalid_argument("invalid clock profile or too many liveness justice signals");
    const auto require_predicate = [&](const std::string& name) {
        for (const auto& signal : model.signals) {
            if (signal.name == name && signal.width == 1)
                return TypedExpression{"signal", name, 1, false, signal.location, {}};
        }
        throw std::invalid_argument("liveness predicate must name a one-bit model signal: " + name);
    };
    std::set<std::string> distinct;
    for (const auto& name : query.justice) {
        require_predicate(name);
        if (!distinct.insert(name).second) throw std::invalid_argument("liveness justice signal is repeated");
    }
    for (const auto& property : model.properties) {
        if (property.kind == "assume" &&
            (property.consequent || property.disable_iff ||
             (!property.implication.empty() && property.implication != "sequence") ||
             !lowering::is_same_sample_sequence(property.antecedent))) {
            throw std::invalid_argument("liveness requires same-sample scalar assumptions: " + property.name);
        }
    }
    if (query.property.empty())
        return {require_predicate(query.request), require_predicate(query.response), false, query.justice};
    if (!query.request.empty() || !query.response.empty())
        throw std::invalid_argument("named liveness assertions and direct predicates are mutually exclusive");
    const auto property = std::find_if(model.properties.begin(), model.properties.end(),
        [&](const auto& candidate) { return candidate.name == query.property; });
    if (property == model.properties.end() || property->kind != "assert" || property->disable_iff ||
        !lowering::is_eventual_response(*property) || !property->consequent ||
        property->antecedent.terms.size() != 1 || property->consequent->terms.size() != 1) {
        throw std::invalid_argument("expected a supported liveness assertion: " + query.property);
    }
    return {property->antecedent.terms.front().predicate, property->consequent->terms.front().predicate,
        property->implication == "nonoverlapped-eventual", query.justice};
}

SourceGraph build_source_graph(const lowering::TIRModule& model, const Query& query, const MemoryBudget& budget,
                               std::size_t maximum_candidates) {
    if (model.clocks.size() > 1 || query.maximum_vertices == 0 || query.maximum_edges == 0 ||
        query.maximum_vertices > kMaximumVertices || query.maximum_edges > kMaximumEdges || query.justice.size() > 64) {
        throw std::invalid_argument("invalid clock profile or liveness limits");
    }
    std::map<std::string, const TIREquation*> next;
    std::set<std::string> driven;
    for (const auto& equation : model.combinational_equations) driven.insert(equation.target);
    for (const auto& equation : model.next_state_equations) next.emplace(equation.target, &equation);
    SourceGraph result;
    Frame frame;
    std::set<std::string> available;
    for (const auto& signal : model.signals) {
        frame.emplace(signal.name, 0);
        if (next.count(signal.name) != 0) {
            result.state_layout.push_back(&signal);
        } else if (driven.count(signal.name) == 0) {
            result.input_layout.push_back(&signal);
        } else {
            continue;
        }
        available.insert(signal.name);
    }

    const auto resolved = resolve_query(model, query);
    result.graph.required_justice = query.justice.size() == 64 ? std::numeric_limits<std::uint64_t>::max() :
        (std::uint64_t{1} << query.justice.size()) - 1;

    std::vector<const lowering::TIRProperty*> assumptions;
    for (const auto& property : model.properties) {
        if (property.kind == "assume") assumptions.push_back(&property);
    }
    result.combinational = sorted_combinational(model, std::move(available));
    const auto state_bits = bit_count(result.state_layout);
    result.state_words = std::max<std::size_t>(1, (state_bits + 63) / 64);
    const auto input_bits = bit_count(result.input_layout);
    if (input_bits >= std::numeric_limits<std::size_t>::digits ||
        (std::size_t{1} << input_bits) > kMaximumVertices)
        throw MemoryBudgetExceeded("liveness input sample enumeration exceeds its limit");
    const auto input_count = std::uint64_t{1} << input_bits;

    std::vector<const TIREquation*> ordered_next;
    std::map<std::string, lowering::PackedValue> initial_values;
    for (const auto& guard : model.history_guards) {
        for (const auto& name : guard.state_chain) initial_values.try_emplace(name, 0);
    }
    for (const auto& initial : model.initial_values) {
        const auto [entry, inserted] = initial_values.emplace(initial.signal, initial.value);
        if (!inserted && entry->second != initial.value) return result;
    }
    std::vector<std::uint64_t> fixed_state(result.state_words, 0);
    std::vector<std::size_t> free_positions;
    std::size_t offset = 0;
    for (const auto* signal : result.state_layout) {
        ordered_next.push_back(next.at(signal->name));
        const auto initial = initial_values.find(signal->name);
        if (initial != initial_values.end()) {
            if (!initial->second.fits(signal->width))
                throw std::invalid_argument("liveness initial value exceeds the state width");
            deposit(fixed_state, offset, signal->width, initial->second.to_uint64());
            initial_values.erase(initial);
        } else {
            for (std::size_t bit = 0; bit < signal->width; ++bit) free_positions.push_back(offset + bit);
        }
        offset += static_cast<std::size_t>(signal->width);
    }
    const auto free_bits = free_positions.size();
    if (free_bits >= std::numeric_limits<std::size_t>::digits ||
        (std::size_t{1} << free_bits) > maximum_candidates / input_count)
        throw MemoryBudgetExceeded("liveness initial sample enumeration exceeds its limit");
    const auto seed_count = std::size_t{1} << free_bits;

    using Destination = std::pair<std::size_t, bool>;
    struct Group { Vertex first; Vertex end; };
    std::vector<std::array<std::optional<Group>, 2>> expanded;
    const auto& stride = result.state_words;
    auto& words = result.packed_states;
    const auto less_state = [&](std::size_t left, std::size_t right) {
        const auto first = words.begin() + left * stride;
        const auto second = words.begin() + right * stride;
        return std::lexicographical_compare(first, first + stride, second, second + stride);
    };
    std::set<std::size_t, decltype(less_state)> known(less_state);
    const auto intern = [&](const std::vector<std::uint64_t>& state) {
        const auto size = words.size();
        const auto index = size / stride;
        if (words.capacity() - size < stride)
            budget.check((2 * size + stride) * sizeof(std::uint64_t));
        words.insert(words.end(), state.begin(), state.end());
        const auto [entry, inserted] = known.insert(index);
        if (inserted) expanded.emplace_back();
        else words.resize(size);
        return *entry;
    };

    std::vector<Destination> successors;
    std::vector<std::uint64_t> following(stride);
    std::size_t candidates = 0;
    const auto make_group = [&](std::size_t state, bool waiting, bool seed) {
        const auto first = result.samples.size();
        decode(frame, result.state_layout, words.data() + state * stride);
        for (std::uint64_t input = 0; input < input_count; ++input) {
            // An overconstrained or very wide input space can be expensive
            // even when it produces few reachable samples.
            if (++candidates > maximum_candidates)
                throw MemoryBudgetExceeded("liveness candidate sample enumeration exceeds its limit");
            if (candidates % 256 == 1) budget.check();
            decode(frame, result.input_layout, &input);
            for (const auto* equation : result.combinational) {
                frame.at(equation->target) = replay::evaluate_word(equation->expression, frame);
            }
            if (!allowed_sample(assumptions, frame)) continue;
            if (seed && std::any_of(initial_values.begin(), initial_values.end(), [&](const auto& constraint) {
                    return frame.at(constraint.first) != constraint.second;
                })) continue;
            if (result.samples.size() == query.maximum_vertices)
                throw MemoryBudgetExceeded("reachable liveness graph exceeds the vertex limit");

            std::fill(following.begin(), following.end(), 0);
            std::size_t shift = 0;
            for (const auto* equation : ordered_next) {
                deposit(following, shift, equation->target_width, replay::evaluate_word(equation->expression, frame));
                shift += static_cast<std::size_t>(equation->target_width);
            }
            std::uint64_t justice = 0;
            for (std::size_t bit = 0; bit < query.justice.size(); ++bit) {
                justice |= frame.at(query.justice[bit]).to_uint64() << bit;
            }
            const bool requested = replay::evaluate_word(resolved.request, frame) != 0;
            const bool granted = replay::evaluate_word(resolved.response, frame) != 0;
            const bool pending = waiting && !granted;
            const bool wait = pending || (requested && (resolved.nonoverlapped || !granted));
            result.graph.states.push_back({pending, justice, {}});
            result.samples.push_back({state, input, waiting, requested, granted});
            successors.emplace_back(intern(following), wait);
        }
        return Group{first, result.samples.size()};
    };
    const auto expand = [&](Destination destination) {
        const auto [state, waiting] = destination;
        if (const auto existing = expanded[state][waiting]) return *existing;
        const auto group = make_group(state, waiting, false);
        expanded[state][waiting] = group;
        return group;
    };

    // Only frame zero is restricted by startup reset equalities. A later
    // visit to the same state must allow all inputs permitted by assumptions.
    auto seed_state = fixed_state;
    for (std::size_t free = 0; free < seed_count; ++free) {
        if (free % 256 == 0) budget.check();
        seed_state = fixed_state;
        for (std::size_t bit = 0; bit < free_bits; ++bit) {
            if ((free & (std::size_t{1} << bit)) != 0) deposit(seed_state, free_positions[bit], 1, 1);
        }
        const auto state = intern(seed_state);
        const auto group = initial_values.empty() ? expand({state, false}) : make_group(state, false, true);
        for (auto vertex = group.first; vertex < group.end; ++vertex) result.graph.initial.push_back(vertex);
    }

    std::size_t edges = 0;
    for (Vertex vertex = 0; vertex < successors.size(); ++vertex) {
        if (vertex % 256 == 0) budget.check();
        const auto group = expand(successors[vertex]);
        const auto span = group.end - group.first;
        if (span > query.maximum_edges - edges) throw MemoryBudgetExceeded("liveness graph exceeds the edge limit");
        edges += span;
        auto& adjacent = result.graph.states[vertex].successors;
        adjacent.reserve(span);
        for (auto target = group.first; target < group.end; ++target) adjacent.push_back(target);
    }
    // The search also allocates reverse adjacency and vertex bookkeeping.
    budget.check(edges * 2 * sizeof(Vertex) + result.samples.size() * 6 * sizeof(Vertex));
    return result;
}

lowering::PackedValue SourceGraph::packed_state(std::size_t index) const {
    return lowering::PackedValue::from_limbs(state_words * 64, [&](std::size_t word) {
        return packed_states.at(index * state_words + word);
    });
}

void reconstruct_sample(const SourceGraph& source, Vertex vertex, replay::Frame& frame) {
    const auto& sample = source.samples.at(vertex);
    decode(frame, source.state_layout, source.packed_states.data() + sample.state_index * source.state_words);
    decode(frame, source.input_layout, &sample.packed_input);
    for (const auto* equation : source.combinational) {
        frame.at(equation->target) = replay::evaluate_word(equation->expression, frame);
    }
}

} // namespace q3a::liveness
