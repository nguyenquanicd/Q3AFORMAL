#include "elaborator.hpp"
#include "../lowering/packed_value.hpp"
#include "../lowering/unsized_based_literal.hpp"
#ifdef Q3A_ENABLE_DEVELOPMENT_FOUR_STATE
#include "../four_state/source.hpp"
#endif
#include "../frontend/decimal_literal.hpp"

#include "../frontend/lexer.hpp"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <limits>
#include <memory>
#include <set>
#include <string_view>
#include <utility>

namespace q3a::elaboration {

std::map<std::string, const TypedSignal*> visible_generate_signals(
    const std::vector<GenerateResolution>& scopes, const std::string& scope_path,
    const std::map<std::string, TypedConstant>& scoped_constants) {
    std::map<std::string, const TypedSignal*> visible;
    for (const auto& scope : scopes) {
        const auto& path = scope.scope_path;
        if (!scope.declared_signal ||
            (path != scope_path && !(path.size() < scope_path.size() &&
                scope_path.compare(0, path.size(), path) == 0 && scope_path[path.size()] == '.'))) {
            continue;
        }
        const auto constant = scoped_constants.find(scope.local_name);
        if (constant != scoped_constants.end() && path.size() <= constant->second.name.rfind('.')) {
            continue;
        }
        const auto previous = visible.find(scope.local_name);
        const auto& signal = *scope.declared_signal;
        if (previous == visible.end() || previous->second->name.size() < signal.name.size()) {
            visible.insert_or_assign(scope.local_name, &signal);
        }
    }
    return visible;
}

std::vector<BoundStructPatternField> bind_struct_pattern(const PackedMembers& members,
    const std::vector<frontend::AssignmentPatternEntry>& entries, const frontend::SourceLocation& location) {
    std::vector<std::string> fields;
    for (const auto& [name, member] : members) {
        if (name.find('.') != std::string::npos) continue;
        if (member.union_member) {
            throw ElaborationError(location, "packed union assignment patterns are outside the supported profile");
        }
        fields.push_back(name);
    }
    std::sort(fields.begin(), fields.end(), [&](const auto& lhs, const auto& rhs) {
        return members.at(lhs).offset > members.at(rhs).offset;
    });
    const bool named = entries.front().key.has_value();
    std::map<std::string, const frontend::AssignmentPatternEntry*> explicit_values;
    const frontend::AssignmentPatternEntry* default_value = nullptr;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto& entry = entries[i];
        if (entry.key_expression && !entry.key) {
            throw ElaborationError(entry.location, "struct assignment pattern requires a field name");
        }
        if (entry.key.has_value() != named) {
            throw ElaborationError(entry.location, "assignment pattern mixes named and positional entries");
        }
        if (!named && i >= fields.size()) {
            throw ElaborationError(entry.location, "assignment pattern has excess positional entries");
        }
        const auto& key = named ? *entry.key : fields[i];
        if (named && key == "default") {
            if (default_value) throw ElaborationError(entry.location, "duplicate default assignment pattern entry");
            default_value = &entry;
        } else if (key.find('.') != std::string::npos || !members.count(key)) {
            throw ElaborationError(entry.location, "unknown assignment pattern field '" + key + "'");
        } else if (!explicit_values.emplace(key, &entry).second) {
            throw ElaborationError(entry.location, "duplicate assignment pattern field '" + key + "'");
        }
    }

    std::vector<BoundStructPatternField> bound;
    bound.reserve(fields.size());
    for (const auto& field : fields) {
        const auto selected = explicit_values.find(field);
        const auto* entry = selected == explicit_values.end() ? default_value : selected->second;
        if (!entry) throw ElaborationError(location, "assignment pattern omits field '" + field + "'");
        bound.emplace_back(field, entry);
    }
    return bound;
}

std::vector<const frontend::AssignmentPatternEntry*> bind_array_pattern(frontend::PackedBounds bounds,
    const std::vector<frontend::AssignmentPatternEntry>& entries, const frontend::SourceLocation& location,
    const std::function<std::int64_t(frontend::ExpressionSpan)>& evaluate_index) {
    const auto keyed = [](const auto& entry) { return entry.key || entry.key_expression; };
    const auto count = frontend::packed_extent(bounds);
    std::vector<const frontend::AssignmentPatternEntry*> ordered;
    ordered.reserve(count);
    if (std::none_of(entries.begin(), entries.end(), keyed)) {
        if (entries.size() != count) {
            throw ElaborationError(location, "array pattern requires one positional value per element");
        }
        for (const auto& entry : entries) ordered.push_back(&entry);
        return ordered;
    }
    ordered.resize(count);
    const frontend::AssignmentPatternEntry* fallback = nullptr;
    for (const auto& entry : entries) {
        if (entry.key == "default") {
            if (fallback) throw ElaborationError(entry.location, "duplicate default assignment pattern entry");
            fallback = &entry;
            continue;
        }
        if (!entry.key_expression) {
            throw ElaborationError(entry.location, "array pattern mixes indexed and positional entries");
        }
        const auto label = evaluate_index(*entry.key_expression);
        if (label < std::min(bounds.first, bounds.second) || label > std::max(bounds.first, bounds.second)) {
            throw ElaborationError(entry.location, "array pattern index is outside the declared range");
        }
        const auto offset = frontend::resolve_packed_select(bounds, count, label, std::nullopt).offset;
        auto& slot = ordered.at(count - offset - 1);
        if (slot) throw ElaborationError(entry.location, "duplicate array assignment pattern index");
        slot = &entry;
    }
    for (auto& entry : ordered) {
        if (!entry) entry = fallback;
        if (!entry) throw ElaborationError(location, "array assignment pattern omits an index");
    }
    return ordered;
}

namespace {

using lowering::PackedValue;
using Environment = std::map<std::string, std::int64_t>;
struct ConstantType {
    std::uint64_t width;
    bool is_signed;
    std::optional<frontend::PackedBounds> packed_bounds = std::nullopt;
    std::optional<PackedValue> wide_value = std::nullopt;
    std::shared_ptr<const PackedMembers> members = {};
    std::optional<std::string> enum_type = std::nullopt;
    std::vector<frontend::PackedDimension> dimensions{};
    bool unpacked_array = false;
    ConstantArrayElements array_elements{};
    std::optional<bool> four_state{};
    std::string four_state_literal{};
};
struct ConstantValue {
    std::int64_t value;
    ConstantType type;
};
using ConstantTypes = std::map<std::string, ConstantType>;

ConstantType field_constant_type(const PackedMembers& members, const std::string& name);

std::int64_t interpret_bits(std::uint64_t bits) {
    constexpr auto max_signed = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    return bits <= max_signed ? static_cast<std::int64_t>(bits)
                              : -1 - static_cast<std::int64_t>(~bits);
}

ConstantValue make_constant(PackedValue bits, ConstantType type) {
    bits = bits.resized(type.width);
    if (type.width > 64) {
        // The legacy scalar projection is used only by checked host/index paths.
        type.wide_value = bits;
        return {interpret_bits(bits.limb(0)), std::move(type)};
    }
    const auto value = interpret_bits(bits.resized(64, type.is_signed).to_uint64());
    type.wide_value.reset();
    return {value, std::move(type)};
}

PackedValue constant_bits(std::int64_t value, const ConstantType& type) {
    if (!type.four_state_literal.empty()) {
        throw std::invalid_argument("constant requires a known integral value, but contains X or Z");
    }
    if (type.wide_value) return *type.wide_value;
    return PackedValue(type.width, static_cast<std::uint64_t>(value));
}

#ifdef Q3A_ENABLE_DEVELOPMENT_FOUR_STATE
std::optional<lowering::TypedExpression> lower_unknown_constant(
    const std::vector<frontend::Token>& tokens, frontend::ExpressionSpan span,
    const Environment& environment, const ConstantTypes* types, std::uint64_t destination_width,
    std::optional<bool> comparison_signed = std::nullopt) {
    bool needs_four_state = false;
    for (auto index = span.first_token; index < span.after_last_token; ++index) {
        const auto& token = tokens[index];
        if (frontend::has_unknown_digits(token)) {
            needs_four_state = true;
            break;
        }
        if (!types || token.kind != frontend::TokenKind::Identifier) continue;
        if (index >= span.first_token + 2 && tokens[index - 1].text == "(" &&
            frontend::is_fixed_array_query(tokens[index - 2].text)) continue;
        const auto name = frontend::read_scoped_name(tokens, index, span.after_last_token);
        --index;
        const auto found = types->find(name);
        if (found != types->end() && !found->second.four_state_literal.empty()) {
            needs_four_state = true;
            break;
        }
    }
    if (!needs_four_state) return std::nullopt;
    std::map<std::string, lowering::TIRConstant> constants;
    if (types) {
        for (const auto& [name, type] : *types) {
            const auto entry = environment.find(name);
            if (entry == environment.end()) continue;
            constants.emplace(name, lowering::TIRConstant{name, "constant", entry->second, type.width,
                type.is_signed, {}, type.packed_bounds, type.wide_value, type.members, type.dimensions,
                type.unpacked_array, type.enum_type, type.array_elements, type.four_state_literal});
        }
    }
    return lowering::lower_four_state_constant(tokens, span, constants, destination_width, comparison_signed);
}

ConstantValue make_four_state_constant(four_state::Word value, ConstantType type) {
    if (type.four_state == false) {
        return make_constant(value.data() & ~value.meta(), std::move(type));
    }
    if (!value.meta().any()) return make_constant(value.data(), std::move(type));
    type.four_state_literal = std::to_string(type.width) + (type.is_signed ? "'sb" : "'b") + value.bits();
    return {0, std::move(type)};
}
#endif

class ConstantExpression {
public:
    ConstantExpression(const std::vector<frontend::Token>& tokens,
                       frontend::ExpressionSpan span,
                       const Environment& environment,
                       const ConstantTypes* bound_types = nullptr,
                       std::uint64_t destination_width = 0)
        : tokens_(tokens), index_(span.first_token), end_(span.after_last_token),
          environment_(environment), bound_types_(bound_types),
          destination_width_(destination_width) {}

    std::int64_t evaluate(bool require_signed_index = true) {
#ifdef Q3A_ENABLE_DEVELOPMENT_FOUR_STATE
        if (const auto expression = lower_unknown_constant(tokens_, {index_, end_}, environment_,
                bound_types_, destination_width_)) {
            const auto value = four_state::evaluate_constant(*expression);
            if (value.meta().any()) {
                if (!require_signed_index && destination_width_ == 0) {
                    return four_state::truth(value) == four_state::Logic::One;
                }
                fail_at(index_, "constant index or dimension requires a known value");
            }
            const auto scalar = host_value(value.data(), expression->is_signed, index_);
            if (require_signed_index && !destination_width_ && !expression->is_signed && scalar < 0)
                fail_at(index_, "constant select bound exceeds the signed 64-bit index range");
            return scalar;
        }
#endif
        const auto expression = parse_complete_expression();
        // Keep the prior untyped integer policy at call sites that do not
        // supply declaration types, and for untyped parameter dependencies.
        if (!bound_types_ || !types_complete_ ||
            (require_signed_index && !destination_width_ && !saw_typed_operand_)) {
            return evaluate_legacy(expression);
        }
        auto context = expression.type;
        context.width = std::max(context.width, destination_width_);
        const auto value = evaluate_as(expression, context);
        if (require_signed_index && !destination_width_ && !context.is_signed && value < 0) {
            fail_at(expression.token, "constant select bound exceeds the signed 64-bit index range");
        }
        return value;
    }

    ConstantValue infer() {
#ifdef Q3A_ENABLE_DEVELOPMENT_FOUR_STATE
        if (const auto expression = lower_unknown_constant(tokens_, {index_, end_}, environment_, bound_types_, 0)) {
            ConstantType type{expression->width, expression->is_signed,
                frontend::PackedBounds{static_cast<std::int64_t>(expression->width - 1), 0}};
            return make_four_state_constant(four_state::evaluate_constant(*expression), std::move(type));
        }
#endif
        const auto expression = parse_complete_expression();
        if (!types_complete_) {
            fail_at(expression.token, "inferred integral constant requires resolved packed operand widths");
        }
        auto type = ConstantType{expression.type.width, expression.type.is_signed};
        type.four_state = expression.type.four_state;
        return make_constant(evaluate_bits(expression, type), type);
    }

    ConstantType expression_type() {
#ifdef Q3A_ENABLE_DEVELOPMENT_FOUR_STATE
        if (bound_types_ && index_ < end_ && tokens_[index_].kind == frontend::TokenKind::Identifier) {
            auto end = index_;
            const auto name = frontend::read_scoped_name(tokens_, end, end_);
            const auto type = bound_types_->find(name);
            if (end == end_ && type != bound_types_->end() && !type->second.four_state_literal.empty())
                return type->second;
        }
        if (const auto expression = lower_unknown_constant(tokens_, {index_, end_}, environment_, bound_types_, 0)) {
            ConstantType type{expression->width, expression->is_signed};
            type.enum_type = expression->enum_type;
            return type;
        }
#endif
        return parse_complete_expression().type;
    }

    std::pair<PackedValue, std::optional<PackedValue>> comparison_bits(const ConstantType& type) {
#ifdef Q3A_ENABLE_DEVELOPMENT_FOUR_STATE
        if (const auto expression = lower_unknown_constant(tokens_, {index_, end_}, environment_,
                bound_types_, type.width, type.is_signed)) {
            const auto value = four_state::evaluate_constant(*expression);
            if (value.meta().any()) return {value.data(), value.meta()};
            return {value.data(), std::nullopt};
        }
#endif
        const auto expression = parse_complete_expression();
        if (!types_complete_) {
            fail_at(expression.token, "generate case requires resolved constant operand widths");
        }
        return {evaluate_bits(expression, type).resized(type.width), std::nullopt};
    }

    ConstantValue initialize(ConstantType destination) {
#ifdef Q3A_ENABLE_DEVELOPMENT_FOUR_STATE
        if (const auto expression = lower_unknown_constant(tokens_, {index_, end_}, environment_,
                bound_types_, destination.width)) {
            if (destination.enum_type && expression->enum_type != destination.enum_type)
                fail_at(index_, "enum initializer requires a value of the same enum type");
            return make_four_state_constant(four_state::evaluate_constant(*expression)
                .resized(destination.width, expression->is_signed), std::move(destination));
        }
#endif
        const auto expression = parse_complete_expression();
        if (destination.enum_type && expression.type.enum_type != destination.enum_type) {
            fail_at(expression.token, "enum initializer requires a value of the same enum type");
        }
        if (!types_complete_) {
            const auto scalar = evaluate_legacy(expression);
            const auto bits = scalar < 0 ? PackedValue::from_signed(destination.width, scalar) :
                PackedValue(destination.width, static_cast<std::uint64_t>(scalar));
            return make_constant(bits, destination);
        }
        auto context = ConstantType{std::max(expression.type.width, destination.width), expression.type.is_signed};
        return make_constant(evaluate_bits(expression, context), destination);
    }

private:
    enum class MembershipKind { Value, ClosedRange, UpperBound, LowerBound };

    struct Node {
        std::size_t token;
        ConstantType type;
        PackedValue bits;
        std::vector<Node> children;
        std::vector<MembershipKind> membership{};
    };

    static inline const ConstantType boolean_type{1, false};

    Node parse_complete_expression() {
        if (index_ >= end_) fail_at(end_ == 0 ? 0 : end_ - 1, "empty constant expression");
        auto expression = parse_expression();
        if (index_ != end_) {
            fail("unexpected token in constant expression: '" + current().text + "'");
        }
        return expression;
    }

    std::int64_t evaluate_as(const Node& node, const ConstantType& type) const {
        return host_value(evaluate_bits(node, type), type.is_signed, node.token);
    }

    std::int64_t host_value(const PackedValue& value, bool is_signed, std::size_t token) const {
        const auto word = value.resized(64, is_signed);
        if (value.width() > 64 && word.resized(value.width(), is_signed) != value) {
            fail_at(token, "constant exceeds the signed 64-bit index or dimension range");
        }
        return interpret_bits(word.to_uint64());
    }

    static ConstantType merge_types(const ConstantType& left, const ConstantType& right) {
        return {std::max(left.width, right.width), left.is_signed && right.is_signed};
    }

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
        fail_at(index_ < tokens_.size() ? index_ : tokens_.size() - 1, message);
    }
    [[noreturn]] void fail_at(std::size_t index,
                              const std::string& message) const {
        const auto& location = tokens_[std::min(index, tokens_.size() - 1)].location;
        throw ElaborationError(location, message);
    }

    static int constant_precedence(std::string_view op) {
        return (op == "===" || op == "!==" || op == "==?" || op == "!=?")
            ? -1 : frontend::binary_operator_precedence(op);
    }

    Node parse_expression(int minimum_precedence = 0, bool concat_member = false) {
        auto left = parse_unary(concat_member);
        while (index_ < end_) {
            const auto precedence = constant_precedence(current().text);
            if (precedence < minimum_precedence) break;
            const auto position = index_++;
            if (tokens_[position].text == "inside") {
                const auto require = [&](const char* text) {
                    if (!accept(text)) fail(std::string("expected '") + text + "' in inside set");
                };
                auto entries = frontend::parse_membership_entries(
                    [&](const char* text) { return accept(text); }, require,
                    [&] { return parse_expression(); },
                    [&](const char* message) { fail_at(position, message); });
                Node membership{position, boolean_type, 0, {}};
                membership.children.push_back(std::move(left));
                for (auto& entry : entries) {
                    membership.membership.push_back(!entry.range ? MembershipKind::Value :
                        !entry.last ? MembershipKind::LowerBound :
                        !entry.first ? MembershipKind::UpperBound : MembershipKind::ClosedRange);
                    if (entry.first) membership.children.push_back(std::move(*entry.first));
                    if (entry.last) membership.children.push_back(std::move(*entry.last));
                }
                left = std::move(membership);
                saw_typed_operand_ = true;
                continue;
            }
            auto right = parse_expression(precedence + 1);
            // Multiplication uses the SystemVerilog expression width even when both
            // operands are unsized decimal literals.
            if (tokens_[position].text == "*") saw_typed_operand_ = true;
            auto type = precedence <= 2 || precedence == 6 || precedence == 7
                ? boolean_type : precedence == 8 || precedence == 11 ? left.type : merge_types(left.type, right.type);
            type.enum_type.reset();
            Node binary{position, type, 0, {}};
            binary.children.push_back(std::move(left));
            binary.children.push_back(std::move(right));
            left = std::move(binary);
        }
        if (minimum_precedence == 0 && at("?")) {
            const auto position = index_++;
            auto when_true = parse_expression();
            if (!accept(":")) fail("expected ':' in constant conditional expression");
            auto when_false = parse_expression();
            auto type = merge_types(when_true.type, when_false.type);
            if (when_true.type.enum_type == when_false.type.enum_type) type.enum_type = when_true.type.enum_type;
            Node conditional{position, std::move(type), 0, {}};
            conditional.children.push_back(std::move(left));
            conditional.children.push_back(std::move(when_true));
            conditional.children.push_back(std::move(when_false));
            return conditional;
        }
        return left;
    }

