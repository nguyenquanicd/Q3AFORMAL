#include "word.hpp"

#include <limits>
#include <stdexcept>
#include <utility>

namespace q3a::four_state {
namespace {

using lowering::PackedValue;

unsigned checked_word_width(std::size_t width) {
    if (width == 0 || width > Word::max_width)
        throw std::invalid_argument("four-state word width is outside the packed profile");
    return static_cast<unsigned>(width);
}

PackedValue known_one(const Word& value) {
    return value.data() & ~value.meta();
}

PackedValue known_zero(const Word& value) {
    return value.mask() & ~(value.data() | value.meta());
}

unsigned common_width(const Word& left, const Word& right) {
    if (left.width() != right.width()) throw std::invalid_argument("four-state operand widths differ");
    return left.width();
}

Logic invert(Logic value) {
    if (value == Logic::Zero) return Logic::One;
    if (value == Logic::One) return Logic::Zero;
    return Logic::X;
}

} // namespace

Word::Word(unsigned width, PackedValue meta, PackedValue data)
    : Word(StorageTag{}, checked_word_width(width), std::move(meta), std::move(data)) {}

Word Word::storage(unsigned width, PackedValue meta, PackedValue data) {
    if (width == 0 || width > PackedValue::max_storage_width)
        throw std::invalid_argument("four-state storage width is outside the array profile");
    return Word(StorageTag{}, width, std::move(meta), std::move(data));
}

Word::Word(StorageTag, unsigned width, PackedValue meta, PackedValue data)
    : width_(width),
      meta_(meta.width() == width_ ? std::move(meta) : meta.resized(width_)),
      data_(data.width() == width_ ? std::move(data) : data.resized(width_)) {}

Word Word::parse(std::string_view bits) {
    const auto width = checked_word_width(bits.size());
    PackedValue meta(width, 0), data(width, 0);
    for (unsigned bit = 0; bit < width; ++bit) {
        switch (bits[width - 1 - bit]) {
        case '0': break;
        case '1': data.set_bit(bit); break;
        case 'X': case 'x': meta.set_bit(bit); break;
        case 'Z': case 'z': meta.set_bit(bit); data.set_bit(bit); break;
        default: throw std::invalid_argument("invalid four-state digit");
        }
    }
    return Word(width, std::move(meta), std::move(data));
}

std::string Word::bits() const {
    std::string result(width_, '0');
    for (unsigned bit = 0; bit < width_; ++bit) {
        const auto code = (static_cast<unsigned>(meta_.bit(bit)) << 1) | static_cast<unsigned>(data_.bit(bit));
        result[width_ - 1 - bit] = "01xz"[code];
    }
    return result;
}

Word Word::resized(unsigned width, bool sign_extend) const {
    checked_word_width(width);
    return Word(width, meta_.resized(width, sign_extend), data_.resized(width, sign_extend));
}

Word Word::slice(unsigned least_bit, unsigned width) const {
    if (width == 0 || least_bit >= width_ || width > width_ - least_bit)
        throw std::invalid_argument("four-state select is outside the word");
    return storage(width, meta_.slice(least_bit, width), data_.slice(least_bit, width));
}

Word concatenate(Word high, Word low) {
    const auto width = checked_word_width(high.width() + low.width());
    return Word(width, high.meta().resized(width).shifted(low.width(), true) | low.meta(),
                high.data().resized(width).shifted(low.width(), true) | low.data());
}

Word bit_not(Word value) {
    return Word(value.width(), value.meta(), known_zero(value));
}

Word bit_and(Word left, Word right) {
    const auto width = common_width(left, right);
    const auto ones = known_one(left) & known_one(right);
    const auto zeros = known_zero(left) | known_zero(right);
    return Word(width, ~(ones | zeros), ones);
}

Word bit_or(Word left, Word right) {
    const auto width = common_width(left, right);
    const auto ones = known_one(left) | known_one(right);
    const auto zeros = known_zero(left) & known_zero(right);
    return Word(width, ~(ones | zeros), ones);
}

Word bit_xor(Word left, Word right) {
    const auto width = common_width(left, right);
    const auto meta = left.meta() | right.meta();
    return Word(width, meta, (left.data() ^ right.data()) & ~meta);
}

Logic truth(Word value) {
    if (known_one(value) != 0) return Logic::One;
    return value.meta() != 0 ? Logic::X : Logic::Zero;
}

Logic logical_not(Word value) { return invert(truth(value)); }

Logic logical_and(Word left, Word right) {
    const auto a = truth(left);
    const auto b = truth(right);
    if (a == Logic::Zero || b == Logic::Zero) return Logic::Zero;
    return a == Logic::One && b == Logic::One ? Logic::One : Logic::X;
}

Logic logical_or(Word left, Word right) {
    const auto a = truth(left);
    const auto b = truth(right);
    if (a == Logic::One || b == Logic::One) return Logic::One;
    return a == Logic::Zero && b == Logic::Zero ? Logic::Zero : Logic::X;
}

Logic reduce_and(Word value) {
    if (known_zero(value) != 0) return Logic::Zero;
    return value.meta() != 0 ? Logic::X : Logic::One;
}

Logic reduce_or(Word value) { return truth(value); }

Logic reduce_xor(Word value) {
    if (value.meta() != 0) return Logic::X;
    return value.data().count_ones() % 2 ? Logic::One : Logic::Zero;
}

std::optional<std::int64_t> packed_index(Word value, bool signed_index) {
    if (value.meta() != 0) return std::nullopt;
    const auto& raw = value.data();
    if (signed_index && raw.bit(value.width() - 1)) {
        const auto inverted = ~raw;
        if (!inverted.fits(63)) return std::nullopt;
        return -1 - static_cast<std::int64_t>(inverted.to_uint64());
    }
    if (!raw.fits(63)) return std::nullopt;
    return static_cast<std::int64_t>(raw.to_uint64());
}

std::optional<std::int64_t> offset_packed_index(std::int64_t base, int delta) {
    using Limits = std::numeric_limits<std::int64_t>;
    if ((delta > 0 && base > Limits::max() - delta) || (delta < 0 && base < Limits::min() - delta)) {
        return std::nullopt;
    }
    return base + delta;
}

std::optional<std::int64_t> offset_packed_index(Word base, bool signed_index, int delta) {
    if (const auto signed_base = packed_index(base, signed_index)) return offset_packed_index(*signed_base, delta);
    if (base.meta() != 0 || (!signed_index && delta >= 0)) return std::nullopt;
    constexpr unsigned work_width = 66;
    const auto raw = base.data().resized(work_width, signed_index);
    if (base.width() > work_width && raw.resized(base.width(), signed_index) != base.data()) {
        return std::nullopt;
    }
    return packed_index(Word(work_width, 0, raw.add(PackedValue::from_signed(work_width, delta))), signed_index);
}

int indexed_result_delta(bool descending, bool upward, unsigned width, unsigned bit) {
    const int position = static_cast<int>(bit);
    const int span = static_cast<int>(width - 1);
    if (descending) return upward ? position : position - span;
    return upward ? span - position : -position;
}

Word shift(Word value, Word distance, Shift direction) {
    const auto width = value.width();
    if (distance.meta() != 0) return Word(width, value.mask(), 0);
    const auto count = distance.data().fits(64) ? distance.data().to_uint64() : width;
    const bool extend = direction == Shift::ArithmeticRight;
    if (count >= width) return extend ? value.slice(width - 1, 1).resized(width, true) : Word(width, 0, 0);
    if (direction == Shift::Left) return Word(width, value.meta().shifted(count, true), value.data().shifted(count, true));
    return value.slice(static_cast<unsigned>(count), width - static_cast<unsigned>(count)).resized(width, extend);
}

Word add_subtract(Word left, Word right, bool subtract) {
    const auto width = common_width(left, right);
    if (left.meta() != 0 || right.meta() != 0) return Word(width, left.mask(), 0);
    const auto data = left.data().add(right.data(), subtract);
    return Word(width, 0, data);
}

Word multiply(Word left, Word right) {
    const auto width = common_width(left, right);
    if (left.meta() != 0 || right.meta() != 0) return Word(width, left.mask(), 0);
    if (width <= 64) return Word(width, 0, left.data().to_uint64() * right.data().to_uint64());
    PackedValue product(width, 0);
    for (unsigned bit = 0; bit < width; ++bit) {
        if (right.data().bit(bit)) product = product.add(left.data().shifted(bit, true));
    }
    return Word(width, 0, std::move(product));
}

Word divide(Word left, Word right, bool signed_operands, bool take_remainder) {
    const auto width = common_width(left, right);
    if (left.meta() != 0 || right.meta() != 0 || right.data() == 0) {
        return Word(width, left.mask(), 0);
    }
    const bool left_negative = signed_operands && left.data().bit(width - 1);
    const bool right_negative = signed_operands && right.data().bit(width - 1);
    const PackedValue zero(width, 0);
    const auto dividend = left_negative ? zero.add(left.data(), true) : left.data();
    const auto divisor = right_negative ? zero.add(right.data(), true) : right.data();
    const bool negate = take_remainder ? left_negative : left_negative != right_negative;
    PackedValue result(width, 0);
    if (width <= 64) {
        const auto a = dividend.to_uint64(), b = divisor.to_uint64();
        result = PackedValue(width, take_remainder ? a % b : a / b);
    } else {
        PackedValue quotient(width, 0), remainder(width, 0);
        for (auto bit = width; bit > 0; --bit) {
            remainder = remainder.shifted(1, true);
            if (dividend.bit(bit - 1)) remainder.set_bit(0);
            if (remainder.compare(divisor) >= 0) {
                remainder = remainder.add(divisor, true);
                quotient.set_bit(bit - 1);
            }
        }
        result = take_remainder ? std::move(remainder) : std::move(quotient);
    }
    return Word(width, 0, negate ? zero.add(result, true) : std::move(result));
}

Logic less_than(Word left, Word right, bool signed_operands) {
    common_width(left, right);
    if (left.meta() != 0 || right.meta() != 0) return Logic::X;
    return left.data().compare(right.data(), signed_operands) < 0 ? Logic::One : Logic::Zero;
}

Logic equal(Word left, Word right) {
    common_width(left, right);
    const auto uncertain = left.meta() | right.meta();
    if (((left.data() ^ right.data()) & ~uncertain) != 0) return Logic::Zero;
    return uncertain == 0 ? Logic::One : Logic::X;
}

Logic wildcard_equal(Word left, Word right) {
    common_width(left, right);
    const auto required = right.mask() & ~right.meta();
    const auto differing = left.data() ^ right.data();
    if ((required & ~left.meta() & differing) != 0) return Logic::Zero;
    return (required & left.meta()) != 0 ? Logic::X : Logic::One;
}

bool case_match(Word left, Word right, CaseMode mode) {
    common_width(left, right);
    const auto diff = (left.meta() ^ right.meta()) | (left.data() ^ right.data());
    PackedValue ignored(left.width(), 0);
    switch (mode) {
    case CaseMode::Exact: break;
    case CaseMode::ZWildcard:
        ignored = (left.meta() & left.data()) | (right.meta() & right.data());
        break;
    case CaseMode::XZWildcard: ignored = left.meta() | right.meta(); break;
    }
    return (diff & ~ignored) == 0;
}

Word conditional(Word condition, Word when_true, Word when_false) {
    const auto width = common_width(when_true, when_false);
    switch (truth(condition)) {
    case Logic::Zero: return when_false;
    case Logic::One: return when_true;
    default:
        const auto ones = known_one(when_true) & known_one(when_false);
        const auto zeros = known_zero(when_true) & known_zero(when_false);
        return Word(width, ~(ones | zeros), ones);
    }
}

} // namespace q3a::four_state
