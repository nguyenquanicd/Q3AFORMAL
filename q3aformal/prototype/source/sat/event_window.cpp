#include "event_window.hpp"
#include "assertion_parts.hpp"

#include <algorithm>

namespace q3a::sat {
namespace {

bool holds(Literal literal, const std::vector<std::int8_t>& assignment) {
    const auto index = static_cast<std::size_t>(literal < 0 ? -literal : literal);
    const auto value = assignment.at(index);
    return literal > 0 ? value == 1 : value == 0;
}

struct WindowSearch {
    bool witness_first;
    bool incremental = false;
    bool prioritize_goal = false;
};

EventWindowResult classify_window(const lowering::EventMaskModel& model,
    const std::string& property, TransitionCnfEncoder& encoder, Solver& solver,
    const Limits& limits, WindowSearch search,
    const std::function<void(EventQuery)>& before_query, bool full_frames, EventGoals* goals,
    const EventQueryObserver& observe) {
    const auto& properties = model.transition.properties;
    const auto target = std::find_if(properties.begin(), properties.end(),
        [&](const auto& check) { return check.name == property; });
    if (target == properties.end() || (target->kind != "assert" && target->kind != "cover") ||
        !lowering::is_event_mask_profile(model.transition.semantic_profile) || encoder.frames().empty()) {
        throw std::invalid_argument("event window requires an encoded source-bound assertion or cover");
    }

    EventWindowResult result;
    const auto check_feasibility = [&]() {
        if (before_query) before_query(EventQuery::Feasibility);
        const auto answer = goals ? solver.solve_incremental(limits) : solver.solve(limits);
        if (observe) observe(EventQuery::Feasibility, answer);
        const auto feasible = answer.status;
        if (feasible == Status::Unsatisfiable) result.outcome = EventWindowOutcome::Inconsistent;
        return feasible == Status::Satisfiable;
    };
    if (!search.witness_first && !check_feasibility()) return result;
    std::vector<Literal> candidates;
    std::vector<std::size_t> candidate_frames;
    const auto parts = full_frames && !goals ? parity_assertion_parts(*target)
                                   : std::vector<lowering::TypedExpression>{};
    if (goals) {
        candidates = std::move(goals->literals);
        candidate_frames = std::move(goals->frames);
    } else if (target->kind == "cover") {
        auto query = encoder.add_cover_hit(property);
        candidates = std::move(query.hit_literals);
        candidate_frames = std::move(query.hit_frames);
    } else if (parts.empty()) {
        auto query = encoder.add_assertion_violation(property);
        candidates = std::move(query.violation_literals);
        candidate_frames = std::move(query.violation_frames);
    }
    std::vector<Literal> pending_assumptions;
    std::vector<const std::string*> assumption_names;
    const auto& last = encoder.frames().back();
    for (const auto& check : properties) {
        if (check.kind != "assume") continue;
        const auto pending = model.pending_at_boundary.find(check.name);
        if (pending != model.pending_at_boundary.end()) {
            pending_assumptions.push_back(last.at(pending->second).at(0));
            assumption_names.push_back(&check.name);
        }
    }
    const auto solve_candidates = [&]() {
        if (candidates.empty()) return true;
        if (before_query) before_query(EventQuery::Property);
        auto answer = solver.solve_with_temporary_clause(candidates, limits, goals != nullptr, search.prioritize_goal || (search.witness_first && !goals));
        if (observe) observe(EventQuery::Property, answer);
        if (answer.status == Status::Unknown) return false;
        if (answer.status == Status::Satisfiable) {
            const auto open_assumption = [&](const Result& witness) {
                return std::any_of(pending_assumptions.begin(), pending_assumptions.end(),
                    [&](const auto pending) { return holds(pending, witness.assignment); });
            };
            if (open_assumption(answer)) {
                // A first hit may leave temporal assumptions unresolved even
                // when a closed witness exists at the same bound.
                if (before_query) before_query(EventQuery::Property);
                const auto selector = static_cast<Literal>(solver.new_variable());
                auto clause = candidates;
                clause.push_back(-selector);
                solver.add_clause(std::move(clause));
                std::vector<Literal> assumptions{selector};
                for (const auto pending : pending_assumptions) assumptions.push_back(-pending);
                auto closed = solver.solve_incremental(limits, assumptions);
                if (observe) observe(EventQuery::Property, closed);
                solver.add_clause({-selector});
                if (closed.status == Status::Satisfiable) answer = std::move(closed);
            }
            const auto first = std::find_if(candidates.begin(), candidates.end(),
                [&](const auto candidate) { return holds(candidate, answer.assignment); });
            if (first == candidates.end()) throw std::runtime_error("event window witness lacks a candidate");
            result.outcome = EventWindowOutcome::Witness;
            result.witness_frame = candidate_frames.at(static_cast<std::size_t>(first - candidates.begin()));
            result.witness_has_open_assumption = open_assumption(answer);
            result.assignment = std::move(answer.assignment);
            return false;
        }
        return true;
    };
    if (parts.empty()) {
        if (!solve_candidates()) return result;
    } else {
        candidate_frames.resize(encoder.frames().size());
        for (std::size_t frame = 0; frame < candidate_frames.size(); ++frame) candidate_frames[frame] = frame;
        candidates.resize(candidate_frames.size());
        for (const auto& part : parts) {
            for (const auto frame : candidate_frames) {
                candidates[frame] = -encoder.encode_query_predicate(frame, part);
            }
            if (!solve_candidates()) return result;
        }
    }
    // A witness already demonstrates feasibility. A miss still has to
    // distinguish an infeasible model from a feasible model with no hit.
    if (search.witness_first && !check_feasibility()) return result;
    auto pending = model.pending_at_boundary.find(property);
    if (pending != model.pending_at_boundary.end()) pending_assumptions.push_back(last.at(pending->second).at(0));
    if (pending_assumptions.empty()) {
        result.outcome = EventWindowOutcome::Complete;
    } else {
        if (before_query) before_query(EventQuery::Boundary);
        const auto boundary = solver.solve_with_temporary_clause(pending_assumptions, limits, goals != nullptr);
        if (observe) observe(EventQuery::Boundary, boundary);
        if (boundary.status == Status::Satisfiable) {
            result.outcome = EventWindowOutcome::Incomplete;
            result.boundary_target_pending = pending != model.pending_at_boundary.end() &&
                holds(pending_assumptions.back(), boundary.assignment);
            for (std::size_t i = 0; i < assumption_names.size(); ++i) {
                if (holds(pending_assumptions[i], boundary.assignment))
                    result.boundary_pending_assumptions.push_back(*assumption_names[i]);
            }
        }
        if (boundary.status == Status::Unsatisfiable) result.outcome = EventWindowOutcome::Complete;
    }
    return result;
}

} // namespace

EventWindowResult classify_event_window(const lowering::EventMaskModel& model,
    const std::string& property, TransitionCnfEncoder& encoder, Solver& solver,
    const Limits& limits, bool witness_first, const std::function<void(EventQuery)>& before_query,
    bool full_frames, EventGoals* goals, const EventQueryObserver& observe) {
    return classify_window(model, property, encoder, solver, limits, {witness_first}, before_query, full_frames, goals, observe);
}

EventWindowResult sweep_event_window(const lowering::EventMaskModel& model,
    const std::string& property, TransitionCnfEncoder& encoder, Solver& solver,
    std::uint64_t transitions, const Limits& limits, EventSweepStats& stats,
    const std::function<void(EventQuery)>& before_query, const EventQueryObserver& observe) {
    return search_incremental_event_window(model, property, encoder, solver, transitions,
        {}, limits, stats, before_query, {}, false, observe);
}

EventWindowResult search_incremental_event_window(const lowering::EventMaskModel& model,
    const std::string& property, TransitionCnfEncoder& encoder, Solver& solver, std::uint64_t steps,
    const TransitionCnfEncoder::InputPatterns& input_patterns, const Limits& limits, EventSweepStats& stats,
    const std::function<void(EventQuery)>& before_query, const std::function<bool()>& check_invariant,
    bool has_checked_invariant, const EventQueryObserver& observe) {
    const auto& properties = model.transition.properties;
    const auto target = std::find_if(properties.begin(), properties.end(),
        [&](const auto& item) { return item.name == property; });
    if (target == properties.end() || (target->kind != "assert" && target->kind != "cover") ||
        target->consequent || lowering::bounded_scalar_sequence_horizon(target->antecedent) != 0) {
        throw std::invalid_argument("incremental event BMC requires a lowered same-sample monitor");
    }
    const auto cover = target->kind == "cover";
    const bool reuse_invariant = has_checked_invariant && !cover;
    EventGoals goals;
    auto probe_limits = limits;
    probe_limits.decisions = 2048;
    probe_limits.propagations = 500000;
    for (std::uint64_t step = 0; step <= steps; ++step) {
        if (before_query) before_query(EventQuery::Encode);
        encoder.extend_bounded(step, input_patterns);
        stats.encoded_transitions = step;
        const auto append = [&](const auto& literals, const auto& frames) {
            if (reuse_invariant) {
                // Only property failures are ruled out. The full window
                // still needs environment feasibility and boundary checks.
                stats.invariant_closed_goals += literals.size();
                return;
            }
            goals.literals.insert(goals.literals.end(), literals.begin(), literals.end());
            goals.frames.insert(goals.frames.end(), frames.begin(), frames.end());
        };
        if (cover) {
            const auto query = encoder.add_cover_hit(property, true);
            append(query.hit_literals, query.hit_frames);
        } else {
            const auto query = encoder.add_assertion_violation(property, true);
            append(query.violation_literals, query.violation_frames);
        }
        constexpr std::uint64_t probe_stride = 4;
        if (step == 0 || step == steps || step % probe_stride != 0 || goals.literals.empty()) continue;
        if (before_query) before_query(EventQuery::Prefix);
        const auto feasible = solver.solve_incremental(probe_limits);
        if (observe) observe(EventQuery::Prefix, feasible);
        stats.reused_base_clauses += feasible.reused_clauses;
        if (feasible.status != Status::Satisfiable) continue;
        ++stats.prefix_queries;
        const auto probe = solver.solve_with_temporary_clause(goals.literals, probe_limits, true);
        if (observe) observe(EventQuery::Prefix, probe);
        stats.reused_base_clauses += probe.reused_clauses;
        if (probe.status == Status::Unsatisfiable) {
            // A miss under a prefix is entailed by the base clauses. SAT and unknown
            // goals stay live until assumptions and pending flags reach the requested bound.
            for (const auto literal : goals.literals) solver.add_clause({-literal});
            stats.closed_goals += goals.literals.size();
            goals = {};
        }
    }
    stats.sat_variables = solver.variable_count();
    stats.sat_clauses = solver.clause_count();
    bool prioritize_goal = false;
    if (check_invariant && !cover && steps >= 32 && goals.literals.size() >= 16) {
        if (before_query) before_query(EventQuery::Property);
        const auto probe = solver.solve_with_temporary_clause(goals.literals, probe_limits, true);
        if (observe) observe(EventQuery::Prefix, probe);
        if (probe.status == Status::Unsatisfiable) {
            stats.closed_goals += goals.literals.size();
            goals = {};
        } else if (probe.status == Status::Unknown) {
            if (check_invariant()) {
                stats.invariant_closed_goals = goals.literals.size();
                goals = {};
            } else {
                // Focus on unresolved frames after the inconclusive probe.
                prioritize_goal = true;
            }
        }
    }
    return classify_window(model, property, encoder, solver, limits,
        {false, true, prioritize_goal}, before_query, true, &goals, observe);
}

} // namespace q3a::sat