    Node parse_unary(bool concat_member = false) {
        const bool reduction = index_ < end_ && frontend::is_reduction_operator(current().text);
        if (at("+") || at("-") || at("!") || at("~") || reduction) {
            const auto position = index_++;
            auto operand = parse_unary();
            Node unary{position, reduction || tokens_[position].text == "!" ? boolean_type : operand.type, 0, {}};
            unary.type.enum_type.reset();
            unary.children.push_back(std::move(operand));
            return unary;
        }
        return parse_primary(concat_member);
    }

    Node parse_concatenation_select(Node value) {
        if (!accept("[")) return value;
        const auto select_token = index_ - 1;
        const auto first = parse_expression();
        const auto base = evaluate_as(first, first.type);
        std::optional<std::int64_t> last;
        std::optional<frontend::IndexedPartSelect> indexed;
        if (accept(":")) {
            const auto end = parse_expression();
            last = evaluate_as(end, end.type);
        } else if (at("+:") || at("-:")) {
            const bool ascending = advance().text == "+:";
            const auto size = parse_expression();
            const auto width = evaluate_as(size, size.type);
            if (width <= 0 || static_cast<std::uint64_t>(width) > PackedValue::max_width)
                fail_at(select_token, "indexed part-select width is nonpositive or exceeds the packed profile limit");
            indexed = frontend::IndexedPartSelect{ascending, width};
        }
        if (!accept("]")) fail("expected ']' after select expression");
        const frontend::PackedBounds bounds{static_cast<std::int64_t>(value.type.width - 1), 0};
        frontend::PackedSelection selected{};
        try {
            selected = indexed ? frontend::resolve_indexed_part_select(bounds, value.type.width, base, *indexed)
                : frontend::resolve_packed_select(bounds, value.type.width, base, last);
        } catch (const std::invalid_argument& error) {
            fail_at(select_token, error.what());
        }
        return {select_token, {selected.width, false},
            evaluate_bits(value, value.type).slice(selected.offset, selected.width), {}};
    }

    Node parse_primary(bool concat_member = false) {
        if (index_ >= end_) fail("expected operand in constant expression");
        const auto position = index_;
        if (current().size_cast_prefix && index_ + current().size_cast_prefix < end_) {
            const auto apostrophe = index_ + current().size_cast_prefix;
            const auto width = ConstantExpression(tokens_, {index_, apostrophe}, environment_, bound_types_).evaluate();
            if (width <= 0 || width > static_cast<std::int64_t>(PackedValue::max_width)) {
                fail_at(position, "size cast width must be in 1.." + std::to_string(PackedValue::max_width));
            }
            index_ = apostrophe;
            if (!accept("'") || !accept("(")) fail("expected size cast operand");
            auto value = parse_expression();
            if (!accept(")")) fail("expected ')' after size cast operand");
            saw_typed_operand_ = true;
            return {position, {static_cast<std::uint64_t>(width), value.type.is_signed}, 0, {std::move(value)}};
        }
        if (const auto& cast = current().packed_cast) {
            const auto width = environment_.find(cast->width_constant);
            if (width == environment_.end() || width->second <= 0 ||
                width->second > static_cast<std::int64_t>(PackedValue::max_width)) {
                fail_at(position, "cannot resolve the target width of a packed cast");
            }
            frontend::read_scoped_name(tokens_, index_, end_);
            if (!accept("'") || !accept("(")) fail("expected packed cast operand");
            auto value = parse_expression();
            if (!accept(")")) fail("expected ')' after packed cast operand");
            ConstantType type{static_cast<std::uint64_t>(width->second), cast->is_signed};
            type.enum_type = cast->enum_type;
            if (bound_types_) {
                const auto resolved = bound_types_->find(cast->width_constant);
                if (resolved != bound_types_->end() && resolved->second.enum_type) {
                    type.enum_type = resolved->second.enum_type;
                }
            }
            saw_typed_operand_ = true;
            return {position, std::move(type), 0, {std::move(value)}};
        }
        if (current().kind == frontend::TokenKind::Number) {
            advance();
            return parse_integer_literal(position);
        }
        if (accept("$signed") || accept("$unsigned")) {
            if (!accept("(")) fail("expected '(' after signing conversion");
            auto argument = parse_expression();
            if (!accept(")")) fail("expected ')' after signing conversion argument");
            saw_typed_operand_ = true;
            return {position, {argument.type.width, tokens_[position].text == "$signed"},
                0, {std::move(argument)}};
        }
        if (accept("$clog2")) {
            if (!accept("(")) fail("expected '(' after $clog2");
            const auto argument = parse_expression();
            if (!accept(")")) fail("expected ')' after $clog2 argument");
            const auto value = lowering::ceiling_log2(evaluate_bits(argument, argument.type));
            saw_typed_operand_ = true;
            return {position, {32, true}, PackedValue(32, value), {}};
        }
        if (frontend::is_fixed_array_query(current().text)) {
            const auto function = advance().text;
            if (!accept("(")) fail("expected '(' after " + function);
            const auto name = frontend::read_scoped_name(tokens_, index_, end_);
            std::int64_t dimension = 1;
            if (accept(",")) {
                const auto argument = parse_expression();
                dimension = evaluate_as(argument, argument.type);
            }
            if (!accept(")")) fail("expected ')' after " + function + " arguments");
            if (bound_types_) {
                const auto declaration = bound_types_->find(name);
                if (declaration != bound_types_->end()) {
                    const auto& type = declaration->second;
                    if (const auto value = frontend::fixed_array_query(function, type.dimensions,
                            type.packed_bounds, dimension)) {
                        saw_typed_operand_ = true;
                        return {position, {32, true}, PackedValue(32, static_cast<std::uint32_t>(*value)), {}};
                    }
                }
            }
            fail_at(position, function + " requires a valid constant dimension of a named fixed constant array or vector");
        }
        if (current().kind == frontend::TokenKind::Identifier) {
            const auto name = frontend::read_scoped_name(tokens_, index_, end_);
            const auto found = environment_.find(name);
            if (found == environment_.end()) {
                fail_at(position, "constant expression references unresolved name '" + name + "'");
            }
            ConstantType type{64, true};
            if (bound_types_) {
                const auto declared = bound_types_->find(name);
                if (declared == bound_types_->end() || declared->second.width == 0 ||
                    (declared->second.width > PackedValue::max_width && !declared->second.array_elements)) {
                    types_complete_ = false;
                } else {
                    type = declared->second;
                    saw_typed_operand_ = true;
                }
            }
            // The known-value evaluator can use an X/Z constant's shape, but cannot project its data.
            if (!type.four_state_literal.empty()) {
                fail_at(position, "constant expression requires a known integral value, but '" + name + "' contains X or Z");
            }
            // Identifier values already carry their declaration conversion.
            auto bits = type.array_elements ? PackedValue(1, 0) : constant_bits(found->second, type);
            if (type.unpacked_array && !at("[")) {
                fail_at(position, "constant array access requires an element index");
            }
            while (at(".") || at("[")) {
                const auto selection_token = index_++;
                if (tokens_[selection_token].text == ".") {
                    if (!type.dimensions.empty()) {
                        fail_at(selection_token, "packed array field access requires a complete element selection");
                    }
                    if (index_ >= end_ || current().kind != frontend::TokenKind::Identifier) {
                        fail("expected a constant packed struct field");
                    }
                    const auto path = advance().text;
                    if (!type.members || !type.members->count(path)) {
                        fail_at(index_ - 1, "unknown constant packed struct field '" + path + "'");
                    }
                    const auto& field = type.members->at(path);
                    bits = bits.slice(field.offset, field.width);
                    type = field_constant_type(*type.members, path);
                    continue;
                }
                const bool dimensioned = !type.dimensions.empty();
                const auto bounds = dimensioned ? std::optional{type.dimensions.front().bounds} : type.packed_bounds;
                if (!bounds) {
                    fail_at(selection_token, "bit/part select requires a declared packed vector with known bounds");
                }
                const auto count = dimensioned ? frontend::packed_extent(*bounds) : type.width;
                const auto stride = type.width / count;
                const auto index_value = [&](const Node& expression) {
                    const auto value = evaluate_as(expression, expression.type);
                    if (!expression.type.is_signed && value < 0) {
                        fail_at(expression.token, "constant select bound exceeds the signed 64-bit index range");
                    }
                    return value;
                };
                const auto first = index_value(parse_expression());
                std::optional<std::int64_t> last;
                if (accept(":")) last = index_value(parse_expression());
                std::optional<frontend::IndexedPartSelect> indexed;
                if (at("+:") || at("-:")) {
                    const bool increasing = advance().text == "+:";
                    indexed = frontend::IndexedPartSelect{increasing, index_value(parse_expression())};
                }
                const bool part_select = last.has_value() || indexed.has_value();
                if (!accept("]")) fail("expected ']' after select expression");
                if (type.unpacked_array && part_select) {
                    fail_at(selection_token, "constant array access requires a single element index");
                }
                try {
                    const auto selected = indexed ?
                        frontend::resolve_indexed_part_select(*bounds, count, first, *indexed) :
                        frontend::resolve_packed_select(*bounds, count, first, last);
                    if (type.array_elements) {
                        auto element = type.array_elements->at(count - 1 - selected.offset);
                        type.array_elements.reset();
                        bits = std::move(element);
                    } else {
                        bits = bits.slice(selected.offset * stride, selected.width * stride);
                    }
                    if (dimensioned && !part_select) {
                        type.width = stride;
                        type.is_signed = type.dimensions.front().signed_element;
                        type.packed_bounds.reset();
                        type.dimensions.erase(type.dimensions.begin());
                        type.unpacked_array = false;
                    } else {
                        type = ConstantType{selected.width * stride, false};
                    }
                } catch (const std::invalid_argument& error) {
                    fail_at(selection_token, error.what());
                }
            }
            return {position, type, bits, {}};
        }
        if (accept("(")) {
            auto value = parse_expression();
            if (!accept(")")) fail("expected ')' in constant expression");
            return value;
        }
        if (accept("{")) {
            Node concatenation{position, {0, false}, 0, {}};
            auto member = parse_expression(0, true);
            if (at("{")) {
                const auto count = evaluate_as(member, member.type);
                auto value = parse_primary();
                if (count < 0 || value.type.width == 0 ||
                    static_cast<std::uint64_t>(count) > PackedValue::max_width / value.type.width) {
                    fail_at(position, "replication requires a positive count and a result within the packed profile limit");
                }
                concatenation.type.width = static_cast<std::uint64_t>(count) * value.type.width;
                concatenation.children.assign(static_cast<std::size_t>(count), value);
                if (!accept("}")) fail("expected '}' after constant replication");
                if (count == 0) {
                    if (!concat_member || (!at(",") && !at("}"))) {
                        fail_at(position, "replication requires a positive count outside a concatenation operand");
                    }
                    (void)evaluate_bits(value, value.type);
                }
                saw_typed_operand_ = true;
                return parse_concatenation_select(std::move(concatenation));
            }
            for (;;) {
                const auto& member_token = tokens_[member.token];
                if (member.children.empty() && member_token.kind == frontend::TokenKind::Number &&
                    member_token.text.find('\'') == std::string::npos) {
                    fail_at(member.token, "unsized decimal concatenation member requires an explicit width");
                }
                if (member.type.width > PackedValue::max_width - concatenation.type.width) {
                    fail_at(position, "constant concatenation width exceeds the packed profile limit");
                }
                concatenation.type.width += member.type.width;
                if (member.type.width != 0) concatenation.children.push_back(std::move(member));
                if (!accept(",")) break;
                member = parse_expression(0, true);
            }
            if (!accept("}")) fail("expected '}' after constant concatenation");
            if (concatenation.type.width == 0) fail_at(position, "concatenation requires at least one nonempty operand");
            saw_typed_operand_ = true;
            return parse_concatenation_select(std::move(concatenation));
        }
        fail("unsupported constant-expression operand '" + current().text + "'");
    }

    Node parse_integer_literal(std::size_t position) {
        const auto& token = tokens_[position];
        if (token.text == "'0" || token.text == "'1") {
            saw_typed_operand_ = true;
            return {position, {1, false}, token.text == "'1" ? 1U : 0U, {}};
        }
        const auto quote = token.text.find('\'');
        if (quote == std::string::npos) {
            const auto decimal = frontend::decode_unsized_decimal(token.text);
            if (!decimal) {
                fail_at(position, "unsized decimal constant is outside the signed 64-bit implementation range");
            }
            return {position, {decimal->width, true}, decimal->value, {}};
        }
        if (quote == 0) {
            try {
                const auto value = lowering::decode_unsized_based_literal(token.text);
                saw_typed_operand_ = true;
                return {position, {value.bits.width(), value.is_signed}, value.bits, {}};
            } catch (const std::invalid_argument& error) {
                fail_at(position, error.what());
            }
        }
        std::string width_text = token.text.substr(0, quote);
        width_text.erase(std::remove(width_text.begin(), width_text.end(), '_'),
                         width_text.end());
        std::uint64_t declared_width = 0;
        const auto width_parse = std::from_chars(width_text.data(),
            width_text.data() + width_text.size(), declared_width);
        if (width_parse.ec != std::errc{} ||
            width_parse.ptr != width_text.data() + width_text.size() ||
            declared_width == 0 || declared_width > PackedValue::max_width) {
            fail_at(position, "based literal width must be positive and fit the packed profile");
        }
        auto base_index = quote + 1;
        bool is_signed = false;
        if (base_index < token.text.size() &&
            (token.text[base_index] == 's' || token.text[base_index] == 'S')) {
            is_signed = true;
            ++base_index;
        }
        if (base_index >= token.text.size()) {
            fail_at(position, "malformed based integer literal");
        }
        const char base_char = static_cast<char>(std::tolower(
            static_cast<unsigned char>(token.text[base_index])));
        unsigned base = 0;
        if (base_char == 'b') base = 2;
        else if (base_char == 'o') base = 8;
        else if (base_char == 'd') base = 10;
        else if (base_char == 'h') base = 16;
        else fail_at(position, "unsupported based integer radix");

        auto digits = token.text.substr(base_index + 1);
        digits.erase(std::remove(digits.begin(), digits.end(), '_'), digits.end());
        saw_typed_operand_ = true;
        try {
            const auto raw = PackedValue::parse_unsigned(std::max<std::uint64_t>(64, declared_width), digits, base);
            return {position, {declared_width, is_signed}, raw.resized(declared_width), {}};
        } catch (const std::invalid_argument& error) {
            fail_at(position, error.what());
        }
    }

    template <typename Integer>
    static bool compare(const std::string& op, Integer left, Integer right) {
        if (op == "==") return left == right;
        if (op == "!=") return left != right;
        if (op == "<") return left < right;
        if (op == "<=") return left <= right;
        if (op == ">") return left > right;
        return left >= right;
    }

    PackedValue evaluate_bits(const Node& node, const ConstantType& context) const {
        const auto& op = tokens_[node.token].text;
        const auto count = node.children.size();
        const auto width = context.width;
        if (op == "inside") {
            auto comparison = node.children.front().type;
            for (const auto& operand : node.children) comparison = merge_types(comparison, operand.type);
            const auto value = evaluate_bits(node.children.front(), comparison);
            std::size_t operand_index = 1;
            const auto compare_next = [&] {
                return value.compare(evaluate_bits(node.children[operand_index++], comparison), comparison.is_signed);
            };
            for (const auto kind : node.membership) {
                const auto first = compare_next();
                switch (kind) {
                    case MembershipKind::Value: if (first == 0) return PackedValue(width, 1); break;
                    case MembershipKind::LowerBound: if (first >= 0) return PackedValue(width, 1); break;
                    case MembershipKind::UpperBound: if (first <= 0) return PackedValue(width, 1); break;
                    case MembershipKind::ClosedRange: {
                        const auto last = compare_next();
                        if (first >= 0 && last <= 0) return PackedValue(width, 1);
                        break;
                    }
                }
            }
            return PackedValue(width, 0);
        }
        if (op == "{") {
            PackedValue packed(node.type.width, 0);
            for (const auto& member : node.children) {
                packed = packed.shifted(member.type.width, true) |
                    evaluate_bits(member, member.type).resized(node.type.width);
            }
            return packed.resized(width);
        }
        if (count == 0) {
            if (op == "'1") return PackedValue::all_ones(width);
            return node.bits.resized(node.type.width).resized(width, node.type.is_signed && context.is_signed);
        }

        const auto& left = node.children[0];
        if (count == 1) {
            if (tokens_[node.token].packed_cast || tokens_[node.token].size_cast_prefix) {
                const ConstantType operand_context{std::max(left.type.width, node.type.width), left.type.is_signed};
                return evaluate_bits(left, operand_context).resized(node.type.width)
                    .resized(width, node.type.is_signed && context.is_signed);
            }
            if (op == "!") return PackedValue(width, !evaluate_bits(left, left.type).any());
            if (frontend::is_reduction_operator(op))
                return PackedValue(width, evaluate_bits(left, left.type).reduce(op));
            if (op == "$signed" || op == "$unsigned") {
                return evaluate_bits(left, left.type).resized(width, node.type.is_signed && context.is_signed);
            }
            const auto value = evaluate_bits(left, context);
            if (op == "+") return value;
            if (op == "-") return PackedValue(width, 0).add(value, true);
            return ~value;
        }
        const auto& right = node.children[1];
        if (count == 3) {
            const auto condition = evaluate_bits(left, left.type);
            return evaluate_bits(condition.any() ? right : node.children[2], context);
        }

        const auto precedence = constant_precedence(op);
        if (precedence <= 2) {
            const auto a = evaluate_bits(left, left.type).any();
            const auto b = evaluate_bits(right, right.type).any();
            return PackedValue(width, op == "&&" ? a && b : a || b);
        }
        if (precedence == 6 || precedence == 7) {
            const auto comparison = merge_types(left.type, right.type);
            const auto a = evaluate_bits(left, comparison);
            const auto b = evaluate_bits(right, comparison);
            return PackedValue(width, compare(op, a.compare(b, comparison.is_signed), 0));
        }
        const auto a = evaluate_bits(left, context);
        if (op == "**") {
            const auto exponent = evaluate_bits(right, right.type);
            const PackedValue one(width, 1);
            if (right.type.is_signed && exponent.bit(right.type.width - 1)) {
                if (!a.any()) fail_at(node.token, "zero raised to a negative exponent has an unknown value");
                if (a == one) return one;
                if (context.is_signed && a == PackedValue::all_ones(width)) return exponent.bit(0) ? a : one;
                return PackedValue(width, 0);
            }
            auto result = one;
            auto factor = a;
            for (std::size_t bit = 0; bit < exponent.width() && factor != one; ++bit) {
                if (exponent.bit(bit)) {
                    result = result.multiply(factor);
                    if (!result.any()) break;
                }
                if (!exponent.fits(bit + 1)) factor = factor.multiply(factor);
                else break;
            }
            return result;
        }
        if (precedence == 8) {
            const auto shift = evaluate_bits(right, right.type);
            if (op != ">>>" && right.type.is_signed && shift.bit(right.type.width - 1)) {
                fail_at(right.token, "negative constant shift distances are unsupported");
            }
            const auto count_value = shift.fits(64) ? shift.to_uint64() : width;
            const bool sign_fill = op == ">>>" && context.is_signed && a.bit(width - 1);
            return a.shifted(std::min(count_value, width), op.front() == '<', sign_fill);
        }
        const auto b = evaluate_bits(right, context);
        if (op == "+" || op == "-") return a.add(b, op == "-");
        if (op == "*") return a.multiply(b);
        if (op == "/" || op == "%") {
            if (!b.any()) fail_at(node.token, "division by zero in a constant expression");
            return a.quotient_or_remainder(b, op == "%", context.is_signed);
        }
        if (op == "&") return a & b;
        if (op == "|") return a | b;
        if (op == "^") return a ^ b;
        return ~(a ^ b);
    }

