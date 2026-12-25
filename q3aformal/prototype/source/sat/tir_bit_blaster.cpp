#include "tir_bit_blaster.hpp"
#include "../lowering/packed_value.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <limits>
#include <optional>
#include <system_error>
#include <utility>

namespace q3a::sat {
namespace {

constexpr auto kMaximumBitBlastWidth = lowering::PackedValue::max_storage_width;

std::string location_prefix(const frontend::SourceLocation& location) {
    return location.file + ":" + std::to_string(location.line) + ":" +
        std::to_string(location.column) + ": ";
}

lowering::PackedValue decode_literal(const lowering::TypedExpression& expression) {
    using lowering::PackedValue;
    const auto width = static_cast<std::size_t>(expression.width);
    const auto raw_width = std::max<std::size_t>(width, 64);
    const auto& text = expression.value;
    if (text == "'0") return PackedValue(width, 0);
    if (text == "'1") return PackedValue::all_ones(width);
    const auto quote = text.find('\'');
    if (quote == std::string::npos) {
        if (expression.kind == "constant" && !expression.is_signed && !text.empty() && text.front() != '-') {
            return PackedValue::parse_unsigned(raw_width, text, 10);
        }
        std::int64_t value = 0;
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) {
            throw std::invalid_argument("malformed signed constant or unsized integer literal");
        }
        return PackedValue::from_signed(width, value);
    }

    auto radix_index = quote + 1;
    if (radix_index < text.size() && (text[radix_index] == 's' || text[radix_index] == 'S')) ++radix_index;
    if (radix_index >= text.size()) throw std::invalid_argument("based literal has no radix");
    const auto radix = text[radix_index];
    const unsigned base = radix == 'b' || radix == 'B' ? 2 :
        radix == 'o' || radix == 'O' ? 8 :
        radix == 'd' || radix == 'D' ? 10 :
        radix == 'h' || radix == 'H' ? 16 : 0;
    if (base == 0) throw std::invalid_argument("unsupported literal radix");
    auto digits = text.substr(radix_index + 1);
    digits.erase(std::remove(digits.begin(), digits.end(), '_'), digits.end());
    return PackedValue::parse_unsigned(raw_width, digits, base);
}

std::vector<Literal> constant_bits(const lowering::TypedExpression& expression) {
    if (expression.width == 0 || expression.width > kMaximumBitBlastWidth) {
        throw std::invalid_argument("constant width is outside the bit-blaster limit");
    }
    const auto raw = decode_literal(expression);
    std::vector<Literal> bits;
    bits.reserve(static_cast<std::size_t>(expression.width));
    for (std::size_t bit = 0; bit < expression.width; ++bit) bits.push_back(raw.bit(bit) ? 1 : 0);
    return bits;
}

std::uint64_t width_mask(std::uint64_t width) {
    if (width == 0) return 0;
    if (width >= 64) return std::numeric_limits<std::uint64_t>::max();
    return (std::uint64_t{1} << width) - 1;
}

std::uint64_t extend_constant(std::uint64_t bits,
                              const lowering::TypedExpression& source,
                              std::uint64_t width, bool sign_extend) {
    bits &= width_mask(source.width);
    if (sign_extend && source.width < width &&
        ((bits >> (source.width - 1)) & 1U) != 0) {
        bits |= ~width_mask(source.width);
    }
    return bits & width_mask(width);
}

std::optional<std::uint64_t> try_constant_value(
    const lowering::TypedExpression& expression) {
    if (expression.width == 0 || expression.width > 64) {
        return std::nullopt;
    }
    if (expression.kind == "literal" || expression.kind == "constant") {
        try {
            const auto bits = constant_bits(expression);
            std::uint64_t value = 0;
            for (std::size_t bit = 0; bit < bits.size(); ++bit) {
                if (bits[bit] == 1) value |= std::uint64_t{1} << bit;
            }
            return value;
        } catch (const std::exception&) {
            return std::nullopt;
        }
    }
    if (expression.kind == "concatenation") {
        std::uint64_t value = 0;
        for (const auto& operand : expression.operands) {
            const auto part = try_constant_value(operand);
            if (!part || operand.width > 64 || expression.width > 64) {
                return std::nullopt;
            }
            if (operand.width == 64) {
                if (value != 0) return std::nullopt;
                value = *part;
            } else {
                value = (value << operand.width) |
                    (*part & width_mask(operand.width));
            }
        }
        return value & width_mask(expression.width);
    }
    if (expression.kind == "assignment_resize" && expression.operands.size() == 1) {
        const auto& source = expression.operands.front();
        const auto value = try_constant_value(source);
        if (!value) return std::nullopt;
        return extend_constant(*value, source, expression.width, source.is_signed);
    }
    if (expression.kind == "bit_vector_function" && expression.operands.size() == 1) {
        auto bits = try_constant_value(expression.operands.front());
        if (!bits) return std::nullopt;
        unsigned count = 0;
        for (auto value = *bits; value != 0; value >>= 1) count += value & 1U;
        if (expression.value == "$countones") return count;
        if (expression.value == "$onehot") return count == 1;
        if (expression.value == "$onehot0") return count <= 1;
        return std::nullopt;
    }
    if (expression.kind == "unary" && expression.operands.size() == 1) {
        const auto operand = try_constant_value(expression.operands.front());
        if (!operand) return std::nullopt;
        const auto mask = width_mask(expression.width);
        if (expression.value == "+") return *operand & mask;
        if (expression.value == "-") return (std::uint64_t{0} - *operand) & mask;
        if (expression.value == "~") return ~*operand & mask;
        if (expression.value == "!") return *operand == 0 ? 1U : 0U;
        if (frontend::is_reduction_operator(expression.value)) {
            return lowering::PackedValue(expression.operands.front().width, *operand).reduce(expression.value);
        }
        return std::nullopt;
    }
    if (expression.kind == "conditional" && expression.operands.size() == 3) {
        const auto condition = try_constant_value(expression.operands[0]);
        const auto when_true = try_constant_value(expression.operands[1]);
        const auto when_false = try_constant_value(expression.operands[2]);
        if (!condition || !when_true || !when_false) return std::nullopt;
        const bool selected = *condition != 0;
        const bool signed_branches = expression.operands[1].is_signed &&
            expression.operands[2].is_signed;
        return extend_constant(selected ? *when_true : *when_false,
            expression.operands[selected ? 1 : 2], expression.width, signed_branches);
    }
    if (expression.kind == "binary" && expression.operands.size() == 2) {
        const auto& left_expression = expression.operands[0];
        const auto& right_expression = expression.operands[1];
        const auto left_value = try_constant_value(left_expression);
        const auto right_value = try_constant_value(right_expression);
        if (!left_value || !right_value) return std::nullopt;
        const auto mask = width_mask(expression.width);
        if (frontend::is_shift_operator(expression.value)) {
            const auto amount = *right_value & width_mask(right_expression.width);
            if (expression.value != ">>>" && right_expression.is_signed && right_expression.width != 0 &&
                ((amount >> (right_expression.width - 1)) & 1U) != 0) {
                return std::nullopt;
            }
            const auto source = *left_value & width_mask(left_expression.width);
            const bool arithmetic_right = expression.value == ">>>" &&
                left_expression.is_signed && left_expression.width != 0 &&
                ((source >> (left_expression.width - 1)) & 1U) != 0;
            std::uint64_t shifted = 0;
            if (expression.value.front() == '<') {
                shifted = amount >= 64 ? 0 : source << amount;
            } else if (expression.value == ">>") {
                shifted = amount >= 64 ? 0 : source >> amount;
            } else if (amount >= left_expression.width) {
                shifted = arithmetic_right ? mask : 0;
            } else {
                shifted = source >> amount;
                if (arithmetic_right && amount != 0) {
                    shifted |= mask & ~width_mask(left_expression.width - amount);
                }
            }
            return shifted & mask;
        }
        const bool signed_operands =
            left_expression.is_signed && right_expression.is_signed;
        const auto& op = expression.value;
        if (op == "&&") return *left_value != 0 && *right_value != 0;
        if (op == "||") return *left_value != 0 || *right_value != 0;
        const auto comparison_width = std::max(left_expression.width, right_expression.width);
        auto left = extend_constant(*left_value, left_expression, comparison_width, signed_operands);
        auto right = extend_constant(*right_value, right_expression, comparison_width, signed_operands);
        if (op == "==") return left == right;
        if (op == "!=") return left != right;
        const auto sign = signed_operands ? std::uint64_t{1} << (comparison_width - 1) : 0;
        if (op == "<") return (left ^ sign) < (right ^ sign);
        if (op == "<=") return (left ^ sign) <= (right ^ sign);
        if (op == ">") return (left ^ sign) > (right ^ sign);
        if (op == ">=") return (left ^ sign) >= (right ^ sign);
        std::uint64_t value = 0;
        if (expression.value == "+") value = left + right;
        else if (expression.value == "-") value = left - right;
        else if (expression.value == "&") value = left & right;
        else if (expression.value == "|") value = left | right;
        else if (expression.value == "^") value = left ^ right;
        else if (op == "~^" || op == "^~") value = ~(left ^ right);
        else {
            return std::nullopt;
        }
        return value & mask;
    }
    return std::nullopt;
}

} // namespace

