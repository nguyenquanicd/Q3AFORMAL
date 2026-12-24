#pragma once

#include "../frontend/parser.hpp"
#include "../frontend/packed_select.hpp"
#include "../lowering/packed_value.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace q3a::elaboration {

struct PackedMember {
    std::uint64_t offset = 0;
    std::uint64_t width = 0;
    bool is_signed = false;
    std::optional<frontend::PackedBounds> bounds;
    std::vector<frontend::PackedDimension> dimensions{};
    std::optional<std::string> enum_type = std::nullopt;
    bool union_member = false;
};

using PackedMembers = std::map<std::string, PackedMember>;

using BoundStructPatternField = std::pair<std::string, const frontend::AssignmentPatternEntry*>;
std::vector<BoundStructPatternField> bind_struct_pattern(const PackedMembers& members,
    const std::vector<frontend::AssignmentPatternEntry>& entries, const frontend::SourceLocation& location);
std::vector<const frontend::AssignmentPatternEntry*> bind_array_pattern(frontend::PackedBounds bounds,
    const std::vector<frontend::AssignmentPatternEntry>& entries, const frontend::SourceLocation& location,
    const std::function<std::int64_t(frontend::ExpressionSpan)>& evaluate_index);

bool matching_array_element_layout(std::uint64_t lhs_width, std::uint64_t rhs_width,
    const std::vector<frontend::PackedDimension>& lhs_dimensions,
    const std::vector<frontend::PackedDimension>& rhs_dimensions,
    const PackedMembers& lhs_members, const PackedMembers& rhs_members);

// Shared table entries in declared left-to-right order. Each entry fits the packed value limit.
using ConstantArrayElements = std::shared_ptr<const std::vector<lowering::PackedValue>>;

struct TypedConstant {
    std::string name;
    // The signed carrier also holds the raw bits of an unsigned 64-bit value.
    // Interpret those bits using is_signed at the consumer.
    std::int64_t value = 0;
    frontend::ScalarType type = frontend::ScalarType::Untyped;
    bool is_signed = false;
    std::uint64_t width = 0;
    frontend::SourceLocation location;
    std::optional<frontend::PackedBounds> packed_bounds = std::nullopt;
    std::optional<lowering::PackedValue> wide_value = std::nullopt;
    std::shared_ptr<const PackedMembers> packed_members = {};
    std::vector<frontend::PackedDimension> packed_dimensions{};
    bool unpacked_array = false;
    std::optional<std::string> enum_type = std::nullopt;
    ConstantArrayElements array_elements{};
    std::string four_state_literal{};
};

struct TypedSignal {
    std::string name;
    std::uint64_t width = 1;
    bool is_signed = false;
    frontend::ScalarType type = frontend::ScalarType::Logic;
    frontend::PortDirection direction = frontend::PortDirection::Input;
    bool is_port = false;
    frontend::SourceLocation location;
    std::optional<std::int64_t> packed_left_index;
    std::optional<std::int64_t> packed_right_index;
    PackedMembers packed_members = {};
    std::optional<std::string> enum_type = std::nullopt;
    std::vector<frontend::PackedDimension> packed_dimensions{};
    bool unpacked_array = false;
    bool four_state = true;
    std::optional<lowering::PackedValue> initial_value = std::nullopt;
};

struct TypedMemory {
    TypedSignal element;
    std::int64_t left = 0;
    std::int64_t right = 0;
};

struct GenerateResolution {
    std::string kind;
    std::string path;
    bool selected = true;
    std::optional<std::int64_t> iteration_value;
    std::uint64_t iteration_count = 0;
    frontend::SourceLocation location;
    std::map<std::string, std::int64_t> genvar_values;
    std::string scope_path;
    std::string local_name;
    std::optional<TypedSignal> declared_signal;
    std::optional<TypedConstant> declared_constant;
    std::optional<std::size_t> function_token;
    std::optional<std::size_t> property_token;
    std::optional<std::size_t> assertion_declaration_token;
    std::optional<std::size_t> assertion_default_token;
    std::optional<std::size_t> startup_assertion_token;
    std::optional<std::size_t> statement_token;
    std::map<std::string, TypedConstant> scoped_constants;

