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

} // namespace

EventWindowResult classify_event_window(const lowering::EventMaskModel& model,
    const std::string& property, TransitionCnfEncoder& encoder, Solver& solver,
    const Limits& limits, bool witness_first,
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
    if (!witness_first && !check_feasibility()) return result;
    std::vector<Literal> candidates;
    std::vector<std::size_t> candidate_frames;
    const auto parts = full_frames ? parity_assertion_parts(*target)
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
        auto answer = solver.solve_with_temporary_clause(candidates, limits, false, witness_first);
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
    if (witness_first && !check_feasibility()) return result;
    auto pending = model.pending_at_boundary.find(property);
    if (pending != model.pending_at_boundary.end()) pending_assumptions.push_back(last.at(pending->second).at(0));
    if (pending_assumptions.empty()) {
        result.outcome = EventWindowOutcome::Complete;
    } else {
        if (before_query) before_query(EventQuery::Boundary);
        const auto boundary = solver.solve_with_temporary_clause(pending_assumptions, limits);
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

EventWindowResult sweep_event_window(const lowering::EventMaskModel& model,
    const std::string& property, TransitionCnfEncoder& encoder, Solver& solver,
    std::uint64_t transitions, const Limits& limits, EventSweepStats& stats,
    const std::function<void(EventQuery)>& before_query, const EventQueryObserver& observe) {
    const auto& properties = model.transition.properties;
    const auto target = std::find_if(properties.begin(), properties.end(),
        [&](const auto& item) { return item.name == property; });
    if (!lowering::is_event_mask_profile(model.transition.semantic_profile) ||
        target == properties.end() || (target->kind != "assert" && target->kind != "cover") ||
        target->consequent || !(target->implication.empty() || target->implication == "sequence") ||
        !lowering::is_same_sample_sequence(target->antecedent)) {
        throw std::invalid_argument("incremental event BMC requires a lowered same-sample monitor");
    }

    EventGoals goals;
    // A probe is only an optimization. Unknown leaves the goals live for
    // the final full-window query and never changes its resource limits.
    auto probe_limits = limits;
    probe_limits.decisions = 2048;
    probe_limits.propagations = 500000;
    constexpr std::uint64_t checkpoint_stride = 4;

    for (std::uint64_t depth = 0; depth <= transitions; ++depth) {
        if (before_query) before_query(EventQuery::Encode);
        // Event lowering turns supported temporal assumptions into local
        // monitor constraints. Their pending flags are still checked at
        // the requested boundary by classify_event_window.
        encoder.extend_bounded(depth);
        stats.encoded_transitions = depth;
        // Old candidates are tracked explicitly in goals; the encoder only
        // needs to add the new same-sample endpoint.
        if (target->kind == "cover") {
            const auto query = encoder.add_cover_hit(property, true);
            goals.literals.insert(goals.literals.end(), query.hit_literals.begin(), query.hit_literals.end());
            goals.frames.insert(goals.frames.end(), query.hit_frames.begin(), query.hit_frames.end());
        } else {
            const auto query = encoder.add_assertion_violation(property, true);
            goals.literals.insert(goals.literals.end(), query.violation_literals.begin(), query.violation_literals.end());
            goals.frames.insert(goals.frames.end(), query.violation_frames.begin(), query.violation_frames.end());
        }
        stats.sat_variables = solver.variable_count();
        stats.sat_clauses = solver.clause_count();
        if (depth == 0 || depth == transitions || depth % checkpoint_stride != 0 || goals.literals.empty())
            continue;

        if (before_query) before_query(EventQuery::Prefix);
        const auto base = solver.solve_incremental(probe_limits);
        if (observe) observe(EventQuery::Prefix, base);
        stats.reused_base_clauses += base.reused_clauses;
        if (base.status != Status::Satisfiable) continue;
        const auto selector = static_cast<Literal>(solver.new_variable());
        auto gated = goals.literals;
        gated.push_back(-selector);
        solver.add_clause(std::move(gated));
        ++stats.prefix_queries;
        // The selector is scoped to this query. Never retain clauses
        // learned under its assumption as unconditional base learning.
        const auto scoped = solver.solve_incremental(probe_limits, {selector});
        if (observe) observe(EventQuery::Prefix, scoped);
        stats.reused_base_clauses += scoped.reused_clauses;
        solver.add_clause({-selector});
        if (scoped.status == Status::Unsatisfiable) {
            // Every extension projects to this prefix. These units are
            // consequences of the base formula, independent of pending
            // assumptions or the selector.
            for (const auto literal : goals.literals) solver.add_clause({-literal});
            stats.closed_goals += goals.literals.size();
            goals = {};
        }
        stats.sat_variables = solver.variable_count();
        stats.sat_clauses = solver.clause_count();
    }
    return classify_event_window(model, property, encoder, solver, limits, false, before_query, true, &goals, observe);
}

} // namespace q3a::sat
