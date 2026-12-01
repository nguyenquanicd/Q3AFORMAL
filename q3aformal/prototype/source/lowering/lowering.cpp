#include "state_transition.hpp"
#include "packed_value.hpp"
#include "unsized_based_literal.hpp"
#include "event_mask_source.hpp"
#include "../frontend/decimal_literal.hpp"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <string_view>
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

std::string json_string(const std::string& value) {
    std::string result = "\"";
    for (const unsigned char ch : value) {
        switch (ch) {
        case '"': result += "\\\""; break;
        case '\\': result += "\\\\"; break;
        case '\b': result += "\\b"; break;
        case '\f': result += "\\f"; break;
        case '\n': result += "\\n"; break;
        case '\r': result += "\\r"; break;
        case '\t': result += "\\t"; break;
        default:
            if (ch < 0x20) {
                static constexpr char hex[] = "0123456789abcdef";
                result += "\\u00";
                result.push_back(hex[ch >> 4]);
                result.push_back(hex[ch & 0x0f]);
            } else {
                result.push_back(static_cast<char>(ch));
            }
        }
    }
    result.push_back('"');
    return result;
}

std::string serialize_expression(const TypedExpression& expression) {
    std::string output = "{\"kind\":" + json_string(expression.kind) +
        ",\"value\":" + json_string(expression.value) +
        ",\"width\":" + std::to_string(expression.width) +
        ",\"signed\":" + (expression.is_signed ? "true" : "false") +
        ",\"source\":{" +
        "\"file\":" + json_string(expression.location.file) +
        ",\"line\":" + std::to_string(expression.location.line) +
        ",\"column\":" + std::to_string(expression.location.column) + "}" +
        ",\"operands\":[";
    for (std::size_t i = 0; i < expression.operands.size(); ++i) {
        if (i != 0) output.push_back(',');
        output += serialize_expression(expression.operands[i]);
    }
    output += "]}";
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

bool is_shift(const TypedExpression& expression) {
    return expression.kind == "binary" && expression.operands.size() == 2 &&
        frontend::is_shift_operator(expression.value);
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
    return is_context_operator(expression) || is_shift(expression) ||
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
    // The shift count and the conditional predicate have their own type.
    const std::size_t first = is_conditional(expression) ? 1 : 0;
    const auto end = is_shift(expression)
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

int operator_precedence(const std::string& op) {
    if (op == "||") return 1;
    if (op == "&&") return 2;
    if (op == "|") return 3;
    if (op == "^" || op == "~^" || op == "^~") return 4;
    if (op == "&") return 5;
    if (op == "==" || op == "!=" || op == "===" || op == "!==" ||
        op == "==?" || op == "!=?") return 6;
    if (op == "<" || op == "<=" || op == ">" || op == ">=" || op == "inside") return 7;
    if (frontend::is_shift_operator(op)) return 8;
    if (op == "+" || op == "-") return 9;
    if (op == "*" || op == "/" || op == "%") return 10;
    if (op == "**") return 11;
    return -1;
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
};

struct SubprogramExpansion {
    std::set<std::string> active;
    std::size_t remaining_nodes = 65536;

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

TypedExpression memory_index_matches(const TypedExpression& address, std::uint64_t element,
                                     const frontend::SourceLocation& location) {
    const auto positive_bits = address.width - static_cast<std::uint64_t>(address.is_signed);
    if (positive_bits < 64 && (element >> positive_bits) != 0) {
        return {"literal", "1'b0", 1, false, location, {}};
    }
    return {"binary", "==", 1, false, location,
        {address, {"constant", std::to_string(element), address.width, address.is_signed, location, {}}}};
}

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

    TypedExpression parse(bool assignment = false) {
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
    static void fold_constant_division(TypedExpression& expression) {
        for (auto& operand : expression.operands) fold_constant_division(operand);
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
        const auto value = bits(expression.operands.at(0)).quotient_or_remainder(
            divisor, expression.value == "%", expression.is_signed);
        expression.kind = "constant";
        expression.value = std::to_string(expression.width) + "'h" + value.hex();
        expression.operands.clear();
    }

    TypedExpression parse_packed_destination(const char* enum_selection_diagnostic) {
        enum_selection_diagnostic_ = enum_selection_diagnostic;
        resolving_destination_ = true;
        packed_reads_ = PackedReadEncoding::Legacy; // Dynamic lvalues use the explicit guarded write tree.
        return parse();
    }

    std::int64_t evaluate_constant_integer(
        const TypedExpression& expression) const {
        return constant_integer(expression);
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
            const auto precedence = operator_precedence(op);
            if (precedence < minimum_precedence) break;
            const auto op_token = advance();
            if (op == "inside") {
                left = parse_membership(std::move(left), op_token.location);
                continue;
            }
            auto right = parse_expression(precedence + (op == "**" ? 0 : 1));
            const bool predicate = op == "&&" || op == "||" || op == "==" ||
                op == "!=" || op == "===" || op == "!==" ||
                op == "==?" || op == "!=?" ||
                op == "<" || op == "<=" || op == ">" || op == ">=";
            const bool shift = frontend::is_shift_operator(op);
            const auto width = predicate ? std::uint64_t{1}
                : (shift ? left.width : std::max(left.width, right.width));
            const auto is_signed = shift ? left.is_signed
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
        bool unpacked_array = false;
        if (declaration.unpacked_range) {
            ExpressionParser left(tokens, declaration.unpacked_range->left, no_signals, constants, 0);
            ExpressionParser right(tokens, declaration.unpacked_range->right, no_signals, constants, 0);
            const frontend::PackedBounds bounds{left.evaluate_constant_integer(left.parse()),
                right.evaluate_constant_integer(right.parse())};
            const auto count = frontend::packed_extent(bounds);
            constexpr std::uint64_t local_array_bit_limit = 4096;
            if (type.width == 0 || count == 0 || count > local_array_bit_limit / type.width) {
                throw LoweringError(declaration.location,
                    "unpacked subprogram local exceeds the 4096-bit packed profile limit",
                    frontend::InputDiagnosticKind::Unsupported);
            }
            type.width *= count;
            type.packed_dimensions.insert(type.packed_dimensions.begin(), {bounds, type.is_signed});
            type.is_signed = false;
            unpacked_array = true;
        }
        return {type.name, type.width, type.is_signed, "function", type.location,
            type.packed_left_index, type.packed_right_index, std::move(type.packed_members),
            std::move(type.packed_dimensions), unpacked_array, std::move(type.enum_type)};
    }

    static TypedExpression subprogram_boundary(TypedExpression expression, const TIRSignal& type) {
        const auto location = expression.location;
        // A call/argument has its declared type even when the caller widens the surrounding expression.
        return {"assignment_resize", "assignment", type.width, type.is_signed, location, {std::move(expression)}};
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

    TypedExpression parse_function_call(const frontend::Token& token, const std::string& name) {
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
            function.package_name, dynamic_packed_reads_, nullptr, packed_reads_,
            generated ? subprograms_->generated_functions : nullptr,
            generated ? generated->scope_path : std::string_view{}};

        SubprogramExpansion local_expansion;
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
            arguments.emplace(type.name, subprogram_boundary(std::move(argument), type));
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
        return subprogram_boundary(std::move(body), type);
    }

    TypedExpression parse_select_index() {
        const auto diagnostic = std::exchange(enum_selection_diagnostic_, nullptr);
        auto index = parse_expression();
        enum_selection_diagnostic_ = diagnostic;
        return index;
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
            auto position = index_ - 1;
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
                return {"assignment_resize", "assignment", width, cast->is_signed, token.location,
                    {std::move(operand)}, descriptor->second.enum_type ? descriptor->second.enum_type : cast->enum_type};
            }
            if (accept("(")) return parse_function_call(token, name);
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
                    token.location, {}, signal->second.enum_type};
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
                        ? constant->second.array_elements.get() : nullptr);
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
                const auto indexed_read = [&] {
                    if (member) {
                        throw LoweringError(select_location, "packed struct field requires a constant bit or part select",
                            frontend::InputDiagnosticKind::Unsupported);
                    }
                    normalize_expression_context(index);
                    const auto bound = [&](std::int64_t value) {
                        return TypedExpression{"constant", std::to_string(value), 64, true,
                            select_location, {}};
                    };
                    if (index_ < end_ && current().text == "[") {
                        throw LoweringError(select_location, "nested variable selects are outside the four-state subset");
                    }
                    return TypedExpression{indexed ? "indexed_part" : "indexed_bit",
                        indexed ? (indexed->increasing ? "+:" : "-:") : "packed",
                        indexed ? static_cast<std::uint64_t>(indexed->count) : 1, false, select_location,
                        {std::move(expression), std::move(index), bound(bounds->first), bound(bounds->second)}};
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
                    if (dynamic_packed_reads_ && !part_select && !member)
                        return lower_variable_packed_bit(expression, std::move(index), *bounds, select_location);
                    throw;
                } catch (const std::invalid_argument& error) {
                    if (four_state_ && !part_select) return indexed_read();
                    if (dynamic_packed_reads_ && !part_select && !member)
                        return lower_variable_packed_bit(expression, std::move(index), *bounds, select_location);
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
                    field.dimensions, relative_offset, field.width);
            } else if (field.bounds) {
                selected = lower_packed_dimensions(std::move(selected.expression),
                    {{*field.bounds, false}}, relative_offset, field.width);
            } else {
                throw LoweringError(location, "select requires a field with declared packed bounds");
            }
        }
        return std::move(selected.expression);
    }

    static TypedExpression table_element(const PackedValue& bits, const frontend::SourceLocation& location) {
        return {"constant", elaboration::packed_literal_text(bits), bits.width(), false, location, {}};
    }

    PackedElementSelection lower_packed_dimensions(TypedExpression storage,
            const std::vector<frontend::PackedDimension>& dimensions, std::uint64_t offset,
            std::uint64_t width, bool unpacked_array = false,
            const std::vector<PackedValue>* table = nullptr) {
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
            std::optional<std::int64_t> first;
            try {
                first = constant_integer(index);
            } catch (const LoweringError&) {
                if (!four_state_element && (!dynamic_packed_reads_ || selected_range)) throw;
            }
            const auto* elements = dimension == dimensions.begin() ? table : nullptr;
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
        normalize_expression_context(index);
        const auto [lower, upper] = std::minmax(bounds.first, bounds.second);
        // An exact unsigned selector covers every element in this range.
        // Keep the packed read as a shift and fixed slice when it would
        // otherwise replicate a large candidate tree at every loop iteration.
        const bool complete_domain = !table && !index.is_signed && index.width != 0 && index.width <= 12 && lower == 0 &&
            static_cast<std::uint64_t>(upper) + 1 == (std::uint64_t{1} << index.width) &&
            storage.width == (static_cast<std::uint64_t>(upper) + 1) * element_width;
        if (packed_reads_ != PackedReadEncoding::Legacy && complete_domain) {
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
                location.file + ":" + std::to_string(index_), element_width, false, location, std::move(identity)};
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
            if (table || packed_reads_ != PackedReadEncoding::Checked || count != storage.width / element_width ||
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

    TypedExpression parse_memory_read(const TypedExpression& storage, const UnpackedMemoryShape& shape) {
        const auto source_index = index_;
        if (!accept("[")) fail("unpacked memory access requires an element index");
        auto address = parse_expression();
        if (!accept("]")) fail("expected ']' after memory element index");
        normalize_expression_context(address);
        const auto& location = storage.location;
        const auto read = [&](std::uint64_t element) {
            auto value = process_slice(storage, (element - shape.first) * shape.element_width,
                                       shape.element_width, location);
            value.is_signed = shape.element_signed;
            return value;
        };
        auto fallback = TypedExpression{"memory_invalid", storage.value + "." + std::to_string(source_index),
            shape.element_width, shape.element_signed, location, {address}};
        if (!try_memory_constant(address, shape, fallback, read)) {
            for (auto element = shape.first; element <= shape.last; ++element) {
                const auto enable = memory_index_matches(address, element, location);
                if (enable.kind == "literal") continue;
                fallback = {"conditional", "?:", shape.element_width, shape.element_signed, location,
                    {enable, read(element), std::move(fallback)}};
            }
        }
        if (accept("[")) {
            const auto select_location = tokens_[index_ - 1].location;
            if (!shape.element_packed_bounds) {
                throw LoweringError(select_location,
                    "packed select requires a declared packed vector element",
                    frontend::InputDiagnosticKind::Unsupported);
            }
            const auto first = constant_integer(parse_select_index());
            std::optional<std::int64_t> last;
            if (accept(":")) last = constant_integer(parse_select_index());
            const auto indexed = last ? std::nullopt : parse_indexed_part_select();
            if (!accept("]")) {
                throw LoweringError(select_location, "expected ']' after packed memory-element select");
            }
            frontend::PackedSelection selected{};
            try {
                selected = indexed
                    ? frontend::resolve_indexed_part_select(*shape.element_packed_bounds,
                        shape.element_width, first, *indexed)
                    : frontend::resolve_packed_select(*shape.element_packed_bounds,
                        shape.element_width, first, last);
            } catch (const std::invalid_argument& error) {
                throw LoweringError(select_location, error.what());
            }
            fallback = process_slice(fallback, selected.offset, selected.width, select_location);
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
        const auto element = static_cast<std::uint64_t>(index);
        if (index >= 0 && element >= shape.first && element <= shape.last) fallback = read(element);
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
            if (is_shift(expression)) {
                const auto distance = evaluate_bound_bits(right);
                if (op != ">>>" && right.is_signed && distance.bit(right.width - 1)) {
                    throw LoweringError(right.location, "negative constant shift distances are unsupported");
                }
                const bool sign_fill = op == ">>>" && expression.is_signed && a.bit(width - 1);
                const auto count = distance.fits(64) ? std::min(distance.to_uint64(), width) : width;
                return a.shifted(count, op.front() == '<', sign_fill);
            }
            const auto b = operand_bits(right);
            if (op == "+" || op == "-") return a.add(b, op == "-");
            if (op == "*") return a.multiply(b);
            if (op == "**") {
                const auto exponent = evaluate_bound_bits(right);
                if (right.is_signed && exponent.bit(exponent.width() - 1)) {
                    throw LoweringError(right.location, "negative exponent in constant loop expression");
                }
                auto result_value = PackedValue(width, 1);
                auto base = a;
                for (std::size_t bit = 0; bit < exponent.width(); ++bit) {
                    if (exponent.bit(bit)) result_value = result_value.multiply(base);
                    if (bit + 1 < exponent.width()) base = base.multiply(base);
                }
                return result_value;
            }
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

    const std::vector<frontend::Token>& tokens_;
    std::size_t index_;
    std::size_t end_;
    const std::map<std::string, TIRSignal>& signals_;
    const std::map<std::string, TIRConstant>& constants_;
    std::uint64_t context_width_;
    bool four_state_;
    const SubprogramScope* subprograms_;
    SubprogramExpansion* subprogram_expansion_;
    bool dynamic_packed_reads_;
    bool compact_loop_reads_;
    PackedReadEncoding packed_reads_;
    bool has_streaming_pack_ = false;
    bool resolving_destination_ = false;
    const char* enum_selection_diagnostic_ = nullptr;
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
    std::set<std::string>* active_tasks = nullptr, std::set<std::string> readonly = {});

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
    std::set<std::string>* active_tasks, std::set<std::string> readonly) {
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
    } else if (active_tasks && statement.loop && !statement.loop->declares_variable &&
               !locals.count(statement.loop->variable)) {
        throw LoweringError(statement.location, "a task loop counter must be local to the task",
                            frontend::InputDiagnosticKind::Unsupported);
    }
    const auto collect = [&](const auto& statements) {
        for (const auto& child : statements) {
            collect_process_targets(child, tokens, targets, scope, locals, active_tasks, readonly);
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
        return {"conditional", value.value, width, false, value.location,
            {value.operands[0], process_slice(value.operands[1], offset, width, location),
             process_slice(value.operands[2], offset, width, location)}};
    }
    if (value.kind == "select") {
        return process_slice(value.operands[0], std::stoull(value.operands[1].value) + offset, width, location);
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
    static constexpr std::size_t node_limit = 65536;

    void check_expression(const TypedExpression& expression, const frontend::SourceLocation& location) {
        auto physical_nodes = node_limit;
        check_node(expression, location, physical_nodes, 0);
    }

private:
    struct TermSize {
        std::size_t nodes;
        std::size_t relative_depth;
    };
    std::size_t remaining_nodes = node_limit;
    std::map<std::string, TermSize> charged_loop_terms;
    std::size_t loop_term_cache_bytes = 0;

    [[noreturn]] static void too_large(const frontend::SourceLocation& location) {
        throw LoweringError(location, "expanded procedural loop expression exceeds the size limit",
            frontend::InputDiagnosticKind::Unsupported);
    }

    std::size_t check_node(const TypedExpression& expression, const frontend::SourceLocation& location,
                           std::size_t& physical_nodes, std::size_t depth, bool loop_terms = false) {
        if (remaining_nodes == 0 || physical_nodes == 0 || depth > 256) too_large(location);
        --remaining_nodes;
        --physical_nodes;
        auto maximum_depth = depth;
        const bool reduction = expression.kind == "unary" && expression.value == "|";
        for (const auto& operand : expression.operands) {
            const auto child_depth = loop_terms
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
            if (nodes > physical_nodes || depth + relative_depth > 256) too_large(location);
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
    if (constants.count(loop.variable) || (loop.declares_variable && variable != signals.end())) {
        throw LoweringError(statement.location, "procedural loop variable shadows an existing name",
            frontend::InputDiagnosticKind::Unsupported);
    }
    if (!loop.declares_variable && (variable == signals.end() || variable->second.role != "local" ||
        variable->second.width != 32 || (!loop.allow_unsigned && !variable->second.is_signed))) {
        throw LoweringError(statement.location, loop.allow_unsigned ?
            "procedural for requires a block-local 32-bit counter" :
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
        if (signals.count(name) || constants.count(name)) {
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
        a.is_signed == b.is_signed && a.enum_type == b.enum_type &&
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
    environment.values.at(loop.variable) = TypedExpression{"constant",
        elaboration::integral_value_text(counter.value, counter.is_signed), counter.width, counter.is_signed,
        statement.location, {}};
    environment.assigned.at(loop.variable).write({0, counter.width}, counter.width);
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
    if (expression.kind == "select" && expression.operands[0].kind == "signal") {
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
        if (environment.locals.count(expression.value) && !environment.assigned.at(expression.value).whole) {
            throw LoweringError(expression.location,
                "procedural local '" + expression.value + "' is read before a complete assignment",
                frontend::InputDiagnosticKind::Unsupported);
        }
        const auto value = environment.values.find(expression.value);
        if (value != environment.values.end()) {
            auto captured = value->second;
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
    if (result.kind == "select" && expression.operands[0].kind == "signal") {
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
    bool assignment, bool four_state) {
    auto expression = ExpressionParser(tokens, span, signals, constants,
        context_width, four_state, environment.subprograms, environment.subprogram_expansion,
        false, environment.compact_loop_reads).parse(assignment);
    return substitute_process_values(expression, environment);
}

TypedExpression merge_procedural_value(const TypedExpression& condition, const TypedExpression& yes,
    const TypedExpression& no, const frontend::SourceLocation& location) {
    if (same_loop_value(yes, no)) return no;
    if (yes.kind != "concatenation" || no.kind != "concatenation" || yes.width != no.width ||
        yes.is_signed != no.is_signed || yes.enum_type || no.enum_type ||
        yes.operands.size() != no.operands.size() ||
        !std::equal(yes.operands.begin(), yes.operands.end(), no.operands.begin(),
            [](const auto& left, const auto& right) { return left.width == right.width; })) {
        return procedural_choice(condition, yes, no, location);
    }
    // Preserve the shared slices of a packed value when both arms write the
    // same subrange. Otherwise repeated partial writes duplicate the whole prefix.
    auto merged = no;
    for (std::size_t index = 0; index < merged.operands.size(); ++index) {
        if (!same_loop_value(yes.operands[index], no.operands[index])) {
            merged.operands[index] = procedural_choice(condition, yes.operands[index], no.operands[index], location);
        }
    }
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
        const bool aliases_signal = std::any_of(scoped.begin(), scoped.end(),
            [&](const auto& entry) { return entry.second.name == declaration.name; });
        if (scoped.count(declaration.name) || constants.count(declaration.name) || aliases_signal) {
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
        scoped.emplace(name, std::move(local));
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

TypedExpression lower_whole_array_value(const TIRSignal& destination,
    const std::vector<frontend::Token>& tokens, frontend::ExpressionSpan span,
    const std::map<std::string, TIRSignal>& signals, const std::map<std::string, TIRConstant>& constants,
    const frontend::SourceLocation& location) {
    while (span.after_last_token > span.first_token + 1 &&
           tokens[span.first_token].text == "(" && tokens[span.after_last_token - 1].text == ")") {
        ++span.first_token;
        --span.after_last_token;
    }
    if (span.first_token < span.after_last_token &&
        tokens[span.first_token].kind == frontend::TokenKind::Identifier) {
        auto end = span.first_token;
        const auto name = frontend::read_scoped_name(tokens, end, span.after_last_token);
        const auto matches = [&](const auto& source, const elaboration::PackedMembers& members) {
            return source.unpacked_array && source.enum_type == destination.enum_type &&
                elaboration::matching_array_element_layout(destination.width, source.width,
                    destination.packed_dimensions, source.packed_dimensions, destination.packed_members, members);
        };
        if (end == span.after_last_token) {
            const auto signal = signals.find(name);
            const auto constant = constants.find(name);
            if (signal != signals.end()) {
                if (matches(signal->second, signal->second.packed_members)) {
                    return {"signal", name, destination.width, false, location, {}, destination.enum_type};
                }
            } else if (constant != constants.end()) {
                const auto& source = constant->second;
                static const elaboration::PackedMembers empty_members;
                if (matches(source, source.packed_members ? *source.packed_members : empty_members)) {
                    const auto value = source.wide_value ? elaboration::packed_literal_text(*source.wide_value) :
                        elaboration::integral_value_text(source.value, false);
                    return {"constant", value, source.width, false, location, {}, source.enum_type};
                }
            }
        }
    }
    throw LoweringError(location, "whole unpacked array assignment requires a layout-compatible array",
                        frontend::InputDiagnosticKind::Unsupported);
}

template <typename LowerElement>
TypedExpression lower_dimension_pattern(const TIRSignal& signal, frontend::ExpressionSpan lvalue,
    frontend::ExpressionSpan expression, const std::vector<frontend::AssignmentPatternEntry>& entries,
    const frontend::SourceLocation& location, LowerElement lower) {
    const bool packed_vector = signal.packed_left_index && signal.packed_right_index &&
        signal.packed_members.empty();
    if (lvalue.after_last_token != lvalue.first_token + 1 ||
        (signal.packed_dimensions.empty() && !packed_vector) ||
        (signal.enum_type && !signal.unpacked_array)) {
        throw LoweringError(location, "assignment pattern requires a whole packed vector or fixed unpacked array",
                            frontend::InputDiagnosticKind::Unsupported);
    }
    const auto dimension = signal.packed_dimensions.empty()
        ? frontend::PackedDimension{{*signal.packed_left_index, *signal.packed_right_index}, false}
        : signal.packed_dimensions.front();
    const auto count = frontend::packed_extent(dimension.bounds);
    const auto width = signal.width / count;
    const bool use_default = entries.size() == 1 && entries.front().key == "default";
    if (!use_default && (entries.size() != count ||
        std::any_of(entries.begin(), entries.end(), [](const auto& entry) { return entry.key.has_value(); }))) {
        throw LoweringError(location, "array pattern requires one positional value per element or a single default");
    }
    if (std::any_of(signal.packed_members.begin(), signal.packed_members.end(),
            [](const auto& member) { return member.second.enum_type.has_value(); })) {
        throw LoweringError(location, "array patterns of structs with enum fields are unsupported",
                            frontend::InputDiagnosticKind::Unsupported);
    }
    const auto lower_element = [&](const frontend::AssignmentPatternEntry& entry) {
        if (!entry.value) {
            throw LoweringError(entry.location, "nested array patterns are unsupported",
                                frontend::InputDiagnosticKind::Unsupported);
        }
        const auto start = expression.first_token;
        auto value = lower(frontend::ExpressionSpan{start + entry.value->first_token,
            start + entry.value->after_last_token}, width);
        if (signal.enum_type && value.enum_type != signal.enum_type) {
            throw LoweringError(entry.location, "array pattern element requires a value of the same enum type");
        }
        value = resize_assignment(std::move(value), width, dimension.signed_element);
        convert_context_operand(value, width, false);
        return value;
    };
    // The first declared index occupies the most significant element.
    std::vector<TypedExpression> elements;
    if (use_default) {
        elements.assign(static_cast<std::size_t>(count), lower_element(entries.front()));
    } else {
        elements.reserve(entries.size());
        for (const auto& entry : entries) elements.push_back(lower_element(entry));
    }
    return process_concatenation(std::move(elements), signal.width, location);
}

bool contains_runtime_pattern(const std::vector<frontend::Token>& tokens, frontend::ExpressionSpan span) {
    return std::any_of(tokens.begin() + span.first_token, tokens.begin() + span.after_last_token,
        [](const auto& token) { return static_cast<bool>(token.assignment_pattern); });
}

template <typename LowerValue>
TypedExpression lower_struct_assignment(const std::vector<frontend::Token>& tokens, frontend::ExpressionSpan span,
    const elaboration::PackedMembers& members, std::uint64_t width, bool is_signed,
    const std::vector<frontend::AssignmentPatternEntry>* direct_pattern, const LowerValue& lower);

template <typename LowerValue>
TypedExpression lower_struct_pattern(const std::vector<frontend::Token>& tokens, std::size_t start,
    const elaboration::PackedMembers& members, std::uint64_t width, bool is_signed,
    const std::vector<frontend::AssignmentPatternEntry>& entries, const LowerValue& lower) {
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
            if (entry->value && !contains_runtime_pattern(tokens, expression)) {
                return lower(expression, field.width, true);
            }
            if (!field.dimensions.empty()) {
                throw LoweringError(entry->location, "nested assignment pattern requires a scalar packed struct field",
                                    frontend::InputDiagnosticKind::Unsupported);
            }
            elaboration::PackedMembers descendants;
            for (auto it = members.lower_bound(prefix); it != members.end() &&
                 it->first.compare(0, prefix.size(), prefix) == 0; ++it) {
                descendants.emplace(it->first.substr(prefix.size()), it->second);
            }
            return lower_struct_assignment(tokens, expression, descendants, field.width, field.is_signed,
                entry->value ? nullptr : &entry->nested, lower);
        }();
        if (field.enum_type && value.enum_type != field.enum_type) {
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
    const std::vector<frontend::AssignmentPatternEntry>* direct_pattern, const LowerValue& lower) {
    if (direct_pattern) {
        return lower_struct_pattern(tokens, span.first_token, members, width, is_signed, *direct_pattern, lower);
    }
    if (!contains_runtime_pattern(tokens, span)) {
        auto value = lower(span, width, true);
        if (value.width != width) {
            throw LoweringError(value.location, "conditional struct pattern arm requires the destination width",
                                frontend::InputDiagnosticKind::Unsupported);
        }
        convert_context_operand(value, width, is_signed);
        return value;
    }
    const auto& first = tokens[span.first_token];
    if (first.assignment_pattern && first.assignment_pattern->token_count == span.after_last_token - span.first_token) {
        return lower_struct_pattern(tokens, span.first_token, members, width, is_signed,
            first.assignment_pattern->entries, lower);
    }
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
                    return lower_struct_assignment(tokens, {span.first_token + 1, i}, members, width,
                        is_signed, nullptr, lower);
                }
                leading_group = false;
            }
        } else if (depth == 0 && token.text == "?") {
            if (!question) question = i;
            ++nested_choices;
        } else if (depth == 0 && token.text == ":" && question && --nested_choices == 0) {
            auto condition = lower_boolean_condition(lower({span.first_token, *question}, 0, false));
            auto when_true = lower_struct_assignment(tokens, {*question + 1, i}, members, width,
                is_signed, nullptr, lower);
            auto when_false = lower_struct_assignment(tokens, {i + 1, span.after_last_token}, members, width,
                is_signed, nullptr, lower);
            return {"conditional", "?:", width, is_signed, first.location,
                {std::move(condition), std::move(when_true), std::move(when_false)}};
        }
    }
    throw LoweringError(first.location, "struct pattern requires a whole assignment value or conditional arm",
                        frontend::InputDiagnosticKind::Unsupported);
}

// The packed read lowerer already resolves each index direction, size, and
// stride. For an lvalue, its mux leaves identify guarded destination slices.
TypedExpression lower_packed_process_write(const frontend::StatementSyntax& statement,
    const TIRSignal& signal, const std::vector<frontend::Token>& tokens,
    const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants,
    CombinationalEnvironment& environment, const TypedExpression& previous,
    ProcessCoverage* directly_assigned, bool four_state) {
    const auto span = *statement.lvalue;
    const auto& name = tokens[span.first_token].text;
    const auto& location = statement.location;
    if (!signal.packed_members.empty() && signal.packed_dimensions.empty() &&
        span.after_last_token == span.first_token + 1 &&
        (!statement.assignment_pattern.empty() || contains_runtime_pattern(tokens, *statement.assignment))) {
        const auto lower = [&](frontend::ExpressionSpan value, std::uint64_t width, bool assignment) {
            return lower_process_expression(value, tokens, signals, constants, environment, width, assignment, four_state);
        };
        const auto* pattern = statement.assignment_pattern.empty() ? nullptr : &statement.assignment_pattern;
        auto value = lower_struct_assignment(tokens, *statement.assignment, signal.packed_members,
            signal.width, signal.is_signed, pattern, lower);
        environment.record_write(name, {0, signal.width}, signal.width);
        if (directly_assigned) directly_assigned->write({0, signal.width}, signal.width);
        return value;
    }
    if (!statement.assignment_pattern.empty() ||
        (signal.unpacked_array && span.after_last_token == span.first_token + 1)) {
        if (statement.compound_operator) {
            throw LoweringError(location, "compound assignment requires an unpacked array element",
                                frontend::InputDiagnosticKind::Unsupported);
        }
        const auto lower_element = [&](frontend::ExpressionSpan element, std::uint64_t width) {
            return lower_process_expression(element, tokens, signals, constants, environment, width, true, four_state);
        };
        auto value = statement.assignment_pattern.empty()
            ? substitute_process_values(lower_whole_array_value(signal, tokens, *statement.assignment,
                signals, constants, location), environment)
            : lower_dimension_pattern(signal, span, *statement.assignment, statement.assignment_pattern, location, lower_element);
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
        auto value = lower_process_expression(*statement.assignment, tokens, signals, constants,
            environment, width, true, four_state);
        if (destination_enum && value.enum_type != destination_enum) {
            throw LoweringError(location, "enum assignment requires a value of the same enum type");
        }
        return value;
    };
    std::optional<TypedExpression> compound_rhs;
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
        if (!compound_rhs) {
            compound_rhs = ExpressionParser(tokens, *statement.assignment, signals, constants,
                destination.width, four_state, environment.subprograms, environment.subprogram_expansion).parse_raw();
        }
        // The earlier procedural value is already evaluated. Isolate it from
        // the sizing context and avoid substituting its old signal reads again.
        auto prior = process_slice(previous, destination.offset, destination.width, location);
        TypedExpression captured{"assignment_resize", "assignment", destination.width, destination_signed,
            location, {std::move(prior)}};
        const auto width = std::max(destination.width, compound_rhs->width);
        const bool is_signed = destination_signed && compound_rhs->is_signed;
        TypedExpression value{"binary", *statement.compound_operator, width, is_signed, location,
            {std::move(captured), *compound_rhs}};
        propagate_context_type(value, width, is_signed);
        value.operands[1] = substitute_process_values(value.operands[1], environment);
        return value;
    };
    const auto write_fixed = [&](frontend::PackedSelection destination, bool destination_signed,
                                 const std::optional<std::string>& selected_enum) {
        auto value = update_value(destination, destination_signed, selected_enum);
        environment.record_write(name, destination, signal.width);
        if (directly_assigned) directly_assigned->write(destination, signal.width);
        return write_process_destination(std::move(value), signal, destination, previous, location);
    };
    const bool simple_packed = signal.packed_left_index && signal.packed_right_index &&
        signal.packed_dimensions.empty();
    const bool whole_array_element = signal.unpacked_array && !signal.packed_dimensions.empty();
    const auto single_index = [&] {
        if (span.after_last_token < span.first_token + 4 ||
            tokens[span.first_token + 1].text != "[") return false;
        std::size_t depth = 1;
        for (auto i = span.first_token + 2; i < span.after_last_token; ++i) {
            const auto& token = tokens[i].text;
            if (token == "[") ++depth;
            else if (token == "]" && --depth == 0) return i + 1 == span.after_last_token;
            else if (token == ":" || token == "+:" || token == "-:") return false;
        }
        return false;
    };
    if (four_state && (simple_packed || whole_array_element) && signal.packed_members.empty() &&
        !signal.enum_type && single_index()) {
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
    if (!environment.subprograms || !environment.subprograms->dynamic_packed_reads ||
        span.after_last_token == span.first_token + 1) {
        if (four_state && lexical_alias && signal.unpacked_array) {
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
    const auto selection = parser.parse_packed_destination(
        procedural_storage ? "enum assignment requires a whole enum destination" : nullptr);
    if (lexical_alias || procedural_storage) destination_enum = selection.enum_type;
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
    const TypedExpression uncertain_write{"packed_invalid",
        location.file + ":write:" + std::to_string(span.first_token), 1, false, location, {boolean(true)}};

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
            offset >= signal.width || selection.width > signal.width - offset) {
            throw LoweringError(location, "procedural packed destination must select a single writable signal",
                                frontend::InputDiagnosticKind::Unsupported);
        }
        auto [entry, added] = guards.try_emplace(offset, path);
        if (!added) entry->second = join("||", std::move(entry->second), std::move(path));
    };
    collect(collect, selection, 0, boolean(true));
    if (guards.size() == 1 && guards.begin()->second.kind == "literal" &&
        guards.begin()->second.value == "1'b1") {
        return write_fixed({guards.begin()->first, selection.width}, selection.is_signed, selection.enum_type);
    }

    std::optional<TypedExpression> value;
    if (!statement.compound_operator) value = right_hand_value(selection.width);
    if (guards.empty()) return previous;
    if (directly_assigned) directly_assigned->partial_write = true;
    std::vector<TypedExpression> parts;
    std::uint64_t next = signal.width;
    for (auto candidate = guards.rbegin(); candidate != guards.rend(); ++candidate) {
        const auto offset = candidate->first;
        const auto end = offset + selection.width;
        if (end > next) throw LoweringError(location, "runtime packed write has overlapping destination slices");
        if (next > end) parts.push_back(process_slice(previous, end, next - end, location));
        auto prior = process_slice(previous, offset, selection.width, location);
        auto assigned = resize_assignment(value ? *value :
            update_value({offset, selection.width}, selection.is_signed, selection.enum_type), selection.width, false);
        convert_context_operand(assigned, selection.width, false);
        convert_context_operand(prior, selection.width, false);
        parts.push_back(procedural_choice(candidate->second, assigned, prior, location));
        environment.record_write(name, {offset, selection.width}, signal.width);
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
    previous = lower_packed_process_write(statement, signal, tokens, signals, constants,
        environment, previous, &definite, four_state);
    if (environment.subprogram_expansion) {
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
        const auto selection = process_destination(destination, tokens, signals, constants, storage, four_state);
        auto& used = occupied[storage.name];
        const auto mask = ProcessCoverage::selection_mask(selection);
        if ((used & mask).any()) {
            throw LoweringError(token.location, "overlapping slices in concatenated destination",
                                frontend::InputDiagnosticKind::Unsupported);
        }
        used = used | mask;
        if (selection.width > PackedValue::max_width - width) {
            throw LoweringError(token.location, "concatenated destination exceeds the packed width limit");
        }
        width += selection.width;
        writes.push_back({token.text, &storage, selection, {}});
    }
    const auto rhs = resize_assignment(lower_process_expression(*statement.assignment, tokens, signals,
        constants, environment, width, true, four_state), width, false);
    for (auto& write : writes) {
        width -= write.selection.width;
        write.value = process_slice(rhs, width, write.selection.width, statement.location);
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
    ProcessExpansion local_expansion;
    auto& budget = expansion ? *expansion : local_expansion;
    CombinationalEnvironment initial_environment;
    auto& environment = local_environment ? *local_environment : initial_environment;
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
                const bool local = environment.locals.count(write.name) != 0;
                if (statement.nonblocking == local) {
                    throw LoweringError(statement.location,
                        "clocked concatenations require blocking locals or nonblocking module destinations");
                }
                if (local) {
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
        if (environment.locals.count(target_token.text)) {
            if (statement.nonblocking) {
                throw LoweringError(statement.location, "procedural locals require blocking assignments",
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
        if (target_signal.unpacked_memory) {
            environment.record_write(target, {0, target_signal.width}, target_signal.width);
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
                const auto index = static_cast<std::uint64_t>(*fixed);
                if (*fixed < 0 || index < shape.first || index > shape.last) return fallback;
                return write_process_destination(std::move(value), target_signal,
                    {(index - shape.first) * shape.element_width, shape.element_width},
                    fallback, statement.location);
            }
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
    if (statement.kind == frontend::StatementKind::If) {
        if (!statement.expression || statement.body.size() != 1 ||
            statement.else_body.size() > 1) {
            throw LoweringError(statement.location,
                "malformed if/else statement in process tree");
        }
        auto condition = lower_boolean_condition(lower_process_expression(
            *statement.expression, tokens, signals, constants, environment, 0, false, four_state));
        auto then_environment = environment;
        auto else_environment = environment;
        auto then_value = lower_process_statement(statement.body.front(), target,
            target_signal, tokens, signals, constants, fallback, four_state, &budget, &then_environment);
        auto else_value = fallback;
        if (!statement.else_body.empty()) {
            else_value = lower_process_statement(statement.else_body.front(), target,
                target_signal, tokens, signals, constants, std::move(else_value), four_state, &budget, &else_environment);
        }
        if (const auto known = ExpressionParser::constant_truth(condition)) {
            environment = *known ? std::move(then_environment) : std::move(else_environment);
            return *known ? std::move(then_value) : std::move(else_value);
        }
        environment = merge_combinational_environments(condition, then_environment, else_environment,
            statement.location);
        if (then_environment.loop_skip || else_environment.loop_skip) {
            return select_loop_value(condition, then_value, else_value, statement.location);
        }
        return TypedExpression{"conditional", "if", target_signal.width,
            target_signal.is_signed, statement.location,
            {std::move(condition), std::move(then_value), std::move(else_value)}};
    }
    if (statement.kind == frontend::StatementKind::Case ||
        statement.kind == frontend::StatementKind::CaseZ ||
        statement.kind == frontend::StatementKind::CaseX) {
        if (!statement.expression || statement.case_items.empty()) {
            throw LoweringError(statement.location,
                "malformed case statement in always_ff tree");
        }
        auto conditions = lower_case_conditions(statement, tokens, signals, constants, four_state,
                                                environment.subprograms, environment.subprogram_expansion);
        std::optional<TypedExpression> default_value;
        auto default_environment = environment;
        struct CaseArm {
            TypedExpression condition;
            TypedExpression next;
            CombinationalEnvironment locals;
        };
        std::vector<CaseArm> arms;
        for (std::size_t index = 0; index < statement.case_items.size(); ++index) {
            const auto& item = statement.case_items[index];
            frontend::StatementSyntax item_block;
            item_block.kind = frontend::StatementKind::Block;
            item_block.location = item.location;
            item_block.body = item.statements;
            auto item_environment = environment;
            auto item_value = lower_process_statement(item_block, target,
                target_signal, tokens, signals, constants, fallback, four_state, &budget, &item_environment);
            if (item.is_default) {
                if (default_value) {
                    throw LoweringError(item.location,
                        "case statement contains multiple default items");
                }
                default_value = std::move(item_value);
                default_environment = std::move(item_environment);
            } else {
                arms.push_back({substitute_process_values(conditions[index], environment),
                    std::move(item_value), std::move(item_environment)});
            }
        }
        auto result = default_value ? std::move(*default_value) : fallback;
        environment = std::move(default_environment);
        for (auto arm = arms.rbegin(); arm != arms.rend(); ++arm) {
            const bool jumps = arm->locals.loop_skip || environment.loop_skip;
            environment = merge_combinational_environments(arm->condition, arm->locals, environment,
                statement.location);
            result = jumps ? select_loop_value(arm->condition, arm->next, result, statement.location) :
                TypedExpression{"conditional", "case",
                target_signal.width, target_signal.is_signed,
                statement.location,
                {arm->condition, arm->next, std::move(result)}};
        }
        return result;
    }
    throw LoweringError(statement.location,
        "T016 sequential lowering requires a supported assignment, block, if/else, or case");
}

bool is_constant_expression(const TypedExpression& expression) {
    if (expression.kind == "literal" || expression.kind == "constant") {
        return true;
    }
    if (expression.kind != "unary" && expression.kind != "binary" &&
        expression.kind != "conditional" && expression.kind != "concatenation") {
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
    if (bits_per_digit == 0) {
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
    auto selector = ExpressionParser(tokens, *statement.expression,
        signals, constants, 0, four_state, functions, subprogram_expansion).parse_raw();
    auto width = selector.width;
    auto is_signed = selector.is_signed;
    std::vector<std::vector<TypedExpression>> labels(statement.case_items.size());
    if (!masked_pattern) {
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
                match = lower_casez_match(selector, item.labels[item_index], tokens, item.location, four_state, casex);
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
    if (statement.kind != frontend::StatementKind::Case) return false;
    ExpressionParser parser(tokens, *statement.expression, signals, constants, 0);
    std::uint64_t width = 0;
    std::set<std::uint64_t> encodings;
    const auto collect = [&](const auto& self, const TypedExpression& match) -> bool {
        if (match.kind != "binary" || match.operands.size() != 2) return false;
        if (match.value == "||") return self(self, match.operands[0]) && self(self, match.operands[1]);
        if (match.value != "==") return false;
        const auto match_width = match.operands[0].width;
        if (match_width == 0 || match_width >= 64 || (width != 0 && width != match_width)) return false;
        width = match_width;
        try {
            const auto value = parser.evaluate_constant_integer(match.operands[1]);
            encodings.insert(PackedValue(width, static_cast<std::uint64_t>(value)).to_uint64());
        } catch (const LoweringError&) {
            return false;
        }
        return true;
    };
    return std::all_of(conditions.begin(), conditions.end(), [&](const auto& match) {
        return collect(collect, match);
    }) && width != 0 && encodings.size() == (std::uint64_t{1} << width);
}

void lower_combinational_statement(
    const frontend::StatementSyntax& statement,
    const std::set<std::string>& targets,
    const std::vector<frontend::Token>& tokens,
    const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants,
    CombinationalEnvironment& environment, bool four_state = false,
    ProcessExpansion* expansion = nullptr) {
    ProcessExpansion local_expansion;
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
        std::monostate no_pending_write;
        lower_static_loop(statement, tokens, signals, constants, budget, environment, no_pending_write,
            [&](const auto& scoped, auto& active, auto&) {
                lower_combinational_statement(statement.body.front(), targets, tokens, signals,
                    scoped, active, four_state, &budget);
                for (const auto& target : targets) {
                    budget.check_expression(active.values.at(target), statement.location);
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
    if (statement.kind == frontend::StatementKind::If) {
        if (!statement.expression || statement.body.size() != 1 ||
            statement.else_body.size() > 1) {
            throw LoweringError(statement.location,
                "malformed if/else statement in always_comb tree");
        }
        auto condition = lower_boolean_condition(lower_process_expression(
            *statement.expression, tokens, signals, constants, environment, 0, false, four_state));
        auto earlier = std::move(environment.subprogram_exit);
        environment.subprogram_exit.reset();
        if (const auto known = ExpressionParser::constant_truth(condition)) {
            const auto& selected = *known ? statement.body : statement.else_body;
            if (!selected.empty())
                lower_combinational_statement(selected.front(), targets, tokens, signals,
                    constants, environment, four_state, &budget);
            prepend_subprogram_exit(environment, earlier, statement.location);
            return;
        }
        auto then_environment = environment;
        auto else_environment = environment;
        lower_combinational_statement(statement.body.front(), targets, tokens,
            signals, constants, then_environment, four_state, &budget);
        if (!statement.else_body.empty()) {
            lower_combinational_statement(statement.else_body.front(), targets,
                tokens, signals, constants, else_environment, four_state, &budget);
        }
        environment = merge_combinational_environments(condition,
            then_environment, else_environment, statement.location);
        prepend_subprogram_exit(environment, earlier, statement.location);
        return;
    }
    if (statement.kind == frontend::StatementKind::Case ||
        statement.kind == frontend::StatementKind::CaseZ ||
        statement.kind == frontend::StatementKind::CaseX) {
        if (!statement.expression || statement.case_items.empty()) {
            throw LoweringError(statement.location,
                "malformed case statement in always_comb tree");
        }
        const auto conditions = lower_case_conditions(statement, tokens, signals, constants, four_state,
                                                      environment.subprograms, environment.subprogram_expansion);
        auto earlier = std::move(environment.subprogram_exit);
        environment.subprogram_exit.reset();
        std::optional<CombinationalEnvironment> default_environment;
        std::vector<std::pair<TypedExpression, CombinationalEnvironment>> arms;
        for (std::size_t index = 0; index < statement.case_items.size(); ++index) {
            const auto& item = statement.case_items[index];
            auto branch_environment = environment;
            std::monostate no_pending_write;
            lower_block_children(item.statements, branch_environment, no_pending_write,
                [&](const auto& child, auto& active, auto&) {
                    lower_combinational_statement(child, targets, tokens, signals,
                        constants, active, four_state, &budget);
                }, merge_loop_values);
            if (item.is_default) {
                if (default_environment) {
                    throw LoweringError(item.location,
                        "case statement contains multiple default items");
                }
                default_environment = std::move(branch_environment);
            } else {
                auto condition = substitute_process_values(conditions[index], environment);
                arms.emplace_back(std::move(condition),
                    std::move(branch_environment));
            }
        }
        if (default_environment) {
            environment = std::move(*default_environment);
        } else if (!four_state && exhaustive_two_state_case(statement, conditions, tokens, signals, constants)) {
            // With a complete domain, reaching the last arm implies that it matched.
            environment = std::move(arms.back().second);
            arms.pop_back();
        }
        for (auto arm = arms.rbegin(); arm != arms.rend(); ++arm) {
            environment = merge_combinational_environments(arm->first,
                arm->second, environment, statement.location);
        }
        prepend_subprogram_exit(environment, earlier, statement.location);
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
    std::set<std::string> written;
    std::set<std::string> referenced;
    for (const auto& target : targets) {
        written.insert(lexical_names ? target : signals.at(target).name);
        collect_signal_references(environment.values.at(target), referenced);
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

    TypedExpression lower_past_nodes(const TypedExpression& expression) {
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
            auto sampled_value = lower_past_nodes(operand);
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
            return history_reference(sampled_value, delay, expression.location);
        }
        auto result = expression;
        for (auto& operand : result.operands) {
            operand = lower_past_nodes(operand);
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
                                      const frontend::SourceLocation& location) {
        const auto key = expression_semantic_key(sampled_value);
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
                history.location});
        }
        return TypedExpression{"history_ref",
            history.stages[static_cast<std::size_t>(delay - 1)],
            sampled_value.width, sampled_value.is_signed, location, {}};
    }

    static constexpr std::uint64_t maximum_history_delay_ = 65536;
    TIRModule& module_;
    std::set<std::string> used_names_;
    std::map<std::string, HistoryChain> history_chains_;
    std::map<std::string, std::size_t> chain_numbers_;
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

static void lower_top_checks(
    TIRModule& result, const frontend::ParsedModule& selected, const frontend::SyntaxUnit& selected_unit,
    const std::map<std::string, TIRSignal>& signals,
    const std::map<std::string, TIRConstant>& constants,
    const std::vector<frontend::SyntaxUnit>& source_units,
    const HierarchyReferences* references, bool dynamic_packed_reads = false,
    PackedReadEncoding packed_reads = PackedReadEncoding::Legacy,
    const SubprogramScope* generated_scope = nullptr) {
    HistoryStateLowerer history_state_lowerer(result);
    for (auto& property : result.properties) {
        for (auto& term : property.antecedent.terms) {
            term.predicate = history_state_lowerer.lower_past_nodes(
                term.predicate);
        }
        if (property.consequent) {
            for (auto& term : property.consequent->terms) {
                term.predicate = history_state_lowerer.lower_past_nodes(
                    term.predicate);
            }
        }
        build_sva_sequence_automaton(property.antecedent);
        if (property.consequent) {
            build_sva_sequence_automaton(*property.consequent);
        }
    }
    const auto root_prefix = "$root." + selected.name + ".";
    const auto resolve_root = [&](const std::string& name, const frontend::SourceLocation& location) {
        if (name.compare(0, 6, "$root.") != 0) return name;
        if (name.compare(0, root_prefix.size(), root_prefix) != 0) {
            throw LoweringError(location, "property reference '" + name + "' is outside the selected top");
        }
        return name.substr(root_prefix.size());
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
            dynamic_packed_reads, nullptr, packed_reads};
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
                        if (!clock.empty() && clock != declared.clock) {
                            throw LoweringError(name.location, "conflicting named property clocks",
                                frontend::InputDiagnosticKind::Unsupported);
                        }
                        clock = declared.clock;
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
                clock = resolve_root(clock, check.location);
                const auto alias = references->find(clock);
                if (alias != references->end() && alias->second.expression.kind == "signal") {
                    clock = alias->second.expression.value;
                }
            }
            const auto clock_signal = signals.find(clock);
            if (clock_signal == signals.end() || clock_signal->second.role != "input" ||
                clock_signal->second.width != 1) {
                throw LoweringError(check.location,
                    "SVA clock must resolve to a declared one-bit input port");
            }
            if (generated_scope) clock = clock_signal->second.name;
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
                    term.predicate);
            }
            if (lowered.consequent) {
                for (auto& term : lowered.consequent->sequence.terms) {
                    if (resolve_hierarchical_names) resolve_port_references(resolve_port_references, term.predicate);
                    if (generated_scope) qualify_generated(qualify_generated, term.predicate);
                    term.predicate = history_state_lowerer.lower_past_nodes(
                        term.predicate);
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
                                 const std::map<std::string, TIRSignal>& signals) {
    const auto& reset = *process.async_reset;
    const auto input = signals.find(reset.signal);
    if (input == signals.end() || input->second.width != 1 ||
        (input->second.role != "input" && input->second.role != "internal")) {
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

static TIRModule lower_module(
    const std::vector<frontend::SyntaxUnit>& source_units,
    const elaboration::ElaborationResult& elaborated,
    HierarchyReferences* references, bool attach_standalone,
    EventStateBindings* event_bindings = nullptr, PackedReadEncoding packed_reads = PackedReadEncoding::Legacy) {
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
        result.semantic_profile == frontend::kEventMaskSynthesisProfile;
    result.input_hash = elaborated.input_hash;
    result.name = elaborated.top.name;
    std::map<std::string, TIRSignal> signals;
    for (const auto& port : elaborated.top.ports) {
        const std::string role = port.direction == frontend::PortDirection::Input
            ? "input" : "output";
        TIRSignal signal{port.name, port.width, port.is_signed, role,
                         port.location};
        signal.packed_left_index = port.packed_left_index;
        signal.packed_right_index = port.packed_right_index;
        signal.packed_members = port.packed_members;
        signal.packed_dimensions = port.packed_dimensions;
        signal.unpacked_array = port.unpacked_array;
        signal.enum_type = port.enum_type;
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
        const auto cells = last - first + 1;
        if (cells > 64 || memory.element.width > PackedValue::max_width / cells) {
            throw LoweringError(memory.element.location, "event memory exceeds 64 cells or 4096 packed bits",
                                frontend::InputDiagnosticKind::Unsupported);
        }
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
        signal.packed_left_index = source_signal.packed_left_index;
        signal.packed_right_index = source_signal.packed_right_index;
        signal.packed_members = source_signal.packed_members;
        signal.packed_dimensions = source_signal.packed_dimensions;
        signal.unpacked_array = source_signal.unpacked_array;
        signal.enum_type = source_signal.enum_type;
        if (!signals.emplace(signal.name, signal).second) {
            throw LoweringError(source_signal.location,
                "duplicate signal name in the elaborated symbol table");
        }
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
        signal.packed_left_index = source_signal.packed_left_index;
        signal.packed_right_index = source_signal.packed_right_index;
        signal.packed_members = source_signal.packed_members;
        signal.packed_dimensions = source_signal.packed_dimensions;
        signal.unpacked_array = source_signal.unpacked_array;
        signal.enum_type = source_signal.enum_type;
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
        dynamic_packed_reads ? &signals : nullptr, packed_reads};
    for (const auto& process : selected->processes) {
        if (process.kind == frontend::ProcessKind::AlwaysLatch) {
            lower_latch(process, signals, constants, top_functions);
            continue;
        }
        std::set<std::string> process_targets;
        collect_process_targets(process.body, selected_unit->tokens,
                                process_targets, top_functions);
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
                if (!dynamic_packed_reads && !four_state) {
                    driven_targets.insert(target_name);
                    driver_locations.emplace(target_name, conflicting_location);
                    driver_kinds.emplace(target_name, "always_comb process");
                }
            }
            std::map<std::string, ProcessCoverage> writes;
            CombinationalEnvironment environment;
            environment.subprograms = &top_functions;
            if (dynamic_packed_reads || four_state) environment.touched = &writes;
            for (const auto& [name, signal] : signals) {
                environment.values.emplace(name, TypedExpression{"signal", name,
                    signal.width, signal.is_signed, signal.location, {}});
                environment.assigned.emplace(name, ProcessCoverage{});
            }
            lower_combinational_statement(process.body, process_targets,
                selected_unit->tokens, process_reads, constants, environment, four_state);
            if (dynamic_packed_reads || four_state) {
                for (const auto& target : process_targets) {
                    const auto at = process_target_locations.find(target);
                    register_comb_driver(target, signals.at(target), writes[target], environment,
                        at == process_target_locations.end() ? process.location : at->second);
                }
            }
            require_wildcard_dependency(process, process_targets, signals, environment);
            if (!process.sensitivity.empty()) {
                validate_explicit_sensitivity(process, process_targets, selected_unit->tokens,
                                              signals, constants, environment);
            }
            if (dynamic_packed_reads || four_state) continue;
            for (const auto& target_name : process_targets) {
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
            validate_async_reset(process, selected_unit->tokens, signals);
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
            auto next_value = lower_process_statement(process.body, target_name,
                target->second, selected_unit->tokens, process_reads, constants,
                std::move(hold), four_state, nullptr, &environment);
            if (four_state && process.async_reset)
                next_value = apply_four_state_reset_gap(std::move(next_value), *process.async_reset);
            if (event_bindings) {
                event_bindings->state_domains.emplace(target_name, *process.clock);
                if (process.async_reset) {
                    event_bindings->async_resets.emplace(target_name, *process.async_reset);
                }
            }
            result.next_state_equations.push_back(TIREquation{
                target_name, target->second.width, std::move(next_value),
                process.location});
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
            nullptr, packed_reads, &top_generated_functions, scope.path};
        if (process->kind == frontend::ProcessKind::AlwaysLatch) {
            lower_latch(*process, process_signals, process_constants, functions);
            continue;
        }
        std::set<std::string> targets;
        collect_process_targets(process->body, selected_unit->tokens, targets, functions);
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
            if (std::find(result.clocks.begin(), result.clocks.end(), clock) == result.clocks.end())
                result.clocks.push_back(clock);
            if (!event_bindings && (result.clocks.size() > 1 || (reset && !four_state))) {
                throw LoweringError(process->location, "generated asynchronous reset or multiple clocks require event-mask lowering");
            }
            if (reset) {
                validate_async_reset(*process, selected_unit->tokens, process_signals);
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
        CombinationalEnvironment combinational;
        if (!sequential) {
            combinational = make_environment();
            lower_combinational_statement(process->body, targets, selected_unit->tokens,
                scoped_reads, process_constants, combinational, four_state);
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
                expression = lower_process_statement(process->body, name, lexical, selected_unit->tokens,
                    scoped_reads, process_constants, std::move(hold), four_state, nullptr, &environment);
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
            const auto rewrite = [&](const auto& self, TypedExpression& node) -> void {
                if (node.kind == "signal") node.value = scoped_reads.at(node.value).name;
                if (node.kind == "packed_invalid" || node.kind == "memory_invalid")
                    node.value = scope.path + "." + node.value;
                for (auto& operand : node.operands) self(self, operand);
            };
            rewrite(rewrite, expression);
            const auto add_state = [&](const std::string& storage, std::uint64_t width, TypedExpression value) {
                // A generated process may drive only one slice. Its reset
                // obligation applies to that slice, after removing other holds.
                if (four_state && reset)
                    value = apply_four_state_reset_gap(std::move(value), *reset);
                sequential_targets.insert(storage);
                if (event_bindings) {
                    event_bindings->state_domains.emplace(storage, clock);
                    if (reset) event_bindings->async_resets.emplace(storage, *reset);
                }
                result.next_state_equations.push_back({storage, width, std::move(value), location});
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
                std::string_view generate_path,
                const TypedExpression* concatenated_value = nullptr) {
            const SubprogramScope functions{module.functions, module.tasks, module_constants, {},
                dynamic_packed_reads, nullptr, packed_reads, &module_generated_functions, generate_path};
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
            if (target_symbol->second.unpacked_memory) {
                throw LoweringError(assignment.location, "continuous assignment cannot drive an unpacked memory",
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

            bool selected_target = false;
            std::uint64_t selected_width = target_symbol->second.width;
            std::uint64_t target_offset = 0;
            auto destination_enum = target_symbol->second.enum_type;
            if (lvalue.after_last_token > lvalue.first_token + 2 &&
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
            if (has_sequential_driver || has_other_module_driver) {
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
            if (selected_target && whole_targets.find(target_name) !=
                    whole_targets.end()) {
                throw LoweringError(assignment.location,
                    "whole-signal and bit-select assignments both drive '" +
                    target_name + "'");
            }
            const auto lower_value = [&](frontend::ExpressionSpan span, std::uint64_t width, bool assign_context = true) {
                return ExpressionParser(unit.tokens, span, assignment_signals, assignment_constants,
                    width, four_state, &functions).parse(assign_context);
            };
            auto expression = [&] {
                if (concatenated_value) {
                    const auto width = selected_target ? selected_width : target_symbol->second.width;
                    if (concatenated_value->width != width) {
                        throw LoweringError(assignment.location,
                            "concatenated continuous-assignment slice width does not match its destination");
                    }
                    return *concatenated_value;
                }
                if (!selected_target && !target_symbol->second.packed_members.empty() &&
                    target_symbol->second.packed_dimensions.empty() &&
                    (!assignment.assignment_pattern.empty() || contains_runtime_pattern(unit.tokens, assignment.expression))) {
                    const auto* pattern = assignment.assignment_pattern.empty() ? nullptr : &assignment.assignment_pattern;
                    return lower_struct_assignment(unit.tokens, assignment.expression, target_symbol->second.packed_members,
                        target_symbol->second.width, target_symbol->second.is_signed, pattern, lower_value);
                }
                if (!assignment.assignment_pattern.empty()) {
                    return lower_dimension_pattern(target_symbol->second, lvalue, assignment.expression,
                        assignment.assignment_pattern, assignment.location, lower_value);
                }
                if (target_symbol->second.unpacked_array && !selected_target) {
                    return lower_whole_array_value(target_symbol->second, unit.tokens, assignment.expression,
                        assignment_signals, assignment_constants, assignment.location);
                }
                return lower_value(assignment.expression, selected_target ? selected_width : target_symbol->second.width);
            }();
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
            if (assignment.concatenated_targets.empty()) {
                lower_assignment(assignment, assignment_constants, assignment_signals, generate_path);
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
                if (span.after_last_token != span.first_token + 1) {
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
                assignment_constants, total_width, four_state).parse(true);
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
                lower_assignment(split, assignment_constants, assignment_signals, generate_path, &part);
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
            if (driven_targets.count(target->second.name) || sequential_targets.count(target->second.name) ||
                whole_outputs.count(target->second.name)) {
                throw LoweringError(token.location,
                    "whole-signal driver conflicts with child output concatenation for '" + token.text + "'");
            }
            const auto selection = resolve_output_actual_selection(tokens, {first, cursor}, target->second,
                std::nullopt, actual_signals, actual_constants, token.location, "child output concatenation element");
            if (selection.width > formal.width - width) {
                throw LoweringError(token.location,
                    "child output concatenation width exceeds formal port width; exact widths are required");
            }
            width += selection.width;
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
            const auto& signal = *element->signal;
            auto [drivers, inserted] = packed_bit_drivers.try_emplace(signal.name,
                PackedBitDrivers{signal.width, {}, {}, element->location});
            if (inserted) drivers->second.bits.resize(static_cast<std::size_t>(signal.width));
            drivers->second.has_child = true;
            for (std::uint64_t lane = 0; lane < element->selection.width; ++lane) {
                const auto offset = element->selection.target_offset + lane;
                if (!drivers->second.reserved_bits.insert(offset).second) {
                    throw LoweringError(element->location,
                        "multiple drivers drive packed bit offset " + std::to_string(offset) +
                        " of '" + signal.name + "' in child output concatenation");
                }
                drivers->second.bits.at(static_cast<std::size_t>(offset)) =
                    process_slice(source, source_offset++, 1, element->location);
            }
        }
    };

    for (const auto& instance : elaborated.top.instances) {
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
        if (!supported_generate_tree(child_module->generate_items)) {
            const auto* unsupported = find_unsupported_generate_node(
                child_module->generate_items);
            throw LoweringError(unsupported ? unsupported->location : child_module->location,
                "T016 hierarchy slice rejects generated declarations and unsupported generate constructs");
        }
        for (const auto& child_process : child_module->processes) {
            if ((child_process.kind == frontend::ProcessKind::AlwaysComb &&
                 child_process.clock) ||
                (child_process.kind == frontend::ProcessKind::AlwaysFF &&
                 !child_process.clock)) {
                throw LoweringError(child_process.location,
                    "child process has unsupported clock binding");
            }
        }
        if (syntax_instance->port_connections.size() != instance.connections.size()) {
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
        const auto lower_child_input = [&](const elaboration::TypedSignal& formal,
                const elaboration::ElaboratedConnection& connection,
                const frontend::PortConnectionSyntax& syntax_connection) -> TypedExpression {
            if (!formal.unpacked_array) {
                auto expression = ExpressionParser(connection_tokens, syntax_connection.actual, instance_input_signals,
                    instance_constants, formal.width, four_state, nullptr, nullptr, dynamic_packed_reads,
                    false, packed_reads).parse(true);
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
        std::vector<TIRSignal> concatenation_sources;
        const auto validate_concatenation_sources = [&] {
            for (const auto& proxy : concatenation_sources) {
                if (!driven_targets.count(proxy.name) && !sequential_targets.count(proxy.name) &&
                    !packed_bit_drivers.count(proxy.name)) {
                    throw LoweringError(proxy.location,
                        "child output concatenation source has no driver: '" + proxy.name + "'");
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
                ? lower_event_domain_equations(source_units, nested_elaboration, nested_events, packed_reads)
                : lower_module(source_units, nested_elaboration, references ? &nested_references : nullptr, false);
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
            const bool named_connections =
                syntax_instance->wildcard_port_connection ||
                (!syntax_instance->port_connections.empty() &&
                 syntax_instance->port_connections.front().formal_name.has_value());
            for (std::size_t index = 0;
                 index < instance.connections.size(); ++index) {
                const auto& connection = instance.connections[index];
                const frontend::PortConnectionSyntax* syntax_connection = nullptr;
                if (named_connections) {
                    const auto found = std::find_if(
                        syntax_instance->port_connections.begin(),
                        syntax_instance->port_connections.end(),
                        [&](const frontend::PortConnectionSyntax& candidate) {
                            return candidate.formal_name == connection.formal_port;
                        });
                    if (found != syntax_instance->port_connections.end()) {
                        syntax_connection = &*found;
                    }
                } else {
                    syntax_connection =
                        &syntax_instance->port_connections[index];
                }
                if (syntax_connection == nullptr ||
                    syntax_connection->actual.first_token >=
                        connection_tokens.size()) {
                    throw LoweringError(syntax_connection == nullptr
                            ? syntax_instance->location
                            : syntax_connection->location,
                        "nested hierarchy connection could not be mapped to a source expression");
                }
                const auto formal = std::find_if(instance.ports.begin(),
                    instance.ports.end(), [&](const elaboration::TypedSignal& port) {
                        return port.name == connection.formal_port;
                    });
                if (formal == instance.ports.end()) {
                    throw LoweringError(syntax_connection->location,
                        "nested hierarchy port cannot be mapped to its formal declaration");
                }
                if (connection.open) {
                    nested_outputs.emplace(connection.formal_port, create_scoped_output(*formal).name);
                    continue;
                }
                if (formal->direction == frontend::PortDirection::Input) {
                    auto expression = lower_child_input(*formal, connection, *syntax_connection);
                    if (expression.width != formal->width) {
                        throw LoweringError(syntax_connection->location,
                            "nested hierarchy input width does not exactly match formal port '" +
                            connection.formal_port + "'");
                    }
                    if (!nested_inputs.emplace(connection.formal_port,
                            std::move(expression)).second) {
                        throw LoweringError(syntax_connection->location,
                            "duplicate nested hierarchy input port");
                    }
                    continue;
                }
                const auto& actual_span = syntax_connection->actual;
                if (connection_tokens[actual_span.first_token].text == "{") {
                    const auto proxy = create_scoped_output(*formal);
                    connect_concatenated_output(connection_tokens, *syntax_connection, *formal,
                        proxy, instance_input_signals, instance_constants, nested_whole_output_targets);
                    concatenation_sources.push_back(proxy);
                    nested_outputs.emplace(connection.formal_port, proxy.name);
                    continue;
                }
                if (actual_span.first_token >= actual_span.after_last_token ||
                    actual_span.first_token >= connection_tokens.size() ||
                    connection_tokens[actual_span.first_token].kind !=
                        frontend::TokenKind::Identifier) {
                    throw LoweringError(syntax_connection->location,
                        "nested hierarchy output actual must be one signal identifier or constant bit-select");
                }
                const auto& lexical_name = connection_tokens[
                    actual_span.first_token].text;
                const auto binding = instance_input_signals.find(lexical_name);
                const auto& actual_name = binding == instance_input_signals.end() ? lexical_name : binding->second.name;
                if (inout_managed_signals.count(actual_name)) {
                    throw LoweringError(syntax_connection->location,
                        "child output cannot drive a bidirectional pin or its model signals");
                }
                const auto actual = binding == instance_input_signals.end() ? signals.end() : signals.find(actual_name);
                if (actual == signals.end()) {
                    throw LoweringError(syntax_connection->location,
                        "nested hierarchy output actual '" + actual_name +
                        "' is not declared in the parent module");
                }
                if (actual->second.unpacked_memory) {
                    throw LoweringError(syntax_connection->location, "child output cannot drive an unpacked memory",
                                        frontend::InputDiagnosticKind::Unsupported);
                }
                const auto output_selection = resolve_output_actual_selection(
                    connection_tokens, actual_span, actual->second, formal->width,
                    instance_input_signals, instance_constants, syntax_connection->location,
                    "nested hierarchy output actual");
                if (!output_selection.whole_signal) {
                    if (actual->second.role == "input" ||
                        driven_targets.find(actual_name) != driven_targets.end() ||
                        sequential_targets.find(actual_name) !=
                            sequential_targets.end() ||
                        nested_whole_output_targets.find(actual_name) !=
                            nested_whole_output_targets.end()) {
                        throw LoweringError(syntax_connection->location,
                            "whole-signal driver conflicts with nested child output bit-select for '" +
                            actual_name + "'");
                    }
                    auto [drivers, inserted] = packed_bit_drivers.try_emplace(
                        actual_name, PackedBitDrivers{
                            actual->second.width,
                            std::vector<std::optional<TypedExpression>>(
                                static_cast<std::size_t>(actual->second.width)),
                            {}, syntax_connection->location});
                    if (!inserted &&
                        drivers->second.target_width != actual->second.width) {
                        throw LoweringError(syntax_connection->location,
                            "nested child output bit-select parent width changed during hierarchy lowering");
                    }
                    for (std::uint64_t lane = 0;
                         lane < output_selection.width; ++lane) {
                        const auto target_offset =
                            output_selection.target_offset + lane;
                        if (!drivers->second.reserved_bits.insert(
                                target_offset).second) {
                            throw LoweringError(syntax_connection->location,
                                "multiple child output connections drive packed bit offset " +
                                std::to_string(target_offset) + " of '" +
                                actual_name + "'");
                        }
                    }
                    drivers->second.has_child = true;
                    const auto proxy_name = instance.instance_name +
                        (output_selection.width == 1
                            ? ".__nested_output_bit_actual."
                            : ".__nested_output_part_actual.") +
                        connection.formal_port;
                    TIRSignal proxy{proxy_name, output_selection.width,
                        formal->is_signed,
                        "internal", syntax_connection->location};
                    proxy.packed_left_index = formal->packed_left_index;
                    proxy.packed_right_index = formal->packed_right_index;
                    proxy.packed_members = formal->packed_members;
                    proxy.packed_dimensions = formal->packed_dimensions;
                    proxy.unpacked_array = formal->unpacked_array;
                    proxy.enum_type = formal->enum_type;
                    if (!signals.emplace(proxy_name, proxy).second) {
                        throw LoweringError(syntax_connection->location,
                            "duplicate nested child output proxy signal '" +
                            proxy_name + "'");
                    }
                    result.signals.push_back(proxy);
                    if (!nested_outputs.emplace(connection.formal_port,
                            proxy_name).second ||
                        !nested_output_bit_bindings.emplace(
                            connection.formal_port, ChildOutputBitBinding{
                                proxy_name, actual_name,
                                output_selection.target_offset,
                                syntax_connection->location,
                                output_selection.width}).second) {
                        throw LoweringError(syntax_connection->location,
                            "duplicate nested hierarchy output port");
                    }
                    continue;
                }

                if (actual->second.width != formal->width) {
                    throw LoweringError(syntax_connection->location,
                        "nested hierarchy output width does not exactly match formal port '" +
                        connection.formal_port + "'");
                }
                if (packed_bit_drivers.find(actual_name) !=
                        packed_bit_drivers.end()) {
                    throw LoweringError(syntax_connection->location,
                        "whole-signal driver conflicts with nested child output bit-select for '" +
                        actual_name + "'");
                }
                if (!nested_whole_output_targets.insert(actual_name).second) {
                    throw LoweringError(syntax_connection->location,
                        "multiple nested child output connections drive whole signal '" +
                        actual_name + "'");
                }
                if (!nested_outputs.emplace(connection.formal_port,
                        actual->second.name).second) {
                    throw LoweringError(syntax_connection->location,
                        "duplicate nested hierarchy output port");
                }
            }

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
                state_signal.packed_left_index = formal->packed_left_index;
                state_signal.packed_right_index = formal->packed_right_index;
                state_signal.packed_members = formal->packed_members;
                state_signal.packed_dimensions = formal->packed_dimensions;
                state_signal.unpacked_array = formal->unpacked_array;
                state_signal.enum_type = formal->enum_type;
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
                    if (node.kind == "memory_invalid" || node.kind == "packed_invalid" || node.kind == "undriven_packed")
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
                const auto name = actual != nested_inputs.end() ? actual->second.value
                    : instance.instance_name + "." + formal;
                const auto signal = signals.find(name);
                if (signal == signals.end() || signal->second.width != 1) {
                    throw LoweringError(location, "nested asynchronous reset must map directly to a one-bit signal");
                }
                return name;
            };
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
            validate_concatenation_sources();
            continue;
        }

        std::map<std::string, TIRSignal> child_signals;
        if (instance.signals.size() != child_module->signals.size()) {
            throw LoweringError(child_module->location,
                "child internal signal declarations do not match the elaborated instance");
        }
        for (const auto& local_signal : instance.signals) {
            const auto hierarchical_name = instance.instance_name + "." +
                local_signal.name;
            if (four_state && local_signal.type == frontend::ScalarType::Integer)
                four_state_integers.insert(hierarchical_name);
            TIRSignal flattened_signal{hierarchical_name, local_signal.width,
                local_signal.is_signed, "internal", local_signal.location};
            flattened_signal.packed_left_index = local_signal.packed_left_index;
            flattened_signal.packed_right_index = local_signal.packed_right_index;
            flattened_signal.packed_members = local_signal.packed_members;
            flattened_signal.packed_dimensions = local_signal.packed_dimensions;
            flattened_signal.unpacked_array = local_signal.unpacked_array;
            flattened_signal.enum_type = local_signal.enum_type;
            if (!signals.emplace(hierarchical_name, flattened_signal).second) {
                throw LoweringError(local_signal.location,
                    "duplicate hierarchical signal name '" + hierarchical_name + "'");
            }
            result.signals.push_back(flattened_signal);
            if (!child_signals.emplace(local_signal.name,
                    std::move(flattened_signal)).second) {
                throw LoweringError(local_signal.location,
                    "duplicate child-local signal name");
            }
        }
        for (const auto& scope : instance.generate_scopes) {
            if (scope.kind != "declaration" || !scope.declared_signal) continue;
            const auto& local_signal = *scope.declared_signal;
            const auto hierarchical_name = instance.instance_name + "." +
                local_signal.name;
            if (four_state && local_signal.type == frontend::ScalarType::Integer)
                four_state_integers.insert(hierarchical_name);
            TIRSignal flattened_signal{hierarchical_name, local_signal.width,
                local_signal.is_signed, "internal", local_signal.location};
            flattened_signal.packed_left_index = local_signal.packed_left_index;
            flattened_signal.packed_right_index = local_signal.packed_right_index;
            flattened_signal.packed_members = local_signal.packed_members;
            flattened_signal.packed_dimensions = local_signal.packed_dimensions;
            flattened_signal.unpacked_array = local_signal.unpacked_array;
            flattened_signal.enum_type = local_signal.enum_type;
            if (!signals.emplace(hierarchical_name, flattened_signal).second) {
                throw LoweringError(local_signal.location,
                    "duplicate generated hierarchical signal name '" +
                    hierarchical_name + "'");
            }
            result.signals.push_back(flattened_signal);
            if (!child_signals.emplace(local_signal.name,
                    std::move(flattened_signal)).second) {
                throw LoweringError(local_signal.location,
                    "duplicate child generated-signal name");
            }
        }
        std::map<std::string, TypedExpression> child_expression_aliases;
        std::map<std::string, ChildOutputBitBinding> child_output_bindings;
        std::set<std::string> child_whole_output_targets;
        const bool named_connections = syntax_instance->wildcard_port_connection ||
            (!syntax_instance->port_connections.empty() &&
             syntax_instance->port_connections.front().formal_name.has_value());
        for (std::size_t index = 0; index < instance.connections.size(); ++index) {
            const auto& connection = instance.connections[index];
            const frontend::PortConnectionSyntax* syntax_connection = nullptr;
            if (named_connections) {
                const auto found = std::find_if(
                    syntax_instance->port_connections.begin(),
                    syntax_instance->port_connections.end(),
                    [&](const frontend::PortConnectionSyntax& candidate) {
                        return candidate.formal_name == connection.formal_port;
                    });
                if (found != syntax_instance->port_connections.end()) {
                    syntax_connection = &*found;
                }
            } else {
                syntax_connection = &syntax_instance->port_connections[index];
            }
            if (syntax_connection == nullptr ||
                syntax_connection->actual.first_token >=
                    connection_tokens.size()) {
                throw LoweringError(syntax_connection == nullptr
                        ? syntax_instance->location : syntax_connection->location,
                    "T016 hierarchy connection could not be mapped to a source expression");
            }
            const auto formal = std::find_if(instance.ports.begin(),
                instance.ports.end(), [&](const elaboration::TypedSignal& port) {
                    return port.name == connection.formal_port;
                });
            if (formal == instance.ports.end()) {
                throw LoweringError(syntax_connection->location,
                    "elaborated hierarchy port cannot be mapped to its formal declaration");
            }

            if (connection.open) {
                child_signals.emplace(connection.formal_port, create_scoped_output(*formal));
                continue;
            }
            if (formal->direction == frontend::PortDirection::Input) {
                auto actual_expression = lower_child_input(*formal, connection, *syntax_connection);
                if (actual_expression.width != formal->width) {
                    throw LoweringError(syntax_connection->location,
                        "hierarchy input expression width does not exactly match formal port '" +
                        connection.formal_port + "'");
                }
                TIRSignal input_alias{connection.formal_port, formal->width,
                    formal->is_signed, "input", formal->location};
                input_alias.packed_left_index = formal->packed_left_index;
                input_alias.packed_right_index = formal->packed_right_index;
                input_alias.packed_members = formal->packed_members;
                input_alias.packed_dimensions = formal->packed_dimensions;
                input_alias.unpacked_array = formal->unpacked_array;
                input_alias.enum_type = formal->enum_type;
                if (!child_signals.emplace(connection.formal_port,
                        std::move(input_alias)).second ||
                    !child_expression_aliases.emplace(connection.formal_port,
                        std::move(actual_expression)).second) {
                    throw LoweringError(syntax_connection->location,
                        "duplicate formal port in hierarchy lowering map");
                }
                continue;
            }

            const auto& actual_span = syntax_connection->actual;
            if (connection_tokens[actual_span.first_token].text == "{") {
                auto proxy = create_scoped_output(*formal);
                connect_concatenated_output(connection_tokens, *syntax_connection, *formal,
                    proxy, instance_input_signals, instance_constants, child_whole_output_targets);
                concatenation_sources.push_back(proxy);
                child_signals.emplace(connection.formal_port, std::move(proxy));
                continue;
            }
            if (actual_span.first_token >= actual_span.after_last_token ||
                actual_span.first_token >= connection_tokens.size() ||
                connection_tokens[actual_span.first_token].kind !=
                    frontend::TokenKind::Identifier) {
                throw LoweringError(syntax_connection->location,
                    "T016 hierarchy output actual must be one signal identifier or constant bit-select");
            }
            const auto& lexical_name = connection_tokens[
                actual_span.first_token].text;
            const auto binding = instance_input_signals.find(lexical_name);
            const auto& actual_name = binding == instance_input_signals.end() ? lexical_name : binding->second.name;
            if (inout_managed_signals.count(actual_name)) {
                throw LoweringError(syntax_connection->location,
                    "child output cannot drive a bidirectional pin or its model signals");
            }
            const auto actual = binding == instance_input_signals.end() ? signals.end() : signals.find(actual_name);
            if (actual == signals.end()) {
                throw LoweringError(syntax_connection->location,
                    "hierarchy output actual '" + actual_name +
                    "' is not a declared top-level signal");
            }
            const auto output_selection = resolve_output_actual_selection(
                connection_tokens, actual_span, actual->second, formal->width, instance_input_signals, instance_constants,
                syntax_connection->location, "hierarchy output actual");
            if (!output_selection.whole_signal) {
                if (actual->second.role == "input" ||
                    driven_targets.find(actual_name) != driven_targets.end() ||
                    sequential_targets.find(actual_name) != sequential_targets.end() ||
                    child_whole_output_targets.find(actual_name) !=
                        child_whole_output_targets.end()) {
                    throw LoweringError(syntax_connection->location,
                        "whole-signal driver conflicts with child output bit-select for '" +
                        actual_name + "'");
                }
                auto [drivers, inserted] = packed_bit_drivers.try_emplace(
                    actual_name, PackedBitDrivers{
                        actual->second.width,
                        std::vector<std::optional<TypedExpression>>(
                            static_cast<std::size_t>(actual->second.width)),
                        {}, syntax_connection->location});
                if (!inserted && drivers->second.target_width != actual->second.width) {
                    throw LoweringError(syntax_connection->location,
                        "child output bit-select parent width changed during hierarchy lowering");
                }
                for (std::uint64_t lane = 0;
                     lane < output_selection.width; ++lane) {
                    const auto target_offset = output_selection.target_offset + lane;
                    if (!drivers->second.reserved_bits.insert(
                            target_offset).second) {
                        throw LoweringError(syntax_connection->location,
                            "multiple child output connections drive packed bit offset " +
                            std::to_string(target_offset) + " of '" +
                            actual_name + "'");
                    }
                }
                drivers->second.has_child = true;
                const auto proxy_name = instance.instance_name +
                    (output_selection.width == 1
                        ? ".__output_bit_actual."
                        : ".__output_part_actual.") + connection.formal_port;
                TIRSignal proxy{proxy_name, output_selection.width,
                    formal->is_signed, "internal", syntax_connection->location};
                proxy.packed_left_index = formal->packed_left_index;
                proxy.packed_right_index = formal->packed_right_index;
                proxy.packed_members = formal->packed_members;
                proxy.packed_dimensions = formal->packed_dimensions;
                proxy.unpacked_array = formal->unpacked_array;
                proxy.enum_type = formal->enum_type;
                if (!signals.emplace(proxy_name, proxy).second) {
                    throw LoweringError(syntax_connection->location,
                        "duplicate generated child output proxy signal '" +
                        proxy_name + "'");
                }
                result.signals.push_back(proxy);
                if (!child_signals.emplace(connection.formal_port,
                        std::move(proxy)).second ||
                    !child_output_bindings.emplace(connection.formal_port,
                        ChildOutputBitBinding{proxy_name, actual_name,
                            output_selection.target_offset,
                            syntax_connection->location,
                            output_selection.width}).second) {
                    throw LoweringError(syntax_connection->location,
                        "duplicate formal port in hierarchy lowering map");
                }
                continue;
            }

            if (actual->second.width != formal->width) {
                throw LoweringError(syntax_connection->location,
                    "hierarchy output width does not exactly match formal port '" +
                    connection.formal_port + "'");
            }
            if (packed_bit_drivers.find(actual_name) !=
                    packed_bit_drivers.end()) {
                throw LoweringError(syntax_connection->location,
                    "whole-signal driver conflicts with child output bit-select for '" +
                    actual_name + "'");
            }
            if (!child_whole_output_targets.insert(actual_name).second) {
                throw LoweringError(syntax_connection->location,
                    "multiple child output connections drive whole signal '" +
                    actual_name + "'");
            }
            auto alias = actual->second;
            alias.width = formal->width;
            alias.is_signed = formal->is_signed;
            alias.packed_left_index = formal->packed_left_index;
            alias.packed_right_index = formal->packed_right_index;
            alias.packed_members = formal->packed_members;
            alias.packed_dimensions = formal->packed_dimensions;
            alias.unpacked_array = formal->unpacked_array;
            alias.enum_type = formal->enum_type;
            if (!child_signals.emplace(connection.formal_port,
                    std::move(alias)).second) {
                throw LoweringError(syntax_connection->location,
                    "duplicate formal port in hierarchy lowering map");
            }
        }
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
            {}, dynamic_packed_reads, dynamic_packed_reads ? &child_signals : nullptr, packed_reads};
        for (const auto& child_process : child_module->processes) {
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
                if (!dynamic_packed_reads) driven_targets.insert(alias->second.name);
            }

            std::map<std::string, ProcessCoverage> writes;
            CombinationalEnvironment environment;
            environment.subprograms = &child_functions;
            if (dynamic_packed_reads) environment.touched = &writes;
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
            lower_combinational_statement(child_process.body, child_targets,
                child_unit->tokens, child_signals, child_constants, environment);
            if (dynamic_packed_reads) {
                for (const auto& key : child_targets) {
                    register_comb_driver(key, child_signals.at(key), writes[key], environment, child_process.location);
                }
            }
            require_wildcard_dependency(child_process, child_targets, child_signals, environment);
            if (!child_process.sensitivity.empty()) {
                validate_explicit_sensitivity(child_process, child_targets, child_unit->tokens,
                                              child_signals, child_constants, environment);
            }
            if (dynamic_packed_reads) continue;
            for (const auto& target_key : child_targets) {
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
        validate_concatenation_sources();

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
            packed_reads, &top_generated_functions, scope.path};
        result.clocks.assign(1, clock);
        const auto start = result.next_state_equations.size();
        lower_top_checks(result, group, *selected_unit, visible, local_constants, {}, nullptr,
            dynamic_packed_reads, packed_reads, &functions);
        if (event_bindings) {
            for (auto index = start; index < result.next_state_equations.size(); ++index)
                event_bindings->state_domains.emplace(result.next_state_equations[index].target, clock);
        }
    }
    result.clocks = std::move(domains);
    if (!event_bindings) {
        lower_top_checks(result, *selected, *selected_unit, signals, constants,
                         source_units, attach_standalone ? references : nullptr);
    } else if (attach_standalone && references != nullptr) {
        auto standalone_only = *selected;
        standalone_only.property_declarations.clear();
        standalone_only.property_checks.clear();
        const auto first_state = result.next_state_equations.size();
        const auto first_property = result.properties.size();
        lower_top_checks(result, standalone_only, *selected_unit, signals, constants,
            source_units, references, dynamic_packed_reads, packed_reads);
        if (result.properties.size() != first_property) {
            const auto& clock = result.properties[first_property].clock;
            for (std::size_t property = first_property + 1; property < result.properties.size(); ++property) {
                if (result.properties[property].clock != clock) {
                    throw LoweringError(result.properties[property].location,
                        "standalone event-mask properties must share one clock",
                        frontend::InputDiagnosticKind::Unsupported);
                }
            }
            for (auto equation = first_state; equation < result.next_state_equations.size(); ++equation) {
                event_bindings->state_domains.emplace(result.next_state_equations[equation].target, clock);
            }
        }
    }
    if (dynamic_packed_reads || four_state) {
        std::set<std::string> packed_targets;
        for (const auto& [target, driver] : packed_bit_drivers) {
            (void)driver;
            packed_targets.insert(target);
        }
        separate_packed_driver_cycles(result, packed_targets);
    }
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
                packed_reads, &top_generated_functions, scope.path};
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
                        ProcessExpansion expansion;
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
    return lower_module(source_units, elaborated, has_standalone ? &references : nullptr, has_standalone);
}

TIRModule lower_event_domain_equations(const std::vector<frontend::SyntaxUnit>& units,
    const elaboration::ElaborationResult& design, EventStateBindings& bindings, PackedReadEncoding packed_reads) {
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
    const bool has_standalone = std::any_of(units.begin(), units.end(), [](const auto& unit) {
        return !unit.standalone_checks.empty() || !unit.standalone_declarations.empty();
    });
    HierarchyReferences hierarchy_references;
    auto model = lower_module(units, design,
        &hierarchy_references, has_standalone,
        &collected, packed_reads);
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
        const bool synthesis = model.semantic_profile == frontend::kEventMaskSynthesisProfile;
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
                model.semantic_profile == frontend::kEventMaskSynthesisProfile, packed_reads);
            for (auto i = first_generated_state; i < model.next_state_equations.size(); ++i) {
                collected.state_domains.emplace(model.next_state_equations[i].target, clock);
            }
        }
        model.clocks = domains;
    }
    if (model.semantic_profile == frontend::kEventMaskSynthesisProfile) {
        for (auto* equations : {&model.combinational_equations, &model.next_state_equations}) {
            for (auto& equation : *equations) ExpressionParser::fold_constant_division(equation.expression);
        }
        for (auto& property : model.properties) {
            const auto fold_sequence = [](TIRSequence& sequence) {
                for (auto& term : sequence.terms) ExpressionParser::fold_constant_division(term.predicate);
                for (auto& transition : sequence.automaton.transitions) {
                    ExpressionParser::fold_constant_division(transition.predicate);
                }
            };
            if (property.disable_iff) ExpressionParser::fold_constant_division(*property.disable_iff);
            fold_sequence(property.antecedent);
            if (property.consequent) fold_sequence(*property.consequent);
        }
    }
    bindings = std::move(collected);
    return model;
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

std::string serialize_tir(const TIRModule& module) {
    std::string output = "{\"schema_version\":" +
        json_string(module.schema_version) +
        ",\"semantic_profile\":" + json_string(module.semantic_profile) +
        ",\"input_sha256\":" + json_string(module.input_hash) +
        ",\"top_module\":" + json_string(module.name) +
        (module.cnf_encoding.empty() ? "" : ",\"cnf_encoding\":\"" + module.cnf_encoding + "\"") +
        ",\"signals\":[";
    for (std::size_t i = 0; i < module.signals.size(); ++i) {
        if (i != 0) output.push_back(',');
        const auto& signal = module.signals[i];
        output += "{\"name\":" + json_string(signal.name) +
            ",\"width\":" + std::to_string(signal.width) +
            ",\"signed\":" + (signal.is_signed ? "true" : "false") +
            ",\"role\":" + json_string(signal.role) +
            ",\"source\":{" +
            "\"file\":" + json_string(signal.location.file) +
            ",\"line\":" + std::to_string(signal.location.line) +
            ",\"column\":" + std::to_string(signal.location.column) + "}}";
    }
    output += "],\"parameters\":[";
    for (std::size_t i = 0; i < module.parameters.size(); ++i) {
        if (i != 0) output.push_back(',');
        const auto& parameter = module.parameters[i];
        output += "{\"name\":" + json_string(parameter.name) +
            ",\"kind\":" + json_string(parameter.kind) +
            ",\"value\":" + (parameter.array_elements ? "null" : parameter.wide_value ?
                json_string(elaboration::integral_value_text(parameter.value, parameter.is_signed, parameter.wide_value)) :
                elaboration::integral_value_text(parameter.value, parameter.is_signed)) +
            ",\"width\":" + std::to_string(parameter.width) +
            ",\"signed\":" + (parameter.is_signed ? "true" : "false");
        if (parameter.array_elements) {
            output += ",\"array_elements\":[";
            for (std::size_t entry = 0; entry < parameter.array_elements->size(); ++entry) {
                if (entry) output.push_back(',');
                output += json_string(elaboration::packed_literal_text(parameter.array_elements->at(entry)));
            }
            output.push_back(']');
        }
        output += ",\"source\":{"
            "\"file\":" + json_string(parameter.location.file) +
            ",\"line\":" + std::to_string(parameter.location.line) +
            ",\"column\":" + std::to_string(parameter.location.column) + "}}";
    }
    if (!module.four_state_async_resets.empty()) {
        output += "],\"four_state_async_resets\":[";
        const char* separator = "";
        for (const auto& [reset, active_high] : module.four_state_async_resets) {
            output += std::string(separator) + "{\"input\":" + json_string(reset) +
                ",\"active_high\":" + (active_high ? "true" : "false") +
                ",\"interval_input\":" + json_string(four_state_reset_marker(reset)) + "}";
            separator = ",";
        }
    }
    output += "],\"clocks\":[";
    for (std::size_t i = 0; i < module.clocks.size(); ++i) {
        if (i != 0) output.push_back(',');
        output += json_string(module.clocks[i]);
    }
    output += "],\"history_guards\":[";
    for (std::size_t i = 0; i < module.history_guards.size(); ++i) {
        if (i != 0) output.push_back(',');
        const auto& guard = module.history_guards[i];
        output += "{\"clock\":" + json_string(guard.clock) +
            ",\"delay\":" + std::to_string(guard.delay) +
            ",\"initially_valid\":false," +
            "\"state_chain_initial_value\":\"0\"," +
            "\"valid_after_samples\":" + std::to_string(guard.delay) +
            ",\"reset_behavior\":\"retains_across_reset\",\"valid_signal\":" +
            json_string(guard.valid_signal) + ",\"state_chain\":[";
        for (std::size_t stage = 0; stage < guard.state_chain.size(); ++stage) {
            if (stage != 0) output.push_back(',');
            output += json_string(guard.state_chain[stage]);
        }
        output += "]}";
    }
    output += "],\"initial_values\":[";
    for (std::size_t i = 0; i < module.initial_values.size(); ++i) {
        if (i != 0) output.push_back(',');
        const auto& initial = module.initial_values[i];
        output += "{\"signal\":" + json_string(initial.signal) +
            ",\"value\":" + (initial.value.width() <= 64
                ? initial.value.decimal() : json_string("0x" + initial.value.hex())) +
            ",\"source\":{\"file\":" + json_string(initial.location.file) +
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
                json_string(term.location.file) +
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
                json_string(transition.location.file) +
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
        output += "{\"name\":" + json_string(property.name) +
            ",\"kind\":" + json_string(property.kind) +
            ",\"clock\":" + json_string(property.clock) +
            ",\"implication\":" + json_string(property.implication) +
            ",\"history_guard_delay\":" +
            std::to_string(property.history_guard_delay) +
            ",\"history_guard_signal\":" +
            (property.history_guard_signal.empty()
                ? std::string("null")
                : json_string(property.history_guard_signal)) +
            ",\"split_history_guards\":" +
            std::string(property.split_history_guards ? "true" : "false") +
            ",\"antecedent_history_guard_delay\":" +
            std::to_string(property.antecedent_history_guard_delay) +
            ",\"antecedent_history_guard_signal\":" +
            (property.antecedent_history_guard_signal.empty()
                ? std::string("null")
                : json_string(property.antecedent_history_guard_signal)) +
            ",\"consequent_history_guard_delay\":" +
            std::to_string(property.consequent_history_guard_delay) +
            ",\"consequent_history_guard_signal\":" +
            (property.consequent_history_guard_signal.empty()
                ? std::string("null")
                : json_string(property.consequent_history_guard_signal)) +
            ",\"source\":{\"file\":" +
            json_string(property.location.file) +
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
        output += "{\"target\":" + json_string(equation.target) +
            ",\"target_width\":" + std::to_string(equation.target_width) +
            ",\"source\":{" +
            "\"file\":" + json_string(equation.location.file) +
            ",\"line\":" + std::to_string(equation.location.line) +
            ",\"column\":" + std::to_string(equation.location.column) + "}" +
            ",\"expression\":" + serialize_expression(equation.expression) + "}";
    }
    output += "],\"next_state_equations\":[";
    for (std::size_t i = 0; i < module.next_state_equations.size(); ++i) {
        if (i != 0) output.push_back(',');
        const auto& equation = module.next_state_equations[i];
        output += "{\"target\":" + json_string(equation.target) +
            ",\"target_width\":" + std::to_string(equation.target_width) +
            ",\"source\":{" +
            "\"file\":" + json_string(equation.location.file) +
            ",\"line\":" + std::to_string(equation.location.line) +
            ",\"column\":" + std::to_string(equation.location.column) + "}" +
            ",\"expression\":" + serialize_expression(equation.expression) + "}";
    }
    output += "]}";
    return output;
}

} // namespace q3a::lowering