    GenerateResolution() = default;
    GenerateResolution(std::string resolution_kind,
                       std::string resolution_path,
                       bool resolution_selected,
                       std::optional<std::int64_t> resolution_iteration_value,
                       std::uint64_t resolution_iteration_count,
                       frontend::SourceLocation resolution_location,
                       std::map<std::string, std::int64_t> resolution_genvar_values,
                       std::string resolution_scope_path = {},
                       std::string resolution_local_name = {},
                       std::optional<TypedSignal> resolution_signal = std::nullopt)
        : kind(std::move(resolution_kind)), path(std::move(resolution_path)),
          selected(resolution_selected),
          iteration_value(resolution_iteration_value),
          iteration_count(resolution_iteration_count),
          location(std::move(resolution_location)),
          genvar_values(std::move(resolution_genvar_values)),
          scope_path(std::move(resolution_scope_path)),
          local_name(std::move(resolution_local_name)),
          declared_signal(std::move(resolution_signal)) {}
};

// Map source names to the nearest declarations visible at a generate site.
std::map<std::string, const TypedSignal*> visible_generate_signals(
    const std::vector<GenerateResolution>& scopes, const std::string& scope_path,
    const std::map<std::string, TypedConstant>& scoped_constants);

struct ElaboratedConnection {
    std::string formal_port;
    std::string actual_expression;
    std::uint64_t formal_width = 0;
    std::uint64_t actual_width = 0;
    frontend::PortDirection direction = frontend::PortDirection::Input;
    bool open = false;
    using DefaultValue = std::variant<lowering::PackedValue, frontend::ExpressionSpan>;
    std::optional<DefaultValue> default_value{};
    std::optional<bool> event_falling{};
    std::optional<std::size_t> inferred_disable_token{};
};

struct BindOrigin {
    std::size_t source_unit;
    std::size_t directive;
};

struct ElaboratedInstance {
    std::string module_type;
    std::string instance_name;
    frontend::SourceLocation location;
    std::map<std::string, std::int64_t> generate_variables;
    std::map<std::string, TypedConstant> scoped_constants;
    std::vector<TypedConstant> parameters;
    std::vector<TypedConstant> localparams;
    std::vector<TypedSignal> ports;
    std::vector<TypedSignal> signals;
    std::vector<GenerateResolution> generate_scopes;
    std::vector<ElaboratedConnection> connections;
    std::vector<ElaboratedInstance> child_instances;
    std::optional<BindOrigin> binding;
    std::vector<TypedMemory> memories;
};

struct ElaboratedModule {
    std::string name;
    std::vector<TypedMemory> memories;
    std::vector<TypedConstant> parameters;
    std::vector<TypedConstant> localparams;
    std::vector<TypedSignal> ports;
    std::vector<TypedSignal> signals;
    std::vector<GenerateResolution> generate_scopes;
    std::vector<ElaboratedInstance> instances;
};

struct ElaborationResult {
    std::string profile_id;
    std::string input_hash;
    ElaboratedModule top;
    bool allow_undriven_packed = false;
    std::size_t loop_expansion_nodes = 0;
    std::map<std::string, bool> event_fixed_inputs;
    std::set<std::string> event_abstract_memories;
    std::vector<frontend::ParseDiagnostic> warnings{};
};

class ElaborationError : public std::runtime_error {
public:
    ElaborationError(frontend::SourceLocation location,
                     const std::string& message);
    const frontend::SourceLocation& location() const noexcept {
        return location_;
    }

private:
    frontend::SourceLocation location_;
};

ElaborationResult elaborate_top(
    const std::vector<frontend::SyntaxUnit>& source_units,
    const std::string& top_module,
    const std::map<std::string, std::string>& parameter_overrides,
    const std::string& profile_id,
    const std::string& input_hash);

const char* scalar_type_name(frontend::ScalarType type) noexcept;

TypedSignal elaborate_subprogram_input(const frontend::PortSyntax& declaration,
    const std::function<std::int64_t(frontend::ExpressionSpan)>& evaluate);

inline std::string packed_literal_text(const lowering::PackedValue& value, bool is_signed = false) {
    return std::to_string(value.width()) + (is_signed ? "'sh" : "'h") + value.hex();
}

inline std::string integral_value_text(std::int64_t value, bool is_signed,
    const std::optional<lowering::PackedValue>& wide_value = std::nullopt) {
    if (wide_value) {
        if (is_signed && wide_value->bit(wide_value->width() - 1)) {
            return "-" + lowering::PackedValue(wide_value->width(), 0).add(*wide_value, true).decimal();
        }
        return wide_value->decimal();
    }
    if (is_signed) return std::to_string(value);
    return std::to_string(static_cast<std::uint64_t>(value));
}

inline std::string constant_value_text(const TypedConstant& constant) {
    if (constant.array_elements) {
        return "[" + std::to_string(constant.array_elements->size()) + " constant elements]";
    }
    if (!constant.four_state_literal.empty()) return constant.four_state_literal;
    return integral_value_text(constant.value, constant.is_signed, constant.wide_value);
}

} // namespace q3a::elaboration