    std::int64_t evaluate_legacy(const Node& node) const {
        const auto& token = tokens_[node.token];
        if (token.packed_cast || (token.size_cast_prefix && node.children.size() == 1) ||
            token.text == "$signed" || token.text == "$unsigned" || token.text == ">>>" || token.text == "inside" ||
            token.text == "**" || (node.children.size() == 1 && frontend::is_reduction_operator(token.text))) {
            return evaluate_as(node, node.type);
        }
        if (token.text == "{") {
            const auto bits = evaluate_bits(node, node.type);
            if (!bits.fits(63)) fail_at(node.token, "constant exceeds the signed 64-bit implementation range");
            return static_cast<std::int64_t>(bits.to_uint64());
        }
        if (node.children.empty()) {
            const auto raw = node.bits.resized(node.type.width);
            const auto value = host_value(raw, node.type.is_signed, node.token);
            if (token.kind != frontend::TokenKind::Identifier && !node.type.is_signed && value < 0) {
                fail_at(node.token, "constant exceeds the signed 64-bit implementation range");
            }
            return value;
        }

        const auto left = evaluate_legacy(node.children[0]);
        if (node.children.size() == 1) {
            if (token.text == "+") return left;
            if (token.text == "~") return ~left;
            if (token.text == "!") return left == 0;
            if (left == std::numeric_limits<std::int64_t>::min()) {
                fail_at(node.token, "signed overflow in constant unary minus");
            }
            return -left;
        }
        const auto right = evaluate_legacy(node.children[1]);
        if (node.children.size() == 3) {
            const auto when_false = evaluate_legacy(node.children[2]);
            return left != 0 ? right : when_false;
        }
        return apply_legacy_binary(token.text, left, right);
    }

    std::int64_t apply_legacy_binary(const std::string& op,
                              std::int64_t lhs,
                              std::int64_t rhs) const {
        if (op == "+") {
            if ((rhs > 0 && lhs > std::numeric_limits<std::int64_t>::max() - rhs) ||
                (rhs < 0 && lhs < std::numeric_limits<std::int64_t>::min() - rhs)) {
                fail("signed overflow in constant addition");
            }
            return lhs + rhs;
        }
        if (op == "-") {
            if ((rhs < 0 && lhs > std::numeric_limits<std::int64_t>::max() + rhs) ||
                (rhs > 0 && lhs < std::numeric_limits<std::int64_t>::min() + rhs)) {
                fail("signed overflow in constant subtraction");
            }
            return lhs - rhs;
        }
        if (op == "*") {
            constexpr auto min = std::numeric_limits<std::int64_t>::min();
            constexpr auto max = std::numeric_limits<std::int64_t>::max();
            if ((lhs > 0 && (rhs > max / lhs || rhs < min / lhs)) ||
                (lhs < 0 && ((rhs > 0 && lhs < min / rhs) || (rhs < 0 && lhs < max / rhs)))) {
                fail("signed overflow in constant multiplication");
            }
            return lhs * rhs;
        }
        if (op == "&") return lhs & rhs;
        if (op == "|") return lhs | rhs;
        if (op == "^") return lhs ^ rhs;
        if (op == "~^" || op == "^~") return ~(lhs ^ rhs);
        if (op == "&&") return lhs != 0 && rhs != 0;
        if (op == "||") return lhs != 0 || rhs != 0;
        if (op == "==") return lhs == rhs;
        if (op == "!=") return lhs != rhs;
        if (op == "<") return lhs < rhs;
        if (op == "<=") return lhs <= rhs;
        if (op == ">") return lhs > rhs;
        if (op == ">=") return lhs >= rhs;
        if (op == "<<" || op == ">>") {
            if (rhs < 0) fail("negative constant shift distances are unsupported");
            if (rhs >= 64) return 0;
            const auto shift = static_cast<unsigned>(rhs);
            if (op == ">>") {
                return interpret_bits(
                    static_cast<std::uint64_t>(lhs) >> shift);
            }
            return static_cast<std::int64_t>(
                static_cast<std::uint64_t>(lhs) << shift);
        }
        fail("unsupported constant operator '" + op + "'");
    }

    const std::vector<frontend::Token>& tokens_;
    std::size_t index_;
    std::size_t end_;
    const Environment& environment_;
    const ConstantTypes* bound_types_;
    std::uint64_t destination_width_;
    bool types_complete_ = true;
    bool saw_typed_operand_ = false;
};

std::int64_t evaluate_span(const std::vector<frontend::Token>& tokens,
                           const frontend::ExpressionSpan& span,
                           const Environment& environment,
                           const ConstantTypes* types = nullptr,
                           std::uint64_t destination_width = 0) {
    return ConstantExpression(tokens, span, environment, types, destination_width).evaluate();
}

using FunctionResultLookup = std::function<std::optional<TypedSignal>(const std::string&)>;

void bind_generate_enum(std::optional<std::string>& enum_type, const ConstantTypes& types);

class ExpressionWidth {
public:
    ExpressionWidth(const std::vector<frontend::Token>& tokens,
                    frontend::ExpressionSpan span,
                    const Environment& environment,
                    const std::map<std::string, std::uint64_t>& symbols,
                    const ConstantTypes& constant_types, const std::map<std::string, const TypedMemory*>& memories,
                    const std::map<std::string, const TypedSignal*>& shapes, std::uint64_t context_width,
                    const FunctionResultLookup& function_result)
        : tokens_(tokens), index_(span.first_token), end_(span.after_last_token),
          environment_(environment), symbols_(symbols), constant_types_(constant_types),
          memories_(memories), shapes_(shapes), context_width_(context_width), function_result_(function_result) {}

    std::uint64_t evaluate(std::optional<std::string>* enum_type = nullptr) {
        if (index_ >= end_) fail("empty port-connection expression");
        const auto width = parse_expression(0, false, enum_type);
        if (index_ != end_) {
            fail("unexpected token in port-connection expression: '" +
                 tokens_[index_].text + "'");
        }
        return width;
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
        const auto index = std::min(index_, tokens_.size() - 1);
        throw ElaborationError(tokens_[index].location, message);
    }

    std::uint64_t parse_expression(int minimum_precedence = 0, bool concat_member = false,
                                   std::optional<std::string>* enum_type = nullptr) {
        auto lhs = parse_unary(concat_member, enum_type);
        for (;;) {
            const auto op = index_ < end_ ? current().text : std::string{};
            const auto op_precedence = (op == "**" || op == "===" || op == "!==" || op == "==?" || op == "!=?")
                ? -1 : frontend::binary_operator_precedence(op);
            if (op_precedence < minimum_precedence) break;
            advance();
            if (enum_type) enum_type->reset();
            if (op == "inside") {
                frontend::parse_membership_entries(
                    [&](const char* text) { return accept(text); },
                    [&](const char* text) {
                        if (!accept(text)) fail(std::string("expected '") + text + "' in inside set");
                    },
                    [&] { return parse_expression(); },
                    [&](const char* message) { fail(message); });
                lhs = 1;
                continue;
            }
            const auto rhs = parse_expression(op_precedence + 1);
            if (op == "&&" || op == "||" || op == "==" || op == "!=" ||
                op == "<" || op == "<=" || op == ">" || op == ">=") {
                lhs = 1;
            } else if (!frontend::is_shift_operator(op)) {
                lhs = std::max(lhs, rhs);
            }
        }
        if (minimum_precedence == 0 && accept("?")) {
            std::optional<std::string> true_type, false_type;
            const auto when_true = parse_expression(0, false, enum_type ? &true_type : nullptr);
            if (!accept(":")) fail("expected ':' in conditional expression");
            const auto when_false = parse_expression(0, false, enum_type ? &false_type : nullptr);
            if (enum_type) *enum_type = true_type == false_type ? std::move(true_type) : std::nullopt;
            lhs = std::max(when_true, when_false);
        }
        return lhs;
    }

    std::uint64_t parse_unary(bool concat_member = false, std::optional<std::string>* enum_type = nullptr) {
        if (enum_type) enum_type->reset();
        if (index_ < end_ && (tokens_[index_].text == "!" || frontend::is_reduction_operator(tokens_[index_].text))) {
            ++index_;
            (void)parse_unary();
            return 1;
        }
        if (accept("+") || accept("-") || accept("~")) {
            return parse_unary();
        }
        return parse_primary(concat_member, enum_type);
    }

    std::uint64_t number_width(const frontend::Token& token) const {
        if (token.text == "'0" || token.text == "'1") {
            return self_determined_depth_ == 0 ? context_width_ : 1;
        }
        const auto quote = token.text.find('\'');
        if (quote == std::string::npos) {
            const auto decimal = frontend::decode_unsized_decimal(token.text);
            if (!decimal) {
                throw ElaborationError(token.location,
                    "unsized decimal literal exceeds the supported signed 64-bit range");
            }
            return decimal->width;
        }
        if (quote == 0) {
            if (const auto width = lowering::unsized_based_unknown_width(token.text)) {
                if (width > lowering::PackedValue::max_width) {
                    fail("literal width exceeds the packed implementation limit");
                }
                return width;
            }
            try {
                return lowering::decode_unsized_based_literal(token.text).bits.width();
            } catch (const std::invalid_argument& error) {
                throw ElaborationError(token.location, error.what());
            }
        }
        auto digits = token.text.substr(0, quote);
        digits.erase(std::remove(digits.begin(), digits.end(), '_'), digits.end());
        std::uint64_t width = 0;
        const auto result = std::from_chars(digits.data(),
            digits.data() + digits.size(), width);
        if (result.ec != std::errc{} ||
            result.ptr != digits.data() + digits.size() || width == 0) {
            fail("cannot determine sized literal width in port connection");
        }
        return width;
    }

    std::uint64_t parse_memory_element_width(const TypedSignal& element) {
        if (!accept("[")) fail("memory actual must select one element");
        (void)parse_expression();
        if (!accept("]")) fail("expected ']' after memory index");
        if (!accept("[")) return element.width;

        const auto location = tokens_[index_ - 1].location;
        if (!element.packed_left_index || !element.packed_right_index) {
            throw ElaborationError(location, "packed select requires a declared packed vector element");
        }
        const auto constant = [&](frontend::ExpressionSpan span) {
            return ConstantExpression(tokens_, span, environment_, &constant_types_).evaluate();
        };
        const auto base_token = index_;
        (void)parse_expression();
        const frontend::ExpressionSpan base{base_token, index_};
        const auto bound = [&] {
            const auto start = index_;
            (void)parse_expression();
            return constant({start, index_});
        };
        std::optional<std::int64_t> last;
        std::optional<frontend::IndexedPartSelect> indexed;
        if (accept(":")) {
            last = bound();
        } else if (at("+:") || at("-:")) {
            const bool increasing = advance().text == "+:";
            indexed = frontend::IndexedPartSelect{increasing, bound()};
        }
        if (!accept("]")) fail("expected ']' after packed memory-element select");
        const frontend::PackedBounds bounds{*element.packed_left_index, *element.packed_right_index};
        if (indexed) {
            if (indexed->count <= 0 || static_cast<std::uint64_t>(indexed->count) > PackedValue::max_width) {
                throw ElaborationError(location,
                    "indexed part-select width must be 1.." + std::to_string(PackedValue::max_width));
            }
            return static_cast<std::uint64_t>(indexed->count);
        }
        if (!last) return 1;
        const auto first = constant(base);
        if ((bounds.first >= bounds.second && first < *last) || (bounds.first < bounds.second && first > *last)) {
            throw ElaborationError(location, "part-select direction must match the declared packed range");
        }
        const auto [low, high] = std::minmax(first, *last);
        const auto distance = static_cast<std::uint64_t>(high) - static_cast<std::uint64_t>(low);
        if (distance >= PackedValue::max_width)
            throw ElaborationError(location, "fixed part-select width exceeds the packed profile limit");
        return distance + 1;
    }

    std::uint64_t parse_integral_value_select_width(std::uint64_t width, std::optional<std::string>* enum_type) {
        if (!accept("[")) return width;
        if (enum_type) enum_type->reset();
        const auto first = index_;
        (void)parse_expression();
        const auto after_first = index_;
        if (accept(":")) {
            const auto left = ConstantExpression(tokens_, {first, after_first}, environment_, &constant_types_).evaluate();
            const auto start = index_;
            (void)parse_expression();
            const auto right = ConstantExpression(tokens_, {start, index_}, environment_, &constant_types_).evaluate();
            if (!accept("]")) fail("expected ']' after part-select");
            const auto distance = left >= right ? static_cast<std::uint64_t>(left) - static_cast<std::uint64_t>(right)
                : static_cast<std::uint64_t>(right) - static_cast<std::uint64_t>(left);
            if (distance >= PackedValue::max_width) fail("part-select width exceeds the packed profile limit");
            return distance + 1;
        }
        if (accept("+:") || accept("-:")) {
            const auto start = index_;
            (void)parse_expression();
            const auto requested = ConstantExpression(tokens_, {start, index_}, environment_, &constant_types_).evaluate();
            if (!accept("]")) fail("expected ']' after indexed part-select");
            if (requested <= 0 || static_cast<std::uint64_t>(requested) > PackedValue::max_width)
                fail("indexed part-select width is nonpositive or exceeds the packed profile limit");
            return static_cast<std::uint64_t>(requested);
        }
        if (!accept("]")) fail("expected ']' after bit-select");
        return 1;
    }

