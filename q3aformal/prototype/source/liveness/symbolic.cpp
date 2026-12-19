#include "symbolic.hpp"

#include "../sat/transition_encoder.hpp"
#include "../source_manager/platform_support.hpp"

#include <algorithm>
#include <bitset>
#include <chrono>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

namespace q3a::liveness {
namespace {

using lowering::TypedExpression;
using lowering::TIRModule;

class PhaseTimer {
public:
    explicit PhaseTimer(std::uint64_t& total) : total_(total), start_(Clock::now()) {}
    ~PhaseTimer() {
        total_ += std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start_).count();
    }

private:
    using Clock = std::chrono::steady_clock;
    std::uint64_t& total_;
    Clock::time_point start_;
};

struct Reduction {
    TIRModule model;
    std::string target;
    std::string save_now;
    std::string outstanding;
    std::string saved;
};

Reduction reduce(const TIRModule& source, const ResolvedQuery& query, bool unsafe_loop) {
    const auto& location = query.request.location;
    Reduction result{source, {}, {}, {}, {}};
    auto& model = result.model;
    model.properties.clear();

    std::set<std::string> names;
    std::set<std::string_view> signed_signals;
    for (const auto& signal : source.signals) {
        names.insert(signal.name);
        if (signal.is_signed) signed_signals.insert(signal.name);
    }
    for (const auto& parameter : model.parameters) names.insert(parameter.name);
    for (const auto& property : source.properties) names.insert(property.name);
    const auto fresh = [&](const std::string& suffix) {
        auto base = "__q3a_liveness_" + suffix;
        auto name = base;
        for (std::size_t index = 1; !names.insert(name).second; ++index)
            name = base + "_" + std::to_string(index);
        return name;
    };
    const auto signal = [&](const std::string& name, unsigned width = 1) {
        return TypedExpression{"signal", name, width, signed_signals.count(name) != 0, location, {}};
    };
    const auto literal = [&](bool value) {
        return TypedExpression{"literal", value ? "1'b1" : "1'b0", 1, false, location, {}};
    };
    const auto negate = [&](TypedExpression value) {
        return TypedExpression{"unary", "!", 1, false, location, {std::move(value)}};
    };
    const auto combine = [&](const char* operation, TypedExpression left, TypedExpression right) {
        return TypedExpression{"binary", operation, 1, false, location, {std::move(left), std::move(right)}};
    };
    const auto state = [&](const std::string& name, unsigned width = 1, bool initially_set = false) {
        model.signals.push_back({name, width, false, "state", location});
        model.initial_values.emplace_back(name, lowering::PackedValue(width, initially_set), location);
    };
    const auto update = [&](const std::string& name, TypedExpression value) {
        model.next_state_equations.push_back({name, value.width, std::move(value), location});
    };
    const auto wire = [&](const std::string& suffix, TypedExpression value) {
        const auto name = fresh(suffix);
        model.signals.push_back({name, 1, false, "internal", location});
        model.combinational_equations.push_back({name, 1, std::move(value), location});
        return name;
    };

    result.outstanding = fresh("outstanding");
    state(result.outstanding);
    const auto waiting = signal(result.outstanding);
    auto pending = combine("&&", waiting, negate(query.response));
    auto request_wait = query.nonoverlapped ? query.request : combine("&&", query.request, negate(query.response));
    update(result.outstanding, combine("||", pending, std::move(request_wait)));

    const auto choose = fresh("choose");
    model.signals.push_back({choose, 1, false, "input", location});
    const auto saved = result.saved = fresh("saved");
    state(saved);
    // Totalize the transition system without admitting a fair loop through
    // a rejected sample. A failed source assumption permanently disarms it.
    const auto alive = fresh("alive");
    state(alive, 1, true);
    auto legal = signal(alive);
    for (const auto& assumption : source.properties) {
        if (assumption.kind != "assume") continue;
        auto condition = literal(true);
        for (const auto& term : assumption.antecedent.terms)
            condition = combine("&&", std::move(condition), term.predicate);
        const auto& history = lowering::antecedent_history_guard(assumption);
        if (!history.empty()) condition = combine("||", negate(signal(history)), std::move(condition));
        legal = combine("&&", std::move(legal), std::move(condition));
    }
    const auto admissible = wire("admissible", std::move(legal));
    update(alive, signal(admissible));
    const auto eligible = unsafe_loop ? combine("&&", signal(admissible), pending) : signal(admissible);
    result.save_now = wire("save_now", combine("&&", combine("&&", signal(choose), negate(signal(saved))), eligible));
    const auto keep = wire("keep", combine("&&", signal(saved), eligible));
    const auto record = wire("record", combine("||", signal(result.save_now), signal(keep)));
    update(saved, signal(record));

    // State closure includes all design registers and the outstanding bit.
    // Inputs are replayed from the loop start when the period repeats.
    auto closes = signal(saved);
    for (std::size_t i = 0; i <= source.next_state_equations.size(); ++i) {
        const auto name = model.next_state_equations[i].target;
        const auto width = model.next_state_equations[i].target_width;
        const auto shadow = fresh("state_" + std::to_string(i));
        state(shadow, width);
        update(shadow, {"conditional", "?:", width, false, location,
            {signal(result.save_now), signal(name, width), signal(shadow, width)}});
        closes = combine("&&", std::move(closes), combine("==", signal(shadow, width), signal(name, width)));
    }
    for (std::size_t i = 0; i < query.justice.size(); ++i) {
        const auto seen = fresh("justice_" + std::to_string(i));
        state(seen);
        update(seen, combine("||", combine("&&", signal(keep), signal(seen)),
            combine("&&", signal(record), signal(query.justice[i]))));
        closes = combine("&&", std::move(closes), signal(seen));
    }

    result.target = fresh(unsafe_loop ? "no_pending_loop" : "no_fair_loop");
    lowering::TIRProperty property{};
    property.name = result.target;
    property.kind = "assert";
    if (model.clocks.empty()) model.clocks.push_back(choose);
    property.clock = model.clocks.front();
    property.implication = "sequence";
    property.location = location;
    property.antecedent.terms.push_back({0, 1, 1, negate(std::move(closes)), location});
    lowering::build_sva_sequence_automaton(property.antecedent);
    model.properties.push_back(std::move(property));
    return result;
}

// Sampled correlations are hints only. The complete canonical reduction
// must prove initiation, consecution, and safety before they can be used.
constexpr std::size_t kGraphProbeStateBits = 256;
using ProbeBits = std::bitset<kGraphProbeStateBits>;

pdr::Invariant graph_invariant(const TIRModule& source, const SourceGraph& graph,
                              const Reduction& reduction, const MemoryBudget& memory) {
    std::map<std::string_view, std::pair<std::size_t, bool>> offsets;
    std::size_t offset = 0;
    for (const auto* signal : graph.state_layout) {
        offsets.emplace(signal->name, std::make_pair(offset, signal->role == "history_valid"));
        offset += signal->width;
    }
    std::vector<std::size_t> positions;
    std::vector<std::size_t> gates;
    ProbeBits monitor;
    for (const auto& equation : source.next_state_equations) {
        const auto [field, history] = offsets.at(equation.target);
        if (history && equation.target_width == 1) {
            gates.push_back(positions.size());
            monitor.set(positions.size());
        }
        for (std::size_t bit = 0; bit < equation.target_width; ++bit) positions.push_back(field + bit);
    }
    ProbeBits all;
    all.set();
    ProbeBits any;
    std::vector<ProbeBits> high(gates.size(), all), low(gates.size());
    std::vector<bool> observed(graph.packed_states.size() / graph.state_words);
    for (std::size_t i = 0; i < graph.samples.size(); ++i) {
        if (i % 64 == 0) memory.check();
        const auto state = graph.samples[i].state_index;
        if (observed[state]) continue;
        observed[state] = true;
        const auto packed = graph.packed_state(state);
        ProbeBits bits;
        for (std::size_t bit = 0; bit < positions.size(); ++bit)
            bits.set(bit, packed.bit(positions[bit]));
        all &= bits;
        any |= bits;
        for (std::size_t gate = 0; gate < gates.size(); ++gate) {
            if (!bits.test(gates[gate])) continue;
            high[gate] &= bits;
            low[gate] |= bits;
        }
    }
    pdr::Invariant result;
    for (std::size_t bit = 0; bit < positions.size(); ++bit) {
        if (all[bit] == any[bit]) {
            const auto positive = static_cast<sat::Literal>(bit + 1);
            result.insert({all[bit] ? positive : -positive});
        }
    }
    for (std::size_t gate = 0; gate < gates.size(); ++gate) {
        const auto g = gates[gate];
        if (all[g] == any[g]) continue;
        const auto absent = -static_cast<sat::Literal>(g + 1);
        for (std::size_t bit = 0; bit < positions.size(); ++bit) {
            if (monitor[bit] || all[bit] == any[bit] || high[gate][bit] != low[gate][bit]) continue;
            const auto position = static_cast<sat::Literal>(bit + 1);
            const auto value = high[gate][bit] ? position : -position;
            result.insert(bit < g ? std::vector{value, absent} : std::vector{absent, value});
        }
    }
    offset = 1;
    for (const auto& equation : reduction.model.next_state_equations) {
        if (equation.target == reduction.outstanding || equation.target == reduction.saved)
            result.insert({-static_cast<sat::Literal>(offset)});
        offset += equation.target_width;
    }
    return result;
}

std::optional<SymbolicResult> probe_long_monitor(const TIRModule& source, const Query& query,
    const ResolvedQuery& resolved, const std::filesystem::path& evidence, const MemoryBudget& memory,
    SymbolicSearchMetrics& metrics) {
    if (resolved.response.kind != "literal" || replay::evaluate_word(resolved.response, {}) != 0)
        return std::nullopt;
    std::size_t state_bits = 0;
    for (const auto& equation : source.next_state_equations) state_bits += equation.target_width;
    if (state_bits < 48 || state_bits > kGraphProbeStateBits) return std::nullopt;
    auto bounded = query;
    bounded.maximum_vertices = std::min<std::size_t>(bounded.maximum_vertices, 2048);
    bounded.maximum_edges = std::min<std::size_t>(bounded.maximum_edges, 16384);
    SourceGraph graph;
    Result outcome;
    {
        PhaseTimer time(metrics.graph_probe_us);
        graph = build_source_graph(source, bounded, memory, 32768);
        metrics.graph_probe_vertices = graph.samples.size();
        outcome = search(graph.graph);
    }
    if (!outcome.lasso || outcome.lasso->path.size() > kMaximumSymbolicLassoFrames) return std::nullopt;
    const bool violates = outcome.status == Status::Violation;
    if (!violates && (outcome.status != Status::NoViolation ||
        std::any_of(graph.samples.begin(), graph.samples.end(), [](const auto& sample) { return sample.request; })))
        return std::nullopt;
    SymbolicLasso lasso{{}, outcome.lasso->loop_start};
    {
        PhaseTimer time(metrics.replay_us);
        lasso.frames.reserve(outcome.lasso->path.size());
        for (const auto vertex : outcome.lasso->path) {
            memory.check();
            auto& frame = lasso.frames.emplace_back();
            for (const auto& signal : source.signals) frame.emplace(signal.name, 0);
            reconstruct_sample(graph, vertex, frame);
        }
        validate_symbolic_lasso(source, resolved, replay::FrameView(lasso.frames), lasso.loop_start, violates, memory);
    }
    if (violates) return SymbolicResult{SymbolicStatus::Violation, std::move(lasso), std::nullopt};
    auto reduction = [&] {
        PhaseTimer time(metrics.reduction_us);
        return reduce(source, resolved, true);
    }();
    PhaseTimer time(metrics.certificate_us);
    const auto invariant = graph_invariant(source, graph, reduction, memory);
    metrics.graph_invariant_clauses = invariant.size();
    auto cert = pdr::certify(reduction.model, reduction.target, invariant, evidence, memory, {}, nullptr, {}, true);
    if (cert) return SymbolicResult{SymbolicStatus::NoViolation, std::move(lasso), std::move(cert)};
    return std::nullopt;
}

std::optional<SymbolicLasso> find_witness(const TIRModule& source, const ResolvedQuery& query,
    const Reduction& reduction, std::size_t depth, bool unsafe_loop, const MemoryBudget& memory,
    SymbolicSearchMetrics& metrics, const sat::Limits& limits = {}) {
    sat::Solver solver([&](std::uint64_t bytes) { memory.check(bytes); });
    sat::TransitionCnfEncoder encoder(solver, reduction.model);
    const auto goal = [&] {
        PhaseTimer time(metrics.bounded_encoding_us);
        encoder.encode(depth);
        encoder.constrain_assumptions();
        auto query = encoder.add_assertion_violation(reduction.target);
        solver.add_clause(query.violation_literals);
        return query;
    }();
    auto witness = [&] {
        PhaseTimer time(metrics.bounded_search_us);
        return solver.solve_incremental(limits);
    }();
    if (witness.status != sat::Status::Satisfiable) return std::nullopt;
    PhaseTimer replay_time(metrics.replay_us);
    const auto holds = [&](sat::Literal literal) {
        const auto index = static_cast<std::size_t>(literal < 0 ? -static_cast<std::int64_t>(literal) : literal);
        const auto value = witness.assignment.at(index);
        if (value < 0) throw std::runtime_error("liveness witness has an unassigned bit");
        return (literal > 0) == (value == 1);
    };
    std::optional<std::size_t> end;
    for (std::size_t i = 0; i < goal.violation_literals.size(); ++i) {
        if (holds(goal.violation_literals[i])) {
            end = goal.violation_frames[i];
            break;
        }
    }
    if (!end) throw std::logic_error("symbolic liveness witness has no closing frame");
    // The reduction has a scalar safety target. The closing frame is
    // sufficient for replay, even if the bounded query searched farther.
    std::vector<replay::Frame> frames;
    for (std::size_t i = 0; i <= *end; ++i) {
        const auto& sample = encoder.frames().at(i);
        memory.check();
        auto& frame = frames.emplace_back();
        sample.for_each([&](const auto& name, auto bits) {
            lowering::PackedValue value(bits.size(), 0);
            for (std::size_t bit = 0; bit < bits.size(); ++bit)
                if (holds(bits[bit])) value.set_bit(bit);
            frame.emplace(name, std::move(value));
        });
    }
    encoder.release_frame_storage();
    solver.release_clause_storage();
    std::vector<std::int8_t>().swap(witness.assignment);
    const auto checked = replay::validate_bounded_counterexample(reduction.model, frames, reduction.target, *end);
    if (!checked.validated) throw std::runtime_error("symbolic liveness replay failed: " + checked.message);
    std::optional<std::size_t> start;
    for (std::size_t i = 0; i < *end; ++i)
        if (frames[i].at(reduction.save_now) != 0) start = i;
    if (!start) throw std::runtime_error("symbolic liveness replay has no nonempty loop");

    SymbolicLasso result{{}, *start};
    result.frames.reserve(*end + 1);
    for (std::size_t i = 0; i < *end; ++i) {
        auto& frame = result.frames.emplace_back();
        for (const auto& signal : source.signals)
            frame.emplace(signal.name, std::move(frames[i].at(signal.name)));
    }
    result.frames.push_back(result.frames[*start]);
    validate_symbolic_lasso(source, query, replay::FrameView(result.frames), *start, unsafe_loop, memory);
    return result;
}

} // namespace

