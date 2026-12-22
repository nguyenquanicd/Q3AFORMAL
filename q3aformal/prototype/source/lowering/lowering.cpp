#include "state_transition.hpp"
#include "packed_value.hpp"
#include "unsized_based_literal.hpp"
#include "event_mask_source.hpp"
#include "../frontend/decimal_literal.hpp"
#include "json_string.hpp"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <ostream>
#include <set>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

namespace q3a::lowering {
namespace {

bool contains_indexed_part_select(const std::vector<frontend::Token>& tokens, frontend::ExpressionSpan span) {
    for (auto cursor = span.first_token; cursor < span.after_last_token; ++cursor) {
        if (tokens[cursor].text == "+:" || tokens[cursor].text == "-:") return true;
    }
    return false;
}

using q3a::quote_json_string;

template<class Output>
void append_expression(Output& output, const TypedExpression& expression) {
    output += "{\"kind\":" + quote_json_string(expression.kind) +
        ",\"value\":" + quote_json_string(expression.value) +
        ",\"width\":" + std::to_string(expression.width) +
        ",\"signed\":" + (expression.is_signed ? "true" : "false") +
        ",\"source\":{" +
        "\"file\":" + quote_json_string(expression.location.file) +
        ",\"line\":" + std::to_string(expression.location.line) +
        ",\"column\":" + std::to_string(expression.location.column) + "}" +
        ",\"operands\":[";
    for (std::size_t i = 0; i < expression.operands.size(); ++i) {
        if (i != 0) output.push_back(',');
        append_expression(output, expression.operands[i]);
    }
    output += "]}";
}

std::string serialize_expression(const TypedExpression& expression) {
    std::string output;
    append_expression(output, expression);
    return output;
}

bool is_fill_literal(std::string_view text) {
    return text == "'0" || text == "'1" || text == "'x" || text == "'X" ||
        text == "'z" || text == "'Z";
}

std::uint64_t literal_width(const frontend::Token& token) {
    if (is_fill_literal(token.text)) return 1;
    const auto quote = token.text.find('\'');
    if (quote == 0) {
        try {
            return decode_unsized_based_literal(token.text).bits.width();
        } catch (const std::invalid_argument& error) {
            throw LoweringError(token.location, error.what());
        }
    }
    auto digits = token.text.substr(0, quote);
    digits.erase(std::remove(digits.begin(), digits.end(), '_'), digits.end());
    std::uint64_t width = 0;
    const auto result = std::from_chars(digits.data(),
        digits.data() + digits.size(), width);
    if (result.ec != std::errc{} || result.ptr != digits.data() + digits.size() ||
        width == 0 || width > PackedValue::max_width) {
        return 0;
    }
    return width;
}

bool is_unsized_decimal_literal(const TypedExpression& expression) {
    return expression.kind == "literal" &&
        expression.value.find('\'') == std::string::npos;
}

bool is_context_operator(const TypedExpression& expression) {
    const auto& op = expression.value;
    if (expression.kind == "unary" && expression.operands.size() == 1) {
        return op == "+" || op == "-" || op == "~";
    }
    return expression.kind == "binary" && expression.operands.size() == 2 &&
        (op == "+" || op == "-" || op == "*" || op == "/" || op == "%" || op == "&" || op == "|" ||
         op == "^" || op == "~^" || op == "^~");
}

void apply_decimal_evaluation_width(TypedExpression& expression,
                                    std::uint64_t width) {
    if (is_unsized_decimal_literal(expression)) {
        expression.width = std::max(expression.width, width);
    } else if (is_context_operator(expression)) {
        for (auto& operand : expression.operands) {
            apply_decimal_evaluation_width(operand, width);
            expression.width = std::max(expression.width, operand.width);
        }
    }
}

bool has_self_determined_right_operand(const TypedExpression& expression) {
    return expression.kind == "binary" && expression.operands.size() == 2 &&
        (frontend::is_shift_operator(expression.value) || expression.value == "**");
}

bool is_conditional(const TypedExpression& expression) {
    return expression.kind == "conditional" && expression.operands.size() == 3;
}

bool is_comparison(const TypedExpression& expression) {
    const auto& op = expression.value;
    return expression.kind == "binary" && expression.operands.size() == 2 &&
        (op == "==" || op == "!=" || op == "===" || op == "!==" ||
         op == "==?" || op == "!=?" ||
         op == "<" || op == "<=" || op == ">" || op == ">=");
}

bool has_context_operands(const TypedExpression& expression) {
    return is_context_operator(expression) || has_self_determined_right_operand(expression) ||
        is_conditional(expression);
}

void resolve_fill_width(TypedExpression& expression, std::uint64_t width) {
    if (expression.kind == "literal" && is_fill_literal(expression.value)) {
        expression.width = width;
    }
}

// First change the signed interpretation at the original width. Extending
// afterward uses the enclosing expression's sign rules, including zero
// extension of a signed source inside an unsigned expression.
void convert_context_operand(TypedExpression& operand, std::uint64_t width,
                             bool is_signed) {
    const auto location = operand.location;
    if (operand.is_signed != is_signed) {
        const auto source_width = operand.width;
        operand = TypedExpression{"assignment_resize", "expression_type", source_width,
            is_signed, location, {std::move(operand)}};
    }
    if (operand.width != width) {
        operand = TypedExpression{"assignment_resize", "expression_width", width,
            is_signed, location, {std::move(operand)}};
    }
}

void normalize_expression_context(TypedExpression& expression);

void propagate_context_type(TypedExpression& expression, std::uint64_t width,
                            bool is_signed) {
    // Shift counts, exponents, and conditional predicates have their own type.
    const std::size_t first = is_conditional(expression) ? 1 : 0;
    const auto end = has_self_determined_right_operand(expression)
        ? std::size_t{1} : expression.operands.size();
    std::uint64_t operand_width = 0;
    bool operands_signed = true;
    for (std::size_t index = 0; index < expression.operands.size(); ++index) {
        auto& operand = expression.operands[index];
        const bool shares_context = index >= first && index < end;
        if (shares_context && has_context_operands(operand)) {
            propagate_context_type(operand, width, is_signed);
        } else {
            normalize_expression_context(operand);
        }
        if (shares_context) {
            resolve_fill_width(operand, width);
            operand_width = std::max(operand_width, operand.width);
            operands_signed = operands_signed && operand.is_signed;
        }
    }
    if (operand_width != width || operands_signed != is_signed) {
        for (std::size_t index = first; index < end; ++index) {
            convert_context_operand(expression.operands[index], width, is_signed);
        }
    }
    expression.width = width;
    expression.is_signed = is_signed;
}

void normalize_expression_context(TypedExpression& expression) {
    if (has_context_operands(expression)) {
        propagate_context_type(expression, expression.width, expression.is_signed);
        return;
    }
    if (is_comparison(expression)) {
        auto& left = expression.operands[0];
        auto& right = expression.operands[1];
        const auto width = std::max(left.width, right.width);
        const bool is_signed = left.is_signed && right.is_signed;
        for (auto& operand : expression.operands) {
            if (has_context_operands(operand)) {
                propagate_context_type(operand, width, is_signed);
            } else {
                normalize_expression_context(operand);
                resolve_fill_width(operand, width);
            }
        }
        return;
    }
    for (auto& operand : expression.operands) normalize_expression_context(operand);
}

TypedExpression resize_assignment(TypedExpression expression, std::uint64_t width,
                                  bool is_signed) {
    if (expression.width == width) return expression;
    return TypedExpression{"assignment_resize", "assignment", width,
        is_signed, expression.location,
        {std::move(expression)}};
}

TypedExpression select_normalized_bit(TypedExpression value, std::uint64_t offset,
                                      const frontend::SourceLocation& location) {
    TypedExpression position{"constant", std::to_string(offset), 32, false, location, {}};
    return TypedExpression{"select", "bit", 1, false, location, {std::move(value), std::move(position)}};
}

TypedExpression lower_bit_vector_assertion(const frontend::Token& function, TypedExpression value) {
    const auto& location = function.location;
    const auto width = value.width;
    if (width == 0 || width > PackedValue::max_width) {
        throw LoweringError(location, "bit-vector assertion operand exceeds the packed profile limit",
                            frontend::InputDiagnosticKind::Unsupported);
    }
    const bool count = function.text == "$countones";
    return TypedExpression{"bit_vector_function", function.text, count ? 32U : 1U,
                           count, location, {std::move(value)}};
}

TypedExpression lower_boolean_condition(TypedExpression expression) {
    if (expression.width == 1) return expression;
    const auto location = expression.location;
    TypedExpression zero{"literal", "0", expression.width, expression.is_signed, location, {}};
    return TypedExpression{"binary", "!=", 1, false, location,
        {std::move(expression), std::move(zero)}};
}

struct GeneratedFunction {
    const frontend::FunctionSyntax& syntax;
    std::string_view scope_path;
    std::map<std::string, TIRConstant> constants;
};

using GeneratedFunctions = std::map<std::string, GeneratedFunction>;

struct SubprogramScope {
    const std::map<std::string, frontend::FunctionSyntax>& functions;
    const std::map<std::string, frontend::TaskSyntax>& tasks;
    const std::map<std::string, TIRConstant>& constants;
    std::string_view package_name{};
    bool dynamic_packed_reads = false;
    const std::map<std::string, TIRSignal>* module_signals = nullptr;
    PackedReadEncoding packed_reads = PackedReadEncoding::Legacy;
    const GeneratedFunctions* generated_functions = nullptr;
    std::string_view generate_path{};
    std::string_view packed_read_instance{};
    bool function_body = false;
    std::size_t loop_expansion_nodes = 0;
};

struct SubprogramExpansion {
    std::set<std::string> active;
    std::size_t remaining_nodes = 65536;
    bool share_local_values = false;
    std::vector<TypedExpression> local_values;

    TypedExpression share(TypedExpression expression) {
        auto remaining = 48U;
        const auto small = [&](const auto& self, const TypedExpression& node) -> bool {
            if (remaining == 0) return false;
            --remaining;
            return std::all_of(node.operands.begin(), node.operands.end(),
                [&](const auto& operand) { return self(self, operand); });
        };
        const auto runtime = [](const auto& self, const TypedExpression& node) -> bool {
            return node.kind == "signal" || node.kind == "local_ref" || node.kind == "packed_invalid" ||
                node.kind == "memory_invalid" || std::any_of(node.operands.begin(), node.operands.end(),
                    [&](const auto& operand) { return self(self, operand); });
        };
        if (small(small, expression) || !runtime(runtime, expression)) return expression;
        TypedExpression reference{"local_ref", std::to_string(local_values.size()), expression.width,
            expression.is_signed, expression.location, {}, expression.enum_type};
        local_values.push_back(std::move(expression));
        return reference;
    }

    void charge(const TypedExpression& expression, const frontend::SourceLocation& location,
                std::size_t depth = 0) {
        if (remaining_nodes == 0 || depth > 256) {
            throw LoweringError(location, "subprogram expansion exceeds the expression budget",
                frontend::InputDiagnosticKind::Unsupported);
        }
        --remaining_nodes;
        for (const auto& operand : expression.operands) charge(operand, location, depth + 1);
    }
};

TypedExpression lower_function_body(
    const frontend::FunctionSyntax& function, const std::vector<frontend::Token>& tokens,
    const SubprogramScope& functions, const std::map<std::string, TIRConstant>& constants,
    SubprogramExpansion& expansion, const TIRSignal& result_type,
    std::map<std::string, TIRSignal> formals, std::map<std::string, TypedExpression> arguments,
    bool four_state);

TypedExpression process_slice(const TypedExpression& value, std::uint64_t offset,
                              std::uint64_t width, const frontend::SourceLocation& location);
bool same_loop_value(const TypedExpression& a, const TypedExpression& b);

TypedExpression memory_index_matches(const TypedExpression& address, std::int64_t element,
                                     const frontend::SourceLocation& location) {
    const auto positive_bits = address.width - static_cast<std::uint64_t>(address.is_signed);
    const bool representable = element < 0
        ? address.is_signed && (address.width >= 64 || element >= -(std::int64_t{1} << positive_bits))
        : positive_bits >= 64 || (static_cast<std::uint64_t>(element) >> positive_bits) == 0;
    if (!representable) return {"literal", "1'b0", 1, false, location, {}};
    const auto index = element < 0
        ? elaboration::packed_literal_text(PackedValue(64, static_cast<std::uint64_t>(element)).resized(address.width, true))
        : std::to_string(element);
    return {"binary", "==", 1, false, location,
        {address, {"constant", index, address.width, address.is_signed, location, {}}}};
}

// Source-only types for complete call and cast expressions. The lowered T-IR
// remains unchanged. Capture types only when an array pattern needs them.
using AggregateExpressionTypes = std::map<std::pair<std::size_t, std::size_t>, TIRSignal>;

struct CombinationalEnvironment;

TypedExpression substitute_process_values(const TypedExpression& expression,
                                         const CombinationalEnvironment& environment);

class ExpressionParser {
public:
    ExpressionParser(
        const std::vector<frontend::Token>& tokens,
        frontend::ExpressionSpan span,
        const std::map<std::string, TIRSignal>& signals,
        const std::map<std::string, TIRConstant>& constants,
        std::uint64_t context_width, bool four_state = false,
        const SubprogramScope* functions = nullptr, SubprogramExpansion* subprogram_expansion = nullptr,
        bool dynamic_packed_reads = false, bool compact_loop_reads = false,
        PackedReadEncoding packed_reads = PackedReadEncoding::Legacy)
        : tokens_(tokens), index_(span.first_token), end_(span.after_last_token),
          signals_(signals), constants_(constants), context_width_(context_width), four_state_(four_state),
          subprograms_(functions), subprogram_expansion_(subprogram_expansion),
          dynamic_packed_reads_(dynamic_packed_reads || (functions && functions->dynamic_packed_reads)),
          compact_loop_reads_(compact_loop_reads),
          packed_reads_(functions ? functions->packed_reads : packed_reads) {}

    void capture_nested_arguments_from(const CombinationalEnvironment& environment) noexcept {
        argument_environment_ = &environment;
    }

    TypedExpression parse_raw(bool assignment = false) {
        if (index_ >= end_) fail("empty right-hand-side expression");
        auto expression = parse_expression();
        if (index_ != end_) {
            fail("unexpected token in expression: '" + tokens_[index_].text + "'");
        }
        if (assignment && expression.kind == "streaming_pack") {
            expression.kind = "concatenation";
            if (expression.width > context_width_) {
                throw LoweringError(expression.location, "streaming source is wider than its fixed destination");
            }
            if (expression.width < context_width_) {
                expression.operands.push_back({"constant", "0", context_width_ - expression.width,
                    false, expression.location, {}});
                expression.width = context_width_;
            }
        }
        if (has_streaming_pack_) reject_nested_streaming(expression);
        apply_decimal_evaluation_width(expression, context_width_);
        return expression;
    }

    TypedExpression parse(bool assignment = false, AggregateExpressionTypes* aggregate_types = nullptr) {
        aggregate_types_ = aggregate_types;
        auto expression = parse_raw(assignment);
        if (assignment) {
            apply_assignment_context(expression, context_width_);
        } else {
            normalize_expression_context(expression);
        }
        return expression;
    }

    // Fold after procedural values and call arguments have been substituted
    // and the expression has acquired its final context width and signedness.
    static void lower_event_division(TypedExpression& expression) {
        for (auto& operand : expression.operands) lower_event_division(operand);
        if (expression.kind != "binary" || (expression.value != "/" && expression.value != "%")) return;
        const auto bits = [&](const TypedExpression& operand) {
            try {
                return evaluate_bound_bits(operand).resized(expression.width, expression.is_signed);
            } catch (const LoweringError&) {
                throw LoweringError(expression.location,
                    "operator '" + expression.value + "' requires constant operands in the event-mask synthesis profile",
                    frontend::InputDiagnosticKind::Unsupported);
            }
        };
        const auto divisor = bits(expression.operands.at(1));
        if (!divisor.any()) {
            throw LoweringError(expression.location,
                "division or remainder by zero is outside the event-mask synthesis profile",
                frontend::InputDiagnosticKind::Unsupported);
        }
        const bool remainder = expression.value == "%";
        auto& dividend = expression.operands.at(0);
        std::optional<PackedValue> constant_dividend;
        try {
            constant_dividend = evaluate_bound_bits(dividend).resized(expression.width, expression.is_signed);
        } catch (const LoweringError&) {
            // A runtime unsigned dividend can use a shift or a mask.
        }
        if (!constant_dividend && !expression.is_signed && divisor.count_ones() == 1) {
            convert_context_operand(dividend, expression.width, false);
            auto& operand = expression.operands.at(1);
            if (remainder) {
                const auto mask = divisor.add(PackedValue(expression.width, 1), true);
                expression.value = "&";
                operand = {"constant", elaboration::packed_literal_text(mask, false), expression.width,
                    false, expression.location, {}};
            } else {
                std::uint64_t shift = 0;
                while (!divisor.bit(shift)) ++shift;
                expression.value = ">>";
                operand = {"constant", std::to_string(shift), 32, false, expression.location, {}};
            }
            return;
        }
        if (!constant_dividend) {
            throw LoweringError(expression.location,
                "operator '" + expression.value + "' requires constant operands or an unsigned operation with a "
                "constant power-of-two divisor in the event-mask synthesis profile",
                frontend::InputDiagnosticKind::Unsupported);
        }
        const auto value = constant_dividend->quotient_or_remainder(divisor, remainder, expression.is_signed);
        expression.kind = "constant";
        expression.value = std::to_string(expression.width) + "'h" + value.hex();
        expression.operands.clear();
    }

    TypedExpression read_indexed_range(TypedExpression storage, TypedExpression index,
            const frontend::PackedBounds& bounds, const frontend::IndexedPartSelect& selection,
            std::uint64_t stride, const frontend::SourceLocation& location) const {
        if (four_state_) {
            return lower_four_state_indexed_read(std::move(storage), std::move(index), bounds, selection,
                location, stride);
        }
        return lower_variable_indexed_part(storage, std::move(index), bounds, selection, location, stride);
    }

    TypedExpression parse_packed_destination(const char* enum_selection_diagnostic) {
        enum_selection_diagnostic_ = enum_selection_diagnostic;
        resolving_destination_ = true;
        packed_reads_ = PackedReadEncoding::Legacy; // Dynamic lvalues use the explicit guarded write tree.
        return parse();
    }

    PackedValue evaluate_constant_bits(const TypedExpression& expression) const {
        return evaluate_bound_bits(expression);
    }

    std::int64_t evaluate_constant_integer(
        const TypedExpression& expression) const {
        return constant_integer(expression);
    }

    static bool has_controlling_constant(const TypedExpression& expression) {
        if (expression.kind != "binary") return false;
        const auto& op = expression.value;
        if (op != "&" && op != "|" && op != "&&" && op != "||") return false;
        return std::any_of(expression.operands.begin(), expression.operands.end(), [&](const auto& operand) {
            if (operand.kind == "signal" || operand.kind == "packed_invalid" ||
                operand.kind == "packed_indexed_read") return false;
            try {
                const auto value = evaluate_bound_bits(operand);
                if (op == "&&" || op == "||") return value.any() == (op == "||");
                const auto bits = value.resized(expression.width, expression.is_signed);
                return op == "&" ? !bits.any() : bits == PackedValue::all_ones(expression.width);
            } catch (const LoweringError&) {
                return false;
            }
        });
    }

    static bool try_fold_static_arithmetic(TypedExpression& expression) {
        try {
            const auto value = evaluate_bound_bits(expression);
            expression.kind = "constant";
            expression.value = elaboration::packed_literal_text(value, expression.is_signed);
            expression.operands.clear();
            return true;
        } catch (const LoweringError&) {
            return false;
        }
    }

    static std::optional<bool> constant_truth(const TypedExpression& expression) {
        if (expression.kind == "binary" && (expression.value == "&&" || expression.value == "||")) {
            const bool decisive = expression.value == "||";
            const auto left = constant_truth(expression.operands[0]);
            if (left == decisive) return decisive;
            const auto right = constant_truth(expression.operands[1]);
            if (right == decisive) return decisive;
            if (left && right) return !decisive;
            return std::nullopt;
        }
        try {
            return evaluate_bound_bits(expression).any();
        } catch (const LoweringError&) {
            return std::nullopt;
        }
    }

    std::uint64_t evaluate_nonnegative_constant(const TypedExpression& expression,
                                                const std::string& description) const {
        const auto bits = evaluate_bound_bits(expression);
        if (expression.is_signed && bits.bit(expression.width - 1)) {
            throw LoweringError(expression.location, description + " must be nonnegative");
        }
        if (!bits.fits(64)) {
            throw LoweringError(expression.location, description + " exceeds the unsigned 64-bit range");
        }
        return bits.to_uint64();
    }

private:
    const frontend::Token& current() const { return tokens_[index_]; }
    bool at(const std::string& text) const {
        return index_ < end_ && current().text == text;
    }
    bool accept(const std::string& text) {
        if (!at(text)) return false;
        ++index_;
        return true;
    }
    const frontend::Token& advance() {
        const auto& token = current();
        if (index_ < end_) ++index_;
        return token;
    }
    [[noreturn]] void fail(const std::string& message) const {
        const auto safe_index = std::min(index_, tokens_.size() - 1);
        throw LoweringError(tokens_[safe_index].location, message);
    }

    TypedExpression parse_expression(int minimum_precedence = 0, bool concat_member = false) {
        auto left = parse_unary(concat_member);
        for (;;) {
            const auto op = index_ < end_ ? current().text : std::string{};
            const auto precedence = frontend::binary_operator_precedence(op);
            if (precedence < minimum_precedence) break;
            const auto op_token = advance();
            if (op == "inside") {
                left = parse_membership(std::move(left), op_token.location);
                continue;
            }
            auto right = parse_expression(precedence + 1);
            const bool predicate = op == "&&" || op == "||" || op == "==" ||
                op == "!=" || op == "===" || op == "!==" ||
                op == "==?" || op == "!=?" ||
                op == "<" || op == "<=" || op == ">" || op == ">=";
            const bool left_typed = frontend::is_shift_operator(op) || op == "**";
            const auto width = predicate ? std::uint64_t{1}
                : (left_typed ? left.width : std::max(left.width, right.width));
            const auto is_signed = left_typed ? left.is_signed
                : (!predicate && left.is_signed && right.is_signed);
            left = TypedExpression{"binary", op, width, is_signed,
                op_token.location, {std::move(left), std::move(right)}};
        }
        if (minimum_precedence == 0 && accept("?")) {
            auto when_true = parse_expression();
            if (!accept(":")) fail("expected ':' in conditional expression");
            auto when_false = parse_expression();
            const auto width = std::max(when_true.width, when_false.width);
            const bool is_signed = when_true.is_signed && when_false.is_signed;
            const auto enum_type = when_true.enum_type == when_false.enum_type ? when_true.enum_type : std::nullopt;
            left = TypedExpression{"conditional", "?:", width, is_signed,
                left.location, {std::move(left), std::move(when_true),
                                std::move(when_false)}, enum_type};
        }
        return left;
    }

    TypedExpression parse_membership(TypedExpression value, const frontend::SourceLocation& location) {
        auto entries = frontend::parse_membership_entries(
            [&](const char* text) { return accept(text); },
            [&](const char* text) {
                if (!accept(text)) fail(std::string("expected '") + text + "' in inside set");
            },
            [&] { return parse_expression(); },
            [&](const char* message) { throw LoweringError(location, message); });
        auto width = value.width;
        auto is_signed = value.is_signed;
        const auto include = [&](const std::optional<TypedExpression>& operand) {
            if (!operand) return;
            width = std::max(width, operand->width);
            is_signed = is_signed && operand->is_signed;
        };
        for (const auto& entry : entries) {
            include(entry.first);
            include(entry.last);
        }
        const auto normalize = [&](TypedExpression& operand) {
            if (has_context_operands(operand)) propagate_context_type(operand, width, is_signed);
            else normalize_expression_context(operand);
            resolve_fill_width(operand, width);
            convert_context_operand(operand, width, is_signed);
        };
        normalize(value);
        const auto compare_value = [&](const char* op, TypedExpression operand) {
            normalize(operand);
            return TypedExpression{"binary", op, 1, false, location, {value, std::move(operand)}};
        };
        std::vector<TypedExpression> matches;
        matches.reserve(entries.size());
        for (auto& entry : entries) {
            if (!entry.range) {
                matches.push_back(compare_value(four_state_ ? "==?" : "==", std::move(*entry.first)));
            } else if (!entry.first) {
                matches.push_back(compare_value("<=", std::move(*entry.last)));
            } else if (!entry.last) {
                matches.push_back(compare_value(">=", std::move(*entry.first)));
            } else {
                matches.push_back({"binary", "&&", 1, false, location,
                    {compare_value(">=", std::move(*entry.first)), compare_value("<=", std::move(*entry.last))}});
            }
        }
        const auto combine = [&](const auto& self, std::size_t first, std::size_t end) -> TypedExpression {
            if (end == first + 1) return std::move(matches[first]);
            const auto middle = first + (end - first) / 2;
            return {"binary", "||", 1, false, location, {self(self, first, middle), self(self, middle, end)}};
        };
        return combine(combine, 0, matches.size());
    }

    TypedExpression parse_unary(bool concat_member = false) {
        if (at("+") || at("-") || at("!") || at("~") ||
            (index_ < end_ && frontend::is_reduction_operator(current().text))) {
            const auto op = advance();
            auto operand = parse_unary();
            const bool logical = op.text == "!" || frontend::is_reduction_operator(op.text);
            return TypedExpression{"unary", op.text,
                logical ? 1 : operand.width,
                !logical && operand.is_signed, op.location,
                {std::move(operand)}};
        }
        return parse_primary(concat_member);
    }

    static void apply_assignment_context(TypedExpression& expression, std::uint64_t width) {
        resolve_fill_width(expression, width);
        if (has_context_operands(expression)) {
            propagate_context_type(expression, std::max(expression.width, width), expression.is_signed);
        } else {
            normalize_expression_context(expression);
        }
    }

public:
    static TIRSignal subprogram_value_type(const frontend::PortSyntax& declaration,
        const std::vector<frontend::Token>& tokens, const std::map<std::string, TIRConstant>& constants,
        bool four_state) {
        if (four_state && declaration.type == frontend::ScalarType::Bit) {
            throw LoweringError(declaration.location, "bit subprogram types require two-state conversion outside this profile",
                frontend::InputDiagnosticKind::Unsupported);
        }
        const std::map<std::string, TIRSignal> no_signals;
        auto type = elaboration::elaborate_subprogram_input(declaration, [&](frontend::ExpressionSpan span) {
            ExpressionParser bound(tokens, span, no_signals, constants, 0);
            return bound.evaluate_constant_integer(bound.parse());
        });
        const auto bind_enum = [&](std::optional<std::string>& id) {
            if (!id || id->compare(0, frontend::generate_enum_prefix.size(), frontend::generate_enum_prefix) != 0)
                return;
            const auto binding = constants.find(*id);
            if (binding != constants.end()) id = binding->second.enum_type;
        };
        bind_enum(type.enum_type);
        for (auto& member : type.packed_members) bind_enum(member.second.enum_type);
        return {type.name, type.width, type.is_signed, "function", type.location,
            type.packed_left_index, type.packed_right_index, std::move(type.packed_members),
            std::move(type.packed_dimensions), type.unpacked_array, std::move(type.enum_type)};
    }

    static TypedExpression subprogram_boundary(TypedExpression expression, const TIRSignal& type) {
        const auto location = expression.location;
        // A call/argument has its declared type even when the caller widens the surrounding expression.
        return {"assignment_resize", "assignment", type.width, type.is_signed, location,
            {std::move(expression)}, type.enum_type};
    }

private:
    static void reject_nested_streaming(const TypedExpression& expression) {
        if (expression.kind == "streaming_pack") {
            throw LoweringError(expression.location,
                "packed streaming requires a fixed-width assignment or function return",
                frontend::InputDiagnosticKind::Unsupported);
        }
        for (const auto& operand : expression.operands) reject_nested_streaming(operand);
    }

    TypedExpression parse_function_call(const frontend::Token& token, const std::string& name, std::size_t start) {
        auto lookup = name;
        if (subprograms_ && !subprograms_->package_name.empty() && name.find("::") == std::string::npos) {
            lookup = std::string(subprograms_->package_name) + "::" + name;
        }
        const GeneratedFunction* generated = nullptr;
        if (subprograms_ && subprograms_->generated_functions && lookup.find("::") == std::string::npos) {
            auto path = subprograms_->generate_path;
            while (!path.empty()) {
                const auto found = subprograms_->generated_functions->find(std::string(path) + "." + lookup);
                if (found != subprograms_->generated_functions->end()) {
                    lookup = found->first;
                    generated = &found->second;
                    break;
                }
                const auto separator = path.rfind('.');
                path = path.substr(0, separator == std::string_view::npos ? 0 : separator);
            }
        }
        if (subprograms_ && !subprograms_->generate_path.empty() &&
            name.find("::") == std::string::npos && (signals_.count(name) || constants_.count(name)) &&
            !(subprogram_expansion_ && subprogram_expansion_->active.count(lookup))) {
            throw LoweringError(token.location, "generate-scope function call conflicts with a value named '" +
                name + "'", frontend::InputDiagnosticKind::Unsupported);
        }
        if (!generated && (!subprograms_ || !subprograms_->functions.count(lookup))) {
            throw LoweringError(token.location, "unsupported function call '" + lookup + "' in this expression",
                frontend::InputDiagnosticKind::Unsupported);
        }
        const auto& function = generated ? generated->syntax : subprograms_->functions.at(lookup);
        const bool in_package = !function.package_name.empty();
        const auto prefix = function.package_name + "::";
        const auto& identity = lookup;
        std::map<std::string, TIRConstant> package_constants;
        if (in_package) {
            for (const auto& [qualified, constant] : subprograms_->constants) {
                if (qualified.find("::") == std::string::npos) continue;
                package_constants.emplace(qualified, constant);
                if (qualified.compare(0, prefix.size(), prefix) == 0) {
                    package_constants.emplace(qualified.substr(prefix.size()), constant);
                }
            }
        }
        const auto& constants = generated ? generated->constants :
            (in_package ? package_constants : subprograms_->constants);
        static const std::map<std::string, frontend::TaskSyntax> no_tasks;
        // Resolve the body and sibling calls at the declaration site.
        // Keep module constants available when a generated function calls a module function.
        const SubprogramScope function_scope{subprograms_->functions, no_tasks, subprograms_->constants,
            function.package_name, dynamic_packed_reads_,
            !in_package && !generated ? subprograms_->module_signals : nullptr, packed_reads_,
            generated ? subprograms_->generated_functions : nullptr,
            generated ? generated->scope_path : std::string_view{}, {}, true};

        SubprogramExpansion local_expansion;
        local_expansion.share_local_values = dynamic_packed_reads_;
        auto& expansion = subprogram_expansion_ ? *subprogram_expansion_ : local_expansion;
        std::map<std::string, TIRSignal> formals;
        std::map<std::string, TypedExpression> arguments;
        for (std::size_t index = 0; index < function.inputs.size(); ++index) {
            if ((index != 0 && !accept(",")) || at(")")) {
                throw LoweringError(token.location, "missing input argument in call to '" + name + "'");
            }
            const auto type = subprogram_value_type(function.inputs[index], tokens_, constants, four_state_);
            auto argument = parse_expression();
            if (has_streaming_pack_) reject_nested_streaming(argument);
            if (type.enum_type && argument.enum_type != type.enum_type) {
                throw LoweringError(argument.location, "function argument '" + type.name +
                    "' requires a value of the same enum type", frontend::InputDiagnosticKind::Unsupported);
            }
            apply_decimal_evaluation_width(argument, type.width);
            apply_assignment_context(argument, type.width);
            argument = subprogram_boundary(std::move(argument), type);
            if (argument_environment_ && subprogram_expansion_ && expansion.share_local_values) {
                // Capture the caller's current value before the callee can
                // duplicate it in both its select predicate and result arms.
                const auto before = expansion.local_values.size();
                auto captured = expansion.share(substitute_process_values(argument, *argument_environment_));
                if (expansion.local_values.size() != before) {
                    expansion.charge(expansion.local_values.back(), token.location);
                    argument = std::move(captured);
                }
            }
            arguments.emplace(type.name, std::move(argument));
            formals.emplace(type.name, type);
        }
        if (!accept(")")) {
            throw LoweringError(token.location, "incorrect input argument count in call to '" + name + "'");
        }
        if (expansion.active.size() >= 64 || !expansion.active.insert(identity).second) {
            throw LoweringError(token.location, "recursive or excessively nested function call '" + identity + "'",
                frontend::InputDiagnosticKind::Unsupported);
        }
        const auto type = subprogram_value_type(function.result, tokens_, constants, four_state_);
        auto body = lower_function_body(function, tokens_, function_scope, constants, expansion, type,
                                        std::move(formals), std::move(arguments), four_state_);
        expansion.charge(body, token.location);
        expansion.active.erase(identity);
        body.location = token.location;
        if (aggregate_types_ && !type.packed_members.empty())
            aggregate_types_->emplace(std::make_pair(start, index_), type);
        body = subprogram_boundary(std::move(body), type);
        if (local_expansion.local_values.empty()) return body;
        TypedExpression scoped{"local_scope", "", body.width, body.is_signed, body.location, {}, body.enum_type};
        scoped.operands.reserve(local_expansion.local_values.size() + 1);
        scoped.operands.push_back(std::move(body));
        for (auto& value : local_expansion.local_values) scoped.operands.push_back(std::move(value));
        return scoped;
    }

    TypedExpression parse_select_index() {
        const auto diagnostic = std::exchange(enum_selection_diagnostic_, nullptr);
        auto index = parse_expression();
        enum_selection_diagnostic_ = diagnostic;
        const auto contains_power = [&](const auto& self, const TypedExpression& value) -> bool {
            return (value.kind == "binary" && value.value == "**") ||
                std::any_of(value.operands.begin(), value.operands.end(),
                    [&](const auto& operand) { return self(self, operand); });
        };
        if (contains_power(contains_power, index)) {
            normalize_expression_context(index);
            fold_selector_power(index);
        }
        return index;
    }

    static void fold_selector_power(TypedExpression& expression) {
        for (auto& operand : expression.operands) fold_selector_power(operand);
        if (expression.kind != "binary" || expression.value != "**") return;
        const auto value = [&] {
            try {
                return evaluate_bound_bits(expression);
            } catch (const LoweringError& error) {
                throw LoweringError(expression.location,
                    std::string("indexed exponentiation requires a known constant result: ") + error.what(),
                    frontend::InputDiagnosticKind::Unsupported);
            }
        }();
        expression.kind = "constant";
        expression.value = std::to_string(expression.width) + "'h" + value.hex();
        expression.operands.clear();
    }

    std::optional<frontend::IndexedPartSelect> parse_indexed_part_select() {
        if (!at("+:") && !at("-:")) return std::nullopt;
        const auto op = advance();
        const auto count = constant_integer(parse_select_index());
        if (count <= 0 || count > static_cast<std::int64_t>(PackedValue::max_width)) {
            throw LoweringError(op.location, "indexed part-select width must be 1.." +
                std::to_string(PackedValue::max_width));
        }
        return frontend::IndexedPartSelect{op.text == "+:", count};
    }

    TypedExpression parse_primary(bool concat_member = false) {
        if (index_ >= end_) fail("expected expression operand");
        const auto token = current();
        if (token.size_cast_prefix && index_ + token.size_cast_prefix < end_) {
            const auto apostrophe = index_ + token.size_cast_prefix;
            ExpressionParser width_parser(tokens_, {index_, apostrophe}, signals_, constants_, 0,
                four_state_, subprograms_, subprogram_expansion_, dynamic_packed_reads_);
            const auto width = width_parser.evaluate_nonnegative_constant(width_parser.parse(), "size cast width");
            if (width == 0 || width > PackedValue::max_width) {
                throw LoweringError(token.location, "size cast width must be in 1.." + std::to_string(PackedValue::max_width));
            }
            index_ = apostrophe;
            if (!accept("'") || !accept("(")) fail("expected size cast operand");
            auto operand = parse_expression();
            if (!accept(")")) fail("expected ')' after size cast operand");
            apply_decimal_evaluation_width(operand, width);
            apply_assignment_context(operand, width);
            const auto is_signed = operand.is_signed;
            return {"assignment_resize", "assignment", width, is_signed, token.location, {std::move(operand)}};
        }
        if (token.kind == frontend::TokenKind::Number) {
            advance();
            if (token.text.find('\'') == std::string::npos) {
                const auto decimal = frontend::decode_unsized_decimal(token.text);
                if (!decimal) {
                    throw LoweringError(token.location,
                        "unsized decimal literal exceeds the supported signed 64-bit range");
                }
                return TypedExpression{"literal", std::to_string(decimal->value),
                    decimal->width, true, token.location, {}};
            }
            const auto width = literal_width(token);
            if (width == 0) {
                throw LoweringError(token.location,
                    "literal width is outside the Phase 0 lowering limit");
            }
            const auto quote = token.text.find('\'');
            bool is_signed = quote == std::string::npos;
            if (quote != std::string::npos && quote + 1 < token.text.size() &&
                (token.text[quote + 1] == 's' || token.text[quote + 1] == 'S')) {
                is_signed = true;
            }
            return TypedExpression{"literal", token.text, width, is_signed,
                                   token.location, {}};
        }
        if (token.kind == frontend::TokenKind::Identifier) {
            advance();
            if (token.text == "$signed" || token.text == "$unsigned") {
                if (!accept("(")) fail("expected '(' after signing conversion");
                auto argument = parse_expression();
                if (!accept(")")) fail("expected ')' after signing conversion argument");
                const auto width = argument.width;
                // Keep the argument self-determined even when the enclosing expression widens.
                return {"assignment_resize", "signing_conversion", width, token.text == "$signed",
                    token.location, {std::move(argument)}};
            }
            if (token.text == "$clog2") {
                if (!accept("(")) fail("expected '(' after $clog2");
                auto argument = parse_expression();
                if (!accept(")")) fail("expected ')' after $clog2 argument");
                normalize_expression_context(argument);
                const auto value = ceiling_log2(evaluate_bound_bits(argument));
                return {"constant", std::to_string(value), 32, true, token.location, {}};
            }
            if (frontend::is_fixed_array_query(token.text)) {
                if (!accept("(")) fail("expected '(' after " + token.text);
                const auto name = frontend::read_scoped_name(tokens_, index_, end_);
                const auto dimension = accept(",") ? constant_integer(parse_expression()) : 1;
                if (!accept(")")) fail("expected ')' after " + token.text + " arguments");
                const auto signal = signals_.find(name);
                const auto constant = constants_.find(name);
                std::optional<std::int32_t> value;
                if (signal != signals_.end() && (constant == constants_.end() || constant->second.kind != "loop")) {
                    const auto& shape = signal->second;
                    std::optional<frontend::PackedBounds> bounds;
                    if (shape.packed_left_index && shape.packed_right_index)
                        bounds.emplace(*shape.packed_left_index, *shape.packed_right_index);
                    if (!shape.unpacked_memory)
                        value = frontend::fixed_array_query(token.text, shape.packed_dimensions, bounds, dimension);
                } else if (constant != constants_.end()) {
                    value = frontend::fixed_array_query(token.text, constant->second.packed_dimensions,
                        constant->second.packed_bounds, dimension);
                }
                if (!value) throw LoweringError(token.location, token.text +
                    " requires a valid constant dimension of a named fixed array or vector",
                    frontend::InputDiagnosticKind::Unsupported);
                return {"constant", std::to_string(*value), 32, true, token.location, {}};
            }
            if (token.text == "$past") {
                if (!accept("(")) {
                    throw LoweringError(token.location,
                        "expected '(' after $past");
                }
                auto operand = parse_expression();
                std::int64_t delay = 1;
                if (accept(",")) {
                    auto delay_expression = parse_expression();
                    delay = constant_integer(delay_expression);
                }
                if (!accept(")")) {
                    throw LoweringError(token.location,
                        "expected ')' after $past arguments");
                }
                if (delay <= 0) {
                    throw LoweringError(token.location,
                        "$past delay must be a positive compile-time constant");
                }
                return TypedExpression{"past", std::to_string(delay),
                    operand.width, operand.is_signed, token.location,
                    {std::move(operand)}};
            }
            const bool bit_vector_function = frontend::is_bit_vector_assertion_function(token.text);
            if (token.text == "$isunknown") {
                if (!four_state_)
                    throw LoweringError(token.location, "$isunknown requires four-state lowering",
                        frontend::InputDiagnosticKind::Unsupported);
                if (!accept("(")) fail("expected '(' after $isunknown");
                auto operand = parse_expression();
                if (!accept(")")) fail("expected ')' after $isunknown operand");
                return {"isunknown", token.text, 1, false, token.location, {std::move(operand)}};
            }
            if (bit_vector_function || frontend::is_sampled_value_function(token.text)) {
                if (!accept("(")) fail("expected '(' after assertion function");
                auto value = parse_expression();
                if (!accept(")")) fail("expected ')' after assertion function operand");
                if (bit_vector_function) return lower_bit_vector_assertion(token, std::move(value));
                const bool edge = token.text == "$rose" || token.text == "$fell";
                if (edge && value.width > 1) {
                    value = select_normalized_bit(std::move(value), 0, token.location);
                }
                TypedExpression previous{"past", "1", value.width, value.is_signed, token.location, {value}};
                if (four_state_) {
                    if (!edge) {
                        return TypedExpression{"binary", token.text == "$stable" ? "===" : "!==",
                            1, false, token.location, {std::move(value), std::move(previous)}};
                    }
                    const auto desired = token.text == "$rose" ? "1'b1" : "1'b0";
                    TypedExpression bit{"literal", desired, 1, false, token.location, {}};
                    TypedExpression now{"binary", "===", 1, false, token.location, {std::move(value), bit}};
                    TypedExpression changed{"binary", "!==", 1, false, token.location,
                        {std::move(previous), std::move(bit)}};
                    return TypedExpression{"binary", "&&", 1, false, token.location,
                        {std::move(now), std::move(changed)}};
                }
                if (!edge) {
                    return TypedExpression{"binary", token.text == "$stable" ? "==" : "!=",
                        1, false, token.location, {std::move(value), std::move(previous)}};
                }
                const bool rising = token.text == "$rose";
                auto high = rising ? std::move(value) : std::move(previous);
                auto low = rising ? std::move(previous) : std::move(value);
                TypedExpression inverted{"unary", "!", 1, false, token.location, {std::move(low)}};
                return TypedExpression{"binary", "&&", 1, false, token.location,
                                       {std::move(high), std::move(inverted)}};
            }
            const auto start = index_ - 1;
            auto position = start;
            auto name = frontend::read_scoped_name(tokens_, position, end_);
            index_ = position;
            if (const auto& cast = token.packed_cast) {
                const auto descriptor = constants_.find(cast->width_constant);
                if (descriptor == constants_.end() || descriptor->second.value <= 0 ||
                    descriptor->second.value > static_cast<std::int64_t>(PackedValue::max_width)) {
                    throw LoweringError(token.location, "cannot resolve the target width of a packed cast");
                }
                if (!accept("'") || !accept("(")) fail("expected packed cast operand");
                auto operand = parse_expression();
                if (!accept(")")) fail("expected ')' after packed cast operand");
                const auto width = static_cast<std::uint64_t>(descriptor->second.value);
                apply_decimal_evaluation_width(operand, width);
                apply_assignment_context(operand, width);
                if (aggregate_types_ && cast->aggregate_type) {
                    auto type = subprogram_value_type(*cast->aggregate_type, tokens_, constants_, four_state_);
                    if (type.width != width) throw LoweringError(token.location, "packed cast layout disagrees with its width");
                    aggregate_types_->emplace(std::make_pair(start, index_), std::move(type));
                }
                return {"assignment_resize", "assignment", width, cast->is_signed, token.location,
                    {std::move(operand)}, descriptor->second.enum_type ? descriptor->second.enum_type : cast->enum_type};
            }
            if (accept("(")) return parse_function_call(token, name, start);
            auto signal = signals_.find(name);
            const auto constant = constants_.find(name);
            const bool hierarchical_read = four_state_ || (dynamic_packed_reads_ && at("."));
            if (hierarchical_read && !resolving_destination_ && signal == signals_.end() &&
                constant == constants_.end() && (at(".") || at("["))) {
                auto path = name;
                for (;;) {
                    if (accept("[")) {
                        const auto index = constant_integer(parse_select_index());
                        if (!accept("]")) fail("expected ']' after static generate index");
                        path += "[" + std::to_string(index) + "]";
                    }
                    if (!at(".") || index_ + 1 >= end_ ||
                        tokens_[index_ + 1].kind != frontend::TokenKind::Identifier) break;
                    path += "." + tokens_[index_ + 1].text;
                    index_ += 2;
                    const auto found = signals_.find(path);
                    if (found != signals_.end()) {
                        signal = found;
                        name = path;
                        break;
                    }
                }
            }
            TypedExpression expression;
            if (signal != signals_.end() && (constant == constants_.end() || constant->second.kind != "loop")) {
                expression = TypedExpression{"signal", name,
                    signal->second.width, signal->second.is_signed,
                    token.location, {}, signal->second.enum_type,
                    signal->second.role == "function_capture"};
            } else if (constant != constants_.end()) {
                expression = TypedExpression{"constant",
                    constant->second.wide_value ?
                        elaboration::packed_literal_text(*constant->second.wide_value, constant->second.is_signed) :
                        elaboration::integral_value_text(constant->second.value, constant->second.is_signed),
                    constant->second.width,
                    constant->second.is_signed, token.location, {}, constant->second.enum_type};
            } else {
                throw LoweringError(token.location,
                    "unresolved expression name '" + name + "'");
            }
            if (expression.kind == "signal" && signal != signals_.end() && signal->second.unpacked_memory) {
                return parse_memory_read(expression, *signal->second.unpacked_memory);
            }
            std::optional<elaboration::PackedMember> member;
            frontend::SourceLocation member_location = token.location;
            std::string field;
            const auto* packed_members = expression.kind == "signal" ? &signal->second.packed_members :
                constant->second.packed_members.get();
            const auto& root_dimensions = expression.kind == "signal" ? signal->second.packed_dimensions :
                constant->second.packed_dimensions;
            const bool unpacked_array = expression.kind == "signal" ? signal->second.unpacked_array :
                constant->second.unpacked_array;
            if (unpacked_array && !at("[")) {
                throw LoweringError(token.location, "constant array access requires an element index");
            }
            while (accept(".")) {
                if ((member && !member->dimensions.empty()) ||
                    (!member && !root_dimensions.empty())) {
                    throw LoweringError(tokens_[index_ - 1].location,
                        "packed array field access requires a complete element selection");
                }
                member_location = current().location;
                if (!field.empty()) field += ".";
                field += advance().text;
                if (!packed_members) {
                    throw LoweringError(member_location, "packed struct field access requires a typed aggregate");
                }
                const auto found = packed_members->find(field);
                if (found == packed_members->end()) {
                    throw LoweringError(member_location, "unknown packed struct field '" + field + "'");
                }
                member = found->second;
            }
            const auto& dimensions = member ? member->dimensions : root_dimensions;
            if (!dimensions.empty() && at("[")) {
                const auto storage_width = member ? member->width : expression.width;
                const auto root_enum = expression.enum_type;
                const bool enum_storage = enum_selection_diagnostic_ && expression.kind == "signal" &&
                    (member ? member->enum_type.has_value() : root_enum.has_value());
                auto selected = lower_packed_dimensions(std::move(expression), dimensions,
                    member ? member->offset : 0, storage_width, unpacked_array,
                    constant != constants_.end() && !member && signal == signals_.end()
                        ? constant->second.array_elements.get() : nullptr, member.has_value());
                if (enum_storage && !(unpacked_array && !member && selected.single_index)) {
                    throw LoweringError(token.location, enum_selection_diagnostic_);
                }
                if (unpacked_array && !member && selected.single_index) selected.expression.enum_type = root_enum;
                if (at(".")) {
                    if (!packed_members) throw LoweringError(current().location, "packed array element has no fields");
                    return lower_array_members(std::move(selected), *packed_members,
                        field, member ? member->offset : 0);
                }
                return std::move(selected.expression);
            }
            while (accept("[")) {
                const auto select_location = tokens_[index_ - 1].location;
                if (enum_selection_diagnostic_ && expression.kind == "signal" &&
                    (member ? member->enum_type : expression.enum_type)) {
                    throw LoweringError(select_location, enum_selection_diagnostic_);
                }
                const bool constant_vector = expression.kind == "constant" && constant != constants_.end();
                if (expression.kind != "signal" && !constant_vector) {
                    throw LoweringError(select_location,
                        "nested or constant-expression selects are outside the Phase 0 subset");
                }
                std::optional<frontend::PackedBounds> bounds;
                if (member) {
                    bounds = member->bounds;
                } else if (constant_vector) {
                    bounds = constant->second.packed_bounds;
                } else if (signal->second.packed_left_index && signal->second.packed_right_index) {
                    bounds.emplace(*signal->second.packed_left_index, *signal->second.packed_right_index);
                }
                if (!bounds) {
                    throw LoweringError(select_location,
                        "bit/part select requires a declared packed vector with known bounds");
                }
                auto index = parse_select_index();
                std::optional<std::int64_t> last;
                if (accept(":")) last = constant_integer(parse_select_index());
                const auto indexed = last ? std::nullopt : parse_indexed_part_select();
                const bool part_select = last.has_value() || indexed.has_value();
                if (!accept("]")) {
                    throw LoweringError(select_location,
                        "expected ']' after select expression");
                }
                const auto select_storage = [&] {
                    return member ? typed_packed_slice(expression, member->offset, member->width,
                        member->is_signed, select_location) : expression;
                };
                const auto indexed_read = [&] {
                    if (member && resolving_destination_) {
                        throw LoweringError(select_location, "packed struct field destination requires a constant select",
                            frontend::InputDiagnosticKind::Unsupported);
                    }
                    return lower_four_state_indexed_read(select_storage(), std::move(index),
                        *bounds, indexed, select_location);
                };
                if (four_state_ && indexed && !resolving_destination_) return indexed_read();
                frontend::PackedSelection selected{};
                const auto width = member ? member->width : expression.width;
                try {
                    const auto first = constant_integer(index);
                    selected = indexed ? frontend::resolve_indexed_part_select(*bounds, width, first, *indexed) :
                        frontend::resolve_packed_select(*bounds, width, first, last);
                } catch (const LoweringError&) {
                    if (four_state_ && !part_select) return indexed_read();
                    if (runtime_packed_reads() && indexed && !resolving_destination_)
                        return lower_variable_indexed_part(select_storage(), std::move(index), *bounds,
                            *indexed, select_location);
                    if (runtime_packed_reads() && !part_select && (!member || !resolving_destination_))
                        return lower_variable_packed_bit(select_storage(), std::move(index), *bounds, select_location);
                    throw;
                } catch (const std::invalid_argument& error) {
                    if (packed_reads_ == PackedReadEncoding::Product && !resolving_destination_) {
                        const auto base = constant_integer(index);
                        if (last) return lower_fixed_range_read(select_storage(), *bounds, base, *last, select_location);
                        return lower_static_indexed_read(select_storage(), *bounds, base,
                            indexed.value_or(frontend::IndexedPartSelect{true, 1}), select_location, 1);
                    }
                    if ((four_state_ || dynamic_packed_reads_) && member && last && !resolving_destination_) {
                        return lower_fixed_range_read(select_storage(), *bounds,
                            constant_integer(index), *last, select_location);
                    }
                    if (dynamic_packed_reads_ && member && indexed && !resolving_destination_) {
                        return lower_variable_indexed_part(select_storage(), std::move(index), *bounds,
                            *indexed, select_location);
                    }
                    if (four_state_ && !part_select) return indexed_read();
                    if (dynamic_packed_reads_ && !part_select && (!member || !resolving_destination_))
                        return lower_variable_packed_bit(select_storage(), std::move(index), *bounds, select_location);
                    throw LoweringError(select_location, error.what());
                }
                if (constant_vector) {
                    const auto packed = constant->second.wide_value ? *constant->second.wide_value :
                        PackedValue(constant->second.width, static_cast<std::uint64_t>(constant->second.value));
                    const auto bits = packed.slice(selected.offset + (member ? member->offset : 0), selected.width);
                    expression = TypedExpression{"constant", bits.width() <= 64 ? std::to_string(bits.to_uint64()) :
                        elaboration::packed_literal_text(bits), selected.width, false, select_location, {}};
                    member.reset();
                    if (index_ < end_ && current().text == "[") {
                        throw LoweringError(current().location, "nested selects are outside the Phase 0 subset");
                    }
                    continue;
                }
                if (member) {
                    selected.offset += member->offset;
                    member.reset();
                }
                TypedExpression source_position{"constant",
                    std::to_string(selected.offset), 32, false,
                    select_location, {}};
                std::vector<TypedExpression> operands;
                operands.push_back(std::move(expression));
                operands.push_back(std::move(source_position));
                expression = TypedExpression{"select", part_select ? "part" : "bit", selected.width, false,
                    select_location, std::move(operands)};
            }
            if (member) {
                return TypedExpression{"select", member->width == 1 ? "bit" : "part",
                    member->width, member->is_signed, member_location,
                    {std::move(expression), {"constant", std::to_string(member->offset), 32, false,
                        member_location, {}}}, member->enum_type};
            }
            return expression;
        }
        if (accept("(")) {
            auto expression = parse_expression();
            if (!accept(")")) fail("expected ')' after expression");
            return expression;
        }
        if (accept("{")) {
            const auto location = tokens_[index_ - 1].location;
            if (at("<<") || at(">>")) return parse_streaming_pack(location);
            std::vector<TypedExpression> operands;
            std::uint64_t width = 0;
            auto item = parse_expression(0, true);
            if (at("{")) {
                std::int64_t count;
                try {
                    count = constant_integer(item);
                } catch (const LoweringError&) {
                    throw LoweringError(item.location, "replication count must be a statically resolved integral constant",
                                        frontend::InputDiagnosticKind::Unsupported);
                }
                auto body = parse_primary();
                if (count < 0 || body.width == 0 || static_cast<std::uint64_t>(count) > PackedValue::max_width / body.width) {
                    throw LoweringError(location,
                        "replication requires a positive count and a result within the packed profile limit");
                }
                if (!accept("}")) fail("expected '}' after replication");
                if (count == 0 && (!concat_member || (!at(",") && !at("}")))) {
                    throw LoweringError(location, "replication requires a positive count outside a concatenation operand");
                }
                width = static_cast<std::uint64_t>(count) * body.width;
                operands.assign(static_cast<std::size_t>(count), body);
                return TypedExpression{"concatenation", "{}", width, false, location, std::move(operands)};
            }
            for (;;) {
                if (is_unsized_decimal_literal(item)) {
                    throw LoweringError(item.location,
                        "unsized decimal concatenation member requires an explicit width");
                }
                if (width > std::numeric_limits<std::uint64_t>::max() - item.width) {
                    throw LoweringError(location,
                        "concatenation width overflows the lowering limit");
                }
                width += item.width;
                if (item.width != 0) operands.push_back(std::move(item));
                if (!accept(",")) break;
                item = parse_expression(0, true);
            }
            if (!accept("}")) fail("expected '}' after concatenation");
            if (width == 0) throw LoweringError(location, "concatenation requires at least one nonempty operand");
            return TypedExpression{"concatenation", "{}", width, false,
                                   location, std::move(operands)};
        }
        throw LoweringError(token.location,
            "unsupported expression operand '" + token.text + "'");
    }

    TypedExpression parse_streaming_pack(const frontend::SourceLocation& location) {
        has_streaming_pack_ = true;
        const bool reverse = advance().text == "<<";
        const auto slice = at("{") ? 1 : constant_integer(parse_expression());
        if (slice <= 0) throw LoweringError(location, "streaming slice size must be positive");
        if (!accept("{")) fail("expected '{' before streaming operands");
        TypedExpression stream{"concatenation", "{}", 0, false, location, {}};
        do {
            auto operand = parse_expression(0, true);
            if (operand.kind == "streaming_pack") operand.kind = "concatenation";
            reject_nested_streaming(operand);
            if (operand.width == 0 || operand.width > PackedValue::max_width - stream.width ||
                is_unsized_decimal_literal(operand)) {
                throw LoweringError(operand.location, "streaming requires fixed, explicitly sized packed operands");
            }
            normalize_expression_context(operand);
            stream.width += operand.width;
            stream.operands.push_back(std::move(operand));
        } while (accept(","));
        if (!accept("}") || !accept("}")) fail("expected '}}' after streaming operands");
        if (!reverse || static_cast<std::uint64_t>(slice) >= stream.width) {
            stream.kind = "streaming_pack";
            return stream;
        }
        TypedExpression reordered{"streaming_pack", "{}", stream.width, false, location, {}};
        for (std::uint64_t offset = 0; offset < stream.width;) {
            const auto width = std::min(static_cast<std::uint64_t>(slice), stream.width - offset);
            reordered.operands.push_back(process_slice(stream, offset, width, location));
            offset += width;
        }
        return reordered;
    }

    TypedExpression lower_fixed_range_read(TypedExpression storage,
            const frontend::PackedBounds& bounds, std::int64_t first, std::int64_t last,
            const frontend::SourceLocation& location, std::uint64_t stride = 1) const {
        if ((bounds.first >= bounds.second && first < last) ||
            (bounds.first < bounds.second && first > last)) {
            throw LoweringError(location, "part-select direction must match the declared packed range");
        }
        const auto low = std::min(first, last);
        const auto high = std::max(first, last);
        const auto distance = static_cast<std::uint64_t>(high) - static_cast<std::uint64_t>(low);
        if (distance >= PackedValue::max_width / stride) {
            throw LoweringError(location, "fixed part-select width exceeds the packed profile limit",
                                frontend::InputDiagnosticKind::Unsupported);
        }
        const frontend::IndexedPartSelect range{true, static_cast<std::int64_t>(distance + 1)};
        if (packed_reads_ == PackedReadEncoding::Product)
            return lower_static_indexed_read(storage, bounds, low, range, location, stride);
        TypedExpression base{"constant", std::to_string(low), 64, true, location, {}};
        return read_indexed_range(std::move(storage), std::move(base), bounds, range, stride, location);
    }

    TypedExpression lower_static_indexed_read(const TypedExpression& storage,
            const frontend::PackedBounds& bounds, std::int64_t base, const frontend::IndexedPartSelect& range,
            const frontend::SourceLocation& location, std::uint64_t stride) const {
        const auto count = static_cast<std::uint64_t>(range.count);
        const auto span = range.count - 1;
        const bool descending = bounds.first >= bounds.second;
        const auto [low, high] = std::minmax(bounds.first, bounds.second);
        std::uint64_t first_lane = 0, first_bit = 0, overlap = 0;
        for (std::uint64_t lane = 0; lane < count; ++lane) {
            const auto from_low = static_cast<std::int64_t>(descending ? lane : count - 1 - lane);
            const auto delta = from_low - (range.increasing ? 0 : span);
            if ((delta > 0 && base > std::numeric_limits<std::int64_t>::max() - delta) ||
                (delta < 0 && base < std::numeric_limits<std::int64_t>::min() - delta)) continue;
            const auto label = base + delta;
            if (label < low || label > high) continue;
            if (overlap++ == 0) {
                first_lane = lane;
                first_bit = (descending ? label - bounds.second : bounds.second - label) * stride;
            }
        }
        const auto invalid = [&](std::uint64_t from, std::uint64_t length) {
            const auto key = invalid_packed_key(location) + ":" + std::to_string(base) + ":" + std::to_string(from);
            return TypedExpression{"packed_invalid", key, length * stride, false, location, {}};
        };
        if (!overlap) return invalid(0, count);
        std::vector<TypedExpression> parts;
        const auto end = first_lane + overlap;
        if (end < count) parts.push_back(invalid(end, count - end));
        parts.push_back(typed_packed_slice(storage, first_bit, overlap * stride, false, location));
        if (first_lane) parts.push_back(invalid(0, first_lane));
        return {"concatenation", "{}", count * stride, false, location, std::move(parts)};
    }

    struct PackedElementSelection {
        TypedExpression expression;
        bool complete_element;
        bool single_index = false;
    };

    static TypedExpression typed_packed_slice(TypedExpression value, std::uint64_t offset,
            std::uint64_t width, bool is_signed, const frontend::SourceLocation& location) {
        if (value.kind == "select" && value.operands.front().kind == "signal") {
            offset += std::stoull(value.operands[1].value);
            auto base = std::move(value.operands.front());
            value = std::move(base);
        }
        if (value.kind == "signal") {
            return {"select", width == 1 ? "bit" : "part", width, is_signed, location,
                {std::move(value), {"constant", std::to_string(offset), 32, false, location, {}}}};
        }
        auto selected = process_slice(value, offset, width, location);
        convert_context_operand(selected, width, is_signed);
        return selected;
    }

    TypedExpression lower_array_members(PackedElementSelection selected,
            const elaboration::PackedMembers& members, std::string path, std::uint64_t base_offset) {
        while (accept(".")) {
            const auto location = current().location;
            if (!selected.complete_element || current().kind != frontend::TokenKind::Identifier) {
                throw LoweringError(location, "packed array field access requires a complete element selection");
            }
            if (!path.empty()) path += ".";
            path += advance().text;
            const auto member = members.find(path);
            if (member == members.end()) throw LoweringError(location, "unknown packed struct field '" + path + "'");
            const auto& field = member->second;
            const auto relative_offset = field.offset - base_offset;
            base_offset = field.offset;
            if (enum_selection_diagnostic_ && field.enum_type && at("[")) {
                throw LoweringError(location, enum_selection_diagnostic_);
            }
            if (!at("[")) {
                selected = {typed_packed_slice(std::move(selected.expression), relative_offset,
                    field.width, field.is_signed, location), field.dimensions.empty()};
                selected.expression.enum_type = field.enum_type;
            } else if (!field.dimensions.empty()) {
                selected = lower_packed_dimensions(std::move(selected.expression),
                    field.dimensions, relative_offset, field.width, false, nullptr, true);
            } else if (field.bounds) {
                selected = lower_packed_dimensions(std::move(selected.expression),
                    {{*field.bounds, false}}, relative_offset, field.width, false, nullptr, true);
            } else {
                throw LoweringError(location, "select requires a field with declared packed bounds");
            }
        }
        return std::move(selected.expression);
    }

    static TypedExpression table_element(const PackedValue& bits, const frontend::SourceLocation& location) {
        return {"constant", elaboration::packed_literal_text(bits), bits.width(), false, location, {}};
    }

    TypedExpression lower_four_state_indexed_read(TypedExpression storage, TypedExpression index,
            const frontend::PackedBounds& bounds, const std::optional<frontend::IndexedPartSelect>& selection,
            const frontend::SourceLocation& location, std::uint64_t stride = 1) const {
        if (index_ < end_ && current().text == "[") {
            throw LoweringError(location, "nested variable selects are outside the four-state subset");
        }
        normalize_expression_context(index);
        const auto bound = [&](std::int64_t label) {
            return TypedExpression{"constant", std::to_string(label), 64, true, location, {}};
        };
        const auto count = selection ? static_cast<std::uint64_t>(selection->count) : 1;
        if (count > PackedValue::max_width / stride) {
            throw LoweringError(location, "indexed part-select width exceeds the packed profile limit",
                                frontend::InputDiagnosticKind::Unsupported);
        }
        TypedExpression result{selection ? "indexed_part" : "indexed_bit",
            selection ? (selection->increasing ? "+:" : "-:") : "packed",
            count * stride, false, location,
            {std::move(storage), std::move(index), bound(bounds.first), bound(bounds.second)}};
        if (stride > 1) result.operands.push_back(bound(static_cast<std::int64_t>(stride)));
        return result;
    }

    PackedElementSelection lower_packed_dimensions(TypedExpression storage,
            const std::vector<frontend::PackedDimension>& dimensions, std::uint64_t offset,
            std::uint64_t width, bool unpacked_array = false,
            const std::vector<PackedValue>* table = nullptr, bool member_field = false) {
        const auto initial_location = current().location;
        auto dimension = dimensions.begin();
        bool selected_range = false;
        bool is_signed = false;
        for (; accept("["); ++dimension) {
            const auto location = tokens_[index_ - 1].location;
            if (dimension == dimensions.end()) {
                throw LoweringError(location, "too many indices for the declared packed dimensions");
            }
            const auto count = frontend::packed_extent(dimension->bounds);
            const auto stride = width / count;
            auto index = parse_select_index();
            std::optional<std::int64_t> last;
            if (accept(":")) last = constant_integer(parse_select_index());
            const auto indexed = last ? std::nullopt : parse_indexed_part_select();
            selected_range = last.has_value() || indexed.has_value();
            if (!accept("]")) fail("expected ']' after packed dimension index");
            if (unpacked_array && dimension == dimensions.begin() && selected_range) {
                throw LoweringError(location, "constant array access requires a single element index");
            }
            is_signed = !selected_range && dimension->signed_element;
            if (selected_range && at("[")) {
                throw LoweringError(location, "a packed dimension range must be the final selection");
            }
            const bool four_state_element = four_state_ && !resolving_destination_ && !selected_range;
            const auto* elements = dimension == dimensions.begin() ? table : nullptr;
            const bool indexed_vector = indexed && !elements && !resolving_destination_;
            std::optional<std::int64_t> first;
            try {
                first = constant_integer(index);
            } catch (const LoweringError&) {
                if (!four_state_element && !(indexed_vector && four_state_) &&
                    (!runtime_packed_reads() || (selected_range && !indexed_vector))) throw;
            }
            if (!first && indexed_vector) {
                auto result = read_indexed_range(process_slice(storage, offset, width, location), std::move(index),
                    dimension->bounds, *indexed, stride, location);
                return {std::move(result), false};
            }
            if (!first) {
                auto selected = elements ? storage : process_slice(storage, offset, width, location);
                if (four_state_element) {
                    normalize_expression_context(index);
                    const auto bound = [&](std::int64_t value) {
                        return TypedExpression{"constant", std::to_string(value), 64, true, location, {}};
                    };
                    storage = {"indexed_element", "packed", stride, is_signed, location,
                        {std::move(selected), std::move(index), bound(dimension->bounds.first),
                            bound(dimension->bounds.second)}};
                } else {
                    storage = lower_variable_packed_bit(selected, std::move(index), dimension->bounds, location, stride,
                                                       elements);
                }
                offset = 0;
                width = stride;
                continue;
            }
            try {
                const auto selected = indexed ?
                    frontend::resolve_indexed_part_select(dimension->bounds, count, *first, *indexed) :
                    frontend::resolve_packed_select(dimension->bounds, count, *first, last);
                if (elements) {
                    storage = table_element(elements->at(count - 1 - selected.offset), location);
                } else {
                    offset += selected.offset * stride;
                }
                width = selected.width * stride;
            } catch (const std::invalid_argument& error) {
                if (packed_reads_ == PackedReadEncoding::Product && !resolving_destination_ &&
                    !unpacked_array && !elements) {
                    if (indexed && static_cast<std::uint64_t>(indexed->count) > PackedValue::max_width / stride) {
                        throw LoweringError(location, "indexed part-select width exceeds the packed profile limit",
                            frontend::InputDiagnosticKind::Unsupported);
                    }
                    const auto selected = process_slice(storage, offset, width, location);
                    if (last) {
                        return {lower_fixed_range_read(selected, dimension->bounds, *first, *last, location, stride), false};
                    }
                    auto value = lower_static_indexed_read(selected, dimension->bounds, *first,
                        indexed.value_or(frontend::IndexedPartSelect{true, 1}), location, stride);
                    if (indexed) return {std::move(value), false};
                    storage = std::move(value);
                    offset = 0;
                    width = stride;
                    continue;
                }
                if ((four_state_ || dynamic_packed_reads_) && member_field && last && !resolving_destination_) {
                    return {lower_fixed_range_read(process_slice(storage, offset, width, location),
                        dimension->bounds, *first, *last, location, stride), false};
                }
                if (indexed_vector && (four_state_ || (dynamic_packed_reads_ && member_field))) {
                    return {read_indexed_range(process_slice(storage, offset, width, location),
                        std::move(index), dimension->bounds, *indexed, stride, location), false};
                }
                if (four_state_element) {
                    storage = {"literal", "'x", stride, is_signed, location, {}};
                    offset = 0;
                    width = stride;
                    continue;
                }
                if (!dynamic_packed_reads_ || selected_range) throw LoweringError(location, error.what());
                std::vector<TypedExpression> identity{std::move(index)};
                if (!elements) identity.push_back(std::move(storage));
                storage = {"packed_invalid", location.file + ":" + std::to_string(index_), stride,
                    false, location, std::move(identity)};
                offset = 0;
                width = stride;
            }
        }
        return {typed_packed_slice(std::move(storage), offset, width, is_signed, initial_location),
                dimension == dimensions.end() && !selected_range,
                dimension - dimensions.begin() == 1 && !selected_range};
    }

    TypedExpression lower_variable_packed_bit(const TypedExpression& storage, TypedExpression index,
            const frontend::PackedBounds& bounds, const frontend::SourceLocation& location,
            std::uint64_t element_width = 1, const std::vector<PackedValue>* table = nullptr) const {
        if (packed_reads_ != PackedReadEncoding::Product)
            return lower_known_packed_index(storage, std::move(index), bounds, location, element_width, table);
        auto selected = lower_known_packed_index(storage, index, bounds, location, element_width, table);
        // The flattened combinational drivers are needed to check a named index.
        return {"packed_indexed_read", invalid_packed_key(location) + ":unknown-index", element_width,
            false, location, {std::move(index), std::move(selected)}};
    }

    TypedExpression lower_known_packed_index(const TypedExpression& storage, TypedExpression index,
            const frontend::PackedBounds& bounds, const frontend::SourceLocation& location,
            std::uint64_t element_width, const std::vector<PackedValue>* table,
            bool compact_lanes = false) const {
        normalize_expression_context(index);
        const auto [lower, upper] = std::minmax(bounds.first, bounds.second);
        // An exact unsigned selector covers every element in this range.
        // Keep the packed read as a shift and fixed slice when it would
        // otherwise replicate a large candidate tree at every loop iteration.
        const bool complete_domain = !table && !index.is_signed && index.width != 0 && index.width <= 12 && lower == 0 &&
            static_cast<std::uint64_t>(upper) + 1 == (std::uint64_t{1} << index.width) &&
            storage.width == (static_cast<std::uint64_t>(upper) + 1) * element_width;
        if (packed_reads_ != PackedReadEncoding::Legacy && packed_reads_ != PackedReadEncoding::LegacyAligned &&
            complete_domain) {
            return {"packed_element", bounds.first < bounds.second ? "ascending" : "descending",
                element_width, false, location, {storage, std::move(index)}};
        }
        if (compact_loop_reads_ && complete_domain) {
            if (bounds.first < bounds.second) {
                index = {"unary", "~", index.width, false, location, {std::move(index)}};
            }
            if (element_width > 1) {
                auto max_offset = static_cast<std::uint64_t>(upper) * element_width;
                std::uint64_t width = 0;
                for (; max_offset != 0; max_offset >>= 1) ++width;
                index = resize_assignment(std::move(index), width, false);
                index = {"binary", "*", width, false, location, {std::move(index),
                    {"constant", std::to_string(element_width), width, false, location, {}}}};
            }
            const TypedExpression shifted{"binary", ">>", storage.width, storage.is_signed,
                location, {storage, std::move(index)}};
            return process_slice(shifted, 0, element_width, location);
        }
        std::optional<std::int64_t> index_min;
        std::optional<std::int64_t> index_max;
        if (index.is_signed && index.width <= 64) {
            const auto limit = std::uint64_t{1} << (index.width - 1);
            index_max = static_cast<std::int64_t>(limit - 1);
            index_min = -*index_max - 1;
        } else if (!index.is_signed) {
            index_min = 0;
            if (index.width < 64)
                index_max = static_cast<std::int64_t>((std::uint64_t{1} << index.width) - 1);
        }
        const auto first = index_min ? std::max(lower, *index_min) : lower;
        const auto last = index_max ? std::min(upper, *index_max) : upper;
        const auto invalid = [&] {
            std::vector<TypedExpression> identity{index};
            if (!table) identity.push_back(storage);
            return TypedExpression{"packed_invalid",
                invalid_packed_key(location), element_width, false, location, std::move(identity)};
        };
        if (first > last) return invalid();

        const auto compare = [&](const char* op, std::int64_t label) {
            return TypedExpression{"binary", op, 1, false, location,
                {index, {"constant", std::to_string(label), index.width, index.is_signed, location, {}}}};
        };
        const auto branch = [&](TypedExpression condition, TypedExpression when_true,
                                TypedExpression when_false) {
            return TypedExpression{"conditional", "?:", element_width, false, location,
                {std::move(condition), std::move(when_true), std::move(when_false)}};
        };
        const auto select = [&](const auto& self, std::int64_t low, std::int64_t high) -> TypedExpression {
            if (low == high) {
                const auto offset = bounds.first <= bounds.second
                    ? bounds.second - low : low - bounds.second;
                if (table) return table_element(table->at(table->size() - 1 - offset), location);
                return process_slice(storage, static_cast<std::uint64_t>(offset) * element_width, element_width, location);
            }
            // The range is already clipped to the declared packed width.
            const auto middle = low + (high - low) / 2;
            return branch(compare("<=", middle), self(self, low, middle), self(self, middle + 1, high));
        };
        auto value = [&] {
            const auto count = frontend::packed_extent(bounds);
            if (table || (!compact_lanes && packed_reads_ != PackedReadEncoding::Checked &&
                          packed_reads_ != PackedReadEncoding::CheckedAligned) ||
                count != storage.width / element_width ||
                storage.width % element_width != 0 || count <= 1) {
                return select(select, first, last);
            }
            std::uint64_t lane_bits = 0;
            for (auto last_lane = count - 1; last_lane != 0; last_lane >>= 1) ++lane_bits;
            // The bounds guards below validate the full source index. The lane
            // address needs only its low bits, even for negative declared bounds.
            auto address = resize_assignment(index, lane_bits, false);
            convert_context_operand(address, lane_bits, false);
            if (bounds.first < bounds.second || bounds.second != 0) {
                TypedExpression right{"constant", std::to_string(bounds.second), lane_bits, false, location, {}};
                if (bounds.first < bounds.second) std::swap(address, right);
                address = {"binary", "-", lane_bits, false, location, {std::move(address), std::move(right)}};
            }
            return TypedExpression{"packed_element", "offset", element_width, false, location,
                {storage, std::move(address)}};
        }();
        if (!index_min || first > *index_min) value = branch(compare(">=", first), std::move(value), invalid());
        if (!index_max || last < *index_max) value = branch(compare("<=", last), std::move(value), invalid());
        return value;
    }

    TypedExpression lower_variable_indexed_part(const TypedExpression& storage, TypedExpression base,
            const frontend::PackedBounds& bounds, const frontend::IndexedPartSelect& selection,
            const frontend::SourceLocation& location, std::uint64_t stride = 1) const {
        if (index_ < end_ && current().text == "[") {
            throw LoweringError(location, "nested runtime indexed part-selects are outside this profile",
                frontend::InputDiagnosticKind::Unsupported);
        }
        const auto width = static_cast<std::uint64_t>(selection.count);
        if (width > PackedValue::max_width / stride) {
            throw LoweringError(location, "indexed part-select width exceeds the packed profile limit",
                frontend::InputDiagnosticKind::Unsupported);
        }
        normalize_expression_context(base);
        if (width == 1) return lower_variable_packed_bit(storage, std::move(base), bounds, location, stride);
        if (uses_aligned_packed_reads(packed_reads_) && !resolving_destination_ && stride == 1 && selection.increasing &&
            bounds.second == 0 && bounds.first >= 0 && static_cast<std::uint64_t>(bounds.first) + 1 == storage.width &&
            (width & (width - 1)) == 0 && storage.width % width == 0 &&
            base.kind == "binary" && base.value == "*") {
            const auto aligned_factor = [&](const TypedExpression& operand) {
                try {
                    return static_cast<std::uint64_t>(constant_integer(operand)) % width == 0;
                } catch (const LoweringError&) {
                    return false;
                }
            };
            if (std::any_of(base.operands.begin(), base.operands.end(), aligned_factor)) {
                std::uint64_t shift = 0;
                for (auto lanes = width; lanes > 1; lanes >>= 1) ++shift;
                // Divide the evaluated bit address, retaining SV multiplication width and signedness.
                // Each aligned lane is either wholly in range or wholly invalid.
                const auto address_width = base.width;
                const auto address_signed = base.is_signed;
                TypedExpression lane{"binary", address_signed ? ">>>" : ">>", address_width, address_signed,
                    location, {std::move(base), {"constant", std::to_string(shift), 32, false, location, {}}}};
                return lower_known_packed_index(storage, std::move(lane),
                    {static_cast<std::int64_t>(storage.width / width - 1), 0}, location, width, nullptr, true);
            }
        }
        // Keep label arithmetic independent of the width and signedness of the
        // base expression. A label just outside either end must not wrap back.
        if (base.width > PackedValue::max_width - 2) {
            throw LoweringError(location, "runtime indexed part-select base leaves no room for widened index arithmetic",
                frontend::InputDiagnosticKind::Unsupported);
        }
        std::uint64_t span_bits = 0;
        for (auto span = width - 1; span != 0; span >>= 1) ++span_bits;
        const auto arithmetic_width = std::max(base.width, span_bits) + 2;
        base = resize_assignment(std::move(base), arithmetic_width, true);
        std::vector<TypedExpression> bits;
        bits.reserve(width);
        const bool descending = bounds.first >= bounds.second;
        for (auto bit = width; bit > 0; --bit) {
            const auto from_low_label = static_cast<std::int64_t>(descending ? bit - 1 : width - bit);
            const auto delta = from_low_label - (selection.increasing ? 0 : static_cast<std::int64_t>(width - 1));
            auto label = base;
            if (delta != 0) {
                label = {"binary", "+", arithmetic_width, true, location,
                    {base, {"constant", std::to_string(delta), arithmetic_width, true, location, {}}}};
            }
            // Each out-of-range bit uses the same unconstrained semantics as
            // a variable bit read. In-range bits remain determined by storage.
            bits.push_back(lower_variable_packed_bit(storage, std::move(label), bounds, location, stride));
        }
        return {"concatenation", "{}", width * stride, false, location, std::move(bits)};
    }

    TypedExpression parse_memory_read(const TypedExpression& storage, const UnpackedMemoryShape& shape) {
        const auto source_index = index_;
        if (!accept("[")) fail("unpacked memory access requires an element index");
        auto address = parse_select_index();
        if (!accept("]")) fail("expected ']' after memory element index");
        normalize_expression_context(address);
        const auto& location = storage.location;
        const auto read = [&](std::int64_t element) {
            auto value = process_slice(storage, (element - shape.first) * shape.element_width,
                                       shape.element_width, location);
            value.is_signed = shape.element_signed;
            return value;
        };
        auto fallback = TypedExpression{"memory_invalid", storage.value + "." + std::to_string(source_index),
            shape.element_width, shape.element_signed, location, {address}};
        if (!try_memory_constant(address, shape, fallback, read)) {
            for (auto element = shape.first;; ++element) {
                const auto enable = memory_index_matches(address, element, location);
                if (enable.kind != "literal") {
                    fallback = {"conditional", "?:", shape.element_width, shape.element_signed, location,
                        {enable, read(element), std::move(fallback)}};
                }
                if (element == shape.last) break;
            }
        }
        if (accept("[")) {
            const auto select_location = tokens_[index_ - 1].location;
            if (!shape.element_packed_bounds) {
                throw LoweringError(select_location,
                    "packed select requires a declared packed vector element",
                    frontend::InputDiagnosticKind::Unsupported);
            }
            auto index = parse_select_index();
            std::optional<std::int64_t> last;
            if (accept(":")) last = constant_integer(parse_select_index());
            const auto indexed = last ? std::nullopt : parse_indexed_part_select();
            if (!accept("]")) {
                throw LoweringError(select_location, "expected ']' after packed memory-element select");
            }
            std::int64_t first;
            try {
                first = constant_integer(index);
            } catch (const LoweringError&) {
                if (last || !runtime_packed_reads()) throw;
                return lower_variable_indexed_part(fallback, std::move(index), *shape.element_packed_bounds,
                    indexed.value_or(frontend::IndexedPartSelect{true, 1}), select_location);
            }
            const auto& bounds = *shape.element_packed_bounds;
            try {
                const auto selected = indexed
                    ? frontend::resolve_indexed_part_select(bounds, shape.element_width, first, *indexed)
                    : frontend::resolve_packed_select(bounds, shape.element_width, first, last);
                fallback = process_slice(fallback, selected.offset, selected.width, select_location);
            } catch (const std::invalid_argument& error) {
                if (!runtime_packed_reads()) throw LoweringError(select_location, error.what());
                if (last) {
                    fallback = lower_fixed_range_read(std::move(fallback), bounds, first, *last, select_location);
                } else {
                    fallback = lower_static_indexed_read(fallback, bounds, first,
                        indexed.value_or(frontend::IndexedPartSelect{true, 1}), select_location, 1);
                }
            }
        }
        if (at("[")) {
            throw LoweringError(current().location,
                "multiple packed selects after an unpacked memory index are outside the event-memory profile",
                frontend::InputDiagnosticKind::Unsupported);
        }
        return fallback;
    }

    template<typename Read>
    bool try_memory_constant(const TypedExpression& address, const UnpackedMemoryShape& shape,
                             TypedExpression& fallback, const Read& read) const {
        std::int64_t index;
        try {
            index = constant_integer(address);
        } catch (const LoweringError&) {
            return false;
        }
        if (index >= shape.first && index <= shape.last) fallback = read(index);
        return true;
    }

    static PackedValue evaluate_bound_bits(const TypedExpression& expression) {
        const auto width = expression.width;
        if (width == 0 || width > PackedValue::max_width) {
            throw LoweringError(expression.location, "constant bound exceeds the packed width limit");
        }
        const auto result = [&](std::uint64_t value) { return PackedValue(width, value); };
        if (expression.kind == "concatenation") {
            auto packed = result(0);
            for (const auto& operand : expression.operands) {
                if (is_unsized_decimal_literal(operand)) {
                    throw LoweringError(operand.location,
                        "unsized decimal concatenation member requires an explicit width");
                }
                packed = packed.shifted(operand.width, true) |
                    evaluate_bound_bits(operand).resized(width);
            }
            return packed;
        }
        if (expression.kind == "assignment_resize" && expression.operands.size() == 1) {
            const auto& operand = expression.operands.front();
            return evaluate_bound_bits(operand).resized(width, operand.is_signed);
        }
        if (expression.kind == "select" && expression.operands.size() == 2) {
            const auto bits = evaluate_bound_bits(expression.operands[0]);
            const auto offset = evaluate_bound_bits(expression.operands[1]);
            if (!offset.fits(64) || offset.to_uint64() > bits.width() ||
                width > bits.width() - offset.to_uint64()) {
                throw LoweringError(expression.location, "constant select is outside its normalized packed width");
            }
            return bits.slice(static_cast<std::size_t>(offset.to_uint64()), width);
        }
        const auto& op = expression.value;
        if (expression.kind == "bit_vector_function") {
            const auto count = evaluate_bound_bits(expression.operands.front()).count_ones();
            if (op == "$countones") return result(count);
            return result(op == "$onehot" ? count == 1 : count <= 1);
        }
        const auto operand_bits = [&](const TypedExpression& operand) {
            return evaluate_bound_bits(operand).resized(width, expression.is_signed);
        };
        if (is_conditional(expression)) {
            const bool condition = evaluate_bound_bits(expression.operands[0]).any();
            return operand_bits(expression.operands[condition ? 1 : 2]);
        }
        if (expression.kind == "unary" && expression.operands.size() == 1) {
            if (op == "!") return result(!evaluate_bound_bits(expression.operands.front()).any());
            if (frontend::is_reduction_operator(op)) {
                return result(evaluate_bound_bits(expression.operands.front()).reduce(op));
            }
            const auto value = operand_bits(expression.operands.front());
            if (op == "+") return value;
            if (op == "-") return result(0).add(value, true);
            if (op == "~") return ~value;
        }
        if (expression.kind == "binary" && expression.operands.size() == 2) {
            const auto& left = expression.operands[0];
            const auto& right = expression.operands[1];
            if (op == "&&" || op == "||") {
                const bool a = evaluate_bound_bits(left).any();
                const bool b = evaluate_bound_bits(right).any();
                return result(op == "&&" ? a && b : a || b);
            }
            if (is_comparison(expression)) {
                const auto comparison_width = std::max(left.width, right.width);
                const bool is_signed = left.is_signed && right.is_signed;
                const auto a = evaluate_bound_bits(left).resized(comparison_width, is_signed);
                const auto b = evaluate_bound_bits(right).resized(comparison_width, is_signed);
                const auto order = a.compare(b, is_signed);
                if (op == "==" || op == "===" || op == "==?") return result(order == 0);
                if (op == "!=" || op == "!==" || op == "!=?") return result(order != 0);
                if (op == "<") return result(order < 0);
                if (op == "<=") return result(order <= 0);
                if (op == ">") return result(order > 0);
                return result(order >= 0);
            }
            const auto a = operand_bits(left);
            if (frontend::is_shift_operator(op)) {
                const auto distance = evaluate_bound_bits(right);
                if (op != ">>>" && right.is_signed && distance.bit(right.width - 1)) {
                    throw LoweringError(right.location, "negative constant shift distances are unsupported");
                }
                const bool sign_fill = op == ">>>" && expression.is_signed && a.bit(width - 1);
                const auto count = distance.fits(64) ? std::min(distance.to_uint64(), width) : width;
                return a.shifted(count, op.front() == '<', sign_fill);
            }
            if (op == "**") {
                const auto exponent = evaluate_bound_bits(right);
                const PackedValue one(width, 1);
                if (right.is_signed && exponent.bit(exponent.width() - 1)) {
                    if (!a.any()) throw LoweringError(right.location, "zero raised to a negative exponent is unknown");
                    if (a == one) return one;
                    if (expression.is_signed && a == PackedValue::all_ones(width)) return exponent.bit(0) ? a : one;
                    return PackedValue(width, 0);
                }
                auto result_value = one;
                auto base = a;
                for (std::size_t bit = 0; bit < exponent.width() && base != one; ++bit) {
                    if (exponent.bit(bit)) {
                        result_value = result_value.multiply(base);
                        if (!result_value.any()) break;
                    }
                    if (exponent.fits(bit + 1)) break;
                    base = base.multiply(base);
                }
                return result_value;
            }
            const auto b = operand_bits(right);
            if (op == "+" || op == "-") return a.add(b, op == "-");
            if (op == "*") return a.multiply(b);
            if (op == "/" || op == "%") {
                if (!b.any()) throw LoweringError(expression.location, "division by zero in constant bound");
                return a.quotient_or_remainder(b, op == "%", expression.is_signed);
            }
            if (op == "&") return a & b;
            if (op == "|") return a | b;
            if (op == "^") return a ^ b;
            if (op == "~^" || op == "^~") return ~(a ^ b);
        }
        if (expression.kind == "literal" || expression.kind == "constant") {
            if (op == "'0") return result(0);
            if (op == "'1") return PackedValue::all_ones(width);
            auto digits = op;
            unsigned base = 10;
            const auto quote = digits.find('\'');
            if (quote != std::string::npos) {
                auto radix = quote + 1;
                if (radix < digits.size() && (digits[radix] == 's' || digits[radix] == 'S')) ++radix;
                if (radix < digits.size()) {
                    const auto marker = static_cast<char>(std::tolower(
                        static_cast<unsigned char>(digits[radix])));
                    base = marker == 'b' ? 2 : marker == 'o' ? 8 :
                           marker == 'd' ? 10 : marker == 'h' ? 16 : 0;
                    digits.erase(0, radix + 1);
                } else {
                    base = 0;
                }
            }
            digits.erase(std::remove(digits.begin(), digits.end(), '_'), digits.end());
            const bool negative = !digits.empty() && digits.front() == '-';
            if (negative) digits.erase(0, 1);
            try {
                const auto raw = PackedValue::parse_unsigned(std::max<std::uint64_t>(64, width), digits, base)
                    .resized(width);
                return negative ? result(0).add(raw, true) : raw;
            } catch (const std::invalid_argument&) {
                throw LoweringError(expression.location, "invalid numeric literal in constant bound");
            }
        }
        throw LoweringError(expression.location,
            "part-select bounds must be supported constant expressions in this T016 prototype");
    }

    static std::int64_t constant_integer(TypedExpression expression) {
        // Select indices and history delays have their own expression context.
        normalize_expression_context(expression);
        const auto raw = evaluate_bound_bits(expression);
        const auto extended = raw.resized(64, expression.is_signed);
        const auto low = extended.to_uint64();
        constexpr auto max_signed = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
        if (raw == extended.resized(raw.width(), expression.is_signed)) {
            if (low <= max_signed) return static_cast<std::int64_t>(low);
            if (expression.is_signed) return -1 - static_cast<std::int64_t>(~low);
        }
        throw LoweringError(expression.location, "constant bound exceeds the signed 64-bit index range");
    }

    bool runtime_packed_reads() const {
        return dynamic_packed_reads_ || (packed_reads_ == PackedReadEncoding::Product && !resolving_destination_);
    }

    std::string invalid_packed_key(const frontend::SourceLocation& location) const {
        const auto source = location.file + ":" + std::to_string(index_);
        if (packed_reads_ == PackedReadEncoding::Product && subprograms_ && !subprograms_->packed_read_instance.empty())
            return std::string(subprograms_->packed_read_instance) + "." + source;
        return source;
    }

    const std::vector<frontend::Token>& tokens_;
    std::size_t index_;
    std::size_t end_;
    const std::map<std::string, TIRSignal>& signals_;
    const std::map<std::string, TIRConstant>& constants_;
    std::uint64_t context_width_;
    bool four_state_;
    const SubprogramScope* subprograms_;
    SubprogramExpansion* subprogram_expansion_;
    const CombinationalEnvironment* argument_environment_ = nullptr;
    bool dynamic_packed_reads_;
    bool compact_loop_reads_;
    PackedReadEncoding packed_reads_;
    bool has_streaming_pack_ = false;
    bool resolving_destination_ = false;
    const char* enum_selection_diagnostic_ = nullptr;
    AggregateExpressionTypes* aggregate_types_ = nullptr;
};

bool task_supplies_argument(const frontend::TaskCallSyntax& call, std::size_t index) {
    return index < call.arguments.size() &&
        call.arguments[index].first_token != call.arguments[index].after_last_token;
}

const frontend::TaskSyntax& resolve_task_call(const frontend::StatementSyntax& statement,
                                               const SubprogramScope* subprograms) {
    const auto& call = *statement.task_call;
    if (!subprograms || !subprograms->tasks.count(call.name)) {
        throw LoweringError(statement.location, "unsupported task call '" + call.name + "'",
                            frontend::InputDiagnosticKind::Unsupported);
    }
    const auto& task = subprograms->tasks.at(call.name);
    if (call.arguments.size() > task.arguments.size()) {
        throw LoweringError(statement.location, "incorrect argument count in task call '" + call.name + "'");
    }
    for (std::size_t index = 0; index < task.arguments.size(); ++index) {
        if (!task_supplies_argument(call, index) && !task.arguments[index].default_value) {
            throw LoweringError(statement.location, "incorrect argument count in task call '" + call.name +
                "': missing required argument '" + task.arguments[index].value.name + "'");
        }
    }
    return task;
}

const frontend::Token& task_destination_token(const std::vector<frontend::Token>& tokens,
    frontend::ExpressionSpan actual) {
    const auto& token = tokens.at(actual.first_token);
    if (token.kind != frontend::TokenKind::Identifier ||
        (actual.after_last_token > actual.first_token + 1 &&
         tokens.at(actual.first_token + 1).text != "[" && tokens.at(actual.first_token + 1).text != ".")) {
        throw LoweringError(token.location, "task output or inout requires a writable signal or packed slice");
    }
    return token;
}

void collect_process_targets(const frontend::StatementSyntax& statement,
    const std::vector<frontend::Token>& tokens, std::set<std::string>& targets,
    const SubprogramScope& scope, std::set<std::string> locals = {},
    std::set<std::string>* active_tasks = nullptr, std::set<std::string> readonly = {},
    std::set<std::string>* module_counters = nullptr);

std::set<std::string> collect_task_effects(const frontend::TaskSyntax& task,
    const frontend::TaskCallSyntax& call, const frontend::SourceLocation& location,
    const std::vector<frontend::Token>& tokens, const SubprogramScope& scope,
    std::set<std::string>& active_tasks) {
    std::set<std::string> effects;
    if (!scope.module_signals) return effects;
    if (active_tasks.size() >= 64 || !active_tasks.insert(call.name).second) {
        throw LoweringError(location, "recursive or excessively nested task call '" + call.name + "'",
                            frontend::InputDiagnosticKind::Unsupported);
    }
    std::set<std::string> formals;
    for (const auto& argument : task.arguments) formals.insert(argument.value.name);
    collect_process_targets(task.body, tokens, effects, scope, std::move(formals), &active_tasks);
    active_tasks.erase(call.name);
    return effects;
}

void collect_process_targets(const frontend::StatementSyntax& statement,
    const std::vector<frontend::Token>& tokens, std::set<std::string>& targets,
    const SubprogramScope& scope, std::set<std::string> locals,
    std::set<std::string>* active_tasks, std::set<std::string> readonly,
    std::set<std::string>* module_counters) {
    for (const auto& declaration : statement.local_declarations) locals.insert(declaration.name);
    if (statement.foreach_loop) {
        for (const auto& index : statement.foreach_loop->indices) {
            if (index) readonly.insert(*index);
        }
    }
    const auto writable = [&](const frontend::Token& token) {
        if (readonly.count(token.text)) {
            throw LoweringError(token.location, "foreach index '" + token.text + "' is read-only",
                                frontend::InputDiagnosticKind::Unsupported);
        }
        if (!locals.count(token.text)) targets.insert(token.text);
    };
    if (statement.kind == frontend::StatementKind::Assignment) {
        const auto insert_target = [&](frontend::ExpressionSpan part) {
            const auto& token = tokens.at(part.first_token);
            if (token.kind != frontend::TokenKind::Identifier) {
                throw LoweringError(statement.location, "procedural assignment requires a declared signal target");
            }
            writable(token);
        };
        if (!statement.concatenated_targets.empty()) {
            for (const auto part : statement.concatenated_targets) insert_target(part);
        } else if (statement.lvalue) {
            insert_target(*statement.lvalue);
        } else {
            throw LoweringError(statement.location, "procedural assignment requires a declared signal target");
        }
    } else if (statement.task_call) {
        const auto& task = resolve_task_call(statement, &scope);
        const auto& call = *statement.task_call;
        for (std::size_t index = 0; index < task.arguments.size(); ++index) {
            if (task.arguments[index].direction == frontend::ArgumentDirection::Input) continue;
            writable(task_destination_token(tokens, call.arguments[index]));
        }
        std::set<std::string> root_tasks;
        for (const auto& effect : collect_task_effects(task, call, statement.location, tokens,
                                                       scope, active_tasks ? *active_tasks : root_tasks)) {
            if (locals.count(effect)) {
                throw LoweringError(statement.location, "task module write conflicts with a caller local '" +
                    effect + "'", frontend::InputDiagnosticKind::Unsupported);
            }
            targets.insert(effect);
        }
    } else if (statement.loop && !statement.loop->declares_variable && !locals.count(statement.loop->variable)) {
        const auto& name = statement.loop->variable;
        if (active_tasks || readonly.count(name)) {
            throw LoweringError(statement.location, "for loop counter must be writable and local to the task or loop",
                frontend::InputDiagnosticKind::Unsupported);
        }
        if (module_counters && statement.loop->allow_module_counter) {
            targets.insert(name);
            module_counters->insert(name);
        }
    }
    const auto collect = [&](const auto& statements) {
        for (const auto& child : statements) {
            collect_process_targets(child, tokens, targets, scope, locals, active_tasks, readonly, module_counters);
        }
    };
    collect(statement.body);
    collect(statement.else_body);
    for (const auto& item : statement.case_items) collect(item.statements);
}

void collect_process_target_locations(
    const frontend::StatementSyntax& statement,
    const std::vector<frontend::Token>& tokens,
    std::map<std::string, frontend::SourceLocation>& locations) {
    if (statement.kind == frontend::StatementKind::Assignment) {
        if (!statement.concatenated_targets.empty()) {
            for (const auto part : statement.concatenated_targets) {
                const auto& token = tokens.at(part.first_token);
                locations.emplace(token.text, token.location);
            }
        } else if (statement.lvalue && statement.lvalue->first_token < tokens.size() &&
                   tokens[statement.lvalue->first_token].kind == frontend::TokenKind::Identifier) {
            locations.emplace(tokens[statement.lvalue->first_token].text, statement.location);
        }
    }
    for (const auto& child : statement.body) {
        collect_process_target_locations(child, tokens, locations);
    }
    for (const auto& child : statement.else_body) {
        collect_process_target_locations(child, tokens, locations);
    }
    for (const auto& item : statement.case_items) {
        for (const auto& child : item.statements) {
            collect_process_target_locations(child, tokens, locations);
        }
    }
}

std::vector<TypedExpression> lower_case_conditions(
    const frontend::StatementSyntax& statement,
    const std::vector<frontend::Token>& tokens,
    const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants, bool four_state,
    const SubprogramScope* functions, SubprogramExpansion* subprogram_expansion);

// The select node carries a normalized offset from the least-significant bit.
struct FixedProcessDestination {
    frontend::PackedSelection selection;
    bool is_signed;
    std::optional<std::string> enum_type;
};

FixedProcessDestination fixed_process_destination(
    const frontend::StatementSyntax& statement,
    const std::vector<frontend::Token>& tokens,
    const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants,
    const TIRSignal& signal, bool four_state, const char* enum_diagnostic = nullptr) {
    if (signal.unpacked_memory) {
        throw LoweringError(statement.location, "unpacked memory requires an edge-triggered element write",
                            frontend::InputDiagnosticKind::Unsupported);
    }
    const auto span = *statement.lvalue;
    if (span.after_last_token == span.first_token + 1) {
        if (signal.unpacked_array) {
            throw LoweringError(statement.location, "array assignment requires an element index");
        }
        return {{0, signal.width}, signal.is_signed, signal.enum_type};
    }
    ExpressionParser parser(tokens, span, signals, constants, 0, four_state);
    const auto selected = enum_diagnostic || four_state
        ? parser.parse_packed_destination(enum_diagnostic) : parser.parse();
    if (selected.kind != "select" ||
        selected.operands.front().kind != "signal") {
        throw LoweringError(statement.location,
            "procedural destination requires a constant packed bit or part select",
            frontend::InputDiagnosticKind::Unsupported);
    }
    return {{std::stoull(selected.operands[1].value), selected.width}, selected.is_signed, selected.enum_type};
}

frontend::PackedSelection process_destination(
    const frontend::StatementSyntax& statement,
    const std::vector<frontend::Token>& tokens,
    const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants,
    const TIRSignal& signal, bool four_state, std::optional<std::string>* task_enum = nullptr) {
    auto destination = fixed_process_destination(statement, tokens, signals, constants, signal, four_state,
        task_enum ? "task copy-out requires a whole enum destination" : nullptr);
    if (task_enum) *task_enum = std::move(destination.enum_type);
    return destination.selection;
}

TypedExpression process_concatenation(std::vector<TypedExpression> parts,
    std::uint64_t width, const frontend::SourceLocation& location) {
    if (parts.size() == 1) {
        auto result = std::move(parts.front());
        return resize_assignment(std::move(result), width, false);
    }
    return {"concatenation", "{}", width, false, location, std::move(parts)};
}

// Keep only the selected bits of earlier procedural writes. An overwritten
// portion must not introduce a dependency on the pre-assignment signal.
TypedExpression process_slice(const TypedExpression& value, std::uint64_t offset,
                              std::uint64_t width, const frontend::SourceLocation& location) {
    if (offset == 0 && width == value.width) return resize_assignment(value, width, false);
    if (value.kind == "concatenation") {
        std::vector<TypedExpression> parts;
        auto high = value.width;
        for (const auto& operand : value.operands) {
            const auto low = high - operand.width;
            const auto begin = std::max(low, offset);
            const auto end = std::min(high, offset + width);
            if (begin < end) parts.push_back(process_slice(operand, begin - low, end - begin, location));
            high = low;
        }
        return process_concatenation(std::move(parts), width, location);
    }
    if (value.kind == "conditional") {
        auto yes = process_slice(value.operands[1], offset, width, location);
        auto no = process_slice(value.operands[2], offset, width, location);
        if (same_loop_value(yes, no)) return yes;
        return {"conditional", value.value, width, false, value.location,
            {value.operands[0], std::move(yes), std::move(no)}};
    }
    if (value.kind == "select") {
        return process_slice(value.operands[0], std::stoull(value.operands[1].value) + offset, width, location);
    }
    if (value.kind == "assignment_resize" && value.width == value.operands.front().width) {
        return process_slice(value.operands.front(), offset, width, location);
    }
    return {"select", width == 1 ? "bit" : "part", width, false, location,
        {value, {"constant", std::to_string(offset), 32, false, location, {}}}};
}

TypedExpression write_process_destination(TypedExpression value,
    const TIRSignal& signal, frontend::PackedSelection destination,
    const TypedExpression& previous, const frontend::SourceLocation& location) {
    if (destination.width == signal.width) {
        auto assigned = resize_assignment(std::move(value), signal.width, signal.is_signed);
        convert_context_operand(assigned, signal.width, signal.is_signed);
        return assigned;
    }
    std::vector<TypedExpression> parts;
    const auto end = destination.offset + destination.width;
    if (end < signal.width) {
        parts.push_back(process_slice(previous, end, signal.width - end, location));
    }
    parts.push_back(resize_assignment(std::move(value), destination.width, false));
    if (destination.offset > 0) {
        parts.push_back(process_slice(previous, 0, destination.offset, location));
    }
    auto merged = process_concatenation(std::move(parts), signal.width, location);
    // Preserve the declared type without burying the concatenation in a cast.
    merged.is_signed = signal.is_signed;
    return merged;
}

struct ProcessExpansion {
    std::size_t remaining = 4096;
    static constexpr std::size_t default_node_limit = 65536;
    static constexpr std::size_t hard_node_limit = 262144;
    const std::size_t node_limit;
    bool reuse_packed_slices = false;
    std::string_view target;

    explicit ProcessExpansion(std::size_t limit = 0, bool record_over_budget = false)
        : node_limit(record_over_budget ? hard_node_limit : (limit != 0 ? limit : default_node_limit)),
          remaining_nodes(node_limit), diagnostic_limit(limit != 0 ? limit : default_node_limit),
          record_over_budget(record_over_budget) {}

    void check_expression(const TypedExpression& expression, const frontend::SourceLocation& location) {
        auto physical_nodes = node_limit;
        check_node(expression, location, physical_nodes, 0);
        if (record_over_budget && !first_over_budget &&
            (node_limit - physical_nodes > diagnostic_limit || node_limit - remaining_nodes > diagnostic_limit)) {
            first_over_budget = location;
        }
    }

    std::optional<frontend::SourceLocation> first_over_budget;

private:
    struct TermSize {
        std::size_t nodes;
        std::size_t relative_depth;
    };
    std::size_t remaining_nodes;
    const std::size_t diagnostic_limit;
    const bool record_over_budget;
    std::map<std::string, TermSize> charged_loop_terms;
    std::size_t loop_term_cache_bytes = 0;

    [[noreturn]] void too_large(const frontend::SourceLocation& location,
                               const char* budget) const {
        auto message = std::string("expanded procedural loop expression exceeds the size limit (") + budget + ")";
        if (!target.empty()) message += " for state '" + std::string(target) + "'";
        throw ProcessExpansionLimit(location, message, frontend::InputDiagnosticKind::Unsupported);
    }

    std::size_t check_node(const TypedExpression& expression, const frontend::SourceLocation& location,
                           std::size_t& physical_nodes, std::size_t depth, bool loop_terms = false) {
        if (physical_nodes == 0) too_large(location, "physical tree");
        if (depth > 256) too_large(location, "depth");
        if (remaining_nodes == 0) too_large(location, "cumulative expansion");
        --remaining_nodes;
        --physical_nodes;
        auto maximum_depth = depth;
        const bool reduction = expression.kind == "unary" && expression.value == "|";
        const bool cached_terms = loop_terms || (reuse_packed_slices && expression.kind == "concatenation");
        for (const auto& operand : expression.operands) {
            const auto child_depth = cached_terms
                ? check_loop_term(operand, location, physical_nodes, depth + 1)
                : check_node(operand, location, physical_nodes, depth + 1,
                             reduction && operand.kind == "concatenation");
            maximum_depth = std::max(maximum_depth, child_depth);
        }
        return maximum_depth;
    }

    std::size_t check_loop_term(const TypedExpression& term, const frontend::SourceLocation& location,
                                std::size_t& physical_nodes, std::size_t depth) {
        auto key = serialize_expression(term);
        const auto found = charged_loop_terms.find(key);
        if (found != charged_loop_terms.end()) {
            // Repeated prefixes still occupy physical tree space and depth.
            // Only the cumulative expansion budget can reuse prior work.
            const auto [nodes, relative_depth] = found->second;
            if (nodes > physical_nodes) too_large(location, "physical tree");
            if (depth + relative_depth > 256) too_large(location, "depth");
            physical_nodes -= nodes;
            return depth + relative_depth;
        }
        const auto before = physical_nodes;
        const auto maximum_depth = check_node(term, location, physical_nodes, depth);
        constexpr std::size_t cache_limit = 4 * 1024 * 1024;
        if (key.size() <= cache_limit - loop_term_cache_bytes && charged_loop_terms.size() < 4096) {
            loop_term_cache_bytes += key.size();
            charged_loop_terms.emplace(std::move(key), TermSize{before - physical_nodes, maximum_depth - depth});
        }
        return maximum_depth;
    }
};

template <typename Resolve, typename Execute>
TIRConstant expand_procedural_for(const frontend::StatementSyntax& statement,
    const std::vector<frontend::Token>& tokens,
    const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants,
    ProcessExpansion& budget, bool subprogram, Resolve resolve, Execute execute) {
    const auto& loop = *statement.loop;
    const auto variable = signals.find(loop.variable);
    if (constants.count(loop.variable) || (loop.declares_variable && variable != signals.end() &&
        variable->second.role != "function_capture")) {
        throw LoweringError(statement.location, "procedural loop variable shadows an existing name",
            frontend::InputDiagnosticKind::Unsupported);
    }
    const bool module_counter = variable != signals.end() && !subprogram && loop.allow_module_counter &&
        (variable->second.role == "internal" || variable->second.role == "output" ||
         variable->second.role == "state") && !variable->second.unpacked_array &&
        !variable->second.unpacked_memory && !variable->second.enum_type;
    if (!loop.declares_variable && (variable == signals.end() ||
        (variable->second.role != "local" && !module_counter) ||
        variable->second.width != 32 || (!loop.allow_unsigned && !variable->second.is_signed))) {
        throw LoweringError(statement.location, loop.allow_module_counter ?
            "procedural for requires a writable 32-bit integral counter" :
            "procedural for requires a block-local signed 32-bit counter",
            frontend::InputDiagnosticKind::Unsupported);
    }
    const bool counter_signed = loop.declares_variable ? loop.declared_signed : variable->second.is_signed;

    auto scoped = constants;
    const std::map<std::string, TIRSignal> no_signals;
    const auto evaluate = [&](const frontend::ExpressionSpan& span, bool int_context,
                              const TIRConstant* compound_counter = nullptr) {
        try {
            ExpressionParser parser(tokens, span, subprogram ? signals : no_signals,
                                    scoped, int_context ? 32 : 0, false);
            auto value = compound_counter ? parser.parse_raw() : parser.parse(int_context);
            if (compound_counter) {
                // A compound assignment shares the counter's unsigned context with its RHS.
                const auto width = std::max(compound_counter->width, value.width);
                TypedExpression prior{"constant", std::to_string(compound_counter->value),
                    compound_counter->width, false, statement.location, {}};
                value = {"binary", loop.increment > 0 ? "+" : "-", width, false,
                    statement.location, {std::move(prior), std::move(value)}};
                propagate_context_type(value, width, false);
            }
            if (int_context) {
                value = resize_assignment(std::move(value), 32, counter_signed);
                convert_context_operand(value, 32, counter_signed);
            }
            return parser.evaluate_constant_integer(subprogram ? resolve(value) : std::move(value));
        } catch (const LoweringError& error) {
            throw LoweringError(error.location(),
                std::string("procedural for requires constant loop control: ") + error.what(),
                frontend::InputDiagnosticKind::Unsupported);
        }
    };

    const auto initial = evaluate(loop.initial, true);
    auto& counter = scoped.emplace(loop.variable, TIRConstant{
        loop.variable, "loop", initial, 32, counter_signed, statement.location, frontend::PackedBounds{31, 0}}).first->second;
    std::set<std::int64_t> visited;
    while (evaluate(loop.condition, false) != 0) {
        if (budget.remaining == 0 || !visited.insert(counter.value).second) {
            throw LoweringError(statement.location,
                "procedural for repeats a loop value or exceeds the 4096-iteration expansion limit",
                frontend::InputDiagnosticKind::Unsupported);
        }
        --budget.remaining;
        execute(scoped);

        const auto* compound_counter = !counter_signed && loop.increment != 0 && loop.update ? &counter : nullptr;
        const auto operand = loop.update ? evaluate(*loop.update, true, compound_counter) : 1;
        const auto next = loop.increment == 0 || compound_counter ? operand : counter.value + loop.increment * operand;
        if (counter_signed && (next < std::numeric_limits<std::int32_t>::min() ||
            next > std::numeric_limits<std::int32_t>::max())) {
            throw LoweringError(statement.location, "procedural loop counter overflows its signed int type",
                frontend::InputDiagnosticKind::Unsupported);
        }
        counter.value = counter_signed ? next : static_cast<std::uint32_t>(next);
    }
    return counter;
}

template <typename Resolve, typename Execute>
std::optional<TIRConstant> expand_procedural_loop(const frontend::StatementSyntax& statement,
    const std::vector<frontend::Token>& tokens,
    const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants,
    ProcessExpansion& budget, bool subprogram, Resolve resolve, Execute execute) {
    if (statement.loop)
        return expand_procedural_for(statement, tokens, signals, constants, budget, subprogram, resolve, execute);

    const auto& loop = *statement.foreach_loop;
    std::vector<frontend::PackedBounds> bounds;
    const auto signal = signals.find(loop.array);
    const auto constant = constants.find(loop.array);
    if (signal != signals.end()) {
        const auto& array = signal->second;
        if (array.unpacked_memory) {
            const auto& memory = *array.unpacked_memory;
            const auto first = static_cast<std::int64_t>(memory.first);
            const auto last = static_cast<std::int64_t>(memory.last);
            bounds.emplace_back(memory.descending ? last : first, memory.descending ? first : last);
        } else {
            for (const auto& dim : array.packed_dimensions) bounds.push_back(dim.bounds);
            if (bounds.empty() && array.packed_members.empty() && array.packed_left_index &&
                array.packed_right_index) {
                bounds.emplace_back(*array.packed_left_index, *array.packed_right_index);
            }
        }
    } else if (constant != constants.end()) {
        const auto& array = constant->second;
        for (const auto& dim : array.packed_dimensions) bounds.push_back(dim.bounds);
        if (bounds.empty() && array.packed_bounds && (!array.packed_members || array.packed_members->empty())) {
            bounds.push_back(*array.packed_bounds);
        }
    }
    if (bounds.empty() || loop.indices.size() > bounds.size()) {
        throw LoweringError(statement.location, "foreach requires a supported fixed array dimension for each index position",
                            frontend::InputDiagnosticKind::Unsupported);
    }
    auto scoped = constants;
    std::vector<std::pair<TIRConstant*, frontend::PackedBounds>> active;
    for (std::size_t dim = 0; dim < loop.indices.size(); ++dim) {
        if (!loop.indices[dim]) continue;
        const auto& name = *loop.indices[dim];
        const auto [left, right] = bounds[dim];
        if (std::min(left, right) < std::numeric_limits<std::int32_t>::min() ||
            std::max(left, right) > std::numeric_limits<std::int32_t>::max()) {
            throw LoweringError(statement.location, "foreach bounds exceed the supported signed int index range",
                                frontend::InputDiagnosticKind::Unsupported);
        }
        const auto variable = signals.find(name);
        if ((variable != signals.end() && variable->second.role != "function_capture") || constants.count(name)) {
            throw LoweringError(statement.location, "foreach index shadows an existing name",
                                frontend::InputDiagnosticKind::Unsupported);
        }
        auto& index = scoped.emplace(name, TIRConstant{name, "loop", left, 32, true,
            statement.location, frontend::PackedBounds{31, 0}}).first->second;
        active.emplace_back(&index, bounds[dim]);
    }
    const auto visit = [&](const auto& self, std::size_t dim) -> void {
        if (dim == active.size()) {
            if (budget.remaining == 0) {
                throw LoweringError(statement.location, "foreach exceeds the 4096-iteration expansion limit",
                                    frontend::InputDiagnosticKind::Unsupported);
            }
            --budget.remaining;
            execute(scoped);
            return;
        }
        const auto& [index, range] = active[dim];
        const auto [left, right] = range;
        const int step = left <= right ? 1 : -1;
        for (index->value = left;; index->value += step) {
            self(self, dim + 1);
            if (index->value == right) break;
        }
    };
    visit(visit, 0);
    return std::nullopt;
}

struct ProcessCoverage {
    bool whole = false;
    PackedValue bits;
    bool partial_write = false;

    static PackedValue selection_mask(frontend::PackedSelection selection) {
        return PackedValue::all_ones(selection.width).resized(selection.offset + selection.width)
            .shifted(selection.offset, true);
    }

    bool contains(frontend::PackedSelection selection) const {
        if (whole) return true;
        const auto required = selection_mask(selection);
        return (bits & required) == required;
    }

    void write(frontend::PackedSelection destination, std::uint64_t signal_width) {
        if (destination.width == signal_width) {
            whole = true;
            partial_write = false;
            return;
        }
        partial_write = true;
        if (!whole) {
            bits = bits | selection_mask(destination);
            whole = bits == PackedValue::all_ones(signal_width);
        }
    }

    ProcessCoverage common(const ProcessCoverage& other) const {
        const bool partial = partial_write || other.partial_write;
        if (whole) return {other.whole, other.bits, partial};
        if (other.whole) return {whole, bits, partial};
        return {false, bits & other.bits, partial};
    }

    std::vector<frontend::PackedSelection> ranges(std::uint64_t width) const {
        if (whole) return {{0, width}};
        std::vector<frontend::PackedSelection> result;
        const auto limit = std::min<std::uint64_t>(width, bits.width());
        for (std::uint64_t bit = 0; bit < limit;) {
            if (!bits.bit(bit)) {
                ++bit;
                continue;
            }
            const auto start = bit++;
            while (bit < limit && bits.bit(bit)) ++bit;
            result.push_back({start, bit - start});
        }
        return result;
    }
};

struct SubprogramExit {
    std::optional<TypedExpression> guard;
    std::map<std::string, TypedExpression> outputs;
    std::map<std::string, ProcessCoverage> effects;
};

using LoopValueWriter = std::function<TypedExpression(TypedExpression)>;

struct CombinationalEnvironment {
    // An exit with no guard leaves no continuing execution paths.
    std::optional<SubprogramExit> subprogram_exit;
    std::map<std::string, TypedExpression> values;
    std::map<std::string, ProcessCoverage> assigned;
    std::set<std::string> locals;
    const SubprogramScope* subprograms = nullptr;
    SubprogramExpansion* subprogram_expansion = nullptr;
    std::map<std::string, ProcessCoverage>* touched = nullptr;
    std::set<std::string> task_effects;
    std::optional<TypedExpression> loop_break;
    std::optional<TypedExpression> loop_skip;
    bool compact_loop_reads = false;
    const LoopValueWriter* loop_value_writer = nullptr;

    void record_write(const std::string& name, frontend::PackedSelection selection, std::uint64_t width) {
        if (touched && !locals.count(name)) (*touched)[name].write(selection, width);
    }
};

bool can_continue(const CombinationalEnvironment& environment) {
    return !environment.subprogram_exit || environment.subprogram_exit->guard.has_value();
}

TypedExpression procedural_choice(const TypedExpression& guard,
    const TypedExpression& when_true, const TypedExpression& when_false,
    const frontend::SourceLocation& location) {
    return TypedExpression{"conditional", "if", when_true.width, when_true.is_signed,
        location, {guard, when_true, when_false}};
}

TypedExpression loop_boolean(bool value, const frontend::SourceLocation& location) {
    return {"literal", value ? "1'b1" : "1'b0", 1, false, location, {}};
}

bool same_loop_value(const TypedExpression& a, const TypedExpression& b) {
    return a.kind == b.kind && a.value == b.value && a.width == b.width &&
        a.is_signed == b.is_signed && a.enum_type == b.enum_type && a.module_capture == b.module_capture &&
        a.operands.size() == b.operands.size() &&
        std::equal(a.operands.begin(), a.operands.end(), b.operands.begin(), same_loop_value);
}

std::optional<bool> constant_loop_bit(const TypedExpression& expression) {
    if (expression.width != 1 || expression.is_signed || expression.enum_type) return std::nullopt;
    if (expression.kind == "literal" || expression.kind == "constant") {
        return ExpressionParser::constant_truth(expression);
    }
    return std::nullopt;
}

TypedExpression loop_not(const TypedExpression& value) {
    if (const auto bit = constant_loop_bit(value)) return loop_boolean(!*bit, value.location);
    if (value.kind == "unary" && value.value == "!" && value.operands.front().width == 1 &&
        !value.operands.front().is_signed && !value.operands.front().enum_type) return value.operands.front();
    return {"unary", "!", 1, false, value.location, {value}};
}

// Use a shallow reduction for the accumulated two-state exit guards.
// This also lets a guarded value reuse the complete existing prefix.
TypedExpression loop_or(const TypedExpression& a, const TypedExpression& b) {
    if (const auto bit = constant_loop_bit(a)) return *bit ? a : b;
    if (const auto bit = constant_loop_bit(b)) return *bit ? b : a;
    const auto terms = [](const TypedExpression& expression) {
        const TypedExpression* first = &expression;
        std::size_t size = 1;
        if (expression.kind == "unary" && expression.value == "|" &&
            expression.operands.front().kind == "concatenation") {
            const auto& members = expression.operands.front().operands;
            if (std::all_of(members.begin(), members.end(), [](const auto& term) { return term.width == 1; })) {
                first = members.data();
                size = members.size();
            }
        }
        return std::make_pair(first, size);
    };
    const auto [a_terms, a_size] = terms(a);
    const auto [b_terms, b_size] = terms(b);
    if (a_size <= b_size && std::equal(a_terms, a_terms + a_size, b_terms, same_loop_value)) return b;
    if (b_size <= a_size && std::equal(b_terms, b_terms + b_size, a_terms, same_loop_value)) return a;
    if (a_size + b_size > PackedValue::max_width) {
        return {"binary", "||", 1, false, a.location, {a, b}};
    }
    std::vector<TypedExpression> combined;
    combined.reserve(a_size + b_size);
    combined.insert(combined.end(), a_terms, a_terms + a_size);
    combined.insert(combined.end(), b_terms, b_terms + b_size);
    return {"unary", "|", 1, false, a.location,
        {{"concatenation", "{}", a_size + b_size, false, a.location, std::move(combined)}}};
}

TypedExpression loop_and(const TypedExpression& a, const TypedExpression& b) {
    if (const auto bit = constant_loop_bit(a)) return *bit ? b : a;
    if (const auto bit = constant_loop_bit(b)) return *bit ? a : b;
    if (same_loop_value(a, b)) return a;
    const auto negated_bit = [](const TypedExpression& value) {
        return value.kind == "unary" && value.value == "!" && value.operands.front().width == 1;
    };
    if (negated_bit(a) && negated_bit(b)) {
        return loop_not(loop_or(a.operands.front(), b.operands.front()));
    }
    return {"binary", "&&", 1, false, a.location, {a, b}};
}

TypedExpression select_loop_value(const TypedExpression& guard, const TypedExpression& yes,
    const TypedExpression& no, const frontend::SourceLocation& location) {
    if (same_loop_value(yes, no)) return yes;
    if (guard.width == 1 && !guard.is_signed && !guard.enum_type &&
        yes.width == 1 && no.width == 1 && !yes.is_signed && !no.is_signed &&
        !yes.enum_type && !no.enum_type) {
        if (const auto bit = constant_loop_bit(yes)) {
            return *bit ? loop_or(no, guard) : loop_and(no, loop_not(guard));
        }
        if (const auto bit = constant_loop_bit(no)) {
            return *bit ? loop_or(yes, loop_not(guard)) : loop_and(yes, guard);
        }
        if (same_loop_value(guard, yes)) return loop_or(guard, no);
        if (same_loop_value(guard, no)) return loop_and(guard, yes);
        const auto inverse = loop_not(guard);
        if (same_loop_value(inverse, yes)) return loop_and(no, inverse);
        if (same_loop_value(inverse, no)) return loop_or(yes, inverse);
    }
    const auto same_type = [&](const TypedExpression& arm) {
        return arm.width == yes.width && arm.is_signed == yes.is_signed && arm.enum_type == yes.enum_type;
    };
    if (no.kind == "conditional" && no.value == "if" && same_type(no) &&
        same_type(no.operands[1]) && same_type(no.operands[2])) {
        if (same_loop_value(yes, no.operands[2])) {
            return procedural_choice(loop_and(loop_not(guard), no.operands[0]), no.operands[1], yes, location);
        }
        if (same_loop_value(yes, no.operands[1])) {
            return procedural_choice(loop_or(guard, no.operands[0]), yes, no.operands[2], location);
        }
    }
    return procedural_choice(guard, yes, no, location);
}

std::optional<TypedExpression> merge_loop_flag(const TypedExpression& condition,
    const std::optional<TypedExpression>& when_true, const std::optional<TypedExpression>& when_false,
    const frontend::SourceLocation& location) {
    if (!when_true && !when_false) return std::nullopt;
    const auto yes = when_true.value_or(loop_boolean(false, location));
    const auto no = when_false.value_or(loop_boolean(false, location));
    return select_loop_value(condition, yes, no, location);
}

bool is_loop_jump(frontend::StatementKind kind) {
    return kind == frontend::StatementKind::Break || kind == frontend::StatementKind::Continue;
}

void record_loop_jump(const frontend::StatementSyntax& statement, CombinationalEnvironment& environment) {
    environment.loop_skip = loop_boolean(true, statement.location);
    if (statement.kind == frontend::StatementKind::Break) environment.loop_break = environment.loop_skip;
}

std::optional<SubprogramExit> merge_subprogram_exits(const TypedExpression& condition,
    const std::optional<SubprogramExit>& when_true, const std::optional<SubprogramExit>& when_false,
    const frontend::SourceLocation& location) {
    if (!when_true && !when_false) return std::nullopt;
    const auto guard = [&](const std::optional<SubprogramExit>& exit) {
        if (exit && exit->guard) return *exit->guard;
        return TypedExpression{"literal", exit ? "1'b1" : "1'b0", 1, false, location, {}};
    };
    SubprogramExit result;
    if (!when_true || !when_false || when_true->guard || when_false->guard) {
        result.guard = procedural_choice(condition, guard(when_true), guard(when_false), location);
    }
    result.outputs = when_true ? when_true->outputs : when_false->outputs;
    result.effects = when_true ? when_true->effects : when_false->effects;
    if (when_true && when_false) {
        for (auto& [name, coverage] : result.effects) {
            coverage = coverage.common(when_false->effects.at(name));
        }
        for (auto& [name, value] : result.outputs) {
            value = procedural_choice(condition, value, when_false->outputs.at(name), location);
        }
    }
    return result;
}

void prepend_subprogram_exit(CombinationalEnvironment& environment,
    const std::optional<SubprogramExit>& earlier, const frontend::SourceLocation& location) {
    if (earlier && earlier->guard) {
        environment.subprogram_exit = merge_subprogram_exits(*earlier->guard,
            SubprogramExit{std::nullopt, earlier->outputs, earlier->effects}, environment.subprogram_exit, location);
    }
    if (environment.subprogram_exit) {
        auto& expansion = *environment.subprogram_expansion;
        for (const auto& output : environment.subprogram_exit->outputs) {
            expansion.charge(output.second, location);
        }
        if (environment.subprogram_exit->guard) expansion.charge(*environment.subprogram_exit->guard, location);
    }
}

void record_subprogram_return(CombinationalEnvironment& environment,
    const std::set<std::string>& outputs, const frontend::SourceLocation& location) {
    SubprogramExit exit;
    for (const auto& name : outputs) {
        if (environment.task_effects.count(name)) {
            exit.effects.emplace(name, environment.assigned.at(name));
        } else if (!environment.assigned.at(name).whole) {
            throw LoweringError(location, "task return leaves output '" + name + "' incompletely assigned",
                                frontend::InputDiagnosticKind::Unsupported);
        }
        exit.outputs.emplace(name, environment.values.at(name));
    }
    auto earlier = std::move(environment.subprogram_exit);
    environment.subprogram_exit = std::move(exit);
    prepend_subprogram_exit(environment, earlier, location);
}

// Copy out the value at the first executed return or at the end of the body.
TypedExpression subprogram_output(CombinationalEnvironment& environment, const std::string& name,
                                  const frontend::SourceLocation& location) {
    if (!environment.subprogram_exit) return std::move(environment.values.at(name));
    auto& exit = *environment.subprogram_exit;
    auto& value = exit.outputs.at(name);
    if (!exit.guard) return std::move(value);
    return procedural_choice(*exit.guard, value, environment.values.at(name), location);
}

void store_loop_counter(const frontend::StatementSyntax& statement, const TIRConstant& counter,
                        CombinationalEnvironment& environment) {
    const auto& loop = *statement.loop;
    if (loop.declares_variable) return;
    const auto value = environment.values.find(loop.variable);
    if (value == environment.values.end()) {
        throw LoweringError(statement.location, "module loop counter is outside this procedural context: " + loop.variable,
            frontend::InputDiagnosticKind::Unsupported);
    }
    value->second = TypedExpression{"constant",
        elaboration::integral_value_text(counter.value, counter.is_signed), counter.width, counter.is_signed,
        statement.location, {}};
    environment.assigned.at(loop.variable).write({0, counter.width}, counter.width);
    environment.record_write(loop.variable, {0, counter.width}, counter.width);
}

void reject_body_loop_write(const std::string& name, const std::map<std::string, TIRConstant>& constants,
                            const frontend::SourceLocation& location) {
    const auto constant = constants.find(name);
    if (constant != constants.end() && constant->second.kind == "loop") {
        throw LoweringError(location, "procedural loop body cannot write the active counter '" + name + "'",
            frontend::InputDiagnosticKind::Unsupported);
    }
}

TypedExpression substitute_process_values(
    const TypedExpression& expression,
    const CombinationalEnvironment& environment) {
    const bool in_function = environment.subprograms && environment.subprograms->function_body;
    if (expression.kind == "select" && expression.operands[0].kind == "signal" &&
        !expression.operands[0].module_capture) {
        const auto& name = expression.operands[0].value;
        if (environment.locals.count(name)) {
            const auto offset = std::stoull(expression.operands[1].value);
            if (!environment.assigned.at(name).contains({offset, expression.width})) {
                throw LoweringError(expression.location,
                    "procedural local '" + name + "' is read before the selected bits are assigned",
                    frontend::InputDiagnosticKind::Unsupported);
            }
            auto selected = process_slice(environment.values.at(name), offset,
                expression.width, expression.location);
            selected.is_signed = expression.is_signed;
            selected.enum_type = expression.enum_type;
            return selected;
        }
    }
    if (expression.kind == "signal") {
        if (expression.module_capture) {
            if (in_function) return expression;
            if (environment.locals.count(expression.value))
                throw LoweringError(expression.location, "function module read is shadowed in the calling process: '" +
                    expression.value + "'", frontend::InputDiagnosticKind::Unsupported);
        }
        if (environment.locals.count(expression.value) && !environment.assigned.at(expression.value).whole) {
            throw LoweringError(expression.location,
                "procedural local '" + expression.value + "' is read before a complete assignment",
                frontend::InputDiagnosticKind::Unsupported);
        }
        const auto value = environment.values.find(expression.value);
        if (value != environment.values.end()) {
            auto captured = value->second;
            if (expression.module_capture && captured.kind == "signal" && captured.value == expression.value)
                captured.module_capture = true;
            // Reading the variable uses its declaration type and the value
            // already evaluated by the earlier blocking assignment.
            convert_context_operand(captured, expression.width, expression.is_signed);
            captured.enum_type = expression.enum_type;
            return captured;
        }
    }
    auto result = expression;
    for (auto& operand : result.operands) {
        operand = substitute_process_values(operand, environment);
    }
    if (result.kind == "select" && expression.operands[0].kind == "signal" &&
        !(in_function && expression.operands[0].module_capture)) {
        const auto written = environment.assigned.find(expression.operands[0].value);
        if (written != environment.assigned.end() && written->second.partial_write) {
            auto selected = process_slice(result.operands[0], std::stoull(result.operands[1].value),
                expression.width, expression.location);
            selected.is_signed = expression.is_signed;
            selected.enum_type = expression.enum_type;
            return selected;
        }
    }
    return result;
}

TypedExpression lower_process_expression(
    const frontend::ExpressionSpan& span,
    const std::vector<frontend::Token>& tokens,
    const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants,
    const CombinationalEnvironment& environment,
    std::uint64_t context_width,
    bool assignment, bool four_state, AggregateExpressionTypes* aggregate_types = nullptr) {
    ExpressionParser parser(tokens, span, signals, constants, context_width, four_state,
        environment.subprograms, environment.subprogram_expansion, false, environment.compact_loop_reads);
    parser.capture_nested_arguments_from(environment);
    return substitute_process_values(parser.parse(assignment, aggregate_types), environment);
}

std::optional<TypedExpression> append_priority_choice(const TypedExpression& condition,
    const TypedExpression& yes, const TypedExpression& no, const frontend::SourceLocation& location) {
    if (yes.width != no.width || yes.width > 64 || yes.is_signed || no.is_signed ||
        yes.enum_type || no.enum_type || condition.kind != "binary" || condition.value != "&&") return std::nullopt;
    for (std::size_t side = 0; side < 2; ++side) {
        const auto& test = condition.operands[side];
        if (test.kind != "unary" || test.value != "!" || test.operands.front().width != 1) continue;
        for (auto bit = yes.width; bit-- > 0;) {
            const auto set = [&](const TypedExpression& value) {
                return ExpressionParser::constant_truth(process_slice(value, bit, 1, location));
            };
            if (set(yes) != true ||
                !same_loop_value(test.operands.front(), process_slice(no, bit, 1, location))) continue;
            const auto* tail = &no;
            std::vector<const TypedExpression*> earlier;
            // Earlier accepted candidates already set the flag. Keep them
            // ahead of the new candidate instead of reading the full old value
            // both in the condition and again in the hold arm.
            while (tail->kind == "conditional" && tail->value == "if" && set(tail->operands[1]) == true) {
                earlier.push_back(tail);
                tail = &tail->operands[2];
            }
            if (set(*tail) != false) continue;
            auto result = procedural_choice(condition.operands[1 - side], yes, *tail, location);
            for (auto previous = earlier.rbegin(); previous != earlier.rend(); ++previous) {
                const auto& choice = **previous;
                result = {"conditional", choice.value, choice.width, choice.is_signed, choice.location,
                    {choice.operands[0], choice.operands[1], std::move(result)}};
            }
            return result;
        }
    }
    return std::nullopt;
}

TypedExpression merge_procedural_value(const TypedExpression& condition, const TypedExpression& yes,
    const TypedExpression& no, const frontend::SourceLocation& location) {
    if (same_loop_value(yes, no)) return no;
    if (yes.kind == "binary" && (yes.value == "+" || yes.value == "-") &&
        yes.width == no.width && yes.is_signed == no.is_signed && !yes.enum_type && !no.enum_type &&
        same_loop_value(yes.operands[0], no) && yes.operands[1].width == no.width &&
        yes.operands[1].is_signed == no.is_signed) {
        // Factor a guarded accumulation without duplicating the old prefix.
        const TypedExpression zero{"constant", "0", no.width, no.is_signed, location, {}};
        return {"binary", yes.value, no.width, no.is_signed, yes.location,
            {no, procedural_choice(condition, yes.operands[1], zero, location)}};
    }
    if (yes.kind == "conditional" && yes.value == "if" && yes.width == no.width &&
        yes.is_signed == no.is_signed && !yes.enum_type && !no.enum_type &&
        same_loop_value(yes.operands[2], no) && yes.operands[1].width == no.width &&
        yes.operands[1].is_signed == no.is_signed && !yes.operands[1].enum_type) {
        // A conditional update inside a guarded update has a single hold arm.
        return procedural_choice(loop_and(condition, yes.operands[0]), yes.operands[1], no, location);
    }
    if (auto priority = append_priority_choice(condition, yes, no, location)) return std::move(*priority);
    if ((yes.kind != "concatenation" && no.kind != "concatenation") || yes.width != no.width ||
        yes.is_signed != no.is_signed || yes.enum_type || no.enum_type) {
        return procedural_choice(condition, yes, no, location);
    }
    // Packed writes can leave different boundaries in the two alternatives.
    // Align them before merging so a conditional word update keeps the other words.
    std::set<std::uint64_t> boundaries{0, yes.width};
    const auto collect = [&](const auto& self, const TypedExpression& value, std::uint64_t high) -> void {
        if (value.kind == "concatenation") {
            for (const auto& operand : value.operands) {
                self(self, operand, high);
                high -= operand.width;
            }
        } else {
            boundaries.insert(high - value.width);
        }
    };
    collect(collect, yes, yes.width);
    collect(collect, no, no.width);
    std::vector<TypedExpression> parts;
    auto high = yes.width;
    for (auto cut = std::next(boundaries.rbegin()); cut != boundaries.rend(); ++cut) {
        const auto width = high - *cut;
        auto a = process_slice(yes, *cut, width, location);
        auto b = process_slice(no, *cut, width, location);
        parts.push_back(same_loop_value(a, b) ? std::move(b) : procedural_choice(condition, a, b, location));
        high = *cut;
    }
    auto merged = process_concatenation(std::move(parts), yes.width, location);
    convert_context_operand(merged, yes.width, yes.is_signed);
    return merged;
}

CombinationalEnvironment merge_combinational_environments(
    const TypedExpression& condition,
    const CombinationalEnvironment& when_true,
    const CombinationalEnvironment& when_false,
    const frontend::SourceLocation& location) {
    CombinationalEnvironment result;
    if (!can_continue(when_true) || !can_continue(when_false)) {
        result = can_continue(when_true) ? when_true : when_false;
        result.subprogram_exit = merge_subprogram_exits(condition, when_true.subprogram_exit,
            when_false.subprogram_exit, location);
        return result;
    }
    result.subprogram_exit = merge_subprogram_exits(condition, when_true.subprogram_exit, when_false.subprogram_exit, location);
    result.locals = when_false.locals;
    result.subprograms = when_false.subprograms;
    result.subprogram_expansion = when_false.subprogram_expansion;
    result.touched = when_false.touched;
    result.task_effects = when_false.task_effects;
    result.compact_loop_reads = when_false.compact_loop_reads;
    result.loop_value_writer = when_false.loop_value_writer;
    result.loop_break = merge_loop_flag(condition, when_true.loop_break, when_false.loop_break, location);
    result.loop_skip = merge_loop_flag(condition, when_true.loop_skip, when_false.loop_skip, location);
    for (const auto& [name, false_value] : when_false.values) {
        const auto true_value = when_true.values.find(name);
        if (true_value == when_true.values.end()) {
            throw LoweringError(location,
                "inconsistent procedural symbol state while lowering always_comb");
        }
        if (when_true.loop_skip || when_false.loop_skip) {
            result.values.emplace(name, select_loop_value(condition, true_value->second, false_value, location));
        } else if (when_true.subprograms && when_true.subprograms->dynamic_packed_reads) {
            result.values.emplace(name, merge_procedural_value(condition, true_value->second, false_value, location));
        } else if (serialize_expression(true_value->second) == serialize_expression(false_value)) {
            result.values.emplace(name, false_value);
        } else {
            result.values.emplace(name, procedural_choice(condition, true_value->second, false_value, location));
        }
        const auto true_assigned = when_true.assigned.find(name);
        const auto false_assigned = when_false.assigned.find(name);
        if (true_assigned == when_true.assigned.end() ||
            false_assigned == when_false.assigned.end()) {
            throw LoweringError(location,
                "inconsistent assignment state while lowering always_comb");
        }
        result.assigned.emplace(name,
            true_assigned->second.common(false_assigned->second));
    }
    return result;
}

// Continue lowering under the assertion that the current loop body has not
// jumped. A skipped path retains prior blocking values and pending NBA writes.
template <typename State, typename Execute, typename Merge>
void on_active_loop_paths(CombinationalEnvironment& environment, State& value,
                          const frontend::SourceLocation& location, Execute execute, Merge merge) {
    if (!environment.loop_skip) {
        execute(environment, value);
        return;
    }
    const auto skip = *environment.loop_skip;
    const auto known = ExpressionParser::constant_truth(skip);
    if (known == true) return;
    auto before = environment;
    environment.loop_break.reset();
    environment.loop_skip.reset();
    if (known == false) {
        execute(environment, value);
        return;
    }
    auto skipped_value = value;
    execute(environment, value);
    auto merged = merge_combinational_environments(skip, before, environment, location);
    // Existing jumps occur only in the skipped branch. Keep their original
    // predicates when the active branch introduced no jump of that kind.
    if (!environment.loop_break) merged.loop_break = std::move(before.loop_break);
    if (!environment.loop_skip) merged.loop_skip = std::move(before.loop_skip);
    environment = std::move(merged);
    value = merge(skip, skipped_value, value, location);
}

template <typename State, typename Execute, typename Merge>
void lower_block_children(const std::vector<frontend::StatementSyntax>& children,
    CombinationalEnvironment& environment, State& value, Execute execute, Merge merge) {
    const auto lower = [&](const auto& self, auto child, auto& frame, auto& state) -> void {
        for (; child != children.end() && can_continue(frame); ++child) {
            if (frame.loop_skip) {
                on_active_loop_paths(frame, state, child->location, [&](auto& active, auto& next) {
                    self(self, child, active, next);
                }, merge);
                break;
            }
            execute(*child, frame, state);
        }
    };
    lower(lower, children.begin(), environment, value);
}

std::monostate merge_loop_values(const TypedExpression&, std::monostate, std::monostate,
                                 const frontend::SourceLocation&) {
    return {};
}

bool may_break_current_loop(const frontend::StatementSyntax& statement) {
    if (statement.kind == frontend::StatementKind::Break) return true;
    if (statement.loop || statement.foreach_loop) return false;
    const auto has_break = [](const auto& children) {
        return std::any_of(children.begin(), children.end(), may_break_current_loop);
    };
    return has_break(statement.body) || has_break(statement.else_body) ||
        std::any_of(statement.case_items.begin(), statement.case_items.end(),
            [&](const auto& item) { return has_break(item.statements); });
}

template <typename State, typename Execute, typename Merge>
void lower_static_loop(const frontend::StatementSyntax& statement,
    const std::vector<frontend::Token>& tokens, const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants, ProcessExpansion& budget,
    CombinationalEnvironment& environment, State& value, Execute execute, Merge merge) {
    auto enclosing_break = std::exchange(environment.loop_break, std::nullopt);
    auto enclosing_skip = std::exchange(environment.loop_skip, std::nullopt);
    const bool may_break = may_break_current_loop(statement.body.front());
    const bool enclosing_compact_reads = environment.compact_loop_reads;
    environment.compact_loop_reads |= may_break;
    const bool save_counter_at_break = statement.loop && !statement.loop->declares_variable && may_break;
    const auto counter = expand_procedural_loop(statement, tokens, signals, constants, budget,
        environment.subprogram_expansion != nullptr,
        [&](const auto& expression) { return substitute_process_values(expression, environment); },
        [&](const auto& scoped) {
            if (!can_continue(environment)) return;
            environment.loop_skip = environment.loop_break;
            on_active_loop_paths(environment, value, statement.location, [&](auto& active, auto& next) {
                if (save_counter_at_break) store_loop_counter(statement, scoped.at(statement.loop->variable), active);
                execute(scoped, active, next);
            }, merge);
            if (environment.loop_break) budget.check_expression(*environment.loop_break, statement.location);
            if (environment.loop_skip && (!environment.loop_break ||
                !same_loop_value(*environment.loop_skip, *environment.loop_break))) {
                budget.check_expression(*environment.loop_skip, statement.location);
            }
        });
    if (counter && can_continue(environment)) {
        environment.loop_skip = environment.loop_break;
        on_active_loop_paths(environment, value, statement.location, [&](auto& active, auto&) {
            store_loop_counter(statement, *counter, active);
        }, merge);
    }
    environment.loop_break = std::move(enclosing_break);
    environment.loop_skip = std::move(enclosing_skip);
    environment.compact_loop_reads = enclosing_compact_reads;
}


template <typename Execute>
void with_procedural_locals(const frontend::StatementSyntax& block,
    const std::vector<frontend::Token>& tokens,
    const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants,
    CombinationalEnvironment& environment, bool four_state, Execute execute) {
    if (block.local_declarations.empty()) {
        execute(signals);
        return;
    }

    auto scoped = signals;
    for (const auto& declaration : block.local_declarations) {
        const auto visible = scoped.find(declaration.name);
        const bool duplicates_signal = visible != scoped.end() && visible->second.role != "function_capture";
        const bool aliases_signal = std::any_of(scoped.begin(), scoped.end(), [&](const auto& entry) {
            return entry.second.name == declaration.name && entry.second.role != "function_capture";
        });
        if (duplicates_signal || constants.count(declaration.name) || aliases_signal) {
            throw LoweringError(declaration.location, "procedural local duplicates or shadows a declared name '"
                + declaration.name + "'", frontend::InputDiagnosticKind::Unsupported);
        }
        if (four_state && declaration.type == frontend::ScalarType::Bit) {
            throw LoweringError(declaration.location, "four-state procedural locals must use logic",
                frontend::InputDiagnosticKind::Unsupported);
        }
        const auto& name = declaration.name;
        const frontend::PortSyntax type{name, declaration.location, frontend::PortDirection::Input,
            declaration.type, declaration.is_signed, declaration.packed_range, declaration.packed_fields,
            declaration.enum_type, declaration.additional_packed_ranges, declaration.unpacked_range};
        auto local = ExpressionParser::subprogram_value_type(type, tokens, constants, four_state);
        const auto width = local.width;
        local.role = "local";
        scoped.insert_or_assign(name, std::move(local));
        environment.locals.insert(name);
        environment.assigned.emplace(name, ProcessCoverage{});
        // This placeholder can feed overwritten slices. A read that can observe
        // an unassigned part of the local fails before T-IR is published.
        environment.values.emplace(name, TypedExpression{"constant", "0", width,
            declaration.is_signed, declaration.location, {}});
    }

    execute(scoped);
    for (const auto& declaration : block.local_declarations) {
        environment.values.erase(declaration.name);
        environment.assigned.erase(declaration.name);
        environment.locals.erase(declaration.name);
    }
}

bool contains_runtime_pattern(const std::vector<frontend::Token>& tokens, frontend::ExpressionSpan span) {
    return std::any_of(tokens.begin() + span.first_token, tokens.begin() + span.after_last_token,
        [](const auto& token) { return static_cast<bool>(token.assignment_pattern); });
}

template <typename LowerLeaf, typename LowerCondition, typename LowerPattern, typename Merge>
TypedExpression lower_pattern_value(const std::vector<frontend::Token>& tokens, frontend::ExpressionSpan span,
    const std::vector<frontend::AssignmentPatternEntry>* direct_pattern, bool scan_array_arms,
    const LowerLeaf& lower_leaf, const LowerCondition& lower_condition,
    const LowerPattern& lower_pattern, const Merge& merge) {
    if (direct_pattern) return lower_pattern(span, *direct_pattern);
    const bool has_pattern = contains_runtime_pattern(tokens, span);
    if (!has_pattern && !scan_array_arms) return lower_leaf(span);
    const auto& first = tokens[span.first_token];
    if (first.assignment_pattern && first.assignment_pattern->token_count == span.after_last_token - span.first_token) {
        return lower_pattern(span, first.assignment_pattern->entries);
    }
    const auto recurse = [&](frontend::ExpressionSpan arm) {
        return lower_pattern_value(tokens, arm, nullptr, scan_array_arms, lower_leaf, lower_condition,
            lower_pattern, merge);
    };
    std::size_t depth = 0;
    std::size_t nested_choices = 0;
    std::optional<std::size_t> question;
    bool leading_group = first.text == "(";
    for (auto i = span.first_token; i < span.after_last_token; ++i) {
        const auto& token = tokens[i];
        if (token.text == "(" || token.text == "[" || token.text == "{" || token.text == "'{") {
            ++depth;
        } else if (token.text == ")" || token.text == "]" || token.text == "}") {
            --depth;
            if (depth == 0 && leading_group) {
                if (i + 1 == span.after_last_token) {
                    return recurse({span.first_token + 1, i});
                }
                leading_group = false;
            }
        } else if (depth == 0 && token.text == "?") {
            if (!question) question = i;
            ++nested_choices;
        } else if (depth == 0 && token.text == ":" && question && --nested_choices == 0) {
            auto condition = lower_condition({span.first_token, *question});
            auto when_true = recurse({*question + 1, i});
            auto when_false = recurse({i + 1, span.after_last_token});
            return merge(std::move(condition), std::move(when_true), std::move(when_false), first.location);
        }
    }
    if (!has_pattern) return lower_leaf(span);
    throw LoweringError(first.location, "assignment pattern requires a whole assignment value or conditional arm",
                        frontend::InputDiagnosticKind::Unsupported);
}

template <typename LowerValue, typename LowerPattern>
TypedExpression lower_packed_pattern_value(const std::vector<frontend::Token>& tokens,
    frontend::ExpressionSpan span, std::uint64_t width, bool is_signed,
    const std::vector<frontend::AssignmentPatternEntry>* direct_pattern, const LowerValue& lower,
    const LowerPattern& lower_pattern) {
    return lower_pattern_value(tokens, span, direct_pattern, false,
        [&](frontend::ExpressionSpan arm) {
            auto value = lower(arm, width, true);
            if (value.width != width) {
                throw LoweringError(value.location, "conditional packed pattern arm requires the destination width",
                                    frontend::InputDiagnosticKind::Unsupported);
            }
            convert_context_operand(value, width, is_signed);
            return value;
        },
        [&](frontend::ExpressionSpan condition) { return lower_boolean_condition(lower(condition, 0, false)); },
        lower_pattern,
        [&](TypedExpression condition, TypedExpression when_true, TypedExpression when_false,
            const frontend::SourceLocation& location) -> TypedExpression {
            return {"conditional", "?:", width, is_signed, location,
                {std::move(condition), std::move(when_true), std::move(when_false)}};
        });
}

template <typename LowerValue>
TypedExpression lower_dimension_pattern(const std::vector<frontend::Token>& tokens,
    const TIRSignal& signal, bool whole_destination, frontend::ExpressionSpan expression,
    const std::vector<frontend::AssignmentPatternEntry>& entries, const frontend::SourceLocation& location,
    const std::map<std::string, TIRSignal>& signals, const std::map<std::string, TIRConstant>& constants,
    const LowerValue& lower, bool allow_root_index_keys = true);

template <typename LowerValue>
TypedExpression lower_struct_assignment(const std::vector<frontend::Token>& tokens, frontend::ExpressionSpan span,
    const elaboration::PackedMembers& members, std::uint64_t width, bool is_signed,
    const std::vector<frontend::AssignmentPatternEntry>* direct_pattern,
    const std::map<std::string, TIRSignal>& signals, const std::map<std::string, TIRConstant>& constants,
    const LowerValue& lower);

bool compatible_struct_expression(const std::vector<frontend::Token>& tokens, frontend::ExpressionSpan span,
    const std::map<std::string, TIRSignal>& signals, const std::map<std::string, TIRConstant>& constants,
    const elaboration::PackedMembers& members, std::uint64_t width, const AggregateExpressionTypes& aggregate_types,
    const std::vector<frontend::PackedDimension>& dimensions = {});

template <typename LowerValue>
TypedExpression lower_struct_pattern(const std::vector<frontend::Token>& tokens, std::size_t start,
    const elaboration::PackedMembers& members, std::uint64_t width, bool is_signed,
    const std::vector<frontend::AssignmentPatternEntry>& entries,
    const std::map<std::string, TIRSignal>& signals, const std::map<std::string, TIRConstant>& constants,
    const LowerValue& lower) {
    const auto& location = tokens[start].location;
    if (members.empty()) {
        throw LoweringError(location, "nested assignment pattern requires a packed struct field",
                            frontend::InputDiagnosticKind::Unsupported);
    }
    std::vector<TypedExpression> fields;
    for (const auto& [name, entry] : elaboration::bind_struct_pattern(members, entries, location)) {
        const auto& field = members.at(name);
        const auto prefix = name + ".";
        auto value = [&] {
            const frontend::ExpressionSpan expression = entry->value
                ? frontend::ExpressionSpan{start + entry->value->first_token, start + entry->value->after_last_token}
                : frontend::ExpressionSpan{start, start};
            const bool plain_value = entry->value && !contains_runtime_pattern(tokens, expression);
            auto first_child = members.lower_bound(prefix);
            const bool has_children = first_child != members.end() &&
                first_child->first.compare(0, prefix.size(), prefix) == 0;
            const bool aggregate_array = field.dimensions.size() > 1 ||
                (!field.dimensions.empty() && (has_children || field.enum_type));
            if (plain_value && (entry->key != "default" || !(has_children || aggregate_array))) {
                return lower(expression, field.width, true);
            }
            elaboration::PackedMembers descendants;
            for (auto it = first_child; it != members.end() &&
                 it->first.compare(0, prefix.size(), prefix) == 0; ++it) {
                auto member = it->second;
                member.offset -= field.offset;
                descendants.emplace(it->first.substr(prefix.size()), std::move(member));
            }
            if (plain_value) {
                AggregateExpressionTypes aggregate_types;
                auto value = lower(expression, field.width, true, &aggregate_types);
                if ((!field.enum_type || value.enum_type == field.enum_type) &&
                    compatible_struct_expression(tokens, expression, signals, constants, descendants,
                                                 field.width, aggregate_types, field.dimensions))
                    return value;
                if (aggregate_array) {
                    const TIRSignal layout{name, field.width, field.is_signed, "", entry->location,
                        std::nullopt, std::nullopt, std::move(descendants), field.dimensions, false, field.enum_type};
                    return lower_dimension_pattern(tokens, layout, true, {start, start}, {*entry},
                        entry->location, signals, constants, lower);
                }
                return lower_struct_pattern(tokens, start, descendants, field.width, field.is_signed,
                    {*entry}, signals, constants, lower);
            }
            if (!field.dimensions.empty() || (field.bounds && descendants.empty() && !field.enum_type)) {
                const TIRSignal layout{name, field.width, field.is_signed, "", entry->location,
                    field.bounds ? std::optional{field.bounds->first} : std::nullopt,
                    field.bounds ? std::optional{field.bounds->second} : std::nullopt,
                    std::move(descendants), field.dimensions, false, field.enum_type};
                return lower_packed_pattern_value(tokens, expression, field.width, field.is_signed,
                    entry->value ? nullptr : &entry->nested, lower,
                    [&](frontend::ExpressionSpan pattern_span, const auto& entries) {
                        return lower_dimension_pattern(tokens, layout, true, pattern_span, entries,
                            entry->location, signals, constants, lower);
                    });
            }
            return lower_struct_assignment(tokens, expression, descendants, field.width, field.is_signed,
                entry->value ? nullptr : &entry->nested, signals, constants, lower);
        }();
        if (field.enum_type && field.dimensions.empty() && value.enum_type != field.enum_type) {
            throw LoweringError(entry->location, "struct pattern field requires a value of the same enum type");
        }
        value = resize_assignment(std::move(value), field.width, field.is_signed);
        convert_context_operand(value, field.width, false);
        fields.push_back(std::move(value));
    }
    auto value = process_concatenation(std::move(fields), width, location);
    convert_context_operand(value, width, is_signed);
    return value;
}

template <typename LowerValue>
TypedExpression lower_struct_assignment(const std::vector<frontend::Token>& tokens, frontend::ExpressionSpan span,
    const elaboration::PackedMembers& members, std::uint64_t width, bool is_signed,
    const std::vector<frontend::AssignmentPatternEntry>* direct_pattern,
    const std::map<std::string, TIRSignal>& signals, const std::map<std::string, TIRConstant>& constants,
    const LowerValue& lower) {
    return lower_packed_pattern_value(tokens, span, width, is_signed, direct_pattern, lower,
        [&](frontend::ExpressionSpan pattern_span, const auto& entries) {
            return lower_struct_pattern(tokens, pattern_span.first_token, members, width, is_signed,
                entries, signals, constants, lower);
        });
}

struct PackedSubscript {
    std::size_t close;
    std::optional<std::size_t> range;
};

std::optional<PackedSubscript> packed_subscript(const std::vector<frontend::Token>& tokens,
    std::size_t open, std::size_t end) {
    if (open >= end || tokens[open].text != "[") return std::nullopt;
    std::size_t depth = 1;
    std::size_t conditional_depth = 0;
    std::optional<std::size_t> range;
    for (auto i = open + 1; i < end; ++i) {
        const auto& token = tokens[i].text;
        if (token == "[") ++depth;
        else if (token == "]" && --depth == 0) return PackedSubscript{i, range};
        if (depth != 1) continue;
        if (token == "?") {
            ++conditional_depth;
        } else if (token == ":" && conditional_depth != 0) {
            --conditional_depth;
        } else if (token == ":" || token == "+:" || token == "-:") {
            if (range) return std::nullopt;
            range = i;
        }
    }
    return std::nullopt;
}

bool single_index_destination(const std::vector<frontend::Token>& tokens, frontend::ExpressionSpan span) {
    const auto subscript = packed_subscript(tokens, span.first_token + 1, span.after_last_token);
    return subscript && !subscript->range && subscript->close + 1 == span.after_last_token;
}

bool unpacked_slice_destination(const TIRSignal& signal, const std::vector<frontend::Token>& tokens,
                                frontend::ExpressionSpan span) {
    if (!signal.unpacked_array) return false;
    const auto subscript = packed_subscript(tokens, span.first_token + 1, span.after_last_token);
    return subscript && subscript->range && subscript->close + 1 == span.after_last_token;
}

struct SelectedStructPattern {
    struct Index {
        frontend::ExpressionSpan expression;
        frontend::PackedBounds bounds;
        std::uint64_t stride;
    };
    struct IndexedRange {
        Index base;
        std::uint64_t count;
        bool increasing;
    };
    elaboration::PackedMembers members;
    std::vector<Index> indices;
    std::optional<IndexedRange> indexed_range;
    std::optional<frontend::PackedSelection> rhs_overlap;
    std::optional<std::string> enum_type;
    std::vector<frontend::PackedDimension> dimensions;
    bool unpacked_slice = false;
    bool slice_key_bounds_available = false;
    std::uint64_t offset = 0;
    std::uint64_t width = 0;
    bool is_signed = false;
};

std::optional<SelectedStructPattern> selected_struct_pattern_type(const TIRSignal& signal,
    const std::vector<frontend::Token>& tokens, frontend::ExpressionSpan span,
    const std::map<std::string, TIRSignal>& signals, const std::map<std::string, TIRConstant>& constants,
    bool allow_range = false, bool allow_runtime_base = false, bool allow_vector_field = false,
    bool retain_trailing_dimensions = false, bool allow_whole_value = false) {
    auto cursor = span.first_token + 1;
    if (cursor == span.after_last_token) return std::nullopt;
    const auto subscript = signal.packed_members.empty() && allow_vector_field && allow_runtime_base &&
        signal.packed_dimensions.empty() && signal.packed_left_index && signal.packed_right_index && !signal.enum_type
        ? packed_subscript(tokens, cursor, span.after_last_token) : std::nullopt;
    const bool vector_range = subscript && subscript->range && subscript->close + 1 == span.after_last_token &&
        tokens[*subscript->range].text != ":";
    if (signal.packed_members.empty() && !vector_range) return std::nullopt;
    SelectedStructPattern result;
    auto* dimensions = &signal.packed_dimensions;
    std::vector<frontend::PackedDimension> vector_dimension;
    if (vector_range) {
        vector_dimension = {{{*signal.packed_left_index, *signal.packed_right_index}, false}};
        dimensions = &vector_dimension;
    }
    bool selected_leaf_field = vector_range;
    result.width = signal.width;
    result.is_signed = signal.is_signed;
    std::string path;
    for (;;) {
        for (auto dimension = dimensions->begin(); dimension != dimensions->end(); ++dimension) {
            if (retain_trailing_dimensions && cursor == span.after_last_token) {
                result.dimensions.assign(dimension, dimensions->end());
                break;
            }
            const auto subscript = packed_subscript(tokens, cursor, span.after_last_token);
            if (!subscript) return std::nullopt;
            const auto count = frontend::packed_extent(dimension->bounds);
            const auto stride = result.width / count;
            if (subscript->range) {
                if (!allow_range || subscript->close + 1 != span.after_last_token) return std::nullopt;
                result.unpacked_slice = signal.unpacked_array && path.empty() && dimension == dimensions->begin();
                const auto separator = *subscript->range;
                const auto& marker = tokens[separator];
                const auto evaluate = [&](frontend::ExpressionSpan bound) -> std::optional<std::int64_t> {
                    ExpressionParser parser(tokens, bound, signals, constants, 0, false,
                        nullptr, nullptr, allow_runtime_base);
                    try {
                        return parser.evaluate_constant_integer(parser.parse());
                    } catch (const LoweringError&) {
                        return std::nullopt;
                    }
                };
                const frontend::ExpressionSpan base{cursor + 1, separator};
                const auto first = evaluate(base);
                const auto last = evaluate({separator + 1, subscript->close});
                if (!last || (!first && (marker.text == ":" || !allow_runtime_base))) {
                    throw LoweringError(marker.location, "struct pattern range requires constant bounds and base",
                                        frontend::InputDiagnosticKind::Unsupported);
                }
                const auto direction = dimension->bounds.first >= dimension->bounds.second ? 1 : -1;
                const bool fixed_range = marker.text == ":";
                const bool increasing = marker.text == "+:";
                if (fixed_range && (direction > 0 ? *first < *last : *first > *last))
                    throw LoweringError(marker.location, "part-select direction must match the declared packed range");
                if (!fixed_range && *last <= 0)
                    throw LoweringError(marker.location, "indexed part-select width must be positive");
                if (!fixed_range && result.unpacked_slice && static_cast<std::uint64_t>(*last) > count)
                    throw LoweringError(marker.location, "indexed unpacked slice width must fit the selected dimension");
                const auto range_count = fixed_range ? frontend::packed_extent({*first, *last})
                                                     : static_cast<std::uint64_t>(*last);
                if (range_count == 0 || range_count > PackedValue::max_width / stride)
                    throw LoweringError(marker.location, "struct pattern range exceeds the packed profile width limit",
                                        frontend::InputDiagnosticKind::Unsupported);
                const auto distance = static_cast<std::int64_t>(range_count - 1);
                frontend::PackedBounds bounds = direction > 0 ?
                    frontend::PackedBounds{distance, 0} : frontend::PackedBounds{0, distance};
                if (!first) {
                    result.indexed_range = SelectedStructPattern::IndexedRange{
                        {base, dimension->bounds, stride}, range_count, increasing};
                    // A variable-base indexed select has a fixed pattern type.
                    // Its labels anchor to the low bound for +: and the high bound for -:.
                    const auto [low, high] = std::minmax(dimension->bounds.first, dimension->bounds.second);
                    const bool representable = increasing
                        ? low <= std::numeric_limits<std::int64_t>::max() - distance
                        : high >= std::numeric_limits<std::int64_t>::min() + distance;
                    if (representable) {
                        const auto key_low = increasing ? low : high - distance;
                        const auto key_high = increasing ? low + distance : high;
                        bounds = direction > 0 ? frontend::PackedBounds{key_high, key_low} :
                            frontend::PackedBounds{key_low, key_high};
                        result.slice_key_bounds_available = true;
                    }
                } else {
                    const auto [low, high] = std::minmax(dimension->bounds.first, dimension->bounds.second);
                    const auto start = fixed_range ? *last : *first;
                    const auto start_delta = fixed_range ? 0 :
                        (direction > 0 ? (increasing ? 0 : -distance) : (increasing ? distance : 0));
                    const auto selected_label = [&](std::uint64_t lane) -> std::optional<std::int64_t> {
                        const auto delta = start_delta + direction * static_cast<std::int64_t>(lane);
                        if ((delta > 0 && start > std::numeric_limits<std::int64_t>::max() - delta) ||
                            (delta < 0 && start < std::numeric_limits<std::int64_t>::min() - delta))
                            return std::nullopt;
                        return start + delta;
                    };
                    const auto slice_right = selected_label(0);
                    const auto slice_left = selected_label(range_count - 1);
                    if (slice_left && slice_right) {
                        bounds = {*slice_left, *slice_right};
                        result.slice_key_bounds_available = true;
                    }
                    frontend::PackedSelection overlap{0, 0};
                    for (std::uint64_t lane = 0; lane < range_count; ++lane) {
                        const auto label = selected_label(lane);
                        if (!label || *label < low || *label > high) continue;
                        if (overlap.width == 0) {
                            const auto first_lane = frontend::resolve_packed_select(dimension->bounds, count, *label, std::nullopt);
                            result.offset += first_lane.offset * stride;
                            overlap.offset = lane * stride;
                        }
                        overlap.width += stride;
                    }
                    if (overlap.width != range_count * stride) result.rhs_overlap = overlap;
                }
                result.width = range_count * stride;
                result.is_signed = false;
                result.dimensions.push_back({bounds, dimension->signed_element});
                result.dimensions.insert(result.dimensions.end(), dimension + 1, dimensions->end());
                cursor = subscript->close + 1;
                break;
            }
            result.width = stride;
            result.indices.push_back({{cursor + 1, subscript->close}, dimension->bounds, stride});
            result.is_signed = dimension->signed_element;
            cursor = subscript->close + 1;
        }
        if (cursor == span.after_last_token) break;
        if (tokens[cursor].text != "." || cursor + 1 >= span.after_last_token) return std::nullopt;
        if (!path.empty()) path += ".";
        path += tokens[cursor + 1].text;
        cursor += 2;
        const auto field = signal.packed_members.find(path);
        if (field == signal.packed_members.end()) return std::nullopt;
        result.offset = field->second.offset;
        result.width = field->second.width;
        result.is_signed = field->second.is_signed;
        dimensions = &field->second.dimensions;
        const bool field_slice = (field->second.bounds || !dimensions->empty()) &&
            cursor < span.after_last_token && tokens[cursor].text == "[";
        const bool whole_field = allow_whole_value && cursor == span.after_last_token && dimensions->empty();
        selected_leaf_field = allow_vector_field && (whole_field || (field_slice && !field->second.enum_type));
        if (whole_field) result.enum_type = field->second.enum_type;
        if (selected_leaf_field && field_slice && dimensions->empty()) {
            vector_dimension = {{*field->second.bounds, false}};
            dimensions = &vector_dimension;
        }
    }
    if (path.empty()) {
        result.members = signal.packed_members;
    } else {
        const auto prefix = path + ".";
        for (auto member = signal.packed_members.lower_bound(prefix);
             member != signal.packed_members.end() && member->first.compare(0, prefix.size(), prefix) == 0;
             ++member) {
            result.members.emplace(member->first.substr(prefix.size()), member->second);
        }
    }
    if (result.members.empty() && !selected_leaf_field) return std::nullopt;
    if (allow_vector_field && !result.members.empty() && !result.unpacked_slice &&
        !(allow_whole_value && !result.indices.empty() && result.dimensions.empty()))
        return std::nullopt;
    return result;
}

std::uint64_t static_struct_destination_offset(const SelectedStructPattern& destination,
    const std::vector<frontend::Token>& tokens, const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants, bool four_state,
    const frontend::SourceLocation& location) {
    auto offset = destination.offset;
    for (const auto& index : destination.indices) {
        ExpressionParser parser(tokens, index.expression, signals, constants, 0, four_state);
        const auto value = parser.evaluate_constant_integer(parser.parse());
        try {
            offset += frontend::resolve_packed_select(index.bounds,
                frontend::packed_extent(index.bounds), value, std::nullopt).offset * index.stride;
        } catch (const std::invalid_argument& error) {
            throw LoweringError(location, error.what());
        }
    }
    return offset;
}

// Local packed indices increase in significance in the declaration's reverse order.
std::int64_t indexed_lane_delta(bool increasing, int direction, std::uint64_t count, std::uint64_t lane) {
    const auto distance = static_cast<std::int64_t>(count - 1);
    const auto low_delta = direction > 0 ? (increasing ? 0 : -distance) : (increasing ? distance : 0);
    return low_delta + direction * static_cast<std::int64_t>(lane);
}

TypedExpression lower_whole_array_value(const TIRSignal& destination,
    const std::vector<frontend::Token>& tokens, frontend::ExpressionSpan span,
    const std::map<std::string, TIRSignal>& signals, const std::map<std::string, TIRConstant>& constants,
    const frontend::SourceLocation& location, bool four_state, const SubprogramScope* functions,
    SubprogramExpansion* expansion = nullptr) {
    while (span.after_last_token > span.first_token + 1 &&
           tokens[span.first_token].text == "(" && tokens[span.after_last_token - 1].text == ")") {
        ++span.first_token;
        --span.after_last_token;
    }
    const auto matches = [&](const TIRSignal& source) {
        return source.unpacked_array && source.enum_type == destination.enum_type &&
            elaboration::matching_array_element_layout(destination.width, source.width,
                destination.packed_dimensions, source.packed_dimensions, destination.packed_members, source.packed_members);
    };
    if (span.first_token < span.after_last_token && tokens[span.first_token].kind == frontend::TokenKind::Identifier) {
        auto end = span.first_token;
        const auto name = frontend::read_scoped_name(tokens, end, span.after_last_token);
        const auto signal = signals.find(name);
        const auto found = constants.find(name);
        const auto* constant = signal == signals.end() && found != constants.end() ? &found->second : nullptr;
        std::optional<TIRSignal> constant_layout;
        if (constant) {
            constant_layout.emplace(name, constant->width, constant->is_signed, "", constant->location,
                std::nullopt, std::nullopt,
                constant->packed_members ? *constant->packed_members : elaboration::PackedMembers{},
                constant->packed_dimensions, constant->unpacked_array, constant->enum_type);
        }
        const auto* source = signal != signals.end() ? &signal->second :
            (constant_layout ? &*constant_layout : nullptr);
        const auto storage_value = [&] {
            if (!constant) return TypedExpression{"signal", name, source->width, false, location, {}, source->enum_type};
            const auto value = constant->wide_value ? elaboration::packed_literal_text(*constant->wide_value) :
                elaboration::integral_value_text(constant->value, false);
            return TypedExpression{"constant", value, source->width, false, location, {}, source->enum_type};
        };
        if (source && end == span.after_last_token && matches(*source)) return storage_value();
        if (source && source->unpacked_array && !source->packed_members.empty() && end < span.after_last_token) {
            const auto slice = selected_struct_pattern_type(*source, tokens, {end - 1, span.after_last_token},
                                                            signals, constants, true, true);
            if (slice && slice->unpacked_slice) {
                const TIRSignal layout{"", slice->width, false, "", location, std::nullopt, std::nullopt,
                    slice->members, slice->dimensions, true, source->enum_type};
                if (!matches(layout))
                    throw LoweringError(location, "unpacked array slice requires the same element type and count");
                const auto source_dim = source->packed_dimensions.front();
                const auto selected_count = frontend::packed_extent(slice->dimensions.front().bounds);
                const auto source_count = frontend::packed_extent(source_dim.bounds);
                const auto stride = source->width / source_count;
                const auto storage = constant && constant->array_elements
                    ? std::optional<TypedExpression>{} : std::optional{storage_value()};
                const auto cell = [&](std::uint64_t lane) {
                    if (storage) return process_slice(*storage, lane * stride, stride, location);
                    const auto& bits = constant->array_elements->at(source_count - 1 - lane);
                    return TypedExpression{"constant", elaboration::packed_literal_text(bits), stride,
                        false, location, {}};
                };
                const auto unknown = [&](std::uint64_t lane, const TypedExpression* base = nullptr) {
                    if (four_state) return TypedExpression{"literal", "'x", stride, false, location, {}};
                    std::vector<TypedExpression> identity;
                    if (base) identity.push_back(*base);
                    if (storage) identity.push_back(*storage);
                    return TypedExpression{"packed_invalid",
                        location.file + ":unpacked-slice:" + std::to_string(span.first_token) + ":" + std::to_string(lane),
                        stride, false, location, std::move(identity)};
                };
                std::vector<TypedExpression> parts;
                if (!slice->indexed_range) {
                    if (!slice->rhs_overlap && storage)
                        return process_slice(*storage, slice->offset, slice->width, location);
                    const auto overlap = slice->rhs_overlap.value_or(frontend::PackedSelection{0, slice->width});
                    for (auto lane = selected_count; lane-- != 0;) {
                        const auto bit = lane * stride;
                        parts.push_back(bit >= overlap.offset && bit - overlap.offset < overlap.width
                            ? cell((slice->offset + bit - overlap.offset) / stride) : unknown(lane));
                    }
                } else {
                    if (source_count > ProcessExpansion::default_node_limit / selected_count)
                        throw LoweringError(location, "indexed unpacked slice exceeds the procedural expansion limit",
                                            frontend::InputDiagnosticKind::Unsupported);
                    const auto& range = *slice->indexed_range;
                    auto base = ExpressionParser(tokens, range.base.expression, signals, constants, 0, four_state,
                        functions, expansion).parse();
                    const auto compare_width = std::max<std::uint64_t>(65, base.width);
                    const auto signed_base = base.is_signed;
                    convert_context_operand(base, compare_width, signed_base);
                    const auto direction = source_dim.bounds.first >= source_dim.bounds.second ? 1 : -1;
                    ProcessExpansion budget;
                    for (auto lane = selected_count; lane-- != 0;) {
                        auto value = unknown(lane, &base);
                        const auto delta = indexed_lane_delta(range.increasing, direction, selected_count, lane);
                        for (std::uint64_t i = 0; i < source_count; ++i) {
                            const auto label = source_dim.bounds.second + direction * static_cast<std::int64_t>(i);
                            const auto candidate = PackedValue::from_signed(compare_width, label)
                                .add(PackedValue::from_signed(compare_width, delta), true);
                            if (!signed_base && candidate.bit(compare_width - 1)) continue;
                            TypedExpression bound{"constant", elaboration::packed_literal_text(candidate, signed_base),
                                compare_width, signed_base, location, {}};
                            TypedExpression selected{"binary", four_state ? "===" : "==", 1, false,
                                location, {base, std::move(bound)}};
                            value = procedural_choice(selected, cell(i), value, location);
                        }
                        budget.check_expression(value, location);
                        parts.push_back(std::move(value));
                    }
                }
                return process_concatenation(std::move(parts), slice->width, location);
            }
        }
    }
    throw LoweringError(location, "whole unpacked array assignment requires a layout-compatible array",
                        frontend::InputDiagnosticKind::Unsupported);
}

bool compatible_struct_expression(const std::vector<frontend::Token>& tokens, frontend::ExpressionSpan span,
    const std::map<std::string, TIRSignal>& signals, const std::map<std::string, TIRConstant>& constants,
    const elaboration::PackedMembers& members, std::uint64_t width, const AggregateExpressionTypes& aggregate_types,
    const std::vector<frontend::PackedDimension>& dimensions) {
    if (span.first_token == span.after_last_token) return false;
    std::size_t depth = 0;
    std::size_t choices = 0;
    std::optional<std::size_t> question;
    const auto recurse = [&](frontend::ExpressionSpan part) {
        return compatible_struct_expression(tokens, part, signals, constants, members, width, aggregate_types, dimensions);
    };
    for (auto i = span.first_token; i < span.after_last_token; ++i) {
        const auto& token = tokens[i].text;
        if (token == "(" || token == "[" || token == "{" || token == "'{") {
            ++depth;
        } else if (token == ")" || token == "]" || token == "}") {
            if (--depth == 0 && i + 1 == span.after_last_token && tokens[span.first_token].text == "(") {
                return recurse({span.first_token + 1, i});
            }
        } else if (depth == 0 && token == "?") {
            if (!question) question = i;
            ++choices;
        } else if (depth == 0 && token == ":" && question && --choices == 0) {
            return recurse({*question + 1, i}) && recurse({i + 1, span.after_last_token});
        }
    }
    if (tokens[span.first_token].kind != frontend::TokenKind::Identifier) return false;
    auto cursor = span.first_token;
    const auto name = frontend::read_scoped_name(tokens, cursor, span.after_last_token);
    const auto matches = [&](const elaboration::PackedMembers& source, std::uint64_t base, std::uint64_t size,
                             const std::vector<frontend::PackedDimension>& source_dimensions) {
        return width == size && std::equal(dimensions.begin(), dimensions.end(),
            source_dimensions.begin(), source_dimensions.end(), [](const auto& a, const auto& b) {
                return a.bounds == b.bounds && a.signed_element == b.signed_element;
            }) && std::equal(members.begin(), members.end(), source.begin(), source.end(),
            [&](const auto& left, const auto& right) {
                const auto& x = left.second;
                const auto& y = right.second;
                return left.first == right.first && y.offset >= base && x.offset == y.offset - base &&
                    x.width == y.width && x.is_signed == y.is_signed && x.bounds == y.bounds &&
                    x.enum_type == y.enum_type &&
                    std::equal(x.dimensions.begin(), x.dimensions.end(), y.dimensions.begin(), y.dimensions.end(),
                        [](const auto& a, const auto& b) {
                            return a.bounds == b.bounds && a.signed_element == b.signed_element;
                        });
            });
    };
    const auto matches_signal = [&](const TIRSignal& signal) {
        if (cursor == span.after_last_token) {
            return !signal.unpacked_array && matches(signal.packed_members, 0, signal.width, signal.packed_dimensions);
        }
        const auto selected = selected_struct_pattern_type(signal, tokens, {cursor - 1, span.after_last_token},
            signals, constants, !dimensions.empty(), !dimensions.empty(), false, !dimensions.empty());
        return selected && !selected->unpacked_slice &&
            matches(selected->members, selected->offset, selected->width, selected->dimensions);
    };
    if (const auto formed = aggregate_types.find({span.first_token, span.after_last_token});
        formed != aggregate_types.end()) {
        const auto& type = formed->second;
        return !type.unpacked_array && matches(type.packed_members, 0, type.width, type.packed_dimensions);
    }
    const auto signal = signals.find(name);
    const auto constant = constants.find(name);
    if (signal != signals.end() && (constant == constants.end() || constant->second.kind != "loop"))
        return matches_signal(signal->second);
    if (constant == constants.end()) return false;
    const auto& value = constant->second;
    return matches_signal(TIRSignal{name, value.width, value.is_signed, "", value.location,
        std::nullopt, std::nullopt, value.packed_members ? *value.packed_members : elaboration::PackedMembers{},
        value.packed_dimensions, value.unpacked_array});
}

template <typename LowerValue>
TypedExpression lower_dimension_pattern(const std::vector<frontend::Token>& tokens,
    const TIRSignal& signal, bool whole_destination,
    frontend::ExpressionSpan expression, const std::vector<frontend::AssignmentPatternEntry>& entries,
    const frontend::SourceLocation& location, const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants, const LowerValue& lower, bool allow_root_index_keys) {
    const bool packed_vector = signal.packed_left_index && signal.packed_right_index &&
        signal.packed_members.empty();
    if (!whole_destination || (signal.packed_dimensions.empty() && !packed_vector)) {
        throw LoweringError(location, "assignment pattern requires a whole packed vector or fixed unpacked array",
                            frontend::InputDiagnosticKind::Unsupported);
    }
    const auto has_enum_fields = std::any_of(signal.packed_members.begin(), signal.packed_members.end(),
        [](const auto& member) { return member.second.enum_type.has_value(); });
    const auto lower_dimension = [&](const auto& self, std::size_t level, std::uint64_t storage_width,
            const std::vector<frontend::AssignmentPatternEntry>& values,
            const frontend::SourceLocation& pattern_location) -> TypedExpression {
        const auto dimension = signal.packed_dimensions.empty()
            ? frontend::PackedDimension{{*signal.packed_left_index, *signal.packed_right_index}, false}
            : signal.packed_dimensions.at(level);
        const auto count = frontend::packed_extent(dimension.bounds);
        const auto width = storage_width / count;
        const bool use_default = values.size() == 1 && values.front().key == "default";
        const auto lower_element = [&](const frontend::AssignmentPatternEntry& entry) {
            const auto start = expression.first_token;
            auto value = [&] {
                if (!entry.value) {
                    if (level + 1 < signal.packed_dimensions.size()) {
                        return self(self, level + 1, width, entry.nested, entry.location);
                    }
                    return lower_struct_pattern(tokens, start, signal.packed_members, width,
                        dimension.signed_element, entry.nested, signals, constants, lower);
                }
                const frontend::ExpressionSpan source{start + entry.value->first_token,
                    start + entry.value->after_last_token};
                const auto remaining = signal.packed_dimensions.size() > level + 1 ?
                    signal.packed_dimensions.size() - level - 1 : 0;
                const bool aggregate_default = entry.key == "default" &&
                    (!signal.packed_members.empty() || remaining > 1 || (remaining && signal.enum_type));
                if (!has_enum_fields && !aggregate_default) return lower(source, width, true);
                AggregateExpressionTypes aggregate_types;
                auto expression = lower(source, width, true, &aggregate_types);
                if (aggregate_default) {
                    // A scalar enum already fills its backing bit dimension.
                    // Shape matching a literal or conditional may omit that
                    // dimension, but recursing would broadcast one truncated bit.
                    if (remaining == 1 && signal.packed_members.empty() && signal.enum_type &&
                        expression.enum_type == signal.enum_type &&
                        std::any_of(constants.begin(), constants.end(), [&](const auto& entry) {
                            const auto& constant = entry.second;
                            return !constant.unpacked_array && constant.enum_type == signal.enum_type &&
                                constant.width == width;
                        })) {
                        return expression;
                    }
                    const auto end = signal.packed_dimensions.end();
                    const std::vector<frontend::PackedDimension> element_dimensions(end - remaining, end);
                    if ((!signal.enum_type || expression.enum_type == signal.enum_type) &&
                        compatible_struct_expression(tokens, source, signals, constants, signal.packed_members,
                                                     width, aggregate_types, element_dimensions)) return expression;
                    if (remaining) return self(self, level + 1, width, {entry}, entry.location);
                    return lower_struct_pattern(tokens, start, signal.packed_members, width,
                            dimension.signed_element, {entry}, signals, constants, lower);
                }
                if (remaining || !compatible_struct_expression(tokens, source, signals, constants,
                                                                signal.packed_members, width, aggregate_types)) {
                    throw LoweringError(entry.location,
                        "struct array pattern requires a compatible struct expression with matching enum field types",
                        frontend::InputDiagnosticKind::Unsupported);
                }
                return expression;
            }();
            if (signal.enum_type && level + 1 >= signal.packed_dimensions.size() &&
                value.enum_type != signal.enum_type) {
                throw LoweringError(entry.location, "array pattern element requires a value of the same enum type");
            }
            value = resize_assignment(std::move(value), width, dimension.signed_element);
            convert_context_operand(value, width, false);
            return value;
        };
        // The first declared index occupies the most significant element of each dimension.
        std::vector<TypedExpression> elements;
        if (use_default) {
            elements.assign(static_cast<std::size_t>(count), lower_element(values.front()));
        } else {
            const auto ordered = elaboration::bind_array_pattern(dimension.bounds, values, pattern_location,
                [&](frontend::ExpressionSpan key) {
                    const auto start = expression.first_token;
                    const frontend::ExpressionSpan span{start + key.first_token, start + key.after_last_token};
                    if (level == 0 && !allow_root_index_keys) {
                        throw LoweringError(tokens[span.first_token].location,
                            "index-keyed patterns require a selected array range with representable bounds",
                            frontend::InputDiagnosticKind::Unsupported);
                    }
                    ExpressionParser parser(tokens, span, signals, constants, 0);
                    const auto index = parser.parse();
                    try {
                        return parser.evaluate_constant_integer(index);
                    } catch (const LoweringError&) {
                        throw LoweringError(tokens[span.first_token].location,
                            "array pattern index must be a constant integer within the signed 64-bit index range");
                    }
                });
            elements.reserve(ordered.size());
            for (const auto* entry : ordered) elements.push_back(lower_element(*entry));
        }
        return process_concatenation(std::move(elements), storage_width, pattern_location);
    };
    return lower_dimension(lower_dimension, 0, signal.width, entries, location);
}

template <typename LowerValue>
TypedExpression lower_array_pattern_assignment(const std::vector<frontend::Token>& tokens,
    const TIRSignal& target, bool whole_destination, frontend::ExpressionSpan expression,
    const std::vector<frontend::AssignmentPatternEntry>& entries, const frontend::SourceLocation& location,
    const std::map<std::string, TIRSignal>& signals, const std::map<std::string, TIRConstant>& constants,
    const LowerValue& lower, bool allow_root_index_keys = true) {
    return lower_packed_pattern_value(tokens, expression, target.width, target.is_signed,
        entries.empty() ? nullptr : &entries, lower,
        [&](frontend::ExpressionSpan pattern_span, const auto& pattern) {
            return lower_dimension_pattern(tokens, target, whole_destination, pattern_span, pattern,
                location, signals, constants, lower, allow_root_index_keys);
        });
}

template <typename LowerValue>
TypedExpression lower_unpacked_struct_array_assignment(const TIRSignal& target,
    const std::vector<frontend::Token>& tokens, frontend::ExpressionSpan expression,
    const std::vector<frontend::AssignmentPatternEntry>& entries, const frontend::SourceLocation& location,
    const std::map<std::string, TIRSignal>& signals, const std::map<std::string, TIRConstant>& constants,
    const LowerValue& lower, bool four_state, const SubprogramScope* functions, SubprogramExpansion* expansion,
    const CombinationalEnvironment* environment, bool allow_root_index_keys = true) {
    return lower_pattern_value(tokens, expression, entries.empty() ? nullptr : &entries, true,
        [&](frontend::ExpressionSpan arm) {
            auto value = lower_whole_array_value(target, tokens, arm, signals, constants,
                tokens[arm.first_token].location, four_state, functions, expansion);
            return environment ? substitute_process_values(value, *environment) : value;
        },
        [&](frontend::ExpressionSpan condition) { return lower_boolean_condition(lower(condition, 0, false)); },
        [&](frontend::ExpressionSpan pattern_span, const auto& pattern) {
            return lower_dimension_pattern(tokens, target, true, pattern_span, pattern,
                location, signals, constants, lower, allow_root_index_keys);
        },
        [&](TypedExpression condition, TypedExpression when_true, TypedExpression when_false,
            const frontend::SourceLocation& at) -> TypedExpression {
            if (!four_state) {
                return {"conditional", "?:", target.width, false, at,
                    {std::move(condition), std::move(when_true), std::move(when_false)}};
            }
            const auto count = frontend::packed_extent(target.packed_dimensions.front().bounds);
            const auto width = target.width / count;
            std::vector<TypedExpression> parts;
            parts.reserve(count);
            for (auto lane = count; lane-- > 0;) {
                auto lhs = process_slice(when_true, lane * width, width, at);
                auto rhs = process_slice(when_false, lane * width, width, at);
                TypedExpression equal{"binary", "==", 1, false, at, {lhs, std::move(rhs)}};
                TypedExpression unknown{"literal", "'x", width, false, at, {}};
                parts.push_back({"conditional", "if", width, false, at,
                    {std::move(equal), std::move(lhs), std::move(unknown)}});
            }
            auto ambiguous = process_concatenation(std::move(parts), target.width, at);
            TypedExpression one{"literal", "1'b1", 1, false, at, {}};
            TypedExpression zero{"literal", "1'b0", 1, false, at, {}};
            TypedExpression is_true{"binary", "===", 1, false, at, {condition, std::move(one)}};
            TypedExpression is_false{"binary", "===", 1, false, at, {std::move(condition), std::move(zero)}};
            TypedExpression other{"conditional", "?:", target.width, false, at,
                {std::move(is_false), std::move(when_false), std::move(ambiguous)}};
            return {"conditional", "?:", target.width, false, at,
                {std::move(is_true), std::move(when_true), std::move(other)}};
        });
}

template <typename LowerValue>
TypedExpression lower_selected_struct_assignment(const SelectedStructPattern& target,
    const std::vector<frontend::Token>& tokens, frontend::ExpressionSpan expression,
    const std::vector<frontend::AssignmentPatternEntry>& entries, std::uint64_t width,
    const std::map<std::string, TIRSignal>& signals, const std::map<std::string, TIRConstant>& constants,
    const LowerValue& lower, bool four_state, const SubprogramScope* functions,
    SubprogramExpansion* expansion = nullptr, const CombinationalEnvironment* environment = nullptr) {
    const auto& location = tokens[expression.first_token].location;
    if (width != target.width)
        throw LoweringError(location, "selected struct pattern does not match the destination width");
    if (target.dimensions.empty()) {
        return lower_struct_assignment(tokens, expression, target.members, width, target.is_signed,
            entries.empty() ? nullptr : &entries, signals, constants, lower);
    }
    const TIRSignal layout{"", width, target.is_signed, "", location, std::nullopt, std::nullopt,
        target.members, target.dimensions, target.unpacked_slice};
    if (target.unpacked_slice) {
        const bool has_pattern = !entries.empty() || contains_runtime_pattern(tokens, expression);
        return lower_unpacked_struct_array_assignment(layout, tokens, expression, entries, location, signals,
            constants, lower, four_state, functions, expansion, has_pattern ? environment : nullptr,
            target.slice_key_bounds_available);
    }
    return lower_array_pattern_assignment(tokens, layout, true, expression, entries, location, signals, constants,
        lower, target.slice_key_bounds_available);
}

// The packed read lowerer already resolves each index direction, size, and
// stride. For an lvalue, its mux leaves identify guarded destination slices.
TypedExpression lower_packed_process_write(const frontend::StatementSyntax& statement,
    const TIRSignal& signal, const std::vector<frontend::Token>& tokens,
    const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants,
    CombinationalEnvironment& environment, const TypedExpression& previous,
    ProcessCoverage* directly_assigned, bool four_state, bool* charged_fixed_value = nullptr) {
    const auto span = *statement.lvalue;
    const auto& name = tokens[span.first_token].text;
    const auto& location = statement.location;
    const bool has_pattern = !statement.assignment_pattern.empty() || contains_runtime_pattern(tokens, *statement.assignment);
    const bool whole_destination = span.after_last_token == span.first_token + 1;
    const bool product = environment.subprograms && environment.subprograms->packed_reads == PackedReadEncoding::Product;
    const bool product_packed = product && !signal.unpacked_array;
    if (has_pattern && product && (!product_packed || signal.packed_members.empty())) {
        throw LoweringError(location, "R0.10 procedural assignment patterns require a packed struct destination",
                            frontend::InputDiagnosticKind::Unsupported);
    }
    if (!signal.packed_members.empty() && signal.packed_dimensions.empty() && whole_destination && has_pattern) {
        const auto lower = [&](frontend::ExpressionSpan value, std::uint64_t width, bool assignment,
                               AggregateExpressionTypes* aggregate_types = nullptr) {
            return lower_process_expression(value, tokens, signals, constants, environment, width, assignment,
                four_state, aggregate_types);
        };
        const auto* pattern = statement.assignment_pattern.empty() ? nullptr : &statement.assignment_pattern;
        auto value = lower_struct_assignment(tokens, *statement.assignment, signal.packed_members,
            signal.width, signal.is_signed, pattern, signals, constants, lower);
        environment.record_write(name, {0, signal.width}, signal.width);
        if (directly_assigned) directly_assigned->write({0, signal.width}, signal.width);
        return value;
    }
    const auto selected_struct_pattern =
        (has_pattern || !signal.packed_members.empty() || unpacked_slice_destination(signal, tokens, span) ||
         (environment.subprograms && environment.subprograms->dynamic_packed_reads &&
          contains_indexed_part_select(tokens, span)))
        ? selected_struct_pattern_type(signal, tokens, span, signals, constants, true, true, !has_pattern,
                                       false, product_packed) : std::nullopt;
    if ((has_pattern && !selected_struct_pattern) || (signal.unpacked_array && whole_destination)) {
        if (statement.compound_operator) {
            throw LoweringError(location, "compound assignment requires an unpacked array element",
                                frontend::InputDiagnosticKind::Unsupported);
        }
        const auto lower_element = [&](frontend::ExpressionSpan element, std::uint64_t width, bool assignment,
                                       AggregateExpressionTypes* aggregate_types = nullptr) {
            return lower_process_expression(element, tokens, signals, constants, environment, width, assignment,
                four_state, aggregate_types);
        };
        auto value = [&] {
            if (whole_destination && signal.unpacked_array && !signal.packed_members.empty()) {
                return lower_unpacked_struct_array_assignment(signal, tokens, *statement.assignment,
                    statement.assignment_pattern, location, signals, constants, lower_element, four_state,
                    environment.subprograms, environment.subprogram_expansion, &environment);
            }
            if (has_pattern && (!signal.unpacked_array || !statement.assignment_pattern.empty())) {
                return lower_array_pattern_assignment(tokens, signal, whole_destination, *statement.assignment,
                    statement.assignment_pattern, location, signals, constants, lower_element);
            }
            return substitute_process_values(lower_whole_array_value(signal, tokens, *statement.assignment,
                signals, constants, location, four_state, environment.subprograms, environment.subprogram_expansion), environment);
        }();
        environment.record_write(name, {0, signal.width}, signal.width);
        if (directly_assigned) directly_assigned->write({0, signal.width}, signal.width);
        return value;
    }
    const bool lexical_alias = signal.name != name;
    const bool procedural_storage = signal.role == "function" || signal.role == "local";
    std::optional<std::string> destination_enum;
    if (procedural_storage) {
        auto end = span.first_token;
        const auto spelling = frontend::read_packed_designator(tokens, end, span.after_last_token);
        if (spelling == name) destination_enum = signal.enum_type;
        else {
            const auto field = signal.packed_members.find(spelling.substr(name.size() + 1));
            if (field != signal.packed_members.end()) destination_enum = field->second.enum_type;
        }
        if (destination_enum && end != span.after_last_token) {
            throw LoweringError(location, "enum assignment requires a whole enum destination");
        }
    } else if (lexical_alias && !signal.unpacked_array && span.after_last_token == span.first_token + 1) {
        destination_enum = signal.enum_type;
    }
    const auto right_hand_value = [&](std::uint64_t width) {
        if (selected_struct_pattern && (has_pattern || selected_struct_pattern->unpacked_slice)) {
            const auto lower = [&](frontend::ExpressionSpan value, std::uint64_t size, bool assignment,
                                   AggregateExpressionTypes* aggregate_types = nullptr) {
                return lower_process_expression(value, tokens, signals, constants, environment, size, assignment,
                    four_state, aggregate_types);
            };
            const auto& target = *selected_struct_pattern;
            auto value = lower_selected_struct_assignment(target, tokens, *statement.assignment,
                statement.assignment_pattern, target.rhs_overlap ? target.width : width, signals, constants, lower,
                four_state, environment.subprograms, environment.subprogram_expansion, &environment);
            if (!has_pattern) value = substitute_process_values(value, environment);
            if (target.rhs_overlap && target.rhs_overlap->width != 0)
                return process_slice(value, target.rhs_overlap->offset, target.rhs_overlap->width, location);
            return value;
        }
        const auto overlap = selected_struct_pattern ? selected_struct_pattern->rhs_overlap : std::nullopt;
        const auto source_width = overlap ? selected_struct_pattern->width : width;
        auto value = lower_process_expression(*statement.assignment, tokens, signals, constants,
            environment, source_width, true, four_state);
        if (overlap && overlap->width) {
            value = resize_assignment(std::move(value), source_width, false);
            return process_slice(value, overlap->offset, overlap->width, location);
        }
        if (destination_enum && value.enum_type != destination_enum) {
            throw LoweringError(location, "enum assignment requires a value of the same enum type");
        }
        return value;
    };
    std::optional<TypedExpression> compound_rhs;
    const auto apply_compound = [&](TypedExpression prior, bool destination_signed) {
        if (!compound_rhs) {
            compound_rhs = ExpressionParser(tokens, *statement.assignment, signals, constants,
                prior.width, four_state, environment.subprograms, environment.subprogram_expansion).parse_raw();
        }
        // The earlier procedural value is already evaluated. Isolate it from
        // the sizing context and avoid substituting its old signal reads again.
        const auto prior_width = prior.width;
        TypedExpression captured{"assignment_resize", "assignment", prior_width, destination_signed,
            location, {std::move(prior)}};
        const auto width = std::max(prior_width, compound_rhs->width);
        const bool is_signed = destination_signed && compound_rhs->is_signed;
        TypedExpression value{"binary", *statement.compound_operator, width, is_signed, location,
            {std::move(captured), *compound_rhs}};
        propagate_context_type(value, width, is_signed);
        value.operands[1] = substitute_process_values(value.operands[1], environment);
        return value;
    };
    const auto update_value = [&](frontend::PackedSelection destination, bool destination_signed,
                                  const std::optional<std::string>& selected_enum) {
        if (!statement.compound_operator) return right_hand_value(destination.width);
        if (selected_enum) {
            throw LoweringError(location, "procedural compound assignment requires an integral non-enum destination",
                                frontend::InputDiagnosticKind::Unsupported);
        }
        if (environment.locals.count(name) && !environment.assigned.at(name).contains(destination)) {
            throw LoweringError(location, "procedural local '" + name + "' is read before the selected bits are assigned",
                                frontend::InputDiagnosticKind::Unsupported);
        }
        auto prior = process_slice(previous, destination.offset, destination.width, location);
        const auto overlap = selected_struct_pattern ? selected_struct_pattern->rhs_overlap : std::nullopt;
        if (!overlap) return apply_compound(std::move(prior), destination_signed);

        const auto width = selected_struct_pattern->width;
        const auto padding = [&](std::uint64_t size, const char* end) -> TypedExpression {
            if (four_state) return {"literal", "'x", size, false, location, {}};
            return {"packed_invalid", location.file + ":compound:" + std::to_string(span.first_token) + ":" + end,
                size, false, location, {prior}};
        };
        std::vector<TypedExpression> parts;
        const auto upper = width - overlap->offset - overlap->width;
        if (upper) parts.push_back(padding(upper, "high"));
        // Pad on the right using the overlap's RHS offset, not its storage offset.
        auto lower = overlap->offset ? std::optional{padding(overlap->offset, "low")} : std::nullopt;
        parts.push_back(std::move(prior));
        if (lower) parts.push_back(std::move(*lower));
        auto combined = process_concatenation(std::move(parts), width, location);
        auto value = resize_assignment(apply_compound(std::move(combined), false), width, false);
        return process_slice(value, overlap->offset, overlap->width, location);
    };
    const auto write_fixed = [&](frontend::PackedSelection destination, bool destination_signed,
                                 const std::optional<std::string>& selected_enum) {
        auto value = update_value(destination, destination_signed, selected_enum);
        if (environment.subprograms && environment.subprograms->function_body &&
            environment.subprogram_expansion && environment.subprogram_expansion->share_local_values &&
            environment.locals.count(name) && !(whole_destination && signal.unpacked_array)) {
            auto& expansion = *environment.subprogram_expansion;
            expansion.charge(value, location);
            value = expansion.share(std::move(value));
            if (charged_fixed_value && signal.unpacked_array && !whole_destination)
                *charged_fixed_value = true;
        }
        environment.record_write(name, destination, signal.width);
        if (directly_assigned) directly_assigned->write(destination, signal.width);
        return write_process_destination(std::move(value), signal, destination, previous, location);
    };
    const bool simple_packed = signal.packed_left_index && signal.packed_right_index &&
        signal.packed_dimensions.empty();
    const bool whole_array_element = signal.unpacked_array && !signal.packed_dimensions.empty();
    if (four_state && (simple_packed || whole_array_element) && signal.packed_members.empty() &&
        !signal.enum_type && single_index_destination(tokens, span)) {
        ExpressionParser parser(tokens, {span.first_token + 2, span.after_last_token - 1},
            signals, constants, 0, four_state, environment.subprograms, environment.subprogram_expansion);
        auto index = substitute_process_values(parser.parse(), environment);
        const auto is_static = [&] {
            try {
                (void)parser.evaluate_constant_integer(index);
                return true;
            } catch (const LoweringError&) {
                return false;
            }
        };
        if (!is_static()) {
            const auto compare_width = std::max<std::uint64_t>(64, index.width);
            const auto signed_index = index.is_signed;
            convert_context_operand(index, compare_width, signed_index);
            const auto bounds = whole_array_element ? signal.packed_dimensions.front().bounds :
                frontend::PackedBounds{*signal.packed_left_index, *signal.packed_right_index};
            const auto element_count = frontend::packed_extent(bounds);
            const auto element_width = signal.width / element_count;
            const bool element_signed = whole_array_element && signal.packed_dimensions.front().signed_element;
            const auto direction = bounds.first >= bounds.second ? 1 : -1;
            const auto assigned = statement.compound_operator
                ? std::optional<TypedExpression>{} : std::optional{right_hand_value(element_width)};
            std::vector<TypedExpression> elements;
            elements.reserve(element_count);
            for (auto element = element_count; element > 0; --element) {
                const auto lane = element - 1;
                const auto offset = lane * element_width;
                const auto position = bounds.second + direction * static_cast<std::int64_t>(lane);
                auto prior = process_slice(previous, offset, element_width, location);
                if (!signed_index && position < 0) {
                    elements.push_back(std::move(prior));
                    continue;
                }
                const TypedExpression destination{"constant", std::to_string(position), compare_width,
                    signed_index, location, {}};
                // An unknown or out-of-range selector writes no element.
                const TypedExpression selected{"binary", "===", 1, false, location, {index, destination}};
                auto value = assigned ? *assigned : update_value({offset, element_width}, element_signed, std::nullopt);
                value = resize_assignment(std::move(value), element_width, element_signed);
                elements.push_back(procedural_choice(selected, value, prior, location));
                environment.record_write(name, {offset, element_width}, signal.width);
            }
            if (directly_assigned && !directly_assigned->whole) directly_assigned->partial_write = true;
            auto result = process_concatenation(std::move(elements), signal.width, location);
            convert_context_operand(result, signal.width, signal.is_signed);
            return result;
        }
    }
    const bool runtime_range = selected_struct_pattern && selected_struct_pattern->indexed_range.has_value();
    const bool clipped_range = selected_struct_pattern && selected_struct_pattern->rhs_overlap.has_value();
    if ((runtime_range || clipped_range) && statement.compound_operator &&
        !selected_struct_pattern->members.empty()) {
        throw LoweringError(location, "compound assignment requires an integral packed field",
                            frontend::InputDiagnosticKind::Unsupported);
    }
    const bool product_indexed_destination = product_packed && selected_struct_pattern &&
        !selected_struct_pattern->indices.empty();
    const bool use_struct_layout = selected_struct_pattern &&
        (four_state || runtime_range || clipped_range || selected_struct_pattern->unpacked_slice ||
         selected_struct_pattern->members.empty() || product_indexed_destination);
    if ((!use_struct_layout &&
         (!environment.subprograms || !environment.subprograms->dynamic_packed_reads)) ||
        span.after_last_token == span.first_token + 1) {
        if (four_state && signal.unpacked_array) {
            const auto destination = fixed_process_destination(statement, tokens, signals, constants, signal,
                true, "enum assignment requires a whole enum destination");
            destination_enum = destination.enum_type;
            return write_fixed(destination.selection, destination.is_signed, destination.enum_type);
        }
        return write_fixed(process_destination(statement, tokens, signals, constants, signal, four_state),
                           signal.is_signed, signal.enum_type);
    }

    ExpressionParser parser(tokens, span, signals, constants, 0, false,
                            environment.subprograms, environment.subprogram_expansion);
    const auto selection = use_struct_layout ? std::optional<TypedExpression>{} :
        parser.parse_packed_destination(procedural_storage ? "enum assignment requires a whole enum destination" : nullptr);
    const auto selection_width = selection ? selection->width :
        (clipped_range ? selected_struct_pattern->rhs_overlap->width : selected_struct_pattern->width);
    if (selection_width == 0) {
        // Type-check the full source even if the destination has no in-bounds lanes.
        (void)right_hand_value(0);
        return previous;
    }
    const auto selection_signed = selection ? selection->is_signed : selected_struct_pattern->is_signed;
    const auto selection_enum = selection ? selection->enum_type : selected_struct_pattern->enum_type;
    if (lexical_alias || procedural_storage || product_indexed_destination) destination_enum = selection_enum;
    const auto boolean = [&](bool value) -> TypedExpression {
        return {"literal", value ? "1'b1" : "1'b0", 1, false, location, {}};
    };
    const auto invert = [&](TypedExpression value) -> TypedExpression {
        if (value.kind == "literal" && value.value == "1'b1") return boolean(false);
        if (value.kind == "literal" && value.value == "1'b0") return boolean(true);
        return {"unary", "!", 1, false, location, {std::move(value)}};
    };
    const auto join = [&](const char* op, TypedExpression left, TypedExpression right) -> TypedExpression {
        const auto neutral = *op == '&' ? "1'b1" : "1'b0";
        const auto absorbing = *op == '&' ? "1'b0" : "1'b1";
        if ((left.kind == "literal" && left.value == absorbing) ||
            (right.kind == "literal" && right.value == absorbing)) return boolean(*op == '|');
        if (left.kind == "literal" && left.value == neutral) return right;
        if (right.kind == "literal" && right.value == neutral) return left;
        return {"binary", op, 1, false, location, {std::move(left), std::move(right)}};
    };

    // A two-state value from an invalid nested read can represent an unknown
    // index. Include a hold in that case, as well as the projected binary choice.
    const auto known_index = [&](const auto& self, const TypedExpression& expression) -> TypedExpression {
        if (expression.kind == "packed_invalid" || expression.kind == "memory_invalid") return boolean(false);
        if (expression.kind == "conditional") {
            const auto& condition = expression.operands[0];
            auto yes = self(self, expression.operands[1]);
            auto no = self(self, expression.operands[2]);
            auto valid = self(self, condition);
            if (yes.kind == "literal" && no.kind == "literal" && yes.value == no.value)
                return join("&&", std::move(valid), std::move(yes));
            return join("&&", std::move(valid), procedural_choice(condition, yes, no, location));
        }
        auto valid = boolean(true);
        for (const auto& operand : expression.operands)
            valid = join("&&", std::move(valid), self(self, operand));
        return valid;
    };
    auto write_site = location.file + ":write:" + std::to_string(span.first_token);
    if (product_packed && !environment.subprograms->packed_read_instance.empty()) {
        write_site = std::string(environment.subprograms->packed_read_instance) + "." + write_site;
    }
    const TypedExpression uncertain_write{product_packed ? "packed_write_choice" : "packed_invalid",
        std::move(write_site), 1, false, location, {boolean(true)}};
    const auto write_enable = [&](const TypedExpression& index) {
        if (four_state) return boolean(true);
        if (product_packed) {
            return TypedExpression{"packed_write_enable", "index_validity", 1, false, location,
                {index, uncertain_write}};
        }
        return join("||", known_index(known_index, index), uncertain_write);
    };

    std::map<std::uint64_t, TypedExpression> guards;
    const auto collect = [&](const auto& self, const TypedExpression& expression,
                             std::uint64_t offset, TypedExpression path) -> void {
        if (expression.kind == "packed_invalid") return;
        if (expression.kind == "select" && expression.operands[1].kind == "constant") {
            self(self, expression.operands[0], offset + std::stoull(expression.operands[1].value), std::move(path));
            return;
        }
        if (expression.kind == "assignment_resize" && expression.width == expression.operands[0].width) {
            self(self, expression.operands[0], offset, std::move(path));
            return;
        }
        if (expression.kind == "conditional") {
            auto test = substitute_process_values(expression.operands[0], environment);
            std::optional<bool> known;
            try {
                known = parser.evaluate_constant_integer(test) != 0;
            } catch (const LoweringError&) {
                // A runtime test partitions the possible packed destinations.
            }
            if (known) {
                self(self, expression.operands[*known ? 1 : 2], offset, std::move(path));
            } else {
                auto may_update = join("||", known_index(known_index, test), uncertain_write);
                path = join("&&", std::move(path), std::move(may_update));
                self(self, expression.operands[1], offset, join("&&", path, test));
                self(self, expression.operands[2], offset, join("&&", std::move(path), invert(std::move(test))));
            }
            return;
        }
        if (expression.kind != "signal" || expression.value != name ||
            offset >= signal.width || selection_width > signal.width - offset) {
            throw LoweringError(location, "procedural packed destination must select a single writable signal",
                                frontend::InputDiagnosticKind::Unsupported);
        }
        auto [entry, added] = guards.try_emplace(offset, path);
        if (!added) entry->second = join("||", std::move(entry->second), std::move(path));
    };
    if (use_struct_layout) {
        guards.emplace(selected_struct_pattern->offset, boolean(true));
        for (const auto& dimension : selected_struct_pattern->indices) {
            ExpressionParser index_parser(tokens, dimension.expression, signals, constants, 0, four_state,
                environment.subprograms, environment.subprogram_expansion);
            auto index = substitute_process_values(index_parser.parse(), environment);
            std::optional<std::int64_t> fixed;
            try {
                fixed = index_parser.evaluate_constant_integer(index);
            } catch (const LoweringError&) {
                // A case-equality predicate below excludes unknown indices.
            }
            const auto compare_width = std::max<std::uint64_t>(64, index.width);
            const auto signed_index = index.is_signed;
            convert_context_operand(index, compare_width, signed_index);
            const auto direction = dimension.bounds.first >= dimension.bounds.second ? 1 : -1;
            std::map<std::uint64_t, TypedExpression> expanded;
            const auto count = frontend::packed_extent(dimension.bounds);
            for (std::uint64_t lane = 0; lane < count; ++lane) {
                const auto label = dimension.bounds.second + direction * static_cast<std::int64_t>(lane);
                if ((fixed && *fixed != label) || (!signed_index && label < 0)) continue;
                auto selected = boolean(true);
                if (!fixed) {
                    TypedExpression bound{"constant", std::to_string(label), compare_width, signed_index, location, {}};
                    selected = {"binary", four_state ? "===" : "==", 1, false, location, {index, std::move(bound)}};
                    selected = join("&&", std::move(selected), write_enable(index));
                }
                for (const auto& [offset, guard] : guards) {
                    expanded.emplace(offset + dimension.stride * lane, join("&&", guard, selected));
                }
            }
            guards = std::move(expanded);
            if (guards.empty()) break;
        }
    } else {
        collect(collect, *selection, 0, boolean(true));
    }
    if (runtime_range) {
        const auto& range = *selected_struct_pattern->indexed_range;
        const auto& dimension = range.base;
        const auto assigned = statement.compound_operator ? std::optional<TypedExpression>{} :
            std::optional{resize_assignment(right_hand_value(selection_width), selection_width, false)};
        if (guards.empty()) return previous;
        ExpressionParser base_parser(tokens, dimension.expression, signals, constants, 0, four_state,
            environment.subprograms, environment.subprogram_expansion);
        auto base = substitute_process_values(base_parser.parse(), environment);
        if (!four_state && statement.nonblocking && assigned && signal.packed_members.empty() &&
            signal.packed_dimensions.empty() && base.width <= PackedValue::max_width - 2) {
            const auto address_width = std::max<std::uint64_t>(66, base.width + 2);
            convert_context_operand(base, address_width, base.is_signed);
            convert_context_operand(base, address_width, true);
            const auto number = [&](std::int64_t value) -> TypedExpression {
                return {"constant", std::to_string(value), address_width, true, location, {}};
            };
            const auto direction = dimension.bounds.first >= dimension.bounds.second ? 1 : -1;
            const auto delta = indexed_lane_delta(range.increasing, direction, range.count, 0);
            TypedExpression label{"binary", "+", address_width, true, location, {base, number(delta)}};
            auto right_bound = number(dimension.bounds.second);
            if (direction < 0) std::swap(label, right_bound);
            const TypedExpression offset{"binary", "-", address_width, true, location,
                {std::move(label), std::move(right_bound)}};
            const TypedExpression below{"binary", "<", 1, false, location, {offset, number(0)}};
            const TypedExpression magnitude{"unary", "-", address_width, true, location, {offset}};
            const auto width = std::max(signal.width, selection_width);
            const auto valid = write_enable(base);
            // A zero-fill shift clips the write at either storage boundary.
            // Widen before shifting so the high RHS bits can reach a narrow target.
            const auto align = [&](TypedExpression value) -> TypedExpression {
                convert_context_operand(value, width, false);
                TypedExpression left{"binary", "<<", width, false, location, {value, offset}};
                TypedExpression right{"binary", ">>", width, false, location, {std::move(value), magnitude}};
                const TypedExpression zero{"constant", "0", width, false, location, {}};
                auto aligned = procedural_choice(valid, procedural_choice(below, right, left, location),
                    zero, location);
                convert_context_operand(aligned, signal.width, false);
                return aligned;
            };
            const auto ones = elaboration::packed_literal_text(PackedValue::all_ones(selection_width), false);
            auto mask = align({"constant", ones, selection_width, false, location, {}});
            TypedExpression keep{"unary", "~", signal.width, false, location, {std::move(mask)}};
            TypedExpression retained{"binary", "&", signal.width, false, location, {previous, std::move(keep)}};
            auto result = TypedExpression{"binary", "|", signal.width, false, location,
                {std::move(retained), align(*assigned)}};
            if (directly_assigned) directly_assigned->partial_write = true;
            environment.record_write(name, {0, signal.width}, signal.width);
            convert_context_operand(result, signal.width, signal.is_signed);
            return result;
        }
        const auto compare_width = std::max<std::uint64_t>(65, base.width);
        const auto signed_base = base.is_signed;
        convert_context_operand(base, compare_width, signed_base);
        const auto valid = write_enable(base);
        const auto count = frontend::packed_extent(dimension.bounds);
        const auto direction = dimension.bounds.first >= dimension.bounds.second ? 1 : -1;
        if (guards.size() * count > ProcessExpansion::default_node_limit / range.count) {
            throw LoweringError(location, "indexed struct pattern exceeds the procedural expansion limit",
                                frontend::InputDiagnosticKind::Unsupported);
        }
        if (directly_assigned) directly_assigned->partial_write = true;
        ProcessExpansion expansion;
        std::vector<TypedExpression> parts;
        auto next = signal.width;
        for (auto group = guards.rbegin(); group != guards.rend(); ++group) {
            const auto rhs = [&] {
                if (assigned) return *assigned;
                const frontend::PackedSelection field{group->first, count * dimension.stride};
                if (environment.locals.count(name) && !environment.assigned.at(name).contains(field)) {
                    throw LoweringError(location, "procedural local '" + name + "' is read before the selected bits are assigned",
                                        frontend::InputDiagnosticKind::Unsupported);
                }
                const frontend::IndexedPartSelect selection{range.increasing, static_cast<std::int64_t>(range.count)};
                auto field_value = process_slice(previous, field.offset, field.width, location);
                auto prior = base_parser.read_indexed_range(std::move(field_value), base, dimension.bounds,
                    selection, dimension.stride, location);
                auto value = resize_assignment(apply_compound(std::move(prior), false), selection_width, false);
                expansion.check_expression(value, location);
                return value;
            }();
            for (auto lane = count; lane-- != 0;) {
                const auto offset = group->first + lane * dimension.stride;
                const auto end = offset + dimension.stride;
                if (end > next) throw LoweringError(location, "indexed struct pattern overlaps destination slices");
                if (next > end) parts.push_back(process_slice(previous, end, next - end, location));
                auto assigned = process_slice(previous, offset, dimension.stride, location);
                const auto label = dimension.bounds.second + direction * static_cast<std::int64_t>(lane);
                for (std::uint64_t source = 0; source < range.count; ++source) {
                    const auto delta = indexed_lane_delta(range.increasing, direction, range.count, source);
                    const auto candidate = PackedValue::from_signed(compare_width, label)
                        .add(PackedValue::from_signed(compare_width, delta), true);
                    if (!signed_base && candidate.bit(compare_width - 1)) continue;
                    auto bound = TypedExpression{"constant", elaboration::packed_literal_text(candidate, signed_base),
                        compare_width, signed_base, location, {}};
                    auto match = TypedExpression{"binary", four_state ? "===" : "==", 1, false, location,
                        {base, std::move(bound)}};
                    auto enabled = join("&&", join("&&", group->second, valid), std::move(match));
                    auto value = process_slice(rhs, source * dimension.stride, dimension.stride, location);
                    assigned = procedural_choice(enabled, value, assigned, location);
                }
                expansion.check_expression(assigned, location);
                parts.push_back(std::move(assigned));
                environment.record_write(name, {offset, dimension.stride}, signal.width);
                next = offset;
            }
        }
        if (next) parts.push_back(process_slice(previous, 0, next, location));
        auto result = process_concatenation(std::move(parts), signal.width, location);
        convert_context_operand(result, signal.width, signal.is_signed);
        return result;
    }
    if (guards.size() == 1 && guards.begin()->second.kind == "literal" &&
        guards.begin()->second.value == "1'b1") {
        return write_fixed({guards.begin()->first, selection_width}, selection_signed, selection_enum);
    }

    std::optional<TypedExpression> value;
    if (!statement.compound_operator) value = right_hand_value(selection_width);
    if (guards.empty()) return previous;
    if (directly_assigned) directly_assigned->partial_write = true;
    std::vector<TypedExpression> parts;
    std::uint64_t next = signal.width;
    for (auto candidate = guards.rbegin(); candidate != guards.rend(); ++candidate) {
        const auto offset = candidate->first;
        const auto end = offset + selection_width;
        if (end > next) throw LoweringError(location, "runtime packed write has overlapping destination slices");
        if (next > end) parts.push_back(process_slice(previous, end, next - end, location));
        auto prior = process_slice(previous, offset, selection_width, location);
        auto assigned = resize_assignment(value ? *value :
            update_value({offset, selection_width}, selection_signed, selection_enum), selection_width, false);
        convert_context_operand(assigned, selection_width, false);
        convert_context_operand(prior, selection_width, false);
        parts.push_back(procedural_choice(candidate->second, assigned, prior, location));
        environment.record_write(name, {offset, selection_width}, signal.width);
        next = offset;
    }
    if (next) parts.push_back(process_slice(previous, 0, next, location));
    auto result = process_concatenation(std::move(parts), signal.width, location);
    convert_context_operand(result, signal.width, signal.is_signed);
    return result;
}

void assign_blocking_value(const frontend::StatementSyntax& statement,
    const TIRSignal& signal,
    const std::vector<frontend::Token>& tokens,
    const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants,
    CombinationalEnvironment& environment, bool four_state) {
    if (!statement.assignment) {
        throw LoweringError(statement.location, "blocking assignment requires a right-hand expression");
    }
    const auto& key = tokens[statement.lvalue->first_token].text;
    reject_body_loop_write(key, constants, statement.location);
    auto& previous = environment.values.at(key);
    auto& definite = environment.assigned.at(key);
    bool charged_fixed_value = false;
    previous = lower_packed_process_write(statement, signal, tokens, signals, constants,
        environment, previous, &definite, four_state, &charged_fixed_value);
    // The unchanged array words were charged when they were computed.
    if (environment.subprogram_expansion && !charged_fixed_value) {
        environment.subprogram_expansion->charge(previous, statement.location);
    }
}

void lower_task_call(const frontend::StatementSyntax& statement,
    const std::set<std::string>& targets, const std::vector<frontend::Token>& tokens,
    const std::map<std::string, TIRSignal>& signals, const std::map<std::string, TIRConstant>& constants,
    CombinationalEnvironment& environment, bool four_state);

struct ConcatenatedWrite {
    std::string name;
    const TIRSignal* signal;
    frontend::PackedSelection selection;
    std::uint64_t source_end;
    std::uint64_t source_clip;
    TypedExpression value;
};

void validate_nba_delay(const frontend::StatementSyntax& statement,
    const std::vector<frontend::Token>& tokens, const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants) {
    if (!statement.nba_delay) return;
    ExpressionParser delay(tokens, *statement.nba_delay, signals, constants, 0);
    try {
        (void)delay.evaluate_nonnegative_constant(delay.parse(), "nonblocking assignment delay");
    } catch (const LoweringError&) {
        throw LoweringError(tokens[statement.nba_delay->first_token].location,
            "nonblocking assignment delay must be a nonnegative integral constant",
            frontend::InputDiagnosticKind::Unsupported);
    }
}

std::vector<ConcatenatedWrite> lower_concatenated_writes(const frontend::StatementSyntax& statement,
    const std::vector<frontend::Token>& tokens, const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants, const CombinationalEnvironment& environment,
    bool four_state) {
    std::vector<ConcatenatedWrite> writes;
    std::map<std::string, PackedValue> occupied;
    std::uint64_t width = 0;
    for (const auto part : statement.concatenated_targets) {
        const auto& token = tokens.at(part.first_token);
        reject_body_loop_write(token.text, constants, token.location);
        const auto signal = signals.find(token.text);
        if (signal == signals.end() || signal->second.role == "input" ||
            signal->second.unpacked_array || signal->second.unpacked_memory) {
            throw LoweringError(token.location, "concatenated destination requires a writable packed signal");
        }
        auto end = part.first_token;
        const auto designator = frontend::read_packed_designator(tokens, end, part.after_last_token);
        const auto& storage = signal->second;
        const auto member = designator == token.text ? storage.packed_members.end() :
            storage.packed_members.find(designator.substr(token.text.size() + 1));
        if (storage.enum_type || (member != storage.packed_members.end() && member->second.enum_type)) {
            throw LoweringError(token.location, "enum type is unsupported in a concatenated destination");
        }

        frontend::StatementSyntax destination;
        destination.location = token.location;
        destination.lvalue = part;
        const auto slice = selected_struct_pattern_type(storage, tokens, part, signals, constants,
                                                        true, false, true);
        const auto overlap = slice ? slice->rhs_overlap : std::nullopt;
        const auto selection = overlap
            ? frontend::PackedSelection{static_struct_destination_offset(*slice, tokens, signals,
                constants, four_state, token.location), overlap->width}
            : process_destination(destination, tokens, signals, constants, storage, four_state);
        const auto requested_width = overlap ? slice->width : selection.width;
        if (requested_width > PackedValue::max_width - width) {
            throw LoweringError(token.location, "concatenated destination exceeds the packed width limit");
        }
        width += requested_width;
        if (selection.width == 0) continue;

        auto& used = occupied[storage.name];
        const auto mask = ProcessCoverage::selection_mask(selection);
        if ((used & mask).any()) {
            throw LoweringError(token.location, "overlapping slices in concatenated destination",
                                frontend::InputDiagnosticKind::Unsupported);
        }
        used = used | mask;
        writes.push_back({token.text, &storage, selection, width, overlap ? overlap->offset : 0, {}});
    }
    const auto rhs = resize_assignment(lower_process_expression(*statement.assignment, tokens, signals,
        constants, environment, width, true, four_state), width, false);
    for (auto& write : writes) {
        write.value = process_slice(rhs, width - write.source_end + write.source_clip,
                                    write.selection.width, statement.location);
    }
    return writes;
}

void apply_concatenated_blocking_write(ConcatenatedWrite& write, CombinationalEnvironment& environment,
                                       const frontend::SourceLocation& location) {
    auto& previous = environment.values.at(write.name);
    previous = write_process_destination(std::move(write.value), *write.signal, write.selection, previous, location);
    environment.assigned.at(write.name).write(write.selection, write.signal->width);
    environment.record_write(write.name, write.selection, write.signal->width);
    if (environment.subprogram_expansion) environment.subprogram_expansion->charge(previous, location);
}

bool exhaustive_two_state_case(const frontend::StatementSyntax&, const std::vector<TypedExpression>&,
    const std::vector<frontend::Token>&, const std::map<std::string, TIRSignal>&,
    const std::map<std::string, TIRConstant>&);

template <class State, class Execute, class Merge>
State lower_if_branches(const frontend::StatementSyntax& statement, CombinationalEnvironment& environment,
    const std::vector<frontend::Token>& tokens, const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants, State fallback, bool four_state, Execute execute, Merge merge) {
    constexpr bool combinational = std::is_same_v<State, std::monostate>;
    if (!statement.expression || statement.body.size() != 1 || statement.else_body.size() > 1) {
        throw LoweringError(statement.location, combinational ?
            "malformed if/else statement in always_comb tree" : "malformed if/else statement in process tree");
    }
    auto condition = lower_boolean_condition(lower_process_expression(
        *statement.expression, tokens, signals, constants, environment, 0, false, four_state));
    const auto known = ExpressionParser::constant_truth(condition);
    if constexpr (combinational) {
        auto earlier = std::exchange(environment.subprogram_exit, std::nullopt);
        if (known) {
            const auto& body = *known ? statement.body : statement.else_body;
            if (!body.empty()) execute(body.front(), environment, fallback);
        } else {
            auto then_environment = environment;
            auto else_environment = environment;
            execute(statement.body.front(), then_environment, fallback);
            if (!statement.else_body.empty()) execute(statement.else_body.front(), else_environment, fallback);
            environment = merge_combinational_environments(condition, then_environment, else_environment, statement.location);
        }
        prepend_subprogram_exit(environment, earlier, statement.location);
        return fallback;
    } else {
        auto then_environment = environment;
        auto else_environment = environment;
        auto then_value = fallback;
        execute(statement.body.front(), then_environment, then_value);
        if (!statement.else_body.empty()) execute(statement.else_body.front(), else_environment, fallback);
        if (known) {
            environment = *known ? std::move(then_environment) : std::move(else_environment);
            return *known ? std::move(then_value) : std::move(fallback);
        }
        environment = merge_combinational_environments(condition, then_environment, else_environment, statement.location);
        return merge(std::move(condition), std::move(then_value), std::move(fallback),
            then_environment.loop_skip || else_environment.loop_skip);
    }
}

template <class State, class Execute, class Merge>
State lower_case_branches(const frontend::StatementSyntax& statement, CombinationalEnvironment& environment,
    const std::vector<frontend::Token>& tokens, const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants, State fallback, bool four_state, Execute execute, Merge merge) {
    constexpr bool combinational = std::is_same_v<State, std::monostate>;
    if (!statement.expression || statement.case_items.empty()) {
        throw LoweringError(statement.location, combinational ?
            "malformed case statement in always_comb tree" : "malformed case statement in always_ff tree");
    }
    const auto conditions = lower_case_conditions(statement, tokens, signals, constants, four_state,
        environment.subprograms, environment.subprogram_expansion);
    decltype(environment.subprogram_exit) earlier;
    if constexpr (combinational) earlier = std::exchange(environment.subprogram_exit, std::nullopt);
    struct Arm {
        TypedExpression condition;
        CombinationalEnvironment frame;
        State value;
    };
    std::optional<Arm> otherwise;
    std::vector<Arm> arms;
    bool saw_default = false;
    for (std::size_t index = 0; index < statement.case_items.size(); ++index) {
        const auto& item = statement.case_items[index];
        if (item.is_default) {
            if (saw_default) throw LoweringError(item.location, "case statement contains multiple default items");
            saw_default = true;
            if (item.deferred_unknown_literal) {
                if (four_state || !exhaustive_two_state_case(statement, conditions, tokens, signals, constants)) {
                    throw LoweringError(*item.deferred_unknown_literal,
                        "X/Z in a reachable casez default requires four-state semantics",
                        frontend::InputDiagnosticKind::Unsupported);
                }
                continue;
            }
        }
        Arm arm{{}, environment, fallback};
        lower_block_children(item.statements, arm.frame, arm.value, execute,
            [&](const auto& guard, const auto& yes, const auto& no, const auto& location) -> State {
                if constexpr (combinational) return merge_loop_values(guard, yes, no, location);
                else return select_loop_value(guard, yes, no, location);
            });
        if (item.is_default) {
            otherwise = std::move(arm);
        } else {
            arm.condition = substitute_process_values(conditions[index], environment);
            arms.push_back(std::move(arm));
        }
    }
    if constexpr (combinational) {
        if (!otherwise && !four_state && exhaustive_two_state_case(statement, conditions, tokens, signals, constants)) {
            // A complete domain makes the last arm the fallback.
            otherwise = std::move(arms.back());
            arms.pop_back();
        }
    }
    if (otherwise) {
        environment = std::move(otherwise->frame);
        fallback = std::move(otherwise->value);
    }
    for (auto arm = arms.rbegin(); arm != arms.rend(); ++arm) {
        const bool jumps = arm->frame.loop_skip || environment.loop_skip;
        environment = merge_combinational_environments(arm->condition, arm->frame, environment, statement.location);
        if constexpr (!combinational)
            fallback = merge(std::move(arm->condition), std::move(arm->value), std::move(fallback), jumps);
    }
    if constexpr (combinational) prepend_subprogram_exit(environment, earlier, statement.location);
    return fallback;
}

bool is_case_statement(frontend::StatementKind kind) {
    return kind == frontend::StatementKind::Case || kind == frontend::StatementKind::CaseZ ||
        kind == frontend::StatementKind::CaseX;
}

TypedExpression lower_process_statement(
    const frontend::StatementSyntax& statement,
    const std::string& target,
    const TIRSignal& target_signal,
    const std::vector<frontend::Token>& tokens,
    const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants,
    TypedExpression fallback, bool four_state = false,
    ProcessExpansion* expansion = nullptr,
    CombinationalEnvironment* local_environment = nullptr) {
    CombinationalEnvironment initial_environment;
    auto& environment = local_environment ? *local_environment : initial_environment;
    ProcessExpansion local_expansion(environment.subprograms ? environment.subprograms->loop_expansion_nodes : 0);
    auto& budget = expansion ? *expansion : local_expansion;
    if (!expansion) {
        budget.target = target;
        budget.reuse_packed_slices = environment.subprograms && environment.subprograms->dynamic_packed_reads;
    }
    if (is_loop_jump(statement.kind)) {
        record_loop_jump(statement, environment);
        return fallback;
    }
    if (statement.task_call) {
        lower_task_call(statement, {}, tokens, signals, constants, environment, four_state);
        return fallback;
    }
    if (statement.kind == frontend::StatementKind::For || statement.kind == frontend::StatementKind::Foreach) {
        lower_static_loop(statement, tokens, signals, constants, budget, environment, fallback,
            [&](const auto& scoped, auto& active, auto& next) {
                next = lower_process_statement(statement.body.front(), target,
                    target_signal, tokens, signals, scoped, std::move(next), four_state, &budget, &active);
                budget.check_expression(next, statement.location);
                for (const auto& name : active.locals) {
                    budget.check_expression(active.values.at(name), statement.location);
                }
            }, select_loop_value);
        return fallback;
    }
    if (statement.kind == frontend::StatementKind::Assignment) {
        if (!statement.concatenated_targets.empty()) {
            validate_nba_delay(statement, tokens, signals, constants);
            auto writes = lower_concatenated_writes(statement, tokens, signals, constants, environment, four_state);
            for (auto& write : writes) {
                const bool blocking = environment.values.count(write.name) != 0;
                if (statement.nonblocking == blocking) {
                    throw LoweringError(statement.location,
                        "clocked concatenations require blocking locals and loop counters, or nonblocking state");
                }
                if (blocking) {
                    apply_concatenated_blocking_write(write, environment, statement.location);
                } else if (write.name == target) {
                    fallback = write_process_destination(std::move(write.value), target_signal,
                        write.selection, fallback, statement.location);
                    environment.record_write(target, write.selection, target_signal.width);
                }
            }
            return fallback;
        }
        const auto& target_token = tokens[statement.lvalue->first_token];
        if (environment.values.count(target_token.text)) {
            if (statement.nonblocking) {
                throw LoweringError(statement.location, "procedural locals and loop counters require blocking assignments",
                    frontend::InputDiagnosticKind::Unsupported);
            }
            assign_blocking_value(statement, signals.at(target_token.text), tokens, signals,
                constants, environment, four_state);
            return fallback;
        }
        if (target_token.text != target) return fallback;
        validate_nba_delay(statement, tokens, signals, constants);
        if (!statement.nonblocking) {
            throw LoweringError(statement.location,
                "always_ff assignments must use nonblocking '<=' in this T016 slice");
        }
        if (!statement.assignment) {
            throw LoweringError(statement.location,
                                   "process assignment has no right-hand expression");
        }
        if ((!statement.assignment_pattern.empty() || contains_runtime_pattern(tokens, *statement.assignment)) &&
            (target_signal.packed_members.empty() ||
             (statement.lvalue->after_last_token != statement.lvalue->first_token + 1 &&
              !selected_struct_pattern_type(target_signal, tokens, *statement.lvalue, signals, constants, true, true)))) {
            throw LoweringError(statement.location,
                "nonblocking assignment patterns require a whole packed struct, struct array, or selected struct",
                frontend::InputDiagnosticKind::Unsupported);
        }
        if (target_signal.unpacked_memory) {
            const auto& shape = *target_signal.unpacked_memory;
            const auto lhs = *statement.lvalue;
            if (lhs.after_last_token - lhs.first_token < 4 || tokens[lhs.first_token + 1].text != "[" ||
                tokens[lhs.after_last_token - 1].text != "]") {
                throw LoweringError(statement.location, "unpacked memory write requires one element index");
            }
            ExpressionParser index_parser(tokens, {lhs.first_token + 2, lhs.after_last_token - 1},
                                          signals, constants, 0);
            const auto address = substitute_process_values(index_parser.parse(), environment);
            auto value = lower_process_expression(*statement.assignment, tokens, signals, constants,
                environment, shape.element_width, true, four_state);
            convert_context_operand(value, shape.element_width, shape.element_signed);
            std::optional<std::int64_t> fixed;
            try {
                fixed = index_parser.evaluate_constant_integer(address);
            } catch (const LoweringError&) {
                // A runtime index selects the updated cell below.
            }
            if (fixed) {
                if (*fixed < shape.first || *fixed > shape.last) return fallback;
                const frontend::PackedSelection destination{
                    (*fixed - shape.first) * shape.element_width, shape.element_width};
                environment.record_write(target, destination, target_signal.width);
                return write_process_destination(std::move(value), target_signal, destination,
                    fallback, statement.location);
            }
            environment.record_write(target, {0, target_signal.width}, target_signal.width);
            std::vector<TypedExpression> cells;
            for (auto element = shape.last;; --element) {
                auto old_value = process_slice(fallback, (element - shape.first) * shape.element_width,
                                               shape.element_width, statement.location);
                old_value.is_signed = shape.element_signed;
                const auto enable = memory_index_matches(address, element, statement.location);
                cells.push_back(procedural_choice(enable, value, old_value, statement.location));
                if (element == shape.first) break;
            }
            return {"concatenation", "{}", target_signal.width, false, statement.location, std::move(cells)};
        }
        return lower_packed_process_write(statement, target_signal, tokens, signals, constants,
            environment, fallback, nullptr, four_state);
    }
    if (statement.kind == frontend::StatementKind::Block) {
        auto result = std::move(fallback);
        with_procedural_locals(statement, tokens, signals, constants, environment, four_state,
            [&](const auto& scoped) {
                lower_block_children(statement.body, environment, result,
                    [&](const auto& child, auto& active, auto& next) {
                        next = lower_process_statement(child, target, target_signal, tokens,
                            scoped, constants, std::move(next), four_state, &budget, &active);
                    }, select_loop_value);
            });
        return result;
    }
    if (statement.kind == frontend::StatementKind::If || is_case_statement(statement.kind)) {
        const auto execute = [&](const auto& child, auto& frame, auto& value) {
            value = lower_process_statement(child, target, target_signal, tokens, signals,
                constants, std::move(value), four_state, &budget, &frame);
        };
        const bool is_if = statement.kind == frontend::StatementKind::If;
        const auto merge = [&](TypedExpression condition, TypedExpression yes, TypedExpression no, bool jumps) {
            if (jumps) return select_loop_value(condition, yes, no, statement.location);
            if (environment.subprograms && environment.subprograms->dynamic_packed_reads) {
                // An unrelated branch must not duplicate the accumulated state update.
                if (same_loop_value(yes, no)) return yes;
                if (is_if && (yes.kind == "concatenation" || no.kind == "concatenation") &&
                    yes.width == target_signal.width && no.width == target_signal.width &&
                    yes.is_signed == target_signal.is_signed && no.is_signed == target_signal.is_signed &&
                    !yes.enum_type && !no.enum_type) {
                    return merge_procedural_value(condition, yes, no, statement.location);
                }
            }
            return TypedExpression{"conditional", is_if ? "if" : "case", target_signal.width,
                target_signal.is_signed, statement.location, {std::move(condition), std::move(yes), std::move(no)}};
        };
        if (is_if) return lower_if_branches(statement, environment, tokens, signals, constants,
            std::move(fallback), four_state, execute, merge);
        return lower_case_branches(statement, environment, tokens, signals, constants,
            std::move(fallback), four_state, execute, merge);
    }
    throw LoweringError(statement.location,
        "T016 sequential lowering requires a supported assignment, block, if/else, or case");
}

TypedExpression lower_clocked_process(const frontend::StatementSyntax& statement,
    const std::string& target, const TIRSignal& target_signal,
    const std::vector<frontend::Token>& tokens, const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants, TypedExpression fallback,
    bool four_state, const std::set<std::string>& module_counters, CombinationalEnvironment& environment) {
    for (const auto& name : module_counters) {
        const auto& signal = signals.at(name);
        environment.values.emplace(name, TypedExpression{"signal", name, signal.width,
            signal.is_signed, signal.location, {}});
        environment.assigned.emplace(name, ProcessCoverage{});
    }
    auto next = lower_process_statement(statement, target, target_signal, tokens, signals, constants,
        std::move(fallback), four_state, nullptr, &environment);
    if (module_counters.count(target)) return std::move(environment.values.at(target));
    return next;
}

bool is_constant_expression(const TypedExpression& expression) {
    if (expression.kind == "literal" || expression.kind == "constant") {
        return true;
    }
    if (expression.kind != "unary" && expression.kind != "binary" &&
        expression.kind != "conditional" && expression.kind != "concatenation" &&
        expression.kind != "assignment_resize" && expression.kind != "select") {
        return false;
    }
    return std::all_of(expression.operands.begin(), expression.operands.end(),
        [](const TypedExpression& operand) {
            return is_constant_expression(operand);
        });
}

TypedExpression lower_casez_match(
    const TypedExpression& selector,
    const frontend::ExpressionSpan& label_span,
    const std::vector<frontend::Token>& tokens,
    const frontend::SourceLocation& location, bool four_state, bool casex) {
    if (label_span.after_last_token != label_span.first_token + 1 ||
        label_span.first_token >= tokens.size() ||
        tokens[label_span.first_token].kind != frontend::TokenKind::Number) {
        throw LoweringError(location,
            "casez labels must be sized unsigned based literal patterns");
    }
    const auto& token = tokens[label_span.first_token];
    const auto quote = token.text.find('\'');
    if (quote == std::string::npos || quote == 0 || quote + 2 >= token.text.size()) {
        throw LoweringError(token.location,
            "casez pattern must have an explicit width and radix");
    }
    const auto radix = static_cast<char>(std::tolower(
        static_cast<unsigned char>(token.text[quote + 1])));
    const unsigned bits_per_digit = radix == 'b' ? 1 : radix == 'o' ? 3 : radix == 'h' ? 4 : 0;
    const bool decimal = radix == 'd' &&
        std::all_of(token.text.begin() + quote + 2, token.text.end(),
            [](char digit) { return (digit >= '0' && digit <= '9') || digit == '_'; }) &&
        token.text.find_first_of("0123456789", quote + 2) != std::string::npos;
    if (bits_per_digit == 0 && !decimal) {
        throw LoweringError(token.location,
            "casez wildcard patterns must use unsigned binary, octal, or hexadecimal literals");
    }
    const auto width = literal_width(token);
    if (width == 0 || width != selector.width) {
        throw LoweringError(token.location,
            "casez pattern width must exactly match its selector and fit the semantic profile");
    }
    if (four_state) {
        return TypedExpression{"casez_match", "four-state-z-wildcard", 1, false, location,
            {selector, TypedExpression{"literal", token.text, width, false, token.location, {}}}};
    }
    if (decimal) {
        return TypedExpression{"binary", "==", 1, false, location,
            {selector, TypedExpression{"literal", token.text, width, false, token.location, {}}}};
    }
    std::string digits = token.text.substr(quote + 2);
    digits.erase(std::remove(digits.begin(), digits.end(), '_'), digits.end());
    if (digits.empty()) {
        throw LoweringError(token.location,
            "casez pattern has no digits");
    }
    PackedValue pattern(width, 0);
    PackedValue mask(width, 0);
    const auto digit_mask = (1U << bits_per_digit) - 1;
    const auto is_wildcard = [&](unsigned char raw) {
        const auto digit = static_cast<char>(std::tolower(raw));
        return digit == '?' || digit == 'z' || (casex && digit == 'x');
    };
    std::size_t offset = 0;
    for (auto next = digits.rbegin(); next != digits.rend(); ++next, offset += bits_per_digit) {
        const auto digit = static_cast<char>(std::tolower(static_cast<unsigned char>(*next)));
        if (is_wildcard(digit)) continue;
        const auto value = digit >= '0' && digit <= '9' ? digit - '0' :
            digit >= 'a' && digit <= 'f' ? digit - 'a' + 10 : -1;
        if (value < 0 || static_cast<unsigned>(value) > digit_mask) {
            throw LoweringError(token.location,
                "casez pattern digit must match its radix or be Z or ?; X is unsupported");
        }
        for (unsigned bit = 0; bit < bits_per_digit && offset + bit < width; ++bit) {
            mask.set_bit(offset + bit);
            if ((static_cast<unsigned>(value) >> bit) & 1U) pattern.set_bit(offset + bit);
        }
    }
    // A leading wildcard pads with wildcards, while a known digit pads with significant zeros.
    if (!is_wildcard(digits.front())) {
        for (auto bit = offset; bit < width; ++bit) mask.set_bit(bit);
    }
    const auto format = [width](const PackedValue& value) {
        return value.fits(63) ? std::to_string(value.to_uint64()) :
            std::to_string(width) + "'h" + value.hex();
    };
    TypedExpression pattern_value{"literal", format(pattern), width, false, token.location, {}};
    TypedExpression significant_mask{"literal", format(mask), width, false, token.location, {}};
    return TypedExpression{"casez_match", "masked-equality", 1, false,
        location, {selector, std::move(pattern_value), std::move(significant_mask)}};
}

std::vector<TypedExpression> lower_case_conditions(
    const frontend::StatementSyntax& statement,
    const std::vector<frontend::Token>& tokens,
    const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants, bool four_state,
    const SubprogramScope* functions, SubprogramExpansion* subprogram_expansion) {
    const bool casez = statement.kind == frontend::StatementKind::CaseZ;
    const bool casex = statement.kind == frontend::StatementKind::CaseX;
    const bool masked_pattern = casez || (casex && !four_state);
    const bool dynamic_exact_labels = four_state || (functions && functions->dynamic_packed_reads);
    const bool exact_binary_casez = casez && !four_state && dynamic_exact_labels;
    const auto literal_pattern = [&](frontend::ExpressionSpan span) {
        const auto& first = tokens.at(span.first_token);
        return span.after_last_token == span.first_token + 1 && first.kind == frontend::TokenKind::Number &&
            first.text.find('\'') != std::string::npos;
    };
    auto selector = ExpressionParser(tokens, *statement.expression,
        signals, constants, 0, four_state, functions, subprogram_expansion).parse_raw();
    auto width = selector.width;
    auto is_signed = selector.is_signed;
    std::vector<std::vector<TypedExpression>> labels(statement.case_items.size());
    std::map<std::size_t, TypedExpression> casez_expressions;
    if (exact_binary_casez) {
        bool all_signed = is_signed;
        bool has_runtime_label = false;
        for (const auto& item : statement.case_items) {
            for (const auto span : item.labels) {
                if (literal_pattern(span)) {
                    all_signed = false;
                    continue;
                }
                auto label = ExpressionParser(tokens, span, signals, constants, 0,
                    four_state, functions, subprogram_expansion).parse_raw();
                all_signed &= label.is_signed;
                has_runtime_label |= !is_constant_expression(label);
                casez_expressions.emplace(span.first_token, std::move(label));
            }
        }
        if (has_runtime_label) is_signed = all_signed;
    } else if (!masked_pattern) {
        // The selector and all labels, including labels in other arms, share
        // one comparison width and signedness.
        for (std::size_t index = 0; index < statement.case_items.size(); ++index) {
            for (const auto& span : statement.case_items[index].labels) {
                auto label = ExpressionParser(tokens, span, signals, constants, 0,
                                              four_state, functions, subprogram_expansion).parse_raw();
                if (!casex && !dynamic_exact_labels && !is_constant_expression(label)) {
                    throw LoweringError(label.location, "case labels must be constant expressions");
                }
                width = std::max(width, label.width);
                is_signed = is_signed && label.is_signed;
                labels[index].push_back(std::move(label));
            }
        }
    }
    const auto apply_case_context = [&](TypedExpression& expression) {
        if (has_context_operands(expression)) {
            propagate_context_type(expression, width, is_signed);
        } else {
            normalize_expression_context(expression);
            resolve_fill_width(expression, width);
            convert_context_operand(expression, width, is_signed);
        }
    };
    apply_case_context(selector);
    std::vector<TypedExpression> conditions(statement.case_items.size());
    for (std::size_t index = 0; index < statement.case_items.size(); ++index) {
        const auto& item = statement.case_items[index];
        if (item.is_default) continue;
        std::optional<TypedExpression> combined;
        for (std::size_t item_index = 0; item_index < item.labels.size(); ++item_index) {
            TypedExpression match;
            if (masked_pattern) {
                const auto span = item.labels[item_index];
                if (literal_pattern(span)) {
                    match = lower_casez_match(selector, span, tokens, item.location, four_state, casex);
                } else {
                    ExpressionParser parser(tokens, span, signals, constants, 0,
                        four_state, functions, subprogram_expansion);
                    const auto cached = casez_expressions.find(span.first_token);
                    auto label = cached == casez_expressions.end() ? parser.parse_raw() : std::move(cached->second);
                    const bool runtime = !is_constant_expression(label);
                    if (label.width != selector.width || (runtime && !exact_binary_casez)) {
                        throw LoweringError(label.location, exact_binary_casez
                            ? "casez expression label must match the selector width"
                            : "casez/casex expression label requires a constant of the selector width",
                            frontend::InputDiagnosticKind::Unsupported);
                    }
                    apply_case_context(label);
                    if (!runtime) {
                        try {
                            const auto value = parser.evaluate_constant_bits(label);
                            label = {"literal", std::to_string(label.width) + "'h" + value.hex(),
                                     label.width, false, label.location, {}};
                        } catch (const LoweringError&) {
                            throw LoweringError(label.location,
                                "casez/casex expression label requires a known integral constant",
                                frontend::InputDiagnosticKind::Unsupported);
                        }
                    }
                    match = TypedExpression{four_state ? "casez_match" : "binary",
                        four_state ? "four-state-z-wildcard" : "==", 1, false, item.location,
                        {selector, std::move(label)}};
                }
            } else {
                auto& label = labels[index][item_index];
                apply_case_context(label);
                const auto kind = casex ? "casex_match" : "binary";
                const auto op = casex ? "four-state-xz-wildcard" : four_state ? "===" : "==";
                match = TypedExpression{kind, op, 1, false, item.location, {selector, std::move(label)}};
            }
            if (combined) {
                match = TypedExpression{"binary", "||", 1, false,
                    item.location, {std::move(*combined), std::move(match)}};
            }
            combined = std::move(match);
        }
        if (!combined) {
            throw LoweringError(item.location, "non-default case item has no match labels");
        }
        conditions[index] = std::move(*combined);
    }
    return conditions;
}

bool exhaustive_two_state_case(const frontend::StatementSyntax& statement,
    const std::vector<TypedExpression>& conditions, const std::vector<frontend::Token>& tokens,
    const std::map<std::string, TIRSignal>& signals, const std::map<std::string, TIRConstant>& constants) {
    if (statement.kind != frontend::StatementKind::Case &&
        statement.kind != frontend::StatementKind::CaseZ) return false;
    ExpressionParser parser(tokens, *statement.expression, signals, constants, 0);
    std::uint64_t width = 0;
    std::set<std::uint64_t> encodings;
    const auto collect = [&](const auto& self, const TypedExpression& match) -> bool {
        if (match.kind == "binary" && match.operands.size() == 2 && match.value == "||") {
            return self(self, match.operands[0]) && self(self, match.operands[1]);
        }
        const bool masked = match.kind == "casez_match" && match.value == "masked-equality" &&
            match.operands.size() == 3;
        if (!masked && (match.kind != "binary" || match.value != "==" || match.operands.size() != 2)) {
            return false;
        }
        const auto match_width = match.operands[0].width;
        if (match_width == 0 || match_width >= 64 || (width != 0 && width != match_width)) return false;
        width = match_width;
        try {
            if (masked && static_cast<std::uint64_t>(parser.evaluate_constant_integer(match.operands[2])) !=
                    (std::uint64_t{1} << width) - 1) {
                return false;
            }
            const auto value = parser.evaluate_constant_integer(match.operands[1]);
            encodings.insert(PackedValue(width, static_cast<std::uint64_t>(value)).to_uint64());
        } catch (const LoweringError&) {
            return false;
        }
        return true;
    };
    for (std::size_t index = 0; index < conditions.size(); ++index) {
        if (!statement.case_items[index].is_default && !collect(collect, conditions[index])) return false;
    }
    return width != 0 && encodings.size() == (std::uint64_t{1} << width);
}

bool contains_procedural_branch(const frontend::StatementSyntax& statement) {
    if (statement.kind == frontend::StatementKind::If || is_case_statement(statement.kind)) return true;
    return std::any_of(statement.body.begin(), statement.body.end(), contains_procedural_branch);
}

bool loop_value_needs_definition(const TypedExpression& value) {
    // Keep small expressions inline so the solver can share them structurally
    // with expressions outside the loop. Spill before another iteration can
    // duplicate a substantial tree.
    std::size_t inline_nodes = 224;
    const auto fits = [&](const auto& self, const TypedExpression& node) -> bool {
        if (inline_nodes == 0) return false;
        --inline_nodes;
        return std::all_of(node.operands.begin(), node.operands.end(),
            [&](const auto& operand) { return self(self, operand); });
    };
    if (fits(fits, value)) return false;
    const auto has_model_reference = [](const auto& self, const TypedExpression& node) -> bool {
        return node.kind == "signal" || node.kind == "packed_invalid" || node.kind == "memory_invalid" ||
            std::any_of(node.operands.begin(), node.operands.end(),
                [&](const auto& operand) { return self(self, operand); });
    };
    return has_model_reference(has_model_reference, value);
}

void lower_combinational_statement(
    const frontend::StatementSyntax& statement,
    const std::set<std::string>& targets,
    const std::vector<frontend::Token>& tokens,
    const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants,
    CombinationalEnvironment& environment, bool four_state = false,
    ProcessExpansion* expansion = nullptr) {
    ProcessExpansion local_expansion(environment.subprograms ? environment.subprograms->loop_expansion_nodes : 0);
    auto& budget = expansion ? *expansion : local_expansion;
    if (!can_continue(environment)) return;
    if (is_loop_jump(statement.kind)) {
        record_loop_jump(statement, environment);
        return;
    }
    if (statement.kind == frontend::StatementKind::TaskReturn) {
        record_subprogram_return(environment, targets, statement.location);
        return;
    }
    if (statement.task_call) {
        lower_task_call(statement, targets, tokens, signals, constants, environment, four_state);
        return;
    }
    if (statement.kind == frontend::StatementKind::For || statement.kind == frontend::StatementKind::Foreach) {
        // Earlier iterations retain their assigned slices in the accumulated value.
        // In the retry, charge the cumulative budget only once per repeated slice.
        budget.reuse_packed_slices |= environment.subprograms &&
            uses_aligned_packed_reads(environment.subprograms->packed_reads);
        const auto* writer = environment.loop_value_writer;
        const bool share_values = writer && contains_procedural_branch(statement.body.front());
        const auto finish_value = [&](const std::string& name, CombinationalEnvironment& active) {
            auto& value = active.values.at(name);
            budget.check_expression(value, statement.location);
            if (!share_values) return;
            const auto& coverage = active.assigned.at(name);
            if (coverage.whole) {
                if (loop_value_needs_definition(value)) value = (*writer)(std::move(value));
                return;
            }

            const auto ranges = coverage.ranges(value.width);
            if (ranges.empty()) return;
            // Share only definitely assigned slices. Leave untouched bits as
            // slices of the prior value, without introducing a feedback edge.
            std::vector<TypedExpression> parts;
            auto high = value.width;
            for (auto range = ranges.rbegin(); range != ranges.rend(); ++range) {
                const auto end = range->offset + range->width;
                if (end < high) parts.push_back(process_slice(value, end, high - end, statement.location));
                auto piece = process_slice(value, range->offset, range->width, statement.location);
                if (loop_value_needs_definition(piece)) piece = (*writer)(std::move(piece));
                parts.push_back(std::move(piece));
                high = range->offset;
            }
            if (high != 0) parts.push_back(process_slice(value, 0, high, statement.location));
            auto shared = process_concatenation(std::move(parts), value.width, statement.location);
            shared.is_signed = value.is_signed;
            shared.enum_type = value.enum_type;
            value = std::move(shared);
        };
        std::monostate no_pending_write;
        lower_static_loop(statement, tokens, signals, constants, budget, environment, no_pending_write,
            [&](const auto& scoped, auto& active, auto&) {
                lower_combinational_statement(statement.body.front(), targets, tokens, signals,
                    scoped, active, four_state, &budget);
                for (const auto& target : targets) finish_value(target, active);
                if (share_values) {
                    for (const auto& name : active.locals) {
                        if (targets.count(name) == 0) finish_value(name, active);
                    }
                }
            }, merge_loop_values);
        return;
    }
    if (statement.kind == frontend::StatementKind::Assignment) {
        if (!statement.concatenated_targets.empty()) {
            if (statement.nonblocking) {
                throw LoweringError(statement.location, "always_comb assignments must use blocking '='");
            }
            auto writes = lower_concatenated_writes(statement, tokens, signals, constants, environment, four_state);
            for (auto& write : writes) {
                if (!targets.count(write.name) && !environment.locals.count(write.name)) {
                    throw LoweringError(statement.location, "concatenated target is not writable in this process");
                }
                apply_concatenated_blocking_write(write, environment, statement.location);
            }
            return;
        }
        if (!statement.lvalue ||
            statement.lvalue->first_token >= tokens.size() ||
            tokens[statement.lvalue->first_token].kind !=
                frontend::TokenKind::Identifier) {
            throw LoweringError(statement.location,
                "always_comb assignment requires a declared signal target");
        }
        const auto& target = tokens[statement.lvalue->first_token].text;
        const auto signal = signals.find(target);
        if ((!targets.count(target) && !environment.locals.count(target)) || signal == signals.end() ||
            signal->second.role == "input") {
            throw LoweringError(statement.location,
                "always_comb target must be a declared writable signal in this process");
        }
        if (statement.nonblocking) {
            throw LoweringError(statement.location,
                "always_comb assignments must use blocking '=' in this T016 slice");
        }
        if (signal->second.unpacked_memory) {
            throw LoweringError(statement.location, "event memory requires edge-triggered nonblocking writes",
                                frontend::InputDiagnosticKind::Unsupported);
        }
        assign_blocking_value(statement, signal->second, tokens, signals, constants, environment, four_state);
        if (statement.function_return) record_subprogram_return(environment, targets, statement.location);
        return;
    }
    if (statement.kind == frontend::StatementKind::Block) {
        with_procedural_locals(statement, tokens, signals, constants, environment, four_state,
            [&](const auto& scoped) {
                std::monostate no_pending_write;
                lower_block_children(statement.body, environment, no_pending_write,
                    [&](const auto& child, auto& active, auto&) {
                        lower_combinational_statement(child, targets, tokens, scoped,
                            constants, active, four_state, &budget);
                    }, merge_loop_values);
            });
        return;
    }
    if (statement.kind == frontend::StatementKind::If || is_case_statement(statement.kind)) {
        const auto execute = [&](const auto& child, auto& frame, auto&) {
            lower_combinational_statement(child, targets, tokens, signals, constants, frame, four_state, &budget);
        };
        if (statement.kind == frontend::StatementKind::If) {
            lower_if_branches(statement, environment, tokens, signals, constants,
                std::monostate{}, four_state, execute, merge_loop_values);
        } else {
            lower_case_branches(statement, environment, tokens, signals, constants,
                std::monostate{}, four_state, execute, merge_loop_values);
        }
        return;
    }
    throw LoweringError(statement.location,
        "unsupported statement kind in always_comb process");
}

CombinationalEnvironment subprogram_environment(const SubprogramScope& scope, SubprogramExpansion& expansion,
    const std::map<std::string, TIRSignal>& formals, std::map<std::string, TypedExpression> copy_in) {
    CombinationalEnvironment environment;
    environment.subprograms = &scope;
    environment.subprogram_expansion = &expansion;
    environment.values = std::move(copy_in);
    for (const auto& [name, signal] : formals) {
        environment.locals.insert(name);
        auto& coverage = environment.assigned[name];
        if (environment.values.count(name)) {
            coverage.write({0, signal.width}, signal.width);
        } else {
            // A read can observe this placeholder only after definite assignment replaces it.
            environment.values.emplace(name, TypedExpression{"constant", "0", signal.width, signal.is_signed,
                signal.location, {}});
        }
    }
    return environment;
}

TypedExpression lower_function_body(
    const frontend::FunctionSyntax& function, const std::vector<frontend::Token>& tokens,
    const SubprogramScope& functions, const std::map<std::string, TIRConstant>& constants,
    SubprogramExpansion& expansion, const TIRSignal& result_type,
    std::map<std::string, TIRSignal> formals, std::map<std::string, TypedExpression> arguments,
    bool four_state) {
    const auto& result = result_type.name;
    formals.emplace(result, result_type);
    auto environment = subprogram_environment(functions, expansion, formals, std::move(arguments));
    if (functions.module_signals) {
        for (const auto& [name, signal] : *functions.module_signals) {
            auto [captured, inserted] = formals.try_emplace(name, signal);
            if (inserted) captured->second.role = "function_capture";
        }
    }
    lower_combinational_statement(function.body, {result}, tokens, formals, constants,
                                  environment, four_state);
    if (can_continue(environment) && !environment.assigned.at(result).whole) {
        throw LoweringError(result_type.location, "function '" + result + "' has a path without a complete result",
                            frontend::InputDiagnosticKind::Unsupported);
    }
    auto value = subprogram_output(environment, result, result_type.location);
    if (environment.subprogram_exit && environment.subprogram_exit->guard) {
        expansion.charge(value, result_type.location);
    }
    return value;
}

void collect_task_locals(const frontend::StatementSyntax& statement, std::set<std::string>& locals) {
    for (const auto& declaration : statement.local_declarations) locals.insert(declaration.name);
    for (const auto& child : statement.body) collect_task_locals(child, locals);
    for (const auto& child : statement.else_body) collect_task_locals(child, locals);
    for (const auto& item : statement.case_items) {
        for (const auto& child : item.statements) collect_task_locals(child, locals);
    }
}

void lower_task_call(const frontend::StatementSyntax& statement,
    const std::set<std::string>& targets, const std::vector<frontend::Token>& tokens,
    const std::map<std::string, TIRSignal>& signals, const std::map<std::string, TIRConstant>& constants,
    CombinationalEnvironment& caller, bool four_state) {
    const auto& task = resolve_task_call(statement, caller.subprograms);
    const auto& call = *statement.task_call;
    const auto& scope = *caller.subprograms;
    SubprogramExpansion local_expansion;
    auto& expansion = caller.subprogram_expansion ? *caller.subprogram_expansion : local_expansion;

    struct CopyOut {
        std::string formal;
        std::string target;
        frontend::PackedSelection destination;
    };
    std::map<std::string, TIRSignal> formals;
    std::map<std::string, TypedExpression> copy_in;
    std::vector<CopyOut> copy_out;
    std::map<std::string, PackedValue> written;
    std::set<std::string> outputs;

    for (std::size_t index = 0; index < task.arguments.size(); ++index) {
        const auto& argument = task.arguments[index];
        const auto type = ExpressionParser::subprogram_value_type(argument.value, tokens, scope.constants, four_state);
        formals.emplace(type.name, type);
        if (argument.direction != frontend::ArgumentDirection::Output) {
            const std::map<std::string, TIRSignal> no_signals;
            auto value = task_supplies_argument(call, index)
                ? lower_process_expression(call.arguments[index], tokens, signals, constants,
                    caller, type.width, true, four_state)
                : ExpressionParser(tokens, *argument.default_value, no_signals, scope.constants,
                    type.width, four_state).parse(true);
            if (type.enum_type && value.enum_type != type.enum_type) {
                throw LoweringError(value.location, "task argument '" + type.name +
                    "' requires a value of the same enum type", frontend::InputDiagnosticKind::Unsupported);
            }
            copy_in.emplace(type.name, ExpressionParser::subprogram_boundary(std::move(value), type));
        }
        if (argument.direction == frontend::ArgumentDirection::Input) continue;

        const auto actual = call.arguments[index];
        const auto& target = task_destination_token(tokens, actual);
        reject_body_loop_write(target.text, constants, target.location);
        const auto signal = signals.find(target.text);
        if (signal == signals.end() || signal->second.role == "input" ||
            (!targets.count(target.text) && !caller.locals.count(target.text))) {
            throw LoweringError(target.location, "task copy-out target must be writable in the calling scope",
                                frontend::InputDiagnosticKind::Unsupported);
        }
        frontend::StatementSyntax destination;
        destination.location = target.location;
        destination.lvalue = actual;
        std::optional<std::string> destination_enum;
        const auto slice = process_destination(destination, tokens, signals, constants, signal->second, four_state,
            scope.dynamic_packed_reads ? &destination_enum : nullptr);
        if (destination_enum && destination_enum != type.enum_type) {
            throw LoweringError(target.location, "task copy-out requires a destination of the same enum type",
                                frontend::InputDiagnosticKind::Unsupported);
        }
        const auto mask = ProcessCoverage::selection_mask(slice);
        auto& occupied = written[signal->second.name];
        if ((occupied & mask).any()) {
            throw LoweringError(target.location, "overlapping task copy-out targets are outside this profile",
                                frontend::InputDiagnosticKind::Unsupported);
        }
        occupied = occupied | mask;
        copy_out.push_back({type.name, target.text, slice});
        outputs.insert(type.name);
    }

    if (expansion.active.size() >= 64 || !expansion.active.insert(call.name).second) {
        throw LoweringError(statement.location, "recursive or excessively nested task call '" + call.name + "'",
                            frontend::InputDiagnosticKind::Unsupported);
    }
    auto environment = subprogram_environment(scope, expansion, formals, std::move(copy_in));
    auto task_signals = formals;
    std::map<std::string, ProcessCoverage> effect_writes;
    if (scope.module_signals) {
        std::set<std::string> active_tasks;
        environment.task_effects = collect_task_effects(task, call, statement.location, tokens, scope, active_tasks);
        std::set<std::string> task_locals;
        collect_task_locals(task.body, task_locals);
        for (const auto& [name, signal] : *scope.module_signals) {
            if (formals.count(name) || task_locals.count(name) || caller.locals.count(name) ||
                signal.unpacked_array || signal.unpacked_memory) continue;
            task_signals.emplace(name, signal);
            const auto incoming = caller.values.find(name);
            environment.values.emplace(name, incoming != caller.values.end() ? incoming->second :
                TypedExpression{"signal", name, signal.width, signal.is_signed, signal.location, {}});
            const auto coverage = caller.assigned.find(name);
            environment.assigned.emplace(name, coverage != caller.assigned.end() ? coverage->second : ProcessCoverage{});
        }
        for (const auto& effect : environment.task_effects) {
            const auto signal = task_signals.find(effect);
            if (!targets.count(effect) || signal == task_signals.end() || signal->second.role == "input" ||
                !caller.values.count(effect)) {
                throw LoweringError(statement.location, "task module write requires a writable packed signal in "
                    "the calling combinational process: '" + effect + "'", frontend::InputDiagnosticKind::Unsupported);
            }
            outputs.insert(effect);
        }
        environment.touched = &effect_writes;
    }
    lower_combinational_statement(task.body, outputs, tokens, task_signals, scope.constants, environment, four_state);

    // Blocking module writes precede argument copy-out, including on early return.
    for (const auto& effect : environment.task_effects) {
        const auto& signal = task_signals.at(effect);
        auto value = subprogram_output(environment, effect, statement.location);
        expansion.charge(value, statement.location);
        caller.values.at(effect) = std::move(value);
        auto coverage = environment.assigned.at(effect);
        if (environment.subprogram_exit) {
            const auto& early = environment.subprogram_exit->effects.at(effect);
            coverage = can_continue(environment) ? coverage.common(early) : early;
        }
        caller.assigned.at(effect) = std::move(coverage);
        for (const auto range : effect_writes[effect].ranges(signal.width)) {
            caller.record_write(effect, range, signal.width);
        }
    }
    for (const auto& binding : copy_out) {
        if (can_continue(environment) && !environment.assigned.at(binding.formal).whole) {
            throw LoweringError(statement.location, "task '" + call.name + "' has a path without a complete output '" +
                                binding.formal + "'", frontend::InputDiagnosticKind::Unsupported);
        }
        auto& previous = caller.values.at(binding.target);
        const auto& target = signals.at(binding.target);
        auto value = subprogram_output(environment, binding.formal, statement.location);
        const auto& formal = formals.at(binding.formal);
        if (formal.enum_type || !formal.packed_members.empty() || !formal.packed_dimensions.empty()) {
            value = ExpressionParser::subprogram_boundary(std::move(value), formal);
        }
        expansion.charge(value, statement.location);
        previous = write_process_destination(std::move(value), target, binding.destination, previous, statement.location);
        if (caller.subprogram_expansion) {
            caller.subprogram_expansion->charge(previous, statement.location);
        }
        caller.assigned.at(binding.target).write(binding.destination, target.width);
        caller.record_write(binding.target, binding.destination, target.width);
    }
    expansion.active.erase(call.name);
}

void collect_signal_references(const TypedExpression& expression,
                               std::set<std::string>& references) {
    if (expression.kind == "signal") references.insert(expression.value);
    for (const auto& operand : expression.operands) {
        collect_signal_references(operand, references);
    }
}

std::optional<std::pair<std::string, frontend::PackedSelection>>
sensitivity_reference(const TypedExpression& expression) {
    if (expression.kind == "signal") {
        return std::make_pair(expression.value, frontend::PackedSelection{0, expression.width});
    }
    if (expression.kind == "select" && expression.operands.at(0).kind == "signal" &&
        expression.operands.at(1).kind == "constant") {
        return std::make_pair(expression.operands[0].value,
            frontend::PackedSelection{std::stoull(expression.operands[1].value), expression.width});
    }
    return std::nullopt;
}

void validate_explicit_sensitivity(const frontend::ProcessSyntax& process,
    const std::set<std::string>& targets, const std::vector<frontend::Token>& tokens,
    const std::map<std::string, TIRSignal>& signals, const std::map<std::string, TIRConstant>& constants,
    const CombinationalEnvironment& environment) {
    std::map<std::string, PackedValue> listed;
    for (const auto span : process.sensitivity) {
        auto expression = ExpressionParser(tokens, span, signals, constants, 0).parse();
        const auto ref = sensitivity_reference(expression);
        if (!ref) {
            throw LoweringError(expression.location, "explicit sensitivity requires a signal or constant selection",
                                frontend::InputDiagnosticKind::Unsupported);
        }
        auto& mask = listed[ref->first];
        mask = mask | ProcessCoverage::selection_mask(ref->second);
    }

    const auto check = [&](const auto& self, const TypedExpression& expression) -> void {
        const auto ref = sensitivity_reference(expression);
        if (!ref) {
            for (const auto& operand : expression.operands) self(self, operand);
            return;
        }
        const auto needed = ProcessCoverage::selection_mask(ref->second);
        const auto found = listed.find(ref->first);
        if (found == listed.end() || (found->second & needed) != needed) {
            throw LoweringError(process.location,
                "explicit sensitivity list does not cover all read bits of '" + ref->first + "'",
                frontend::InputDiagnosticKind::Unsupported);
        }
    };
    for (const auto& target : targets) check(check, environment.values.at(target));
}

void require_wildcard_dependency(const frontend::ProcessSyntax& process,
    const std::set<std::string>& targets,
    const std::map<std::string, TIRSignal>& signals,
    const CombinationalEnvironment& environment, bool lexical_names = false) {
    if (!process.wildcard_sensitivity) return;
    const auto captures_module = [](const auto& self, const TypedExpression& expression) -> bool {
        return expression.module_capture || std::any_of(expression.operands.begin(), expression.operands.end(),
            [&](const auto& operand) { return self(self, operand); });
    };
    std::set<std::string> written;
    std::set<std::string> referenced;
    for (const auto& target : targets) {
        const auto& value = environment.values.at(target);
        if (captures_module(captures_module, value)) {
            throw LoweringError(process.location, "wildcard always with a function module read requires an explicit "
                "sensitivity list or always_comb", frontend::InputDiagnosticKind::Unsupported);
        }
        written.insert(lexical_names ? target : signals.at(target).name);
        collect_signal_references(value, referenced);
    }
    if (std::none_of(referenced.begin(), referenced.end(),
                    [&](const auto& name) { return written.count(name) == 0; })) {
        throw LoweringError(process.location,
            "wildcard always requires a sensitivity dependency outside its procedural targets",
            frontend::InputDiagnosticKind::Unsupported);
    }
}


// Fixed slices of a multi-driver vector can form an acyclic network even
// when the coarse graph of whole-signal dependencies contains a cycle.
void separate_packed_driver_cycles(TIRModule& module, const std::set<std::string>& packed_targets) {
    if (packed_targets.empty()) return;
    std::map<std::string, std::set<std::string>> dependencies;
    for (const auto& equation : module.combinational_equations)
        collect_signal_references(equation.expression, dependencies[equation.target]);
    std::set<std::string> split;
    for (const auto& target : packed_targets) {
        std::set<std::string> visited;
        const auto reaches_target = [&](const auto& self, const std::string& signal) -> bool {
            if (signal == target) return true;
            const auto source = dependencies.find(signal);
            return source != dependencies.end() && visited.insert(signal).second &&
                std::any_of(source->second.begin(), source->second.end(),
                    [&](const auto& next) { return self(self, next); });
        };
        const auto source = dependencies.find(target);
        if (source != dependencies.end() &&
            std::any_of(source->second.begin(), source->second.end(),
                [&](const auto& next) { return reaches_target(reaches_target, next); })) split.insert(target);
    }
    if (split.empty()) return;

    std::set<std::string> used;
    for (const auto& signal : module.signals) used.insert(signal.name);
    for (const auto& constant : module.parameters) used.insert(constant.name);
    std::map<std::string, std::vector<TypedExpression>> bits;
    std::vector<TIREquation> bit_drivers;
    for (auto& equation : module.combinational_equations) {
        if (!split.count(equation.target)) continue;
        auto& parts = bits[equation.target];
        for (std::uint64_t offset = 0; offset < equation.target_width; ++offset) {
            const auto name = "__q3a_packed_driver_" + equation.target + "." + std::to_string(offset);
            if (!used.insert(name).second)
                throw LoweringError(equation.location, "generated packed driver name conflicts with RTL: " + name);
            module.signals.emplace_back(name, 1, false, "internal", equation.location);
            bit_drivers.push_back({name, 1, process_slice(equation.expression, offset, 1, equation.location),
                                   equation.location});
            parts.push_back({"signal", name, 1, false, equation.location, {}});
        }
        auto ordered = parts;
        std::reverse(ordered.begin(), ordered.end());
        const auto sign = equation.expression.is_signed;
        equation.expression = process_concatenation(std::move(ordered), equation.target_width, equation.location);
        equation.expression.is_signed = sign;
    }
    for (auto& equation : bit_drivers) module.combinational_equations.push_back(std::move(equation));
    const auto redirect = [&](const auto& self, TypedExpression& expression) -> void {
        if (expression.kind == "select" && expression.operands[0].kind == "signal") {
            const auto found = bits.find(expression.operands[0].value);
            if (found != bits.end()) {
                const auto offset = std::stoull(expression.operands[1].value);
                std::vector<TypedExpression> selected;
                for (auto bit = offset + expression.width; bit != offset; --bit)
                    selected.push_back(found->second.at(bit - 1));
                auto lowered = process_concatenation(std::move(selected), expression.width, expression.location);
                lowered.is_signed = expression.is_signed;
                lowered.enum_type = expression.enum_type;
                expression = std::move(lowered);
                return;
            }
        }
        for (auto& operand : expression.operands) self(self, operand);
    };
    for (auto* equations : {&module.combinational_equations, &module.next_state_equations})
        for (auto& equation : *equations) redirect(redirect, equation.expression);
}

void validate_combinational_acyclic(const TIRModule& module) {
    std::map<std::string, const TIREquation*> equations;
    for (const auto& equation : module.combinational_equations) {
        equations.emplace(equation.target, &equation);
    }
    std::map<std::string, std::vector<std::string>> dependencies;
    for (const auto& equation : module.combinational_equations) {
        std::set<std::string> references;
        collect_signal_references(equation.expression, references);
        for (const auto& reference : references) {
            if (equations.find(reference) != equations.end()) {
                dependencies[equation.target].push_back(reference);
            }
        }
    }
    std::map<std::string, unsigned char> color;
    const auto visit = [&](const auto& self, const std::string& target) -> void {
        color[target] = 1;
        for (const auto& dependency : dependencies[target]) {
            if (color[dependency] == 1) {
                const auto equation = equations.find(target);
                if (equation != equations.end()) {
                    throw LoweringError(equation->second->location,
                        "combinational dependency cycle includes signal '" +
                        dependency + "'");
                }
            }
            if (color[dependency] == 0) self(self, dependency);
        }
        color[target] = 2;
    };
    for (const auto& [target, equation] : equations) {
        (void)equation;
        if (color[target] == 0) visit(visit, target);
    }
}

frontend::ExpressionSpan strip_outer_parentheses(
    frontend::ExpressionSpan span,
    const std::vector<frontend::Token>& tokens) {
    for (;;) {
        if (span.after_last_token <= span.first_token + 1 ||
            tokens[span.first_token].text != "(" ||
            tokens[span.after_last_token - 1].text != ")") {
            return span;
        }
        int depth = 0;
        std::size_t matching_close = span.first_token;
        for (auto index = span.first_token; index < span.after_last_token; ++index) {
            if (tokens[index].text == "(") ++depth;
            else if (tokens[index].text == ")") {
                --depth;
                if (depth == 0) {
                    matching_close = index;
                    break;
                }
            }
        }
        if (matching_close != span.after_last_token - 1) return span;
        ++span.first_token;
        --span.after_last_token;
    }
}

std::optional<std::size_t> find_top_level_token(
    const frontend::ExpressionSpan& span,
    const std::vector<frontend::Token>& tokens,
    const std::set<std::string>& candidates) {
    int parentheses = 0;
    int brackets = 0;
    int braces = 0;
    int conditionals = 0;
    for (auto index = span.first_token; index < span.after_last_token; ++index) {
        const auto& text = tokens[index].text;
        if (parentheses == 0 && brackets == 0 && braces == 0) {
            if (text == "?") ++conditionals;
            else if (text == ":" && conditionals > 0) --conditionals;
            else if (candidates.find(text) != candidates.end()) return index;
        }
        if (text == "(") ++parentheses;
        else if (text == ")") --parentheses;
        else if (text == "[" || text == "[*") ++brackets;
        else if (text == "]") --brackets;
        else if (text == "{") ++braces;
        else if (text == "}") --braces;
    }
    return std::nullopt;
}

std::uint64_t parse_sva_constant_bound(
    const frontend::ExpressionSpan& span,
    const std::vector<frontend::Token>& tokens,
    const std::map<std::string, TIRConstant>& constants,
    const std::string& description) {
    if (span.first_token >= span.after_last_token || span.after_last_token > tokens.size()) {
        throw LoweringError(span.first_token < tokens.size()
            ? tokens[span.first_token].location
            : frontend::SourceLocation{"<sva>", 1, 1, 0},
            description + " is missing");
    }
    if (span.after_last_token != span.first_token + 1) {
        const std::map<std::string, TIRSignal> no_signals;
        ExpressionParser parser(tokens, span, no_signals, constants, 0);
        return parser.evaluate_nonnegative_constant(parser.parse(), description);
    }
    const auto& token = tokens[span.first_token];
    if (token.kind == frontend::TokenKind::Identifier) {
        const auto constant = constants.find(token.text);
        if (constant != constants.end() && constant->second.unpacked_array) {
            throw LoweringError(token.location, description + " requires a scalar constant or an array element");
        }
        if (constant != constants.end() && constant->second.wide_value) {
            const auto& value = *constant->second.wide_value;
            if (value.fits(64) && (!constant->second.is_signed || !value.bit(value.width() - 1))) {
                return value.to_uint64();
            }
            throw LoweringError(token.location, description + " exceeds the nonnegative constant bound");
        }
        if (constant == constants.end() ||
            (constant->second.is_signed && constant->second.value < 0)) {
            throw LoweringError(token.location,
                description + " does not resolve to a nonnegative constant");
        }
        return static_cast<std::uint64_t>(constant->second.value);
    }
    if (token.kind != frontend::TokenKind::Number) {
        throw LoweringError(token.location,
            description + " must be an unsigned integer constant");
    }
    const auto quote = token.text.find('\'');
    if (quote == 0) {
        throw LoweringError(token.location, description + " requires an explicitly sized literal");
    }
    if (quote != std::string::npos) {
        const std::map<std::string, TIRSignal> no_signals;
        ExpressionParser parser(tokens, span, no_signals, constants, 0);
        return parser.evaluate_nonnegative_constant(parser.parse(), description);
    }

    auto digits = token.text;
    digits.erase(std::remove(digits.begin(), digits.end(), '_'), digits.end());
    if (digits.empty()) {
        throw LoweringError(token.location, description + " is empty");
    }
    std::uint64_t value = 0;
    const auto parsed = std::from_chars(digits.data(),
        digits.data() + digits.size(), value, 10);
    if (parsed.ec != std::errc{} || parsed.ptr != digits.data() + digits.size()) {
        throw LoweringError(token.location,
            description + " is not a supported nonnegative integer constant");
    }
    return value;
}

struct LoweredSvaSequence {
    TIRSequence sequence;
    std::uint64_t maximum_past_delay = 0;
    std::uint64_t required_history_warmup = 0;
    std::vector<std::uint64_t> term_past_delays;
};

constexpr std::size_t kMaximumLoweredSvaTerms = 10000;

std::vector<std::size_t> lowered_path_lengths(const TIRSequence& sequence) {
    return sequence.path_lengths.empty()
        ? std::vector<std::size_t>{sequence.terms.size()} : sequence.path_lengths;
}

void append_lowered_path(LoweredSvaSequence& output, const LoweredSvaSequence& input,
                         std::size_t first, std::size_t length,
                         const frontend::SourceLocation& location) {
    if (length > kMaximumLoweredSvaTerms - output.sequence.terms.size()) {
        throw LoweringError(location, "sequence exceeds the lowered SVA term limit of 10000");
    }
    for (auto index = first; index < first + length; ++index) {
        output.sequence.terms.push_back(input.sequence.terms[index]);
        output.term_past_delays.push_back(input.term_past_delays[index]);
    }
}

void concatenate_lowered(LoweredSvaSequence& left, LoweredSvaSequence right,
                         const frontend::SourceLocation& location) {
    left.maximum_past_delay = std::max(left.maximum_past_delay, right.maximum_past_delay);
    if (left.sequence.terms.empty()) {
        left = std::move(right);
    } else if (left.sequence.path_lengths.empty() && right.sequence.path_lengths.empty()) {
        append_lowered_path(left, right, 0, right.sequence.terms.size(), location);
    } else {
        LoweredSvaSequence joined;
        joined.maximum_past_delay = left.maximum_past_delay;
        const auto left_lengths = lowered_path_lengths(left.sequence);
        const auto right_lengths = lowered_path_lengths(right.sequence);
        std::size_t left_first = 0;
        for (const auto left_length : left_lengths) {
            std::size_t right_first = 0;
            for (const auto right_length : right_lengths) {
                append_lowered_path(joined, left, left_first, left_length, location);
                append_lowered_path(joined, right, right_first, right_length, location);
                joined.sequence.path_lengths.push_back(left_length + right_length);
                right_first += right_length;
            }
            left_first += left_length;
        }
        left = std::move(joined);
    }
}

struct SvaMatchTerm {
    std::size_t index;
    std::uint64_t sample;
};

using SvaMatchesByEnd = std::map<std::uint64_t, std::vector<std::vector<SvaMatchTerm>>>;

SvaMatchesByEnd expand_sequence_operand(const TIRSequence& sequence, const std::string& operation,
                                       const frontend::SourceLocation& location) {
    SvaMatchesByEnd matches;
    std::size_t retained = 0;
    std::size_t first = 0;
    for (const auto length : lowered_path_lengths(sequence)) {
        std::vector<std::vector<SvaMatchTerm>> paths(1);
        for (auto index = first; index < first + length; ++index) {
            const auto& term = sequence.terms[index];
            std::vector<std::vector<SvaMatchTerm>> next;
            std::size_t expanded = 0;
            for (const auto& path : paths) {
                const auto previous = path.empty() ? 0 : path.back().sample;
                if (term.delay_from_previous > 128 - previous ||
                    term.repeat_max - 1 > 128 - previous - term.delay_from_previous) {
                    throw LoweringError(location, operation + " operands must fit the finite 128-sample profile",
                                        frontend::InputDiagnosticKind::Unsupported);
                }
                auto choice = path;
                const auto start = previous + term.delay_from_previous;
                for (std::uint64_t count = 1; count <= term.repeat_max; ++count) {
                    choice.push_back({index, start + count - 1});
                    if (count < term.repeat_min) continue;
                    if (choice.size() > kMaximumLoweredSvaTerms - retained - expanded) {
                        throw LoweringError(location, operation + " exceeds the lowered SVA term limit of 10000");
                    }
                    expanded += choice.size();
                    next.push_back(choice);
                }
            }
            if (index + 1 == first + length) retained += expanded;
            paths = std::move(next);
        }
        for (auto& path : paths) {
            const auto end = path.back().sample;
            matches[end].push_back(std::move(path));
        }
        first += length;
    }
    return matches;
}

void append_merged_sva_path(LoweredSvaSequence& result, const LoweredSvaSequence& left,
                            const LoweredSvaSequence& right, const std::vector<SvaMatchTerm>& a,
                            const std::vector<SvaMatchTerm>& b, std::uint64_t delay,
                            const std::string& operation, const frontend::SourceLocation& location,
                            std::uint64_t left_shift = 0) {
    const auto length = a.size() + b.size();
    if (length > kMaximumLoweredSvaTerms - result.sequence.terms.size()) {
        throw LoweringError(location, operation + " exceeds the lowered SVA term limit of 10000");
    }
    auto first = a.begin();
    auto second = b.begin();
    std::uint64_t previous = 0;
    for (std::size_t i = 0; i < length; ++i) {
        const bool from_left = second == b.end() ||
            (first != a.end() && first->sample + left_shift <= second->sample);
        const auto& operand = from_left ? left : right;
        const auto& sampled = from_left ? *first++ : *second++;
        auto term = operand.sequence.terms[sampled.index];
        const auto sample = sampled.sample + (from_left ? left_shift : 0);
        term.delay_from_previous = sample - previous + (i == 0 ? delay : 0);
        term.repeat_min = 1;
        term.repeat_max = 1;
        previous = sample;
        result.sequence.terms.push_back(std::move(term));
        result.term_past_delays.push_back(operand.term_past_delays[sampled.index]);
    }
    result.sequence.path_lengths.push_back(length);
}

LoweredSvaSequence combine_sva_matches(const LoweredSvaSequence& left, const LoweredSvaSequence& right,
                                      std::uint64_t delay, const std::string& operation,
                                      const frontend::SourceLocation& location) {
    const bool equal_end = operation == "intersection";
    const bool contains = operation == "within";
    const auto left_matches = expand_sequence_operand(left.sequence, operation, location);
    const auto right_matches = expand_sequence_operand(right.sequence, operation, location);
    if (delay > 128) {
        throw LoweringError(location, operation + " delay exceeds the finite 128-sample profile",
                            frontend::InputDiagnosticKind::Unsupported);
    }
    LoweredSvaSequence result;
    result.maximum_past_delay = std::max(left.maximum_past_delay, right.maximum_past_delay);
    for (const auto& [end, left_paths] : left_matches) {
        const auto first = equal_end || contains ? right_matches.lower_bound(end) : right_matches.begin();
        const auto after = equal_end ? right_matches.upper_bound(end) : right_matches.end();
        for (const auto& a : left_paths) {
            for (auto endpoints = first; endpoints != after; ++endpoints) {
                for (const auto& b : endpoints->second) {
                    // Containment permits every inner start whose end fits within this outer match.
                    const auto latest_shift = contains ? endpoints->first - end : 0;
                    for (std::uint64_t shift = 0; shift <= latest_shift; ++shift) {
                        append_merged_sva_path(result, left, right, a, b, delay, operation, location, shift);
                    }
                }
            }
        }
    }
    if (result.sequence.terms.empty()) {
        const auto endpoint = contains ? right_matches.rbegin()->first :
            std::max(left_matches.rbegin()->first, right_matches.rbegin()->first);
        result.sequence.terms.push_back(TIRSequenceTerm{delay + endpoint, 1, 1,
            TypedExpression{"literal", "1'b0", 1, false, location, {}}, location});
        result.term_past_delays.push_back(0);
    }
    return result;
}

struct SvaSequenceScope {
    std::map<std::string, frontend::ExpressionSpan> declarations;
    std::set<std::string> active;
    std::size_t expansions = 0;
    const SubprogramScope* subprograms = nullptr;
};

TypedExpression at_earlier_sample(TypedExpression predicate, std::uint64_t delay,
                                 const frontend::SourceLocation& location) {
    if (delay == 0) return predicate;
    return {"first_match_past", std::to_string(delay), 1, false, location, {std::move(predicate)}};
}

TypedExpression join_sva_predicates(std::vector<TypedExpression> values, std::string_view op,
                                   const frontend::SourceLocation& location) {
    while (values.size() > 1) {
        std::vector<TypedExpression> next;
        next.reserve((values.size() + 1) / 2);
        for (std::size_t i = 0; i + 1 < values.size(); i += 2) {
            next.push_back(TypedExpression{"binary", std::string(op), 1, false, location,
                {std::move(values[i]), std::move(values[i + 1])}});
        }
        if (values.size() % 2 != 0) next.push_back(std::move(values.back()));
        values = std::move(next);
    }
    return std::move(values.front());
}

LoweredSvaSequence lower_first_match(LoweredSvaSequence body, std::uint64_t delay,
                                    const frontend::SourceLocation& location) {
    const std::string operation = "first_match";
    const auto alternatives = expand_sequence_operand(body.sequence, operation, location);
    if (delay > 128) {
        throw LoweringError(location, "first_match delay exceeds the finite 128-sample profile",
                            frontend::InputDiagnosticKind::Unsupported);
    }
    const auto nodes = [](const auto& self, const TypedExpression& value) -> std::size_t {
        std::size_t count = 1;
        for (const auto& operand : value.operands) count += self(self, operand);
        return count;
    };
    LoweredSvaSequence result;
    result.maximum_past_delay = body.maximum_past_delay;
    std::optional<TypedExpression> candidate_guard;
    std::size_t guard_nodes = 0;
    for (auto group = alternatives.begin(); group != alternatives.end(); ++group) {
        const auto& [end, paths] = *group;
        const auto following = std::next(group);
        if (candidate_guard) {
            const auto cost = nodes(nodes, *candidate_guard);
            if (cost > (200000 - guard_nodes) / paths.size()) {
                throw LoweringError(location, "first_match exceeds the sampled guard limit of 200000 nodes");
            }
            guard_nodes += cost * paths.size();
        }
        std::vector<TypedExpression> current;
        for (const auto& path : paths) {
            const auto length = path.size() + (candidate_guard ? 1 : 0);
            if (length > kMaximumLoweredSvaTerms - result.sequence.terms.size()) {
                throw LoweringError(location, "first_match exceeds the lowered SVA term limit of 10000");
            }
            std::uint64_t previous = 0;
            std::vector<TypedExpression> constraints;
            for (std::size_t i = 0; i < path.size(); ++i) {
                const auto& sampled = path[i];
                auto term = body.sequence.terms[sampled.index];
                if (following != alternatives.end()) {
                    auto predicate = at_earlier_sample(term.predicate, end - sampled.sample, term.location);
                    constraints.push_back(TypedExpression{"binary", "===", 1, false, term.location,
                        {std::move(predicate), TypedExpression{"literal", "1'b1", 1, false, term.location, {}}}});
                }
                term.delay_from_previous = sampled.sample - previous + (i == 0 ? delay : 0);
                term.repeat_min = 1;
                term.repeat_max = 1;
                result.sequence.terms.push_back(std::move(term));
                result.term_past_delays.push_back(body.term_past_delays[sampled.index]);
                previous = sampled.sample;
            }
            if (!constraints.empty()) current.push_back(join_sva_predicates(std::move(constraints), "&&", location));
            if (candidate_guard) {
                result.sequence.terms.push_back({0, 1, 1, *candidate_guard, location});
                result.term_past_delays.push_back(0);
            }
            result.sequence.path_lengths.push_back(length);
        }
        if (following != alternatives.end()) {
            auto missed = TypedExpression{"unary", "!", 1, false, location,
                {join_sva_predicates(std::move(current), "||", location)}};
            if (candidate_guard) {
                missed = TypedExpression{"binary", "&&", 1, false, location,
                    {std::move(*candidate_guard), std::move(missed)}};
            }
            candidate_guard = at_earlier_sample(std::move(missed), following->first - end, location);
        }
    }
    return result;
}

LoweredSvaSequence lower_sva_sequence(
    frontend::ExpressionSpan span,
    std::uint64_t delay_from_previous,
    const std::vector<frontend::Token>& tokens,
    const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants, bool four_state, SvaSequenceScope* scope);

LoweredSvaSequence lower_sva_term(
    frontend::ExpressionSpan span,
    std::uint64_t delay_from_previous,
    const std::vector<frontend::Token>& tokens,
    const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants, bool four_state, SvaSequenceScope* scope) {
    if (span.first_token >= span.after_last_token) {
        throw LoweringError(span.first_token < tokens.size()
            ? tokens[span.first_token].location
            : frontend::SourceLocation{"<sva>", 1, 1, 0},
            "empty SVA sequence term");
    }
    std::uint64_t repeat_min = 1;
    std::uint64_t repeat_max = 1;
    auto suffix = find_top_level_token(span, tokens, {"[*"});
    if (suffix) {
        const auto suffix_index = *suffix;
        if (tokens[span.after_last_token - 1].text != "]") {
            throw LoweringError(tokens[suffix_index].location,
                "bounded repetition must end the sequence term");
        }
        const auto bounds_begin = suffix_index + 1;
        const auto close = span.after_last_token - 1;
        const auto colon = find_top_level_token(
            frontend::ExpressionSpan{bounds_begin, close}, tokens, {":"});
        const auto lower_span = frontend::ExpressionSpan{bounds_begin,
            colon.value_or(close)};
        repeat_min = parse_sva_constant_bound(lower_span, tokens, constants,
            "repetition lower bound");
        repeat_max = repeat_min;
        if (colon) {
            const frontend::ExpressionSpan upper_span{*colon + 1, close};
            repeat_max = parse_sva_constant_bound(upper_span, tokens, constants,
                "repetition upper bound");
        }
        if (repeat_min == 0 || repeat_max == 0) {
            throw LoweringError(tokens[suffix_index].location,
                "bounded repetition requires positive bounds",
                frontend::InputDiagnosticKind::Unsupported);
        }
        if (repeat_max < repeat_min) {
            throw LoweringError(tokens[suffix_index].location,
                "bounded repetition requires minimum <= maximum");
        }
        span.after_last_token = suffix_index;
    }
    const auto unwrapped = strip_outer_parentheses(span, tokens);
    std::optional<frontend::ExpressionSpan> reference;
    const auto term_length = unwrapped.after_last_token - unwrapped.first_token;
    std::optional<frontend::ExpressionSpan> first_match;
    if (four_state && term_length >= 4 &&
        tokens[unwrapped.first_token].text == "first_match" &&
        tokens[unwrapped.first_token + 1].text == "(") {
        const auto begin = unwrapped.first_token + 2;
        const auto close = find_top_level_token({begin, unwrapped.after_last_token}, tokens, {")"});
        if (close && *close + 1 == unwrapped.after_last_token) {
            first_match = frontend::ExpressionSpan{begin, *close};
        }
    }
    if (scope && (term_length == 1 || term_length == 3)) {
        const auto& name = tokens[unwrapped.first_token];
        const bool call = term_length == 3 && tokens[unwrapped.first_token + 1].text == "(" &&
            tokens[unwrapped.first_token + 2].text == ")";
        if (name.kind == frontend::TokenKind::Identifier && (term_length == 1 || call)) {
            const auto declaration = scope->declarations.find(name.text);
            if (declaration != scope->declarations.end()) {
                reference = declaration->second;
            } else if (call && four_state &&
                (!scope->subprograms || !scope->subprograms->functions.count(name.text))) {
                throw LoweringError(name.location, "unresolved named sequence '" + name.text + "'");
            }
        }
    }
    if (first_match || reference || find_top_level_token(unwrapped, tokens, {"##", "[*"}) ||
        (four_state && find_top_level_token(unwrapped, tokens, {"or", "and", "intersect", "within", "throughout"}))) {
        const auto& name = tokens[unwrapped.first_token];
        if (reference && (scope->active.size() >= 128 || !scope->active.insert(name.text).second)) {
            throw LoweringError(name.location, "recursive or excessively nested named sequence '" + name.text + "'");
        }
        if (reference && ++scope->expansions > kMaximumLoweredSvaTerms) {
            throw LoweringError(name.location, "named sequences exceed the expansion limit of 10000");
        }
        auto repeated = first_match
            ? lower_first_match(lower_sva_sequence(*first_match, 0, tokens, signals, constants, four_state, scope),
                                delay_from_previous, name.location)
            : lower_sva_sequence(reference.value_or(unwrapped), delay_from_previous, tokens,
                                 signals, constants, four_state, scope);
        if (reference) scope->active.erase(name.text);
        if (repeat_max == 1) return repeated;
        const auto term_count = repeated.sequence.terms.size();
        if (repeat_max > kMaximumLoweredSvaTerms / term_count) {
            throw LoweringError(tokens[*suffix].location,
                "compound repetition exceeds the lowered SVA term limit of 10000");
        }
        if (repeat_min != repeat_max || !repeated.sequence.path_lengths.empty()) {
            const auto& location = tokens[*suffix].location;
            auto continuation = repeated;
            std::size_t first = 0;
            for (const auto length : lowered_path_lengths(continuation.sequence)) {
                continuation.sequence.terms[first].delay_from_previous = 1;
                first += length;
            }
            LoweredSvaSequence choices;
            choices.maximum_past_delay = repeated.maximum_past_delay;
            for (std::uint64_t count = 1; count <= repeat_max; ++count) {
                if (count >= repeat_min) {
                    std::size_t offset = 0;
                    for (const auto length : lowered_path_lengths(repeated.sequence)) {
                        append_lowered_path(choices, repeated, offset, length, location);
                        choices.sequence.path_lengths.push_back(length);
                        offset += length;
                    }
                }
                if (count < repeat_max) concatenate_lowered(repeated, continuation, location);
            }
            if (choices.sequence.path_lengths.size() == 1) choices.sequence.path_lengths.clear();
            return choices;
        }
        const auto count = static_cast<std::size_t>(repeat_max) * term_count;
        repeated.sequence.terms.reserve(count);
        repeated.term_past_delays.reserve(count);
        for (std::size_t offset = term_count; offset < count; offset += term_count) {
            for (std::size_t index = 0; index < term_count; ++index) {
                auto term = repeated.sequence.terms[index];
                if (index == 0) term.delay_from_previous = 1;
                repeated.sequence.terms.push_back(std::move(term));
                repeated.term_past_delays.push_back(repeated.term_past_delays[index]);
            }
        }
        // The enclosing sequence recalculates history warm-up from the full
        // list of terms and their earliest sample offsets.
        return repeated;
    }
    auto predicate = ExpressionParser(tokens, unwrapped, signals, constants, 1, four_state,
                                      scope ? scope->subprograms : nullptr).parse();
    if (predicate.width != 1) {
        throw LoweringError(predicate.location,
            "SVA sequence terms must be one-bit predicates in this T016 slice");
    }
    const auto history_depth = [&](const auto& self,
                                   const TypedExpression& expression)
        -> std::uint64_t {
        if (expression.kind == "past") {
            std::uint64_t delay = 0;
            const auto parsed = std::from_chars(expression.value.data(),
                expression.value.data() + expression.value.size(), delay);
            if (parsed.ec != std::errc{} ||
                parsed.ptr != expression.value.data() + expression.value.size() ||
                expression.operands.size() != 1) {
                throw LoweringError(expression.location,
                    "malformed lowered $past expression");
            }
            const auto nested = self(self, expression.operands.front());
            if (nested > std::numeric_limits<std::uint64_t>::max() - delay) {
                throw LoweringError(expression.location,
                    "nested $past history depth overflows the supported range");
            }
            return delay + nested;
        }
        std::uint64_t maximum = 0;
        for (const auto& operand : expression.operands) {
            maximum = std::max(maximum, self(self, operand));
        }
        return maximum;
    };
    LoweredSvaSequence result;
    result.maximum_past_delay = history_depth(history_depth, predicate);
    result.sequence.terms.push_back(TIRSequenceTerm{delay_from_previous,
        repeat_min, repeat_max, std::move(predicate),
        tokens[unwrapped.first_token].location});
    result.term_past_delays.push_back(result.maximum_past_delay);
    result.required_history_warmup =
        result.maximum_past_delay > delay_from_previous
            ? result.maximum_past_delay - delay_from_previous : 0;
    return result;
}

LoweredSvaSequence lower_sva_sequence(
    frontend::ExpressionSpan span,
    std::uint64_t delay_from_previous,
    const std::vector<frontend::Token>& tokens,
    const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants, bool four_state, SvaSequenceScope* scope) {
    span = strip_outer_parentheses(span, tokens);
    if (span.first_token >= span.after_last_token) {
        throw LoweringError(span.first_token < tokens.size()
            ? tokens[span.first_token].location
            : frontend::SourceLocation{"<sva>", 1, 1, 0},
            "empty SVA sequence");
    }
    if (find_top_level_token(span, tokens, {"|->", "|=>"})) {
        throw LoweringError(tokens[span.first_token].location,
            "nested SVA implication is outside the sequence grammar");
    }
    LoweredSvaSequence result;
    auto alternative = four_state ? find_top_level_token(span, tokens, {"or"}) : std::nullopt;
    if (alternative) {
        // Every operand starts at the same sample. Preserve its match endpoints
        // for implication, concatenation, and subsequent repetition.
        auto begin = span.first_token;
        while (true) {
            const auto end = alternative.value_or(span.after_last_token);
            const auto branch = lower_sva_sequence({begin, end}, delay_from_previous,
                                                   tokens, signals, constants, four_state, scope);
            append_lowered_path(result, branch, 0, branch.sequence.terms.size(),
                                tokens[begin].location);
            for (const auto length : lowered_path_lengths(branch.sequence)) {
                result.sequence.path_lengths.push_back(length);
            }
            result.maximum_past_delay = std::max(result.maximum_past_delay,
                                                 branch.maximum_past_delay);
            result.required_history_warmup = std::max(result.required_history_warmup,
                                                      branch.required_history_warmup);
            if (!alternative) break;
            begin = *alternative + 1;
            alternative = find_top_level_token({begin, span.after_last_token}, tokens, {"or"});
        }
        return result;
    }
    std::optional<std::size_t> combination;
    const char* op = nullptr;
    if (four_state) {
        // Check the lowest-precedence pairing operator first.
        for (const auto* candidate : {"and", "intersect", "within"}) {
            combination = find_top_level_token(span, tokens, {candidate});
            if (combination) {
                op = candidate;
                break;
            }
        }
    }
    if (combination) {
        const auto& spelling = tokens[*combination].text;
        const std::string operation = spelling == "and" ? "conjunction" :
            spelling == "intersect" ? "intersection" : "within";
        auto combined = lower_sva_sequence({span.first_token, *combination}, 0,
                                             tokens, signals, constants, four_state, scope);
        while (combination) {
            const auto separator = *combination;
            const auto begin = separator + 1;
            combination = find_top_level_token({begin, span.after_last_token}, tokens, {op});
            const auto right = lower_sva_sequence({begin, combination.value_or(span.after_last_token)}, 0,
                                                   tokens, signals, constants, four_state, scope);
            combined = combine_sva_matches(combined, right, combination ? 0 : delay_from_previous,
                                           operation, tokens[separator].location);
        }
        return combined;
    }
    const auto throughout = four_state ? find_top_level_token(span, tokens, {"throughout"}) : std::nullopt;
    if (throughout) {
        const auto& location = tokens[*throughout].location;
        const auto condition = strip_outer_parentheses({span.first_token, *throughout}, tokens);
        if (find_top_level_token(condition, tokens, {"##", "[*", "or", "and", "intersect", "within", "throughout"})) {
            throw LoweringError(location, "throughout requires a scalar expression as its left operand",
                                frontend::InputDiagnosticKind::Unsupported);
        }
        if (delay_from_previous > 128) {
            throw LoweringError(location, "throughout delay exceeds the finite 128-sample profile",
                                frontend::InputDiagnosticKind::Unsupported);
        }
        SvaSequenceScope guard_scope;
        guard_scope.subprograms = scope ? scope->subprograms : nullptr;
        const auto guard = lower_sva_term(condition, 0, tokens, signals, constants, four_state, &guard_scope);
        const auto body = lower_sva_sequence({*throughout + 1, span.after_last_token}, 0,
                                              tokens, signals, constants, four_state, scope);
        result.maximum_past_delay = std::max(guard.maximum_past_delay, body.maximum_past_delay);
        const std::string operation = "throughout";
        for (const auto& [end, paths] : expand_sequence_operand(body.sequence, operation, location)) {
            // The condition must also hold in delay gaps with no body predicate.
            std::vector<SvaMatchTerm> guard_samples;
            guard_samples.reserve(end + 1);
            for (std::uint64_t sample = 0; sample <= end; ++sample) {
                guard_samples.push_back({0, sample});
            }
            for (const auto& path : paths) {
                append_merged_sva_path(result, guard, body, guard_samples, path,
                                       delay_from_previous, operation, location);
            }
        }
        return result;
    }
    std::size_t term_begin = span.first_token;
    std::uint64_t next_delay = delay_from_previous;
    while (term_begin < span.after_last_token) {
        const frontend::ExpressionSpan remaining{term_begin, span.after_last_token};
        const auto delay_token = find_top_level_token(remaining, tokens, {"##"});
        const auto term_end = delay_token.value_or(span.after_last_token);
        const auto& location = tokens[term_begin].location;
        if (term_begin == span.first_token && term_begin == term_end) {
            // A leading delay is relative to the sequence start sample.
            result.sequence.terms.push_back({next_delay, 1, 1,
                {"literal", "1'b1", 1, false, location, {}}, location});
            result.term_past_delays.push_back(0);
        } else {
            auto term = lower_sva_term(frontend::ExpressionSpan{term_begin, term_end},
                next_delay, tokens, signals, constants, four_state, scope);
            concatenate_lowered(result, std::move(term), location);
        }
        if (!delay_token) break;
        const auto delay_index = *delay_token;
        if (delay_index + 1 >= span.after_last_token) {
            throw LoweringError(tokens[delay_index].location,
                "sequence delay is missing its following term");
        }
        if (tokens[delay_index + 1].text == "[") {
            const auto bounds_begin = delay_index + 2;
            std::size_t close = bounds_begin;
            int bracket_depth = 1;
            for (; close < span.after_last_token; ++close) {
                if (tokens[close].text == "[") ++bracket_depth;
                else if (tokens[close].text == "]" && --bracket_depth == 0) break;
            }
            if (close >= span.after_last_token) {
                throw LoweringError(tokens[delay_index].location,
                    "sequence delay range is missing its closing ']'");
            }
            const frontend::ExpressionSpan bounds{bounds_begin, close};
            const auto colon = find_top_level_token(bounds, tokens, {":"});
            if (!colon) {
                throw LoweringError(tokens[delay_index].location,
                    "sequence delay range must use finite [minimum:maximum] bounds");
            }
            const auto minimum = parse_sva_constant_bound(
                frontend::ExpressionSpan{bounds_begin, *colon}, tokens,
                constants, "sequence delay lower bound");
            const auto maximum = parse_sva_constant_bound(
                frontend::ExpressionSpan{*colon + 1, close}, tokens,
                constants, "sequence delay upper bound");
            if (maximum < minimum) {
                throw LoweringError(tokens[delay_index].location,
                    "sequence delay range requires minimum <= maximum");
            }
            if (maximum == minimum) {
                next_delay = minimum;
            } else {
                const auto range_width = maximum - minimum;
                if (range_width == std::numeric_limits<std::uint64_t>::max()) {
                    throw LoweringError(tokens[delay_index].location,
                        "sequence delay range is too wide for the supported representation");
                }
                // A true predicate repeated over the allowed gap samples turns
                // ##[m:n] into one linear path with existential endpoints:
                // the following term has zero additional delay and may match
                // at any sample from m through n after the previous endpoint.
                LoweredSvaSequence gap;
                gap.sequence.terms.push_back(TIRSequenceTerm{
                    minimum, 1, range_width + 1,
                    TypedExpression{"literal", "1'b1", 1, false,
                        tokens[delay_index].location, {}},
                    tokens[delay_index].location});
                gap.term_past_delays.push_back(0);
                concatenate_lowered(result, std::move(gap), tokens[delay_index].location);
                next_delay = 0;
            }
            term_begin = close + 1;
        } else {
            frontend::ExpressionSpan delay_span{delay_index + 1, delay_index + 2};
            if (tokens[delay_span.first_token].text == "(") {
                ++delay_span.first_token;
                const auto close = find_top_level_token(
                    {delay_span.first_token, span.after_last_token}, tokens, {")"});
                if (!close) {
                    throw LoweringError(tokens[delay_index].location,
                        "parenthesized sequence delay is missing its closing ')'");
                }
                delay_span.after_last_token = *close;
                term_begin = *close + 1;
            } else {
                term_begin = delay_span.after_last_token;
            }
            next_delay = parse_sva_constant_bound(delay_span, tokens, constants, "sequence delay");
        }
    }
    if (result.sequence.terms.empty()) {
        throw LoweringError(tokens[span.first_token].location,
            "SVA sequence contains no terms");
    }
    if (result.term_past_delays.size() != result.sequence.terms.size()) {
        throw LoweringError(tokens[span.first_token].location,
            "SVA history analysis lost sequence-term alignment");
    }
    const auto path_lengths = lowered_path_lengths(result.sequence);
    std::size_t path_index = 0;
    std::size_t path_end = path_lengths.front();
    result.required_history_warmup = 0;
    std::uint64_t earliest_sample = 0;
    for (std::size_t index = 0; index < result.sequence.terms.size(); ++index) {
        if (index == path_end) {
            earliest_sample = 0;
            path_end += path_lengths[++path_index];
        }
        const auto& term = result.sequence.terms[index];
        if (term.delay_from_previous >
            std::numeric_limits<std::uint64_t>::max() - earliest_sample) {
            throw LoweringError(term.location,
                "SVA sequence sample offset overflows during history analysis");
        }
        earliest_sample += term.delay_from_previous;
        if (result.term_past_delays[index] > earliest_sample) {
            result.required_history_warmup = std::max(
                result.required_history_warmup,
                result.term_past_delays[index] - earliest_sample);
        }
        const auto repeat_offset = term.repeat_min - 1;
        if (repeat_offset >
            std::numeric_limits<std::uint64_t>::max() - earliest_sample) {
            throw LoweringError(term.location,
                "SVA repeated sample offset overflows during history analysis");
        }
        earliest_sample += repeat_offset;
    }
    return result;
}

void append_named_property(TIRModule& module, TIRProperty property) {
    if (is_eventual_response(property) && property.kind != "assert") {
        throw LoweringError(property.location, "s_eventually is supported only for assertions",
                            frontend::InputDiagnosticKind::Unsupported);
    }
    const auto duplicate = std::find_if(module.properties.begin(), module.properties.end(),
        [&](const TIRProperty& existing) {
            // An unlabeled reference can be used both to constrain the model
            // and to check it. Only a competing lookup is ambiguous.
            return existing.name == property.name &&
                (existing.kind == "assume") == (property.kind == "assume");
        });
    if (duplicate != module.properties.end()) {
        throw LoweringError(property.location,
            "duplicate property check name '" + property.name + "'");
    }
    module.properties.push_back(std::move(property));
}

struct LoweredSvaProperty {
    std::string implication = "sequence";
    LoweredSvaSequence antecedent;
    std::optional<LoweredSvaSequence> consequent;
};

LoweredSvaProperty lower_sva_property(
    frontend::ExpressionSpan span,
    const std::vector<frontend::Token>& tokens,
    const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants, bool four_state = false,
    SvaSequenceScope* scope = nullptr) {
    span = strip_outer_parentheses(span, tokens);
    const auto implication = find_top_level_token(span, tokens, {"|->", "|=>"});
    LoweredSvaProperty result;
    if (!implication) {
        result.antecedent = lower_sva_sequence(span, 0, tokens, signals, constants, four_state, scope);
        return result;
    }
    const auto op = tokens[*implication].text;
    result.implication = op == "|->" ? "overlapped" : "nonoverlapped";
    result.antecedent = lower_sva_sequence(
        frontend::ExpressionSpan{span.first_token, *implication}, 0,
        tokens, signals, constants, four_state, scope);
    auto consequent_start = *implication + 1;
    const bool eventual = tokens[consequent_start].text == "s_eventually";
    if (eventual) ++consequent_start;
    result.consequent = lower_sva_sequence(
        frontend::ExpressionSpan{consequent_start, span.after_last_token}, 0,
        tokens, signals, constants, four_state, scope);
    if (eventual) {
        const auto scalar = [](const LoweredSvaSequence& sequence) {
            const auto& terms = sequence.sequence.terms;
            return sequence.maximum_past_delay == 0 && terms.size() == 1 &&
                terms.front().delay_from_previous == 0 &&
                terms.front().repeat_min == 1 && terms.front().repeat_max == 1;
        };
        if (!scalar(result.antecedent) || !scalar(*result.consequent)) {
            throw LoweringError(tokens[*implication].location,
                "s_eventually requires one same-sample Boolean expression on each side",
                frontend::InputDiagnosticKind::Unsupported);
        }
        result.implication += "-eventual";
    }
    return result;
}

void build_sva_sequence_automaton(TIRSequence& sequence) {
    if (sequence.terms.empty()) {
        throw LoweringError(frontend::SourceLocation{"<sva-automaton>", 1, 1, 0},
            "cannot build a sequence automaton without sequence terms");
    }
    if (sequence.terms.size() >=
        static_cast<std::size_t>(std::numeric_limits<std::uint64_t>::max())) {
        throw LoweringError(sequence.terms.front().location,
            "SVA sequence has too many terms for automaton state identifiers");
    }
    sequence.automaton.start_state = 0;
    const auto lengths = lowered_path_lengths(sequence);
    sequence.automaton.accepting_state = sequence.terms.size() - lengths.size() + 1;
    sequence.automaton.state_count = sequence.automaton.accepting_state + 1;
    sequence.automaton.transitions.clear();
    sequence.automaton.transitions.reserve(sequence.terms.size());
    std::size_t index = 0;
    std::uint64_t next_internal = 1;
    for (const auto length : lengths) {
        std::uint64_t from = 0;
        for (std::size_t edge = 0; edge < length; ++edge) {
            const auto& term = sequence.terms[index++];
            if (term.repeat_min == 0 || term.repeat_max < term.repeat_min) {
                throw LoweringError(term.location,
                    "SVA automaton requires positive ordered repetition bounds");
            }
            const auto to = edge + 1 == length ? sequence.automaton.accepting_state : next_internal++;
            sequence.automaton.transitions.push_back(TIRSequenceTransition{
                from, to, term.delay_from_previous, term.repeat_min, term.repeat_max,
                term.predicate, term.location});
            from = to;
        }
    }
}

class HistoryStateLowerer {
public:
    explicit HistoryStateLowerer(TIRModule& module) : module_(module) {
        for (const auto& signal : module_.signals) used_names_.insert(signal.name);
        for (const auto& parameter : module_.parameters) {
            used_names_.insert(parameter.name);
        }
    }

    TypedExpression lower_past_nodes(const TypedExpression& expression, bool falling_edge = false) {
        if (expression.kind == "past" || expression.kind == "first_match_past") {
            if (expression.operands.size() != 1) {
                throw LoweringError(expression.location,
                    "$past expression must have exactly one lowered value operand");
            }
            const auto& operand = expression.operands.front();
            const bool four_state = module_.semantic_profile == frontend::kFourStateProfile;
            const auto* root = &operand;
            while (root->kind == "select" && root->operands.size() == 2) {
                root = &root->operands.front();
            }
            if (four_state && expression.kind == "past" && root->kind != "signal") {
                throw LoweringError(expression.location,
                    "four-state sampled history requires a packed logic signal or constant select",
                    frontend::InputDiagnosticKind::Unsupported);
            }
            auto sampled_value = lower_past_nodes(operand, falling_edge);
            const auto maximum_delay = four_state ? 128U : maximum_history_delay_;
            std::uint64_t delay = 0;
            const auto parsed = std::from_chars(expression.value.data(),
                expression.value.data() + expression.value.size(), delay);
            if (parsed.ec != std::errc{} ||
                parsed.ptr != expression.value.data() + expression.value.size() ||
                delay == 0 || delay > maximum_delay) {
                throw LoweringError(expression.location,
                    "$past delay is outside the current T016 history-state limit");
            }
            return history_reference(sampled_value, delay, expression.location, falling_edge);
        }
        auto result = expression;
        for (auto& operand : result.operands) {
            operand = lower_past_nodes(operand, falling_edge);
        }
        return result;
    }

    void finalize() {
        std::uint64_t maximum_guard_delay = 0;
        for (const auto& guard : module_.history_guards) {
            if (guard.valid_signal.empty()) {
                maximum_guard_delay = std::max(maximum_guard_delay,
                                               guard.delay);
            }
        }
        if (maximum_guard_delay > maximum_history_delay_) {
            throw LoweringError(module_.properties.front().location,
                "history-valid delay is outside the current T016 history-state limit");
        }
        if (maximum_guard_delay > 0) {
            const auto first_pending = std::find_if(module_.history_guards.begin(),
                module_.history_guards.end(), [](const TIRHistoryGuard& guard) {
                    return guard.valid_signal.empty();
                });
            if (first_pending != module_.history_guards.end()) {
                frontend::SourceLocation source =
                    module_.properties.empty()
                    ? frontend::SourceLocation{"<history-state>", 1, 1, 0}
                    : module_.properties.front().location;
                std::vector<std::string> valid_states;
                valid_states.reserve(static_cast<std::size_t>(maximum_guard_delay));
                for (std::uint64_t stage = 0; stage < maximum_guard_delay; ++stage) {
                    const auto name = unique_name("__q3a_history_valid_stage_" +
                        std::to_string(stage));
                    valid_states.push_back(name);
                    module_.signals.push_back(TIRSignal{name, 1, false,
                        "history_valid", source});
                    auto next_value = stage == 0
                        ? TypedExpression{"literal", "1'b1", 1, false, source, {}}
                        : TypedExpression{"signal", valid_states[
                            static_cast<std::size_t>(stage - 1)], 1, false, source, {}};
                    module_.next_state_equations.push_back(TIREquation{name, 1,
                        std::move(next_value), source});
                }
                for (auto& guard : module_.history_guards) {
                    if (!guard.valid_signal.empty()) continue;
                    if (guard.delay == 0 || guard.delay > valid_states.size()) {
                        throw LoweringError(source,
                            "history guard delay does not have a validity-state stage");
                    }
                    guard.state_chain.assign(valid_states.begin(),
                        valid_states.begin() + static_cast<std::ptrdiff_t>(guard.delay));
                    guard.valid_signal = guard.state_chain.back();
                }
            }
        }
        const auto attach_guard = [&](TIRProperty& property,
                                      std::uint64_t delay,
                                      std::string& signal) {
            if (delay == 0 || !signal.empty()) return;
            const auto guard = std::find_if(module_.history_guards.begin(),
                module_.history_guards.end(), [&](const TIRHistoryGuard& item) {
                    return item.clock == property.clock && item.delay == delay;
                });
            if (guard == module_.history_guards.end() ||
                guard->valid_signal.empty()) {
                throw LoweringError(property.location,
                    "property history-valid state was not generated");
            }
            signal = guard->valid_signal;
        };
        for (auto& property : module_.properties) {
            attach_guard(property, property.history_guard_delay,
                         property.history_guard_signal);
            attach_guard(property, property.antecedent_history_guard_delay,
                         property.antecedent_history_guard_signal);
            attach_guard(property, property.consequent_history_guard_delay,
                         property.consequent_history_guard_signal);
        }
    }

private:
    struct HistoryChain {
        TypedExpression sampled_value;
        frontend::SourceLocation location;
        std::vector<std::string> stages;
    };

    std::string unique_name(const std::string& base) {
        std::string name = base;
        std::size_t suffix = 0;
        while (!used_names_.insert(name).second) {
            ++suffix;
            name = base + "_" + std::to_string(suffix);
        }
        return name;
    }

    TypedExpression history_reference(const TypedExpression& sampled_value,
                                      std::uint64_t delay,
                                      const frontend::SourceLocation& location, bool falling_edge) {
        const auto key = std::make_pair(falling_edge, expression_semantic_key(sampled_value));
        auto chain = history_chains_.find(key);
        if (chain == history_chains_.end()) {
            const auto chain_number = next_chain_number_++;
            chain = history_chains_.emplace(key, HistoryChain{
                sampled_value, location, {}}).first;
            chain_numbers_.emplace(key, chain_number);
        }
        auto& history = chain->second;
        const auto chain_number = chain_numbers_.at(key);
        while (history.stages.size() < delay) {
            const auto stage = history.stages.size();
            const auto name = unique_name("__q3a_history_data_" +
                std::to_string(chain_number) + "_stage_" +
                std::to_string(stage));
            history.stages.push_back(name);
            module_.signals.push_back(TIRSignal{name,
                history.sampled_value.width, history.sampled_value.is_signed,
                "history_data", history.location});
            auto next_value = stage == 0
                ? history.sampled_value
                : TypedExpression{"signal", history.stages[stage - 1],
                    history.sampled_value.width,
                    history.sampled_value.is_signed, history.location, {}};
            module_.next_state_equations.push_back(TIREquation{name,
                history.sampled_value.width, std::move(next_value),
                history.location, falling_edge});
        }
        return TypedExpression{"history_ref",
            history.stages[static_cast<std::size_t>(delay - 1)],
            sampled_value.width, sampled_value.is_signed, location, {}};
    }

    static constexpr std::uint64_t maximum_history_delay_ = 65536;
    TIRModule& module_;
    std::set<std::string> used_names_;
    std::map<std::pair<bool, std::string>, HistoryChain> history_chains_;
    std::map<std::pair<bool, std::string>, std::size_t> chain_numbers_;
    std::size_t next_chain_number_ = 0;
};

bool same_location(const frontend::SourceLocation& left,
                   const frontend::SourceLocation& right) {
    return left.file == right.file && left.byte_offset == right.byte_offset &&
        left.line == right.line && left.column == right.column;
}

bool supported_generate_tree(
    const std::vector<frontend::GenerateSyntax>& nodes) {
    for (const auto& node : nodes) {
        if (node.kind == frontend::GenerateKind::Instance) {
            if (!node.instance) return false;
            continue;
        }
        if (node.kind == frontend::GenerateKind::Other &&
            (node.assignment || node.process || node.function || node.property_check ||
             node.startup_assertion || node.elaboration_fatal || !node.declarations.empty() ||
             !node.constants.empty())) {
            continue;
        }
        if (node.kind != frontend::GenerateKind::Block &&
            node.kind != frontend::GenerateKind::Conditional &&
            node.kind != frontend::GenerateKind::Case &&
            node.kind != frontend::GenerateKind::Loop) {
            return false;
        }
        if (!supported_generate_tree(node.body) ||
            !supported_generate_tree(node.else_body)) {
            return false;
        }
    }
    return true;
}

const frontend::GenerateSyntax* find_unsupported_generate_node(
    const std::vector<frontend::GenerateSyntax>& nodes) {
    for (const auto& node : nodes) {
        if ((node.kind == frontend::GenerateKind::Instance && !node.instance) ||
            (node.kind == frontend::GenerateKind::Other && !node.assignment && !node.process && !node.function &&
             !node.property_check && !node.startup_assertion && !node.elaboration_fatal &&
             node.declarations.empty() && node.constants.empty()) ||
            (node.kind != frontend::GenerateKind::Instance &&
             node.kind != frontend::GenerateKind::Other &&
             node.kind != frontend::GenerateKind::Block &&
             node.kind != frontend::GenerateKind::Conditional &&
             node.kind != frontend::GenerateKind::Case &&
             node.kind != frontend::GenerateKind::Loop)) {
            return &node;
        }
        if (const auto* found = find_unsupported_generate_node(node.body)) {
            return found;
        }
        if (const auto* found = find_unsupported_generate_node(node.else_body)) {
            return found;
        }
    }
    return nullptr;
}
const frontend::InstanceSyntax* find_generated_instance(
    const std::vector<frontend::GenerateSyntax>& nodes,
    const frontend::SourceLocation& location) {
    for (const auto& node : nodes) {
        if (node.kind == frontend::GenerateKind::Instance && node.instance &&
            same_location(node.instance->location, location)) {
            return &*node.instance;
        }
        if (const auto* found = find_generated_instance(node.body, location)) {
            return found;
        }
        if (const auto* found = find_generated_instance(node.else_body, location)) {
            return found;
        }
    }
    return nullptr;
}

void index_generate_function_syntax(const std::vector<frontend::GenerateSyntax>& nodes,
    std::map<std::size_t, const frontend::FunctionSyntax*>& functions) {
    for (const auto& node : nodes) {
        if (node.function) functions.emplace(node.first_token, &*node.function);
        index_generate_function_syntax(node.body, functions);
        index_generate_function_syntax(node.else_body, functions);
    }
}

void index_generate_property_syntax(const std::vector<frontend::GenerateSyntax>& nodes,
    std::map<std::size_t, const frontend::PropertyCheckSyntax*>& properties) {
    for (const auto& node : nodes) {
        if (node.property_check) properties.emplace(node.first_token, &*node.property_check);
        index_generate_property_syntax(node.body, properties);
        index_generate_property_syntax(node.else_body, properties);
    }
}

void index_startup_assertion_syntax(const std::vector<frontend::GenerateSyntax>& nodes,
        std::map<std::size_t, const frontend::GenerateSyntax*>& checks) {
    for (const auto& node : nodes) {
        if (node.startup_assertion) checks.emplace(node.first_token, &node);
        index_startup_assertion_syntax(node.body, checks);
        index_startup_assertion_syntax(node.else_body, checks);
    }
}

const frontend::ContinuousAssignmentSyntax* find_generated_assignment(
    const std::vector<frontend::GenerateSyntax>& nodes,
    std::size_t statement_token) {
    for (const auto& node : nodes) {
        if (node.kind == frontend::GenerateKind::Other && node.assignment &&
            node.first_token == statement_token) {
            return &*node.assignment;
        }
        if (const auto* found = find_generated_assignment(node.body, statement_token)) {
            return found;
        }
        if (const auto* found = find_generated_assignment(node.else_body, statement_token)) {
            return found;
        }
    }
    return nullptr;
}
const frontend::InstanceSyntax* find_source_instance(
    const frontend::ParsedModule& module,
    const frontend::SourceLocation& location) {
    for (const auto& instance : module.instances) {
        if (same_location(instance.location, location)) return &instance;
    }
    return find_generated_instance(module.generate_items, location);
}

} // namespace

LoweringError::LoweringError(frontend::SourceLocation location,
                             const std::string& message, frontend::InputDiagnosticKind kind)
    : std::runtime_error(location.file + ":" + std::to_string(location.line) +
                         ":" + std::to_string(location.column) + ": " + message),
      location_(std::move(location)), kind_(kind) {}

struct HierarchyReference {
    TIRSignal signal;
    TypedExpression expression;
};

using HierarchyReferences = std::map<std::string, HierarchyReference>;

static void add_hierarchy_port(HierarchyReferences& references, const std::string& instance,
                               const elaboration::TypedSignal& formal, TypedExpression expression) {
    const auto name = instance + "." + formal.name;
    expression.is_signed = formal.is_signed;
    references.emplace(name, HierarchyReference{
        TIRSignal{name, formal.width, formal.is_signed, "hierarchical_port", formal.location,
                  formal.packed_left_index, formal.packed_right_index, formal.packed_members,
                  formal.packed_dimensions, formal.unpacked_array, formal.enum_type},
        std::move(expression)});
}

static void record_four_state_edge(TIRModule& model, bool falling) {
    if (model.semantic_profile != frontend::kFourStateProfile) return;
    if (falling) model.four_state_falling_edge = true;
    else model.four_state_rising_edge_used = true;
}

static std::string resolve_property_root(const std::string& name, const std::string& top,
    const frontend::SourceLocation& location) {
    if (name.compare(0, 6, "$root.") != 0) return name;
    const auto prefix = "$root." + top + ".";
    if (name.compare(0, prefix.size(), prefix) != 0)
        throw LoweringError(location, "property reference '" + name + "' is outside the selected top");
    return name.substr(prefix.size());
}

static std::string resolve_standalone_clock(const std::string& name, const std::string& top,
    const frontend::SourceLocation& location, const HierarchyReferences& references) {
    auto clock = resolve_property_root(name, top, location);
    const auto alias = references.find(clock);
    if (alias != references.end() && alias->second.expression.kind == "signal")
        return alias->second.expression.value;
    return clock;
}

static void lower_top_checks(
    TIRModule& result, const frontend::ParsedModule& selected, const frontend::SyntaxUnit& selected_unit,
    const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants,
    const std::vector<frontend::SyntaxUnit>& source_units,
    const HierarchyReferences* references, bool dynamic_packed_reads = false,
    PackedReadEncoding packed_reads = PackedReadEncoding::Legacy,
    const SubprogramScope* generated_scope = nullptr, std::string_view standalone_clock = {}) {
    HistoryStateLowerer history_state_lowerer(result);
    for (auto& property : result.properties) {
        for (auto& term : property.antecedent.terms) {
            term.predicate = history_state_lowerer.lower_past_nodes(
                term.predicate, property.falling_edge);
        }
        if (property.consequent) {
            for (auto& term : property.consequent->terms) {
                term.predicate = history_state_lowerer.lower_past_nodes(
                    term.predicate, property.falling_edge);
            }
        }
        build_sva_sequence_automaton(property.antecedent);
        if (property.consequent) {
            build_sva_sequence_automaton(*property.consequent);
        }
    }
    const auto resolve_root = [&](const std::string& name, const frontend::SourceLocation& location) {
        return resolve_property_root(name, selected.name, location);
    };
    std::map<std::string, TIRSignal> standalone_signals;
    if (references) {
        standalone_signals = signals;
        for (const auto& [name, reference] : *references) standalone_signals.emplace(name, reference.signal);
    }
    const auto resolve_port_references = [&](const auto& self, TypedExpression& expression) -> void {
        if (expression.kind == "signal") {
            const auto found = references->find(expression.value);
            if (found != references->end()) {
                const auto location = expression.location;
                expression = found->second.expression;
                expression.location = location;
                return;
            }
        }
        for (auto& operand : expression.operands) self(self, operand);
    };
    const auto qualify_generated = [&](const auto& self, TypedExpression& expression) -> void {
        if (expression.kind == "signal") expression.value = signals.at(expression.value).name;
        for (auto& operand : expression.operands) self(self, operand);
    };
    const auto lower_checks = [&](const auto& declarations, const auto& checks,
                                  const frontend::SyntaxUnit& unit, bool standalone) {
        const bool four_state = result.semantic_profile == frontend::kFourStateProfile;
        const bool reusable = four_state && !standalone;
        std::map<std::string, const frontend::PropertyDeclarationSyntax*> property_declarations;
        for (const auto& declaration : declarations) {
            if (reusable && (signals.count(declaration.name) || constants.count(declaration.name))) {
                throw LoweringError(declaration.location,
                    "conflicting named property declaration '" + declaration.name + "'");
            }
            if (!property_declarations.emplace(declaration.name, &declaration).second) {
                throw LoweringError(declaration.location,
                    "duplicate property declaration '" + declaration.name + "'");
            }
        }
        const SubprogramScope property_subprograms{selected.functions, selected.tasks, constants, {},
            dynamic_packed_reads, dynamic_packed_reads ? &signals : nullptr, packed_reads};
        SvaSequenceScope sequence_scope;
        sequence_scope.subprograms = generated_scope ? generated_scope : &property_subprograms;
        if (reusable) {
            for (const auto& declaration : selected.sequence_declarations) {
                if (signals.count(declaration.name) || constants.count(declaration.name) ||
                    property_declarations.count(declaration.name) ||
                    !sequence_scope.declarations.emplace(declaration.name, declaration.body).second) {
                    throw LoweringError(declaration.location,
                        "conflicting named sequence declaration '" + declaration.name + "'");
                }
            }
        }
        for (std::size_t index = 0; index < checks.size(); ++index) {
            const auto& check = checks[index];
            std::string property_name = "property_check_" + std::to_string(index + 1);
            std::string clock;
            frontend::ExpressionSpan sequence_span;
            auto disable_span = check.disable_iff;
            auto falling = check.falling_edge;
            if (check.sequence) {
                if (standalone && !check.label) {
                    throw LoweringError(check.location, "standalone inline property checks require a label");
                }
                sequence_span = *check.sequence;
                if (!check.clock) {
                    throw LoweringError(check.location,
                        "inline property check has no bound clock");
                }
                clock = *check.clock;
            } else if (check.property_reference) {
                property_name = *check.property_reference;
                const auto declaration = property_declarations.find(property_name);
                if (declaration == property_declarations.end()) {
                    throw LoweringError(check.location,
                        "unresolved property reference '" + property_name + "'");
                }
                sequence_span = declaration->second->sequence;
                clock = declaration->second->clock;
                disable_span = declaration->second->disable_iff;
                falling = declaration->second->falling_edge;
            } else {
                throw LoweringError(check.location,
                    "property check has neither an inline sequence nor a property reference");
            }
            const auto span_has_hierarchical_reference = [&](frontend::ExpressionSpan span) {
                return references != nullptr &&
                    std::any_of(unit.hierarchical_operands.begin(), unit.hierarchical_operands.end(),
                        [&](const auto& operand) {
                            return operand.first >= span.first_token && operand.first < span.after_last_token;
                        });
            };
            const bool contains_hierarchical_reference = span_has_hierarchical_reference(sequence_span) ||
                (disable_span && span_has_hierarchical_reference(*disable_span));
            const bool resolve_hierarchical_names = standalone || contains_hierarchical_reference;
            if (reusable) {
                std::set<std::string> expanded;
                if (check.property_reference) expanded.insert(*check.property_reference);
                for (;;) {
                    const auto body = strip_outer_parentheses(sequence_span, unit.tokens);
                    const auto count = body.after_last_token - body.first_token;
                    const bool empty_call = count == 3 &&
                        unit.tokens[body.first_token + 1].text == "(" &&
                        unit.tokens[body.first_token + 2].text == ")";
                    if (count != 1 && !empty_call) break;
                    const auto& name = unit.tokens[body.first_token];
                    const auto reference = property_declarations.find(name.text);
                    if (reference == property_declarations.end()) break;
                    if (!expanded.insert(name.text).second || expanded.size() > 128) {
                        throw LoweringError(name.location,
                            "recursive or excessively nested named property '" + name.text + "'");
                    }
                    const auto& declared = *reference->second;
                    if (!declared.clock.empty()) {
                        if (!clock.empty() && (clock != declared.clock || falling != declared.falling_edge)) {
                            throw LoweringError(name.location, "conflicting named property clocks",
                                frontend::InputDiagnosticKind::Unsupported);
                        }
                        clock = declared.clock;
                        falling = declared.falling_edge;
                    }
                    sequence_span = declared.sequence;
                }
                if (clock.empty()) {
                    throw LoweringError(check.location, "named property requires one explicit sampling clock",
                        frontend::InputDiagnosticKind::Unsupported);
                }
            }
            if (check.label) property_name = *check.label;
            if (standalone) {
                clock = resolve_standalone_clock(clock, selected.name, check.location, *references);
                if (!standalone_clock.empty() && clock != standalone_clock) continue;
            }
            const auto clock_signal = signals.find(clock);
            if (clock_signal == signals.end() || clock_signal->second.role != "input" ||
                clock_signal->second.width != 1) {
                throw LoweringError(check.location,
                    "SVA clock must resolve to a declared one-bit input port");
            }
            if (generated_scope) clock = clock_signal->second.name;
            record_four_state_edge(result, falling);
            if (std::find(result.clocks.begin(), result.clocks.end(), clock) ==
                result.clocks.end()) {
                result.clocks.push_back(clock);
            }
            if (result.clocks.size() > 1) {
                throw LoweringError(check.location,
                    "multi-clock lowering is outside the Phase 0 profile",
                    frontend::InputDiagnosticKind::Unsupported);
            }
            std::vector<frontend::Token> scoped_tokens;
            if (resolve_hierarchical_names) {
                for (auto token_index = sequence_span.first_token; token_index < sequence_span.after_last_token;) {
                    auto token = unit.tokens[token_index];
                    const auto qualified = unit.hierarchical_operands.find(token_index);
                    if (qualified == unit.hierarchical_operands.end()) {
                        ++token_index;
                    } else {
                        token_index = qualified->second.first;
                        token.text = resolve_root(qualified->second.second, token.location);
                    }
                    scoped_tokens.push_back(std::move(token));
                }
                sequence_span = {0, scoped_tokens.size()};
            }
            sequence_scope.expansions = 0;
            auto lowered = lower_sva_property(sequence_span, resolve_hierarchical_names ? scoped_tokens : unit.tokens,
                resolve_hierarchical_names ? standalone_signals : signals, constants, four_state,
                standalone ? nullptr : &sequence_scope);
            for (auto& term : lowered.antecedent.sequence.terms) {
                if (resolve_hierarchical_names) resolve_port_references(resolve_port_references, term.predicate);
                if (generated_scope) qualify_generated(qualify_generated, term.predicate);
                term.predicate = history_state_lowerer.lower_past_nodes(
                    term.predicate, four_state && falling);
            }
            if (lowered.consequent) {
                for (auto& term : lowered.consequent->sequence.terms) {
                    if (resolve_hierarchical_names) resolve_port_references(resolve_port_references, term.predicate);
                    if (generated_scope) qualify_generated(qualify_generated, term.predicate);
                    term.predicate = history_state_lowerer.lower_past_nodes(
                        term.predicate, four_state && falling);
                }
            }
            std::string property_kind;
            switch (check.kind) {
            case frontend::PropertyCheckKind::Assert: property_kind = "assert"; break;
            case frontend::PropertyCheckKind::Assume: property_kind = "assume"; break;
            case frontend::PropertyCheckKind::Cover: property_kind = "cover"; break;
            }
            const auto history_delay = std::max(
                lowered.antecedent.maximum_past_delay,
                lowered.consequent
                    ? lowered.consequent->maximum_past_delay : std::uint64_t{0});
            TIRProperty property;
            property.name = property_name;
            property.kind = property_kind;
            property.clock = clock;
            property.falling_edge = four_state && falling;
            property.implication = lowered.implication;
            if (disable_span) {
                if (!dynamic_packed_reads && !four_state) {
                    throw LoweringError(unit.tokens[disable_span->first_token].location,
                        "disable iff requires event-mask synthesis lowering",
                        frontend::InputDiagnosticKind::Unsupported);
                }
                std::vector<frontend::Token> scoped_disable_tokens;
                auto lowered_disable_span = *disable_span;
                const bool rewrite_disable = span_has_hierarchical_reference(*disable_span);
                if (rewrite_disable) {
                    for (auto token_index = disable_span->first_token;
                         token_index < disable_span->after_last_token;) {
                        auto token = unit.tokens[token_index];
                        const auto qualified = unit.hierarchical_operands.find(token_index);
                        if (qualified == unit.hierarchical_operands.end()) {
                            ++token_index;
                        } else {
                            token_index = qualified->second.first;
                            token.text = resolve_root(qualified->second.second, token.location);
                        }
                        scoped_disable_tokens.push_back(std::move(token));
                    }
                    lowered_disable_span = {0, scoped_disable_tokens.size()};
                }
                auto disable = ExpressionParser(rewrite_disable ? scoped_disable_tokens : unit.tokens,
                    lowered_disable_span, rewrite_disable ? standalone_signals : signals,
                    constants, 0, four_state, sequence_scope.subprograms).parse();
                if (rewrite_disable) resolve_port_references(resolve_port_references, disable);
                bool reads_state = false;
                const auto normalize_guard = [&](const auto& self, TypedExpression& value) -> void {
                    if (value.kind == "past" || value.kind == "first_match_past") {
                        throw LoweringError(value.location, "sampled history in disable iff is unsupported",
                            frontend::InputDiagnosticKind::Unsupported);
                    }
                    if (four_state && value.kind == "signal") {
                        const auto& role = signals.at(value.value).role;
                        reads_state |= role == "state";
                        if (role != "input" && role != "state")
                            throw LoweringError(value.location,
                                "four-state disable iff requires primary inputs or clocked state",
                                frontend::InputDiagnosticKind::Unsupported);
                    }
                    if (!four_state && value.kind == "binary" && (value.value == "===" || value.value == "!=="))
                        value.value.resize(2);
                    for (auto& operand : value.operands) self(self, operand);
                };
                normalize_guard(normalize_guard, disable);
                if (generated_scope) qualify_generated(qualify_generated, disable);
                disable = lower_boolean_condition(std::move(disable));
                if (four_state) {
                    const auto unrepeated = [](const auto& term) {
                        return term.repeat_min == 1 && term.repeat_max == 1;
                    };
                    const auto same_sample = [&](const TIRSequence& sequence) {
                        return sequence.terms.size() == 1 && sequence.terms.front().delay_from_previous == 0 &&
                            unrepeated(sequence.terms.front());
                    };
                    const auto leading_delay = [&](const TIRSequence& sequence) {
                        // The sequence lowerer represents a leading delay as an
                        // unconditional start followed by the delayed term.
                        if (sequence.terms.size() != 2 || sequence.path_lengths.size() > 1) return false;
                        const auto& start = sequence.terms.front();
                        const auto& delayed = sequence.terms.back();
                        return start.delay_from_previous == 0 && unrepeated(start) && unrepeated(delayed) &&
                            start.predicate.kind == "literal" && start.predicate.value == "1'b1";
                    };
                    const bool nonoverlapped = lowered.implication == "nonoverlapped";
                    const auto& antecedent = lowered.antecedent.sequence;
                    if ((!same_sample(antecedent) && !(nonoverlapped && leading_delay(antecedent))) ||
                        (lowered.consequent && !same_sample(lowered.consequent->sequence))) {
                        throw LoweringError(disable.location,
                            "four-state disable iff requires single unrepeated terms; only |=> permits a leading antecedent delay",
                            frontend::InputDiagnosticKind::Unsupported);
                    }
                    if (nonoverlapped) {
                        if (reads_state && !leading_delay(antecedent))
                            throw LoweringError(disable.location,
                                "four-state multi-sample disable iff requires a primary reset",
                                frontend::InputDiagnosticKind::Unsupported);
                        property.disable_iff = std::move(disable);
                    } else if (reads_state) {
                        property.disable_iff = std::move(disable);
                    } else {
                        // The single-sample profile observes the guard at the same snapshot as the property.
                        // Case equality makes a guard whose Boolean value is X inactive.
                        const auto location = disable.location;
                        TypedExpression guard{"binary", "===", 1, false, location,
                            {std::move(disable), {"literal", "1'b1", 1, false, location, {}}}};
                        const bool vacuous_when_disabled = !lowered.consequent && property_kind != "cover";
                        if (!vacuous_when_disabled) {
                            guard = {"unary", "!", 1, false, location, {std::move(guard)}};
                        }
                        auto& predicate = lowered.antecedent.sequence.terms.front().predicate;
                        predicate = {"binary", vacuous_when_disabled ? "||" : "&&", 1, false, location,
                            {std::move(guard), std::move(predicate)}};
                    }
                } else {
                    property.disable_iff = std::move(disable);
                }
            }
            build_sva_sequence_automaton(lowered.antecedent.sequence);
            if (lowered.consequent)
                build_sva_sequence_automaton(lowered.consequent->sequence);
            property.split_history_guards = true;
            if (!four_state) {
                property.history_guard_delay = history_delay;
                property.antecedent_history_guard_delay = lowered.antecedent.required_history_warmup;
                property.consequent_history_guard_delay = lowered.consequent
                    ? lowered.consequent->required_history_warmup : 0;
            }
            property.antecedent = std::move(lowered.antecedent.sequence);
            if (lowered.consequent) {
                property.consequent = std::move(lowered.consequent->sequence);
            }
            property.location = check.location;
            for (const auto delay : {property.history_guard_delay,
                     property.antecedent_history_guard_delay,
                     property.consequent_history_guard_delay}) {
                if (delay == 0) continue;
                const auto existing = std::find_if(result.history_guards.begin(),
                    result.history_guards.end(), [&](const TIRHistoryGuard& guard) {
                        return guard.clock == clock && guard.delay == delay;
                    });
                if (existing == result.history_guards.end()) {
                    result.history_guards.push_back(TIRHistoryGuard{clock,
                        delay, {}, {}});
                }
            }
            append_named_property(result, std::move(property));
        }
    };
    lower_checks(selected.property_declarations, selected.property_checks, selected_unit, false);
    if (references) {
        for (const auto& unit : source_units) {
            lower_checks(unit.standalone_declarations, unit.standalone_checks, unit, true);
        }
    }
    history_state_lowerer.finalize();
}

static void validate_async_reset(const frontend::ProcessSyntax& process,
                                 const std::vector<frontend::Token>& tokens,
                                 const std::map<std::string, TIRSignal>& signals, bool event_mask) {
    const auto& reset = *process.async_reset;
    const auto input = signals.find(reset.signal);
    if (input == signals.end() || input->second.width != 1 ||
        (input->second.role != "input" && input->second.role != "internal" &&
         input->second.role != "output" && !(event_mask && input->second.role == "state"))) {
        throw LoweringError(process.location, "asynchronous reset must be a declared one-bit signal");
    }
    const auto* guard = &process.body;
    while (guard->kind == frontend::StatementKind::Block && guard->body.size() == 1 &&
           guard->local_declarations.empty()) {
        guard = &guard->body.front();
    }
    if (guard->kind == frontend::StatementKind::If && guard->expression) {
        const auto first = guard->expression->first_token;
        const auto last = guard->expression->after_last_token;
        if (reset.active_high && last - first == 1 && tokens[first].text == reset.signal) return;
        if (!reset.active_high && last - first == 2 && tokens[first + 1].text == reset.signal &&
            (tokens[first].text == "!" || tokens[first].text == "~")) return;
    }
    throw LoweringError(process.location, "asynchronous reset edge must match the outer if guard",
                        frontend::InputDiagnosticKind::Unsupported);
}

static std::string_view based_literal_digits(std::string_view text) {
    const auto quote = text.find('\'');
    if (quote == std::string_view::npos || quote + 1 == text.size()) return {};
    text.remove_prefix(quote + 1);
    if (text.size() == 1) return text;
    if (text.front() == 's' || text.front() == 'S') text.remove_prefix(1);
    if (!text.empty()) text.remove_prefix(1);
    return text;
}

static bool is_high_impedance(const TypedExpression& expression, std::uint64_t width) {
    if (expression.kind == "assignment_resize" && expression.operands.size() == 1) {
        const auto& operand = expression.operands.front();
        if (width > expression.width && !expression.is_signed) return false;
        if (expression.width > operand.width && !operand.is_signed) return false;
        return is_high_impedance(operand, operand.width);
    }
    if (expression.kind != "literal") return false;
    if (expression.value == "'z" || expression.value == "'Z") return true;
    const auto digits = based_literal_digits(expression.value);
    return !digits.empty() && digits.find_first_not_of("zZ?_") == std::string_view::npos &&
        (width <= expression.width || expression.is_signed);
}

static bool reads_unknown_literal(const TypedExpression& expression) {
    if (expression.kind == "literal" &&
        based_literal_digits(expression.value).find_first_of("xXzZ?") != std::string_view::npos) return true;
    return std::any_of(expression.operands.begin(), expression.operands.end(), reads_unknown_literal);
}

static TypedExpression lower_four_state_port_default(const std::vector<frontend::Token>& tokens,
    const frontend::PortSyntax& syntax, const elaboration::TypedSignal& port,
    const std::map<std::string, TIRConstant>& constants) {
    const std::map<std::string, TIRSignal> no_signals;
    const auto lower = [&](frontend::ExpressionSpan span, std::uint64_t width, bool assignment,
                           AggregateExpressionTypes* aggregate_types = nullptr) {
        return ExpressionParser(tokens, span, no_signals, constants, width, true).parse(assignment, aggregate_types);
    };
    const auto span = *syntax.default_value;
    if (!syntax.default_pattern.empty()) {
        const TIRSignal layout{port.name, port.width, port.is_signed, "", port.location,
            port.packed_left_index, port.packed_right_index, port.packed_members,
            port.packed_dimensions, port.unpacked_array, port.enum_type};
        if (!layout.packed_members.empty() && layout.packed_dimensions.empty()) {
            return lower_struct_assignment(tokens, span, layout.packed_members, layout.width, layout.is_signed,
                &syntax.default_pattern, no_signals, constants, lower);
        }
        return lower_array_pattern_assignment(tokens, layout, true, span, syntax.default_pattern, port.location,
            no_signals, constants, lower);
    }
    if (port.unpacked_array) {
        throw LoweringError(syntax.location, "four-state unpacked port default requires a constant assignment pattern",
            frontend::InputDiagnosticKind::Unsupported);
    }
    auto value = lower(span, port.width, true);
    if (port.enum_type && value.enum_type != port.enum_type) {
        throw LoweringError(value.location, "enum input port default requires a value of the same enum type");
    }
    value = resize_assignment(std::move(value), port.width, port.is_signed);
    convert_context_operand(value, port.width, port.is_signed);
    value.enum_type = port.enum_type;
    return value;
}

static const frontend::ProcessSyntax* find_generated_process(
        const std::vector<frontend::GenerateSyntax>& nodes,
        std::size_t statement_token) {
    for (const auto& node : nodes) {
        if (node.process && node.first_token == statement_token) return &*node.process;
        if (const auto* found = find_generated_process(node.body, statement_token)) return found;
        if (const auto* found = find_generated_process(node.else_body, statement_token)) return found;
    }
    return nullptr;
}

static TIRModule lower_event_domain_equations_impl(const std::vector<frontend::SyntaxUnit>& units,
    const elaboration::ElaborationResult& design, EventStateBindings& bindings,
    PackedReadEncoding packed_reads, bool attach_standalone, const std::function<void()>& checkpoint,
    bool isolate_comb_loop_limits = false);

static TIRModule lower_module(
    const std::vector<frontend::SyntaxUnit>& source_units,
    const elaboration::ElaborationResult& elaborated,
    HierarchyReferences* references, bool attach_standalone,
    EventStateBindings* event_bindings = nullptr, PackedReadEncoding packed_reads = PackedReadEncoding::Legacy,
    const std::function<void()>& checkpoint = {}, bool isolate_comb_loop_limits = false) {
    if (checkpoint) checkpoint();
    const auto record_loop_violation = [&](const ProcessExpansion& expansion,
                                            const std::set<std::string>& targets,
                                            const std::map<std::string, TIRSignal>& symbols) {
        if (!expansion.first_over_budget) return;
        LoopExpansionViolation violation{*expansion.first_over_budget, {}};
        for (const auto& target : targets) violation.targets.insert(symbols.at(target).name);
        event_bindings->loop_expansion_violations.push_back(std::move(violation));
    };
    const frontend::ParsedModule* selected = nullptr;
    const frontend::SyntaxUnit* selected_unit = nullptr;
    std::size_t matches = 0;
    for (const auto& unit : source_units) {
        for (const auto& module : unit.modules) {
            if (module.name == elaborated.top.name) {
                selected = &module;
                selected_unit = &unit;
                ++matches;
            }
        }
    }
    if (matches != 1 || selected == nullptr || selected_unit == nullptr) {
        const auto location = source_units.empty() || source_units.front().tokens.empty()
            ? frontend::SourceLocation{"<project>", 1, 1, 0}
            : source_units.front().tokens.front().location;
        throw LoweringError(location,
            "top module syntax does not resolve uniquely for T016 lowering");
    }
    if (!supported_generate_tree(selected->generate_items)) {
        const auto* unsupported = find_unsupported_generate_node(
            selected->generate_items);
        throw LoweringError(unsupported ? unsupported->location : selected->location,
            "T016 supports static generate blocks with module instances, scoped bit/logic and integral constant declarations, or supported continuous assignments");
    }
    static const std::set<std::string> unsupported_process_tokens{
        "negedge"
    };
    for (auto index = selected->first_token;
         index < selected->after_last_token && index < selected_unit->tokens.size();
         ++index) {
        if (!event_bindings && elaborated.profile_id != frontend::kFourStateProfile && unsupported_process_tokens.find(
                selected_unit->tokens[index].text) !=
            unsupported_process_tokens.end()) {
            throw LoweringError(selected_unit->tokens[index].location,
                "this T016 slice does not support the selected process/property construct",
                frontend::InputDiagnosticKind::Unsupported);
        }
    }

    if (!event_bindings && !elaborated.top.memories.empty()) {
        throw LoweringError(elaborated.top.memories.front().element.location,
            "unpacked memory requires the development transition entry point",
            frontend::InputDiagnosticKind::Unsupported);
    }
    TIRModule result;
    result.semantic_profile = elaborated.profile_id;
    const bool four_state = result.semantic_profile == frontend::kFourStateProfile;
    std::set<std::string> four_state_integers;
    const bool dynamic_packed_reads = event_bindings &&
        frontend::is_event_mask_synthesis_profile(result.semantic_profile);
    result.input_hash = elaborated.input_hash;
    result.name = elaborated.top.name;
    std::map<std::string, TIRSignal> signals;
    const auto add_declaration_initializer = [&](const TIRSignal& signal, const elaboration::TypedSignal& source) {
        if (source.initial_value) {
            result.initial_values.emplace_back(signal.name, *source.initial_value, source.location, true);
        }
    };
    const auto copy_signal_layout = [](TIRSignal& signal, const elaboration::TypedSignal& source) {
        signal.packed_left_index = source.packed_left_index;
        signal.packed_right_index = source.packed_right_index;
        signal.packed_members = source.packed_members;
        signal.packed_dimensions = source.packed_dimensions;
        signal.unpacked_array = source.unpacked_array;
        signal.enum_type = source.enum_type;
    };
    for (const auto& port : elaborated.top.ports) {
        const std::string role = port.direction == frontend::PortDirection::Input
            ? "input" : "output";
        TIRSignal signal{port.name, port.width, port.is_signed, role,
                         port.location};
        copy_signal_layout(signal, port);
        add_declaration_initializer(signal, port);
        signals.emplace(signal.name, signal);
        result.signals.push_back(std::move(signal));
    }
    const auto register_four_state_reset = [&](const frontend::AsyncResetSyntax& reset,
                                                const frontend::SourceLocation& location) {
        const auto input = signals.find(reset.signal);
        if (input == signals.end() || input->second.width != 1 || input->second.role != "input") {
            throw LoweringError(location, "four-state asynchronous reset must be a one-bit primary input",
                frontend::InputDiagnosticKind::Unsupported);
        }
        const auto name = four_state_reset_marker(reset.signal);
        const auto [entry, inserted] = result.four_state_async_resets.emplace(reset.signal, reset.active_high);
        if (!inserted && entry->second != reset.active_high) {
            throw LoweringError(location, "four-state reset input must have one asynchronous polarity",
                frontend::InputDiagnosticKind::Unsupported);
        }
        if (inserted) {
            TIRSignal marker{name, 1, false, "input", location};
            if (!signals.emplace(name, marker).second)
                throw LoweringError(location, "asynchronous reset interval input collides with '" + name + "'");
            result.signals.push_back(std::move(marker));
        }
        return TypedExpression{"signal", name, 1, false, location, {}};
    };
    const auto apply_four_state_reset_gap = [&](TypedExpression value, const frontend::AsyncResetSyntax& reset) {
        const auto location = value.location;
        const auto runtime = [](const auto& self, const TypedExpression& expression) -> bool {
            if (expression.kind == "signal" || expression.kind == "history_ref") return true;
            return std::any_of(expression.operands.begin(), expression.operands.end(),
                [&](const auto& child) { return self(self, child); });
        };
        if (value.kind != "conditional" || value.value != "if" || value.operands.size() != 3 ||
            runtime(runtime, value.operands[1])) {
            throw LoweringError(location, "four-state asynchronous reset requires a constant value for each driven target",
                frontend::InputDiagnosticKind::Unsupported);
        }
        auto reset_value = value.operands[1];
        return TypedExpression{"conditional", "if", value.width, value.is_signed, location,
            {register_four_state_reset(reset, location), std::move(reset_value), std::move(value)}};
    };
    for (const auto& memory : elaborated.top.memories) {
        const auto first = std::min(memory.left, memory.right);
        const auto last = std::max(memory.left, memory.right);
        const auto distance = static_cast<std::uint64_t>(last) - static_cast<std::uint64_t>(first);
        if (distance >= 64 || memory.element.width > 4096 / (distance + 1)) {
            throw LoweringError(memory.element.location, "event memory exceeds 64 cells or 4096 packed bits",
                                frontend::InputDiagnosticKind::Unsupported);
        }
        const auto cells = distance + 1;
        TIRSignal signal{memory.element.name, memory.element.width * cells, false, "internal", memory.element.location};
        std::optional<frontend::PackedBounds> packed_bounds;
        if (memory.element.packed_left_index && memory.element.packed_right_index) {
            packed_bounds.emplace(*memory.element.packed_left_index, *memory.element.packed_right_index);
        }
        signal.unpacked_memory = UnpackedMemoryShape{first, last, memory.element.width, memory.element.is_signed,
            memory.left > memory.right, std::move(packed_bounds)};
        signals.emplace(signal.name, signal);
        result.signals.push_back(std::move(signal));
    }
    for (const auto& source_signal : elaborated.top.signals) {
        if (four_state && source_signal.type == frontend::ScalarType::Integer)
            four_state_integers.insert(source_signal.name);
        TIRSignal signal{source_signal.name, source_signal.width,
                         source_signal.is_signed, "internal",
                         source_signal.location};
        copy_signal_layout(signal, source_signal);
        if (!signals.emplace(signal.name, signal).second) {
            throw LoweringError(source_signal.location,
                "duplicate signal name in the elaborated symbol table");
        }
        add_declaration_initializer(signal, source_signal);
        result.signals.push_back(std::move(signal));
    }
    for (const auto& scope : elaborated.top.generate_scopes) {
        if (scope.declared_constant) {
            const auto& constant = *scope.declared_constant;
            result.parameters.push_back(TIRConstant{constant.name, "localparam",
                constant.value, constant.width, constant.is_signed, constant.location, constant.packed_bounds,
                constant.wide_value, constant.packed_members, constant.packed_dimensions, constant.unpacked_array, constant.enum_type, constant.array_elements});
        }
        if (!scope.declared_signal) continue;
        const auto& source_signal = *scope.declared_signal;
        if (four_state && source_signal.type == frontend::ScalarType::Integer)
            four_state_integers.insert(source_signal.name);
        TIRSignal signal{source_signal.name, source_signal.width,
                         source_signal.is_signed, "internal",
                         source_signal.location};
        copy_signal_layout(signal, source_signal);
        if (!signals.emplace(signal.name, signal).second) {
            throw LoweringError(source_signal.location,
                "duplicate generated signal name in the elaborated symbol table");
        }
        result.signals.push_back(std::move(signal));
    }

    std::map<std::string, TIRConstant> constants;
    for (const auto& parameter : elaborated.top.parameters) {
        TIRConstant constant{parameter.name, "parameter", parameter.value, parameter.width,
                             parameter.is_signed, parameter.location, parameter.packed_bounds,
                             parameter.wide_value, parameter.packed_members, parameter.packed_dimensions, parameter.unpacked_array, parameter.enum_type, parameter.array_elements};
        constants.emplace(constant.name, constant);
        result.parameters.push_back(std::move(constant));
    }
    for (const auto& localparam : elaborated.top.localparams) {
        TIRConstant constant{localparam.name, "localparam", localparam.value, localparam.width,
                             localparam.is_signed, localparam.location, localparam.packed_bounds,
                             localparam.wide_value, localparam.packed_members, localparam.packed_dimensions, localparam.unpacked_array, localparam.enum_type, localparam.array_elements};
        if (!constants.emplace(constant.name, constant).second) {
            throw LoweringError(localparam.location,
                "duplicate constant name in the elaborated symbol table");
        }
        result.parameters.push_back(std::move(constant));
    }

    if (four_state) {
        for (std::size_t i = 0; i < selected->ports.size(); ++i) {
            const auto& port = selected->ports[i];
            if (frontend::port_default_has_unknown_digits(port, selected_unit->tokens)) {
                (void)lower_four_state_port_default(selected_unit->tokens, port,
                    elaborated.top.ports.at(i), constants);
            }
        }
    }

    std::set<std::string> driven_targets;
    std::set<std::string> sequential_targets;
    std::map<std::string, frontend::SourceLocation> driver_locations;
    std::map<std::string, std::string> driver_kinds;
    const auto format_location = [](const frontend::SourceLocation& location) {
        return location.file + ":" + std::to_string(location.line) + ":" +
            std::to_string(location.column);
    };
    struct PackedBitDrivers {
        std::uint64_t target_width = 0;
        std::vector<std::optional<TypedExpression>> bits;
        std::set<std::uint64_t> reserved_bits;
        frontend::SourceLocation location;
        bool has_child = false;
    };
    std::map<std::string, PackedBitDrivers> packed_bit_drivers;
    const auto product_struct_driver = [&](const TIRSignal& signal) {
        return packed_reads == PackedReadEncoding::Product && !signal.unpacked_array && !signal.packed_members.empty();
    };
    std::set<std::string> split_comb_targets;
    std::size_t next_loop_value = 0;
    const LoopValueWriter emit_loop_value = [&](TypedExpression value) {
        std::string name;
        do {
            name = "__q3a_loop_value_" + std::to_string(next_loop_value++);
        } while (signals.count(name) || constants.count(name));
        auto reference = TypedExpression{"signal", name, value.width, value.is_signed,
            value.location, {}, value.enum_type};
        // Preserve source type on the reference. Model storage itself is a
        // combinational wire, so it introduces no state or clock dependency.
        result.signals.emplace_back(name, value.width, value.is_signed, "internal", value.location);
        result.combinational_equations.push_back({name, value.width, std::move(value), reference.location});
        return reference;
    };
    const auto share_process_loop_values = [&](const frontend::ProcessSyntax& process) {
        return (dynamic_packed_reads || four_state) && !process.wildcard_sensitivity &&
            process.sensitivity.empty();
    };
    const auto register_comb_driver = [&](const std::string& key, const TIRSignal& signal,
            const ProcessCoverage& writes, CombinationalEnvironment& environment,
            const frontend::SourceLocation& location) {
        const auto ranges = writes.ranges(signal.width);
        const auto& definite = environment.assigned.at(key);
        if (ranges.empty() || std::any_of(ranges.begin(), ranges.end(),
                [&](const auto& range) { return !definite.contains(range); })) {
            throw LoweringError(location, "always_comb signal '" + signal.name +
                "' is not assigned on every control path for the bits it drives; latch semantics are unsupported",
                frontend::InputDiagnosticKind::Unsupported);
        }
        auto& expression = environment.values.at(key);
        if (writes.whole) {
            if (packed_bit_drivers.count(signal.name)) {
                throw LoweringError(location, "whole-signal always_comb driver conflicts with packed drivers for '" +
                    signal.name + "'");
            }
            driven_targets.insert(signal.name);
            driver_locations.emplace(signal.name, location);
            driver_kinds.emplace(signal.name, "always_comb process");
            result.combinational_equations.push_back({signal.name, signal.width, expression, location});
            return;
        }

        auto [driver, added] = packed_bit_drivers.try_emplace(signal.name,
            PackedBitDrivers{signal.width, {}, {}, location});
        if (product_struct_driver(signal)) split_comb_targets.insert(signal.name);
        if (added) driver->second.bits.resize(static_cast<std::size_t>(signal.width));
        std::vector<TypedExpression> active_values;
        std::uint64_t active_width = 0;
        for (auto range = ranges.rbegin(); range != ranges.rend(); ++range) {
            auto value = process_slice(expression, range->offset, range->width, location);
            for (std::uint64_t bit = 0; bit < range->width; ++bit) {
                const auto offset = range->offset + bit;
                if (!driver->second.reserved_bits.insert(offset).second) {
                    throw LoweringError(location, "multiple drivers drive packed bit offset " +
                        std::to_string(offset) + " of '" + signal.name + "'");
                }
                driver->second.bits.at(static_cast<std::size_t>(offset)) = process_slice(value, bit, 1, location);
            }
            active_width += range->width;
            active_values.push_back(std::move(value));
        }
        // Unwritten bits must not create sensitivity dependencies on the target itself.
        expression = process_concatenation(std::move(active_values), active_width, location);
    };
    struct ChildOutputBitBinding {
        std::string proxy_signal;
        std::string target_signal;
        std::uint64_t target_offset = 0;
        frontend::SourceLocation location;
        std::uint64_t slice_width = 1;
    };
    struct InoutBinding {
        std::string drive_enable;
        std::string drive_data;
        std::string external_mask;
        std::string external_data;
        std::string unresolved;
        bool has_assignment = false;
    };
    std::map<std::string, InoutBinding> inout_bindings;
    std::set<std::string> inout_managed_signals;
    for (const auto& port : elaborated.top.ports) {
        if (port.direction != frontend::PortDirection::Inout) continue;
        if (!dynamic_packed_reads) {
            throw LoweringError(port.location, "bidirectional ports require the event-mask synthesis command",
                frontend::InputDiagnosticKind::Unsupported);
        }
        const auto base = "__q3a_inout_" + port.name;
        const auto add = [&](const char* suffix, bool scalar, const char* role) {
            const auto name = base + suffix;
            TIRSignal signal{name, scalar ? std::uint64_t{1} : port.width, false, role, port.location};
            if (!scalar) {
                signal.packed_left_index = port.packed_left_index;
                signal.packed_right_index = port.packed_right_index;
            }
            if (constants.count(name) || !signals.emplace(name, signal).second) {
                throw LoweringError(port.location, "generated bidirectional pin signal conflicts with RTL: " + name);
            }
            result.signals.push_back(std::move(signal));
            inout_managed_signals.insert(name);
            return name;
        };
        inout_bindings.emplace(port.name, InoutBinding{add("_drive_enable", true, "internal"),
            add("_drive_data", false, "internal"), add("_external_mask", false, "input"),
            add("_external_data", false, "input"), add("_unresolved", false, "input")});
        inout_managed_signals.insert(port.name);
    }

    const auto lower_latch = [&](const frontend::ProcessSyntax& process,
            const std::map<std::string, TIRSignal>& visible_signals,
            const std::map<std::string, TIRConstant>& visible_constants,
            const SubprogramScope& functions) {
        const auto unsupported = [&](const frontend::SourceLocation& location) {
            throw LoweringError(location, "always_latch requires one if guard and one blocking write to a fixed destination",
                frontend::InputDiagnosticKind::Unsupported);
        };
        const auto unwrap = [](const frontend::StatementSyntax& outer) {
            const auto* statement = &outer;
            while (statement->kind == frontend::StatementKind::Block && statement->local_declarations.empty() &&
                   statement->body.size() == 1) {
                statement = &statement->body.front();
            }
            return statement;
        };
        if (!dynamic_packed_reads) unsupported(process.location);
        const auto* guard = unwrap(process.body);
        if (guard->kind != frontend::StatementKind::If || !guard->expression ||
            !guard->else_body.empty() || guard->body.size() != 1) unsupported(guard->location);
        const auto* write = unwrap(guard->body.front());
        if (write->kind != frontend::StatementKind::Assignment || !write->lvalue || !write->assignment ||
            write->nonblocking || write->compound_operator || !write->assignment_pattern.empty() ||
            !write->concatenated_targets.empty()) unsupported(write->location);
        const auto& tokens = selected_unit->tokens;
        const auto symbol = visible_signals.find(tokens.at(write->lvalue->first_token).text);
        if (symbol == visible_signals.end() || symbol->second.role == "input" ||
            symbol->second.unpacked_memory || inout_managed_signals.count(symbol->second.name))
            unsupported(write->location);
        const auto& target = symbol->second;
        const auto destination = fixed_process_destination(*write, tokens, visible_signals, visible_constants,
            target, false, "latch write requires a whole enum destination");
        const auto offset = destination.selection.offset;
        const auto width = destination.selection.width;
        const bool whole = offset == 0 && width == target.width;
        if (driven_targets.count(target.name) || sequential_targets.count(target.name) ||
            (whole && packed_bit_drivers.count(target.name))) {
            throw LoweringError(write->location, "multiple drivers for latch output '" + target.name + "'");
        }

        auto enable = ExpressionParser(tokens, *guard->expression, visible_signals, visible_constants,
            0, false, &functions).parse();
        auto data = ExpressionParser(tokens, *write->assignment, visible_signals, visible_constants,
            width, false, &functions).parse(true);
        if (destination.enum_type && destination.enum_type != data.enum_type) {
            throw LoweringError(write->location, "latch write requires a value of the same enum type");
        }
        data = resize_assignment(std::move(data), width, destination.is_signed);
        const auto qualify = [&](const auto& self, TypedExpression& expression) -> void {
            if (expression.kind == "signal") expression.value = visible_signals.at(expression.value).name;
            for (auto& operand : expression.operands) self(self, operand);
        };
        qualify(qualify, enable);
        qualify(qualify, data);

        const auto& location = process.location;
        const auto slice_name = whole ? target.name : target.name + "." + std::to_string(offset);
        const auto storage = "__q3a_latch_held_" + slice_name;
        const auto output = whole ? target.name : "__q3a_latch_output_" + slice_name;
        const auto add_latch_signal = [&](const std::string& name, const char* role) {
            TIRSignal signal{name, width, destination.is_signed, role, location};
            if (constants.count(name) || !signals.emplace(name, signal).second) {
                throw LoweringError(location, "generated latch signal name conflicts with RTL: " + name);
            }
            result.signals.push_back(std::move(signal));
        };
        TypedExpression visible{"signal", output, width, destination.is_signed, location, {}};
        if (whole) {
            driven_targets.insert(target.name);
            driver_locations.emplace(target.name, location);
            driver_kinds.emplace(target.name, "always_latch process");
        } else {
            auto [driver, added] = packed_bit_drivers.try_emplace(target.name,
                PackedBitDrivers{target.width, {}, {}, location});
            if (added) driver->second.bits.resize(static_cast<std::size_t>(target.width));
            for (std::uint64_t bit = 0; bit < width; ++bit) {
                const auto destination_bit = offset + bit;
                if (!driver->second.reserved_bits.insert(destination_bit).second) {
                    throw LoweringError(location, "multiple drivers drive packed bit offset " +
                        std::to_string(destination_bit) + " of '" + target.name + "'");
                }
                driver->second.bits.at(static_cast<std::size_t>(destination_bit)) =
                    process_slice(visible, bit, 1, location);
            }
            add_latch_signal(output, "internal");
        }
        add_latch_signal(storage, "state");
        TypedExpression hold{"signal", storage, width, destination.is_signed, location, {}};
        TypedExpression value{"conditional", "?:", width, destination.is_signed, location,
            {std::move(enable), std::move(data), std::move(hold)}};
        result.combinational_equations.push_back({output, width, std::move(value), location});
        result.next_state_equations.push_back({storage, width, std::move(visible), location});
        sequential_targets.insert(storage);
        event_bindings->state_domains.emplace(storage, kGlobalEventStep);
    };

    // Child equations are flattened later. Make their declared storage visible
    // to procedural and continuous RHS expressions without registering extra inputs or drivers.
    std::map<std::string, TIRSignal> hierarchical_read_signals;
    if ((four_state || dynamic_packed_reads) && !elaborated.top.instances.empty()) {
        const auto collect_child_signals = [&](const auto& self, const auto& instances, const std::string& prefix) -> void {
            for (const auto& instance : instances) {
                const auto scope = prefix + instance.instance_name + ".";
                const auto add = [&](const elaboration::TypedSignal& source, const char* role) {
                    const auto name = scope + source.name;
                    hierarchical_read_signals.emplace(name, TIRSignal{name, source.width, source.is_signed,
                        role, source.location, source.packed_left_index, source.packed_right_index,
                        source.packed_members, source.packed_dimensions, source.unpacked_array, source.enum_type});
                };
                for (const auto& source : instance.signals) add(source, "internal");
                for (const auto& port : instance.ports) add(port, "hierarchical_port");
                for (const auto& node : instance.generate_scopes) {
                    if (node.declared_signal) add(*node.declared_signal, "internal");
                }
                self(self, instance.child_instances, scope);
            }
        };
        collect_child_signals(collect_child_signals, elaborated.top.instances, {});
    }
    auto process_read_symbols = hierarchical_read_signals;
    if (!process_read_symbols.empty()) process_read_symbols.insert(signals.begin(), signals.end());
    const auto& process_reads = process_read_symbols.empty() ? signals : process_read_symbols;

    const SubprogramScope top_functions{selected->functions, selected->tasks, constants, {}, dynamic_packed_reads,
        dynamic_packed_reads ? &signals : nullptr, packed_reads, nullptr, {}, {}, false, elaborated.loop_expansion_nodes};
    for (const auto& process : selected->processes) {
        if (checkpoint) checkpoint();
        if (process.kind == frontend::ProcessKind::AlwaysLatch) {
            lower_latch(process, signals, constants, top_functions);
            continue;
        }
        std::set<std::string> process_targets;
        std::set<std::string> module_counters;
        collect_process_targets(process.body, selected_unit->tokens,
                                process_targets, top_functions, {}, nullptr, {}, &module_counters);
        std::map<std::string, frontend::SourceLocation>
            process_target_locations;
        collect_process_target_locations(process.body, selected_unit->tokens,
                                         process_target_locations);
        if (process_targets.empty()) {
            throw LoweringError(process.location,
                "procedural process has no assignments");
        }
        for (const auto& target_name : process_targets) {
            const auto target = signals.find(target_name);
            if (target == signals.end() || target->second.role == "input" ||
                inout_managed_signals.count(target_name)) {
                throw LoweringError(process.location,
                    "procedural target '" + target_name +
                    "' is not a writable declared signal");
            }
        }

        if (process.kind == frontend::ProcessKind::AlwaysComb) {
            if (process.clock) {
                throw LoweringError(process.location,
                    "always_comb cannot carry a clock in the Phase 0 grammar");
            }
            for (const auto& target_name : process_targets) {
                const auto target_location = process_target_locations.find(
                    target_name);
                const auto conflicting_location = target_location ==
                    process_target_locations.end() ? process.location :
                    target_location->second;
                const auto first_driver = driver_locations.find(target_name);
                if (sequential_targets.find(target_name) !=
                        sequential_targets.end() ||
                    driven_targets.find(target_name) != driven_targets.end()) {
                    std::string message = "multiple processes drive signal '" +
                        target_name + "'";
                    if (first_driver != driver_locations.end()) {
                        message += "; first driver at " +
                            format_location(first_driver->second);
                    }
                    message += "; conflicting driver at " +
                        format_location(conflicting_location);
                    throw LoweringError(conflicting_location, message);
                }
                if (!dynamic_packed_reads && !four_state && !product_struct_driver(signals.at(target_name))) {
                    driven_targets.insert(target_name);
                    driver_locations.emplace(target_name, conflicting_location);
                    driver_kinds.emplace(target_name, "always_comb process");
                }
            }
            std::map<std::string, ProcessCoverage> writes;
            CombinationalEnvironment environment;
            environment.subprograms = &top_functions;
            if (share_process_loop_values(process)) environment.loop_value_writer = &emit_loop_value;
            if (dynamic_packed_reads || four_state || std::any_of(process_targets.begin(), process_targets.end(),
                [&](const auto& name) { return product_struct_driver(signals.at(name)); })) environment.touched = &writes;
            for (const auto& [name, signal] : signals) {
                environment.values.emplace(name, TypedExpression{"signal", name,
                    signal.width, signal.is_signed, signal.location, {}});
                environment.assigned.emplace(name, ProcessCoverage{});
            }
            ProcessExpansion expansion(elaborated.loop_expansion_nodes, isolate_comb_loop_limits);
            lower_combinational_statement(process.body, process_targets,
                selected_unit->tokens, process_reads, constants, environment, four_state, &expansion);
            record_loop_violation(expansion, process_targets, signals);
            for (const auto& target : process_targets) {
                const auto& signal = signals.at(target);
                if (!dynamic_packed_reads && !four_state && !product_struct_driver(signal)) continue;
                const auto at = process_target_locations.find(target);
                const bool product_whole = product_struct_driver(signal) && writes[target].whole;
                register_comb_driver(target, signal, writes[target], environment,
                    product_whole || at == process_target_locations.end() ? process.location : at->second);
            }
            require_wildcard_dependency(process, process_targets, signals, environment);
            if (!process.sensitivity.empty()) {
                validate_explicit_sensitivity(process, process_targets, selected_unit->tokens,
                                              signals, constants, environment);
            }
            if (dynamic_packed_reads || four_state) continue;
            for (const auto& target_name : process_targets) {
                if (product_struct_driver(signals.at(target_name))) continue;
                if (!environment.assigned.at(target_name).whole) {
                    throw LoweringError(process.location,
                        "always_comb signal '" + target_name +
                        "' is not assigned on every control path; latch semantics are unsupported",
                        frontend::InputDiagnosticKind::Unsupported);
                }
                const auto& target = signals.at(target_name);
                result.combinational_equations.push_back(TIREquation{
                    target_name, target.width, environment.values.at(target_name),
                    process.location});
            }
            continue;
        }
        if (!process.clock) {
            throw LoweringError(process.location,
                                   "always_ff process has no bound clock");
        }
        record_four_state_edge(result, process.falling_edge);
        if (std::find(result.clocks.begin(), result.clocks.end(), *process.clock) ==
            result.clocks.end()) {
            result.clocks.push_back(*process.clock);
        }
        if (result.clocks.size() > 1 && !event_bindings) {
            throw LoweringError(process.location,
                                   "multi-clock lowering is outside the Phase 0 profile",
                                   frontend::InputDiagnosticKind::Unsupported);
        }
        const auto clock = signals.find(*process.clock);
        if (clock == signals.end() || clock->second.width != 1 ||
            (!dynamic_packed_reads && clock->second.role != "input")) {
            throw LoweringError(process.location,
                "always_ff clock must be a declared one-bit input port");
        }
        if (process.async_reset) {
            if (!event_bindings && !four_state) {
                throw LoweringError(process.location, "asynchronous reset requires event-mask lowering",
                                    frontend::InputDiagnosticKind::Unsupported);
            }
            validate_async_reset(process, selected_unit->tokens, signals, event_bindings != nullptr);
        }
        for (const auto& target_name : process_targets) {
            const auto target_location = process_target_locations.find(
                target_name);
            const auto conflicting_location = target_location ==
                process_target_locations.end() ? process.location :
                target_location->second;
            const auto first_driver = driver_locations.find(target_name);
            if (driven_targets.find(target_name) != driven_targets.end() ||
                sequential_targets.find(target_name) !=
                    sequential_targets.end()) {
                std::string message = "multiple processes drive state signal '" +
                    target_name + "'";
                if (first_driver != driver_locations.end()) {
                    message += "; first driver at " +
                        format_location(first_driver->second);
                }
                message += "; conflicting driver at " +
                    format_location(conflicting_location);
                throw LoweringError(conflicting_location, message);
            }
            sequential_targets.insert(target_name);
            driver_locations.emplace(target_name, conflicting_location);
            driver_kinds.emplace(target_name, "always_ff process");
            auto target = signals.find(target_name);
            if (target == signals.end() || target->second.role == "input") {
                throw LoweringError(process.location,
                    "always_ff target '" + target_name +
                    "' is not a writable declared signal");
            }
            target->second.role = "state";
            for (auto& signal : result.signals) {
                if (signal.name == target_name) signal.role = "state";
            }
            auto hold = TypedExpression{"signal", target_name,
                target->second.width, target->second.is_signed,
                process.location, {}};
            CombinationalEnvironment environment;
            environment.subprograms = &top_functions;
            auto next_value = lower_clocked_process(process.body, target_name,
                target->second, selected_unit->tokens, process_reads, constants,
                std::move(hold), four_state, module_counters, environment);
            if (four_state && process.async_reset)
                next_value = apply_four_state_reset_gap(std::move(next_value), *process.async_reset);
            if (event_bindings) {
                event_bindings->state_domains.emplace(target_name, *process.clock);
                if (process.falling_edge) event_bindings->falling_edge_states.insert(target_name);
                if (process.async_reset) {
                    event_bindings->async_resets.emplace(target_name, *process.async_reset);
                }
            }
            result.next_state_equations.push_back(TIREquation{
                target_name, target->second.width, std::move(next_value),
                process.location, four_state && process.falling_edge,
                four_state ? process.async_reset : std::nullopt});
        }
    }

    const auto generated_symbols = [&](const std::string& scope_path,
            const auto& genvar_values, const auto& local_constants, const frontend::SourceLocation& location,
            const std::vector<elaboration::GenerateResolution>& module_generate_scopes,
            const std::map<std::string, TIRSignal>& module_signals,
            const std::map<std::string, TIRConstant>& module_constants) {
        auto scoped_constants = module_constants;
        auto scoped_signals = module_signals;
        for (const auto& genvar : genvar_values) {
            scoped_constants.insert_or_assign(genvar.first,
                TIRConstant{genvar.first, "genvar", genvar.second, 32,
                            true, location, frontend::PackedBounds{31, 0}});
            scoped_signals.erase(genvar.first);
        }
        for (const auto& [name, value] : local_constants) {
            scoped_constants.insert_or_assign(name, TIRConstant{value.name, "localparam",
                value.value, value.width, value.is_signed, value.location, value.packed_bounds,
                value.wide_value, value.packed_members, value.packed_dimensions, value.unpacked_array, value.enum_type, value.array_elements});
            scoped_signals.erase(name);
        }
        for (const auto& [name, declaration] : elaboration::visible_generate_signals(
                module_generate_scopes, scope_path, local_constants)) {
            const auto signal = module_signals.find(declaration->name);
            if (signal == module_signals.end()) {
                throw LoweringError(declaration->location,
                    "active generate-local declaration is missing from the flattened signal table");
            }
            scoped_signals.insert_or_assign(name, signal->second);
            scoped_constants.erase(name);
        }
        return std::make_pair(std::move(scoped_signals), std::move(scoped_constants));
    };

    const auto generated_functions = [&](const frontend::ParsedModule& module,
            const std::vector<elaboration::GenerateResolution>& scopes,
            const std::map<std::string, TIRSignal>& module_signals,
            const std::map<std::string, TIRConstant>& module_constants) {
        GeneratedFunctions functions;
        std::map<std::size_t, const frontend::FunctionSyntax*> declarations;
        index_generate_function_syntax(module.generate_items, declarations);
        for (const auto& scope : scopes) {
            if (!scope.function_token) continue;
            const auto syntax = declarations.find(*scope.function_token);
            if (syntax == declarations.end()) {
                throw LoweringError(scope.location, "active generated function is missing from source syntax");
            }
            auto symbols = generated_symbols(scope.scope_path, scope.genvar_values, scope.scoped_constants,
                scope.location, scopes, module_signals, module_constants);
            if (symbols.first.count(scope.local_name) || symbols.second.count(scope.local_name)) {
                throw LoweringError(scope.location, "generate-local function declaration conflicts with a value named '" +
                    scope.local_name + "'", frontend::InputDiagnosticKind::Unsupported);
            }
            if (!functions.emplace(scope.path, GeneratedFunction{*syntax->second,
                    scope.scope_path, std::move(symbols.second)}).second) {
                throw LoweringError(scope.location, "duplicate active generated function '" + scope.path + "'");
            }
        }
        return functions;
    };
    const auto top_generated_functions = generated_functions(*selected, elaborated.top.generate_scopes,
        signals, constants);

    // Scoped processes use lexical names while lowering their statements. Bind
    // the resulting equations to the generated instances and state slices here.
    for (const auto& scope : elaborated.top.generate_scopes) {
        if (scope.kind != "process") continue;
        const auto* process = scope.statement_token
            ? find_generated_process(selected->generate_items, *scope.statement_token) : nullptr;
        if (!process) throw LoweringError(scope.location, "active generated process is missing from source syntax");
        auto [process_signals, process_constants] = generated_symbols(
            scope.path, scope.genvar_values, scope.scoped_constants, scope.location,
            elaborated.top.generate_scopes, signals, constants);
        auto scoped_read_symbols = hierarchical_read_signals;
        if (!scoped_read_symbols.empty()) scoped_read_symbols.insert(process_signals.begin(), process_signals.end());
        const auto& scoped_reads = scoped_read_symbols.empty() ? process_signals : scoped_read_symbols;
        const SubprogramScope functions{selected->functions, selected->tasks, constants, {}, dynamic_packed_reads,
            dynamic_packed_reads ? &signals : nullptr, packed_reads, &top_generated_functions, scope.path,
            {}, false, elaborated.loop_expansion_nodes};
        if (process->kind == frontend::ProcessKind::AlwaysLatch) {
            lower_latch(*process, process_signals, process_constants, functions);
            continue;
        }
        std::set<std::string> targets;
        std::set<std::string> module_counters;
        collect_process_targets(process->body, selected_unit->tokens, targets, functions,
                                {}, nullptr, {}, &module_counters);
        if (targets.empty()) throw LoweringError(process->location, "generated process has no assignments");
        for (const auto& name : targets) {
            const auto target = process_signals.find(name);
            if (target == process_signals.end() || target->second.role == "input" ||
                inout_managed_signals.count(target->second.name)) {
                throw LoweringError(process->location, "generated process target is not writable: " + name);
            }
        }

        const bool sequential = process->kind == frontend::ProcessKind::AlwaysFF;
        std::string clock;
        std::optional<frontend::AsyncResetSyntax> reset = process->async_reset;
        if (sequential) {
            const auto input = process->clock ? process_signals.find(*process->clock) : process_signals.end();
            if (input == process_signals.end() || input->second.width != 1 ||
                (!dynamic_packed_reads && input->second.role != "input")) {
                throw LoweringError(process->location, "generated always_ff clock must resolve to a one-bit input");
            }
            clock = input->second.name;
            record_four_state_edge(result, process->falling_edge);
            if (std::find(result.clocks.begin(), result.clocks.end(), clock) == result.clocks.end())
                result.clocks.push_back(clock);
            if (!event_bindings && (result.clocks.size() > 1 || (reset && !four_state))) {
                throw LoweringError(process->location, "generated asynchronous reset or multiple clocks require event-mask lowering");
            }
            if (reset) {
                validate_async_reset(*process, selected_unit->tokens, process_signals, event_bindings != nullptr);
                reset->signal = process_signals.at(reset->signal).name;
            }
        }

        std::map<std::string, ProcessCoverage> writes;
        const auto make_environment = [&] {
            CombinationalEnvironment environment;
            environment.subprograms = &functions;
            environment.touched = &writes;
            for (const auto& [name, signal] : process_signals) {
                environment.values.emplace(name, TypedExpression{"signal", name,
                    signal.width, signal.is_signed, signal.location, {}});
                environment.assigned.emplace(name, ProcessCoverage{});
            }
            return environment;
        };
        std::set<std::string> generated_loop_values;
        const auto qualify_expression = [&](const auto& self, TypedExpression& node) -> void {
            if (node.kind == "signal" && !generated_loop_values.count(node.value))
                node.value = scoped_reads.at(node.value).name;
            if (node.kind == "packed_invalid" || node.kind == "memory_invalid")
                node.value = scope.path + "." + node.value;
            for (auto& operand : node.operands) self(self, operand);
        };
        const LoopValueWriter emit_generated_loop_value = [&](TypedExpression value) {
            qualify_expression(qualify_expression, value);
            auto reference = emit_loop_value(std::move(value));
            generated_loop_values.insert(reference.value);
            return reference;
        };
        CombinationalEnvironment combinational;
        if (!sequential) {
            combinational = make_environment();
            if (share_process_loop_values(*process))
                combinational.loop_value_writer = &emit_generated_loop_value;
            ProcessExpansion expansion(elaborated.loop_expansion_nodes, isolate_comb_loop_limits);
            lower_combinational_statement(process->body, targets, selected_unit->tokens,
                scoped_reads, process_constants, combinational, four_state, &expansion);
            record_loop_violation(expansion, targets, process_signals);
        }
        CombinationalEnvironment sensitivity_values;
        for (const auto& name : targets) {
            const auto& lexical = process_signals.at(name);
            const auto& target_name = lexical.name;
            const auto& location = process->location;
            if (driven_targets.count(target_name) || sequential_targets.count(target_name)) {
                throw LoweringError(location, "generated process conflicts with a whole-signal driver for '" +
                    target_name + "'");
            }
            TypedExpression expression;
            if (sequential) {
                CombinationalEnvironment environment;
                environment.subprograms = &functions;
                environment.touched = &writes;
                TypedExpression hold{"signal", name, lexical.width, lexical.is_signed, location, {}};
                expression = lower_clocked_process(process->body, name, lexical, selected_unit->tokens,
                    scoped_reads, process_constants, std::move(hold), four_state, module_counters, environment);
            } else {
                expression = std::move(combinational.values.at(name));
            }
            const auto& coverage = writes[name];
            const auto ranges = coverage.ranges(lexical.width);
            if (ranges.empty()) throw LoweringError(location, "generated process has no modeled writes to '" + target_name + "'");
            if (!sequential) {
                std::vector<TypedExpression> active_values;
                std::uint64_t active_width = 0;
                for (auto range = ranges.rbegin(); range != ranges.rend(); ++range) {
                    if (!combinational.assigned.at(name).contains(*range)) {
                        throw LoweringError(location, "generated combinational slice is not assigned on every control path: " +
                            target_name, frontend::InputDiagnosticKind::Unsupported);
                    }
                    active_width += range->width;
                    active_values.push_back(process_slice(expression, range->offset, range->width, location));
                }
                sensitivity_values.values.emplace(name,
                    process_concatenation(std::move(active_values), active_width, location));
            }
            qualify_expression(qualify_expression, expression);
            const auto add_state = [&](const std::string& storage, std::uint64_t width, TypedExpression value) {
                // A generated process may drive only one slice. Its reset
                // obligation applies to that slice, after removing other holds.
                if (four_state && reset)
                    value = apply_four_state_reset_gap(std::move(value), *reset);
                sequential_targets.insert(storage);
                if (event_bindings) {
                    event_bindings->state_domains.emplace(storage, clock);
                    if (process->falling_edge) event_bindings->falling_edge_states.insert(storage);
                    if (reset) event_bindings->async_resets.emplace(storage, *reset);
                }
                result.next_state_equations.push_back(
                    {storage, width, std::move(value), location, four_state && process->falling_edge,
                     four_state ? reset : std::nullopt});
            };

            if (coverage.whole) {
                if (packed_bit_drivers.count(target_name)) {
                    throw LoweringError(location, "whole generated process conflicts with packed drivers for '" + target_name + "'");
                }
                driver_locations.emplace(target_name, location);
                driver_kinds.emplace(target_name, sequential ? "generated always_ff" : "generated always_comb");
                if (sequential) {
                    signals.at(target_name).role = "state";
                    for (auto& signal : result.signals)
                        if (signal.name == target_name) signal.role = "state";
                    add_state(target_name, lexical.width, std::move(expression));
                } else {
                    driven_targets.insert(target_name);
                    result.combinational_equations.push_back({target_name, lexical.width, std::move(expression), location});
                }
                continue;
            }

            auto [driver, added] = packed_bit_drivers.try_emplace(target_name,
                PackedBitDrivers{lexical.width, {}, {}, location});
            if (added) driver->second.bits.resize(static_cast<std::size_t>(lexical.width));
            for (const auto range : ranges) {
                for (std::uint64_t bit = 0; bit < range.width; ++bit) {
                    const auto offset = range.offset + bit;
                    if (!driver->second.reserved_bits.insert(offset).second) {
                        throw LoweringError(location, "multiple drivers drive packed bit offset " +
                            std::to_string(offset) + " of '" + target_name + "'");
                    }
                }
                auto value = process_slice(expression, range.offset, range.width, location);
                if (sequential) {
                    const auto storage = target_name + ".__q3a_generated_state_" + std::to_string(range.offset);
                    TIRSignal signal{storage, range.width, false, "state", location};
                    if (!signals.emplace(storage, signal).second)
                        throw LoweringError(location, "overlapping generated state slice for '" + target_name + "'");
                    result.signals.push_back(std::move(signal));
                    add_state(storage, range.width, std::move(value));
                    value = {"signal", storage, range.width, false, location, {}};
                }
                for (std::uint64_t bit = 0; bit < range.width; ++bit) {
                    const auto offset = range.offset + bit;
                    driver->second.bits.at(static_cast<std::size_t>(offset)) = process_slice(value, bit, 1, location);
                }
            }
        }
        if (!sequential) {
            require_wildcard_dependency(*process, targets, process_signals, sensitivity_values, true);
            if (!process->sensitivity.empty()) {
                validate_explicit_sensitivity(*process, targets, selected_unit->tokens,
                    process_signals, process_constants, sensitivity_values);
            }
        }
    }

    const auto lower_inout_assignment = [&](const frontend::ContinuousAssignmentSyntax& assignment,
            const TIRSignal& pin, InoutBinding& binding, TypedExpression expression) {
        const auto& location = assignment.location;
        if (binding.has_assignment) {
            throw LoweringError(location, "bidirectional pin supports only one internal continuous driver: " + pin.name);
        }
        binding.has_assignment = true;
        TypedExpression enable{"literal", "1'b1", 1, false, location, {}};
        TypedExpression data{"constant", "0", pin.width, false, location, {}};
        if (is_high_impedance(expression, pin.width)) {
            enable.value = "1'b0";
        } else if (expression.kind == "conditional") {
            auto& operands = expression.operands;
            const auto when_true_off = is_high_impedance(operands[1], expression.width);
            const auto when_false_off = is_high_impedance(operands[2], expression.width);
            if (when_true_off && when_false_off && !reads_unknown_literal(operands[0])) {
                enable.value = "1'b0";
            } else if (when_true_off != when_false_off) {
                enable = {"unary", when_true_off ? "!" : "|", 1, false, location, {std::move(operands[0])}};
                data = resize_assignment(std::move(operands[when_true_off ? 2 : 1]), pin.width, false);
            } else {
                data = resize_assignment(std::move(expression), pin.width, false);
            }
        } else {
            data = resize_assignment(std::move(expression), pin.width, false);
        }
        if (reads_unknown_literal(enable) || reads_unknown_literal(data)) {
            throw LoweringError(location,
                "bidirectional driver requires known data and a whole-pin high-impedance branch");
        }
        result.combinational_equations.push_back({binding.drive_enable, 1, std::move(enable), location});
        result.combinational_equations.push_back({binding.drive_data, pin.width, std::move(data), location});
    };

    std::set<std::string> hierarchical_ports_read;
    const auto lower_module_assignments = [&](const frontend::ParsedModule& module,
            const frontend::SyntaxUnit& unit,
            const std::map<std::string, TIRSignal>& module_signals,
            const std::map<std::string, TIRConstant>& module_constants,
            const std::map<std::string, TypedExpression>& module_expression_aliases,
            const std::vector<elaboration::GenerateResolution>& module_generate_scopes,
            const GeneratedFunctions& module_generated_functions) {
        std::map<std::string,
            std::vector<std::optional<frontend::SourceLocation>>>
            bit_driver_source_locations;
        std::set<std::string> whole_targets;
        const auto lower_assignment = [&](const frontend::ContinuousAssignmentSyntax& assignment,
                const std::map<std::string, TIRConstant>& assignment_constants,
                const std::map<std::string, TIRSignal>& assignment_signals,
                const SubprogramScope& functions,
                const TypedExpression* concatenated_value = nullptr) {
            const auto& lvalue = assignment.lvalue;
            if (lvalue.first_token >= lvalue.after_last_token ||
                lvalue.first_token >= unit.tokens.size() ||
                unit.tokens[lvalue.first_token].kind !=
                    frontend::TokenKind::Identifier) {
                throw LoweringError(assignment.location,
                    "continuous-assignment target must begin with a declared signal name");
            }
            const auto& target_key = unit.tokens[lvalue.first_token].text;
            const auto target_symbol = assignment_signals.find(target_key);
            if (target_symbol == assignment_signals.end()) {
                throw LoweringError(assignment.location,
                    "continuous assignment target '" + target_key +
                    "' is not declared in the lowered module scope");
            }
            const auto& memory = target_symbol->second.unpacked_memory;
            if (memory && (!dynamic_packed_reads || !single_index_destination(unit.tokens, lvalue))) {
                throw LoweringError(assignment.location,
                    "continuous unpacked memory driver requires a single constant element index",
                    frontend::InputDiagnosticKind::Unsupported);
            }
            const auto& target_name = target_symbol->second.name;
            if (inout_managed_signals.count(target_name)) {
                if (!assignment.assignment_pattern.empty()) {
                    throw LoweringError(assignment.location, "assignment patterns cannot drive a bidirectional pin",
                                        frontend::InputDiagnosticKind::Unsupported);
                }
                const auto pin = inout_bindings.find(target_name);
                if (&module != selected || pin == inout_bindings.end() ||
                    lvalue.after_last_token != lvalue.first_token + 1) {
                    throw LoweringError(assignment.location,
                        "bidirectional pin requires a whole-pin continuous driver");
                }
                auto expression = ExpressionParser(unit.tokens, assignment.expression, assignment_signals,
                    assignment_constants, target_symbol->second.width, false, &functions).parse(true);
                lower_inout_assignment(assignment, target_symbol->second, pin->second, std::move(expression));
                return;
            }
            const auto target = signals.find(target_name);
            if (target == signals.end()) {
                throw LoweringError(assignment.location,
                    "continuous assignment target '" + target_name +
                    "' does not resolve to a top-level signal");
            }
            if (target_symbol->second.role == "input" ||
                target->second.role == "input") {
                throw LoweringError(assignment.location,
                    "continuous assignment cannot drive input port '" + target_name + "'");
            }

            const bool has_pattern = !assignment.assignment_pattern.empty() ||
                contains_runtime_pattern(unit.tokens, assignment.expression);
            if (has_pattern && packed_reads == PackedReadEncoding::Product &&
                (target_symbol->second.unpacked_array || target_symbol->second.packed_members.empty())) {
                throw LoweringError(assignment.location,
                    "R0.10 continuous assignment patterns require a packed struct destination",
                    frontend::InputDiagnosticKind::Unsupported);
            }
            const bool plain_field_select = !has_pattern && !target_symbol->second.packed_members.empty() &&
                unit.tokens[lvalue.after_last_token - 1].text == "]";
            const auto struct_pattern =
                (has_pattern || plain_field_select || unpacked_slice_destination(target_symbol->second, unit.tokens, lvalue))
                ? selected_struct_pattern_type(target_symbol->second, unit.tokens, lvalue,
                    assignment_signals, assignment_constants, true, false, plain_field_select) : std::nullopt;
            bool selected_target = false;
            std::uint64_t selected_width = target_symbol->second.width;
            std::uint64_t target_offset = 0;
            auto destination_enum = target_symbol->second.enum_type;
            if (memory) {
                ExpressionParser index_parser(unit.tokens, {lvalue.first_token + 2, lvalue.after_last_token - 1},
                    assignment_signals, assignment_constants, 0, four_state, &functions);
                const auto index = index_parser.parse();
                std::int64_t element = 0;
                try {
                    element = index_parser.evaluate_constant_integer(index);
                } catch (const LoweringError&) {
                    throw LoweringError(index.location, "continuous memory driver index must be a constant",
                        frontend::InputDiagnosticKind::Unsupported);
                }
                if (element < memory->first || element > memory->last) {
                    throw LoweringError(index.location, "continuous memory driver index is outside the declared range");
                }
                selected_target = true;
                selected_width = memory->element_width;
                target_offset = (element - memory->first) * selected_width;
            } else if (struct_pattern && (struct_pattern->rhs_overlap || struct_pattern->unpacked_slice)) {
                selected_target = true;
                selected_width = struct_pattern->rhs_overlap ? struct_pattern->rhs_overlap->width : struct_pattern->width;
                target_offset = static_struct_destination_offset(*struct_pattern, unit.tokens, assignment_signals,
                                                                  assignment_constants, four_state, assignment.location);
                destination_enum.reset();
            } else if (lvalue.after_last_token > lvalue.first_token + 2 &&
                (unit.tokens[lvalue.first_token + 1].text == "." || !target_symbol->second.packed_dimensions.empty() ||
                 contains_indexed_part_select(unit.tokens, lvalue))) {
                const auto field = ExpressionParser(unit.tokens, lvalue, assignment_signals, assignment_constants,
                    0, four_state).parse_packed_destination(nullptr);
                if (field.kind != "select" || field.operands[0].kind != "signal") {
                    throw LoweringError(assignment.location, "continuous packed field requires a constant selection");
                }
                selected_target = true;
                target_offset = std::stoull(field.operands[1].value);
                selected_width = field.width;
                destination_enum = field.enum_type;
            } else if (lvalue.after_last_token != lvalue.first_token + 1) {
                if (lvalue.first_token + 2 >= lvalue.after_last_token ||
                    unit.tokens[lvalue.first_token + 1].text != "[" ||
                    unit.tokens[lvalue.after_last_token - 1].text != "]") {
                    throw LoweringError(assignment.location,
                        "only whole-signal and single constant bit/part-select continuous-assignment targets are supported");
                }
                const auto open = lvalue.first_token + 1;
                std::size_t close = open + 1;
                unsigned int nested_brackets = 1;
                for (; close < lvalue.after_last_token; ++close) {
                    if (unit.tokens[close].text == "[") ++nested_brackets;
                    else if (unit.tokens[close].text == "]" &&
                             --nested_brackets == 0) break;
                }
                if (close != lvalue.after_last_token - 1) {
                    throw LoweringError(assignment.location,
                        "multiple or malformed lvalue selects are outside the current T016 slice");
                }
                for (auto index = open + 1; index < close; ++index) {
                    if (unit.tokens[index].text != ":") continue;
                    if (index + 1 >= close ||
                        std::find_if(unit.tokens.begin() +
                                static_cast<std::ptrdiff_t>(index + 1),
                            unit.tokens.begin() +
                                static_cast<std::ptrdiff_t>(close),
                            [](const frontend::Token& token) {
                                return token.text == ":";
                            }) != unit.tokens.begin() +
                                static_cast<std::ptrdiff_t>(close)) {
                        throw LoweringError(unit.tokens[index].location,
                            "part-select assignment target must have exactly two bounds");
                    }
                    const frontend::ExpressionSpan left_span{open + 1, index};
                    const frontend::ExpressionSpan right_span{index + 1, close};
                    ExpressionParser left_parser(unit.tokens, left_span,
                        assignment_signals, assignment_constants, 32);
                    ExpressionParser right_parser(unit.tokens, right_span,
                        assignment_signals, assignment_constants, 32);
                    const auto left_expression = left_parser.parse();
                    const auto right_expression = right_parser.parse();
                    std::int64_t left_index = 0;
                    std::int64_t right_index = 0;
                    try {
                        left_index = left_parser.evaluate_constant_integer(
                            left_expression);
                        right_index = right_parser.evaluate_constant_integer(
                            right_expression);
                    } catch (const LoweringError&) {
                        throw LoweringError(unit.tokens[index].location,
                            "part-select assignment bounds must resolve to compile-time constants");
                    }
                    if (!target_symbol->second.packed_left_index.has_value() ||
                        !target_symbol->second.packed_right_index.has_value()) {
                        throw LoweringError(assignment.location,
                            "part-select assignment target requires a declared packed vector with known bounds");
                    }
                    const auto declared_left =
                        *target_symbol->second.packed_left_index;
                    const auto declared_right =
                        *target_symbol->second.packed_right_index;
                    const auto minimum_index = std::min(declared_left,
                                                         declared_right);
                    const auto maximum_index = std::max(declared_left,
                                                         declared_right);
                    if (left_index < minimum_index ||
                        left_index > maximum_index ||
                        right_index < minimum_index ||
                        right_index > maximum_index) {
                        throw LoweringError(unit.tokens[index].location,
                            "part-select assignment bounds are outside the declared packed range");
                    }
                    if ((declared_left >= declared_right &&
                         left_index < right_index) ||
                        (declared_left < declared_right &&
                         left_index > right_index)) {
                        throw LoweringError(unit.tokens[index].location,
                            "part-select direction must match the declared packed range");
                    }
                    const auto left_unsigned =
                        static_cast<std::uint64_t>(left_index);
                    const auto right_unsigned =
                        static_cast<std::uint64_t>(right_index);
                    const auto distance = left_index >= right_index
                        ? left_unsigned - right_unsigned
                        : right_unsigned - left_unsigned;
                    if (distance == std::numeric_limits<std::uint64_t>::max()) {
                        throw LoweringError(unit.tokens[index].location,
                            "part-select assignment width overflows the lowering limit");
                    }
                    selected_width = distance + 1;
                    target_offset = declared_left >= declared_right
                        ? right_unsigned -
                              static_cast<std::uint64_t>(declared_right)
                        : static_cast<std::uint64_t>(declared_right) -
                              right_unsigned;
                    if (target_offset >= target_symbol->second.width ||
                        selected_width > target_symbol->second.width -
                            target_offset) {
                        throw LoweringError(unit.tokens[index].location,
                            "part-select assignment does not map inside the packed width");
                    }
                    selected_target = true;
                    break;
                }
                const auto has_part_select = std::any_of(
                    unit.tokens.begin() + static_cast<std::ptrdiff_t>(open + 1),
                    unit.tokens.begin() + static_cast<std::ptrdiff_t>(close),
                    [](const frontend::Token& token) {
                        return token.text == ":";
                    });
                if (has_part_select) {
                    if (!selected_target) {
                        throw LoweringError(assignment.location,
                            "part-select assignment bounds are malformed");
                    }
                } else {
                    if (!target_symbol->second.packed_left_index.has_value() ||
                        !target_symbol->second.packed_right_index.has_value()) {
                        throw LoweringError(assignment.location,
                            "bit-select assignment target requires a declared packed vector with known bounds");
                    }
                    const frontend::ExpressionSpan index_span{open + 1, close};
                    ExpressionParser index_parser(unit.tokens, index_span,
                        assignment_signals, assignment_constants, 32);
                    const auto index_expression = index_parser.parse();
                    std::int64_t declared_index = 0;
                    try {
                        declared_index = index_parser.evaluate_constant_integer(
                            index_expression);
                    } catch (const LoweringError&) {
                        throw LoweringError(index_expression.location,
                            "bit-select assignment index must resolve to a compile-time constant");
                    }
                    const auto declared_left =
                        *target_symbol->second.packed_left_index;
                    const auto declared_right =
                        *target_symbol->second.packed_right_index;
                    if (declared_index < std::min(declared_left, declared_right) ||
                        declared_index > std::max(declared_left, declared_right)) {
                        throw LoweringError(index_expression.location,
                            "bit-select assignment index is outside the declared packed range");
                    }
                    target_offset = declared_left >= declared_right
                        ? static_cast<std::uint64_t>(declared_index) -
                              static_cast<std::uint64_t>(declared_right)
                        : static_cast<std::uint64_t>(declared_right) -
                              static_cast<std::uint64_t>(declared_index);
                    if (target_offset >= target_symbol->second.width) {
                        throw LoweringError(index_expression.location,
                            "bit-select assignment index does not map inside the packed width");
                    }
                    selected_width = 1;
                    selected_target = true;
                }
                if (!selected_target) {
                    throw LoweringError(assignment.location,
                        "unsupported or malformed continuous-assignment target select");
                }
            }

            const bool has_sequential_driver =
                sequential_targets.find(target_name) != sequential_targets.end();
            const bool has_other_module_driver =
                driven_targets.find(target_name) != driven_targets.end();
            if ((!selected_target || selected_width != 0) && (has_sequential_driver || has_other_module_driver)) {
                std::string message;
                if (has_sequential_driver) {
                    message = "continuous assignment conflicts with a sequential driver for '" +
                        target_name + "'";
                } else {
                    const auto driver_kind = driver_kinds.find(target_name);
                    if (driver_kind != driver_kinds.end() &&
                        driver_kind->second == "continuous assignment") {
                        message = "multiple continuous assignments or module drivers drive '" +
                            target_name + "'";
                    } else {
                        const auto kind = driver_kind == driver_kinds.end()
                            ? std::string("existing") : driver_kind->second;
                        message = "continuous assignment conflicts with " + kind +
                            " for '" + target_name + "'";
                    }
                }
                const auto first_driver = driver_locations.find(target_name);
                if (first_driver != driver_locations.end()) {
                    message += "; first driver at " +
                        format_location(first_driver->second);
                }
                message += "; conflicting driver at " +
                    format_location(assignment.location);
                throw LoweringError(assignment.location, message);
            }
            const auto packed_driver = packed_bit_drivers.find(target_name);
            if (!selected_target && packed_driver != packed_bit_drivers.end()) {
                const std::string message = packed_driver->second.has_child
                    ? "continuous assignment conflicts with child output bit-select drivers for '"
                    : "whole-signal and bit-select assignments both drive '";
                throw LoweringError(assignment.location, message + target_name + "'");
            }
            if (selected_target && selected_width != 0 && whole_targets.find(target_name) !=
                    whole_targets.end()) {
                throw LoweringError(assignment.location,
                    "whole-signal and bit-select assignments both drive '" +
                    target_name + "'");
            }
            const auto lower_value = [&](frontend::ExpressionSpan span, std::uint64_t width, bool assign_context = true,
                                         AggregateExpressionTypes* aggregate_types = nullptr) {
                return ExpressionParser(unit.tokens, span, assignment_signals, assignment_constants,
                    width, four_state, &functions).parse(assign_context, aggregate_types);
            };
            auto expression = [&] {
                if (concatenated_value) {
                    const auto overlap = struct_pattern ? struct_pattern->rhs_overlap : std::nullopt;
                    const auto width = overlap ? struct_pattern->width :
                        (selected_target ? selected_width : target_symbol->second.width);
                    if (concatenated_value->width != width) {
                        throw LoweringError(assignment.location,
                            "concatenated continuous-assignment slice width does not match its destination");
                    }
                    if (overlap && overlap->width != 0)
                        return process_slice(*concatenated_value, overlap->offset, overlap->width, assignment.location);
                    return *concatenated_value;
                }
                if (!selected_target && !target_symbol->second.packed_members.empty() &&
                    target_symbol->second.packed_dimensions.empty() &&
                    has_pattern) {
                    const auto* pattern = assignment.assignment_pattern.empty() ? nullptr : &assignment.assignment_pattern;
                    return lower_struct_assignment(unit.tokens, assignment.expression, target_symbol->second.packed_members,
                        target_symbol->second.width, target_symbol->second.is_signed, pattern,
                        assignment_signals, assignment_constants, lower_value);
                }
                if (selected_target && struct_pattern) {
                    if (plain_field_select && struct_pattern->members.empty() && struct_pattern->rhs_overlap) {
                        const auto& overlap = *struct_pattern->rhs_overlap;
                        auto value = resize_assignment(
                            lower_value(assignment.expression, struct_pattern->width), struct_pattern->width, false);
                        return overlap.width ? process_slice(value, overlap.offset, overlap.width, assignment.location)
                                             : value;
                    }
                    auto value = lower_selected_struct_assignment(*struct_pattern, unit.tokens, assignment.expression,
                        assignment.assignment_pattern, struct_pattern->rhs_overlap ? struct_pattern->width : selected_width,
                        assignment_signals, assignment_constants, lower_value, four_state, &functions);
                    if (struct_pattern->rhs_overlap && selected_width != 0)
                        return process_slice(value, struct_pattern->rhs_overlap->offset, selected_width, assignment.location);
                    return value;
                }
                if (!selected_target && target_symbol->second.unpacked_array &&
                    !target_symbol->second.packed_members.empty()) {
                    return lower_unpacked_struct_array_assignment(target_symbol->second, unit.tokens, assignment.expression,
                        assignment.assignment_pattern, assignment.location, assignment_signals, assignment_constants,
                        lower_value, four_state, &functions, nullptr, nullptr);
                }
                if (has_pattern) {
                    if (assignment.assignment_pattern.empty() && target_symbol->second.unpacked_array) {
                        throw LoweringError(assignment.location, "unpacked array requires a direct assignment pattern",
                                            frontend::InputDiagnosticKind::Unsupported);
                    }
                    return lower_array_pattern_assignment(unit.tokens, target_symbol->second,
                        lvalue.after_last_token == lvalue.first_token + 1, assignment.expression,
                        assignment.assignment_pattern, assignment.location, assignment_signals, assignment_constants, lower_value);
                }
                if (target_symbol->second.unpacked_array && !selected_target) {
                    return lower_whole_array_value(target_symbol->second, unit.tokens, assignment.expression,
                        assignment_signals, assignment_constants, assignment.location, four_state, &functions);
                }
                return lower_value(assignment.expression, selected_target ? selected_width : target_symbol->second.width);
            }();
            if (selected_target && selected_width == 0) return;
            if (assignment.assignment_pattern.empty() && target_key != target_name &&
                destination_enum && expression.enum_type != destination_enum) {
                throw LoweringError(assignment.location, "enum assignment requires a value of the same enum type");
            }
            const auto rewrite_module_signal_aliases =
                [&](const auto& self, TypedExpression& node) -> void {
                    if (node.kind == "signal") {
                        const auto expression_alias =
                            module_expression_aliases.find(node.value);
                        if (expression_alias != module_expression_aliases.end()) {
                            auto actual = expression_alias->second;
                            convert_context_operand(actual, node.width, node.is_signed);
                            node = std::move(actual);
                            return;
                        }
                        const auto alias = assignment_signals.find(node.value);
                        if (alias != assignment_signals.end()) {
                            node.value = alias->second.name;
                            if (alias->second.role == "hierarchical_port")
                                hierarchical_ports_read.insert(node.value);
                        }
                    }
                    for (auto& operand : node.operands) {
                        self(self, operand);
                    }
                };
            rewrite_module_signal_aliases(rewrite_module_signal_aliases,
                                           expression);
            expression = resize_assignment(std::move(expression),
                selected_target ? selected_width : target_symbol->second.width,
                !selected_target && target_symbol->second.is_signed);

            if (selected_target) {
                auto [drivers, inserted] = packed_bit_drivers.try_emplace(
                    target_name, PackedBitDrivers{target_symbol->second.width,
                        std::vector<std::optional<TypedExpression>>(
                            static_cast<std::size_t>(target_symbol->second.width)),
                        {}, assignment.location});
                (void)inserted;
                auto [source_locations, locations_inserted] =
                    bit_driver_source_locations.try_emplace(target_name,
                        static_cast<std::size_t>(target_symbol->second.width));
                (void)locations_inserted;
                for (std::uint64_t bit = 0; bit < selected_width; ++bit) {
                    const auto packed_offset = target_offset + bit;
                    const auto packed_index =
                        static_cast<std::size_t>(packed_offset);
                    auto& driver = drivers->second.bits[packed_index];
                    if (!drivers->second.reserved_bits.insert(packed_offset).second) {
                        std::string message =
                            "multiple continuous assignments drive packed bit offset " +
                            std::to_string(packed_offset) + " of '" + target_name + "'";
                        const auto& first_driver =
                            source_locations->second[packed_index];
                        if (first_driver.has_value()) {
                            message += "; first driver at " +
                                format_location(*first_driver);
                        }
                        message += "; conflicting driver at " +
                            format_location(assignment.location);
                        throw LoweringError(assignment.location, message);
                    }
                    source_locations->second[packed_index] = assignment.location;
                    if (selected_width == 1) {
                        driver = std::move(expression);
                    } else {
                        TypedExpression source_offset{"constant",
                            std::to_string(bit), 32, false,
                            assignment.location, {}};
                        driver = TypedExpression{"select", "bit", 1, false,
                            assignment.location, {expression,
                                                  std::move(source_offset)}};
                    }
                }
                return;
            }

            driven_targets.insert(target_name);
            driver_locations.emplace(target_name, assignment.location);
            driver_kinds.emplace(target_name, "continuous assignment");
            whole_targets.insert(target_name);
            result.combinational_equations.push_back(TIREquation{
                target_name, target_symbol->second.width, std::move(expression),
                assignment.location});
        };

        const auto lower_assignment_group = [&](const frontend::ContinuousAssignmentSyntax& assignment,
                const std::map<std::string, TIRConstant>& assignment_constants,
                const std::map<std::string, TIRSignal>& assignment_signals,
                std::string_view generate_path) {
            const SubprogramScope functions{module.functions, module.tasks, module_constants, {},
                dynamic_packed_reads, dynamic_packed_reads ? &module_signals : nullptr,
                packed_reads, &module_generated_functions, generate_path, {}, false, elaborated.loop_expansion_nodes};
            if (assignment.concatenated_targets.empty()) {
                lower_assignment(assignment, assignment_constants, assignment_signals, functions);
                return;
            }
            if (!assignment.assignment_pattern.empty()) {
                throw LoweringError(assignment.location,
                    "assignment patterns cannot be combined with concatenated continuous-assignment targets",
                    frontend::InputDiagnosticKind::Unsupported);
            }
            std::vector<std::uint64_t> destination_widths;
            destination_widths.reserve(assignment.concatenated_targets.size());
            std::uint64_t total_width = 0;
            for (const auto span : assignment.concatenated_targets) {
                if (span.first_token >= span.after_last_token || span.first_token >= unit.tokens.size() ||
                    unit.tokens[span.first_token].kind != frontend::TokenKind::Identifier) {
                    throw LoweringError(assignment.location, "concatenated target must name a declared packed signal");
                }
                const auto signal = assignment_signals.find(unit.tokens[span.first_token].text);
                if (signal == assignment_signals.end() || signal->second.unpacked_memory ||
                    signal->second.unpacked_array) {
                    throw LoweringError(unit.tokens[span.first_token].location,
                        "concatenated target must name a declared packed signal");
                }
                std::uint64_t width = signal->second.width;
                const auto slice = selected_struct_pattern_type(signal->second, unit.tokens, span,
                                                                 assignment_signals, assignment_constants, true, false, true);
                if (slice && slice->rhs_overlap) {
                    width = slice->width;
                } else if (span.after_last_token != span.first_token + 1) {
                    const auto destination = ExpressionParser(unit.tokens, span, assignment_signals,
                        assignment_constants, 0, four_state).parse_packed_destination(nullptr);
                    if (destination.kind != "select" || destination.operands.empty() ||
                        destination.operands.front().kind != "signal") {
                        throw LoweringError(destination.location,
                            "concatenated target requires a whole signal or a constant packed select");
                    }
                    width = destination.width;
                }
                if (width == 0 || width > PackedValue::max_width - total_width) {
                    throw LoweringError(assignment.location,
                        "concatenated assignment width exceeds the packed profile limit");
                }
                total_width += width;
                destination_widths.push_back(width);
            }
            auto source = ExpressionParser(unit.tokens, assignment.expression, assignment_signals,
                assignment_constants, total_width, four_state, &functions).parse(true);
            if (source.width < total_width) {
                source = resize_assignment(std::move(source), total_width, false);
            }
            std::uint64_t source_offset = 0;
            for (std::size_t reverse = assignment.concatenated_targets.size(); reverse != 0; --reverse) {
                const auto index = reverse - 1;
                const auto width = destination_widths[index];
                TypedExpression offset{"constant", std::to_string(source_offset), 32, false,
                    assignment.location, {}};
                TypedExpression part{"select", "part", width, false, assignment.location,
                    {source, std::move(offset)}};
                auto split = assignment;
                split.lvalue = assignment.concatenated_targets[index];
                split.concatenated_targets.clear();
                lower_assignment(split, assignment_constants, assignment_signals, functions, &part);
                source_offset += width;
            }
        };

        for (const auto& assignment : module.continuous_assignments) {
            lower_assignment_group(assignment, module_constants, module_signals, {});
        }
        for (const auto& scope : module_generate_scopes) {
            if (scope.kind != "assignment") continue;
            const auto* assignment = scope.statement_token
                ? find_generated_assignment(module.generate_items, *scope.statement_token) : nullptr;
            if (assignment == nullptr) {
                throw LoweringError(scope.location,
                    "active generated continuous assignment could not be mapped to source syntax");
            }
            auto [assignment_signals, assignment_constants] = generated_symbols(
                scope.path, scope.genvar_values, scope.scoped_constants, scope.location,
                module_generate_scopes, module_signals, module_constants);
            lower_assignment_group(*assignment, assignment_constants, assignment_signals, scope.path);
        }
    };
    auto assignment_read_symbols = hierarchical_read_signals;
    if (!assignment_read_symbols.empty()) assignment_read_symbols.insert(signals.begin(), signals.end());
    lower_module_assignments(*selected, *selected_unit,
        assignment_read_symbols.empty() ? signals : assignment_read_symbols, constants, {},
        elaborated.top.generate_scopes, top_generated_functions);
    if (!hierarchical_read_signals.empty()) {
        const auto collect_port_reads = [&](const auto& self, const TypedExpression& expression) -> void {
            if (expression.kind == "signal" && expression.value.find('.') != std::string::npos) {
                const auto signal = hierarchical_read_signals.find(expression.value);
                if (signal != hierarchical_read_signals.end() && signal->second.role == "hierarchical_port")
                    hierarchical_ports_read.insert(expression.value);
            }
            for (const auto& operand : expression.operands) self(self, operand);
        };
        for (const auto& equation : result.combinational_equations)
            collect_port_reads(collect_port_reads, equation.expression);
        for (const auto& equation : result.next_state_equations)
            collect_port_reads(collect_port_reads, equation.expression);
        for (const auto& entry : packed_bit_drivers)
            for (const auto& bit : entry.second.bits)
                if (bit) collect_port_reads(collect_port_reads, *bit);
    }
    HierarchyReferences local_port_bindings;
    if (!references && !hierarchical_ports_read.empty()) references = &local_port_bindings;

    for (const auto& [name, binding] : inout_bindings) {
        const auto& pin = signals.at(name);
        const auto& location = pin.location;
        if (!binding.has_assignment) {
            result.combinational_equations.push_back({binding.drive_enable, 1,
                {"literal", "1'b0", 1, false, location, {}}, location});
            result.combinational_equations.push_back({binding.drive_data, pin.width,
                {"constant", "0", pin.width, false, location, {}}, location});
        }
        const auto signal = [&](const std::string& symbol) {
            return TypedExpression{"signal", symbol, signals.at(symbol).width, false, location, {}};
        };
        const auto bitwise = [&](const char* op, TypedExpression left, TypedExpression right) {
            return TypedExpression{"binary", op, pin.width, false, location,
                {std::move(left), std::move(right)}};
        };
        const auto local = signal(binding.drive_data);
        const auto external = signal(binding.external_data);
        const auto active = signal(binding.external_mask);
        const auto unknown = signal(binding.unresolved);
        const TypedExpression inactive{"unary", "~", pin.width, false, location, {active}};
        // When both drivers agree, the bit is known. Floating and conflicting
        // bits use the corresponding unconstrained input bit.
        auto both = bitwise("|", bitwise("&", local, external),
            bitwise("&", unknown, bitwise("^", local, external)));
        auto driven = bitwise("|", bitwise("&", std::move(both), active), bitwise("&", local, inactive));
        auto released = bitwise("|", bitwise("&", external, active), bitwise("&", unknown, inactive));
        result.combinational_equations.push_back({name, pin.width,
            {"conditional", "?:", pin.width, false, location,
                {signal(binding.drive_enable), std::move(driven), std::move(released)}}, location});
        driven_targets.insert(name);
    }

    std::set<std::string> declared_packed_signals;
    if (event_bindings && elaborated.allow_undriven_packed) {
        for (const auto& port : selected->ports) declared_packed_signals.insert(port.name);
        for (const auto& signal : selected->signals) {
            if (!signal.implicit_wire) declared_packed_signals.insert(signal.name);
        }
        for (const auto& scope : elaborated.top.generate_scopes) {
            if (scope.declared_signal) declared_packed_signals.insert(scope.declared_signal->name);
        }
    }
    std::size_t next_array_element = 0;
    const auto emit_packed_driver = [&](const std::string& target_name, PackedBitDrivers& drivers) {
        const auto missing = std::find_if(drivers.bits.begin(),
            drivers.bits.end(), [](const auto& bit) { return !bit.has_value(); });
        const bool has_unbound_driver = std::any_of(drivers.reserved_bits.begin(), drivers.reserved_bits.end(),
            [&](const auto bit) { return !drivers.bits.at(static_cast<std::size_t>(bit)); });
        if (missing != drivers.bits.end() && (!declared_packed_signals.count(target_name) || has_unbound_driver)) {
            const auto missing_offset = static_cast<std::uint64_t>(
                std::distance(drivers.bits.begin(), missing));
            throw LoweringError(drivers.location,
                std::string(drivers.has_child ? "child output bit-select connections do not cover every bit of '" :
                            "bit-select assignments do not cover every bit of '") +
                target_name + "'; missing packed bit offset " +
                std::to_string(missing_offset));
        }
        const auto signal = signals.find(target_name);
        if (signal == signals.end() || signal->second.role == "input" ||
            sequential_targets.find(target_name) != sequential_targets.end() ||
            !driven_targets.insert(target_name).second) {
            throw LoweringError(drivers.location,
                "child output bit-select connections have an invalid or multiply driven target '" +
                target_name + "'");
        }
        std::vector<TypedExpression> operands;
        operands.reserve(drivers.bits.size());
        for (auto end = drivers.bits.size(); end != 0;) {
            if (drivers.bits[end - 1]) {
                operands.push_back(std::move(drivers.bits[--end].value()));
                continue;
            }
            auto first = end - 1;
            while (first && !drivers.bits[first - 1]) --first;
            const auto& location = signal->second.location;
            operands.push_back(TypedExpression{"undriven_packed", target_name, end - first, false, location,
                {{"constant", std::to_string(first), 32, false, location, {}}}});
            end = first;
        }
        // Keep individual continuous array elements in the dependency graph
        // when the assignments read earlier elements of the same array.
        const auto reads_target = [&](const auto& self, const TypedExpression& node) -> bool {
            return (node.kind == "signal" && node.value == target_name) ||
                std::any_of(node.operands.begin(), node.operands.end(),
                    [&](const auto& operand) { return self(self, operand); });
        };
        if (signal->second.unpacked_array && !signal->second.packed_dimensions.empty() &&
            missing == drivers.bits.end() &&
            std::any_of(operands.begin(), operands.end(), [&](const auto& node) { return reads_target(reads_target, node); })) {
            const auto count = frontend::packed_extent(signal->second.packed_dimensions.front().bounds);
            if (count == 0 || count > operands.size() || operands.size() % count != 0) {
                throw LoweringError(drivers.location, "invalid unpacked array element layout");
            }
            const auto stride = operands.size() / count;
            std::vector<TypedExpression> elements;
            elements.reserve(count);
            for (std::size_t element = 0; element < count; ++element) {
                std::string name;
                do {
                    name = "__q3a_array_element_" + std::to_string(next_array_element++);
                } while (signals.count(name) || constants.count(name));
                result.signals.emplace_back(name, stride, false, "internal", drivers.location);
                elements.push_back(TypedExpression{"signal", name, stride, false, drivers.location, {}});
            }
            const auto replace_element_read = [&](const auto& self, TypedExpression& node) -> void {
                if (node.kind == "select" && node.operands.size() == 2 &&
                    node.operands[0].kind == "signal" && node.operands[0].value == target_name &&
                    node.operands[1].kind == "constant") {
                    const auto& value = node.operands[1].value;
                    std::size_t offset = 0;
                    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), offset);
                    if (parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size() &&
                        offset / stride < count && node.width <= stride - offset % stride) {
                        node.operands[0] = elements[offset / stride];
                        node.operands[1].value = std::to_string(offset % stride);
                        return;
                    }
                }
                for (auto& operand : node.operands) self(self, operand);
            };
            for (std::size_t element = count; element-- != 0;) {
                const auto first = operands.begin() + (count - 1 - element) * stride;
                std::vector<TypedExpression> bits(std::make_move_iterator(first),
                                                  std::make_move_iterator(first + stride));
                for (auto& bit : bits) replace_element_read(replace_element_read, bit);
                auto element_value = stride == 1 ? std::move(bits.front()) :
                    TypedExpression{"concatenation", "{}", stride, false, drivers.location, std::move(bits)};
                result.combinational_equations.push_back(
                    {elements[element].value, stride, std::move(element_value), drivers.location});
            }
            operands.assign(elements.rbegin(), elements.rend());
        }
        auto expression = operands.size() == 1
            ? std::move(operands.front())
            : TypedExpression{"concatenation", "{}",
                signal->second.width, false,
                drivers.location, std::move(operands)};
        result.combinational_equations.push_back(TIREquation{
            target_name, signal->second.width, std::move(expression),
            drivers.location});
    };

    const auto capture_child_output_bit_bindings =
        [&](const std::map<std::string, ChildOutputBitBinding>& bindings) {
        for (const auto& [formal_name, binding] : bindings) {
            (void)formal_name;
            const auto target = signals.find(binding.target_signal);
            if (target == signals.end()) {
                throw LoweringError(binding.location,
                    "child output bit-select parent signal disappeared during lowering");
            }
            const auto packed_proxy = packed_bit_drivers.find(binding.proxy_signal);
            if (packed_proxy != packed_bit_drivers.end()) {
                emit_packed_driver(packed_proxy->first, packed_proxy->second);
                packed_bit_drivers.erase(packed_proxy);
            }
            const bool sequential_proxy = sequential_targets.find(
                binding.proxy_signal) != sequential_targets.end();
            TypedExpression driver_expression;
            if (sequential_proxy) {
                const auto proxy = signals.find(binding.proxy_signal);
                const auto state_driver = std::find_if(
                    result.next_state_equations.begin(),
                    result.next_state_equations.end(),
                    [&](const TIREquation& equation) {
                        return equation.target == binding.proxy_signal;
                    });
                if (proxy == signals.end() || proxy->second.role != "state" ||
                    proxy->second.width != binding.slice_width ||
                    state_driver == result.next_state_equations.end() ||
                    state_driver->target_width != binding.slice_width ||
                    state_driver->expression.width != binding.slice_width ||
                    std::find_if(std::next(state_driver),
                        result.next_state_equations.end(),
                        [&](const TIREquation& equation) {
                            return equation.target == binding.proxy_signal;
                        }) != result.next_state_equations.end()) {
                    throw LoweringError(binding.location,
                        "sequential child output bit-select proxy must have exactly one one-bit next-state driver");
                }
                driver_expression = TypedExpression{"signal",
                    binding.proxy_signal, proxy->second.width,
                    proxy->second.is_signed, binding.location, {}};
            } else {
                auto driver = std::find_if(result.combinational_equations.begin(),
                    result.combinational_equations.end(),
                    [&](const TIREquation& equation) {
                        return equation.target == binding.proxy_signal;
                    });
                if (driver == result.combinational_equations.end()) {
                    throw LoweringError(binding.location,
                        "child output bit-select proxy has no combinational driver");
                }
                if (std::find_if(std::next(driver), result.combinational_equations.end(),
                        [&](const TIREquation& equation) {
                            return equation.target == binding.proxy_signal;
                        }) != result.combinational_equations.end()) {
                    throw LoweringError(binding.location,
                        "child output bit-select proxy has multiple combinational drivers");
                }
                if (driver->target_width != binding.slice_width ||
                    driver->expression.width != binding.slice_width) {
                    throw LoweringError(binding.location,
                        "child output select proxy driver width must match the connected slice width");
                }
            const auto replace_proxy = [&](const auto& self,
                    TypedExpression& expression) -> void {
                if (expression.kind == "signal" &&
                    expression.value == binding.proxy_signal) {
                    TypedExpression parent_signal{"signal",
                        binding.target_signal, target->second.width,
                        target->second.is_signed, binding.location, {}};
                    TypedExpression offset{"constant",
                        std::to_string(binding.target_offset), 32, false,
                        binding.location, {}};
                    expression = TypedExpression{"select",
                        binding.slice_width == 1 ? "bit" : "part",
                        binding.slice_width, false,
                        binding.location, {std::move(parent_signal),
                                           std::move(offset)}};
                    return;
                }
                for (auto& operand : expression.operands) {
                    self(self, operand);
                }
            };
            driver_expression = std::move(driver->expression);
            result.combinational_equations.erase(driver);
            replace_proxy(replace_proxy, driver_expression);
            for (auto& equation : result.combinational_equations) {
                replace_proxy(replace_proxy, equation.expression);
            }
            for (auto& equation : result.next_state_equations) {
                replace_proxy(replace_proxy, equation.expression);
            }
            for (auto& property : result.properties) {
                const auto replace_sequence_proxy = [&](TIRSequence& sequence) {
                    for (auto& term : sequence.terms) {
                        replace_proxy(replace_proxy, term.predicate);
                    }
                    for (auto& transition : sequence.automaton.transitions) {
                        replace_proxy(replace_proxy, transition.predicate);
                    }
                };
                replace_sequence_proxy(property.antecedent);
                if (property.consequent)
                    replace_sequence_proxy(*property.consequent);
            }
            if (references) {
                for (auto& entry : *references) {
                    auto& reference = entry.second;
                    replace_proxy(replace_proxy, reference.expression);
                    reference.expression.is_signed = reference.signal.is_signed;
                }
            }
            for (auto& [target_name, target_drivers] :
                    packed_bit_drivers) {
                (void)target_name;
                for (auto& bit : target_drivers.bits) {
                    if (bit.has_value()) replace_proxy(replace_proxy, *bit);
                }
            }

            driven_targets.erase(binding.proxy_signal);
            signals.erase(binding.proxy_signal);
            result.signals.erase(std::remove_if(result.signals.begin(),
                result.signals.end(), [&](const TIRSignal& signal) {
                    return signal.name == binding.proxy_signal;
                }), result.signals.end());
            }
            auto target_drivers = packed_bit_drivers.find(
                binding.target_signal);
            if (target_drivers == packed_bit_drivers.end() ||
                binding.target_offset >= target_drivers->second.bits.size() ||
                binding.slice_width > target_drivers->second.bits.size() -
                    binding.target_offset ||
                binding.slice_width != driver_expression.width) {
                throw LoweringError(binding.location,
                    "child output select driver slots do not match the connected slice");
            }
            for (std::uint64_t lane = 0; lane < binding.slice_width; ++lane) {
                const auto target_offset = binding.target_offset + lane;
                auto& bit = target_drivers->second.bits[
                    static_cast<std::size_t>(target_offset)];
                if (bit.has_value()) {
                    throw LoweringError(binding.location,
                        "multiple child output connections drive packed bit offset " +
                        std::to_string(target_offset) + " of '" +
                        binding.target_signal + "'");
                }
                if (binding.slice_width == 1) {
                    bit = driver_expression;
                } else {
                    TypedExpression source_offset{"constant",
                        std::to_string(lane), 32, false,
                        binding.location, {}};
                    bit = TypedExpression{"select", "bit", 1, false,
                        binding.location, {driver_expression,
                                           std::move(source_offset)}};
                }
            }
        }
    };

    struct ParentOutputSelection {
        bool whole_signal = false;
        std::uint64_t target_offset = 0;
        std::uint64_t width = 0;
        std::uint64_t requested_width = 0;
        std::uint64_t source_offset = 0;

        std::uint64_t source_width() const { return requested_width ? requested_width : width; }
    };
    const auto resolve_output_actual_selection =
        [&](const std::vector<frontend::Token>& tokens,
            const frontend::ExpressionSpan& actual_span,
            const TIRSignal& parent_signal,
            std::optional<std::uint64_t> formal_width,
            const std::map<std::string, TIRSignal>& actual_signals,
            const std::map<std::string, TIRConstant>& actual_constants,
            const frontend::SourceLocation& location,
            const std::string& context) -> ParentOutputSelection {
        if (actual_span.first_token >= actual_span.after_last_token ||
            actual_span.after_last_token > tokens.size() ||
            tokens[actual_span.first_token].kind !=
                frontend::TokenKind::Identifier) {
            throw LoweringError(location,
                context + " must be a whole signal, constant bit-select, or constant part-select");
        }
        if (actual_span.after_last_token == actual_span.first_token + 1) {
            if (formal_width && parent_signal.width != *formal_width) {
                throw LoweringError(location,
                    "hierarchy output width does not exactly match formal port width");
            }
            return ParentOutputSelection{true, 0, parent_signal.width};
        }
        const auto slice = selected_struct_pattern_type(parent_signal, tokens, actual_span,
                                                        actual_signals, actual_constants, true, false, true);
        if (slice && slice->rhs_overlap) {
            if (formal_width && slice->width != *formal_width) {
                throw LoweringError(location, context + " requires a constant selection of the exact formal port width");
            }
            const auto& overlap = *slice->rhs_overlap;
            const auto offset = static_struct_destination_offset(*slice, tokens, actual_signals,
                                                                 actual_constants, four_state, location);
            return ParentOutputSelection{false, offset, overlap.width, slice->width, overlap.offset};
        }
        if (!parent_signal.packed_dimensions.empty() || tokens[actual_span.first_token + 1].text == "." ||
            contains_indexed_part_select(tokens, actual_span)) {
            const auto selected = ExpressionParser(tokens, actual_span, actual_signals, actual_constants, 0).parse();
            if (selected.kind != "select" || selected.operands.front().kind != "signal" ||
                (formal_width && selected.width != *formal_width)) {
                throw LoweringError(location, context + " requires a constant selection of the exact formal port width");
            }
            return ParentOutputSelection{false, std::stoull(selected.operands[1].value), selected.width};
        }
        if (actual_span.first_token + 3 > actual_span.after_last_token ||
            tokens[actual_span.first_token + 1].text != "[" ||
            tokens[actual_span.after_last_token - 1].text != "]") {
            throw LoweringError(location,
                context + " must be a whole signal, constant bit-select, or constant part-select");
        }
        if (!parent_signal.packed_left_index.has_value() ||
            !parent_signal.packed_right_index.has_value()) {
            throw LoweringError(location,
                "child output select actual requires a packed parent signal with known bounds");
        }
        const auto open = actual_span.first_token + 1;
        const auto close = actual_span.after_last_token - 1;
        std::optional<std::size_t> colon;
        for (auto index = open + 1; index < close; ++index) {
            if (tokens[index].text == "[") {
                throw LoweringError(tokens[index].location,
                    context + " does not support nested selects");
            }
            if (tokens[index].text == ":") {
                if (colon.has_value()) {
                    throw LoweringError(tokens[index].location,
                        context + " part-select must contain exactly two bounds");
                }
                colon = index;
            }
        }
        const auto evaluate_bound = [&](frontend::ExpressionSpan bound_span,
                                        const std::string& bound_kind) {
            if (bound_span.first_token >= bound_span.after_last_token) {
                throw LoweringError(location,
                    context + " " + bound_kind + " cannot be empty");
            }
            ExpressionParser parser(tokens, bound_span, signals,
                                    actual_constants, 32);
            const auto expression = parser.parse();
            try {
                return parser.evaluate_constant_integer(expression);
            } catch (const LoweringError&) {
                throw LoweringError(expression.location,
                    context + " " + bound_kind +
                    " must resolve to a compile-time constant");
            }
        };
        if (!colon && formal_width && *formal_width != 1) {
            throw LoweringError(location,
                context + " bit-select requires a one-bit formal output port");
        }
        const auto left = evaluate_bound({open + 1, colon.value_or(close)},
            colon ? "left part-select bound" : "bit-select index");
        std::optional<std::int64_t> right;
        if (colon) right = evaluate_bound({*colon + 1, close}, "right part-select bound");

        frontend::PackedSelection selection{};
        try {
            selection = frontend::resolve_packed_select(
                {*parent_signal.packed_left_index, *parent_signal.packed_right_index},
                parent_signal.width, left, right);
        } catch (const std::invalid_argument& error) {
            throw LoweringError(location, context + ": " + error.what());
        }
        if (formal_width && selection.width != *formal_width) {
            throw LoweringError(location,
                context + " width " + std::to_string(selection.width) +
                " does not match formal port width " + std::to_string(*formal_width));
        }
        return ParentOutputSelection{false, selection.offset, selection.width};
    };

    const auto connect_output_slice = [&](const TIRSignal& signal, const ParentOutputSelection& selection,
            const TypedExpression& source, std::uint64_t source_offset, const frontend::SourceLocation& location,
            const char* description) {
        if (selection.width == 0) return;
        auto [drivers, inserted] = packed_bit_drivers.try_emplace(signal.name,
            PackedBitDrivers{signal.width, {}, {}, location});
        if (inserted) drivers->second.bits.resize(static_cast<std::size_t>(signal.width));
        drivers->second.has_child = true;
        for (std::uint64_t lane = 0; lane < selection.width; ++lane) {
            const auto offset = selection.target_offset + lane;
            if (!drivers->second.reserved_bits.insert(offset).second) {
                throw LoweringError(location, "multiple drivers drive packed bit offset " + std::to_string(offset) +
                    " of '" + signal.name + "' in " + description);
            }
            drivers->second.bits.at(static_cast<std::size_t>(offset)) =
                process_slice(source, source_offset + selection.source_offset + lane, 1, location);
        }
    };

    const auto connect_concatenated_output = [&](const std::vector<frontend::Token>& tokens,
            const frontend::PortConnectionSyntax& connection,
            const elaboration::TypedSignal& formal, const TIRSignal& proxy,
            const std::map<std::string, TIRSignal>& actual_signals,
            const std::map<std::string, TIRConstant>& actual_constants,
            const std::set<std::string>& whole_outputs) {
        struct Destination {
            const TIRSignal* signal;
            ParentOutputSelection selection;
            frontend::SourceLocation location;
        };
        std::vector<Destination> destinations;
        std::uint64_t width = 0;
        const auto end = connection.actual.after_last_token;
        auto cursor = connection.actual.first_token;
        const auto collect = [&](const auto& self, std::size_t nesting) -> void {
            if (cursor == end || nesting > 128) {
                throw LoweringError(connection.location, "invalid or excessively nested child output concatenation");
            }
            if (tokens[cursor].text == "{") {
                do {
                    ++cursor;
                    self(self, nesting + 1);
                } while (cursor < end && tokens[cursor].text == ",");
                if (cursor == end || tokens[cursor].text != "}") {
                    throw LoweringError(connection.location, "expected '}' in child output concatenation");
                }
                ++cursor;
                return;
            }
            const auto first = cursor;
            const auto& token = tokens[first];
            if (token.kind != frontend::TokenKind::Identifier) {
                throw LoweringError(token.location,
                    "child output concatenation requires writable signals or constant packed selects");
            }
            std::size_t depth = 0;
            do {
                const auto& text = tokens[cursor].text;
                if (depth == 0 && (text == "," || text == "}")) break;
                if (text == "(" || text == "[" || text == "{") ++depth;
                if (text == ")" || text == "]" || text == "}") {
                    if (depth == 0) break;
                    --depth;
                }
                ++cursor;
            } while (cursor < end);

            const auto target = actual_signals.find(token.text);
            if (target == actual_signals.end() ||
                target->second.role == "input" || target->second.unpacked_memory ||
                inout_managed_signals.count(target->second.name)) {
                throw LoweringError(token.location,
                    "child output concatenation requires a writable packed signal: '" + token.text + "'");
            }
            auto name_end = first;
            const auto designator = frontend::read_packed_designator(tokens, name_end, cursor);
            const auto member = designator == token.text ? target->second.packed_members.end() :
                target->second.packed_members.find(designator.substr(token.text.size() + 1));
            if (target->second.enum_type ||
                (member != target->second.packed_members.end() && member->second.enum_type)) {
                throw LoweringError(token.location,
                    "enum output connection requires a whole destination of the same enum type");
            }
            const auto selection = resolve_output_actual_selection(tokens, {first, cursor}, target->second,
                std::nullopt, actual_signals, actual_constants, token.location, "child output concatenation element");
            if (selection.width != 0 && (driven_targets.count(target->second.name) ||
                sequential_targets.count(target->second.name) || whole_outputs.count(target->second.name))) {
                throw LoweringError(token.location,
                    "whole-signal driver conflicts with child output concatenation for '" + token.text + "'");
            }
            if (selection.source_width() > formal.width - width) {
                throw LoweringError(token.location,
                    "child output concatenation width exceeds formal port width; exact widths are required");
            }
            width += selection.source_width();
            destinations.push_back({&target->second, selection, token.location});
        };
        collect(collect, 0);
        if (cursor != end || width != formal.width) {
            throw LoweringError(connection.location,
                "child output concatenation must consume the complete actual with an exact formal port width");
        }

        const TypedExpression source{"signal", proxy.name, proxy.width, proxy.is_signed, proxy.location, {}};
        std::uint64_t source_offset = 0;
        for (auto element = destinations.rbegin(); element != destinations.rend(); ++element) {
            connect_output_slice(*element->signal, element->selection, source, source_offset,
                                 element->location, "child output concatenation");
            source_offset += element->selection.source_width();
        }
    };

    for (const auto& instance : elaborated.top.instances) {
        if (checkpoint) checkpoint();
        const auto& connection_unit = instance.binding
            ? source_units.at(instance.binding->source_unit) : *selected_unit;
        const auto* syntax_instance = instance.binding
            ? &connection_unit.binds.at(instance.binding->directive).instance
            : find_source_instance(*selected, instance.location);
        const auto& connection_tokens = connection_unit.tokens;
        if (syntax_instance == nullptr ||
            syntax_instance->module_type != instance.module_type) {
            throw LoweringError(selected->location,
                "T016 hierarchy lowering could not map an elaborated instance to its source syntax");
        }
        const auto separator = instance.instance_name.rfind('.');
        const auto instance_scope = instance.instance_name.substr(0, separator == std::string::npos ? 0 : separator);
        const auto [instance_input_signals, instance_constants] = generated_symbols(
            instance_scope, instance.generate_variables, instance.scoped_constants, instance.location,
            elaborated.top.generate_scopes, signals, constants);

        const frontend::ParsedModule* child_module = nullptr;
        const frontend::SyntaxUnit* child_unit = nullptr;
        for (const auto& unit : source_units) {
            for (const auto& candidate : unit.modules) {
                if (candidate.name == instance.module_type) {
                    if (child_module != nullptr) {
                        throw LoweringError(syntax_instance->location,
                            "child module name is ambiguous across source units");
                    }
                    child_module = &candidate;
                    child_unit = &unit;
                }
            }
        }
        if (child_module == nullptr || child_unit == nullptr) {
            throw LoweringError(syntax_instance->location,
                "T016 hierarchy source module cannot be resolved");
        }
        std::map<std::string, TypedExpression> four_state_defaults;
        if (four_state) {
            std::map<std::string, TIRConstant> default_constants;
            const auto collect_default_constants = [&](const auto& values, const char* kind) {
                for (const auto& value : values) {
                    default_constants.emplace(value.name, TIRConstant{value.name, kind, value.value,
                        value.width, value.is_signed, value.location, value.packed_bounds, value.wide_value,
                        value.packed_members, value.packed_dimensions, value.unpacked_array, value.enum_type,
                        value.array_elements});
                }
            };
            for (std::size_t i = 0; i < child_module->ports.size(); ++i) {
                const auto& port = child_module->ports[i];
                if (!frontend::port_default_has_unknown_digits(port, child_unit->tokens)) continue;
                if (four_state_defaults.empty()) {
                    collect_default_constants(instance.parameters, "parameter");
                    collect_default_constants(instance.localparams, "localparam");
                }
                four_state_defaults.emplace(port.name, lower_four_state_port_default(child_unit->tokens,
                    port, instance.ports.at(i), default_constants));
            }
        }
        if (!supported_generate_tree(child_module->generate_items)) {
            const auto* unsupported = find_unsupported_generate_node(
                child_module->generate_items);
            throw LoweringError(unsupported ? unsupported->location : child_module->location,
                "T016 hierarchy slice rejects generated declarations and unsupported generate constructs");
        }
        for (const auto& child_process : child_module->processes) {
            if (checkpoint) checkpoint();
            if ((child_process.kind == frontend::ProcessKind::AlwaysComb &&
                 child_process.clock) ||
                (child_process.kind == frontend::ProcessKind::AlwaysFF &&
                 !child_process.clock)) {
                throw LoweringError(child_process.location,
                    "child process has unsupported clock binding");
            }
        }
        // Wildcard syntax contains candidates for every visible name. The
        // elaborated list contains only names that match a child formal.
        if (!syntax_instance->wildcard_port_connection &&
            syntax_instance->port_connections.size() != instance.connections.size() &&
            std::none_of(instance.connections.begin(), instance.connections.end(),
                [](const auto& connection) { return connection.default_value.has_value(); })) {
            throw LoweringError(syntax_instance->location,
                "hierarchy source connection count does not match the elaborated instance");
        }
        const auto create_scoped_output = [&](const elaboration::TypedSignal& formal) {
            const auto name = instance.instance_name + "." + formal.name;
            TIRSignal signal{name, formal.width, formal.is_signed, "internal", formal.location,
                formal.packed_left_index, formal.packed_right_index, formal.packed_members,
                formal.packed_dimensions, formal.unpacked_array, formal.enum_type};
            if (!signals.emplace(name, signal).second) {
                throw LoweringError(formal.location, "duplicate scoped output signal '" + name + "'");
            }
            result.signals.push_back(signal);
            return signal;
        };
        const SubprogramScope connection_functions{selected->functions, selected->tasks, constants, {},
            dynamic_packed_reads, dynamic_packed_reads ? &signals : nullptr,
            packed_reads, &top_generated_functions, instance_scope, {}, false, elaborated.loop_expansion_nodes};
        const auto lower_child_input = [&](const elaboration::TypedSignal& formal,
                const elaboration::ElaboratedConnection& connection,
                const frontend::PortConnectionSyntax& syntax_connection) -> TypedExpression {
            if (!formal.unpacked_array) {
                auto expression = ExpressionParser(connection_tokens, syntax_connection.actual, instance_input_signals,
                    instance_constants, formal.width, four_state, instance.binding ? nullptr : &connection_functions,
                    nullptr, dynamic_packed_reads, false, packed_reads).parse(true);
                const auto qualify = [&](const auto& self, TypedExpression& node) -> void {
                    if (node.kind == "signal") node.value = instance_input_signals.at(node.value).name;
                    for (auto& operand : node.operands) self(self, operand);
                };
                qualify(qualify, expression);
                return expression;
            }
            // Elaboration verifies that both arrays have compatible element layouts.
            const auto actual = instance_input_signals.find(connection.actual_expression);
            if (actual != instance_input_signals.end()) {
                return {"signal", actual->second.name, actual->second.width, false, syntax_connection.location, {}};
            }
            const auto& constant = instance_constants.at(connection.actual_expression);
            const auto value = constant.wide_value ? elaboration::packed_literal_text(*constant.wide_value) :
                elaboration::integral_value_text(constant.value, false);
            return {"constant", value, constant.width, false, syntax_connection.location, {}};
        };
        const bool named_connections = syntax_instance->wildcard_port_connection ||
            (!syntax_instance->port_connections.empty() &&
             syntax_instance->port_connections.front().formal_name.has_value());
        const auto source_connection = [&](std::size_t index, const std::string& name) {
            const auto& ports = syntax_instance->port_connections;
            if (!named_connections) return index < ports.size() ? &ports[index] : nullptr;
            const auto port = std::find_if(ports.begin(), ports.end(), [&](const auto& candidate) {
                return candidate.formal_name == name;
            });
            return port == ports.end() ? nullptr : &*port;
        };
        const auto reserve_child_output_slice = [&](const TIRSignal& actual, const std::string& name,
                const ParentOutputSelection& selection, const std::set<std::string>& whole_outputs,
                const frontend::SourceLocation& location, bool nested) {
            const std::string description = nested ? "nested child output bit-select" : "child output bit-select";
            if (actual.role == "input" || driven_targets.count(name) ||
                sequential_targets.count(name) || whole_outputs.count(name)) {
                throw LoweringError(location, "whole-signal driver conflicts with " + description + " for '" + name + "'");
            }
            auto [driver, inserted] = packed_bit_drivers.try_emplace(name,
                PackedBitDrivers{actual.width, {}, {}, location});
            auto& layout = driver->second;
            if (inserted) layout.bits.resize(static_cast<std::size_t>(actual.width));
            if (layout.target_width != actual.width) {
                throw LoweringError(location, description + " parent width changed during hierarchy lowering");
            }
            for (auto offset = selection.target_offset; offset < selection.target_offset + selection.width; ++offset) {
                if (!layout.reserved_bits.insert(offset).second) {
                    throw LoweringError(location, "multiple child output connections drive packed bit offset " +
                        std::to_string(offset) + " of '" + name + "'");
                }
            }
            layout.has_child = true;
        };
        std::vector<TIRSignal> routed_output_sources;
        const auto validate_routed_output_sources = [&] {
            for (const auto& proxy : routed_output_sources) {
                if (!driven_targets.count(proxy.name) && !sequential_targets.count(proxy.name) &&
                    !packed_bit_drivers.count(proxy.name)) {
                    throw LoweringError(proxy.location,
                        "child output source has no driver: '" + proxy.name + "'");
                }
            }
        };
        const auto bind_child_ports = [&](bool nested, std::set<std::string>& whole_outputs,
                std::map<std::string, ChildOutputBitBinding>& bit_bindings, const auto& connect_input,
                const auto& connect_output) {
            const std::string context = nested ? "nested hierarchy" : "hierarchy";
            const std::string output_actual = context + " output actual";
            const std::string child = nested ? "nested child" : "child";
            constexpr auto duplicate_port = "duplicate formal port in hierarchy lowering map";
            for (std::size_t index = 0; index < instance.connections.size(); ++index) {
                const auto& connection = instance.connections[index];
                const auto& name = connection.formal_port;
                const auto* syntax = source_connection(index, name);
                if (!connection.default_value && (!syntax || syntax->actual.first_token >= connection_tokens.size())) {
                    throw LoweringError(syntax ? syntax->location : syntax_instance->location,
                        (nested ? context : "T016 hierarchy") + " connection could not be mapped to a source expression");
                }
                const auto& loc = syntax ? syntax->location : syntax_instance->location;
                const auto formal = std::find_if(instance.ports.begin(), instance.ports.end(),
                    [&](const auto& port) { return port.name == name; });
                if (formal == instance.ports.end()) {
                    throw LoweringError(loc, (nested ? context : "elaborated hierarchy") +
                        " port cannot be mapped to its formal declaration");
                }
                if (connection.default_value) {
                    const auto* packed = std::get_if<PackedValue>(&*connection.default_value);
                    auto value = packed ? TypedExpression{"constant", elaboration::packed_literal_text(*packed),
                        formal->width, formal->is_signed, loc, {}, formal->enum_type} : four_state_defaults.at(name);
                    if (!connect_input(*formal, std::move(value))) {
                        throw LoweringError(loc, "duplicate defaulted hierarchy input port");
                    }
                    continue;
                }
                if (connection.open) {
                    connect_output(*formal, create_scoped_output(*formal), false);
                    continue;
                }
                if (formal->direction == frontend::PortDirection::Input) {
                    auto expression = lower_child_input(*formal, connection, *syntax);
                    if (expression.width != formal->width) {
                        throw LoweringError(loc, context + (nested ? " input width" : " input expression width") +
                            " does not exactly match formal port '" + name + "'");
                    }
                    if (!connect_input(*formal, std::move(expression))) {
                        throw LoweringError(loc, nested ? "duplicate nested hierarchy input port" : duplicate_port);
                    }
                    continue;
                }
                const auto& span = syntax->actual;
                const auto& token = connection_tokens[span.first_token];
                if (token.text == "{") {
                    auto proxy = create_scoped_output(*formal);
                    connect_concatenated_output(connection_tokens, *syntax, *formal, proxy,
                        instance_input_signals, instance_constants, whole_outputs);
                    routed_output_sources.push_back(proxy);
                    connect_output(*formal, std::move(proxy), false);
                    continue;
                }
                if (span.first_token >= span.after_last_token || token.kind != frontend::TokenKind::Identifier) {
                    throw LoweringError(loc, (nested ? output_actual : "T016 hierarchy output actual") +
                        " must be one signal identifier or constant bit-select");
                }
                const auto binding = instance_input_signals.find(token.text);
                const auto& actual_name = binding == instance_input_signals.end() ? token.text : binding->second.name;
                if (inout_managed_signals.count(actual_name)) {
                    throw LoweringError(loc, "child output cannot drive a bidirectional pin or its model signals");
                }
                const auto actual = binding == instance_input_signals.end() ? signals.end() : signals.find(actual_name);
                if (actual == signals.end()) {
                    throw LoweringError(loc, output_actual + " '" + actual_name + (nested
                        ? "' is not declared in the parent module" : "' is not a declared top-level signal"));
                }
                if (nested && actual->second.unpacked_memory) {
                    throw LoweringError(loc, "child output cannot drive an unpacked memory",
                        frontend::InputDiagnosticKind::Unsupported);
                }
                const auto selection = resolve_output_actual_selection(connection_tokens, span, actual->second,
                    formal->width, instance_input_signals, instance_constants, loc, output_actual);
                const auto output_duplicate = nested ? "duplicate nested hierarchy output port" : duplicate_port;
                if (selection.whole_signal) {
                    if (actual->second.width != formal->width) {
                        throw LoweringError(loc, context + " output width does not exactly match formal port '" + name + "'");
                    }
                    if (packed_bit_drivers.count(actual_name)) {
                        throw LoweringError(loc, "whole-signal driver conflicts with " + child +
                            " output bit-select for '" + actual_name + "'");
                    }
                    if (!whole_outputs.insert(actual_name).second) {
                        throw LoweringError(loc, "multiple " + child + " output connections drive whole signal '" + actual_name + "'");
                    }
                    if (!connect_output(*formal, actual->second, true)) throw LoweringError(loc, output_duplicate);
                    continue;
                }
                if (selection.requested_width != 0) {
                    if (actual->second.role == "input" || (selection.width != 0 &&
                        (driven_targets.count(actual_name) || sequential_targets.count(actual_name) ||
                         whole_outputs.count(actual_name)))) {
                        throw LoweringError(loc, "whole-signal driver conflicts with clipped child output for '" +
                            actual_name + "'");
                    }
                    auto proxy = create_scoped_output(*formal);
                    const TypedExpression source{"signal", proxy.name, proxy.width, proxy.is_signed, proxy.location, {}};
                    connect_output_slice(actual->second, selection, source, 0, loc, "clipped child output");
                    routed_output_sources.push_back(proxy);
                    if (!connect_output(*formal, std::move(proxy), false)) throw LoweringError(loc, output_duplicate);
                    continue;
                }
                reserve_child_output_slice(actual->second, actual_name, selection, whole_outputs, loc, nested);
                const auto proxy_name = instance.instance_name + (nested ? ".__nested_output_" : ".__output_") +
                    (selection.width == 1 ? "bit_actual." : "part_actual.") + name;
                TIRSignal proxy{proxy_name, selection.width, formal->is_signed, "internal", loc};
                copy_signal_layout(proxy, *formal);
                if (!signals.emplace(proxy_name, proxy).second) {
                    throw LoweringError(loc, std::string(nested ? "duplicate nested" : "duplicate generated") +
                        " child output proxy signal '" + proxy_name + "'");
                }
                result.signals.push_back(proxy);
                if (!connect_output(*formal, std::move(proxy), false) ||
                    !bit_bindings.emplace(name, ChildOutputBitBinding{proxy_name, actual_name,
                        selection.target_offset, loc, selection.width}).second) {
                    throw LoweringError(loc, output_duplicate);
                }
            }
        };
        const bool generated_processes = std::any_of(instance.generate_scopes.begin(), instance.generate_scopes.end(),
            [](const auto& scope) { return scope.kind == "process"; });
        if (event_bindings || four_state || generated_processes ||
            !instance.child_instances.empty() || !instance.memories.empty()) {
            elaboration::ElaborationResult nested_elaboration;
            nested_elaboration.profile_id = elaborated.profile_id;
            nested_elaboration.input_hash = elaborated.input_hash;
            nested_elaboration.allow_undriven_packed = elaborated.allow_undriven_packed;
            nested_elaboration.loop_expansion_nodes = elaborated.loop_expansion_nodes;
            nested_elaboration.top.name = instance.module_type;
            nested_elaboration.top.parameters = instance.parameters;
            nested_elaboration.top.localparams = instance.localparams;
            nested_elaboration.top.ports = instance.ports;
            nested_elaboration.top.signals = instance.signals;
            nested_elaboration.top.memories = instance.memories;
            nested_elaboration.top.generate_scopes = instance.generate_scopes;
            nested_elaboration.top.instances = instance.child_instances;
            HierarchyReferences nested_references;
            EventStateBindings nested_events;
            auto nested_model = event_bindings
                ? lower_event_domain_equations_impl(source_units, nested_elaboration, nested_events,
                    packed_reads, false, checkpoint, isolate_comb_loop_limits)
                : lower_module(source_units, nested_elaboration, references ? &nested_references : nullptr, false,
                    nullptr, packed_reads);
            for (auto parameter : nested_model.parameters) {
                parameter.name = instance.instance_name + "." +
                    parameter.name;
                result.parameters.push_back(std::move(parameter));
            }

            std::map<std::string, TypedExpression> nested_inputs;
            std::map<std::string, std::string> nested_outputs;
            std::map<std::string, ChildOutputBitBinding>
                nested_output_bit_bindings;
            std::set<std::string> nested_whole_output_targets;
            std::set<std::string> nested_port_names;
            for (const auto& formal : instance.ports) {
                nested_port_names.insert(formal.name);
            }
            bind_child_ports(true, nested_whole_output_targets, nested_output_bit_bindings,
                [&](const elaboration::TypedSignal& formal, TypedExpression expression) {
                    return nested_inputs.emplace(formal.name, std::move(expression)).second;
                },
                [&](const elaboration::TypedSignal& formal, const TIRSignal& signal, bool) {
                    return nested_outputs.emplace(formal.name, signal.name).second;
                });

            // A sequential child output cannot be flattened directly onto its parent
            // actual: that actual may itself be an output port, which is not a legal
            // state target in T-IR. Preserve child state in a private hierarchical
            // signal and model the port connection as a combinational assignment.
            for (const auto& equation : nested_model.next_state_equations) {
                const auto formal = std::find_if(instance.ports.begin(), instance.ports.end(),
                    [&](const elaboration::TypedSignal& port) {
                        return port.name == equation.target &&
                            port.direction == frontend::PortDirection::Output;
                    });
                if (formal == instance.ports.end()) continue;
                const auto output = nested_outputs.find(equation.target);
                if (output == nested_outputs.end() ||
                    !nested_whole_output_targets.count(output->second)) continue;

                const auto parent_actual = output->second;
                const auto state_name = instance.instance_name +
                    ".__state_output." + equation.target;
                TIRSignal state_signal{state_name, formal->width, formal->is_signed,
                    "internal", equation.location};
                copy_signal_layout(state_signal, *formal);
                if (!signals.emplace(state_name, state_signal).second) {
                    throw LoweringError(equation.location,
                        "duplicate nested child state-output proxy '" + state_name + "'");
                }
                result.signals.push_back(state_signal);
                if (!driven_targets.insert(parent_actual).second) {
                    throw LoweringError(equation.location,
                        "nested child state output conflicts with another driver for '" +
                        parent_actual + "'");
                }
                nested_outputs[equation.target] = state_name;
                const TypedExpression state_value{"signal", state_name, formal->width,
                    formal->is_signed, equation.location, {}};
                result.combinational_equations.push_back({parent_actual, formal->width,
                    state_value, equation.location});
            }

            for (const auto& [reset, active_high] : nested_model.four_state_async_resets) {
                const auto actual = nested_inputs.find(reset);
                if (actual == nested_inputs.end() || actual->second.kind != "signal" || actual->second.width != 1)
                    throw LoweringError(syntax_instance->location,
                        "nested four-state asynchronous reset must map directly to a one-bit primary input",
                        frontend::InputDiagnosticKind::Unsupported);
                const auto name = four_state_reset_marker(reset);
                nested_inputs.emplace(name, register_four_state_reset(
                    frontend::AsyncResetSyntax{actual->second.value, active_high}, syntax_instance->location));
                nested_port_names.insert(name);
            }

            const auto rewrite_nested_expression =
                [&](const auto& self, TypedExpression& node) -> void {
                    if (node.kind == "signal" || node.kind == "history_ref") {
                        const auto input = nested_inputs.find(node.value);
                        if (node.kind == "signal" &&
                            input != nested_inputs.end()) {
                            const auto formal_width = node.width;
                            const auto formal_signed = node.is_signed;
                            node = input->second;
                            if (four_state) {
                                // Keep the receiving type through subsequent parent substitutions.
                                convert_context_operand(node, formal_width, formal_signed);
                            }
                            return;
                        }
                        const auto output = nested_outputs.find(node.value);
                        if (node.kind == "signal" &&
                            output != nested_outputs.end()) {
                            node.value = output->second;
                            return;
                        }
                        node.value = instance.instance_name + "." +
                            node.value;
                    }
                    if (node.kind == "memory_invalid" || node.kind == "packed_invalid" ||
                        node.kind == "packed_indexed_read" || node.kind == "packed_write_choice" ||
                        node.kind == "undriven_packed")
                        node.value = instance.instance_name + "." + node.value;
                    for (auto& operand : node.operands) {
                        self(self, operand);
                    }
                };
            if (references) {
                for (const auto& port : instance.ports) {
                    const auto input = nested_inputs.find(port.name);
                    if (input != nested_inputs.end()) {
                        add_hierarchy_port(*references, instance.instance_name, port, input->second);
                    } else {
                        add_hierarchy_port(*references, instance.instance_name, port,
                            TypedExpression{"signal", nested_outputs.at(port.name), port.width,
                                port.is_signed, port.location, {}});
                    }
                }
                for (auto& [name, reference] : nested_references) {
                    rewrite_nested_expression(rewrite_nested_expression, reference.expression);
                    reference.expression.is_signed = reference.signal.is_signed;
                    const auto qualified = instance.instance_name + "." + name;
                    reference.signal.name = qualified;
                    references->emplace(qualified, std::move(reference));
                }
            }
            for (const auto& nested_signal : nested_model.signals) {
                if (nested_port_names.find(nested_signal.name) !=
                    nested_port_names.end()) {
                    continue;
                }
                auto flattened = nested_signal;
                flattened.name = instance.instance_name + "." +
                    nested_signal.name;
                const auto existing = signals.find(flattened.name);
                if (existing != signals.end()) {
                    throw LoweringError(nested_signal.location,
                        "duplicate nested hierarchical signal name '" +
                        flattened.name + "'");
                }
                signals.emplace(flattened.name, flattened);
                result.signals.push_back(std::move(flattened));
            }
            for (auto& violation : nested_events.loop_expansion_violations) {
                LoopExpansionViolation flattened{std::move(violation.location), {}};
                for (const auto& target : violation.targets) {
                    const auto output = nested_outputs.find(target);
                    flattened.targets.insert(output == nested_outputs.end() ? instance.instance_name + "." + target : output->second);
                }
                event_bindings->loop_expansion_violations.push_back(std::move(flattened));
            }
            for (auto& equation : nested_model.combinational_equations) {
                const auto output = nested_outputs.find(equation.target);
                if (output != nested_outputs.end()) {
                    equation.target = output->second;
                } else {
                    equation.target = instance.instance_name + "." +
                        equation.target;
                }
                rewrite_nested_expression(rewrite_nested_expression,
                                           equation.expression);
                const auto target = signals.find(equation.target);
                if (target == signals.end() || target->second.role == "input" ||
                    sequential_targets.find(equation.target) !=
                        sequential_targets.end() ||
                    !driven_targets.insert(equation.target).second) {
                    throw LoweringError(syntax_instance->location,
                        "nested hierarchy has an invalid or multiply driven combinational target '" +
                        equation.target + "'");
                }
                result.combinational_equations.push_back(std::move(equation));
            }
            const auto map_event_input = [&](const std::string& formal, const frontend::SourceLocation& location,
                                              const char* description) {
                const auto actual = nested_inputs.find(formal);
                const auto output = nested_outputs.find(formal);
                const auto name = actual != nested_inputs.end() ? actual->second.value :
                    output != nested_outputs.end() ? output->second : instance.instance_name + "." + formal;
                const auto input = signals.find(name);
                if ((actual == nested_inputs.end() || actual->second.kind == "signal") &&
                    input != signals.end() && input->second.width == 1 &&
                    (dynamic_packed_reads || input->second.role == "input")) {
                    return name;
                }
                throw LoweringError(location, std::string(description) + " must map directly to a one-bit signal");
            };
            const auto map_reset = [&](const std::string& formal, const frontend::SourceLocation& location) {
                const auto actual = nested_inputs.find(formal);
                if (actual != nested_inputs.end() &&
                    (actual->second.kind != "signal" || actual->second.width != 1)) {
                    throw LoweringError(location, "nested asynchronous reset must map directly to a one-bit signal");
                }
                const auto output = nested_outputs.find(formal);
                const auto name = actual != nested_inputs.end() ? actual->second.value :
                    output != nested_outputs.end() ? output->second : instance.instance_name + "." + formal;
                const auto signal = signals.find(name);
                if (signal == signals.end() || signal->second.width != 1) {
                    throw LoweringError(location, "nested asynchronous reset must map directly to a one-bit signal");
                }
                return name;
            };
            for (auto& initial : nested_model.initial_values) {
                if (!initial.from_declaration) continue;
                const auto output = nested_outputs.find(initial.signal);
                initial.signal = output == nested_outputs.end()
                    ? instance.instance_name + "." + initial.signal : output->second;
                result.initial_values.push_back(std::move(initial));
            }
            for (auto& equation : nested_model.next_state_equations) {
                const auto formal_target = equation.target;
                const auto output = nested_outputs.find(equation.target);
                if (output != nested_outputs.end()) {
                    equation.target = output->second;
                } else {
                    equation.target = instance.instance_name + "." +
                        equation.target;
                }
                rewrite_nested_expression(rewrite_nested_expression,
                                           equation.expression);
                if (equation.four_state_async_reset) {
                    equation.four_state_async_reset->signal =
                        map_reset(equation.four_state_async_reset->signal, equation.location);
                }
                auto target = signals.find(equation.target);
                if (target == signals.end() || target->second.role == "input" ||
                    driven_targets.find(equation.target) != driven_targets.end() ||
                    !sequential_targets.insert(equation.target).second) {
                    throw LoweringError(syntax_instance->location,
                        "nested hierarchy has an invalid or multiply driven state target '" +
                        equation.target + "'");
                }
                if (target->second.role == "internal" ||
                    ((four_state || event_bindings) && target->second.role == "output")) {
                    target->second.role = "state";
                }
                if (event_bindings) {
                    const auto& owner = nested_events.state_domains.at(formal_target);
                    const auto domain = owner == kGlobalEventStep ? owner :
                        map_event_input(owner, equation.location, "nested event clock");
                    event_bindings->state_domains.emplace(equation.target, domain);
                    if (nested_events.falling_edge_states.count(formal_target))
                        event_bindings->falling_edge_states.insert(equation.target);
                    const auto reset = nested_events.async_resets.find(formal_target);
                    if (reset != nested_events.async_resets.end()) {
                        const auto input = map_reset(reset->second.signal, equation.location);
                        if (input == domain) {
                            throw LoweringError(equation.location, "nested asynchronous reset and clock map to the same input");
                        }
                        event_bindings->async_resets.emplace(equation.target,
                            frontend::AsyncResetSyntax{input, reset->second.active_high});
                    }
                }
                for (auto& signal : result.signals) {
                    if (signal.name == equation.target) {
                        signal.role = target->second.role;
                    }
                }
                result.next_state_equations.push_back(std::move(equation));
            }
            for (const auto& clock : nested_model.clocks) {
                const auto actual = map_event_input(clock, syntax_instance->location, "nested hierarchy clock");
                if (nested_model.four_state_falling_edge) record_four_state_edge(result, true);
                if (nested_model.four_state_rising_edge_used) record_four_state_edge(result, false);
                if (std::find(result.clocks.begin(), result.clocks.end(), actual) == result.clocks.end()) {
                    result.clocks.push_back(actual);
                }
                if (result.clocks.size() > 1 && !event_bindings) {
                    throw LoweringError(syntax_instance->location,
                        "multi-clock lowering is outside the Phase 0 profile",
                        frontend::InputDiagnosticKind::Unsupported);
                }
            }
            const auto map_nested_clock = [&](const std::string& clock_name,
                    const frontend::SourceLocation& location) {
                const auto actual = nested_inputs.find(clock_name);
                if (actual == nested_inputs.end() ||
                    actual->second.kind != "signal" ||
                    actual->second.width != 1) {
                    throw LoweringError(location,
                        "nested child property clock must map directly to a one-bit parent input");
                }
                const auto clock_signal = signals.find(actual->second.value);
                if (clock_signal == signals.end() ||
                    clock_signal->second.role != "input" ||
                    clock_signal->second.width != 1) {
                    throw LoweringError(location,
                        "nested child property clock must resolve to a one-bit top-level input");
                }
                return actual->second.value;
            };
            for (auto property : nested_model.properties) {
                property.clock = map_nested_clock(property.clock,
                                                   property.location);
                property.name = instance.instance_name + "." + property.name;
                const auto rewrite_nested_property_sequence =
                    [&](TIRSequence& sequence) {
                        for (auto& term : sequence.terms) {
                            rewrite_nested_expression(
                                rewrite_nested_expression, term.predicate);
                        }
                        for (auto& transition : sequence.automaton.transitions) {
                            rewrite_nested_expression(
                                rewrite_nested_expression,
                                transition.predicate);
                        }
                    };
                if (property.disable_iff)
                    rewrite_nested_expression(rewrite_nested_expression, *property.disable_iff);
                rewrite_nested_property_sequence(property.antecedent);
                if (property.consequent) {
                    rewrite_nested_property_sequence(*property.consequent);
                }
                if (!property.history_guard_signal.empty()) {
                    property.history_guard_signal = instance.instance_name +
                        "." + property.history_guard_signal;
                }
                if (!property.antecedent_history_guard_signal.empty()) {
                    property.antecedent_history_guard_signal =
                        instance.instance_name + "." +
                        property.antecedent_history_guard_signal;
                }
                if (!property.consequent_history_guard_signal.empty()) {
                    property.consequent_history_guard_signal =
                        instance.instance_name + "." +
                        property.consequent_history_guard_signal;
                }
                append_named_property(result, std::move(property));
            }
            for (auto guard : nested_model.history_guards) {
                guard.clock = map_nested_clock(guard.clock,
                                               syntax_instance->location);
                if (!guard.valid_signal.empty()) {
                    guard.valid_signal = instance.instance_name + "." +
                        guard.valid_signal;
                }
                for (auto& state : guard.state_chain) {
                    state = instance.instance_name + "." + state;
                }
                result.history_guards.push_back(std::move(guard));
            }
            capture_child_output_bit_bindings(nested_output_bit_bindings);
            validate_routed_output_sources();
            continue;
        }

        std::map<std::string, TIRSignal> child_signals;
        if (instance.signals.size() != child_module->signals.size()) {
            throw LoweringError(child_module->location,
                "child internal signal declarations do not match the elaborated instance");
        }
        const auto add_child_signal = [&](const elaboration::TypedSignal& local_signal, bool generated) {
            const auto name = instance.instance_name + "." + local_signal.name;
            if (four_state && local_signal.type == frontend::ScalarType::Integer)
                four_state_integers.insert(name);
            TIRSignal flattened{name, local_signal.width, local_signal.is_signed, "internal", local_signal.location};
            copy_signal_layout(flattened, local_signal);
            if (!signals.emplace(name, flattened).second) {
                const std::string kind = generated ? "generated hierarchical signal" : "hierarchical signal";
                throw LoweringError(local_signal.location, "duplicate " + kind + " name '" + name + "'");
            }
            add_declaration_initializer(flattened, local_signal);
            result.signals.push_back(flattened);
            if (!child_signals.emplace(local_signal.name, std::move(flattened)).second) {
                throw LoweringError(local_signal.location,
                    generated ? "duplicate child generated-signal name" : "duplicate child-local signal name");
            }
        };
        for (const auto& local_signal : instance.signals) add_child_signal(local_signal, false);
        for (const auto& scope : instance.generate_scopes) {
            if (scope.kind == "declaration" && scope.declared_signal) add_child_signal(*scope.declared_signal, true);
        }
        std::map<std::string, TypedExpression> child_expression_aliases;
        std::map<std::string, ChildOutputBitBinding> child_output_bindings;
        std::set<std::string> child_whole_output_targets;
        bind_child_ports(false, child_whole_output_targets, child_output_bindings,
            [&](const elaboration::TypedSignal& formal, TypedExpression expression) {
                TIRSignal alias{formal.name, formal.width, formal.is_signed, "input", formal.location};
                copy_signal_layout(alias, formal);
                return child_signals.emplace(formal.name, std::move(alias)).second &&
                    child_expression_aliases.emplace(formal.name, std::move(expression)).second;
            },
            [&](const elaboration::TypedSignal& formal, TIRSignal signal, bool whole) {
                if (whole) {
                    signal.is_signed = formal.is_signed;
                    copy_signal_layout(signal, formal);
                }
                add_declaration_initializer(signal, formal);
                return child_signals.emplace(formal.name, std::move(signal)).second;
            });
        if (references) {
            for (const auto& port : instance.ports) {
                const auto input = child_expression_aliases.find(port.name);
                if (input != child_expression_aliases.end()) {
                    add_hierarchy_port(*references, instance.instance_name, port, input->second);
                } else {
                    add_hierarchy_port(*references, instance.instance_name, port,
                        TypedExpression{"signal", child_signals.at(port.name).name,
                            port.width, port.is_signed, port.location, {}});
                }
            }
        }
        std::map<std::string, TIRConstant> child_constants;
        const auto add_child_constant = [&](const elaboration::TypedConstant& value,
                                            const std::string& kind) {
            TIRConstant constant{value.name, kind, value.value, value.width,
                value.is_signed, value.location, value.packed_bounds, value.wide_value,
                value.packed_members, value.packed_dimensions, value.unpacked_array, value.enum_type, value.array_elements};
            if (!child_constants.emplace(constant.name, constant).second) {
                throw LoweringError(value.location,
                    "duplicate child parameter/localparam name '" + value.name + "'");
            }
            constant.name = instance.instance_name + "." + value.name;
            result.parameters.push_back(std::move(constant));
        };
        for (const auto& parameter : instance.parameters) {
            add_child_constant(parameter, "parameter");
        }
        for (const auto& localparam : instance.localparams) {
            add_child_constant(localparam, "localparam");
        }
        for (const auto& scope : instance.generate_scopes) {
            if (!scope.declared_constant) continue;
            const auto& value = *scope.declared_constant;
            result.parameters.push_back(TIRConstant{
                instance.instance_name + "." + value.name, "localparam", value.value,
                value.width, value.is_signed, value.location, value.packed_bounds, value.wide_value,
                value.packed_members, value.packed_dimensions, value.unpacked_array, value.enum_type, value.array_elements});
        }
        const auto child_generated_functions = generated_functions(*child_module, instance.generate_scopes,
            child_signals, child_constants);
        lower_module_assignments(*child_module, *child_unit, child_signals,
                                 child_constants, child_expression_aliases,
                                 instance.generate_scopes, child_generated_functions);

        const SubprogramScope child_functions{child_module->functions, child_module->tasks, child_constants,
            {}, dynamic_packed_reads, dynamic_packed_reads ? &child_signals : nullptr, packed_reads, nullptr, {},
            instance.instance_name, false, elaborated.loop_expansion_nodes};
        for (const auto& child_process : child_module->processes) {
            if (checkpoint) checkpoint();
            if (child_process.kind == frontend::ProcessKind::AlwaysFF) {
                const auto clock_alias = child_expression_aliases.find(
                    *child_process.clock);
                if (clock_alias == child_expression_aliases.end() ||
                    clock_alias->second.kind != "signal") {
                    throw LoweringError(child_process.location,
                        "child always_ff clock must connect directly to one top-level clock input");
                }
                const auto clock_name = clock_alias->second.value;
                const auto clock_signal = signals.find(clock_name);
                if (clock_signal == signals.end() ||
                    clock_signal->second.role != "input" ||
                    clock_signal->second.width != 1) {
                    throw LoweringError(child_process.location,
                        "child always_ff clock must resolve to a declared one-bit top-level input");
                }
                if (std::find(result.clocks.begin(), result.clocks.end(),
                              clock_name) == result.clocks.end()) {
                    result.clocks.push_back(clock_name);
                }
                if (result.clocks.size() > 1) {
                    throw LoweringError(child_process.location,
                        "multi-clock lowering is outside the Phase 0 profile",
                        frontend::InputDiagnosticKind::Unsupported);
                }

                std::set<std::string> child_targets;
                collect_process_targets(child_process.body, child_unit->tokens,
                                        child_targets, child_functions);
                if (child_targets.empty()) {
                    throw LoweringError(child_process.location,
                        "child always_ff process has no assignments");
                }
                for (const auto& target_key : child_targets) {
                    auto alias = child_signals.find(target_key);
                    if (alias == child_signals.end()) {
                        throw LoweringError(child_process.location,
                            "child always_ff target '" + target_key +
                            "' is not a declared child signal or output port");
                    }
                    const auto target_name = alias->second.name;
                    auto target = signals.find(target_name);
                    if (target == signals.end() || target->second.role == "input" ||
                        alias->second.role == "input") {
                        throw LoweringError(child_process.location,
                            "child always_ff target is not a writable transition signal");
                    }
                    if (driven_targets.find(target_name) != driven_targets.end() ||
                        !sequential_targets.insert(target_name).second) {
                        throw LoweringError(child_process.location,
                            "multiple processes drive state signal '" + target_name + "'");
                    }
                    target->second.role = "state";
                    alias->second.role = "state";
                    for (auto& signal : result.signals) {
                        if (signal.name == target_name) signal.role = "state";
                    }
                    auto hold = TypedExpression{"signal", target_key,
                        target->second.width, target->second.is_signed,
                        child_process.location, {}};
                    CombinationalEnvironment environment;
                    environment.subprograms = &child_functions;
                    auto next_value = lower_process_statement(child_process.body,
                        target_key, alias->second, child_unit->tokens,
                        child_signals, child_constants, std::move(hold), false, nullptr, &environment);
                    const auto rewrite_child_aliases =
                        [&](const auto& self, TypedExpression& node) -> void {
                            if (node.kind == "signal") {
                                const auto expression_alias =
                                    child_expression_aliases.find(node.value);
                                if (expression_alias !=
                                    child_expression_aliases.end()) {
                                    node = expression_alias->second;
                                    return;
                                }
                                const auto signal_alias =
                                    child_signals.find(node.value);
                                if (signal_alias != child_signals.end()) {
                                    node.value = signal_alias->second.name;
                                }
                            }
                            for (auto& operand : node.operands) {
                                self(self, operand);
                            }
                        };
                    rewrite_child_aliases(rewrite_child_aliases, next_value);
                    result.next_state_equations.push_back(TIREquation{
                        target_name, target->second.width,
                        std::move(next_value), child_process.location});
                }
                continue;
            }

            std::set<std::string> child_targets;
            collect_process_targets(child_process.body, child_unit->tokens,
                                    child_targets, child_functions);
            if (child_targets.empty()) {
                throw LoweringError(child_process.location,
                    "child always_comb process has no assignments");
            }
            for (const auto& target_key : child_targets) {
                const auto alias = child_signals.find(target_key);
                if (alias == child_signals.end()) {
                    throw LoweringError(child_process.location,
                        "child always_comb target '" + target_key +
                        "' is not a connected formal port");
                }
                const auto target = signals.find(alias->second.name);
                if (target == signals.end() || target->second.role == "input" ||
                    alias->second.role == "input") {
                    throw LoweringError(child_process.location,
                        "child always_comb target does not resolve to a writable top-level signal");
                }
                if (sequential_targets.find(alias->second.name) !=
                        sequential_targets.end() ||
                    driven_targets.count(alias->second.name)) {
                    throw LoweringError(child_process.location,
                        "multiple processes or assignments drive '" +
                        alias->second.name + "'");
                }
                if (!dynamic_packed_reads && !product_struct_driver(alias->second))
                    driven_targets.insert(alias->second.name);
            }

            std::map<std::string, ProcessCoverage> writes;
            CombinationalEnvironment environment;
            environment.subprograms = &child_functions;
            if (share_process_loop_values(child_process)) environment.loop_value_writer = &emit_loop_value;
            if (dynamic_packed_reads || std::any_of(child_targets.begin(), child_targets.end(),
                [&](const auto& name) { return product_struct_driver(child_signals.at(name)); })) environment.touched = &writes;
            for (const auto& [name, signal] : child_signals) {
                const auto expression_alias = child_expression_aliases.find(name);
                if (expression_alias != child_expression_aliases.end()) {
                    environment.values.emplace(name, expression_alias->second);
                } else {
                    environment.values.emplace(name, TypedExpression{"signal",
                        signal.name, signal.width, signal.is_signed,
                        signal.location, {}});
                }
                environment.assigned.emplace(name, ProcessCoverage{});
            }
            ProcessExpansion expansion(elaborated.loop_expansion_nodes, isolate_comb_loop_limits);
            lower_combinational_statement(child_process.body, child_targets,
                child_unit->tokens, child_signals, child_constants, environment, false, &expansion);
            record_loop_violation(expansion, child_targets, child_signals);
            for (const auto& key : child_targets) {
                const auto& signal = child_signals.at(key);
                if (dynamic_packed_reads || product_struct_driver(signal))
                    register_comb_driver(key, signal, writes[key], environment, child_process.location);
            }
            require_wildcard_dependency(child_process, child_targets, child_signals, environment);
            if (!child_process.sensitivity.empty()) {
                validate_explicit_sensitivity(child_process, child_targets, child_unit->tokens,
                                              child_signals, child_constants, environment);
            }
            if (dynamic_packed_reads) continue;
            for (const auto& target_key : child_targets) {
                if (product_struct_driver(child_signals.at(target_key))) continue;
                if (!environment.assigned.at(target_key).whole) {
                    throw LoweringError(child_process.location,
                        "child always_comb signal is not assigned on every control path",
                        frontend::InputDiagnosticKind::Unsupported);
                }
                const auto& target_alias = child_signals.at(target_key);
                result.combinational_equations.push_back(TIREquation{
                    target_alias.name, target_alias.width,
                    environment.values.at(target_key), child_process.location});
            }
        }

        capture_child_output_bit_bindings(child_output_bindings);
        validate_routed_output_sources();

        std::map<std::string,
            const frontend::PropertyDeclarationSyntax*> child_property_declarations;
        for (const auto& declaration : child_module->property_declarations) {
            if (!child_property_declarations.emplace(declaration.name,
                    &declaration).second) {
                throw LoweringError(declaration.location,
                    "duplicate child property declaration '" +
                    declaration.name + "'");
            }
        }
        for (std::size_t property_index = 0;
             property_index < child_module->property_checks.size();
             ++property_index) {
            const auto& check = child_module->property_checks[property_index];
            std::string local_property_name = "property_check_" +
                std::to_string(property_index + 1);
            std::string child_clock;
            frontend::ExpressionSpan sequence_span;
            if (check.sequence) {
                sequence_span = *check.sequence;
                if (!check.clock) {
                    throw LoweringError(check.location,
                        "child inline property check has no bound clock");
                }
                child_clock = *check.clock;
            } else if (check.property_reference) {
                local_property_name = *check.property_reference;
                const auto declaration = child_property_declarations.find(
                    local_property_name);
                if (declaration == child_property_declarations.end()) {
                    throw LoweringError(check.location,
                        "unresolved child property reference '" +
                        local_property_name + "'");
                }
                sequence_span = declaration->second->sequence;
                child_clock = declaration->second->clock;
            } else {
                throw LoweringError(check.location,
                    "child property check has neither an inline sequence nor a property reference");
            }
            if (check.label) local_property_name = *check.label;

            const auto clock_alias = child_expression_aliases.find(child_clock);
            if (clock_alias == child_expression_aliases.end() ||
                clock_alias->second.kind != "signal" ||
                clock_alias->second.width != 1) {
                throw LoweringError(check.location,
                    "child SVA clock must connect directly to one top-level clock input");
            }
            const auto clock = clock_alias->second.value;
            const auto clock_signal = signals.find(clock);
            if (clock_signal == signals.end() ||
                clock_signal->second.role != "input" ||
                clock_signal->second.width != 1) {
                throw LoweringError(check.location,
                    "child SVA clock must resolve to a declared one-bit top-level input");
            }
            if (std::find(result.clocks.begin(), result.clocks.end(), clock) ==
                    result.clocks.end()) {
                result.clocks.push_back(clock);
            }
            if (result.clocks.size() > 1) {
                throw LoweringError(check.location,
                    "multi-clock lowering is outside the Phase 0 profile",
                    frontend::InputDiagnosticKind::Unsupported);
            }

            SvaSequenceScope sequence_scope;
            sequence_scope.subprograms = &child_functions;
            auto lowered = lower_sva_property(sequence_span,
                child_unit->tokens, child_signals, child_constants, false, &sequence_scope);
            const auto rewrite_child_property_aliases =
                [&](const auto& self, TypedExpression& expression) -> void {
                if (expression.kind == "signal") {
                    const auto input = child_expression_aliases.find(
                        expression.value);
                    if (input != child_expression_aliases.end()) {
                        expression = input->second;
                        return;
                    }
                    const auto bit_output = child_output_bindings.find(
                        expression.value);
                    if (bit_output != child_output_bindings.end()) {
                        const auto parent = signals.find(
                            bit_output->second.target_signal);
                        if (parent == signals.end()) {
                            throw LoweringError(expression.location,
                                "child property output bit-select parent disappeared during lowering");
                        }
                        TypedExpression parent_signal{"signal",
                            bit_output->second.target_signal, parent->second.width,
                            parent->second.is_signed, expression.location, {}};
                        TypedExpression offset{"constant",
                            std::to_string(bit_output->second.target_offset),
                            32, false, expression.location, {}};
                        expression = TypedExpression{"select",
                            bit_output->second.slice_width == 1
                                ? "bit" : "part",
                            bit_output->second.slice_width, false,
                            expression.location,
                            {std::move(parent_signal), std::move(offset)}};
                        return;
                    }
                    const auto signal_alias = child_signals.find(
                        expression.value);
                    if (signal_alias != child_signals.end()) {
                        expression.value = signal_alias->second.name;
                    }
                }
                for (auto& operand : expression.operands) {
                    self(self, operand);
                }
            };
            for (auto& term : lowered.antecedent.sequence.terms) {
                rewrite_child_property_aliases(
                    rewrite_child_property_aliases, term.predicate);
            }
            if (lowered.consequent) {
                for (auto& term : lowered.consequent->sequence.terms) {
                    rewrite_child_property_aliases(
                        rewrite_child_property_aliases, term.predicate);
                }
            }

            std::string property_kind;
            switch (check.kind) {
            case frontend::PropertyCheckKind::Assert:
                property_kind = "assert";
                break;
            case frontend::PropertyCheckKind::Assume:
                property_kind = "assume";
                break;
            case frontend::PropertyCheckKind::Cover:
                property_kind = "cover";
                break;
            }
            const auto history_delay = std::max(
                lowered.antecedent.maximum_past_delay,
                lowered.consequent
                    ? lowered.consequent->maximum_past_delay
                    : std::uint64_t{0});
            TIRProperty property;
            property.name = instance.instance_name + "." +
                local_property_name;
            property.kind = property_kind;
            property.clock = clock;
            property.implication = lowered.implication;
            property.history_guard_delay = history_delay;
            property.split_history_guards = true;
            property.antecedent_history_guard_delay =
                lowered.antecedent.required_history_warmup;
            property.consequent_history_guard_delay = lowered.consequent
                ? lowered.consequent->required_history_warmup : 0;
            property.antecedent = std::move(lowered.antecedent.sequence);
            if (lowered.consequent) {
                property.consequent = std::move(lowered.consequent->sequence);
            }
            property.location = check.location;
            for (const auto delay : {property.history_guard_delay,
                     property.antecedent_history_guard_delay,
                     property.consequent_history_guard_delay}) {
                if (delay == 0) continue;
                const auto existing = std::find_if(
                    result.history_guards.begin(), result.history_guards.end(),
                    [&](const TIRHistoryGuard& guard) {
                        return guard.clock == clock &&
                               guard.delay == delay;
                    });
                if (existing == result.history_guards.end()) {
                    result.history_guards.push_back(TIRHistoryGuard{
                        clock, delay, {}, {}});
                }
            }
            append_named_property(result, std::move(property));
        }
    }

    for (const auto& name : hierarchical_ports_read) {
        const auto binding = references->find(name);
        if (binding == references->end())
            throw LoweringError(hierarchical_read_signals.at(name).location,
                "hierarchical port has no elaborated binding: " + name);
        auto port = binding->second.signal;
        port.role = "internal";
        if (signals.emplace(name, port).second) {
            result.signals.push_back(port);
            result.combinational_equations.push_back({name, port.width, binding->second.expression, port.location});
        }
    }
    for (auto& [target_name, drivers] : packed_bit_drivers) {
        emit_packed_driver(target_name, drivers);
    }
    if (!four_state_integers.empty()) {
        for (const auto& equation : result.combinational_equations) four_state_integers.erase(equation.target);
        for (const auto& equation : result.next_state_equations) four_state_integers.erase(equation.target);
        for (const auto& name : four_state_integers) {
            const auto& signal = signals.at(name);
            result.combinational_equations.push_back({name, signal.width,
                {"literal", "'x", signal.width, signal.is_signed, signal.location, {}}, signal.location});
        }
    }

    std::map<std::size_t, const frontend::PropertyCheckSyntax*> generated_checks;
    index_generate_property_syntax(selected->generate_items, generated_checks);
    auto domains = result.clocks;
    for (const auto& scope : elaborated.top.generate_scopes) {
        if (!scope.property_token) continue;
        if (!dynamic_packed_reads && !four_state) {
            throw LoweringError(scope.location, "generated property requires event-mask synthesis or four-state lowering",
                frontend::InputDiagnosticKind::Unsupported);
        }
        const auto syntax = generated_checks.find(*scope.property_token);
        if (syntax == generated_checks.end())
            throw LoweringError(scope.location, "active generated property is missing from source syntax");
        auto check = *syntax->second;
        auto [visible, local_constants] = generated_symbols(scope.path, scope.genvar_values,
            scope.scoped_constants, scope.location, elaborated.top.generate_scopes, signals, constants);
        const auto local_clock = visible.find(*check.clock);
        if (local_clock == visible.end() || local_clock->second.role != "input" || local_clock->second.width != 1)
            throw LoweringError(check.location, "generated property clock must resolve to a one-bit input");
        const auto& clock = local_clock->second.name;
        if (std::find(domains.begin(), domains.end(), clock) == domains.end()) domains.push_back(clock);
        auto label = check.label.value_or("property_check_" + std::to_string(*scope.property_token));
        if (!scope.path.empty()) label = scope.path + "." + label;
        check.label = std::move(label);

        frontend::ParsedModule group;
        group.name = selected->name;
        group.property_checks.push_back(std::move(check));
        const SubprogramScope functions{selected->functions, selected->tasks, constants, {}, dynamic_packed_reads, nullptr,
            packed_reads, &top_generated_functions, scope.path, {}, false, elaborated.loop_expansion_nodes};
        if (!four_state) result.clocks.assign(1, clock);
        const auto start = result.next_state_equations.size();
        lower_top_checks(result, group, *selected_unit, visible, local_constants, {}, nullptr,
            dynamic_packed_reads, packed_reads, &functions);
        if (event_bindings) {
            for (auto index = start; index < result.next_state_equations.size(); ++index)
                event_bindings->state_domains.emplace(result.next_state_equations[index].target, clock);
        }
    }
    if (!four_state) result.clocks = std::move(domains);
    if (!event_bindings) {
        lower_top_checks(result, *selected, *selected_unit, signals, constants,
                         source_units, attach_standalone ? references : nullptr);
    } else if (attach_standalone && references != nullptr) {
        auto standalone_only = *selected;
        standalone_only.property_declarations.clear();
        standalone_only.property_checks.clear();
        auto event_domains = result.clocks;
        std::vector<std::string> clocks;
        for (const auto& unit : source_units) {
            std::map<std::string, const frontend::PropertyDeclarationSyntax*> declarations;
            for (const auto& declaration : unit.standalone_declarations) {
                if (!declarations.emplace(declaration.name, &declaration).second)
                    throw LoweringError(declaration.location, "duplicate property declaration '" + declaration.name + "'");
            }
            for (const auto& check : unit.standalone_checks) {
                auto name = check.clock.value_or("");
                if (check.property_reference) {
                    const auto declaration = declarations.find(*check.property_reference);
                    if (declaration == declarations.end())
                        throw LoweringError(check.location, "unresolved property reference '" + *check.property_reference + "'");
                    name = declaration->second->clock;
                }
                const auto clock = resolve_standalone_clock(name, selected->name, check.location, *references);
                const auto input = signals.find(clock);
                if (input == signals.end() || input->second.role != "input" || input->second.width != 1)
                    throw LoweringError(check.location, "SVA clock must resolve to a declared one-bit input port");
                if (std::find(clocks.begin(), clocks.end(), clock) == clocks.end()) clocks.push_back(clock);
                if (std::find(event_domains.begin(), event_domains.end(), clock) == event_domains.end())
                    event_domains.push_back(clock);
            }
        }
        for (const auto& clock : clocks) {
            result.clocks.assign(1, clock);
            const auto first_state = result.next_state_equations.size();
            lower_top_checks(result, standalone_only, *selected_unit, signals, constants,
                source_units, references, dynamic_packed_reads, packed_reads, nullptr, clock);
            for (auto equation = first_state; equation < result.next_state_equations.size(); ++equation)
                event_bindings->state_domains.emplace(result.next_state_equations[equation].target, clock);
        }
        result.clocks = std::move(event_domains);
    }
    if (dynamic_packed_reads || four_state) {
        for (const auto& [target, driver] : packed_bit_drivers) {
            (void)driver;
            split_comb_targets.insert(target);
        }
    }
    if (!split_comb_targets.empty()) separate_packed_driver_cycles(result, split_comb_targets);
    validate_combinational_acyclic(result);
    if (std::any_of(elaborated.top.generate_scopes.begin(), elaborated.top.generate_scopes.end(),
            [](const auto& scope) { return scope.startup_assertion_token.has_value(); })) {
        std::map<std::size_t, const frontend::GenerateSyntax*> checks;
        index_startup_assertion_syntax(selected->generate_items, checks);
        std::set<std::string> startup_scratch;
        for (const auto& scope : elaborated.top.generate_scopes) {
            if (!scope.startup_assertion_token) continue;
            if (!dynamic_packed_reads && !four_state) {
                throw LoweringError(scope.location, "startup assertion requires event-mask synthesis or four-state lowering",
                    frontend::InputDiagnosticKind::Unsupported);
            }
            const auto& node = *checks.at(*scope.startup_assertion_token);
            const auto& check = *node.startup_assertion;
            auto [visible, local_constants] = generated_symbols(scope.path, scope.genvar_values,
                scope.scoped_constants, scope.location, elaborated.top.generate_scopes, signals, constants);
            const SubprogramScope functions{selected->functions, selected->tasks, constants, {}, true, nullptr,
                packed_reads, &top_generated_functions, scope.path, {}, false, elaborated.loop_expansion_nodes};
            CombinationalEnvironment values;
            values.subprograms = &functions;
            std::optional<bool> truth;
            const auto evaluate = [&](const auto& lookup) {
                const auto condition = lower_process_expression(
                    check.condition, selected_unit->tokens, lookup, local_constants, values, 0, false, four_state);
                truth = ExpressionParser::constant_truth(condition);
            };
            if (check.setup) {
                std::set<std::string> targets;
                collect_process_targets(*check.setup, selected_unit->tokens, targets, functions);
                for (const auto& target : targets) {
                    const auto found = visible.find(target);
                    if (found == visible.end() || found->second.role != "internal" || found->second.name == target ||
                        found->second.unpacked_memory || found->second.unpacked_array ||
                        driven_targets.count(found->second.name) || sequential_targets.count(found->second.name)) {
                        throw LoweringError(check.location, "startup setup target '" + target +
                            "' must be a generate-local scratch variable", frontend::InputDiagnosticKind::Unsupported);
                    }
                    const auto& signal = found->second;
                    // An external use, including a hierarchical read, could observe startup writes.
                    // Check all parsed units before treating a generate local as scratch.
                    bool declaration_seen = false;
                    for (const auto& unit : source_units) {
                        for (std::size_t i = 0; i < unit.tokens.size(); ++i) {
                            const auto& token = unit.tokens[i];
                            if (token.kind != frontend::TokenKind::Identifier || token.text != target) continue;
                            if (&unit == selected_unit) {
                                if (i >= node.first_token && i < node.after_last_token) continue;
                                if (!declaration_seen && same_location(token.location, signal.location)) {
                                    declaration_seen = true;
                                    continue;
                                }
                            }
                            throw LoweringError(token.location, "startup scratch variable '" + target +
                                "' is referenced outside its startup block", frontend::InputDiagnosticKind::Unsupported);
                        }
                    }
                    if (!declaration_seen) {
                        throw LoweringError(signal.location, "startup scratch declaration cannot be resolved for '" +
                            target + "'", frontend::InputDiagnosticKind::Unsupported);
                    }
                    startup_scratch.insert(signal.name);
                    values.locals.insert(target);
                    values.values.emplace(target, TypedExpression{four_state ? "literal" : "constant",
                        four_state ? "'x" : "0", signal.width, signal.is_signed,
                        signal.location, {}});
                    values.assigned.emplace(target, ProcessCoverage{});
                }
                with_procedural_locals(*check.setup, selected_unit->tokens, visible, local_constants, values, four_state,
                    [&](const auto& lookup) {
                        ProcessExpansion expansion(elaborated.loop_expansion_nodes);
                        for (const auto& step : check.setup->body)
                            lower_combinational_statement(step, targets, selected_unit->tokens, lookup,
                                local_constants, values, four_state, &expansion);
                        evaluate(lookup);
                    });
            } else {
                evaluate(visible);
            }
            auto name = check.label.value_or("<unnamed>");
            if (!scope.path.empty()) name = scope.path + "." + name;
            if (!truth) {
                throw LoweringError(check.location, "startup assertion '" + name +
                    "' depends on runtime values and requires simulation-time scheduling",
                    frontend::InputDiagnosticKind::Unsupported);
            }
            if (!*truth) throw LoweringError(check.location, "startup assertion '" + name + "' is statically false");
        }
        result.signals.erase(std::remove_if(result.signals.begin(), result.signals.end(),
            [&](const auto& signal) { return startup_scratch.count(signal.name) != 0; }), result.signals.end());
        if (four_state) {
            result.combinational_equations.erase(std::remove_if(result.combinational_equations.begin(),
                result.combinational_equations.end(),
                [&](const auto& equation) { return startup_scratch.count(equation.target) != 0; }),
                result.combinational_equations.end());
        }
    }
    for (const auto& signal : selected->signals) {
        if (signal.implicit_wire && !driven_targets.count(signal.name) && !sequential_targets.count(signal.name)) {
            throw LoweringError(signal.location, "implicit wire '" + signal.name + "' has no driver",
                                frontend::InputDiagnosticKind::Unsupported);
        }
    }
    for (const auto& initial : result.initial_values) {
        if (initial.from_declaration && !sequential_targets.count(initial.signal)) {
            throw LoweringError(initial.location, "declaration initializer requires a sequential state variable: " +
                initial.signal, frontend::InputDiagnosticKind::Unsupported);
        }
    }
    for (const auto& signal : result.signals) {
        if (signal.role == "output" &&
            driven_targets.find(signal.name) == driven_targets.end() &&
            sequential_targets.find(signal.name) == sequential_targets.end()) {
            throw LoweringError(selected->location,
                "continuous-assignment-only TIR slice cannot resolve undriven output '" +
                signal.name + "'");
        }
    }
    return result;
}

bool packed_index_has_controlling_constant(const TypedExpression& expression) {
    return ExpressionParser::has_controlling_constant(expression);
}

bool fold_product_static_arithmetic(TypedExpression& expression) {
    return ExpressionParser::try_fold_static_arithmetic(expression);
}

TIRModule lower_continuous_assignments(
    const std::vector<frontend::SyntaxUnit>& source_units,
    const elaboration::ElaborationResult& elaborated) {
    if (!elaborated.top.memories.empty()) {
        throw LoweringError(elaborated.top.memories.front().element.location,
            "unpacked memory requires the development transition entry point",
            frontend::InputDiagnosticKind::Unsupported);
    }
    const bool has_standalone = std::any_of(source_units.begin(), source_units.end(),
        [](const auto& unit) { return !unit.standalone_checks.empty() || !unit.standalone_declarations.empty(); });
    HierarchyReferences references;
    const bool product_reads = elaborated.profile_id == frontend::kExpandedTwoStateProfile;
    auto model = lower_module(source_units, elaborated, has_standalone ? &references : nullptr, has_standalone,
        nullptr, product_reads ? PackedReadEncoding::Product : PackedReadEncoding::Legacy);
    if (product_reads) materialize_product_packed_reads(model);
    return model;
}

static void materialize_function_locals(TIRModule& model) {
    std::set<std::string> names;
    for (const auto& signal : model.signals) names.insert(signal.name);
    std::map<std::string, std::string> interned;
    std::vector<TIREquation> definitions;
    struct Scope {
        std::vector<TypedExpression>& operands;
        std::vector<std::string> resolved;
    };
    const auto rewrite = [&](const auto& self, TypedExpression& expression, Scope* scope) -> void {
        if (expression.kind == "local_scope") {
            Scope nested{expression.operands, std::vector<std::string>(expression.operands.size() - 1)};
            auto body = std::move(expression.operands.front());
            self(self, body, &nested);
            expression = std::move(body);
            return;
        }
        if (expression.kind == "local_ref") {
            if (!scope) throw std::logic_error("function local reference is missing its scope");
            const auto slot = static_cast<std::size_t>(std::stoull(expression.value));
            auto& name = scope->resolved.at(slot);
            if (name.empty()) {
                auto value = std::move(scope->operands.at(slot + 1));
                self(self, value, scope);
                auto [entry, inserted] = interned.try_emplace(expression_semantic_key(value));
                if (inserted) {
                    std::string candidate = "__q3a_function_local_" + std::to_string(definitions.size());
                    while (!names.insert(candidate).second) candidate += "_";
                    entry->second = std::move(candidate);
                    model.signals.emplace_back(entry->second, value.width, value.is_signed, "internal", value.location);
                    const auto location = value.location;
                    definitions.push_back({entry->second, value.width, std::move(value), location});
                }
                name = entry->second;
            }
            expression.kind = "signal";
            expression.value = name;
            return;
        }
        for (auto& operand : expression.operands) self(self, operand, scope);
    };
    for (auto* equations : {&model.combinational_equations, &model.next_state_equations}) {
        for (auto& equation : *equations) rewrite(rewrite, equation.expression, nullptr);
    }
    for (auto& property : model.properties) {
        if (property.disable_iff) rewrite(rewrite, *property.disable_iff, nullptr);
        for (auto* sequence : {&property.antecedent, property.consequent ? &*property.consequent : nullptr}) {
            if (!sequence) continue;
            for (auto& term : sequence->terms) rewrite(rewrite, term.predicate, nullptr);
            for (auto& edge : sequence->automaton.transitions) rewrite(rewrite, edge.predicate, nullptr);
        }
    }
    model.combinational_equations.insert(model.combinational_equations.end(),
        std::make_move_iterator(definitions.begin()), std::make_move_iterator(definitions.end()));
}

static void fold_static_event_aliases(TIRModule& model, const EventStateBindings& bindings) {
    std::map<std::string, TypedExpression*> definitions;
    for (auto& equation : model.combinational_equations) {
        if (equation.target_width == 1) definitions.emplace(equation.target, &equation.expression);
    }
    std::set<std::string> visited;
    const auto fold = [&](const auto& self, const std::string& name) -> void {
        if (!visited.insert(name).second) return;
        const auto it = definitions.find(name);
        if (it == definitions.end()) return;
        auto& original = *it->second;
        const auto* image = &original;
        bool selected = false;
        while (image->width == 1) {
            if (image->kind == "assignment_resize" && image->operands.front().width == 1) {
                image = &image->operands.front();
            } else if (image->kind == "conditional") {
                const auto guard = ExpressionParser::constant_truth(image->operands.front());
                if (!guard) break;
                image = &image->operands[*guard ? 1 : 2];
                selected = true;
            } else {
                break;
            }
        }
        if (selected && image->width == 1) {
            auto replacement = *image;
            convert_context_operand(replacement, original.width, original.is_signed);
            original = std::move(replacement);
            image = &original;
            while (image->kind == "assignment_resize" && image->operands.front().width == 1)
                image = &image->operands.front();
        }
        if (image->kind == "signal" && image->width == 1) self(self, image->value);
    };
    for (const auto& clock : model.clocks) fold(fold, clock);
    for (const auto& [target, reset] : bindings.async_resets) {
        (void)target;
        fold(fold, reset.signal);
    }
}

static TIRModule lower_event_domain_equations_impl(const std::vector<frontend::SyntaxUnit>& units,
    const elaboration::ElaborationResult& design, EventStateBindings& bindings,
    PackedReadEncoding packed_reads, bool attach_standalone, const std::function<void()>& checkpoint,
    bool isolate_comb_loop_limits) {
    const frontend::ParsedModule* selected = nullptr;
    const frontend::SyntaxUnit* source_unit = nullptr;
    for (const auto& unit : units) {
        for (const auto& module : unit.modules) {
            if (module.name == design.top.name) {
                selected = &module;
                source_unit = &unit;
            }
        }
    }
    if (!selected) throw std::invalid_argument("event-mask source does not contain the elaborated top");
    EventStateBindings collected;
    const bool has_standalone = attach_standalone && std::any_of(units.begin(), units.end(), [](const auto& unit) {
        return !unit.standalone_checks.empty() || !unit.standalone_declarations.empty();
    });
    HierarchyReferences hierarchy_references;
    auto model = lower_module(units, design,
        &hierarchy_references, has_standalone,
        &collected, packed_reads, checkpoint, isolate_comb_loop_limits);
    if (!selected->property_checks.empty()) {
        std::map<std::string, std::string> declaration_clocks;
        for (const auto& declaration : selected->property_declarations) {
            if (!declaration_clocks.emplace(declaration.name, declaration.clock).second) {
                throw LoweringError(declaration.location, "duplicate event-domain property declaration");
            }
        }
        auto domains = model.clocks;
        std::map<std::string, TIRSignal> signals;
        for (const auto& signal : model.signals) signals.emplace(signal.name, signal);
        const bool synthesis = frontend::is_event_mask_synthesis_profile(model.semantic_profile);
        std::map<std::string, frontend::ParsedModule> groups;
        for (std::size_t i = 0; i < selected->property_checks.size(); ++i) {
            auto check = selected->property_checks[i];
            auto clock = check.clock.value_or("");
            if (check.property_reference) {
                const auto found = declaration_clocks.find(*check.property_reference);
                if (found == declaration_clocks.end()) {
                    throw LoweringError(check.location, "unresolved event-domain property reference");
                }
                clock = found->second;
            } else if (!check.label) {
                check.label = "property_check_" + std::to_string(i + 1);
            }
            if (std::find(domains.begin(), domains.end(), clock) == domains.end()) {
                const auto input = signals.find(clock);
                if (!synthesis || input == signals.end() || input->second.role != "input" ||
                    input->second.width != 1) {
                    throw LoweringError(check.location, "property clock is not a declared RTL event domain",
                        frontend::InputDiagnosticKind::Unsupported);
                }
                domains.push_back(clock);
            }
            groups[clock].property_checks.push_back(std::move(check));
        }
        std::map<std::string, TIRConstant> constants;
        for (const auto& constant : model.parameters) constants.emplace(constant.name, constant);
        for (auto& [clock, group] : groups) {
            group.name = selected->name;
            group.property_declarations = selected->property_declarations;
            group.functions = selected->functions;
            model.clocks.assign(1, clock);
            const auto first_generated_state = model.next_state_equations.size();
            lower_top_checks(model, group, *source_unit, signals, constants, {}, &hierarchy_references,
                frontend::is_event_mask_synthesis_profile(model.semantic_profile), packed_reads);
            for (auto i = first_generated_state; i < model.next_state_equations.size(); ++i) {
                collected.state_domains.emplace(model.next_state_equations[i].target, clock);
            }
        }
        model.clocks = domains;
    }
    if (frontend::is_event_mask_synthesis_profile(model.semantic_profile)) {
        materialize_function_locals(model);
        fold_static_event_aliases(model, collected);
        for (auto* equations : {&model.combinational_equations, &model.next_state_equations}) {
            for (auto& equation : *equations) ExpressionParser::lower_event_division(equation.expression);
        }
        for (auto& property : model.properties) {
            const auto fold_sequence = [](TIRSequence& sequence) {
                for (auto& term : sequence.terms) ExpressionParser::lower_event_division(term.predicate);
                for (auto& transition : sequence.automaton.transitions) {
                    ExpressionParser::lower_event_division(transition.predicate);
                }
            };
            if (property.disable_iff) ExpressionParser::lower_event_division(*property.disable_iff);
            fold_sequence(property.antecedent);
            if (property.consequent) fold_sequence(*property.consequent);
        }
    }
    bindings = std::move(collected);
    return model;
}

TIRModule lower_event_domain_equations(const std::vector<frontend::SyntaxUnit>& units,
    const elaboration::ElaborationResult& design, EventStateBindings& bindings, PackedReadEncoding packed_reads,
    const std::function<void()>& checkpoint, bool isolate_comb_loop_limits) {
    return lower_event_domain_equations_impl(units, design, bindings, packed_reads, true, checkpoint,
        isolate_comb_loop_limits);
}

void attach_exact_memory_source_properties(TIRModule& model, const frontend::SyntaxUnit& unit,
    const frontend::ParsedModule& declaration, const elaboration::ElaboratedModule& elaborated) {
    std::map<std::string, TIRSignal> visible;
    for (const auto* declared : {&elaborated.ports, &elaborated.signals}) {
        for (const auto& source : *declared) {
            const auto match = std::find_if(model.signals.begin(), model.signals.end(),
                [&](const auto& signal) { return signal.name == source.name; });
            if (match == model.signals.end()) {
                throw LoweringError(source.location, "memory property signal is missing from the transition model");
            }
            visible.emplace(source.name, *match);
        }
    }
    model.parameters.clear();
    std::map<std::string, TIRConstant> constants;
    const auto add_constants = [&](const auto& declarations, const char* kind) {
        for (const auto& value : declarations) {
            TIRConstant constant{value.name, kind, value.value, value.width, value.is_signed,
                value.location, value.packed_bounds, value.wide_value, value.packed_members, value.packed_dimensions,
                value.unpacked_array, value.enum_type, value.array_elements};
            constants.emplace(value.name, constant);
            model.parameters.push_back(std::move(constant));
        }
    };
    add_constants(elaborated.parameters, "parameter");
    add_constants(elaborated.localparams, "localparam");
    lower_top_checks(model, declaration, unit, visible, constants, {}, nullptr);
}

namespace {

template<class Output>
void serialize_tir_into(Output& output, const TIRModule& module, std::string_view cnf_encoding) {
    output += "{\"schema_version\":" +
        quote_json_string(module.schema_version) +
        ",\"semantic_profile\":" + quote_json_string(module.semantic_profile) +
        ",\"input_sha256\":" + quote_json_string(module.input_hash) +
        ",\"top_module\":" + quote_json_string(module.name) +
        (cnf_encoding.empty() ? "" : ",\"cnf_encoding\":\"" + std::string(cnf_encoding) + "\"") +
        ",\"signals\":[";
    for (std::size_t i = 0; i < module.signals.size(); ++i) {
        if (i != 0) output.push_back(',');
        const auto& signal = module.signals[i];
        output += "{\"name\":" + quote_json_string(signal.name) +
            ",\"width\":" + std::to_string(signal.width) +
            ",\"signed\":" + (signal.is_signed ? "true" : "false") +
            ",\"role\":" + quote_json_string(signal.role) +
            ",\"source\":{" +
            "\"file\":" + quote_json_string(signal.location.file) +
            ",\"line\":" + std::to_string(signal.location.line) +
            ",\"column\":" + std::to_string(signal.location.column) + "}}";
    }
    output += "],\"parameters\":[";
    for (std::size_t i = 0; i < module.parameters.size(); ++i) {
        if (i != 0) output.push_back(',');
        const auto& parameter = module.parameters[i];
        output += "{\"name\":" + quote_json_string(parameter.name) +
            ",\"kind\":" + quote_json_string(parameter.kind) +
            ",\"value\":" + (parameter.array_elements ? "null" : parameter.wide_value ?
                quote_json_string(elaboration::integral_value_text(parameter.value, parameter.is_signed, parameter.wide_value)) :
                elaboration::integral_value_text(parameter.value, parameter.is_signed)) +
            ",\"width\":" + std::to_string(parameter.width) +
            ",\"signed\":" + (parameter.is_signed ? "true" : "false");
        if (parameter.array_elements) {
            output += ",\"array_elements\":[";
            for (std::size_t entry = 0; entry < parameter.array_elements->size(); ++entry) {
                if (entry) output.push_back(',');
                output += quote_json_string(elaboration::packed_literal_text(parameter.array_elements->at(entry)));
            }
            output.push_back(']');
        }
        output += ",\"source\":{"
            "\"file\":" + quote_json_string(parameter.location.file) +
            ",\"line\":" + std::to_string(parameter.location.line) +
            ",\"column\":" + std::to_string(parameter.location.column) + "}}";
    }
    if (!module.four_state_async_resets.empty()) {
        output += "],\"four_state_async_resets\":[";
        const char* separator = "";
        for (const auto& [reset, active_high] : module.four_state_async_resets) {
            output += std::string(separator) + "{\"input\":" + quote_json_string(reset) +
                ",\"active_high\":" + (active_high ? "true" : "false") +
                ",\"interval_input\":" + quote_json_string(four_state_reset_marker(reset)) + "}";
            separator = ",";
        }
    }
    output += "],\"clocks\":[";
    for (std::size_t i = 0; i < module.clocks.size(); ++i) {
        if (i != 0) output.push_back(',');
        output += quote_json_string(module.clocks[i]);
    }
    if (module.four_state_mixed_edges()) output += "],\"four_state_sampling_edge\":\"mixed\",\"history_guards\":[";
    else if (module.four_state_falling_edge) output += "],\"four_state_sampling_edge\":\"negedge\",\"history_guards\":[";
    else output += "],\"history_guards\":[";
    for (std::size_t i = 0; i < module.history_guards.size(); ++i) {
        if (i != 0) output.push_back(',');
        const auto& guard = module.history_guards[i];
        output += "{\"clock\":" + quote_json_string(guard.clock) +
            ",\"delay\":" + std::to_string(guard.delay) +
            ",\"initially_valid\":false," +
            "\"state_chain_initial_value\":\"0\"," +
            "\"valid_after_samples\":" + std::to_string(guard.delay) +
            ",\"reset_behavior\":\"retains_across_reset\",\"valid_signal\":" +
            quote_json_string(guard.valid_signal) + ",\"state_chain\":[";
        for (std::size_t stage = 0; stage < guard.state_chain.size(); ++stage) {
            if (stage != 0) output.push_back(',');
            output += quote_json_string(guard.state_chain[stage]);
        }
        output += "]}";
    }
    output += "],\"initial_values\":[";
    for (std::size_t i = 0; i < module.initial_values.size(); ++i) {
        if (i != 0) output.push_back(',');
        const auto& initial = module.initial_values[i];
        output += "{\"signal\":" + quote_json_string(initial.signal) +
            ",\"value\":" + (initial.value.width() <= 64
                ? initial.value.decimal() : quote_json_string("0x" + initial.value.hex())) +
            ",\"source\":{\"file\":" + quote_json_string(initial.location.file) +
            ",\"line\":" + std::to_string(initial.location.line) +
            ",\"column\":" + std::to_string(initial.location.column) + "}}";
    }
    const auto serialize_sequence = [](const TIRSequence& sequence) {
        std::string serialized = "{\"terms\":[";
        for (std::size_t term_index = 0;
             term_index < sequence.terms.size(); ++term_index) {
            if (term_index != 0) serialized.push_back(',');
            const auto& term = sequence.terms[term_index];
            serialized += "{\"delay_from_previous\":" +
                std::to_string(term.delay_from_previous) +
                ",\"repeat_min\":" + std::to_string(term.repeat_min) +
                ",\"repeat_max\":" + std::to_string(term.repeat_max) +
                ",\"source\":{\"file\":" +
                quote_json_string(term.location.file) +
                ",\"line\":" + std::to_string(term.location.line) +
                ",\"column\":" + std::to_string(term.location.column) +
                "},\"predicate\":" +
                serialize_expression(term.predicate) + "}";
        }
        serialized += "],\"automaton\":{\"state_count\":" +
            std::to_string(sequence.automaton.state_count) +
            ",\"start_state\":" +
            std::to_string(sequence.automaton.start_state) +
            ",\"accepting_state\":" +
            std::to_string(sequence.automaton.accepting_state) +
            ",\"transitions\":[";
        for (std::size_t index = 0;
             index < sequence.automaton.transitions.size(); ++index) {
            if (index != 0) serialized.push_back(',');
            const auto& transition = sequence.automaton.transitions[index];
            serialized += "{\"source_state\":" +
                std::to_string(transition.source_state) +
                ",\"target_state\":" +
                std::to_string(transition.target_state) +
                ",\"delay_cycles\":" +
                std::to_string(transition.delay_cycles) +
                ",\"repeat_min\":" +
                std::to_string(transition.repeat_min) +
                ",\"repeat_max\":" +
                std::to_string(transition.repeat_max) +
                ",\"predicate\":" +
                serialize_expression(transition.predicate) +
                ",\"source\":{\"file\":" +
                quote_json_string(transition.location.file) +
                ",\"line\":" +
                std::to_string(transition.location.line) +
                ",\"column\":" +
                std::to_string(transition.location.column) + "}}";
        }
        serialized += "]}}";
        return serialized;
    };
    output += "],\"properties\":[";
    for (std::size_t i = 0; i < module.properties.size(); ++i) {
        if (i != 0) output.push_back(',');
        const auto& property = module.properties[i];
        output += "{\"name\":" + quote_json_string(property.name) +
            ",\"kind\":" + quote_json_string(property.kind) +
            ",\"clock\":" + quote_json_string(property.clock);
        if (module.four_state_mixed_edges()) {
            output += ",\"sampling_edge\":" + quote_json_string(property.falling_edge ? "negedge" : "posedge");
        }
        output += ",\"implication\":" + quote_json_string(property.implication) +
            ",\"history_guard_delay\":" +
            std::to_string(property.history_guard_delay) +
            ",\"history_guard_signal\":" +
            (property.history_guard_signal.empty()
                ? std::string("null")
                : quote_json_string(property.history_guard_signal)) +
            ",\"split_history_guards\":" +
            std::string(property.split_history_guards ? "true" : "false") +
            ",\"antecedent_history_guard_delay\":" +
            std::to_string(property.antecedent_history_guard_delay) +
            ",\"antecedent_history_guard_signal\":" +
            (property.antecedent_history_guard_signal.empty()
                ? std::string("null")
                : quote_json_string(property.antecedent_history_guard_signal)) +
            ",\"consequent_history_guard_delay\":" +
            std::to_string(property.consequent_history_guard_delay) +
            ",\"consequent_history_guard_signal\":" +
            (property.consequent_history_guard_signal.empty()
                ? std::string("null")
                : quote_json_string(property.consequent_history_guard_signal)) +
            ",\"source\":{\"file\":" +
            quote_json_string(property.location.file) +
            ",\"line\":" + std::to_string(property.location.line) +
            ",\"column\":" + std::to_string(property.location.column) +
            "},\"antecedent\":" +
            serialize_sequence(property.antecedent) +
            ",\"consequent\":";
        output += property.consequent
            ? serialize_sequence(*property.consequent) : "null";
        output.push_back('}');
    }
    output += std::string("],\"initial_state\":\"") +
        (module.initial_values.empty() ? "unconstrained" : "partially_constrained") +
        "\",\"combinational_equations\":[";
    for (std::size_t i = 0; i < module.combinational_equations.size(); ++i) {
        if (i != 0) output.push_back(',');
        const auto& equation = module.combinational_equations[i];
        output += "{\"target\":" + quote_json_string(equation.target) +
            ",\"target_width\":" + std::to_string(equation.target_width) +
            ",\"source\":{" +
            "\"file\":" + quote_json_string(equation.location.file) +
            ",\"line\":" + std::to_string(equation.location.line) +
            ",\"column\":" + std::to_string(equation.location.column) + "}" +
            ",\"expression\":";
        append_expression(output, equation.expression);
        output.push_back('}');
    }
    output += "],\"next_state_equations\":[";
    for (std::size_t i = 0; i < module.next_state_equations.size(); ++i) {
        if (i != 0) output.push_back(',');
        const auto& equation = module.next_state_equations[i];
        output += "{\"target\":" + quote_json_string(equation.target) +
            ",\"target_width\":" + std::to_string(equation.target_width);
        if (module.four_state_mixed_edges()) {
            output += ",\"sampling_edge\":" + quote_json_string(equation.falling_edge ? "negedge" : "posedge");
            if (equation.four_state_async_reset) {
                output += ",\"async_reset\":" + quote_json_string(equation.four_state_async_reset->signal);
            }
        }
        output += ",\"source\":{"
            "\"file\":" + quote_json_string(equation.location.file) +
            ",\"line\":" + std::to_string(equation.location.line) +
            ",\"column\":" + std::to_string(equation.location.column) + "}" +
            ",\"expression\":";
        append_expression(output, equation.expression);
        output.push_back('}');
    }
    output += "]}";
}

struct TirStreamOutput {
    std::ostream& stream;
    void operator+=(std::string_view fragment) {
        stream.write(fragment.data(), static_cast<std::streamsize>(fragment.size()));
    }
    void push_back(char value) { stream.put(value); }
};

} // namespace

std::string serialize_tir(const TIRModule& module) {
    std::string output;
    serialize_tir_into(output, module, module.cnf_encoding);
    return output;
}

void write_tir(std::ostream& output, const TIRModule& module, std::string_view cnf_encoding) {
    TirStreamOutput writer{output};
    serialize_tir_into(writer, module, cnf_encoding);
}

} // namespace q3a::lowering