    std::uint64_t parse_primary(bool concat_member = false, std::optional<std::string>* enum_type = nullptr) {
        if (index_ >= end_) fail("expected operand in port-connection expression");
        const auto token = current();
        if (token.size_cast_prefix && index_ + token.size_cast_prefix < end_) {
            const auto apostrophe = index_ + token.size_cast_prefix;
            const auto width = ConstantExpression(tokens_, {index_, apostrophe}, environment_, &constant_types_).evaluate();
            if (width <= 0 || width > static_cast<std::int64_t>(PackedValue::max_width)) {
                fail("size cast width must be in 1.." + std::to_string(PackedValue::max_width));
            }
            index_ = apostrophe;
            if (!accept("'") || !accept("(")) fail("expected size cast operand");
            (void)parse_expression();
            if (!accept(")")) fail("expected ')' after size cast operand");
            return static_cast<std::uint64_t>(width);
        }
        if (const auto& cast = token.packed_cast) {
            const auto width = environment_.find(cast->width_constant);
            if (width == environment_.end() || width->second <= 0 ||
                width->second > static_cast<std::int64_t>(PackedValue::max_width)) {
                fail("cannot resolve the target width of a packed cast");
            }
            frontend::read_scoped_name(tokens_, index_, end_);
            if (!accept("'") || !accept("(")) fail("expected packed cast operand");
            (void)parse_expression();
            if (!accept(")")) fail("expected ')' after packed cast operand");
            if (enum_type) {
                *enum_type = cast->enum_type;
                bind_generate_enum(*enum_type, constant_types_);
            }
            return static_cast<std::uint64_t>(width->second);
        }
        if (token.kind == frontend::TokenKind::Number) {
            advance();
            return number_width(token);
        }
        if (token.text == "$signed" || token.text == "$unsigned" || token.text == "$isunknown") {
            advance();
            if (!accept("(")) fail("expected '(' after " + token.text);
            ++self_determined_depth_;
            const auto width = parse_expression();
            --self_determined_depth_;
            if (!accept(")")) fail("expected ')' after " + token.text + " operand");
            return token.text == "$isunknown" ? 1 : width;
        }
        if (token.text == "$clog2") {
            const auto start = index_++;
            if (!accept("(")) fail("expected '(' after $clog2");
            (void)parse_expression();
            if (!accept(")")) fail("expected ')' after $clog2 argument");
            (void)ConstantExpression(tokens_, {start, index_}, environment_, &constant_types_).evaluate();
            return 32;
        }
        if (frontend::is_fixed_array_query(token.text)) {
            advance();
            if (!accept("(")) fail("expected '(' after " + token.text);
            const auto name = frontend::read_scoped_name(tokens_, index_, end_);
            std::int64_t dimension = 1;
            if (accept(",")) {
                const auto first = index_;
                (void)parse_expression();
                dimension = ConstantExpression(tokens_, {first, index_}, environment_, &constant_types_).evaluate();
            }
            if (!accept(")")) fail("expected ')' after " + token.text + " arguments");
            if (const auto signal = shapes_.find(name); signal != shapes_.end()) {
                const auto& shape = *signal->second;
                std::optional<frontend::PackedBounds> bounds;
                if (shape.packed_left_index && shape.packed_right_index)
                    bounds.emplace(*shape.packed_left_index, *shape.packed_right_index);
                if (frontend::fixed_array_query(token.text, shape.packed_dimensions, bounds, dimension)) return 32;
            } else if (const auto constant = constant_types_.find(name); constant != constant_types_.end()) {
                if (frontend::fixed_array_query(token.text, constant->second.dimensions,
                        constant->second.packed_bounds, dimension)) return 32;
            }
            throw ElaborationError(token.location, token.text +
                " requires a valid constant dimension of a named fixed array or vector");
        }
        if (token.kind == frontend::TokenKind::Identifier) {
            const auto name = frontend::read_scoped_name(tokens_, index_, end_);
            if (accept("(")) {
                const auto result = function_result_(name);
                if (!result) fail("port connection references an unresolved function '" + name + "'");
                if (!at(")")) {
                    do { (void)parse_expression(); } while (accept(","));
                }
                if (!accept(")")) fail("expected ')' after function arguments");
                if (enum_type) *enum_type = result->enum_type;
                return parse_integral_value_select_width(result->width, enum_type);
            }
            const auto memory = memories_.find(name);
            if (memory != memories_.end()) {
                return parse_memory_element_width(memory->second->element);
            }
            const auto found = symbols_.find(name);
            if (found == symbols_.end()) {
                fail("port connection references unresolved signal or constant '" + name + "'");
            }
            auto width = found->second;
            const auto shape = shapes_.find(name);
            const auto constant = constant_types_.find(name);
            if (enum_type) {
                if (shape != shapes_.end()) *enum_type = shape->second->enum_type;
                else if (constant != constant_types_.end()) *enum_type = constant->second.enum_type;
            }
            const bool unpacked_array = shape != shapes_.end() ? shape->second->unpacked_array :
                constant != constant_types_.end() && constant->second.unpacked_array;
            if (unpacked_array && !at("[")) fail("constant array access requires an element index");
            const PackedMembers* members = shape != shapes_.end() ? &shape->second->packed_members :
                constant != constant_types_.end() ? constant->second.members.get() : nullptr;
            const std::vector<frontend::PackedDimension>* dimensions = shape != shapes_.end() ?
                &shape->second->packed_dimensions : constant != constant_types_.end() ?
                &constant->second.dimensions : nullptr;
            std::string field;
            std::size_t shape_index = 0;
            bool partial_element = false;
            while (at(".") || at("[")) {
                const bool declared_dimensions = dimensions && !dimensions->empty();
                if (accept(".")) {
                    if (partial_element || (declared_dimensions && shape_index != dimensions->size()))
                        fail("packed array field access requires a complete element selection");
                    if (!members || index_ == end_ || current().kind != frontend::TokenKind::Identifier)
                        fail("port connection requires a declared packed struct field");
                    if (!field.empty()) field += ".";
                    field += advance().text;
                    const auto member = members->find(field);
                    if (member == members->end()) fail("unknown packed struct field '" + field + "'");
                    width = member->second.width;
                    if (enum_type) *enum_type = member->second.enum_type;
                    dimensions = &member->second.dimensions;
                    shape_index = 0;
                    continue;
                }
                accept("[");
                const bool unpacked_element = unpacked_array && declared_dimensions && shape_index == 0 && field.empty();
                // Selecting an entire unpacked element keeps its type. Packed bit and range selects do not.
                if (enum_type && !unpacked_element) enum_type->reset();
                if (declared_dimensions && shape_index == dimensions->size())
                    fail("too many indices for the declared packed dimensions");
                const auto stride = declared_dimensions
                    ? width / frontend::packed_extent(dimensions->at(shape_index++).bounds) : 1;
                const auto first = index_;
                (void)parse_expression();
                const frontend::ExpressionSpan left{first, index_};
                if (accept(":")) {
                    if (unpacked_array && shape_index == 1 && field.empty())
                        fail("constant array access requires a single element index");
                    const auto right_first = index_;
                    (void)parse_expression();
                    const frontend::ExpressionSpan right{right_first, index_};
                    if (!accept("]")) fail("expected ']' after part-select");
                    const auto left_value = ConstantExpression(tokens_, left, environment_, &constant_types_).evaluate();
                    const auto right_value = ConstantExpression(tokens_, right, environment_, &constant_types_).evaluate();
                    const auto ul = static_cast<std::uint64_t>(left_value);
                    const auto ur = static_cast<std::uint64_t>(right_value);
                    const auto distance = left_value >= right_value ? ul - ur : ur - ul;
                    if (distance == std::numeric_limits<std::uint64_t>::max()) {
                        fail("part-select width overflows the implementation limit");
                    }
                    partial_element = true;
                    if (declared_dimensions && at("[")) fail("a packed dimension range must be the final selection");
                    if (distance >= PackedValue::max_width / stride)
                        fail("part-select width exceeds the packed profile limit");
                    width = (distance + 1) * stride;
                } else if (accept("+:") || accept("-:")) {
                    if (unpacked_array && shape_index == 1 && field.empty())
                        fail("constant array access requires a single element index");
                    const auto first_width_token = index_;
                    (void)parse_expression();
                    const frontend::ExpressionSpan width_span{first_width_token, index_};
                    if (!accept("]")) fail("expected ']' after indexed part-select");
                    const auto selected = ConstantExpression(tokens_, width_span, environment_, &constant_types_).evaluate();
                    partial_element = true;
                    if (declared_dimensions && at("[")) fail("a packed dimension range must be the final selection");
                    if (selected <= 0 || static_cast<std::uint64_t>(selected) > PackedValue::max_width / stride) {
                        fail("indexed part-select width exceeds the packed profile limit or is nonpositive");
                    }
                    width = static_cast<std::uint64_t>(selected) * stride;
                } else {
                    if (!accept("]")) fail("expected ']' after bit-select");
                    if (!declared_dimensions) partial_element = true;
                    width = stride;
                }
            }
            return width;
        }
        if (accept("(")) {
            const auto width = parse_expression(0, false, enum_type);
            if (!accept(")")) fail("expected ')' in port-connection expression");
            return width;
        }
        if (accept("{")) {
            ++self_determined_depth_;
            const auto first = index_;
            auto element_width = parse_expression(0, true);
            if (at("{")) {
                const auto count = ConstantExpression(tokens_, {first, index_}, environment_, &constant_types_).evaluate();
                const auto body_width = parse_primary();
                if (count < 0 || body_width == 0 ||
                    static_cast<std::uint64_t>(count) > PackedValue::max_width / body_width) {
                    fail("replication requires a positive count and a result within the packed profile limit");
                }
                if (!accept("}")) fail("expected '}' after replication");
                if (count == 0 && (!concat_member || (!at(",") && !at("}")))) {
                    fail("replication requires a positive count outside a concatenation operand");
                }
                --self_determined_depth_;
                return parse_integral_value_select_width(static_cast<std::uint64_t>(count) * body_width, enum_type);
            }
            std::uint64_t total = 0;
            for (;;) {
                if (total > std::numeric_limits<std::uint64_t>::max() - element_width) {
                    fail("concatenation width overflows the implementation limit");
                }
                total += element_width;
                if (!accept(",")) break;
                element_width = parse_expression(0, true);
            }
            if (!accept("}")) fail("expected '}' after concatenation");
            if (total == 0) fail("concatenation requires at least one nonempty operand");
            --self_determined_depth_;
            return parse_integral_value_select_width(total, enum_type);
        }
        fail("unsupported port-connection expression operand '" + token.text + "'");
    }

    const std::vector<frontend::Token>& tokens_;
    std::size_t index_;
    std::size_t end_;
    const Environment& environment_;
    const std::map<std::string, std::uint64_t>& symbols_;
    const ConstantTypes& constant_types_;
    const std::map<std::string, const TypedMemory*>& memories_;
    const std::map<std::string, const TypedSignal*>& shapes_;
    std::uint64_t context_width_;
    const FunctionResultLookup& function_result_;
    std::size_t self_determined_depth_ = 0;
};

std::string expression_text(const std::vector<frontend::Token>& tokens,
                            const frontend::ExpressionSpan& span) {
    std::string result;
    const auto end = std::min(span.after_last_token, tokens.size());
    for (auto index = span.first_token; index < end; ++index) {
        if (!result.empty()) result.push_back(' ');
        result += tokens[index].text;
    }
    return result;
}

std::string resolved_expression_text(
    const std::vector<frontend::Token>& tokens,
    const frontend::ExpressionSpan& span,
    const Environment& environment,
    const ConstantTypes& types) {
    std::string result;
    const auto end = std::min(span.after_last_token, tokens.size());
    for (auto index = span.first_token; index < end; ++index) {
        if (!result.empty()) result.push_back(' ');
        const auto& token = tokens[index];
        const auto constant = token.kind == frontend::TokenKind::Identifier
            ? environment.find(token.text) : environment.end();
        if (constant == environment.end()) {
            result += token.text;
        } else {
            const auto type = types.find(token.text);
            if (type != types.end() && type->second.array_elements) {
                result += token.text;
            } else if (type != types.end() && !type->second.four_state_literal.empty()) {
                result += type->second.four_state_literal;
            } else if (type != types.end() && type->second.wide_value) {
                result += packed_literal_text(*type->second.wide_value, type->second.is_signed);
            } else {
                result += integral_value_text(constant->second, type == types.end() || type->second.is_signed);
            }
        }
    }
    return result;
}

std::uint64_t packed_width(const std::optional<std::pair<std::int64_t, std::int64_t>>& bounds,
                           const frontend::SourceLocation& location) {
    if (!bounds) return 1;
    const auto [left, right] = *bounds;
    const auto unsigned_left = static_cast<std::uint64_t>(left);
    const auto unsigned_right = static_cast<std::uint64_t>(right);
    const auto distance = left >= right ? unsigned_left - unsigned_right
                                        : unsigned_right - unsigned_left;
    if (distance >= lowering::PackedValue::max_width) {
        const auto width_text = distance == std::numeric_limits<std::uint64_t>::max()
            ? std::string("greater than ") + std::to_string(distance)
            : std::to_string(distance + 1);
        throw ElaborationError(location, "packed range width " + width_text + " exceeds the " +
            std::to_string(lowering::PackedValue::max_width) + "-bit packed profile limit");
    }
    return distance + 1;
}

std::optional<std::pair<std::int64_t, std::int64_t>> packed_bounds(
    const std::optional<frontend::PackedRangeSyntax>& range,
    const std::vector<frontend::Token>& tokens,
    const Environment& environment,
    const ConstantTypes& types) {
    if (!range) return std::nullopt;
    const auto left = evaluate_span(tokens, range->left, environment, &types);
    const auto right = evaluate_span(tokens, range->right, environment, &types);
    return std::make_pair(left, right);
}

template <typename Signal>
std::optional<frontend::PackedBounds> signal_bounds(const Signal& declaration,
    const std::vector<frontend::Token>& tokens, const Environment& environment,
    const ConstantTypes& types) {
    if (declaration.type == frontend::ScalarType::Integer) {
        return frontend::PackedBounds{31, 0};
    }
    return packed_bounds(declaration.packed_range, tokens, environment, types);
}

struct PackedLayout {
    std::optional<frontend::PackedBounds> bounds;
    PackedMembers members;
    std::uint64_t width;
    std::vector<frontend::PackedDimension> dimensions{};
};

PackedLayout packed_layout_with_bounds(const std::vector<frontend::PackedFieldSyntax>& fields,
    std::optional<frontend::PackedBounds> ordinary_bounds, bool signed_element,
    const std::vector<frontend::PackedRangeSyntax>& additional_ranges, const frontend::SourceLocation& location,
    const std::function<std::int64_t(frontend::ExpressionSpan)>& evaluate) {
    if (fields.empty() && additional_ranges.empty() && !signed_element)
        return {ordinary_bounds, {}, packed_width(ordinary_bounds, location)};

    PackedLayout layout{std::nullopt, {}, 0};
    std::uint64_t offset = 0;
    const bool overlay = !fields.empty() && fields.front().union_member;
    // The first declared member is the most significant.
    for (auto field = fields.rbegin(); field != fields.rend(); ++field) {
        std::optional<frontend::PackedBounds> bounds;
        if (field->type == frontend::ScalarType::Integer) bounds.emplace(31, 0);
        else if (field->packed_range) bounds.emplace(evaluate(field->packed_range->left), evaluate(field->packed_range->right));
        const auto child = packed_layout_with_bounds(field->fields, bounds,
            field->packed_range && field->packed_range->signed_element,
            field->additional_packed_ranges, field->location, evaluate);
        const auto width = child.width;
        if (overlay && layout.width && layout.width != width) {
            throw ElaborationError(field->location, "packed union members must have the same width");
        }
        if (width > lowering::PackedValue::max_width - offset) {
            throw ElaborationError(field->location, "packed struct width exceeds the packed profile limit");
        }
        layout.members.emplace(field->name, PackedMember{
            offset, width, field->is_signed, child.bounds, child.dimensions, field->enum_type, overlay});
        for (const auto& [path, member] : child.members) {
            layout.members.emplace(field->name + "." + path,
                PackedMember{offset + member.offset, member.width, member.is_signed,
                             member.bounds, member.dimensions, member.enum_type, member.union_member});
        }
        if (overlay) layout.width = width;
        else offset += width;
    }
    if (!overlay) layout.width = offset ? offset : 1;
    if (!ordinary_bounds) {
        layout.bounds.emplace(static_cast<std::int64_t>(layout.width - 1), 0);
        return layout;
    }
    const auto append_dimension = [&](frontend::PackedBounds bounds, bool sign) {
        const auto width = packed_width(bounds, location);
        if (width > PackedValue::max_width / layout.width)
            throw ElaborationError(location, "packed dimensions exceed the packed profile width limit");
        layout.width *= width;
        layout.dimensions.push_back({bounds, sign});
    };
    append_dimension(*ordinary_bounds, signed_element);
    for (const auto& range : additional_ranges)
        append_dimension({evaluate(range.left), evaluate(range.right)}, range.signed_element);
    return layout;
}

PackedLayout packed_layout(const std::vector<frontend::PackedFieldSyntax>& fields,
    std::optional<frontend::PackedBounds> bounds, bool signed_element,
    const std::vector<frontend::PackedRangeSyntax>& additional_ranges, const frontend::SourceLocation& location,
    const std::vector<frontend::Token>& tokens, const Environment& environment, const ConstantTypes& types) {
    return packed_layout_with_bounds(fields, bounds, signed_element, additional_ranges, location,
        [&](frontend::ExpressionSpan span) { return evaluate_span(tokens, span, environment, &types); });
}

// Keep the representation of existing unpacked tables stable in serialized models.
constexpr std::uint64_t kInlineUnpackedBits = 4096;
constexpr std::uint64_t kFourStateUnpackedShapeBits = 1'048'576;

template <typename Evaluate>
std::pair<frontend::PackedBounds, std::uint64_t> unpacked_extent(
    const frontend::PackedRangeSyntax& range, const frontend::SourceLocation& location,
    const Evaluate& evaluate) {
    auto right = evaluate(range.right);
    std::int64_t left = 0;
    if (range.left.first_token != range.left.after_last_token) {
        left = evaluate(range.left);
    } else {
        if (right <= 0) throw ElaborationError(location, "unpacked array size must be positive");
        --right;
    }
    const frontend::PackedBounds bounds{left, right};
    const auto first = static_cast<std::uint64_t>(std::min(left, right));
    const auto last = static_cast<std::uint64_t>(std::max(left, right));
    const auto distance = last - first;
    if (distance == std::numeric_limits<std::uint64_t>::max())
        throw ElaborationError(location, "unpacked array depth cannot be represented");
    const auto count = distance + 1;
    return {bounds, count};
}

template <typename Evaluate>
void add_unpacked_dimension(std::uint64_t& width, std::optional<frontend::PackedBounds>& packed_bounds,
    std::vector<frontend::PackedDimension>& dimensions, bool has_members, bool element_signed,
    const frontend::PackedRangeSyntax& range, const frontend::SourceLocation& location,
    const Evaluate& evaluate,
    bool large_constant = false, std::uint64_t variable_array_bits = kInlineUnpackedBits) {
    const auto [bounds, count] = unpacked_extent(range, location, evaluate);
    constexpr std::uint64_t table_bit_limit = 1'048'576;
    constexpr std::uint64_t table_element_limit = 1024;
    if (width == 0)
        throw ElaborationError(location, "unpacked array requires a fixed-width element type");
    const auto size_text = [&] {
        auto text = std::to_string(count) + " x " + std::to_string(width);
        if (count <= std::numeric_limits<std::uint64_t>::max() / width)
            text += " = " + std::to_string(count * width) + " bits";
        return text;
    };
    if (large_constant && count > kInlineUnpackedBits / width) {
        if (count > table_element_limit)
            throw ElaborationError(location, "unpacked constant array " + size_text() + " exceeds 1024 elements");
        if (count > table_bit_limit / width)
            throw ElaborationError(location, "unpacked constant array " + size_text() + " exceeds 1048576 bits");
    } else if (count > variable_array_bits / width) {
        throw ElaborationError(location, "unpacked array " + size_text() + " exceeds the " +
            std::to_string(variable_array_bits) + "-bit elaboration limit");
    }
    if (dimensions.empty() && packed_bounds && !has_members) dimensions.push_back({*packed_bounds, false});
    dimensions.insert(dimensions.begin(), {bounds, element_signed});
    width *= count;
    packed_bounds.reset();
}

void add_unpacked_dimension(std::uint64_t& width, std::optional<frontend::PackedBounds>& packed_bounds,
    std::vector<frontend::PackedDimension>& dimensions, bool has_members, bool element_signed,
    const frontend::PackedRangeSyntax& range, const frontend::SourceLocation& location,
    const std::vector<frontend::Token>& tokens, const Environment& environment,
    const ConstantTypes& types, bool large_constant = false,
    std::uint64_t variable_array_bits = kInlineUnpackedBits) {
    add_unpacked_dimension(width, packed_bounds, dimensions, has_members, element_signed,
        range, location, [&](frontend::ExpressionSpan span) {
            return evaluate_span(tokens, span, environment, &types);
        }, large_constant, variable_array_bits);
}

bool four_state_type(frontend::ScalarType type, const std::vector<frontend::PackedFieldSyntax>& fields) {
    if (fields.empty()) return type != frontend::ScalarType::Bit;
    return std::any_of(fields.begin(), fields.end(), [](const auto& field) {
        return four_state_type(field.type, field.fields);
    });
}

