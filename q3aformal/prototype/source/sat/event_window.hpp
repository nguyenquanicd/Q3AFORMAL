#pragma once

#include "../lowering/event_mask_source.hpp"
#include "transition_encoder.hpp"

#include <functional>
#include <optional>

namespace q3a::sat {

enum class EventWindowOutcome { Witness, Complete, Incomplete, Inconsistent, Inconclusive };

enum class EventQuery { Feasibility, Property, Boundary, Encode, Prefix };
using EventQueryObserver = std::function<void(EventQuery, const Result&)>;

struct EventGoals {
    std::vector<Literal> literals;
    std::vector<std::size_t> frames;
};


struct EventWindowResult {
    EventWindowOutcome outcome = EventWindowOutcome::Inconclusive;
    std::optional<std::size_t> witness_frame;
    std::vector<std::int8_t> assignment;
    bool witness_has_open_assumption = false;
    bool boundary_target_pending = false;
    std::vector<std::string> boundary_pending_assumptions;
};

struct EventSweepStats {
    std::uint64_t encoded_transitions = 0;
    std::size_t prefix_queries = 0;
    std::size_t closed_goals = 0;
    std::size_t reused_base_clauses = 0;
    std::size_t sat_variables = 0;
    std::size_t sat_clauses = 0;
    std::size_t invariant_closed_goals = 0;
};

// Use a window with encoded transitions and constrained assumptions from
// model.transition. Additional caller constraints may fix part of the schedule.
// Complete means no completed witness and no reachable pending obligation.
EventWindowResult classify_event_window(const lowering::EventMaskModel& model,
    const std::string& property, TransitionCnfEncoder& encoder, Solver& solver,
    const Limits& limits = {}, bool witness_first = false,
    const std::function<void(EventQuery)>& before_query = {},
    bool full_frames = false, EventGoals* goals = nullptr,
    const EventQueryObserver& observe = {});

EventWindowResult sweep_event_window(const lowering::EventMaskModel& model,
    const std::string& property, TransitionCnfEncoder& encoder, Solver& solver,
    std::uint64_t transitions, const Limits& limits, EventSweepStats& stats,
    const std::function<void(EventQuery)>& before_query = {},
    const EventQueryObserver& observe = {});

EventWindowResult search_incremental_event_window(const lowering::EventMaskModel& model,
    const std::string& property, TransitionCnfEncoder& encoder, Solver& solver, std::uint64_t steps,
    const TransitionCnfEncoder::InputPatterns& input_patterns, const Limits& limits, EventSweepStats& stats,
    const std::function<void(EventQuery)>& before_query,
    const std::function<bool()>& check_invariant = {}, bool has_checked_invariant = false, const EventQueryObserver& observe = {});

} // namespace q3a::sat