BitBlastError::BitBlastError(frontend::SourceLocation location,
                           const std::string& message, bool unsupported)
    : std::runtime_error(location_prefix(location) + message),
      location_(std::move(location)), unsupported_(unsupported) {}

[[noreturn]] void TirBitBlaster::fail(
    const lowering::TypedExpression& expression, const std::string& message) const {
    throw BitBlastError(expression.location, message);
}

// Cache only a bounded number of gates per frame. Once full, unseen gates
// are emitted directly, so the bound affects size but never semantics.
static constexpr std::size_t kCompactCacheLimit = 131072;

static std::uint64_t commutative_gate_key(Literal left, Literal right) noexcept {
    if (right < left) std::swap(left, right);
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(left)) << 32) |
        static_cast<std::uint32_t>(right);
}

std::size_t TirBitBlaster::MuxHash::operator()(const MuxKey& key) const noexcept {
    std::size_t hash = 0;
    for (const auto literal : key) {
        hash ^= std::hash<Literal>{}(literal) + 0x9e3779b9U + (hash << 6) + (hash >> 2);
    }
    return hash;
}

std::optional<bool> TirBitBlaster::known_value(Literal literal) const noexcept {
    if (mux_shapes_ && mux_shapes_->zero != 0) {
        if (literal == mux_shapes_->zero) return false;
        if (literal == -mux_shapes_->zero) return true;
    }
    if (literal == true_literal_ || literal == -false_literal_) return true;
    if (literal == false_literal_ || literal == -true_literal_) return false;
    return std::nullopt;
}

Literal TirBitBlaster::constant(bool value) {
    if (mux_shapes_) {
        auto& zero = mux_shapes_->zero;
        if (zero == 0) {
            zero = static_cast<Literal>(solver_.new_variable());
            solver_.add_clause({-zero});
        }
        return value ? -zero : zero;
    }
    if (compact_ && value) return -constant(false);
    auto& cached = value ? true_literal_ : false_literal_;
    if (cached == 0) {
        cached = static_cast<Literal>(solver_.new_variable());
        solver_.add_clause({value ? cached : static_cast<Literal>(-cached)});
    }
    return cached;
}

Literal TirBitBlaster::make_and(Literal left, Literal right) {
    std::uint64_t key = 0;
    if (compact_) {
        if (left == right) return left;
        if (left == -right) return constant(false);
        if (const auto value = known_value(left)) return *value ? right : left;
        if (const auto value = known_value(right)) return *value ? left : right;
        key = commutative_gate_key(left, right);
        const auto found = and_gates_.find(key);
        if (found != and_gates_.end()) return found->second;
    }
    const auto output = static_cast<Literal>(solver_.new_variable());
    solver_.add_clause({static_cast<Literal>(-output), left});
    solver_.add_clause({static_cast<Literal>(-output), right});
    solver_.add_clause({output, static_cast<Literal>(-left),
                        static_cast<Literal>(-right)});
    if (compact_ && and_gates_.size() < kCompactCacheLimit) and_gates_.emplace(key, output);
    return output;
}

Literal TirBitBlaster::make_or(Literal left, Literal right) {
    if (compact_) return -make_and(-left, -right);
    const auto output = static_cast<Literal>(solver_.new_variable());
    solver_.add_clause({static_cast<Literal>(-left), output});
    solver_.add_clause({static_cast<Literal>(-right), output});
    solver_.add_clause({left, right, static_cast<Literal>(-output)});
    return output;
}

Literal TirBitBlaster::make_xor(Literal left, Literal right) {
    unsigned cofactor_budget = 256;
    return make_xor(left, right, mux_shapes_ ? mux_shapes_->depth : 0, cofactor_budget);
}

