#pragma once

#include "lexer.hpp"

#include <charconv>
#include <map>
#include <stdexcept>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace q3a::frontend {

struct ExpressionSpan {
    std::size_t first_token = 0;
    std::size_t after_last_token = 0;
};

template <typename Expression>
struct MembershipEntry {
    bool range = false;
    std::optional<Expression> first;
    std::optional<Expression> last;
};

template <typename Accept, typename Require, typename Parse, typename Reject>
auto parse_membership_entries(Accept accept, Require require, Parse parse, Reject reject) {
    using Expression = decltype(parse());
    std::vector<MembershipEntry<Expression>> entries;
    require("{");
    do {
        MembershipEntry<Expression> entry;
        entry.range = accept("[");
        if (!entry.range || !accept("$")) entry.first = parse();
        if (entry.range) {
            require(":");
            if (!accept("$")) entry.last = parse();
            require("]");
            if (!entry.first && !entry.last) reject("inside range requires at least one finite endpoint");
        }
        entries.push_back(std::move(entry));
        if (entries.size() > 1024) reject("inside expression exceeds the set entry limit");
    } while (accept(","));
    require("}");
    return entries;
}

inline constexpr std::string_view type_width_prefix = "@q3a.type-width/";
inline constexpr std::string_view generate_enum_prefix = "@q3a.generate-enum/";
inline constexpr std::string_view let_capture_prefix = "@q3a.let-capture/";
inline constexpr std::string_view liveness_lexical_prefix = "@q3a.liveness-lexical/";

inline std::optional<std::pair<std::size_t, std::string_view>> liveness_lexical_name(std::string_view text) {
    if (text.rfind(liveness_lexical_prefix, 0) != 0) return std::nullopt;
    text.remove_prefix(liveness_lexical_prefix.size());
    const auto separator = text.find('/');
    if (separator == std::string_view::npos || separator + 1 == text.size()) return std::nullopt;
    std::size_t owner = 0;
    const auto end = text.data() + separator;
    const auto parsed = std::from_chars(text.data(), end, owner);
    if (parsed.ec != std::errc{} || parsed.ptr != end) return std::nullopt;
    return std::make_pair(owner, text.substr(separator + 1));
}

inline std::string read_scoped_name(const std::vector<Token>& tokens, std::size_t& index, std::size_t end) {
    auto name = tokens.at(index++).text;
    if (name.compare(0, type_width_prefix.size(), type_width_prefix) == 0) {
        if (index == end || tokens[index].text != "(") return name;
        std::size_t depth = 0;
        do {
            if (index == end) break;
            const auto& token = tokens[index++].text;
            if (token == "(") ++depth;
            else if (token == ")") --depth;
        } while (depth != 0);
        return name;
    }
    if (index + 1 < end && tokens[index].text == "::" &&
        tokens[index + 1].kind == TokenKind::Identifier) {
        name += "::" + tokens[index + 1].text;
        index += 2;
    }
    return name;
}

inline const PackedCastType* whole_packed_cast(const std::vector<Token>& tokens, std::size_t first, std::size_t end) {
    if (first >= end || !tokens[first].packed_cast) return nullptr;
    auto operand = first;
    read_scoped_name(tokens, operand, end);
    if (operand + 2 >= end || tokens[operand].text != "'" || tokens[operand + 1].text != "(") return nullptr;
    std::size_t depth = 1;
    for (auto index = operand + 2; index < end; ++index) {
        if (tokens[index].text == "(") ++depth;
        else if (tokens[index].text == ")" && --depth == 0)
            return index + 1 == end ? tokens[first].packed_cast.get() : nullptr;
    }
    return nullptr;
}

