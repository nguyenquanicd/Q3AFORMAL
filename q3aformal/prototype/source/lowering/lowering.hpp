#pragma once

#include "../elaborator/elaborator.hpp"

#include <cstdint>
#include <iosfwd>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace q3a::lowering {

struct TypedExpression {
    std::string kind;
    std::string value;
    std::uint64_t width = 0;
    bool is_signed = false;
    frontend::SourceLocation location;
    std::vector<TypedExpression> operands;
    std::optional<std::string> enum_type = std::nullopt;
    // Source-only binding for reads crossing a function's lexical boundary.
    bool module_capture = false;
};

// Stable recursive key used to compare typed expression structures in T-IR.
std::string expression_semantic_key(const TypedExpression& expression);
bool packed_index_has_controlling_constant(const TypedExpression& expression);

struct UnpackedMemoryShape {
    std::int64_t first;
    std::int64_t last;
    std::uint64_t element_width;
    bool element_signed;
    bool descending = false;
    std::optional<frontend::PackedBounds> element_packed_bounds = std::nullopt;
    bool abstract_read = false;
    bool symbolic_address = false;
};

struct TIRSignal {
    std::string name;
    std::uint64_t width = 0;
    bool is_signed = false;
    std::string role;
    frontend::SourceLocation location;
    std::optional<std::int64_t> packed_left_index;
    std::optional<std::int64_t> packed_right_index;
    // Source-only member metadata. Expressions are serialized as normalized slices.
    elaboration::PackedMembers packed_members = {};
    std::optional<UnpackedMemoryShape> unpacked_memory = std::nullopt;
    std::vector<frontend::PackedDimension> packed_dimensions{};
    bool unpacked_array = false;
    std::optional<std::string> enum_type = std::nullopt;

    TIRSignal() = default;
    TIRSignal(std::string signal_name,
              std::uint64_t signal_width,
              bool signal_is_signed,
              std::string signal_role,
              frontend::SourceLocation signal_location,
              std::optional<std::int64_t> packed_left = std::nullopt,
              std::optional<std::int64_t> packed_right = std::nullopt,
              elaboration::PackedMembers members = {},
              std::vector<frontend::PackedDimension> dimensions = {},
              bool unpacked = false,
              std::optional<std::string> enum_id = std::nullopt)
        : name(std::move(signal_name)), width(signal_width),
          is_signed(signal_is_signed), role(std::move(signal_role)),
          location(std::move(signal_location)),
          packed_left_index(packed_left), packed_right_index(packed_right),
          packed_members(std::move(members)), packed_dimensions(std::move(dimensions)), unpacked_array(unpacked),
          enum_type(std::move(enum_id)) {}
};

struct TIRConstant {
    std::string name;
    std::string kind;
    std::int64_t value = 0;
    std::uint64_t width = 0;
    bool is_signed = false;
    frontend::SourceLocation location;
    std::optional<frontend::PackedBounds> packed_bounds = std::nullopt;
    std::optional<PackedValue> wide_value = std::nullopt;
    std::shared_ptr<const elaboration::PackedMembers> packed_members = {};
    std::vector<frontend::PackedDimension> packed_dimensions{};
    bool unpacked_array = false;
    std::optional<std::string> enum_type = std::nullopt;
    elaboration::ConstantArrayElements array_elements{};
    std::string four_state_literal{};
};

#ifdef Q3A_ENABLE_DEVELOPMENT_FOUR_STATE
TypedExpression lower_four_state_constant(const std::vector<frontend::Token>& tokens,
    frontend::ExpressionSpan span, const std::map<std::string, TIRConstant>& constants,
    std::uint64_t destination_width, std::optional<bool> comparison_signed = std::nullopt);
#endif

struct TIREquation {
    std::string target;
    std::uint64_t target_width = 0;
    TypedExpression expression;
    frontend::SourceLocation location;
    bool falling_edge = false;
    std::optional<frontend::AsyncResetSyntax> four_state_async_reset{};
    std::string four_state_clock{};
};

inline bool is_event_sequence_method(const TypedExpression& expression) {
    return expression.kind == "event_sequence_triggered" ||
           expression.kind == "event_sequence_matched";
}

struct TIRSequenceTerm {
    std::uint64_t delay_from_previous = 0;
    std::uint64_t repeat_min = 1;
    std::uint64_t repeat_max = 1;
    TypedExpression predicate;
    frontend::SourceLocation location;
};