Literal TirBitBlaster::make_xor(Literal left, Literal right, unsigned cofactor_depth, unsigned& cofactor_budget) {
    if (!canonical_parity_ || left == right || left == -right) return make_xor_gate(left, right);
    if (mux_shapes_ && cofactor_depth && cofactor_budget) {
        const auto a = mux_shapes_->gates.find(left < 0 ? -left : left);
        const auto b = mux_shapes_->gates.find(right < 0 ? -right : right);
        if (a != mux_shapes_->gates.end() && b != mux_shapes_->gates.end() && a->second[0] == b->second[0]) {
            // XOR commutes with a shared control mux. This exposes equal
            // parity data under reset and enable without SAT enumeration.
            --cofactor_budget;
            const auto [select, a_true, a_false] = a->second;
            const auto [unused, b_true, b_false] = b->second;
            (void)unused;
            const auto high = make_xor(left < 0 ? -a_true : a_true, right < 0 ? -b_true : b_true, cofactor_depth - 1, cofactor_budget);
            const auto low = make_xor(left < 0 ? -a_false : a_false, right < 0 ? -b_false : b_false, cofactor_depth - 1, cofactor_budget);
            return make_mux(select, high, low);
        }
    }

    // XOR is the parity of its unsigned leaves plus a single inversion bit.
    // Bound expansion so unusually large cones keep the ordinary gate path.
    constexpr std::size_t expansion_limit = 512;
    std::vector<Literal> pending{left, right};
    std::vector<Literal> leaves;
    bool invert = false;
    for (std::size_t expanded = 0; !pending.empty(); ++expanded) {
        if (expanded == expansion_limit) return make_xor_gate(left, right);
        auto member = pending.back();
        pending.pop_back();
        if (const auto value = known_value(member)) {
            invert ^= *value;
            continue;
        }
        if (member < 0) {
            member = -member;
            invert = !invert;
        }
        if (const auto operands = xor_operands_.find(member); operands != xor_operands_.end()) {
            pending.push_back(operands->second[0]);
            pending.push_back(operands->second[1]);
        } else {
            leaves.push_back(member);
        }
    }
    std::sort(leaves.begin(), leaves.end());
    std::vector<Literal> odd_leaves;
    for (std::size_t first = 0; first < leaves.size();) {
        auto last = first + 1;
        while (last < leaves.size() && leaves[last] == leaves[first]) ++last;
        if ((last - first) % 2 != 0) odd_leaves.push_back(leaves[first]);
        first = last;
    }
    if (odd_leaves.empty()) return constant(invert);
    const auto encode_parity = [&](const auto& self, std::size_t first, std::size_t last) -> Literal {
        if (last - first == 1) return odd_leaves[first];
        const auto middle = first + (last - first) / 2;
        const auto low = self(self, first, middle);
        const auto high = self(self, middle, last);
        return make_xor_gate(low, high);
    };
    const auto result = encode_parity(encode_parity, 0, odd_leaves.size());
    return invert ? -result : result;
}

Literal TirBitBlaster::make_xor_gate(Literal left, Literal right) {
    std::uint64_t key = 0;
    bool invert = false;
    if (compact_) {
        if (left == right) return constant(false);
        if (left == -right) return constant(true);
        if (const auto value = known_value(left)) return *value ? -right : right;
        if (const auto value = known_value(right)) return *value ? -left : left;
        invert = (left < 0) != (right < 0);
        if (left < 0) left = -left;
        if (right < 0) right = -right;
        key = commutative_gate_key(left, right);
        const auto found = xor_gates_.find(key);
        if (found != xor_gates_.end()) return invert ? -found->second : found->second;
    }
    const auto output = static_cast<Literal>(solver_.new_variable());
    solver_.add_clause({left, right, static_cast<Literal>(-output)});
    solver_.add_clause({static_cast<Literal>(-left), static_cast<Literal>(-right),
                        static_cast<Literal>(-output)});
    solver_.add_clause({static_cast<Literal>(-left), right, output});
    solver_.add_clause({left, static_cast<Literal>(-right), output});
    if (compact_ && xor_gates_.size() < kCompactCacheLimit) xor_gates_.emplace(key, output);
    if (canonical_parity_ && xor_operands_.size() < kCompactCacheLimit) {
        xor_operands_.emplace(output, std::array<Literal, 2>{left, right});
    }
    return invert ? -output : output;
}

Literal TirBitBlaster::make_mux(
    Literal select, Literal when_true, Literal when_false) {
    const auto remember = [&](Literal output) {
        if (mux_shapes_ && mux_shapes_->gates.size() < kCompactCacheLimit &&
            output != select && output != -select &&
            output != when_true && output != -when_true &&
            output != when_false && output != -when_false) {
            auto high = output < 0 ? -when_true : when_true;
            auto low = output < 0 ? -when_false : when_false;
            if (select < 0) std::swap(high, low);
            mux_shapes_->gates.try_emplace(output < 0 ? -output : output,
                MuxKey{select < 0 ? -select : select, high, low});
        }
        return output;
    };
    MuxKey key{};
    if (compact_) {
        if (when_true == when_false) return when_true;
        if (const auto value = known_value(select)) return *value ? when_true : when_false;
        if (const auto value = known_value(when_true))
            return remember(*value ? make_or(select, when_false) : make_and(-select, when_false));
        if (const auto value = known_value(when_false))
            return remember(*value ? make_or(-select, when_true) : make_and(select, when_true));
        if (select < 0) {
            select = -select;
            std::swap(when_true, when_false);
        }
        key = {select, when_true, when_false};
        const auto found = mux_gates_.find(key);
        if (found != mux_gates_.end()) return found->second;
    }
    const auto output = static_cast<Literal>(solver_.new_variable());
    solver_.add_clause({static_cast<Literal>(-select),
                        static_cast<Literal>(-when_true), output});
    solver_.add_clause({static_cast<Literal>(-select), when_true,
                        static_cast<Literal>(-output)});
    solver_.add_clause({select, static_cast<Literal>(-when_false), output});
    solver_.add_clause({select, when_false, static_cast<Literal>(-output)});
    if (compact_ && mux_gates_.size() < kCompactCacheLimit) mux_gates_.emplace(key, output);
    return remember(output);
}