// Return the declared name of a packed designator. Indices selecting enclosing
// aggregate elements do not change the identity of a subsequently named field.
inline std::string read_packed_designator(const std::vector<Token>& tokens,
                                          std::size_t& index, std::size_t end) {
    auto name = read_scoped_name(tokens, index, end);
    auto cursor = index;
    while (cursor < end) {
        if (tokens[cursor].text == "[") {
            std::size_t depth = 1;
            ++cursor;
            while (cursor < end && depth != 0) {
                if (tokens[cursor].text == "[") ++depth;
                if (tokens[cursor].text == "]") --depth;
                ++cursor;
            }
            continue;
        }
        if (tokens[cursor].text != "." || cursor + 1 >= end ||
            tokens[cursor + 1].kind != TokenKind::Identifier) break;
        name += "." + tokens[cursor + 1].text;
        cursor += 2;
        index = cursor;
    }
    return name;
}

struct PackedRangeSyntax {
    ExpressionSpan left;
    ExpressionSpan right;
    bool signed_element = false;
};

enum class ScalarType { Untyped, Integer, Logic, Bit, CheckerEvent };
enum class PortDirection { Input, Output, Inout };

inline const char* port_direction_name(PortDirection direction) noexcept {
    if (direction == PortDirection::Inout) return "inout";
    return direction == PortDirection::Input ? "input" : "output";
}

struct EnumMemberSyntax {
    std::string type_id;
    std::optional<std::string> predecessor;
    bool imported_alias = false;
};

struct PackedFieldSyntax {
    std::string name;
    SourceLocation location;
    bool is_signed = false;
    std::optional<PackedRangeSyntax> packed_range;
    std::vector<PackedFieldSyntax> fields{};
    std::vector<PackedRangeSyntax> additional_packed_ranges{};
    std::optional<std::string> enum_type = std::nullopt;
    ScalarType type = ScalarType::Logic;
    bool union_member = false;
};

struct AssignmentPatternEntry {
    std::optional<std::string> key;
    SourceLocation location;
    // Relative to the first token of the enclosing initializer.
    std::optional<ExpressionSpan> value;
    std::vector<AssignmentPatternEntry> nested;
    std::optional<ExpressionSpan> key_expression{};
};

struct AssignmentPatternSyntax {
    std::size_t token_count;
    std::vector<AssignmentPatternEntry> entries;
};

struct ParameterSyntax {
    std::string name;
    SourceLocation location;
    ScalarType type = ScalarType::Untyped;
    bool is_signed = false;
    std::optional<ExpressionSpan> initializer;
    bool is_localparam = false;
    std::optional<PackedRangeSyntax> packed_range;
    std::optional<EnumMemberSyntax> enum_member = std::nullopt;
    std::optional<std::size_t> token_order = std::nullopt;
    std::vector<PackedFieldSyntax> packed_fields{};
    std::vector<AssignmentPatternEntry> pattern{};
    std::vector<PackedRangeSyntax> additional_packed_ranges{};
    std::optional<PackedRangeSyntax> unpacked_range = std::nullopt;
    std::optional<std::string> enum_type = std::nullopt;
    bool type_width_query = false;
    bool allow_large_constant_array = false;
    std::vector<PackedRangeSyntax> width_query_dimensions{};
};

struct PortSyntax {
    std::string name;
    SourceLocation location;
    PortDirection direction = PortDirection::Input;
    ScalarType type = ScalarType::Logic;
    bool is_signed = false;
    std::optional<PackedRangeSyntax> packed_range;
    std::vector<PackedFieldSyntax> packed_fields{};
    std::optional<std::string> enum_type = std::nullopt;
    std::vector<PackedRangeSyntax> additional_packed_ranges{};
    std::optional<PackedRangeSyntax> unpacked_range = std::nullopt;
    std::optional<ExpressionSpan> default_value = std::nullopt;
    std::vector<AssignmentPatternEntry> default_pattern{};
    std::optional<ExpressionSpan> initializer = std::nullopt;
    std::vector<PackedRangeSyntax> additional_unpacked_ranges{};
};

inline bool has_unknown_digits(const Token& token) {
    return token.kind == TokenKind::Number && token.text.find('\'') != std::string::npos &&
        token.text.find_first_of("xXzZ?") != std::string::npos;
}

