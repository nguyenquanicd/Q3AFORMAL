#pragma once

#include "lowering.hpp"

#include <functional>
#include <map>
#include <set>

namespace q3a::lowering {

struct LoopExpansionViolation {
    frontend::SourceLocation location;
    std::set<std::string> targets;
};

struct EventStateBindings {
    std::map<std::string, std::string> state_domains;
    std::map<std::string, std::vector<frontend::AsyncResetSyntax>> async_resets;
    std::set<std::string> falling_edge_states;
    std::vector<LoopExpansionViolation> loop_expansion_violations;
};

struct UndrivenPackedRange {
    std::string signal;
    std::string input;
    std::uint64_t offset;
    std::uint64_t width;
    frontend::SourceLocation location;
};

struct EventMaskModel : EventStateBindings {
    TIRModule transition;
    std::map<std::string, std::string> edge_signals;
    std::map<std::string, std::string> clock_domain_aliases;
    std::map<std::string, std::string> clock_history;
    std::map<std::string, std::string> property_domains;
    std::map<std::string, std::string> pending_at_boundary;
    std::vector<UndrivenPackedRange> undriven_packed;
    std::map<std::string, bool> fixed_inputs;
    std::set<std::string> abstract_memories;
};

inline constexpr const char* kFreeEventMaskProfile = "Q3A-FREE-EVENT-MASK-DEVELOPMENT";

inline bool is_event_mask_profile(std::string_view profile) noexcept {
    return profile == kFreeEventMaskProfile || frontend::is_event_mask_synthesis_profile(profile);
}
inline constexpr const char* kGlobalEventStep = "__q3a_global_event_step";

// Development source path for positive-edge RTL. A global step executes each
// active domain with a common pre-state. The synthesis profile can derive
// events from clock levels when the source reads a clock pin as data.
EventMaskModel lower_free_event_mask(const std::vector<frontend::SyntaxUnit>& units,
                                    const elaboration::ElaborationResult& design, std::string_view cnf_encoding,
                                    const std::function<void()>& checkpoint,
                                    std::optional<std::string_view> liveness_target);

// Internal extraction used by the event-mask adapter. Each state equation gets
// its owning source clock from the normal always_ff compiler.
enum class PackedReadEncoding { Legacy, Complete, Checked, Product, LegacyAligned, CompleteAligned, CheckedAligned };

inline bool uses_aligned_packed_reads(PackedReadEncoding encoding) {
    return encoding == PackedReadEncoding::LegacyAligned || encoding == PackedReadEncoding::CompleteAligned ||
        encoding == PackedReadEncoding::CheckedAligned;
}

class ProcessExpansionLimit : public LoweringError {
public:
    using LoweringError::LoweringError;
};
void materialize_product_packed_reads(TIRModule& model);
bool fold_product_static_arithmetic(TypedExpression& expression);

TIRModule lower_event_domain_equations(const std::vector<frontend::SyntaxUnit>& units,
    const elaboration::ElaborationResult& design, EventStateBindings& bindings,
    PackedReadEncoding packed_reads = PackedReadEncoding::Legacy, const std::function<void()>& checkpoint = {},
    bool isolate_comb_loop_limits = false);

} // namespace q3a::lowering