std::vector<Literal> TirBitBlaster::extend_bits(
    std::vector<Literal> bits, std::size_t width, bool sign_extend) {
    const auto fill = sign_extend && !bits.empty()
        ? bits.back() : constant(false);
    bits.resize(width, fill);
    return bits;
}

Literal TirBitBlaster::compare_less(
    const std::vector<Literal>& left,
    const std::vector<Literal>& right,
    bool signed_comparison) {
    auto less = constant(false);
    auto equal_prefix = constant(true);
    for (std::size_t bit = left.size(); bit-- > 0;) {
        auto left_bit = left[bit];
        auto right_bit = right[bit];
        if (signed_comparison && bit + 1 == left.size()) {
            // Flipping the sign bit maps two's-complement order to unsigned order.
            left_bit = static_cast<Literal>(-left_bit);
            right_bit = static_cast<Literal>(-right_bit);
        }
        const auto this_bit_less = make_and(
            equal_prefix,
            make_and(static_cast<Literal>(-left_bit), right_bit));
        less = make_or(less, this_bit_less);
        const auto this_bit_equal = static_cast<Literal>(
            -make_xor(left_bit, right_bit));
        equal_prefix = make_and(equal_prefix, this_bit_equal);
    }
    return less;
}

Literal TirBitBlaster::reduce_or(const std::vector<Literal>& bits) {
    auto result = constant(false);
    for (const auto bit : bits) result = make_or(result, bit);
    return result;
}

Literal TirBitBlaster::equal_bits(const std::vector<Literal>& left, const std::vector<Literal>& right) {
    if (left.size() != right.size()) throw std::logic_error("bit equality requires equal operand widths");
    std::vector<Literal> equal;
    equal.reserve(left.size());
    for (std::size_t bit = 0; bit < left.size(); ++bit)
        equal.push_back(static_cast<Literal>(-make_xor(left[bit], right[bit])));
    return reduce_and(equal);
}

Literal TirBitBlaster::reduce_and(const std::vector<Literal>& bits) {
    auto result = constant(true);
    for (const auto bit : bits) result = make_and(result, bit);
    return result;
}

std::vector<Literal>& TirBitBlaster::signal_bits(
    const lowering::TypedExpression& expression) {
    if (expression.width == 0 || expression.width > kMaximumBitBlastWidth) {
        fail(expression, "signal width is outside the CNF bit-blast limit");
    }
    auto found = signal_variables_.lower_bound(expression.value);
    if (found == signal_variables_.end() || found->first != expression.value) {
        if (retained_values_only_) fail(expression, "retired frame is missing required signal: " + expression.value);
        found = signal_variables_.emplace_hint(found, expression.value, std::vector<Literal>{});
    }
    auto& bits = found->second;
    if (!bits.empty() && bits.size() != expression.width) {
        fail(expression, "one signal name was encountered with inconsistent widths");
    }
    if (bits.empty()) {
        solver_.preflight_memory(expression.width * sizeof(Literal));
        bits.reserve(static_cast<std::size_t>(expression.width));
    }
    while (bits.size() < expression.width) {
        bits.push_back(static_cast<Literal>(solver_.new_variable()));
    }
    return bits;
}

std::vector<Literal> TirBitBlaster::encode_literal(
    const lowering::TypedExpression& expression) {
    std::vector<Literal> raw;
    try {
        raw = constant_bits(expression);
    } catch (const std::exception& error) {
        fail(expression, error.what());
    }
    for (auto& bit : raw) bit = bit == 0 ? constant(false) : constant(true);
    return raw;
}

Literal TirBitBlaster::encode_unary(
    const lowering::TypedExpression& expression) {
    if (expression.operands.size() != 1) fail(expression, "unary node must have one operand");
    const auto& operand = expression.operands.front();
    auto bits = encode(operand);
    const auto& op = expression.value;
    if (op == "!") return static_cast<Literal>(-reduce_or(bits));
    if (frontend::is_reduction_operator(op)) {
        if (expression.width != 1 || expression.is_signed) fail(expression, "reduction requires an unsigned one-bit result");
        const auto kind = op[op.front() == '~' ? 1 : 0];
        Literal result;
        if (kind == '&') result = reduce_and(bits);
        else if (kind == '|') result = reduce_or(bits);
        else {
            result = constant(false);
            for (const auto bit : bits) result = make_xor(result, bit);
        }
        return op.front() == '~' || op == "^~" ? static_cast<Literal>(-result) : result;
    }
    if (expression.value == "+") {
        if (expression.width != bits.size()) fail(expression, "unary plus width mismatch");
        return expression.width == 1 ? bits.front() : 0;
    }
    if (expression.value == "~") {
        if (expression.width != bits.size()) fail(expression, "bitwise-not width mismatch");
        if (bits.size() != 1) fail(expression, "vector result must use encode_bits");
        return static_cast<Literal>(-bits.front());
    }
    fail(expression, "unsupported unary operator for the current SAT bit-blast subset");
}

std::vector<Literal> TirBitBlaster::add_equal_width(const std::vector<Literal>& left,
                                                    const std::vector<Literal>& right, bool subtract) {
    auto carry = constant(subtract);
    std::vector<Literal> result;
    result.reserve(left.size());
    for (std::size_t bit = 0; bit < left.size(); ++bit) {
        const auto right_bit = subtract ? static_cast<Literal>(-right[bit]) : right[bit];
        const auto propagate = make_xor(left[bit], right_bit);
        result.push_back(make_xor(propagate, carry));
        carry = make_or(make_and(left[bit], right_bit), make_and(propagate, carry));
    }
    return result;
}

std::vector<Literal> TirBitBlaster::multiply_equal_width(const std::vector<Literal>& left,
    const std::vector<Literal>& right) {
    const auto width = left.size();
    std::vector<std::vector<Literal>> columns(width);
    // A partial product at bit i+j has no effect modulo 2^width once i+j reaches width.
    for (std::size_t i = 0; i < width; ++i) {
        const auto lhs = known_value(left[i]);
        if (lhs == false) continue;
        for (std::size_t j = 0; j < width - i; ++j) {
            const auto rhs = known_value(right[j]);
            if (rhs == false) continue;
            columns[i + j].push_back(lhs == true ? right[j] : rhs == true ? left[i] : make_and(left[i], right[j]));
        }
    }

    // Reduce each column to two bits with full adders, then propagate carries once.
    std::vector<Literal> first(width, constant(false));
    auto second = first;
    for (std::size_t bit = 0; bit < width; ++bit) {
        auto& column = columns[bit];
        std::size_t next = 0;
        while (next + 2 < column.size()) {
            const auto a = column[next];
            const auto b = column[next + 1];
            const auto c = column[next + 2];
            next += 3;
            const auto parity = make_xor(a, b);
            column.push_back(make_xor(parity, c));
            if (bit + 1 < width) {
                columns[bit + 1].push_back(make_or(make_and(a, b), make_and(parity, c)));
            }
        }
        if (next < column.size()) first[bit] = column[next++];
        if (next < column.size()) second[bit] = column[next];
    }
    return add_equal_width(first, second, false);
}