inline bool port_default_has_unknown_digits(const PortSyntax& port, const std::vector<Token>& tokens) {
    if (!port.default_value) return false;
    for (auto index = port.default_value->first_token; index < port.default_value->after_last_token; ++index) {
        const auto& token = tokens.at(index);
        if (has_unknown_digits(token)) return true;
    }
    return false;
}

struct SignalSyntax {
    std::string name;
    SourceLocation location;
    ScalarType type = ScalarType::Logic;
    bool is_signed = false;
    std::optional<PackedRangeSyntax> packed_range;
    std::optional<std::string> enum_type = std::nullopt;
    std::vector<PackedFieldSyntax> packed_fields{};
    bool implicit_wire = false;
    std::vector<PackedRangeSyntax> additional_packed_ranges{};
    std::optional<PackedRangeSyntax> unpacked_range = std::nullopt;
    std::optional<ExpressionSpan> initializer = std::nullopt;
    std::vector<PackedRangeSyntax> additional_unpacked_ranges{};
};

struct MemorySyntax {
    SignalSyntax element;
    PackedRangeSyntax index_range;
};

struct ParameterOverrideSyntax {
    std::optional<std::string> name;
    ExpressionSpan value;
    SourceLocation location;
};

struct PortConnectionSyntax {
    std::optional<std::string> formal_name;
    ExpressionSpan actual;
    SourceLocation location;
    bool wildcard_expansion = false;
    bool implicit_named = false;
};

struct AssertionClockSyntax {
    std::string signal;
    bool falling = false;
    std::optional<std::size_t> declaration;
};

struct InstanceSyntax {
    std::string module_type;
    std::string instance_name;
    SourceLocation location;
    std::vector<ParameterOverrideSyntax> parameter_overrides;
    std::vector<PortConnectionSyntax> port_connections;
    bool wildcard_port_connection = false;
    std::optional<AssertionClockSyntax> default_assertion_clock;
    std::optional<std::size_t> default_disable_token;
};

struct BindSyntax {
    std::string target;
    bool hierarchical = false;
    SourceLocation location;
    InstanceSyntax instance;
};

struct ContinuousAssignmentSyntax {
    ExpressionSpan lvalue;
    ExpressionSpan expression;
    SourceLocation location;
    bool nonblocking = false;
    std::vector<AssignmentPatternEntry> assignment_pattern{};
    std::vector<ExpressionSpan> concatenated_targets{};
};

enum class StatementKind {
    Block, If, Case, CaseZ, Assignment, CaseX, For, TaskCall, TaskReturn, Foreach, Break, Continue, LetDeclaration
};

struct StatementSyntax;

struct CaseItemSyntax {
    bool is_default = false;
    SourceLocation location;
    std::optional<SourceLocation> deferred_unknown_literal;
    std::vector<ExpressionSpan> labels;
    std::vector<StatementSyntax> statements;
};

struct ProceduralForSyntax {
    std::string variable;
    ExpressionSpan initial;
    ExpressionSpan condition;
    std::optional<ExpressionSpan> update;
    int increment = 0;
    bool declares_variable = true;
    bool declared_signed = true;
    bool allow_unsigned = false;
    bool allow_module_counter = false;
};

struct TaskCallSyntax {
    std::string name;
    std::vector<ExpressionSpan> arguments;
};

struct ProceduralForeachSyntax {
    std::string array;
    std::vector<std::optional<std::string>> indices;
};