template <typename Declaration>
TypedSignal elaborate_packed_signal(const Declaration& signal, frontend::PortDirection direction,
    bool is_port, const std::vector<frontend::Token>& tokens, const Environment& environment,
    const ConstantTypes& types, std::uint64_t variable_array_bits) {
    auto layout = packed_layout(signal.packed_fields, signal_bounds(signal, tokens, environment, types),
        signal.packed_range && signal.packed_range->signed_element, signal.additional_packed_ranges,
        signal.location, tokens, environment, types);
    if (signal.unpacked_range) {
        // Each dimension wraps the previous layout, starting at the innermost element.
        bool element_signed = signal.is_signed;
        const auto wrap = [&](const frontend::PackedRangeSyntax& range) {
            add_unpacked_dimension(layout.width, layout.bounds, layout.dimensions, !layout.members.empty(),
                element_signed, range, signal.location, tokens, environment, types, false, variable_array_bits);
            element_signed = false;
        };
        const auto& inner = signal.additional_unpacked_ranges;
        for (auto it = inner.rbegin(); it != inner.rend(); ++it) wrap(*it);
        wrap(*signal.unpacked_range);
    }
    const auto type = signal.type == frontend::ScalarType::CheckerEvent ? frontend::ScalarType::Logic : signal.type;
    return TypedSignal{signal.name, layout.width, signal.is_signed && !signal.unpacked_range, signal.type,
        direction, is_port, signal.location,
        layout.bounds ? std::optional{layout.bounds->first} : std::nullopt,
        layout.bounds ? std::optional{layout.bounds->second} : std::nullopt,
        std::move(layout.members), signal.enum_type, std::move(layout.dimensions), signal.unpacked_range.has_value(),
        four_state_type(type, signal.packed_fields)};
}

bool same_packed_dimensions(const std::vector<frontend::PackedDimension>& a,
    const std::vector<frontend::PackedDimension>& b, std::size_t first = 0) {
    return a.size() == b.size() && std::equal(a.begin() + first, a.end(), b.begin() + first,
        [](const auto& left, const auto& right) {
            return left.bounds == right.bounds && left.signed_element == right.signed_element;
        });
}

} // namespace

static bool matching_packed_members(const PackedMembers& lhs_members, const PackedMembers& rhs_members) {
    return std::equal(lhs_members.begin(), lhs_members.end(), rhs_members.begin(), rhs_members.end(),
        [](const auto& left, const auto& right) {
            const auto& x = left.second;
            const auto& y = right.second;
            return left.first == right.first && x.offset == y.offset && x.width == y.width &&
                x.is_signed == y.is_signed && x.bounds == y.bounds && x.enum_type == y.enum_type &&
                same_packed_dimensions(x.dimensions, y.dimensions);
        });
}

bool matching_array_element_layout(std::uint64_t lhs_width, std::uint64_t rhs_width,
    const std::vector<frontend::PackedDimension>& lhs_dimensions,
    const std::vector<frontend::PackedDimension>& rhs_dimensions,
    const PackedMembers& lhs_members, const PackedMembers& rhs_members) {
    return !lhs_dimensions.empty() && !rhs_dimensions.empty() && lhs_width == rhs_width &&
        frontend::packed_extent(lhs_dimensions.front().bounds) == frontend::packed_extent(rhs_dimensions.front().bounds) &&
        lhs_dimensions.front().signed_element == rhs_dimensions.front().signed_element &&
        same_packed_dimensions(lhs_dimensions, rhs_dimensions, 1) &&
        matching_packed_members(lhs_members, rhs_members);
}

namespace {

const PackedMembers& constant_members(const ConstantType& value) {
    static const PackedMembers empty;
    return value.members ? *value.members : empty;
}

ConstantValue resolve_initializer(const std::vector<frontend::Token>& tokens,
                                  frontend::ExpressionSpan span,
                                  const Environment& environment,
                                  const ConstantTypes& types,
                                  ConstantType destination,
                                  const frontend::SourceLocation& location) {
    if (destination.unpacked_array) {
        auto end = span.first_token;
        const auto name = frontend::read_scoped_name(tokens, end, span.after_last_token);
        const auto existing = types.find(name);
        if (end != span.after_last_token || existing == types.end() || !existing->second.unpacked_array ||
            destination.enum_type != existing->second.enum_type ||
            !matching_array_element_layout(destination.width, existing->second.width, destination.dimensions,
                existing->second.dimensions, constant_members(destination), constant_members(existing->second))) {
            throw ElaborationError(location, "constant array initializer requires a shape-compatible array or an assignment pattern");
        }
        if (existing->second.array_elements) {
            destination.array_elements = existing->second.array_elements;
            return {0, std::move(destination)};
        }
#ifdef Q3A_ENABLE_DEVELOPMENT_FOUR_STATE
        if (!existing->second.four_state_literal.empty()) {
            return make_four_state_constant(four_state::decode_literal(
                {"constant", existing->second.four_state_literal, existing->second.width,
                 existing->second.is_signed, location, {}}), std::move(destination));
        }
#endif
        return make_constant(constant_bits(environment.at(name), existing->second), std::move(destination));
    }
    ConstantExpression initializer(tokens, span, environment, &types, destination.width);
    return destination.width == 0 ? initializer.infer() : initializer.initialize(destination);
}

template <typename Declaration>
TypedSignal elaborate_module_signal(const Declaration& declaration, frontend::PortDirection direction, bool is_port,
    const std::vector<frontend::Token>& tokens, const Environment& environment, const ConstantTypes& types, std::uint64_t variable_array_bits) {
    auto signal = elaborate_packed_signal(declaration, direction, is_port, tokens, environment, types, variable_array_bits);
    if (declaration.initializer) {
        ConstantType destination{signal.width, signal.is_signed};
        destination.enum_type = signal.enum_type;
        const auto value = resolve_initializer(tokens, *declaration.initializer, environment, types,
            std::move(destination), signal.location);
        signal.initial_value = constant_bits(value.value, value.type);
    }
    return signal;
}

ConstantType declared_constant_type(const frontend::ParameterSyntax& declaration,
                                    const std::vector<frontend::Token>& tokens,
                                    const Environment& environment, const ConstantTypes& types) {
    ConstantType result{0, declaration.is_signed};
    if (declaration.type != frontend::ScalarType::Untyped)
        result.four_state = four_state_type(declaration.type, declaration.packed_fields);
    result.enum_type = declaration.enum_type;
    if (declaration.type == frontend::ScalarType::Integer) {
        result.width = 32;
        result.packed_bounds.emplace(31, 0);
    } else if (declaration.type != frontend::ScalarType::Untyped) {
        const auto bounds = packed_bounds(declaration.packed_range, tokens, environment, types);
        auto layout = packed_layout(declaration.packed_fields, bounds,
            declaration.packed_range && declaration.packed_range->signed_element,
            declaration.additional_packed_ranges, declaration.location, tokens, environment, types);
        result.width = layout.width;
        result.packed_bounds = layout.bounds;
        result.dimensions = std::move(layout.dimensions);
        if (!layout.members.empty()) result.members = std::make_shared<const PackedMembers>(std::move(layout.members));
    }
    if (declaration.unpacked_range) {
        add_unpacked_dimension(result.width, result.packed_bounds, result.dimensions, bool(result.members),
            result.is_signed, *declaration.unpacked_range, declaration.location, tokens, environment, types,
            declaration.allow_large_constant_array);
        result.is_signed = false;
        result.unpacked_array = true;
    }
    return result;
}

ConstantType field_constant_type(const PackedMembers& members, const std::string& name) {
    const auto& field = members.at(name);
    PackedMembers descendants;
    const auto prefix = name + ".";
    for (auto member = members.lower_bound(prefix);
         member != members.end() && member->first.compare(0, prefix.size(), prefix) == 0; ++member) {
        auto relative = member->second;
        relative.offset -= field.offset;
        descendants.emplace(member->first.substr(prefix.size()), std::move(relative));
    }
    ConstantType type{field.width, field.is_signed, field.bounds, std::nullopt, {},
                      field.enum_type, field.dimensions};
    if (!descendants.empty()) type.members = std::make_shared<const PackedMembers>(std::move(descendants));
    return type;
}

ConstantValue resolve_assignment_pattern(
    const std::vector<frontend::AssignmentPatternEntry>& entries, std::size_t start,
    const std::vector<frontend::Token>& tokens, const Environment& environment,
    const ConstantTypes& types, ConstantType destination, const frontend::SourceLocation& location);

ConstantValue resolve_pattern_element(const frontend::AssignmentPatternEntry& entry, std::size_t start,
    const std::vector<frontend::Token>& tokens, const Environment& environment,
    const ConstantTypes& types, ConstantType destination) {
    ConstantValue value{};
    if (entry.value) {
        const frontend::ExpressionSpan span{start + entry.value->first_token, start + entry.value->after_last_token};
        const bool aggregate = destination.members || destination.dimensions.size() > 1 ||
            (!destination.dimensions.empty() && destination.enum_type);
        if (entry.key == "default" && aggregate) {
            const auto source = ConstantExpression(tokens, span, environment, &types).expression_type();
            if (source.unpacked_array || destination.width != source.width || destination.enum_type != source.enum_type ||
                !same_packed_dimensions(destination.dimensions, source.dimensions) ||
                !matching_packed_members(constant_members(destination), constant_members(source))) {
                return resolve_assignment_pattern({entry}, start, tokens, environment, types,
                                                  std::move(destination), entry.location);
            }
        }
        value = resolve_initializer(tokens, span, environment, types, std::move(destination), entry.location);
    } else {
        value = resolve_assignment_pattern(entry.nested, start, tokens, environment, types,
                                           std::move(destination), entry.location);
    }
    return value;
}

PackedValue binary_table_element(const frontend::AssignmentPatternEntry& entry, std::size_t start,
    const std::vector<frontend::Token>& tokens, const Environment& environment,
    const ConstantTypes& types, ConstantType destination) {
    const auto value = resolve_pattern_element(entry, start, tokens, environment, types, std::move(destination));
    if (!value.type.four_state_literal.empty()) {
        throw ElaborationError(entry.location, "large constant table entries require known values");
    }
    return constant_bits(value.value, value.type);
}

class PackedPattern {
public:
    explicit PackedPattern(std::size_t width) : data_(width, 0) {}

    void insert(std::size_t offset, const ConstantValue& value, const frontend::SourceLocation& location) {
#ifdef Q3A_ENABLE_DEVELOPMENT_FOUR_STATE
        if (!value.type.four_state_literal.empty()) {
            const auto word = four_state::decode_literal(
                {"constant", value.type.four_state_literal, value.type.width, value.type.is_signed, location, {}});
            if (!meta_) meta_.emplace(data_.width(), 0);
            insert_bits(*meta_, offset, word.meta());
            insert_bits(data_, offset, word.data());
            return;
        }
#else
        (void)location;
#endif
        insert_bits(data_, offset, constant_bits(value.value, value.type));
    }

    ConstantValue finish(ConstantType destination) && {
#ifdef Q3A_ENABLE_DEVELOPMENT_FOUR_STATE
        if (meta_) {
            const auto width = static_cast<unsigned>(data_.width());
            return make_four_state_constant(
                four_state::Word(width, std::move(*meta_), std::move(data_)), std::move(destination));
        }
#endif
        return make_constant(std::move(data_), std::move(destination));
    }

private:
    static void insert_bits(PackedValue& result, std::size_t offset, const PackedValue& bits) {
        for (std::size_t bit = 0; bit < bits.width(); ++bit) {
            if (bits.bit(bit)) result.set_bit(offset + bit);
        }
    }