std::vector<Literal> TirBitBlaster::divide_equal_width(std::vector<Literal> dividend,
    std::vector<Literal> divisor, bool is_signed, bool remainder) {
    const auto width = dividend.size();
    const auto zero = std::vector<Literal>(width, constant(false));
    const auto conditional_negate = [&](std::vector<Literal>& value, Literal sign) {
        const auto negated = add_equal_width(zero, value, true);
        for (std::size_t bit = 0; bit < width; ++bit) value[bit] = make_mux(sign, negated[bit], value[bit]);
    };
    const auto dividend_sign = is_signed ? dividend.back() : constant(false);
    const auto divisor_sign = is_signed ? divisor.back() : constant(false);
    if (is_signed) {
        conditional_negate(dividend, dividend_sign);
        conditional_negate(divisor, divisor_sign);
    }
    auto rest = zero;
    auto quotient = zero;
    // Restoring division consumes the dividend from its most significant bit.
    for (auto bit = width; bit-- != 0;) {
        std::move_backward(rest.begin(), rest.end() - 1, rest.end());
        rest.front() = dividend[bit];
        const auto subtract = static_cast<Literal>(-compare_less(rest, divisor, false));
        quotient[bit] = subtract;
        const auto difference = add_equal_width(rest, divisor, true);
        for (std::size_t lane = 0; lane < width; ++lane)
            rest[lane] = make_mux(subtract, difference[lane], rest[lane]);
    }
    auto result = remainder ? std::move(rest) : std::move(quotient);
    if (is_signed)
        conditional_negate(result, remainder ? dividend_sign : make_xor(dividend_sign, divisor_sign));
    return result;
}

std::vector<Literal> TirBitBlaster::encode_bit_vector_function(const lowering::TypedExpression& expression) {
    const bool count = expression.value == "$countones";
    if (!frontend::is_bit_vector_assertion_function(expression.value) ||
        expression.operands.size() != 1 || expression.width != (count ? 32U : 1U) ||
        expression.is_signed != count) {
        fail(expression, "malformed bit-vector function");
    }
    const auto bits = encode(expression.operands.front());
    if (count) {
        const auto count_bits = [&](const auto& self, std::size_t first, std::size_t length) -> std::vector<Literal> {
            if (length == 1) return {bits[first]};
            std::size_t result_width = 1;
            for (auto remaining = length; remaining > 1; remaining >>= 1) ++result_width;
            const auto left_length = length / 2;
            auto lhs = extend_bits(self(self, first, left_length), result_width, false);
            auto rhs = extend_bits(self(self, first + left_length, length - left_length), result_width, false);
            return add_equal_width(lhs, rhs, false);
        };
        return extend_bits(count_bits(count_bits, 0, bits.size()), expression.width, false);
    }
    auto seen = constant(false);
    auto multiple = seen;
    for (const auto bit : bits) {
        multiple = make_or(multiple, make_and(seen, bit));
        seen = make_or(seen, bit);
    }
    const auto at_most_one = static_cast<Literal>(-multiple);
    return {expression.value == "$onehot" ? make_and(seen, at_most_one) : at_most_one};
}

void TirBitBlaster::constrain_unsigned_sum(const lowering::TypedExpression& expression,
                                          const std::vector<Literal>& bits) {
    if (expression.kind != "binary" || expression.value != "+" ||
        expression.width < 2 || expression.width > 32 || expression.width != bits.size()) return;
    const auto max_for = [](std::uint64_t width) { return (std::uint64_t{1} << width) - 1; };
    unsigned remaining_nodes = 1024;
    const auto upper_bound = [&](const auto& self, const lowering::TypedExpression& node,
                                 unsigned depth) -> std::uint64_t {
        const auto ceiling = max_for(node.width);
        if (node.is_signed || depth == 64 || remaining_nodes == 0) return ceiling;
        --remaining_nodes;
        if (node.kind == "literal" || node.kind == "constant")
            return try_constant_value(node).value_or(ceiling);
        const bool add = node.kind == "binary" && node.value == "+" && node.operands.size() == 2;
        const bool choose = node.kind == "conditional" && node.operands.size() == 3;
        if (!add && !choose) return ceiling;
        const auto& left = node.operands[choose ? 1 : 0];
        const auto& right = node.operands[choose ? 2 : 1];
        if (left.width == 0 || right.width == 0 || left.width > node.width || right.width > node.width ||
            left.is_signed || right.is_signed) return ceiling;
        const auto lhs = self(self, left, depth + 1);
        const auto rhs = self(self, right, depth + 1);
        // If an addition may wrap, the declared word bound is still valid.
        return choose ? std::max(lhs, rhs) : std::min(ceiling, lhs + rhs);
    };
    const auto upper = upper_bound(upper_bound, expression, 0);
    if (upper >= max_for(expression.width)) return;
    std::vector<Literal> limit;
    limit.reserve(bits.size());
    for (std::size_t bit = 0; bit < bits.size(); ++bit) limit.push_back(constant((upper >> bit) & 1U));
    solver_.add_clause({-compare_less(limit, bits, false)});
}