struct StatementSyntax {
    StatementKind kind = StatementKind::Block;
    SourceLocation location;
    std::optional<ExpressionSpan> expression;
    std::optional<ExpressionSpan> lvalue;
    std::optional<ExpressionSpan> assignment;
    bool nonblocking = false;
    std::vector<StatementSyntax> body;
    std::vector<StatementSyntax> else_body;
    std::vector<CaseItemSyntax> case_items;
    std::optional<ProceduralForSyntax> loop;
    std::vector<SignalSyntax> local_declarations;
    bool function_return = false;
    std::optional<TaskCallSyntax> task_call = std::nullopt;
    std::optional<ExpressionSpan> nba_delay = std::nullopt;
    std::optional<std::string> compound_operator = std::nullopt;
    std::vector<AssignmentPatternEntry> assignment_pattern{};
    std::vector<ExpressionSpan> concatenated_targets{};
    std::optional<ProceduralForeachSyntax> foreach_loop = std::nullopt;
};

struct FunctionSyntax {
    std::string package_name;
    PortSyntax result;
    std::vector<PortSyntax> inputs;
    StatementSyntax body;
};

enum class ArgumentDirection { Input, Output, InOut };

struct ArgumentSyntax {
    ArgumentDirection direction = ArgumentDirection::Input;
    PortSyntax value;
    std::optional<ExpressionSpan> default_value = std::nullopt;
};

struct TaskSyntax {
    SourceLocation location;
    std::vector<ArgumentSyntax> arguments;
    StatementSyntax body;
};

enum class ProcessKind { AlwaysComb, AlwaysFF, AlwaysLatch };

struct AsyncResetSyntax {
    std::string signal;
    bool active_high;
};

struct ProcessSyntax {
    ProcessKind kind = ProcessKind::AlwaysComb;
    SourceLocation location;
    std::optional<std::string> clock;
    StatementSyntax body;
    bool wildcard_sensitivity = false;
    std::vector<AsyncResetSyntax> async_resets;
    std::vector<ExpressionSpan> sensitivity{};
    bool falling_edge = false;
};

enum class PropertyCheckKind { Assert, Assume, Cover };

struct SvaLocalVariableSyntax {
    PortSyntax type;
    std::optional<ExpressionSpan> initializer = std::nullopt;
};

enum class SvaFormalKind { Packed, Sequence, Event, Property, Untyped };

struct SvaFormalSyntax {
    PortSyntax port;
    SvaFormalKind kind = SvaFormalKind::Packed;
};

struct SequenceDeclarationSyntax {
    std::string name;
    SourceLocation location;
    ExpressionSpan body;
    std::vector<SvaLocalVariableSyntax> locals{};
    std::vector<SvaFormalSyntax> formals{};
    std::map<std::string, ExpressionSpan> formal_defaults{};
};

struct PropertyDeclarationSyntax {
    std::string name;
    SourceLocation location;
    std::string clock;
    ExpressionSpan sequence;
    std::optional<ExpressionSpan> disable_iff = std::nullopt;
    bool falling_edge = false;
    std::vector<SvaLocalVariableSyntax> locals{};
    std::vector<SvaFormalSyntax> formals{};
    std::map<std::string, ExpressionSpan> formal_defaults{};
    bool clock_requires_event_actual = false;
    bool clock_from_module_default = false;
};

struct ScopedAssertionClock {
    std::string signal;
    std::size_t declaration_token;
};

struct PropertyCheckSyntax {
    PropertyCheckKind kind = PropertyCheckKind::Assert;
    SourceLocation location;
    std::optional<std::string> clock;
    std::optional<ExpressionSpan> sequence;
    std::optional<std::string> property_reference;
    std::optional<std::string> label;
    std::optional<ExpressionSpan> disable_iff = std::nullopt;
    bool falling_edge = false;
    std::optional<std::size_t> default_clock_token;
    std::optional<std::size_t> default_disable_token;
    bool require_caller_clock_match = false;
    std::map<std::string, ScopedAssertionClock> inferred_clock_bindings{};
};

struct StartupAssertionSyntax {
    SourceLocation location;
    std::optional<std::string> label;
    ExpressionSpan condition;
    std::optional<StatementSyntax> setup = std::nullopt;
};

struct StartupParameterCheck {
    SourceLocation location;
    ExpressionSpan failure_condition;
    std::string message;
};

enum class GenerateKind { Block, Conditional, Case, Loop, Instance, Other, Let };

