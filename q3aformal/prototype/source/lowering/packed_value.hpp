#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace q3a::lowering {

// Bit zero is the least significant bit. Store single-word values inline.
class PackedValue {
public:
    static constexpr std::size_t max_width = 8192;
    static constexpr std::size_t max_storage_width = 32768;

    PackedValue(std::uint64_t value = 0) : PackedValue(64, value) {}

    PackedValue(std::size_t width, std::uint64_t low)
        : width_(checked_width(width)), low_(low), upper_((width_ - 1) / 64, 0) {
        word(upper_.size()) &= high_mask();
    }

    static PackedValue from_signed(std::size_t width, std::int64_t value) {
        PackedValue result(width, static_cast<std::uint64_t>(value));
        if (value < 0) {
            std::fill(result.upper_.begin(), result.upper_.end(), ~std::uint64_t{0});
            result.word(result.upper_.size()) &= result.high_mask();
        }
        return result;
    }

    static PackedValue all_ones(std::size_t width) {
        return from_signed(width, -1);
    }

    static PackedValue parse_unsigned(std::size_t width, std::string_view digits, unsigned base) {
        if (digits.empty() || (base != 2 && base != 8 && base != 10 && base != 16)) {
            throw std::invalid_argument("empty numeric literal or unsupported radix");
        }
        PackedValue result(width, 0);
        for (const auto digit : digits) {
            auto carry = static_cast<std::uint64_t>(digit_value(digit));
            if (carry >= base) throw std::invalid_argument("unsupported numeric literal");
            for (std::size_t index = 0; index <= result.upper_.size(); ++index) {
                auto& limb = result.word(index);
                // Split the multiply-add into 32-bit halves for portable carry propagation.
                const auto low = (limb & 0xFFFFFFFFULL) * base + carry;
                const auto high = (limb >> 32) * base + (low >> 32);
                limb = (high << 32) | (low & 0xFFFFFFFFULL);
                carry = high >> 32;
            }
            if (carry != 0 || (result.word(result.upper_.size()) & ~result.high_mask()) != 0) {
                throw std::invalid_argument("out-of-range numeric literal");
            }
        }
        return result;
    }

    bool bit(std::size_t position) const {
        if (position >= width_) throw std::out_of_range("packed bit outside its width");
        const auto limb = position / 64;
        const auto value = limb == 0 ? low_ : upper_[limb - 1];
        return (value & (std::uint64_t{1} << (position % 64))) != 0;
    }

    void set_bit(std::size_t position) {
        if (position >= width_) throw std::out_of_range("packed bit outside its width");
        word(position / 64) |= std::uint64_t{1} << (position % 64);
    }

    std::size_t width() const noexcept { return width_; }

    std::uint64_t limb(std::size_t index) const noexcept {
        return index == 0 ? low_ : index <= upper_.size() ? upper_[index - 1] : 0;
    }

    bool fits(std::size_t width) const noexcept {
        if (width >= width_) return true;
        const auto index = width / 64;
        if ((limb(index) >> (width % 64)) != 0) return false;
        for (auto i = index + 1; i <= upper_.size(); ++i) {
            if (limb(i) != 0) return false;
        }
        return true;
    }

    bool any() const noexcept { return !fits(0); }

    std::uint64_t to_uint64() const {
        if (!fits(64)) throw std::overflow_error("packed value exceeds an unsigned 64-bit word");
        return low_;
    }

    std::string binary(std::size_t width) const {
        if (!fits(width)) throw std::overflow_error("packed value exceeds its binary field width");
        std::string bits(checked_width(width), '0');
        for (std::size_t i = 0; i < std::min(width, width_); ++i) {
            if (bit(i)) bits[width - i - 1] = '1';
        }
        return bits;
    }

    std::string hex() const {
        static constexpr char digits[] = "0123456789abcdef";
        std::string result;
        for (std::size_t nibble = (width_ + 3) / 4; nibble > 0; --nibble) {
            const auto position = (nibble - 1) * 4;
            const auto value = (limb(position / 64) >> (position % 64)) & 15U;
            if (value != 0 || !result.empty()) result += digits[value];
        }
        return result.empty() ? "0" : result;
    }

