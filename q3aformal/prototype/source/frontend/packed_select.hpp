#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace q3a::frontend {

using PackedBounds = std::pair<std::int64_t, std::int64_t>;

struct PackedDimension {
    PackedBounds bounds;
    bool signed_element = false;
};

inline std::uint64_t packed_extent(PackedBounds bounds) noexcept {
    const auto [left, right] = bounds;
    const auto first = static_cast<std::uint64_t>(left);
    const auto last = static_cast<std::uint64_t>(right);
    return (left >= right ? first - last : last - first) + 1;
}

inline bool is_fixed_array_query(std::string_view name) noexcept {
    return name == "$low" || name == "$high" || name == "$left" ||
        name == "$right" || name == "$size" || name == "$increment";
}

inline std::optional<std::int32_t> fixed_array_query(std::string_view name,
        const std::vector<PackedDimension>& dimensions, std::optional<PackedBounds> packed_bounds,
        std::int64_t dimension) noexcept {
    if (dimension < 1) return std::nullopt;
    if (!dimensions.empty()) {
        if (static_cast<std::uint64_t>(dimension) > dimensions.size()) return std::nullopt;
        packed_bounds = dimensions[static_cast<std::size_t>(dimension - 1)].bounds;
    } else if (dimension != 1 || !packed_bounds) {
        return std::nullopt;
    }
    const auto [left, right] = *packed_bounds;
    if (name == "$increment") return left >= right ? 1 : -1;
    if (name == "$size") {
        const auto extent = packed_extent(*packed_bounds);
        if (extent == 0 || extent > static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max()))
            return std::nullopt;
        return static_cast<std::int32_t>(extent);
    }
    const auto bound = name == "$left" ? left : name == "$right" ? right :
        name == "$low" ? std::min(left, right) : std::max(left, right);
    if (bound < std::numeric_limits<std::int32_t>::min() || bound > std::numeric_limits<std::int32_t>::max())
        return std::nullopt;
    return static_cast<std::int32_t>(bound);
}

struct PackedSelection {
    std::uint64_t offset;
    std::uint64_t width;
};

struct IndexedPartSelect {
    bool increasing;
    std::int64_t count;
};

inline PackedSelection resolve_packed_select(PackedBounds bounds, std::uint64_t vector_width,
                                             std::int64_t first, std::optional<std::int64_t> last) {
    const auto [left, right] = bounds;
    const auto offset = [&](std::int64_t index) {
        if (index < std::min(left, right) || index > std::max(left, right)) {
            throw std::invalid_argument("constant select index is outside the declared packed range");
        }
        const auto end = static_cast<std::uint64_t>(right);
        const auto bit = static_cast<std::uint64_t>(index);
        const auto mapped = left >= right ? bit - end : end - bit;
        if (mapped >= vector_width) {
            throw std::invalid_argument("constant select index does not map inside the declared packed width");
        }
        return mapped;
    };
    const auto first_offset = offset(first);
    if (!last) return {first_offset, 1};
    if ((left >= right && first < *last) || (left < right && first > *last)) {
        throw std::invalid_argument("part-select direction must match the declared packed range");
    }
    const auto last_offset = offset(*last);
    return {last_offset, first_offset - last_offset + 1};
}

inline PackedSelection resolve_indexed_part_select(PackedBounds bounds, std::uint64_t vector_width,
                                                    std::int64_t base, IndexedPartSelect part) {
    if (part.count <= 0 || static_cast<std::uint64_t>(part.count) > vector_width) {
        throw std::invalid_argument("indexed part-select width must be positive and fit the selected dimension");
    }
    const auto span = part.count - 1;
    if ((part.increasing && base > std::numeric_limits<std::int64_t>::max() - span) ||
        (!part.increasing && base < std::numeric_limits<std::int64_t>::min() + span)) {
        throw std::invalid_argument("indexed part-select exceeds the signed 64-bit index range");
    }
    const auto low = part.increasing ? base : base - span;
    const auto high = part.increasing ? base + span : base;
    return bounds.first <= bounds.second ? resolve_packed_select(bounds, vector_width, low, high)
                                         : resolve_packed_select(bounds, vector_width, high, low);
}

} // namespace q3a::frontend
