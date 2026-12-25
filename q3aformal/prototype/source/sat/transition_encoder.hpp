#pragma once

#include "tir_bit_blaster.hpp"
#include "symbolic_memory_window.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace q3a::sat {

// Bundle revalidation must regenerate the same bounded encoding as proof search.
inline constexpr bool use_compact_bmc_clause_storage(std::uint64_t transitions) {
    return transitions >= 5;
}

inline constexpr bool use_compact_bmc_frame_aliasing(std::uint64_t transitions) {
    return transitions >= 8;
}

// Encodes the bounded, synchronous transition relation in a lowered Q3A TIR
// module. Frame zero has unconstrained state, matching the Phase 0 contract.
class TransitionCnfEncoder {
public:
    class LiteralView {
    public:
        using const_iterator = const Literal*;
        LiteralView(const Literal* data, std::size_t size) : data_(data), size_(size) {}
        const_iterator begin() const noexcept { return data_; }
        const_iterator end() const noexcept { return size_ == 0 ? data_ : data_ + size_; }
        std::size_t size() const noexcept { return size_; }
        bool empty() const noexcept { return size_ == 0; }
        Literal front() const noexcept { return data_[0]; }
        Literal at(std::size_t index) const {
            if (index >= size_) throw std::out_of_range("literal view index is out of range");
            return data_[index];
        }
        Literal operator[](std::size_t index) const noexcept { return data_[index]; }

    private:
        const Literal* data_ = nullptr;
        std::size_t size_ = 0;
    };

    // Non-owning view; the heap-allocated bit-blaster must outlive this frame.
    class FrameSignals {
    public:
        using const_iterator = TirBitBlaster::SignalVariables::const_iterator;
        LiteralView at(std::string_view name) const;
        LiteralView at_index(std::size_t signal_index) const;
        bool contains(std::string_view name) const;
        std::size_t size() const noexcept { return values_->size(); }
        const_iterator begin() const noexcept { return values_->begin(); }
        const_iterator end() const noexcept { return values_->end(); }

        template <typename Function>
        void for_each(Function&& function) const {
            for (const auto& [name, bits] : *values_) {
                function(name, LiteralView(bits.data(), bits.size()));
            }
        }

    private:
        friend class TransitionCnfEncoder;
        FrameSignals(const std::vector<lowering::TIRSignal>& signals,
                     const std::unordered_map<std::string_view, std::size_t>& indices,
                     const TirBitBlaster::SignalVariables& values);
        const std::vector<lowering::TIRSignal>* signals_ = nullptr;
        const std::unordered_map<std::string_view, std::size_t>* indices_ = nullptr;
        const TirBitBlaster::SignalVariables* values_ = nullptr;
    };

    struct AssertionQuery {
        std::vector<Literal> violation_literals;
        std::vector<std::size_t> violation_frames;
        std::vector<Literal> activation_literals;
        bool always_active = false;
        bool boundary_incomplete = false;
    };

    struct CoverQuery {
        std::vector<Literal> hit_literals;
        std::vector<std::size_t> hit_frames;
        bool boundary_limited = false;
    };

    TransitionCnfEncoder(Solver& solver, const lowering::TIRModule& module);
    enum class StartupFrameUse { EveryFrame, ReducedQuery, FullTrace };
    struct DeferredStartup {
        std::vector<const lowering::TIRSignal*> free_signals;
        std::vector<const lowering::TIREquation*> equations;
        bool expressions_consumed = false;
    };
    const DeferredStartup& deferred_startup() const noexcept { return deferred_startup_; }
    using AllocationMasks = std::unordered_map<std::string, std::vector<bool>>;
    // Cyclic one-bit levels. A question mark keeps that frame symbolic.
    using InputPatterns = std::unordered_map<std::string, std::string>;
    using InputSeed = std::unordered_map<std::string, std::vector<lowering::PackedValue>>;