struct GenerateSyntax {
    GenerateKind kind = GenerateKind::Other;
    std::string label;
    std::string variable;
    std::string update_variable;
    SourceLocation location;
    std::optional<ExpressionSpan> condition;
    std::optional<ExpressionSpan> initial_value;
    std::optional<ExpressionSpan> update_value;
    int update_increment = 0;
    std::optional<InstanceSyntax> instance;
    std::optional<ContinuousAssignmentSyntax> assignment;
    std::vector<SignalSyntax> declarations;
    std::vector<ParameterSyntax> constants;
    std::size_t first_token = 0;
    std::size_t after_last_token = 0;
    std::vector<GenerateSyntax> body;
    std::vector<GenerateSyntax> else_body;
    // Case labels are parallel to body branches. The default has no labels.
    std::vector<std::vector<ExpressionSpan>> case_labels;
    std::optional<ProcessSyntax> process;
    std::optional<FunctionSyntax> function;
    std::optional<PropertyCheckSyntax> property_check;
    std::optional<PropertyDeclarationSyntax> property_declaration;
    std::optional<SequenceDeclarationSyntax> sequence_declaration;
    std::optional<StartupAssertionSyntax> startup_assertion;
    std::optional<std::string> elaboration_fatal;
    std::vector<StartupParameterCheck> startup_parameter_checks;
    bool assertion_default = false;
};

struct CoverageRangeSyntax {
    ExpressionSpan lower;
    std::optional<ExpressionSpan> upper;
};

struct CoverageTransitionStepSyntax {
    std::vector<CoverageRangeSyntax> ranges;
    std::optional<CoverageRangeSyntax> repetition;
};

enum class CoverageBinKind { Value, Ignore, Illegal };
enum class CoverageDefault { None, Value, Sequence };

struct CoverageBinSyntax {
    CoverageBinKind kind;
    bool wildcard;
    std::string name;
    SourceLocation location;
    std::vector<CoverageRangeSyntax> ranges;
    std::vector<std::vector<CoverageTransitionStepSyntax>> transitions;
    std::optional<ExpressionSpan> iff;
    CoverageDefault fallback = CoverageDefault::None;
};

struct CoverageOptionsSyntax {
    std::optional<ExpressionSpan> weight;
    std::optional<ExpressionSpan> at_least;
    std::optional<ExpressionSpan> per_instance;
    std::optional<ExpressionSpan> auto_bin_max;
    std::optional<ExpressionSpan> goal;
    std::optional<ExpressionSpan> detect_overlap;
    std::optional<ExpressionSpan> type_weight;
    std::optional<ExpressionSpan> type_goal;
    std::optional<ExpressionSpan> merge_instances;
};

struct CoverpointSyntax {
    std::string name;
    SourceLocation location;
    ExpressionSpan expression;
    std::optional<ExpressionSpan> iff;
    std::vector<CoverageBinSyntax> bins;
    CoverageOptionsSyntax options;
};

struct CoverageCrossRangeSyntax {
    std::optional<ExpressionSpan> lower;
    std::optional<ExpressionSpan> upper;
};

enum class CoverageSelectionKind { Binsof, All, Not, And, Or, With, Set };

struct CoverageSelectionSyntax {
    CoverageSelectionKind kind;
    SourceLocation location;
    std::string point;
    std::optional<std::string> bin;
    std::vector<CoverageCrossRangeSyntax> ranges;
    std::size_t left = 0;
    std::size_t right = 0;
    std::optional<ExpressionSpan> filter = std::nullopt;
    std::optional<ExpressionSpan> minimum_matches = std::nullopt;
    bool all_matches = false;
    std::vector<std::vector<ExpressionSpan>> value_tuples{};
};

struct CoverageCrossBinSyntax {
    CoverageBinKind kind;
    std::string name;
    SourceLocation location;
    std::vector<CoverageSelectionSyntax> selection;
    std::optional<ExpressionSpan> iff;
};