std::vector<bool> validate_symbolic_lasso(const TIRModule& source, const ResolvedQuery& query,
    const replay::FrameView& frames, std::size_t start, bool unsafe_loop, const MemoryBudget& memory) {
    if (frames.size() < 2 || start >= frames.size() - 1)
        throw std::invalid_argument("symbolic liveness witness has no nonempty loop");
    const auto entry = frames[start];
    if (entry != frames[frames.size() - 1])
        throw std::invalid_argument("symbolic liveness witness closing sample differs from its entry");
    memory.check();
    const auto checked = replay::validate_trace(source, frames);
    if (!checked.validated)
        throw std::invalid_argument("symbolic liveness source replay failed: " + checked.message);
    std::vector<bool> seen(query.justice.size());
    std::vector<bool> outstanding;
    outstanding.reserve(frames.size());
    bool waiting = false;
    for (std::size_t i = 0; i + 1 < frames.size(); ++i) {
        memory.check();
        const auto& frame = frames[i];
        const bool requested = replay::evaluate_word(query.request, frame) != 0;
        const bool response = replay::evaluate_word(query.response, frame) != 0;
        outstanding.push_back(waiting);
        if (i >= start) {
            if (unsafe_loop && (!waiting || response))
                throw std::invalid_argument("liveness loop does not retain the response obligation");
            for (std::size_t j = 0; j < seen.size(); ++j)
                seen[j] = seen[j] || frame.at(query.justice[j]) != 0;
        }
        waiting = (waiting && !response) || (requested && (query.nonoverlapped || !response));
    }
    if (waiting != outstanding[start] || !std::all_of(seen.begin(), seen.end(), [](bool value) { return value; }))
        throw std::invalid_argument("liveness loop fails monitor closure or fairness");
    outstanding.push_back(waiting);
    return outstanding;
}