std::vector<Literal> TirBitBlaster::encode_binary(
    const lowering::TypedExpression& expression) {
    if (expression.operands.size() != 2) fail(expression, "binary node must have two operands");
    const auto& left_expression = expression.operands[0];
    const auto& right_expression = expression.operands[1];
    const auto left = encode(left_expression);
    const auto right = encode(right_expression);
    if (expression.value == "&&" || expression.value == "||") {
        const auto left_truth = reduce_or(left);
        const auto right_truth = reduce_or(right);
        const auto value = expression.value == "&&"
            ? make_and(left_truth, right_truth)
            : make_or(left_truth, right_truth);
        if (expression.width != 1) fail(expression, "logical operator result must be one bit");
        return {value};
    }
    if (frontend::is_shift_operator(expression.value)) {
        if (expression.width != left.size()) {
            fail(expression, "shift result width must equal the left operand width");
        }
        const bool arithmetic_operator = expression.value == ">>>";
        const bool arithmetic_right = arithmetic_operator && left_expression.is_signed;
        const bool left_shift = expression.value.front() == '<';
        const bool allow_runtime_count = arithmetic_operator || runtime_logical_shifts_;
        const auto amount = try_constant_value(right_expression);
        if (!amount) {
            if (allow_runtime_count) {
                // Multiplex the power-of-two shifts, then handle counts beyond the word width.
                auto result = left;
                const auto fill = arithmetic_right ? left.back() : constant(false);
                std::size_t stage = 0;
                for (std::size_t distance = 1; distance < left.size() && stage < right.size();
                     distance *= 2, ++stage) {
                    for (std::size_t index = 0; index < result.size(); ++index) {
                        const auto bit = left_shift ? result.size() - 1 - index : index;
                        const auto shifted = left_shift
                            ? (bit >= distance ? result[bit - distance] : fill)
                            : (bit + distance < result.size() ? result[bit + distance] : fill);
                        result[bit] = make_mux(right[stage], shifted, result[bit]);
                    }
                }
                if (stage < right.size()) {
                    auto overflow = right[stage++];
                    for (; stage < right.size(); ++stage) overflow = make_or(overflow, right[stage]);
                    for (auto& bit : result) bit = make_mux(overflow, fill, bit);
                }
                return result;
            }
            throw BitBlastError(expression.location,
                "Phase 0 supports only compile-time constant shift distances", true);
        }
        if (!allow_runtime_count && right_expression.is_signed && right_expression.width != 0 &&
            ((*amount >> (right_expression.width - 1)) & 1U) != 0) {
            throw BitBlastError(expression.location,
                "negative constant shift distances are unsupported", true);
        }
        std::vector<Literal> result(left.size(), constant(false));
        if (*amount >= left.size()) {
            if (arithmetic_right && !left.empty()) {
                std::fill(result.begin(), result.end(), left.back());
            }
            return result;
        }
        const auto shift = static_cast<std::size_t>(*amount);
        for (std::size_t bit = 0; bit < left.size(); ++bit) {
            if (left_shift) {
                if (bit >= shift) result[bit] = left[bit - shift];
            } else if (bit + shift < left.size()) {
                result[bit] = left[bit + shift];
            } else if (arithmetic_right) {
                result[bit] = left.back();
            }
        }
        return result;
    }
    if (expression.value == "**") {
        const auto width = left.size();
        if (expression.width != width || right.empty()) fail(expression, "invalid integral power width");
        auto result = std::vector<Literal>(width, constant(false));
        result.front() = constant(true);
        auto factor = left;
        const auto stages = right.size() - (right_expression.is_signed ? 1 : 0);
        // Consume the exponent bits without changing the base's context width.
        for (std::size_t bit = 0; bit < stages; ++bit) {
            if (known_value(right[bit]) != false) {
                const auto multiplied = multiply_equal_width(result, factor);
                for (std::size_t lane = 0; lane < width; ++lane)
                    result[lane] = make_mux(right[bit], multiplied[lane], result[lane]);
            }
            if (bit + 1 < stages) factor = multiply_equal_width(factor, factor);
        }
        if (right_expression.is_signed) {
            auto one = left.front();
            for (std::size_t bit = 1; bit < width; ++bit)
                one = make_and(one, static_cast<Literal>(-left[bit]));
            const auto minus_one = expression.is_signed ? reduce_and(left) : constant(false);
            const auto negative_fill = make_and(minus_one, right.front());
            result.front() = make_mux(right.back(), make_or(one, minus_one), result.front());
            for (std::size_t bit = 1; bit < width; ++bit)
                result[bit] = make_mux(right.back(), negative_fill, result[bit]);
        }
        return result;
    }
    if (expression.value == "+" || expression.value == "-" || expression.value == "*" ||
        expression.value == "/" || expression.value == "%") {
        const auto result_width = std::max(left.size(), right.size());
        if (expression.width != result_width) {
            fail(expression, "arithmetic result width must equal the maximum operand width in this subset");
        }
        const bool signed_arithmetic =
            left_expression.is_signed && right_expression.is_signed;
        auto extend = [this, result_width, signed_arithmetic](
                          std::vector<Literal> bits) {
            const auto fill = signed_arithmetic && !bits.empty()
                ? bits.back() : constant(false);
            bits.resize(result_width, fill);
            return bits;
        };
        auto lhs = extend(left);
        auto rhs = extend(right);
        if (expression.value == "*") {
            return lhs <= rhs ? multiply_equal_width(lhs, rhs) : multiply_equal_width(rhs, lhs);
        }
        if (expression.value == "/" || expression.value == "%") {
            return divide_equal_width(std::move(lhs), std::move(rhs), signed_arithmetic, expression.value == "%");
        }
        return add_equal_width(lhs, rhs, expression.value == "-");
    }
    if (expression.value == "<" || expression.value == "<=" ||
        expression.value == ">" || expression.value == ">=") {
        if (expression.width != 1) fail(expression, "relational operator result must be one bit");
        const bool signed_comparison =
            left_expression.is_signed && right_expression.is_signed;
        const auto comparison_width = std::max(left.size(), right.size());
        const auto extended_left = extend_bits(left, comparison_width,
                                               signed_comparison);
        const auto extended_right = extend_bits(right, comparison_width,
                                                signed_comparison);
        const auto less = compare_less(extended_left, extended_right,
                                       signed_comparison);
        const auto greater = compare_less(extended_right, extended_left,
                                          signed_comparison);
        const auto equal = static_cast<Literal>(-make_xor(less, greater));
        if (expression.value == "<") return {less};
        if (expression.value == "<=") return {make_or(less, equal)};
        if (expression.value == ">") return {greater};
        return {make_or(greater, equal)};
    }
    if (expression.value == "==" || expression.value == "!=" ||
        expression.value == "===" || expression.value == "!==") {
        const bool signed_equality =
            left_expression.is_signed && right_expression.is_signed;
        const auto comparison_width = std::max(left.size(), right.size());
        const auto extended_left = extend_bits(left, comparison_width,
                                               signed_equality);
        const auto extended_right = extend_bits(right, comparison_width,
                                                signed_equality);
        const auto equal = equal_bits(extended_left, extended_right);
        if (expression.width != 1) fail(expression, "equality operator result must be one bit");
        return {expression.value == "==" || expression.value == "==="
            ? equal : static_cast<Literal>(-equal)};
    }
    const auto result_width = std::max(left.size(), right.size());
    if (expression.width != result_width) {
        fail(expression, "bitwise result width must equal the maximum operand width");
    }
    const bool signed_bitwise =
        left_expression.is_signed && right_expression.is_signed;
    const auto extended_left = extend_bits(left, result_width, signed_bitwise);
    const auto extended_right = extend_bits(right, result_width, signed_bitwise);
    std::vector<Literal> result;
    result.reserve(result_width);
    for (std::size_t index = 0; index < result_width; ++index) {
        if (expression.value == "&") result.push_back(make_and(extended_left[index], extended_right[index]));
        else if (expression.value == "|" ) result.push_back(make_or(extended_left[index], extended_right[index]));
        else if (expression.value == "^") result.push_back(make_xor(extended_left[index], extended_right[index]));
        else if (expression.value == "~^" || expression.value == "^~") {
            result.push_back(static_cast<Literal>(-make_xor(extended_left[index], extended_right[index])));
        } else {
            fail(expression, "unsupported binary operator for the current SAT bit-blast subset");
        }
    }
    return result;
}