struct CoverageCrossSyntax {
    std::string name;
    SourceLocation location;
    std::vector<std::string> points;
    std::optional<ExpressionSpan> iff;
    std::vector<CoverageCrossBinSyntax> bins;
    bool retain_automatic = true;
    CoverageOptionsSyntax options;
};

struct CovergroupFormalSyntax {
    std::string name;
    SourceLocation location;
    std::optional<PackedRangeSyntax> range;
    bool is_signed;
    bool integer;
    std::optional<ExpressionSpan> fallback;
};

struct CovergroupSyntax {
    std::string name;
    SourceLocation location;
    std::string clock;
    std::vector<CoverpointSyntax> points;
    std::vector<CoverageCrossSyntax> crosses;
    CoverageOptionsSyntax options;
    std::vector<CovergroupFormalSyntax> formals{};
};

struct CovergroupInstanceSyntax {
    std::string name;
    SourceLocation location;
    std::string type;
    std::vector<ExpressionSpan> arguments{};
};

struct ParseDiagnostic {
    SourceLocation location;
    std::string message;
    InputDiagnosticKind kind = InputDiagnosticKind::Invalid;
    bool lexical = false;
};

inline constexpr std::size_t max_parse_diagnostics = 20;

struct ParsedModule {
    std::string name;
    SourceLocation location;
    std::size_t first_token = 0;
    std::size_t after_last_token = 0;
    std::vector<ParameterSyntax> parameters;
    std::vector<ParameterSyntax> localparams;
    std::vector<PortSyntax> ports;
    std::vector<SignalSyntax> signals;
    std::vector<MemorySyntax> memories;
    std::vector<ContinuousAssignmentSyntax> continuous_assignments;
    std::vector<ProcessSyntax> processes;
    std::map<std::string, FunctionSyntax> functions;
    std::map<std::string, TaskSyntax> tasks;
    std::vector<SequenceDeclarationSyntax> sequence_declarations;
    std::vector<PropertyDeclarationSyntax> property_declarations;
    std::vector<PropertyCheckSyntax> property_checks;
    std::vector<GenerateSyntax> generate_items;
    std::vector<InstanceSyntax> instances;
    std::vector<CovergroupSyntax> covergroups;
    std::vector<CovergroupInstanceSyntax> covergroup_instances;
    std::optional<AssertionClockSyntax> default_assertion_clock;
    std::map<std::size_t, ExpressionSpan> assertion_disable_expressions;
    std::vector<ParseDiagnostic> unsupported_items;
};

struct SyntaxUnit {
    std::vector<Token> tokens;
    std::vector<ParsedModule> modules;
    std::vector<BindSyntax> binds;
    std::vector<PropertyDeclarationSyntax> standalone_declarations;
    std::vector<PropertyCheckSyntax> standalone_checks;
    // Qualified operand spans remain in the original token coordinates.
    std::map<std::size_t, std::pair<std::size_t, std::string>> hierarchical_operands;
};

class ParseError : public std::runtime_error {
public:
    ParseError(SourceLocation location, const std::string& message,
               InputDiagnosticKind kind = InputDiagnosticKind::Invalid);
    explicit ParseError(std::vector<ParseDiagnostic> diagnostics);
    const SourceLocation& location() const noexcept { return diagnostics_.front().location; }
    InputDiagnosticKind kind() const noexcept;
    const std::vector<ParseDiagnostic>& diagnostics() const noexcept { return diagnostics_; }

private:
    std::vector<ParseDiagnostic> diagnostics_;
};

enum class SyntaxProfile { Released, ExpandedReleased, ExactMemoryDevelopment, SampledValueDevelopment, LivenessDevelopment, FourStateDevelopment, EventMaskDevelopment, EventMaskSynthesisDevelopment };
inline constexpr std::string_view kExpandedTwoStateProfile = "Q3A-P0-R0.10";
inline constexpr char kEventMaskSynthesisProfile[] = "Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT";
inline constexpr char kReleasedEventMaskProfile[] = "Q3A-EVENT-MASK-R18";