    std::string decimal() const {
        if (fits(64)) return std::to_string(low_);
        constexpr std::uint64_t base = 1000000000;
        std::vector<std::uint32_t> digits(1, 0);
        for (auto position = width_; position > 0; --position) {
            auto carry = static_cast<std::uint64_t>(bit(position - 1));
            for (auto& digit : digits) {
                const auto next = digit * std::uint64_t{2} + carry;
                digit = static_cast<std::uint32_t>(next % base);
                carry = next / base;
            }
            if (carry) digits.push_back(static_cast<std::uint32_t>(carry));
        }
        auto result = std::to_string(digits.back());
        for (auto i = digits.size() - 1; i > 0; --i) {
            const auto group = std::to_string(digits[i - 1]);
            result.append(9 - group.size(), '0');
            result += group;
        }
        return result;
    }

    template <typename Read>
    static PackedValue from_limbs(std::size_t width, Read read) {
        PackedValue result(width, 0);
        for (std::size_t i = 0; i <= result.upper_.size(); ++i) result.word(i) = read(i);
        if ((result.limb(result.upper_.size()) & ~result.high_mask()) != 0) {
            throw std::invalid_argument("packed limb padding exceeds its width");
        }
        return result;
    }

    PackedValue resized(std::size_t width, bool sign_extend = false) const {
        if (width == width_) return *this;
        const bool fill = sign_extend && bit(width_ - 1);
        PackedValue result(width, 0);
        for (std::size_t i = 0; i <= result.upper_.size(); ++i) {
            result.word(i) = i <= upper_.size() ? limb(i) : (fill ? ~std::uint64_t{0} : 0);
        }
        if (fill && width > width_) result.word(upper_.size()) |= ~high_mask();
        result.trim();
        return result;
    }

    PackedValue slice(std::size_t offset, std::size_t width) const {
        if (offset > width_ || width > width_ - offset) throw std::out_of_range("packed slice outside its width");
        PackedValue result(width, 0);
        const auto shift = offset % 64;
        for (std::size_t i = 0; i <= result.upper_.size(); ++i) {
            const auto from = i + offset / 64;
            result.word(i) = limb(from) >> shift;
            if (shift) result.word(i) |= limb(from + 1) << (64 - shift);
        }
        result.trim();
        return result;
    }

    PackedValue shifted(std::size_t distance, bool left, bool sign_fill = false) const {
        if (distance == 0) return *this;
        if (distance >= width_) return sign_fill ? all_ones(width_) : PackedValue(width_, 0);
        PackedValue result(width_, 0);
        const auto displacement = distance / 64;
        const auto shift = distance % 64;
        const auto extended = [&](std::size_t i) {
            if (!sign_fill || i < upper_.size()) return limb(i);
            return i == upper_.size() ? limb(i) | ~high_mask() : ~std::uint64_t{0};
        };
        for (std::size_t i = 0; i <= upper_.size(); ++i) {
            if (left) {
                if (i < displacement) continue;
                const auto from = i - displacement;
                result.word(i) = limb(from) << shift;
                if (shift && from) result.word(i) |= limb(from - 1) >> (64 - shift);
            } else {
                const auto from = i + displacement;
                result.word(i) = extended(from) >> shift;
                if (shift) result.word(i) |= extended(from + 1) << (64 - shift);
            }
        }
        result.trim();
        return result;
    }

    std::size_t count_ones() const noexcept {
        std::size_t count = 0;
        for (std::size_t i = 0; i <= upper_.size(); ++i) {
            for (auto bits = limb(i); bits != 0; bits &= bits - 1) ++count;
        }
        return count;
    }

    bool reduce(std::string_view op) const noexcept {
        const bool inverted = op.front() == '~' || op == "^~";
        const auto kind = op[op.front() == '~' ? 1 : 0];
        const bool result = kind == '|' ? any() : kind == '&' ? count_ones() == width_ : count_ones() % 2 != 0;
        return result != inverted;
    }

    bool operator==(const PackedValue& other) const noexcept { return compare(other) == 0; }
    bool operator!=(const PackedValue& other) const noexcept { return compare(other) != 0; }

    int compare(const PackedValue& other, bool signed_values = false) const noexcept {
        if (signed_values && width_ == other.width_) {
            const bool negative = bit(width_ - 1);
            if (negative != other.bit(width_ - 1)) return negative ? -1 : 1;
        }
        for (auto i = std::max(upper_.size(), other.upper_.size()) + 1; i > 0; --i) {
            const auto a = limb(i - 1), b = other.limb(i - 1);
            if (a != b) return a < b ? -1 : 1;
        }
        return 0;
    }