std::vector<Literal> TirBitBlaster::encode_conditional(
    const lowering::TypedExpression& expression) {
    if (expression.operands.size() != 3) {
        fail(expression, "conditional node must have condition and two branches");
    }
    const auto condition = reduce_or(encode(expression.operands[0]));
    const auto when_true = encode(expression.operands[1]);
    const auto when_false = encode(expression.operands[2]);
    const auto result_width = std::max(when_true.size(), when_false.size());
    if (expression.width != result_width) {
        fail(expression, "conditional result width must equal the maximum branch width");
    }
    const bool signed_branches =
        expression.operands[1].is_signed && expression.operands[2].is_signed;
    const auto extended_true = extend_bits(when_true, result_width, signed_branches);
    const auto extended_false = extend_bits(when_false, result_width, signed_branches);
    std::vector<Literal> result;
    result.reserve(result_width);
    for (std::size_t index = 0; index < result_width; ++index) {
        result.push_back(make_mux(condition, extended_true[index], extended_false[index]));
    }
    return result;
}

std::vector<Literal> TirBitBlaster::encode_concatenation(
    const lowering::TypedExpression& expression) {
    std::vector<Literal> result;
    for (auto operand = expression.operands.rbegin();
         operand != expression.operands.rend(); ++operand) {
        const auto bits = encode(*operand);
        result.insert(result.end(), bits.begin(), bits.end());
    }
    if (result.size() != expression.width) {
        fail(expression, "concatenation width does not match its operands");
    }
    return result;
}

std::vector<Literal> TirBitBlaster::encode_casez_match(
    const lowering::TypedExpression& expression) {
    if (expression.operands.size() != 3 || expression.width != 1) {
        fail(expression, "casez_match must contain selector, pattern, mask, and one-bit result");
    }
    const auto selector = encode(expression.operands[0]);
    const auto pattern = encode(expression.operands[1]);
    const auto mask = encode(expression.operands[2]);
    if (selector.size() != pattern.size() || selector.size() != mask.size()) {
        fail(expression, "casez selector, pattern, and mask widths must match");
    }
    std::vector<Literal> constrained_bits;
    constrained_bits.reserve(selector.size());
    for (std::size_t index = 0; index < selector.size(); ++index) {
        const auto equal = static_cast<Literal>(-make_xor(selector[index], pattern[index]));
        constrained_bits.push_back(make_or(static_cast<Literal>(-mask[index]), equal));
    }
    return {reduce_and(constrained_bits)};
}

std::vector<Literal> TirBitBlaster::encode(
    const lowering::TypedExpression& expression) {
    if (expression.width == 0 || expression.width > kMaximumBitBlastWidth) {
        fail(expression, "expression width is outside the CNF bit-blast limit");
    }
    if (expression.kind == "signal" || expression.kind == "history_ref") {
        return signal_bits(expression);
    }
    if (expression.kind == "literal" || expression.kind == "constant") {
        return encode_literal(expression);
    }
    if (expression.kind == "assignment_resize") {
        if (expression.operands.size() != 1) {
            fail(expression, "assignment-resize node must have one operand");
        }
        auto result = encode(expression.operands.front());
        return extend_bits(std::move(result),
            static_cast<std::size_t>(expression.width),
            expression.operands.front().is_signed);
    }
    if (expression.kind == "unary") {
        if (expression.value == "+") {
            if (expression.operands.size() != 1) {
                fail(expression, "unary node must have one operand");
            }
            auto result = encode(expression.operands.front());
            if (result.size() != expression.width) {
                fail(expression, "unary plus width mismatch");
            }
            return result;
        }
        if (expression.value == "~" && expression.width > 1) {
            if (expression.operands.size() != 1) fail(expression, "unary node must have one operand");
            auto result = encode(expression.operands.front());
            if (result.size() != expression.width) fail(expression, "bitwise-not width mismatch");
            for (auto& bit : result) bit = static_cast<Literal>(-bit);
            return result;
        }
        if (expression.value == "-") {
            if (expression.operands.size() != 1) {
                fail(expression, "unary node must have one operand");
            }
            auto operand = encode(expression.operands.front());
            if (operand.size() != expression.width) {
                fail(expression, "unary minus width mismatch");
            }
            auto carry = constant(true);
            std::vector<Literal> result;
            result.reserve(operand.size());
            for (const auto bit : operand) {
                const auto inverted = static_cast<Literal>(-bit);
                result.push_back(make_xor(inverted, carry));
                carry = make_and(inverted, carry);
            }
            return result;
        }
        return {encode_unary(expression)};
    }
    if (expression.kind == "binary") return encode_binary(expression);
    if (expression.kind == "bit_vector_function") return encode_bit_vector_function(expression);
    if (expression.kind == "conditional") return encode_conditional(expression);
    if (expression.kind == "concatenation") return encode_concatenation(expression);
    if (expression.kind == "packed_element") {
        if (expression.operands.size() != 2 ||
            (expression.value != "ascending" && expression.value != "descending" && expression.value != "offset")) {
            fail(expression, "packed element requires storage, selector, and range direction");
        }
        const auto& storage = expression.operands[0];
        const auto& selector = expression.operands[1];
        if (selector.is_signed || selector.width == 0 || selector.width > 12 ||
            storage.width % expression.width != 0) {
            fail(expression, "packed element selector or storage width is invalid");
        }
        const auto capacity = std::uint64_t{1} << selector.width;
        const auto count = storage.width / expression.width;
        if (count > capacity || (expression.value == "offset" ? count <= capacity / 2 : count != capacity)) {
            fail(expression, "packed element selector does not fit the lane table");
        }
        auto lanes = encode(storage);
        const auto index = encode(selector);
        const auto stride = static_cast<std::size_t>(expression.width);
        for (auto bit : index) {
            if (expression.value == "ascending") bit = static_cast<Literal>(-bit);
            const auto incoming_groups = lanes.size() / stride;
            const auto outgoing_groups = (incoming_groups + 1) / 2;
            for (std::size_t group = 0; group < outgoing_groups; ++group) {
                const bool has_high = 2 * group + 1 < incoming_groups;
                for (std::size_t lane = 0; lane < stride; ++lane) {
                    const auto low = 2 * group * stride + lane;
                    const auto high = has_high ? lanes[low + stride] : constant(false);
                    lanes[group * stride + lane] = make_mux(bit, high, lanes[low]);
                }
            }
            lanes.resize(outgoing_groups * stride);
        }
        return lanes;
    }
    if (expression.kind == "select") {
        if (expression.operands.size() != 2) {
            fail(expression, "normalized select node must contain a vector and source bit offset");
        }
        const auto source = encode(expression.operands[0]);
        const auto& offset_expression = expression.operands[1];
        const auto offset = try_constant_value(offset_expression);
        if (!offset || (offset_expression.is_signed &&
            ((*offset >> (offset_expression.width - 1)) & 1U) != 0)) {
            fail(expression, "select source bit offset must be a nonnegative compile-time constant");
        }
        if (expression.value == "bit") {
            if (expression.width != 1 || *offset >= source.size()) {
                fail(expression, "bit-select offset or result width is invalid");
            }
            return {source[static_cast<std::size_t>(*offset)]};
        }
        if (expression.value == "part") {
            if (*offset > source.size() ||
                expression.width > source.size() - static_cast<std::size_t>(*offset)) {
                fail(expression, "part-select offset/width exceeds its packed vector");
            }
            std::vector<Literal> result;
            result.reserve(static_cast<std::size_t>(expression.width));
            for (std::uint64_t bit = 0; bit < expression.width; ++bit) {
                result.push_back(source[static_cast<std::size_t>(*offset + bit)]);
            }
            return result;
        }
        fail(expression, "unsupported select kind in normalized T-IR");
    }
    if (expression.kind == "casez_match") return encode_casez_match(expression);
    fail(expression, "T-IR expression kind is outside the current SAT bit-blast subset: " +
                     expression.kind);
}