inline bool is_event_mask_synthesis_profile(std::string_view name) noexcept {
    return name == kReleasedEventMaskProfile || name == kEventMaskSynthesisProfile;
}
inline constexpr std::string_view kFourStateProfile = "Q3A-FOUR-STATE-DEVELOPMENT";
inline constexpr std::string_view kLivenessProfile = "Q3A-LIVENESS-DEVELOPMENT";
inline constexpr std::string_view kSampledValueProfile = "Q3A-SAMPLED-VALUE-DEVELOPMENT";

inline bool is_sampled_value_function(std::string_view name) noexcept {
    return name == "$stable" || name == "$changed" || name == "$rose" || name == "$fell";
}

inline bool is_bit_vector_assertion_function(std::string_view name) noexcept {
    return name == "$onehot" || name == "$onehot0" || name == "$countones";
}

inline std::optional<SyntaxProfile> project_syntax_profile(std::string_view name) noexcept {
    if (name == "Q3A-P0-R0.9.1") return SyntaxProfile::Released;
    if (name == kExpandedTwoStateProfile) return SyntaxProfile::ExpandedReleased;
    if (name == kReleasedEventMaskProfile) return SyntaxProfile::EventMaskSynthesisDevelopment;
#ifdef Q3A_ENABLE_DEVELOPMENT_EVENT_MASK
    if (name == kEventMaskSynthesisProfile) return SyntaxProfile::EventMaskSynthesisDevelopment;
#endif
#ifdef Q3A_ENABLE_DEVELOPMENT_SAMPLED_VALUES
    if (name == kSampledValueProfile) return SyntaxProfile::SampledValueDevelopment;
#endif
#ifdef Q3A_ENABLE_DEVELOPMENT_LIVENESS
    if (name == kLivenessProfile) return SyntaxProfile::LivenessDevelopment;
#endif
#ifdef Q3A_ENABLE_DEVELOPMENT_FOUR_STATE
    if (name == kFourStateProfile) return SyntaxProfile::FourStateDevelopment;
#endif
    return std::nullopt;
}
// Package declarations are shared across the source units of one project.
struct PackagePackedBounds {
    std::vector<Token> left;
    std::vector<Token> right;
    bool signed_element = false;
};

struct PackagePackedField {
    std::string name;
    SourceLocation location;
    bool is_signed = false;
    std::optional<PackagePackedBounds> bounds;
    std::vector<PackagePackedField> fields{};
    std::vector<PackagePackedBounds> additional_bounds{};
    std::optional<std::string> enum_type = std::nullopt;
    ScalarType type = ScalarType::Logic;
};

struct PackagePackedType {
    ScalarType scalar = ScalarType::Logic;
    bool is_signed = false;
    std::optional<PackagePackedBounds> bounds;
    std::vector<PackagePackedField> fields{};
    std::optional<std::string> enum_type = std::nullopt;
    std::vector<PackagePackedBounds> additional_bounds{};
};

struct PackageConstant {
    ParameterSyntax declaration;
    std::optional<PackagePackedBounds> bounds;
    std::optional<std::vector<Token>> initializer;
    std::vector<PackagePackedField> fields{};
    std::vector<PackagePackedBounds> additional_bounds{};
    std::optional<PackagePackedBounds> unpacked_bounds = std::nullopt;
};

struct PackageTypes {
    std::size_t declaration_order = 0;
    std::map<std::string, PackagePackedType> types;
    std::vector<PackageConstant> constants;
    std::vector<std::vector<Token>> member_tokens;
};

using PackageTypeContext = std::map<std::string, PackageTypes>;

SyntaxUnit parse_source(std::vector<Token> tokens, bool allow_empty = false,
                        SyntaxProfile profile = SyntaxProfile::Released,
                        PackageTypeContext* packages = nullptr);

} // namespace q3a::frontend