    PackedValue data_;
#ifdef Q3A_ENABLE_DEVELOPMENT_FOUR_STATE
    std::optional<PackedValue> meta_;
#endif
};

ConstantValue resolve_assignment_pattern(
    const std::vector<frontend::AssignmentPatternEntry>& entries, std::size_t start,
    const std::vector<frontend::Token>& tokens, const Environment& environment,
    const ConstantTypes& types, ConstantType destination, const frontend::SourceLocation& location) {
    // A plain packed vector keeps one range instead of a dimension list.
    const bool vector = destination.dimensions.empty() && destination.packed_bounds &&
        !destination.members && !destination.enum_type;
    if (vector || !destination.dimensions.empty()) {
        const auto dimension = vector ? frontend::PackedDimension{*destination.packed_bounds, false} :
            destination.dimensions.front();
        const auto count = frontend::packed_extent(dimension.bounds);
        const auto ordered = bind_array_pattern(dimension.bounds, entries, location, [&](auto span) {
            return evaluate_span(tokens, {start + span.first_token, start + span.after_last_token},
                                 environment, &types);
        });
        auto element = destination;
        element.width /= count;
        element.is_signed = dimension.signed_element;
        if (!vector) element.dimensions.erase(element.dimensions.begin());
        element.unpacked_array = false;
        element.packed_bounds = element.dimensions.empty() ?
            std::nullopt : std::optional{element.dimensions.front().bounds};
        if (destination.unpacked_array && destination.width > kInlineUnpackedBits) {
            auto values = std::make_shared<std::vector<PackedValue>>();
            if (entries.size() == 1 && entries.front().key == "default") {
                values->assign(count, binary_table_element(entries.front(), start, tokens, environment, types, element));
            } else {
                values->reserve(count);
                for (const auto* entry : ordered)
                    values->push_back(binary_table_element(*entry, start, tokens, environment, types, element));
            }
            destination.array_elements = std::move(values);
            return {0, std::move(destination)};
        }
        PackedPattern packed(destination.width);
        for (std::size_t i = 0; i < count; ++i) {
            const auto& entry = *ordered[i];
            packed.insert((count - i - 1) * element.width,
                resolve_pattern_element(entry, start, tokens, environment, types, element), entry.location);
        }
        return std::move(packed).finish(std::move(destination));
    }
    if (!destination.members) throw ElaborationError(location, "nested assignment pattern requires a packed struct field");
    const auto& members = *destination.members;
    PackedPattern packed(destination.width);
    for (const auto& [field, entry] : bind_struct_pattern(members, entries, location)) {
        packed.insert(members.at(field).offset,
            resolve_pattern_element(*entry, start, tokens, environment, types, field_constant_type(members, field)),
            entry->location);
    }
    return std::move(packed).finish(std::move(destination));
}

std::optional<ElaboratedConnection::DefaultValue> resolve_port_default(
    const frontend::PortSyntax& port, const TypedSignal& formal,
    const std::vector<frontend::Token>& tokens, const Environment& environment, const ConstantTypes& types) {
    if (!port.default_value) return std::nullopt;
    // The packed constant evaluator represents only binary digits. Preserve
    // the expression for four-state lowering in the same child scope.
    if (frontend::port_default_has_unknown_digits(port, tokens)) return *port.default_value;
    ConstantType destination{formal.width, formal.is_signed};
    destination.enum_type = formal.enum_type;
    destination.dimensions = formal.packed_dimensions;
    destination.unpacked_array = formal.unpacked_array;
    if (formal.packed_left_index && formal.packed_right_index)
        destination.packed_bounds.emplace(*formal.packed_left_index, *formal.packed_right_index);
    if (!formal.packed_members.empty())
        destination.members = std::make_shared<const PackedMembers>(formal.packed_members);
    const auto value = port.default_pattern.empty() ?
        resolve_initializer(tokens, *port.default_value, environment, types, std::move(destination), port.location) :
        resolve_assignment_pattern(port.default_pattern, port.default_value->first_token, tokens, environment,
            types, std::move(destination), port.location);
    if (!value.type.four_state_literal.empty()) return *port.default_value;
    return constant_bits(value.value, value.type);
}

ConstantValue resolve_declaration_initializer(const frontend::ParameterSyntax& declaration,
    const std::vector<frontend::Token>& tokens, const Environment& environment,
    const ConstantTypes& types, ConstantType destination) {
    if (declaration.type_width_query) {
        ConstantType result{32, true};
        result.enum_type = destination.enum_type;
        auto width = destination.width;
        for (const auto& range : declaration.width_query_dimensions) {
            const auto count = unpacked_extent(range, declaration.location, [&](frontend::ExpressionSpan span) {
                return evaluate_span(tokens, span, environment, &types);
            }).second;
            if (width > std::numeric_limits<std::int32_t>::max() / count)
                throw ElaborationError(declaration.location, "$bits result exceeds signed 32-bit range");
            width *= count;
        }
        return make_constant(PackedValue(32, width), std::move(result));
    }
    if (!declaration.pattern.empty()) {
        const auto start = declaration.initializer->first_token;
        return resolve_assignment_pattern(declaration.pattern, start,
                                          tokens, environment, types, std::move(destination), declaration.location);
    }
    return resolve_initializer(tokens, *declaration.initializer, environment, types,
                               std::move(destination), declaration.location);
}

using EnumEncodings = std::map<std::string, std::set<std::string>>;

ConstantValue resolve_enum_member(const frontend::ParameterSyntax& declaration,
    const std::vector<frontend::Token>& tokens, const Environment& environment,
    const ConstantTypes& types, ConstantType destination, EnumEncodings& encodings,
    std::string_view scope = {}) {
    const auto& member = *declaration.enum_member;
    const auto width = destination.width;
    const auto fail = [&](const char* reason) {
        throw ElaborationError(declaration.location, "enumerator '" + declaration.name + "' " + reason);
    };
    if (width == 0 || width > PackedValue::max_width) fail("requires an integral base within the packed profile");
    PackedValue bits(width, 0);
    if (declaration.initializer) {
        const auto span = *declaration.initializer;
        const auto evaluated = ConstantExpression(tokens, span, environment, &types).infer();
        const auto& first = tokens[span.first_token];
        if (span.after_last_token == span.first_token + 1 && first.kind == frontend::TokenKind::Number) {
            const auto quote = first.text.find('\'');
            if (quote != std::string::npos && quote > 0 && evaluated.type.width != width) {
                fail("uses a sized literal with a width different from its enum base");
            }
        }
        const auto raw = constant_bits(evaluated.value, evaluated.type);
        bits = raw.resized(width, evaluated.type.is_signed);
        if (raw.width() > width && bits.resized(raw.width(), destination.is_signed) != raw) {
            fail("overflows its enum base type");
        }
    } else if (member.predecessor) {
        const auto previous = environment.find(*member.predecessor);
        const auto type = types.find(*member.predecessor);
        if (previous == environment.end() || type == types.end()) fail("cannot resolve its preceding enumerator");
        const auto prior = constant_bits(previous->second, type->second);
        const auto max = destination.is_signed ? PackedValue::all_ones(width).shifted(1, false) :
            PackedValue::all_ones(width);
        if (prior == max) fail("overflows its enum base type");
        bits = prior.add(PackedValue(width, 1));
    }
    const auto type_id = scope.empty() ? member.type_id : member.type_id + "/" + std::string(scope);
    if (!member.imported_alias && !encodings[type_id].insert(bits.hex()).second) {
        fail("duplicates another encoding in the same enum");
    }
    destination.enum_type = type_id;
    return make_constant(std::move(bits), destination);
}

std::string module_error_prefix(const frontend::ParsedModule& module) {
    return "module '" + module.name + "': ";
}

constexpr std::uint64_t kPrototypeGenerateIterationLimit = 1000000;

std::string child_path(const std::string& prefix, const std::string& name) {
    if (prefix.empty()) return name;
    if (name.empty()) return prefix;
    return prefix + "." + name;
}

std::string generated_block_name(const frontend::GenerateSyntax& node) {
    if (!node.label.empty()) return node.label;
    return "genblk@" + std::to_string(node.location.line);
}

struct ActiveInstance {
    const frontend::InstanceSyntax* syntax = nullptr;
    Environment environment;
    std::string path;
    std::map<std::string, std::int64_t> generate_variables;
    std::map<std::string, TypedConstant> scoped_constants;
    std::optional<BindOrigin> binding = std::nullopt;
};

struct ActiveBind {
    const frontend::BindSyntax* binding;
    BindOrigin origin;
    bool matched = false;
};

using ScopedConstants = std::map<std::string, TypedConstant>;

void bind_generate_enum(std::optional<std::string>& enum_type, const ConstantTypes& types) {
    if (!enum_type || enum_type->compare(0, frontend::generate_enum_prefix.size(), frontend::generate_enum_prefix) != 0) return;
    const auto binding = types.find(*enum_type);
    if (binding != types.end()) enum_type = binding->second.enum_type;
}

void bind_generate_members(PackedMembers& members, const ConstantTypes& types) {
    for (auto& [name, member] : members) {
        bind_generate_enum(member.enum_type, types);
    }
}

void resolve_generate_node(
    const frontend::GenerateSyntax& node,
    const std::vector<frontend::Token>& tokens,
    Environment& environment,
    ConstantTypes& types,
    const std::string& prefix,
    std::vector<GenerateResolution>& output,
    std::vector<ActiveInstance>& instances,
    ScopedConstants& scoped_constants,
    std::map<std::string, std::int64_t>& generate_variables, std::uint64_t variable_array_bits);

void resolve_generate_list(
    const std::vector<frontend::GenerateSyntax>& nodes,
    const std::vector<frontend::Token>& tokens,
    Environment& environment,
    ConstantTypes& types,
    const std::string& prefix,
    std::vector<GenerateResolution>& output,
    std::vector<ActiveInstance>& instances,
    ScopedConstants& scoped_constants,
    std::map<std::string, std::int64_t>& generate_variables, std::uint64_t variable_array_bits) {
    struct PriorBinding {
        std::string name;
        std::optional<std::int64_t> value;
        std::optional<ConstantType> type;
        std::optional<TypedConstant> scoped;
    };
    std::vector<PriorBinding> prior_bindings;
    std::set<std::string> declarations;
    std::set<std::string> local_enum_types;
    EnumEncodings enum_encodings;
    for (const auto& node : nodes) {
        if (node.function && !declarations.insert(node.function->result.name).second) {
            throw ElaborationError(node.function->result.location,
                "duplicate generate-local declaration '" + node.function->result.name + "'");
        }
        for (const auto& signal : node.declarations) {
            if (!declarations.insert(signal.name).second) {
                throw ElaborationError(signal.location, "duplicate generate-local declaration '" + signal.name + "'");
            }
        }
        for (const auto& declaration : node.constants) {
            const auto& name = declaration.name;
            if (prefix.empty()) {
                throw ElaborationError(declaration.location,
                    "generate-local constants require a named or implicit block");
            }
            if (!declarations.insert(name).second) {
                throw ElaborationError(declaration.location, "duplicate generate-local declaration '" + name + "'");
            }
            const auto previous_value = environment.find(name);
            const auto previous_type = types.find(name);
            const auto previous_scoped = scoped_constants.find(name);
            prior_bindings.push_back({name,
                previous_value == environment.end() ? std::nullopt : std::optional{previous_value->second},
                previous_type == types.end() ? std::nullopt : std::optional{previous_type->second},
                previous_scoped == scoped_constants.end() ? std::nullopt : std::optional{previous_scoped->second}});
            auto target = declared_constant_type(declaration, tokens, environment, types);
            bind_generate_enum(target.enum_type, types);
            if (target.members) {
                auto members = *target.members;
                bind_generate_members(members, types);
                target.members = std::make_shared<const PackedMembers>(std::move(members));
            }
            const auto resolved = declaration.enum_member
                ? resolve_enum_member(declaration, tokens, environment, types, target, enum_encodings, prefix)
                : resolve_declaration_initializer(declaration, tokens, environment, types, target);
            const bool first_enum_member = declaration.enum_member &&
                local_enum_types.insert(declaration.enum_member->type_id).second;
            const auto qualified = child_path(prefix, name);
            TypedConstant constant{qualified, resolved.value,
                declaration.type == frontend::ScalarType::Untyped
                    ? frontend::ScalarType::Logic : declaration.type,
                resolved.type.is_signed, resolved.type.width, declaration.location, resolved.type.packed_bounds,
                resolved.type.wide_value, resolved.type.members, resolved.type.dimensions, resolved.type.unpacked_array, resolved.type.enum_type, resolved.type.array_elements, resolved.type.four_state_literal};
            environment.insert_or_assign(name, resolved.value);
            types.insert_or_assign(name, resolved.type);
            scoped_constants.insert_or_assign(name, constant);
            if (first_enum_member) {
                // Retain the type binding even if an inner scope hides the enumerator's name.
                const auto& type_id = declaration.enum_member->type_id;
                types.emplace(type_id, resolved.type);
                scoped_constants.emplace(type_id, constant);
            }
            GenerateResolution entry{"constant", qualified, true, std::nullopt, 0,
                                     declaration.location, {}};
            entry.declared_constant = std::move(constant);
            output.push_back(std::move(entry));
        }
    }
    for (const auto& node : nodes) {
        resolve_generate_node(node, tokens, environment, types, prefix, output,
                              instances, scoped_constants, generate_variables, variable_array_bits);
    }
    for (const auto& key : local_enum_types) {
        types.erase(key);
        scoped_constants.erase(key);
    }
    for (const auto& saved : prior_bindings) {
        if (saved.value) environment.insert_or_assign(saved.name, *saved.value);
        else environment.erase(saved.name);
        if (saved.type) types.insert_or_assign(saved.name, *saved.type);
        else types.erase(saved.name);
        if (saved.scoped) scoped_constants.insert_or_assign(saved.name, *saved.scoped);
        else scoped_constants.erase(saved.name);
    }
}

void resolve_generate_node(
    const frontend::GenerateSyntax& node,
    const std::vector<frontend::Token>& tokens,
    Environment& environment,
    ConstantTypes& types,
    const std::string& prefix,
    std::vector<GenerateResolution>& output,
    std::vector<ActiveInstance>& instances,
    ScopedConstants& scoped_constants,
    std::map<std::string, std::int64_t>& generate_variables, std::uint64_t variable_array_bits) {
    if (node.kind == frontend::GenerateKind::Other) {
        if (node.elaboration_fatal) {
            throw ElaborationError(node.location, "active elaboration $fatal" +
                (node.elaboration_fatal->empty() ? std::string{} : ": " + *node.elaboration_fatal));
        }
        for (const auto& check : node.startup_parameter_checks) {
            if (ConstantExpression(tokens, check.failure_condition, environment, &types).evaluate(false) != 0) {
                throw ElaborationError(check.location, "startup parameter check triggered $fatal" +
                    (check.message.empty() ? std::string{} : ": " + check.message));
            }
        }
        if (node.function) {
            const auto& name = node.function->result.name;
            output.push_back(GenerateResolution{"function", child_path(prefix, name), true,
                std::nullopt, 0, node.location, generate_variables, prefix, name});
            output.back().function_token = node.first_token;
            output.back().scoped_constants = scoped_constants;
        } else if (node.property_declaration || node.sequence_declaration) {
            if (prefix.empty())
                throw ElaborationError(node.location, "generate-local assertion declarations require a generate block");
            if (!node.body.empty())
                resolve_generate_list(node.body, tokens, environment, types, prefix, output,
                                      instances, scoped_constants, generate_variables, variable_array_bits);
            const auto& name = node.property_declaration ? node.property_declaration->name :
                node.sequence_declaration->name;
            output.push_back(GenerateResolution{"assertion_declaration", child_path(prefix, name), true,
                std::nullopt, 0, node.location, generate_variables, prefix, name});
            output.back().assertion_declaration_token = node.first_token;
            if (node.assertion_default) output.back().assertion_default_token = node.first_token;
            output.back().scoped_constants = scoped_constants;
        } else if (node.property_check) {
            if (!node.body.empty())
                resolve_generate_list(node.body, tokens, environment, types, prefix, output,
                                      instances, scoped_constants, generate_variables, variable_array_bits);
            output.push_back(GenerateResolution{"property", prefix, true,
                std::nullopt, 0, node.location, generate_variables});
            output.back().property_token = node.first_token;
            output.back().scoped_constants = scoped_constants;
        } else if (node.assertion_default) {
            output.push_back(GenerateResolution{"assertion_default", prefix, true,
                std::nullopt, 0, node.location, generate_variables});
            output.back().assertion_default_token = node.first_token;
            output.back().scoped_constants = scoped_constants;
        } else if (node.startup_assertion) {
            output.push_back(GenerateResolution{"startup_assertion", prefix, true,
                std::nullopt, 0, node.location, generate_variables});
            output.back().startup_assertion_token = node.first_token;
            output.back().scoped_constants = scoped_constants;
        } else if (node.assignment || node.process) {
            output.push_back(GenerateResolution{node.process ? "process" : "assignment", prefix, true,
                std::nullopt, 0, node.location, generate_variables});
            output.back().statement_token = node.first_token;
            output.back().scoped_constants = scoped_constants;
        }
        for (const auto& declaration : node.declarations) {
            if (prefix.empty()) {
                throw ElaborationError(declaration.location,
                    "generate-local signal declarations must be inside a named or implicit generate block");
            }
            const auto qualified_name = child_path(prefix, declaration.name);
            auto signal = elaborate_packed_signal(declaration, frontend::PortDirection::Input, false,
                                                  tokens, environment, types, variable_array_bits);
            signal.name = qualified_name;
            bind_generate_enum(signal.enum_type, types);
            bind_generate_members(signal.packed_members, types);
            GenerateResolution resolution{"declaration", qualified_name,
                true, std::nullopt, 0, declaration.location, generate_variables};
            resolution.scope_path = prefix;
            resolution.local_name = declaration.name;
            resolution.declared_signal = std::move(signal);
            output.push_back(std::move(resolution));
        }
        return;
    }

    if (node.kind == frontend::GenerateKind::Let) {
        for (const auto& capture : node.body) {
            const auto alias = std::string(frontend::let_capture_prefix) +
                std::to_string(node.first_token) + "/" + capture.variable;
            output.push_back(GenerateResolution{"let_capture", alias, true, std::nullopt,
                0, node.location, generate_variables, prefix, capture.variable});
            output.back().scoped_constants = scoped_constants;
        }
        return;
    }

    if (node.kind == frontend::GenerateKind::Instance) {
        if (!node.instance) {
            throw ElaborationError(node.location,
                "generate instance node has no instance declaration");
        }
        const auto path = child_path(prefix, node.instance->instance_name);
        instances.push_back(ActiveInstance{&*node.instance, environment, path, generate_variables,
                                          scoped_constants});
        output.push_back(GenerateResolution{"instance", path, true,
            std::nullopt, 0, node.location, {}});
        return;
    }

    if (node.kind == frontend::GenerateKind::Block) {
        const auto path = child_path(prefix, generated_block_name(node));
        output.push_back(GenerateResolution{"block", path, true, std::nullopt,
                                            0, node.location, {}});
        resolve_generate_list(node.body, tokens, environment, types, path, output,
                              instances, scoped_constants, generate_variables, variable_array_bits);
        return;
    }

    if (node.kind == frontend::GenerateKind::Conditional) {
        if (!node.condition) {
            throw ElaborationError(node.location,
                                   "generate-if is missing its condition expression");
        }
        const bool selected = ConstantExpression(tokens, *node.condition, environment, &types)
            .evaluate(false) != 0;
        const auto decision_path = child_path(
            prefix, "if@" + std::to_string(node.location.line));
        output.push_back(GenerateResolution{"if", decision_path, selected,
                                            std::nullopt, 0, node.location, {}});
        const auto& branch = selected ? node.body : node.else_body;
        resolve_generate_list(branch, tokens, environment, types, prefix, output,
                              instances, scoped_constants, generate_variables, variable_array_bits);
        return;
    }

    if (node.kind == frontend::GenerateKind::Case) {
        if (!node.condition || node.case_labels.size() != node.body.size()) {
            throw ElaborationError(node.location, "malformed generate case");
        }
        const auto type_of = [&](const auto& span) {
            return ConstantExpression(tokens, span, environment, &types).expression_type();
        };
        const auto select_type = type_of(*node.condition);
        ConstantType comparison{select_type.width, select_type.is_signed};
        for (const auto& group : node.case_labels) {
            for (const auto& label : group) {
                const auto type = type_of(label);
                comparison.width = std::max(comparison.width, type.width);
                comparison.is_signed = comparison.is_signed && type.is_signed;
            }
        }
        const auto bits = [&](const auto& span) {
            return ConstantExpression(tokens, span, environment, &types).comparison_bits(comparison);
        };
        const auto selector = bits(*node.condition);
        const frontend::GenerateSyntax* selected = nullptr;
        const frontend::GenerateSyntax* default_arm = nullptr;
        for (std::size_t index = 0; index < node.case_labels.size(); ++index) {
            const auto& labels = node.case_labels[index];
            if (labels.empty()) default_arm = &node.body[index];
            for (const auto& label : labels) {
                if (bits(label) == selector && !selected) selected = &node.body[index];
            }
        }
        if (!selected) selected = default_arm;
        const auto decision_path = child_path(prefix, "case@" + std::to_string(node.location.line));
        output.push_back(GenerateResolution{"case", decision_path, selected != nullptr,
                                            std::nullopt, 0, node.location, {}});
        if (selected) {
            resolve_generate_node(*selected, tokens, environment, types, prefix, output,
                                  instances, scoped_constants, generate_variables, variable_array_bits);
        }
        return;
    }

    if (node.kind == frontend::GenerateKind::Loop) {
        if (!node.initial_value || !node.condition || (!node.update_value && node.update_increment == 0)) {
            throw ElaborationError(node.location,
                "generate-for is missing an initialization, condition, or update expression");
        }
        if (node.variable != node.update_variable) {
            throw ElaborationError(node.location,
                                   "generate-for update must assign the declared genvar");
        }
        const ConstantType genvar_type{32, true, frontend::PackedBounds{31, 0}};
        const auto assign_genvar = [&](const frontend::ExpressionSpan& expression) {
            const auto raw = evaluate_span(tokens, expression, environment, &types, genvar_type.width);
            return make_constant(PackedValue(genvar_type.width, static_cast<std::uint64_t>(raw)), genvar_type).value;
        };
        const auto next_genvar = [&](std::int64_t current) {
            const auto operand = node.update_value ? assign_genvar(*node.update_value) : 1;
            if (node.update_increment == 0) return operand;
            const auto updated = node.update_increment > 0 ? current + operand : current - operand;
            return make_constant(PackedValue(genvar_type.width, static_cast<std::uint64_t>(updated)),
                                 genvar_type).value;
        };
        auto value = assign_genvar(*node.initial_value);
        const auto prior = environment.find(node.variable);
        const bool had_prior = prior != environment.end();
        const auto prior_value = had_prior ? prior->second : 0;
        const auto prior_genvar = generate_variables.find(node.variable);
        const bool had_prior_genvar = prior_genvar != generate_variables.end();
        const auto prior_genvar_value = had_prior_genvar ? prior_genvar->second : 0;
        const auto prior_type = types.find(node.variable);
        const auto saved_type = prior_type == types.end() ? std::optional<ConstantType>{}
            : std::optional<ConstantType>{prior_type->second};
        types[node.variable] = genvar_type;
        auto shadowed_constant = scoped_constants.extract(node.variable);
        std::uint64_t count = 0;
        while (true) {
            environment[node.variable] = value;
            generate_variables[node.variable] = value;
            if (ConstantExpression(tokens, *node.condition, environment, &types).evaluate(false) == 0) {
                break;
            }
            if (count >= kPrototypeGenerateIterationLimit) {
                throw ElaborationError(node.location,
                    "generate-for exceeds the prototype safety limit of " +
                    std::to_string(kPrototypeGenerateIterationLimit) + " iterations");
            }
            const auto body_name = node.body.empty()
                ? "genblk@" + std::to_string(node.location.line)
                : generated_block_name(node.body.front());
            const auto iteration_path = child_path(
                prefix, body_name + "[" + std::to_string(value) + "]");
            output.push_back(GenerateResolution{"for-iteration", iteration_path,
                true, value, 0, node.location, {}, iteration_path, node.variable});
            if (!node.body.empty() &&
                node.body.front().kind == frontend::GenerateKind::Block) {
                resolve_generate_list(node.body.front().body, tokens,
                                      environment, types, iteration_path, output,
                                      instances, scoped_constants, generate_variables, variable_array_bits);
            } else {
                resolve_generate_list(node.body, tokens, environment, types,
                                      iteration_path, output,
                                      instances, scoped_constants, generate_variables, variable_array_bits);
            }
            const auto next_value = next_genvar(value);
            if (next_value == value) {
                throw ElaborationError(node.location,
                                       "generate-for update does not advance the genvar");
            }
            value = next_value;
            ++count;
        }
        if (had_prior) environment[node.variable] = prior_value;
        else environment.erase(node.variable);
        if (had_prior_genvar) generate_variables[node.variable] = prior_genvar_value;
        else generate_variables.erase(node.variable);
        if (saved_type) types[node.variable] = *saved_type;
        else types.erase(node.variable);
        if (shadowed_constant) scoped_constants.insert(std::move(shadowed_constant));
        output.push_back(GenerateResolution{"for", child_path(prefix,
            "for@" + std::to_string(node.location.line)), true,
            std::nullopt, count, node.location, {}});
    }
}

std::pair<const frontend::ParsedModule*, const frontend::SyntaxUnit*>
find_module(const std::vector<frontend::SyntaxUnit>& source_units,
            const std::string& name,
            const frontend::SourceLocation& use_location) {
    const frontend::ParsedModule* found_module = nullptr;
    const frontend::SyntaxUnit* found_unit = nullptr;
    std::size_t matches = 0;
    for (const auto& unit : source_units) {
        for (const auto& module : unit.modules) {
            if (module.name == name) {
                found_module = &module;
                found_unit = &unit;
                ++matches;
            }
        }
    }
    if (matches != 1 || found_module == nullptr || found_unit == nullptr) {
        throw ElaborationError(use_location, matches == 0
            ? "instance references unresolved module '" + name + "'"
            : "module '" + name + "' has multiple declarations");
    }
    return {found_module, found_unit};
}

void require_supported_module(const frontend::ParsedModule& module) {
    if (!module.unsupported_items.empty()) throw frontend::ParseError(module.unsupported_items);
}

bool is_checker(const frontend::ParsedModule& unit, const frontend::SyntaxUnit& source) {
    return source.tokens.at(unit.first_token).text == "checker";
}

std::vector<const frontend::ParameterSyntax*> constants_in_source_order(
    const frontend::ParsedModule& module) {
    std::vector<const frontend::ParameterSyntax*> declarations;
    declarations.reserve(module.parameters.size() + module.localparams.size());
    for (const auto& parameter : module.parameters) declarations.push_back(&parameter);
    for (const auto& localparam : module.localparams) declarations.push_back(&localparam);
    std::stable_sort(declarations.begin(), declarations.end(), [](const auto* left, const auto* right) {
        return left->token_order.value_or(left->location.byte_offset) <
               right->token_order.value_or(right->location.byte_offset);
    });
    return declarations;
}

Environment resolve_instance_parameters(
    const frontend::ParsedModule& child,
    const frontend::SyntaxUnit& child_unit,
    const frontend::InstanceSyntax& instance,
    const std::vector<frontend::Token>& parent_tokens,
    const Environment& parent_environment,
    const ConstantTypes& parent_types,
    ConstantTypes& child_types) {
    const bool has_named = !instance.parameter_overrides.empty() &&
        instance.parameter_overrides.front().name.has_value();
    std::map<std::string, const frontend::ParameterOverrideSyntax*> named;
    std::vector<const frontend::ParameterOverrideSyntax*> positional;
    for (const auto& override : instance.parameter_overrides) {
        if (override.name.has_value() != has_named) {
            throw ElaborationError(override.location,
                "named and positional parameter overrides cannot be mixed");
        }
        if (has_named) {
            if (!named.emplace(*override.name, &override).second) {
                throw ElaborationError(override.location,
                    "duplicate named parameter override '" + *override.name + "'");
            }
        } else {
            positional.push_back(&override);
        }
    }
    if (!has_named && positional.size() > child.parameters.size()) {
        throw ElaborationError(instance.location,
                               "too many positional parameter overrides");
    }

    Environment child_environment;
    std::set<std::string> parameter_names;
    std::size_t ordinal = 0;
    EnumEncodings enum_encodings;
    for (const auto* declaration : constants_in_source_order(child)) {
        const auto& parameter = *declaration;
        if (child_environment.count(parameter.name)) {
            throw ElaborationError(parameter.location,
                "duplicate child constant declaration '" + parameter.name + "'");
        }
        const frontend::ParameterOverrideSyntax* override = nullptr;
        if (!parameter.is_localparam) {
            parameter_names.insert(parameter.name);
            if (has_named) {
                const auto found = named.find(parameter.name);
                if (found != named.end()) override = found->second;
            } else if (ordinal < positional.size()) {
                override = positional[ordinal];
            }
            ++ordinal;
        }
        if (!override && !parameter.initializer && !parameter.enum_member && !parameter.type_width_query) {
            throw ElaborationError(parameter.location,
                parameter.is_localparam ? "child localparam requires an initializer"
                    : "child parameter '" + parameter.name + "' has no default and no instance override");
        }
        const auto destination = declared_constant_type(parameter, child_unit.tokens, child_environment, child_types);
        ConstantValue resolved{};
        if (parameter.enum_member) {
            resolved = resolve_enum_member(parameter, child_unit.tokens, child_environment,
                child_types, destination, enum_encodings);
        } else if (override) {
            resolved = resolve_initializer(parent_tokens, override->value, parent_environment,
                parent_types, destination, override->location);
        } else {
            resolved = resolve_declaration_initializer(parameter, child_unit.tokens, child_environment,
                child_types, destination);
        }
        child_environment.emplace(parameter.name, resolved.value);
        child_types.emplace(parameter.name, resolved.type);
    }
    for (const auto& item : named) {
        if (parameter_names.find(item.first) == parameter_names.end()) {
            throw ElaborationError(item.second->location,
                "unknown child parameter override '" + item.first + "'");
        }
    }
    return child_environment;
}

TypedMemory elaborate_memory(const frontend::MemorySyntax& memory, const std::vector<frontend::Token>& tokens,
                             const Environment& environment, const ConstantTypes& types) {
    const auto& element = memory.element;
    const auto indices = packed_bounds(memory.index_range, tokens, environment, types);
    if (!indices) {
        throw ElaborationError(element.location, "development memory requires constant bounds");
    }
    const auto packed = packed_bounds(element.packed_range, tokens, environment, types);
    return {{element.name, packed_width(packed, element.location), element.is_signed, element.type,
        frontend::PortDirection::Input, false, element.location,
        packed ? std::optional<std::int64_t>{packed->first} : std::nullopt,
        packed ? std::optional<std::int64_t>{packed->second} : std::nullopt},
        indices->first, indices->second};
}

void elaborate_direct_instances(
    const std::vector<frontend::SyntaxUnit>& source_units,
    const frontend::ParsedModule& parent,
    const frontend::SyntaxUnit& parent_unit,
    const Environment& parent_environment,
    const ConstantTypes& parent_constant_types,
    const std::vector<TypedSignal>& parent_ports,
    const std::vector<TypedSignal>& parent_signals,
    const std::vector<TypedMemory>& parent_memories,
    std::vector<ElaboratedInstance>& output,
    std::vector<GenerateResolution>& generate_scopes,
    const std::vector<std::string>& module_stack,
    const std::string& parent_path,
    std::vector<ActiveBind>& binds, std::uint64_t variable_array_bits) {
    std::vector<ActiveInstance> active_instances;
    for (const auto& instance : parent.instances) {
        active_instances.push_back(ActiveInstance{
            &instance, parent_environment, instance.instance_name, {}, {}});
    }
    auto generate_environment = parent_environment;
    auto generate_types = parent_constant_types;
    std::map<std::string, std::int64_t> generate_variables;
    ScopedConstants scoped_constants;
    resolve_generate_list(parent.generate_items, parent_unit.tokens,
        generate_environment, generate_types, {}, generate_scopes,
        active_instances, scoped_constants, generate_variables, variable_array_bits);
    for (auto& entry : binds) {
        const auto& binding = *entry.binding;
        if (binding.target == (binding.hierarchical ? parent_path : parent.name)) {
            if (is_checker(parent, parent_unit)) {
                throw ElaborationError(binding.location, "a checker cannot be a bind target");
            }
            entry.matched = true;
            active_instances.push_back({&binding.instance, parent_environment,
                binding.instance.instance_name, {}, {}, entry.origin});
        }
    }

    std::map<std::size_t, const frontend::FunctionSyntax*> generated_function_syntax;
    const auto index_functions = [&](const auto& self, const auto& nodes) -> void {
        for (const auto& node : nodes) {
            if (node.function) generated_function_syntax.emplace(node.first_token, &*node.function);
            self(self, node.body);
            self(self, node.else_body);
        }
    };
    index_functions(index_functions, parent.generate_items);
    std::map<std::string, const GenerateResolution*> generated_functions;
    for (const auto& scope : generate_scopes) {
        if (scope.function_token) generated_functions.emplace(scope.path, &scope);
    }

    std::map<std::string, std::uint64_t> parent_symbols;
    std::map<std::string, const TypedSignal*> parent_shapes;
    std::map<std::string, const TypedMemory*> memory_shapes;
    for (const auto& memory : parent_memories) memory_shapes.emplace(memory.element.name, &memory);
    for (const auto& signal : parent_ports) {
        parent_symbols.emplace(signal.name, signal.width);
        parent_shapes.emplace(signal.name, &signal);
    }
    for (const auto& signal : parent_signals) {
        parent_symbols.emplace(signal.name, signal.width);
        parent_shapes.emplace(signal.name, &signal);
    }
    for (const auto& [name, type] : parent_constant_types) {
        parent_symbols.emplace(name, type.width);
    }
    for (const auto& value : parent_environment) {
        parent_symbols.emplace(value.first, 32);
    }
    std::set<std::string> instance_names;

    for (const auto& active : active_instances) {
        const auto& instance = *active.syntax;
        const auto& instance_path = active.path;
        const auto& connection_tokens = active.binding
            ? source_units[active.binding->source_unit].tokens : parent_unit.tokens;
        if (!instance_names.insert(instance_path).second) {
            throw ElaborationError(instance.location,
                "duplicate instance name '" + instance_path + "'");
        }
        const auto [child, child_unit] = find_module(source_units,
            instance.module_type, instance.location);
        require_supported_module(*child);
        if (std::find(module_stack.begin(), module_stack.end(), child->name) !=
            module_stack.end()) {
            throw ElaborationError(instance.location,
                "recursive module instantiation detected at instance '" +
                instance.instance_name + "' of module '" + child->name + "'");
        }
        auto connection_constant_types = parent_constant_types;
        auto connection_environment = active.environment;
        auto connection_shapes = parent_shapes;
        auto connection_symbols = parent_symbols;
        auto connection_memories = memory_shapes;
        for (const auto& genvar : active.generate_variables) {
            connection_constant_types[genvar.first] = ConstantType{32, true, frontend::PackedBounds{31, 0}};
            connection_shapes.erase(genvar.first);
            connection_memories.erase(genvar.first);
            connection_symbols.insert_or_assign(genvar.first, 32);
        }
        for (const auto& [name, value] : active.scoped_constants) {
            connection_constant_types[name] = ConstantType{
                value.width, value.is_signed, value.packed_bounds, value.wide_value, value.packed_members,
                value.enum_type, value.packed_dimensions, value.unpacked_array, value.array_elements, std::nullopt, value.four_state_literal};
            connection_shapes.erase(name);
            connection_memories.erase(name);
            connection_symbols.insert_or_assign(name, value.width);
        }
        for (const auto& value : active.environment) {
            connection_symbols.emplace(value.first, 32);
        }
        const auto separator = instance_path.rfind('.');
        const auto instance_scope = instance_path.substr(0, separator == std::string::npos ? 0 : separator);
        for (const auto& [name, signal] : visible_generate_signals(
                generate_scopes, instance_scope, active.scoped_constants)) {
            connection_shapes.insert_or_assign(name, signal);
            connection_symbols.insert_or_assign(name, signal->width);
            connection_constant_types.erase(name);
            connection_environment.erase(name);
            connection_memories.erase(name);
        }
        const FunctionResultLookup function_result = [&](const std::string& name) -> std::optional<TypedSignal> {
            if (active.binding) return std::nullopt;
            auto scope = instance_scope;
            while (!scope.empty() && name.find("::") == std::string::npos) {
                const auto found = generated_functions.find(child_path(scope, name));
                if (found != generated_functions.end()) {
                    const auto& definition = *found->second;
                    const auto& syntax = *generated_function_syntax.at(*definition.function_token);
                    auto environment = parent_environment;
                    auto types = parent_constant_types;
                    for (const auto& [variable, value] : definition.genvar_values) {
                        environment.insert_or_assign(variable, value);
                        types.insert_or_assign(variable, ConstantType{32, true, frontend::PackedBounds{31, 0}});
                    }
                    for (const auto& [constant, value] : definition.scoped_constants) {
                        environment.insert_or_assign(constant, value.value);
                        types.insert_or_assign(constant, ConstantType{value.width, value.is_signed, value.packed_bounds,
                            value.wide_value, value.packed_members, value.enum_type, value.packed_dimensions,
                            value.unpacked_array, value.array_elements, std::nullopt, value.four_state_literal});
                    }
                    auto result = elaborate_subprogram_input(syntax.result, [&](frontend::ExpressionSpan span) {
                        return evaluate_span(parent_unit.tokens, span, environment, &types);
                    });
                    bind_generate_enum(result.enum_type, types);
                    return result;
                }
                const auto dot = scope.rfind('.');
                scope.resize(dot == std::string::npos ? 0 : dot);
            }
            const auto found = parent.functions.find(name);
            if (found == parent.functions.end()) return std::nullopt;
            return elaborate_subprogram_input(found->second.result, [&](frontend::ExpressionSpan span) {
                return evaluate_span(parent_unit.tokens, span, parent_environment, &parent_constant_types);
            });
        };
        ConstantTypes child_types;
        auto child_environment = resolve_instance_parameters(
            *child, *child_unit, instance, connection_tokens,
            connection_environment, connection_constant_types, child_types);
        const bool has_named = instance.wildcard_port_connection ||
            (!instance.port_connections.empty() && instance.port_connections.front().formal_name.has_value());
        std::map<std::string, const frontend::PortConnectionSyntax*> named;
        std::vector<const frontend::PortConnectionSyntax*> positional;
        for (const auto& connection : instance.port_connections) {
            if (connection.formal_name.has_value() != has_named) {
                throw ElaborationError(connection.location,
                    "named and positional port connections cannot be mixed");
            }
            if (has_named) {
                if (!named.emplace(*connection.formal_name, &connection).second) {
                    throw ElaborationError(connection.location,
                        "duplicate named port connection '" +
                        *connection.formal_name + "'");
                }
            } else {
                positional.push_back(&connection);
            }
        }
        for (const auto& item : named) {
            const bool formal_exists = std::any_of(child->ports.begin(),
                child->ports.end(), [&](const auto& port) {
                    return port.name == item.first;
                });
            if (!formal_exists) {
                if (item.second->wildcard_expansion) continue;
                throw ElaborationError(item.second->location,
                    "instance '" + instance_path +
                    "' references unknown port '" + item.first + "'");
            }
        }
        if (!has_named && (positional.size() > child->ports.size() ||
            std::any_of(child->ports.begin() + std::min(positional.size(), child->ports.size()), child->ports.end(),
                [](const auto& port) { return !port.default_value; }))) {
            throw ElaborationError(instance.location,
                "positional port connection count does not match module '" +
                child->name + "'");
        }

        ElaboratedInstance result;
        result.binding = active.binding;
        result.module_type = child->name;
        result.instance_name = instance_path;
        result.location = instance.location;
        result.generate_variables = active.generate_variables;
        result.scoped_constants = active.scoped_constants;
        for (const auto& parameter : child->parameters) {
            const auto value = child_environment.at(parameter.name);
            const auto type = child_types.at(parameter.name);
            result.parameters.push_back(TypedConstant{
                parameter.name, value, parameter.type == frontend::ScalarType::Untyped
                    ? frontend::ScalarType::Logic : parameter.type, type.is_signed, type.width,
                parameter.location, type.packed_bounds, type.wide_value, type.members, type.dimensions, type.unpacked_array, type.enum_type, type.array_elements, type.four_state_literal});
        }
        for (const auto& localparam : child->localparams) {
            const auto value = child_environment.at(localparam.name);
            const auto type = child_types.at(localparam.name);
            result.localparams.push_back(TypedConstant{
                localparam.name, value, localparam.type == frontend::ScalarType::Untyped
                    ? frontend::ScalarType::Logic : localparam.type, type.is_signed, type.width,
                localparam.location, type.packed_bounds, type.wide_value, type.members, type.dimensions, type.unpacked_array, type.enum_type, type.array_elements, type.four_state_literal});
        }
        std::set<std::string> child_symbol_names;
        for (const auto& port : child->ports) {
            if (!child_symbol_names.insert(port.name).second) {
                throw ElaborationError(port.location,
                    "module '" + child->name + "' declares duplicate port '" +
                    port.name + "'");
            }
            result.ports.push_back(elaborate_module_signal(port, port.direction, true,
                child_unit->tokens, child_environment, child_types, variable_array_bits));
        }
        for (const auto& signal : child->signals) {
            if (!child_symbol_names.insert(signal.name).second) {
                throw ElaborationError(signal.location,
                    "module '" + child->name +
                    "' declares a duplicate port/signal '" + signal.name + "'");
            }
            result.signals.push_back(elaborate_module_signal(signal, frontend::PortDirection::Input, false,
                child_unit->tokens, child_environment, child_types, variable_array_bits));
        }
        for (const auto& memory : child->memories) {
            if (!child_symbol_names.insert(memory.element.name).second) {
                throw ElaborationError(memory.element.location, "duplicate memory declaration '" + memory.element.name + "'");
            }
            result.memories.push_back(elaborate_memory(memory, child_unit->tokens, child_environment, child_types));
        }
        std::set<std::string> formal_names;
        for (std::size_t i = 0; i < child->ports.size(); ++i) {
            const auto& formal = child->ports[i];
            if (!formal_names.insert(formal.name).second) {
                throw ElaborationError(formal.location,
                    "module '" + child->name + "' declares duplicate port '" +
                    formal.name + "'");
            }
            const frontend::PortConnectionSyntax* connection = nullptr;
            if (has_named) {
                const auto found = named.find(formal.name);
                if (found != named.end()) connection = found->second;
            } else if (i < positional.size()) {
                connection = positional[i];
            }
            const auto formal_width = result.ports[i].width;
            if (formal.type == frontend::ScalarType::CheckerEvent) {
                const auto& location = connection ? connection->location : instance.location;
                const auto lookup = [](const auto& shapes, const std::string& name) -> const TypedSignal* {
                    const auto entry = shapes.find(name);
                    return entry == shapes.end() ? nullptr : entry->second;
                };
                const TypedSignal* signal = nullptr;
                bool falling = false;
                if (!connection || connection->actual.first_token == connection->actual.after_last_token) {
                    if (!formal.default_value)
                        throw ElaborationError(location, "missing actual for checker event input '" + formal.name + "'");
                    const auto& clock = active.binding ? parent.default_assertion_clock : instance.default_assertion_clock;
                    if (!clock || !clock->declaration)
                        throw ElaborationError(location, "$inferred_clock requires default clocking at the checker instance");
                    falling = clock->falling;
                    if (*clock->declaration == parent.first_token) {
                        signal = lookup(parent_shapes, clock->signal);
                    } else {
                        // Resolve the signal at the clocking declaration, before
                        // any inner generate block can shadow the clock's name.
                        const auto owner = std::find_if(generate_scopes.begin(), generate_scopes.end(),
                            [&](const auto& scope) {
                                return scope.assertion_default_token == clock->declaration &&
                                    (instance_scope == scope.path ||
                                     instance_scope.compare(0, scope.path.size() + 1, scope.path + ".") == 0);
                            });
                        if (owner != generate_scopes.end()) {
                            const auto visible = visible_generate_signals(generate_scopes, owner->path,
                                owner->scoped_constants);
                            signal = lookup(visible, clock->signal);
                            if (!signal && !owner->scoped_constants.count(clock->signal))
                                signal = lookup(parent_shapes, clock->signal);
                        }
                    }
                } else {
                    const auto begin = connection->actual.first_token;
                    const auto& edge = connection_tokens.at(begin);
                    if ((edge.text != "posedge" && edge.text != "negedge") ||
                        connection->actual.after_last_token - begin != 2) {
                        throw ElaborationError(location,
                            "checker event input '" + formal.name + "' requires an explicit posedge or negedge actual");
                    }
                    falling = edge.text == "negedge";
                    signal = lookup(connection_shapes, connection_tokens.at(begin + 1).text);
                }
                if (!signal || signal->width != 1 || signal->unpacked_array)
                    throw ElaborationError(location, "checker event actual requires a visible scalar clock signal");
                result.connections.push_back({formal.name, signal->name, 1, 1, frontend::PortDirection::Input,
                                              false, {}, falling});
                continue;
            }
            const bool omitted = !connection || connection->actual.first_token == connection->actual.after_last_token;
            const bool infer_disable = formal.default_value && is_checker(*child, *child_unit) &&
                child_unit->tokens.at(formal.default_value->first_token).text == "$inferred_disable";
            if (infer_disable && omitted) {
                std::optional<std::size_t> declaration = instance.default_disable_token;
                if (active.binding) {
                    declaration = parent.assertion_disable_expressions.count(parent.first_token)
                        ? std::optional{parent.first_token} : std::nullopt;
                }
                if (declaration) {
                    result.connections.push_back({formal.name, "$inferred_disable", formal_width, formal_width,
                                                  formal.direction, false, {}, {}, declaration});
                } else {
                    result.connections.push_back({formal.name, "1'b0", formal_width, formal_width,
                                                  formal.direction, false, PackedValue{formal_width, 0}});
                }
                continue;
            }
            auto default_bits = infer_disable ? std::nullopt :
                resolve_port_default(formal, result.ports[i], child_unit->tokens, child_environment, child_types);
            if (default_bits && omitted) {
                const auto* packed = std::get_if<PackedValue>(&*default_bits);
                const auto label = packed ? packed_literal_text(*packed) : "<four-state-port-default>";
                result.connections.push_back({formal.name, label, formal_width, formal_width,
                    formal.direction, false, std::move(default_bits)});
                continue;
            }
            if (!connection) {
                throw ElaborationError(instance.location, "instance '" + instance_path +
                    "' is missing connection for port '" + formal.name + "'");
            }
            if (formal.direction == frontend::PortDirection::Inout) {
                throw ElaborationError(connection->location,
                    "bidirectional ports are supported only at the project top");
            }
            if (connection->actual.first_token == connection->actual.after_last_token) {
                if (formal.direction != frontend::PortDirection::Output) {
                    throw ElaborationError(connection->location, "input port '" + formal.name + "' cannot be left open");
                }
                result.connections.push_back({formal.name, {}, formal_width, 0, formal.direction, true});
                continue;
            }
            const auto& actual_start = connection_tokens[connection->actual.first_token];
            const bool edge_actual = actual_start.text == "posedge" || actual_start.text == "negedge";
            if (edge_actual) {
                throw ElaborationError(connection->location, "event actual requires an event-typed checker input");
            }
            auto actual_end = connection->actual.first_token;
            const auto actual_name = frontend::read_packed_designator(connection_tokens, actual_end,
                                                                     connection->actual.after_last_token);
            const bool whole_actual = actual_end == connection->actual.after_last_token;
            const auto& formal_signal = result.ports[i];
            if (connection->implicit_named && whole_actual) {
                const auto equivalent = [&](auto width, bool signed_value, bool unpacked,
                        const auto& dimensions, const auto& enum_type, std::optional<bool> four_state) {
                    if (width != formal_width) return true; // The existing width check reports this case.
                    if (unpacked != formal_signal.unpacked_array || enum_type != formal_signal.enum_type ||
                        (four_state && *four_state != formal_signal.four_state)) return false;
                    if (!unpacked) return signed_value == formal_signal.is_signed;
                    const auto& actual_dimension = dimensions.front();
                    const auto& formal_dimension = formal_signal.packed_dimensions.front();
                    return frontend::packed_extent(actual_dimension.bounds) ==
                           frontend::packed_extent(formal_dimension.bounds) &&
                           actual_dimension.signed_element == formal_dimension.signed_element;
                };
                const auto signal = connection_shapes.find(actual_name);
                const auto constant = connection_constant_types.find(actual_name);
                bool matches = true;
                if (signal != connection_shapes.end()) {
                    const auto& actual = *signal->second;
                    matches = equivalent(actual.width, actual.is_signed, actual.unpacked_array,
                        actual.packed_dimensions, actual.enum_type, actual.four_state);
                } else if (constant != connection_constant_types.end()) {
                    const auto& actual = constant->second;
                    matches = equivalent(actual.width, actual.is_signed, actual.unpacked_array,
                        actual.dimensions, actual.enum_type, actual.four_state);
                }
                if (!matches) {
                    throw ElaborationError(connection->location,
                        "implicit named port '" + formal.name + "' requires a type-equivalent actual");
                }
            }
            if (formal_signal.unpacked_array) {
                const auto signal = connection_shapes.find(actual_name);
                const auto constant = connection_constant_types.find(actual_name);
                bool compatible = false;
                if (whole_actual && signal != connection_shapes.end() && signal->second->unpacked_array) {
                    const auto& actual = *signal->second;
                    compatible = formal.type == actual.type && formal.enum_type == actual.enum_type &&
                        matching_array_element_layout(formal_width, actual.width, formal_signal.packed_dimensions,
                            actual.packed_dimensions, formal_signal.packed_members, actual.packed_members);
                } else if (whole_actual && formal.direction == frontend::PortDirection::Input &&
                           constant != connection_constant_types.end() && constant->second.unpacked_array &&
                           formal.enum_type == constant->second.enum_type) {
                    const auto& actual = constant->second;
                    compatible = matching_array_element_layout(formal_width, actual.width, formal_signal.packed_dimensions,
                        actual.dimensions, formal_signal.packed_members, constant_members(actual));
                }
                if (!compatible) {
                    throw ElaborationError(connection->location,
                        "unpacked array port '" + formal.name + "' requires a whole shape-compatible array");
                }
                result.connections.push_back({formal.name, actual_name, formal_width, formal_width, formal.direction});
                continue;
            }
            const auto actual_shape = connection_shapes.find(actual_start.text);
            std::optional<std::string> storage_enum;
            if (actual_shape != connection_shapes.end()) {
                const auto& shape = *actual_shape->second;
                if (actual_name == actual_start.text) {
                    storage_enum = shape.enum_type;
                } else {
                    const auto field = shape.packed_members.find(actual_name.substr(actual_start.text.size() + 1));
                    if (field != shape.packed_members.end()) storage_enum = field->second.enum_type;
                }
            }
            if (formal.direction == frontend::PortDirection::Output) {
                if (storage_enum && (!whole_actual || storage_enum != formal.enum_type)) {
                    throw ElaborationError(connection->location,
                        "enum output connection requires a whole destination of the same enum type");
                }
            }
            if (formal.direction == frontend::PortDirection::Output &&
                active.scoped_constants.count(actual_start.text) && !connection_shapes.count(actual_start.text)) {
                throw ElaborationError(connection->location,
                    "output port cannot drive generate-local constant '" + actual_start.text + "'");
            }
            const bool enum_input = formal.direction == frontend::PortDirection::Input && formal.enum_type.has_value();
            std::optional<std::string> actual_enum;
            const auto actual_width = ExpressionWidth(connection_tokens,
                connection->actual, connection_environment, connection_symbols,
                connection_constant_types, connection_memories, connection_shapes, formal_width,
                function_result).evaluate(enum_input ? &actual_enum : nullptr);
            if (enum_input && actual_enum != formal.enum_type) {
                throw ElaborationError(connection->location,
                    "enum input port '" + formal.name + "' requires an actual of the same enum type");
            }
            if (actual_width != formal_width) {
                throw ElaborationError(connection->location,
                    "instance '" + instance_path + "' port '" +
                    formal.name + "' connects actual expression '" +
                    expression_text(connection_tokens, connection->actual) +
                    "' width " + std::to_string(actual_width) + " to formal width " +
                    std::to_string(formal_width) + "; exact widths are required");
            }
            result.connections.push_back(ElaboratedConnection{
                formal.name,
                resolved_expression_text(connection_tokens, connection->actual,
                                         connection_environment, connection_constant_types),
                formal_width, actual_width,
                formal.direction});
        }
        auto child_stack = module_stack;
        child_stack.push_back(child->name);
        elaborate_direct_instances(source_units, *child, *child_unit,
            child_environment, child_types, result.ports, result.signals, result.memories,
            result.child_instances, result.generate_scopes, child_stack,
            child_path(parent_path, instance_path), binds, variable_array_bits);
        output.push_back(std::move(result));
    }
}

} // namespace