std::vector<Literal> TirBitBlaster::encode_bits(
    const lowering::TypedExpression& expression) {
    return encode(expression);
}

const std::vector<Literal>& TirBitBlaster::encode_signal(
    const std::string& name, std::uint64_t width, bool is_signed,
    frontend::SourceLocation location, const std::vector<bool>* allocation_mask) {
    if (allocation_mask) {
        if (allocation_mask->size() != width || retained_values_only_ || signal_variables_.count(name))
            throw std::logic_error("projected allocation requires a fresh signal and a width-matched mask");
        solver_.preflight_memory(width * sizeof(Literal));
        const auto zero = constant(false);
        std::vector<Literal> bits;
        bits.reserve(width);
        for (const bool keep : *allocation_mask)
            bits.push_back(keep ? static_cast<Literal>(solver_.new_variable()) : zero);
        return signal_variables_.emplace(name, std::move(bits)).first->second;
    }
    const lowering::TypedExpression signal{
        "signal", name, width, is_signed, std::move(location), {}};
    return signal_bits(signal);
}

void TirBitBlaster::bind_binary_input(const std::string& name, bool value) {
    bind_combinational_signal(name, {constant(value)});
}

void TirBitBlaster::bind_packed_input(const std::string& name, const lowering::PackedValue& value) {
    std::vector<Literal> bits;
    bits.reserve(value.width());
    for (std::size_t bit = 0; bit < value.width(); ++bit)
        bits.push_back(constant(value.bit(bit)));
    bind_combinational_signal(name, std::move(bits));
}

void TirBitBlaster::bind_packed_input(const std::string& name, const lowering::PackedValue& value,
                                    const std::vector<bool>& fixed_bits) {
    if (fixed_bits.empty()) {
        bind_packed_input(name, value);
        return;
    }
    if (fixed_bits.size() != value.width() || retained_values_only_ || signal_variables_.count(name))
        throw std::logic_error("masked binding requires a fresh signal and a width-matched mask");
    solver_.preflight_memory(value.width() * sizeof(Literal));
    std::vector<Literal> bits;
    bits.reserve(value.width());
    for (std::size_t bit = 0; bit < value.width(); ++bit) {
        bits.push_back(fixed_bits[bit] ? constant(value.bit(bit)) : static_cast<Literal>(solver_.new_variable()));
    }
    bind_combinational_signal(name, std::move(bits));
}

void TirBitBlaster::bind_combinational_signal(const std::string& name, std::vector<Literal> bits) {
    signal_variables_.insert_or_assign(name, std::move(bits));
}

void TirBitBlaster::release_gate_caches() {
    decltype(and_gates_){}.swap(and_gates_);
    decltype(xor_gates_){}.swap(xor_gates_);
    decltype(xor_operands_){}.swap(xor_operands_);
    decltype(mux_gates_){}.swap(mux_gates_);
}

void TirBitBlaster::retain_signal_values(const std::unordered_set<std::string_view>& names) {
    for (auto it = signal_variables_.begin(); it != signal_variables_.end();) {
        if (names.count(it->first)) ++it;
        else it = signal_variables_.erase(it);
    }
    retained_values_only_ = true;
}

Literal TirBitBlaster::encode_predicate(
    const lowering::TypedExpression& expression) {
    const auto bits = encode(expression);
    if (expression.width != 1 || bits.size() != 1) {
        fail(expression, "property predicate must be exactly one bit");
    }
    return bits.front();
}

void TirBitBlaster::require_true(const lowering::TypedExpression& expression) {
    solver_.add_clause({encode_predicate(expression)});
}

void TirBitBlaster::require_false(const lowering::TypedExpression& expression) {
    solver_.add_clause({static_cast<Literal>(-encode_predicate(expression))});
}

} // namespace q3a::sat