    PackedValue operator~() const {
        PackedValue result(width_, 0);
        for (std::size_t i = 0; i <= upper_.size(); ++i) result.word(i) = ~limb(i);
        result.trim();
        return result;
    }

    PackedValue operator&(const PackedValue& other) const { return bitwise(other, [](auto a, auto b) { return a & b; }); }
    PackedValue operator|(const PackedValue& other) const { return bitwise(other, [](auto a, auto b) { return a | b; }); }
    PackedValue operator^(const PackedValue& other) const { return bitwise(other, [](auto a, auto b) { return a ^ b; }); }

    PackedValue add(const PackedValue& other, bool subtract = false) const {
        PackedValue result(std::max(width_, other.width_), 0);
        bool carry = subtract;
        for (std::size_t i = 0; i <= result.upper_.size(); ++i) {
            const auto a = limb(i);
            const auto b = subtract ? ~other.limb(i) : other.limb(i);
            const auto sum = a + b;
            const auto next = sum + static_cast<std::uint64_t>(carry);
            carry = sum < a || next < sum;
            result.word(i) = next;
        }
        result.trim();
        return result;
    }

    PackedValue multiply(const PackedValue& other) const {
        if (width_ <= 64) return PackedValue(width_, low_ * other.low_);
        PackedValue result(width_, 0);
        for (std::size_t i = 0; i < std::min(width_, other.width_); ++i) {
            if (other.bit(i)) result = result.add(shifted(i, true));
        }
        return result;
    }

    PackedValue quotient_or_remainder(const PackedValue& divisor, bool remainder,
                                      bool signed_values) const {
        if (!divisor.any()) throw std::domain_error("division by zero");
        const PackedValue zero(width_, 0);
        const bool negative_a = signed_values && bit(width_ - 1);
        const bool negative_b = signed_values && divisor.bit(divisor.width_ - 1);
        auto a = negative_a ? zero.add(*this, true) : *this;
        const auto b = negative_b ? zero.add(divisor, true) : divisor;
        PackedValue quotient(width_, 0);
        if (a.fits(64) && b.fits(64)) {
            quotient = PackedValue(width_, a.low_ / b.low_);
            a = PackedValue(width_, a.low_ % b.low_);
        } else {
            for (auto i = width_; i > 0; --i) {
                const auto offset = i - 1;
                if (a.shifted(offset, false).compare(b) >= 0) {
                    a = a.add(b.shifted(offset, true), true);
                    quotient.set_bit(offset);
                }
            }
        }
        if (remainder) return negative_a ? zero.add(a, true) : a;
        return negative_a != negative_b ? zero.add(quotient, true) : quotient;
    }

private:
    void trim() { word(upper_.size()) &= high_mask(); }

    template <typename Operation>
    PackedValue bitwise(const PackedValue& other, Operation operation) const {
        PackedValue result(std::max(width_, other.width_), 0);
        for (std::size_t i = 0; i <= result.upper_.size(); ++i) {
            result.word(i) = operation(limb(i), other.limb(i));
        }
        return result;
    }
    static std::size_t checked_width(std::size_t width) {
        if (width == 0 || width > max_storage_width) throw std::invalid_argument("packed value width outside profile limit");
        return width;
    }

    static unsigned digit_value(char digit) {
        if (digit >= '0' && digit <= '9') return static_cast<unsigned>(digit - '0');
        if (digit >= 'a' && digit <= 'f') return static_cast<unsigned>(digit - 'a') + 10;
        if (digit >= 'A' && digit <= 'F') return static_cast<unsigned>(digit - 'A') + 10;
        throw std::invalid_argument("unsupported numeric literal digit");
    }

    std::uint64_t& word(std::size_t index) {
        return index == 0 ? low_ : upper_[index - 1];
    }

    std::uint64_t high_mask() const {
        return ~std::uint64_t{0} >> ((64 - (width_ % 64)) % 64);
    }

    std::size_t width_;
    std::uint64_t low_;
    std::vector<std::uint64_t> upper_;
};

inline std::size_t ceiling_log2(const PackedValue& value) {
    if (!value.any()) return 0;
    const auto preceding = value.add(PackedValue(value.width(), 1), true);
    auto bit = preceding.width();
    while (bit && !preceding.bit(bit - 1)) --bit;
    return bit;
}

} // namespace q3a::lowering