TypedSignal elaborate_subprogram_input(const frontend::PortSyntax& declaration,
    const std::function<std::int64_t(frontend::ExpressionSpan)>& evaluate) {
    std::optional<frontend::PackedBounds> bounds;
    if (declaration.type == frontend::ScalarType::Integer) bounds.emplace(31, 0);
    else if (declaration.packed_range) {
        bounds.emplace(evaluate(declaration.packed_range->left), evaluate(declaration.packed_range->right));
    }
    auto layout = packed_layout_with_bounds(declaration.packed_fields, bounds,
        declaration.packed_range && declaration.packed_range->signed_element, declaration.additional_packed_ranges,
        declaration.location, evaluate);
    if (declaration.unpacked_range) {
        add_unpacked_dimension(layout.width, layout.bounds, layout.dimensions, !layout.members.empty(),
            declaration.is_signed, *declaration.unpacked_range, declaration.location, evaluate);
    }
    return {declaration.name, layout.width, declaration.is_signed && !declaration.unpacked_range, declaration.type,
        frontend::PortDirection::Input, false, declaration.location,
        layout.bounds ? std::optional{layout.bounds->first} : std::nullopt,
        layout.bounds ? std::optional{layout.bounds->second} : std::nullopt,
        std::move(layout.members), declaration.enum_type, std::move(layout.dimensions),
        declaration.unpacked_range.has_value()};
}

