#pragma once

#include "packed_value.hpp"

namespace q3a::lowering {

struct UnsizedBasedLiteral {
    PackedValue bits;
    bool is_signed;
};

inline UnsizedBasedLiteral decode_unsized_based_literal(std::string_view text) {
    const bool is_signed = text.size() > 1 && (text[1] == 's' || text[1] == 'S');
    const std::size_t radix_index = is_signed ? 2 : 1;
    if (text.size() <= radix_index || text.front() != '\'') {
        throw std::invalid_argument("malformed unsized based literal");
    }
    const auto marker = text[radix_index];
    const unsigned base = marker == 'b' || marker == 'B' ? 2 : marker == 'o' || marker == 'O' ? 8 :
        marker == 'd' || marker == 'D' ? 10 : marker == 'h' || marker == 'H' ? 16 : 0;
    auto digits = std::string(text.substr(radix_index + 1));
    digits.erase(std::remove(digits.begin(), digits.end(), '_'), digits.end());
    if (digits.empty()) throw std::invalid_argument("unsized based literal has no digits");
    const auto first = digits.find_first_not_of('0');
    if (first == std::string::npos && base) return {PackedValue(32, 0), is_signed};
    if (first != std::string::npos) digits.erase(0, first);
    const std::size_t bits_per_digit = base == 2 ? 1 : base == 8 ? 3 : 4;
    const auto parse_width = std::min(PackedValue::max_width,
        std::max(std::size_t{32}, std::min(digits.size(), PackedValue::max_width) * bits_per_digit));
    const auto value = PackedValue::parse_unsigned(parse_width, digits, base);
    auto width = parse_width;
    while (width > 32 && !value.bit(width - 1)) --width;
    return {value.resized(width), is_signed};
}

} // namespace q3a::lowering