SymbolicResult check_symbolic(const TIRModule& source, const Query& query,
    const std::filesystem::path& evidence, std::size_t maximum_depth, std::size_t maximum_queries,
    std::size_t probe_frames, const MemoryBudget& memory, SymbolicSearchMetrics& metrics) {
    const auto resolved = resolve_query(source, query);
    const auto make_reduction = [&](bool unsafe) {
        PhaseTimer time(metrics.reduction_us);
        return reduce(source, resolved, unsafe);
    };
    const auto certify = [&](const Reduction& reduction, const pdr::Invariant& invariant) {
        PhaseTimer time(metrics.certificate_us);
        return pdr::certify(reduction.model, reduction.target, invariant, evidence, memory);
    };
    metrics.probe_frames = std::min(probe_frames, maximum_depth);
    // Limit speculative encoding on wide models. The existing PDR path can
    // project their property cones and applies its own search limits.
    constexpr std::uint64_t probe_signal_bits = 512;
    std::uint64_t signal_bits = 0;
    for (const auto& signal : source.signals) {
        signal_bits += std::min(probe_signal_bits + 1, signal.width);
        if (signal_bits > probe_signal_bits) {
            metrics.probe_frames = 0;
            break;
        }
    }
    if (metrics.probe_frames != 0) {
        try {
            if (auto guided = probe_long_monitor(source, query, resolved, evidence, memory, metrics))
                return std::move(*guided);
        } catch (const MemoryBudgetExceeded&) {
            // Release the speculative graph, replay and clauses before regular search.
        }
    }
    sat::Limits probe_limits;
    probe_limits.decisions = 10000;
    probe_limits.propagations = 500000;
    std::optional<pdr::Invariant> excluded_violation;
    for (const bool unsafe_loop : {true, false}) {
        auto reduction = make_reduction(unsafe_loop);
        std::optional<SymbolicLasso> lasso;
        if (metrics.probe_frames != 0) {
            ++metrics.probe_attempts;
            try {
                lasso = find_witness(source, resolved, reduction, metrics.probe_frames,
                    unsafe_loop, memory, metrics, probe_limits);
            } catch (const MemoryBudgetExceeded&) {
                // The optional bounded encoding may use more memory than PDR.
            }
            if (lasso) ++metrics.probe_hits;
        }
        if (!lasso) {
            auto proof = [&] {
                PhaseTimer time(metrics.pdr_search_us);
                return pdr::search(reduction.model, reduction.target, maximum_depth, maximum_queries, memory);
            }();
            metrics.pdr_queries += proof.search_queries;
            metrics.pdr_cnf_builds += proof.search_cnf_builds;
            if (proof.status == pdr::Status::CounterexampleCandidate) {
                lasso = find_witness(source, resolved, reduction,
                    std::max(proof.depth, proof.feasible_prefix_bound.value_or(0)), unsafe_loop, memory, metrics);
                if (!lasso) return {};
            } else if (proof.status == pdr::Status::InvariantFound) {
                if (unsafe_loop) {
                    excluded_violation = std::move(proof.invariant);
                    continue;
                }
                auto cert = certify(reduction, proof.invariant);
                if (!cert) return {SymbolicStatus::ResourceLimit, std::nullopt, std::nullopt};
                return {SymbolicStatus::NoFairExecution, std::nullopt, std::move(cert)};
            } else if (proof.status == pdr::Status::ResourceLimited) {
                return {SymbolicStatus::ResourceLimit, std::nullopt, std::nullopt};
            } else {
                return {};
            }
        }
        if (unsafe_loop) return {SymbolicStatus::Violation, std::move(lasso), std::nullopt};
        if (!excluded_violation) return {};
        auto cert = certify(make_reduction(true), *excluded_violation);
        if (!cert) return {SymbolicStatus::ResourceLimit, std::nullopt, std::nullopt};
        return {SymbolicStatus::NoViolation, std::move(lasso), std::move(cert)};
    }
    return {};
}

std::optional<pdr::CheckedCertificate> verify_symbolic_certificate(const TIRModule& source,
    const Query& query, const std::filesystem::path& evidence, bool exclude_violation, const MemoryBudget& memory) {
    auto reduced = reduce(source, resolve_query(source, query), exclude_violation);
    return pdr::verify(reduced.model, reduced.target, evidence, memory);
}

} // namespace q3a::liveness