ElaborationError::ElaborationError(frontend::SourceLocation location,
                                   const std::string& message)
    : std::runtime_error(location.file + ":" + std::to_string(location.line) +
                         ":" + std::to_string(location.column) + ": " + message),
      location_(std::move(location)) {}

ElaborationResult elaborate_top(
    const std::vector<frontend::SyntaxUnit>& source_units,
    const std::string& top_module,
    const std::map<std::string, std::string>& parameter_overrides,
    const std::string& profile_id,
    const std::string& input_hash) {
    const frontend::ParsedModule* selected = nullptr;
    const frontend::SyntaxUnit* selected_unit = nullptr;
    std::size_t matches = 0;
    for (const auto& unit : source_units) {
        for (const auto& module : unit.modules) {
            if (module.name == top_module) {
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
        throw ElaborationError(location, matches == 0
            ? "top module '" + top_module + "' was not found in the source set"
            : "top module '" + top_module + "' is declared more than once");
    }

    require_supported_module(*selected);
    const auto& tokens = selected_unit->tokens;
    if (is_checker(*selected, *selected_unit)) {
        throw ElaborationError(selected->location, "a checker cannot be the project top module");
    }
    ElaboratedModule elaborated;
    elaborated.name = selected->name;
    Environment environment;
    ConstantTypes constant_types;
    std::set<std::string> parameter_names;

    EnumEncodings enum_encodings;
    for (const auto* declaration : constants_in_source_order(*selected)) {
        const auto& parameter = *declaration;
        if (environment.count(parameter.name)) {
            throw ElaborationError(parameter.location,
                                   module_error_prefix(*selected) +
                                   "duplicate constant declaration '" + parameter.name + "'");
        }
        if (!parameter.is_localparam) parameter_names.insert(parameter.name);
        const auto value_it = parameter.is_localparam ? parameter_overrides.end()
            : parameter_overrides.find(parameter.name);
        const auto destination = declared_constant_type(parameter, tokens, environment, constant_types);
        ConstantValue resolved{};
        if (parameter.enum_member) {
            resolved = resolve_enum_member(parameter, tokens, environment, constant_types,
                destination, enum_encodings);
        } else if (value_it != parameter_overrides.end()) {
            auto override_tokens = frontend::tokenize(value_it->second,
                                                      "<parameter-override>");
            if (override_tokens.size() < 2) {
                throw ElaborationError(parameter.location,
                                       "empty value for parameter override '" + parameter.name + "'");
            }
            if (profile_id != frontend::kFourStateProfile &&
                std::any_of(override_tokens.begin(), override_tokens.end(), frontend::has_unknown_digits)) {
                throw ElaborationError(parameter.location, "X/Z parameter overrides require the Four-State profile");
            }
            const frontend::ExpressionSpan span{0, override_tokens.size() - 1};
            resolved = resolve_initializer(override_tokens, span, environment,
                constant_types, destination, parameter.location);
        } else if (parameter.initializer || parameter.type_width_query) {
            resolved = resolve_declaration_initializer(parameter, tokens, environment, constant_types, destination);
        } else {
            throw ElaborationError(parameter.location,
                parameter.is_localparam ? "localparam requires an initializer"
                    : "parameter '" + parameter.name + "' has no default and no project override");
        }
        environment.emplace(parameter.name, resolved.value);
        constant_types.emplace(parameter.name, resolved.type);
        auto& output = parameter.is_localparam ? elaborated.localparams : elaborated.parameters;
        output.push_back(TypedConstant{
            parameter.name, resolved.value, parameter.type == frontend::ScalarType::Untyped
                ? frontend::ScalarType::Logic : parameter.type, resolved.type.is_signed,
            resolved.type.width, parameter.location, resolved.type.packed_bounds, resolved.type.wide_value,
            resolved.type.members, resolved.type.dimensions, resolved.type.unpacked_array, resolved.type.enum_type, resolved.type.array_elements, resolved.type.four_state_literal});
    }
    for (const auto& item : parameter_overrides) {
        if (parameter_names.find(item.first) == parameter_names.end()) {
            throw ElaborationError(selected->location,
                                   "override names no parameter on top module: '" +
                                   item.first + "'");
        }
    }

    const auto variable_array_bits = profile_id == frontend::kFourStateProfile
        ? kFourStateUnpackedShapeBits : kInlineUnpackedBits;
    std::set<std::string> symbol_names;
    for (const auto& port : selected->ports) {
        if (!symbol_names.insert(port.name).second) {
            throw ElaborationError(port.location,
                                   "duplicate port declaration '" + port.name + "'");
        }
        elaborated.ports.push_back(elaborate_module_signal(port, port.direction, true,
            tokens, environment, constant_types, variable_array_bits));
        (void)resolve_port_default(port, elaborated.ports.back(), tokens, environment, constant_types);
    }
    for (const auto& signal : selected->signals) {
        if (!symbol_names.insert(signal.name).second) {
            throw ElaborationError(signal.location,
                                   "duplicate port/signal declaration '" + signal.name + "'");
        }
        elaborated.signals.push_back(elaborate_module_signal(signal, frontend::PortDirection::Input, false,
            tokens, environment, constant_types, variable_array_bits));
    }

    for (const auto& memory : selected->memories) {
        const auto& element = memory.element;
        if (!symbol_names.insert(element.name).second) {
            throw ElaborationError(element.location, "duplicate memory declaration '" + element.name + "'");
        }
        elaborated.memories.push_back(elaborate_memory(memory, tokens, environment, constant_types));
    }

    std::vector<ActiveBind> binds;
    for (const auto& unit : source_units) {
        for (const auto& binding : unit.binds) {
            if (!binding.hierarchical) find_module(source_units, binding.target, binding.location);
            const auto [monitor, monitor_unit] =
                find_module(source_units, binding.instance.module_type, binding.location);
            (void)monitor_unit;
            if (std::any_of(monitor->ports.begin(), monitor->ports.end(),
                    [](const auto& port) { return port.direction != frontend::PortDirection::Input; })) {
                throw ElaborationError(binding.location, "bound property modules must have only input ports");
            }
            binds.push_back({&binding, {static_cast<std::size_t>(&unit - source_units.data()),
                static_cast<std::size_t>(&binding - unit.binds.data())}});
        }
    }
    const std::vector<std::string> module_stack(1, selected->name);
    elaborate_direct_instances(source_units, *selected, *selected_unit,
        environment, constant_types, elaborated.ports, elaborated.signals, elaborated.memories, elaborated.instances,
        elaborated.generate_scopes, module_stack, selected->name, binds, variable_array_bits);
    for (const auto& entry : binds) {
        if (entry.binding->hierarchical && !entry.matched) {
            throw ElaborationError(entry.binding->location,
                "bind target instance '" + entry.binding->target + "' is not in the elaborated hierarchy");
        }
    }

    std::set<std::string> reachable{selected->name};
    const auto mark_reachable = [&](auto&& visit, const auto& instances) -> void {
        for (const auto& instance : instances) {
            reachable.insert(instance.module_type);
            visit(visit, instance.child_instances);
        }
    };
    mark_reachable(mark_reachable, elaborated.instances);
    ElaborationResult result;
    result.profile_id = profile_id;
    result.input_hash = input_hash;
    result.top = std::move(elaborated);
    for (const auto& unit : source_units) {
        for (const auto& module : unit.modules) {
            if (reachable.count(module.name)) continue;
            for (const auto& warning : module.unsupported_items) {
                result.warnings.push_back(warning);
                result.warnings.back().message += " (unused module '" + module.name + "')";
            }
        }
    }
    return result;
}

const char* scalar_type_name(frontend::ScalarType type) noexcept {
    switch (type) {
    case frontend::ScalarType::Untyped: return "untyped";
    case frontend::ScalarType::Integer: return "integer";
    case frontend::ScalarType::Logic: return "logic";
    case frontend::ScalarType::Bit: return "bit";
    case frontend::ScalarType::CheckerEvent: return "event";
    }
    return "unknown";
}

} // namespace q3a::elaboration