struct TIRSequenceTransition {
    std::uint64_t source_state = 0;
    std::uint64_t target_state = 0;
    std::uint64_t delay_cycles = 0;
    std::uint64_t repeat_min = 1;
    std::uint64_t repeat_max = 1;
    TypedExpression predicate;
    frontend::SourceLocation location;
};

struct TIRSequenceAutomaton {
    std::uint64_t state_count = 0;
    std::uint64_t start_state = 0;
    std::uint64_t accepting_state = 0;
    std::vector<TIRSequenceTransition> transitions;
};

struct TIRSequence {
    std::vector<TIRSequenceTerm> terms;
    TIRSequenceAutomaton automaton;
    // Construction metadata. Serialized automata encode the same boundaries.
    std::vector<std::size_t> path_lengths;
};

struct TIRSequencePath {
    std::size_t begin;
    std::size_t end;
};

void build_sva_sequence_automaton(TIRSequence& sequence);

// The automaton serializes disjoint nonempty paths with shared start/accept.
std::vector<TIRSequencePath> sequence_paths(const TIRSequence& sequence);
std::uint64_t sequence_maximum_offset(const TIRSequence& sequence,
    std::optional<std::uint64_t> maximum_paths = 4096);

// Returns the maximum sample offset for a one-bit linear sequence with
// constant or finite bounded delay ranges and positive bounded repetition,
// limited to 4096 paths and a total offset within the transition encoder's
// 10000-frame limit.
std::optional<std::uint64_t> bounded_scalar_sequence_horizon(
    const TIRSequence& sequence);
bool is_same_sample_sequence(const TIRSequence& sequence);

struct TIRProperty {
    std::string name;
    std::string kind;
    std::string clock;
    std::string implication;
    std::uint64_t history_guard_delay = 0;
    std::string history_guard_signal;
    // T-IR 0.4 tracks history validity independently for each implication
    // operand. The legacy property-wide fields above remain for bundle
    // compatibility and diagnostics.
    bool split_history_guards = false;
    std::uint64_t antecedent_history_guard_delay = 0;
    std::string antecedent_history_guard_signal;
    std::uint64_t consequent_history_guard_delay = 0;
    std::string consequent_history_guard_signal;
    TIRSequence antecedent;
    std::optional<TIRSequence> consequent;
    frontend::SourceLocation location;
    std::optional<TypedExpression> disable_iff = std::nullopt;
    bool falling_edge = false;
};

inline bool is_eventual_response(const TIRProperty& property) {
    return property.implication == "overlapped-eventual" || property.implication == "nonoverlapped-eventual";
}

// Select operand-specific history guards when present; older hand-built or
// serialized T-IR properties use the legacy property-wide guard.
const std::string& antecedent_history_guard(const TIRProperty& property) noexcept;
const std::string& consequent_history_guard(const TIRProperty& property) noexcept;

// Returns the maximum sample offset used by an induction-supported property.
// Assertion and assumption sequences may use fixed delays and positive
// bounded repetition. T-IR 0.4 applies separate history guards at each
// implication operand's sequence start; legacy guarded delayed properties
// remain unsupported because their property-wide guard loses that alignment.
std::optional<std::uint64_t> bounded_induction_property_horizon(
    const TIRProperty& property);

struct TIRHistoryGuard {
    std::string clock;
    std::uint64_t delay = 0;
    std::string valid_signal;
    std::vector<std::string> state_chain;
};

struct TIRInitialValue {
    std::string signal;
    PackedValue value{1, 0};
    frontend::SourceLocation location;
    bool from_declaration = false;

    TIRInitialValue() = default;
    TIRInitialValue(std::string signal_name, std::uint64_t bit_value,
                    frontend::SourceLocation source)
        : signal(std::move(signal_name)), value(1, bit_value), location(std::move(source)) {
        if (bit_value > 1) throw std::invalid_argument("one-bit T-IR initial value must be zero or one");
    }
    TIRInitialValue(std::string signal_name, PackedValue packed_value,
                    frontend::SourceLocation source, bool declaration = false)
        : signal(std::move(signal_name)), value(std::move(packed_value)),
          location(std::move(source)), from_declaration(declaration) {}
};

struct TIRCoverageBinRef {
    std::string name;
    std::string property;
};

