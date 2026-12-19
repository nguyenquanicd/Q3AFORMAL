#pragma once

#include "lowering.hpp"

#include <string_view>

namespace q3a::lowering {

// Compiles the finite sequence into initialized transition state and a
// same-sample check. If supplied, the one-bit sample input gates monitor
// progress and property decisions independently of global steps.
std::uint64_t lower_sequence_monitor(TIRModule& model, TIRProperty& property,
    std::size_t& generated_signals, std::uint64_t maximum_offset, std::string_view sample_enable = {},
    std::string* boundary_pending = nullptr, bool compact_cover_windows = false);

TypedExpression lower_event_sequence_endpoint(TIRModule& model, TypedExpression sequence,
    std::string name, std::size_t& generated_signals, std::string_view sample_enable);

void lower_clock_handoff_monitor(TIRModule& model, TIRProperty& property,
    std::size_t& generated_signals, std::string_view source_event, std::string_view destination_event,
    std::string& boundary_pending, const std::vector<TypedExpression>& later_stages = {},
    const std::vector<TypedExpression>& source_stages = {});

} // namespace q3a::lowering