    // Bounded witnesses may use literal aliases and discard frame caches.
    // Proof obligations retain their canonical variable and clause order.
    // An owned startup query can discard startup expressions after frame zero.
    // Full traces then need the original expressions reloaded for replay.
    void encode(std::uint64_t transition_count, bool initialize_history_validity = true,
                bool compact_bounded_frames = false,
                StartupFrameUse startup = StartupFrameUse::EveryFrame,
                const std::vector<std::string_view>& retained_frame_signals = {},
                const AllocationMasks& allocation_masks = {},
                lowering::TIRModule* consume = nullptr,
                const InputPatterns& input_patterns = {}, const InputSeed& input_seed = {},
                std::string_view frame_local_assertion = {});
    // Start at frame zero and append exactly one transition at each call.
    // This mode owns its assumptions and must use a fresh encoder and solver.
    void extend_bounded(std::uint64_t transition_count, const InputPatterns& input_patterns = {});
    // Release frame values, bit-blaster caches, and signal indices after a
    // bounded witness has been fully decoded. No further property query may
    // be encoded after this call.
    void release_frame_storage() noexcept;
    void constrain_assumptions();
    // Induction limits temporal assumptions to complete obligations inside
    // its proof window; the BMC overload retains boundary-incomplete checks.
    void constrain_assumptions(std::size_t last_relevant_frame);
    bool assumptions_boundary_incomplete() const noexcept {
        return assumptions_boundary_incomplete_;
    }
    bool boundary_incomplete(const AssertionQuery& query) const noexcept {
        return assumptions_boundary_incomplete_ || query.boundary_incomplete;
    }
    bool boundary_incomplete(const CoverQuery& query) const noexcept {
        return assumptions_boundary_incomplete_ || query.boundary_limited;
    }
    // Builds bounded violation goals for scalar and standalone linear
    // sequence assertions, plus linear implication assertions. Sequence
    // starts without a complete horizon are reported as boundary-incomplete.
    // skip_closed_attempts requires a goal miss at every earlier bound with
    // the same permanent assumptions and transition semantics.
    AssertionQuery add_assertion_violation(
        const std::string& property_name, bool skip_closed_attempts = false);
    // The assignment must be a SAT witness for the encoded model and assumptions.
    // A witness satisfying any activation literal makes another solve unnecessary.
    // Encode an alternative scalar query using the retained full-frame bindings.
    Literal encode_query_predicate(std::size_t frame, const lowering::TypedExpression& predicate);
    Status assertion_activity(const AssertionQuery& query,
                              const std::vector<std::int8_t>& feasible_assignment);
    // Encodes scalar and linear sequence assertions plus linear implications
    // with fixed delays, finite bounded delay ranges, and bounded repetition.
    // Assumptions use the same supported linear sequence profile.
    // A guarded $past property is represented as !history_valid || predicate
    // where that guard is supported.
    Literal encode_induction_assertion_at_frame(
        const std::string& property_name, std::size_t frame);
    std::vector<Literal> encode_induction_obligation(
        const lowering::TIRProperty& property, std::uint64_t depth, bool base);
    CoverQuery add_assertion_endpoint(const std::string& property_name);
    CoverQuery add_cover_hit(
        const std::string& property_name, bool skip_closed_attempts = false);

    std::size_t completed_frames() const noexcept { return completed_frames_; }
    const std::vector<FrameSignals>& frames() const {
        return frames_;
    }

private:
    void constrain_assumptions(
        std::size_t last_relevant_frame,
        bool truncate_open_temporal_tail,
        std::size_t first_start = 0);
    void encode_frames(std::uint64_t transition_count, bool initialize_history_validity,
                       bool compact_frames, bool incremental,
                       StartupFrameUse startup = StartupFrameUse::EveryFrame,
                       const std::vector<std::string_view>& retained_frame_signals = {},
                       const AllocationMasks& allocation_masks = {},
                       lowering::TIRModule* consume = nullptr,
                       const InputPatterns& input_patterns = {}, const InputSeed& input_seed = {});

    struct SequenceMatch {
        std::size_t end_frame = 0;
        Literal match_literal = 0;
    };

    void validate() const;
    void validate_property_clock_and_guard(
        const lowering::TIRProperty& property) const;
    void validate_property_expression(
        const lowering::TypedExpression& expression) const;
    std::uint64_t sequence_max_offset(
        const lowering::TIRSequence& sequence) const;
    std::vector<SequenceMatch> sequence_matches(
        const lowering::TIRSequence& sequence,
        std::size_t start_frame,
        std::uint64_t& predicate_budget);
    CoverQuery add_sequence_hit(const lowering::TIRProperty& property, bool skip_closed_attempts);
    const lowering::TIRProperty* bounded_property(const std::string& name, std::string_view kind) const;
    template<class Visitor>
    void visit_implication_matches(const lowering::TIRProperty& property, bool cover,
                                   bool skip_closed_attempts, bool& boundary, Visitor visit);
    Literal apply_implication_guards(const lowering::TIRProperty& property, Literal match,
                                     std::size_t start, std::size_t consequent_start);
    Literal make_and(Literal left, Literal right);
    Literal make_or(Literal left, Literal right);
    void equate(LiteralView left,
                const std::vector<Literal>& right,
                const lowering::TIREquation& equation);

    const lowering::TypedExpression* frame_local_predicate_ = nullptr;
    std::vector<Literal> frame_local_literals_;

    Solver& solver_;
    std::vector<SymbolicMemoryWindow> symbolic_memories_;
    const lowering::TIRModule& module_;
    std::unordered_map<std::string_view, std::size_t> signal_indices_;
    std::vector<std::unique_ptr<TirBitBlaster>> bitblasters_;
    std::vector<FrameSignals> frames_;
    std::size_t completed_frames_ = 0;
    bool assumptions_boundary_incomplete_ = false;
    DeferredStartup deferred_startup_;
    bool incremental_ = false;
    std::vector<std::uint8_t> incremental_target_flags_;
    std::vector<const lowering::TIREquation*> incremental_equation_order_;
};

} // namespace q3a::sat