struct TIRCoverageCrossAxis {
    std::string point;
    std::vector<TIRCoverageBinRef> bins;
    std::size_t stride = 0;

    std::size_t coordinate(std::size_t tuple) const noexcept {
        return (tuple / stride) % bins.size();
    }
};

struct TIRCoverageCross {
    std::string instance;
    std::string name;
    std::vector<TIRCoverageCrossAxis> axes;
    std::map<std::string, std::vector<std::size_t>> targets;
    // A guarded exclusion can suppress an individual normal tuple at replay.
    std::vector<std::string> tuple_vetoes;
};

struct TIRCoverageTypeOptions {
    std::uint64_t weight = 1;
    std::uint64_t goal = 100;
};

struct TIRCoverageScoreItem {
    std::string name;
    std::uint64_t weight;
    std::uint64_t at_least;
    std::uint64_t goal;
    std::vector<std::string> targets;
    TIRCoverageTypeOptions type_options{};
};

struct TIRCoverageScoreInstance {
    std::string name;
    std::string type;
    std::uint64_t weight;
    bool per_instance;
    std::uint64_t goal;
    std::vector<TIRCoverageScoreItem> items;
    TIRCoverageTypeOptions type_options{};
    bool merge_instances = false;
};

struct TIRCoverageOverlap {
    std::string instance;
    std::string point;
    std::string first;
    std::string second;
    bool transition;
    frontend::SourceLocation location;
};

struct TIRMemoryPort {
    std::string address;
    std::string data;
    std::string enabled;
};

struct TIRSymbolicMemory {
    std::string name;
    UnpackedMemoryShape shape;
    std::vector<TIRMemoryPort> reads;
    std::vector<TIRMemoryPort> writes;
    // One sign bit distinguishes unsigned 64-bit addresses from negative indices.
    static constexpr std::size_t address_bits = 65;
};

struct TIRModule {
    std::string schema_version = "Q3A-TIR-0.5";
    std::string semantic_profile;
    std::string input_hash;
    std::string name;
    std::vector<TIRSignal> signals;
    std::vector<TIRConstant> parameters;
    std::vector<std::string> clocks;
    std::vector<TIRHistoryGuard> history_guards;
    std::vector<TIRInitialValue> initial_values;
    std::vector<TIRProperty> properties;
    // Source-only attribution; the canonical transition model is unchanged.
    std::vector<TIRCoverageCross> coverage_crosses;
    std::vector<TIRCoverageScoreInstance> coverage_scores;
    std::vector<TIRCoverageOverlap> coverage_overlaps;
    std::vector<TIREquation> combinational_equations;
    std::vector<TIREquation> next_state_equations;
    std::string cnf_encoding;
    std::map<std::string, bool> four_state_async_resets;
    bool four_state_falling_edge = false;
    bool four_state_rising_edge_used = false;
    std::vector<TIRSymbolicMemory> symbolic_memories;

    bool four_state_mixed_edges() const {
        return four_state_falling_edge && four_state_rising_edge_used;
    }
};

inline std::string four_state_reset_marker(const std::string& reset) {
    return "__q3a_async_reset_between_" + reset;
}

inline bool four_state_binary_input(const TIRModule& model, const std::string& name) {
    for (const auto& [reset, active_high] : model.four_state_async_resets) {
        if (name == reset || name == four_state_reset_marker(reset)) return true;
    }
    return false;
}

class LoweringError : public std::runtime_error {
public:
    LoweringError(frontend::SourceLocation location, const std::string& message,
                  frontend::InputDiagnosticKind kind = frontend::InputDiagnosticKind::Invalid)
        : std::runtime_error(location.file + ":" + std::to_string(location.line) +
                             ":" + std::to_string(location.column) + ": " + message),
          location_(std::move(location)), kind_(kind) {}
    const frontend::SourceLocation& location() const noexcept { return location_; }
    frontend::InputDiagnosticKind kind() const noexcept { return kind_; }

private:
    frontend::SourceLocation location_;
    frontend::InputDiagnosticKind kind_;
};

TIRModule lower_continuous_assignments(
    const std::vector<frontend::SyntaxUnit>& source_units,
    const elaboration::ElaborationResult& elaborated);

std::string serialize_tir(const TIRModule& module);
void write_tir(std::ostream& output, const TIRModule& module, std::string_view cnf_encoding);

} // namespace q3a::lowering
