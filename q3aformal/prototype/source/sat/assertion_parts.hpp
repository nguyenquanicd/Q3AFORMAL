#pragma once

#include "../lowering/lowering.hpp"

namespace q3a::sat {

// In two-valued logic, a word equality is the conjunction of its bit
// equalities. Both sides of a positive AND/OR context preserve this split.
inline std::vector<lowering::TypedExpression> parity_assertion_parts(
    const lowering::TIRProperty& property) {
    if (property.kind != "assert" || property.consequent || property.disable_iff ||
        property.history_guard_delay || !property.history_guard_signal.empty() ||
        property.antecedent_history_guard_delay || !property.antecedent_history_guard_signal.empty() ||
        !lowering::is_same_sample_sequence(property.antecedent) ||
        property.antecedent.terms.size() != 1 ||
        property.antecedent.automaton.transitions.size() != 1) return {};

    const auto& predicate = property.antecedent.automaton.transitions.front().predicate;
    std::vector<std::size_t> path;
    const auto find_equality = [&](const auto& self, const lowering::TypedExpression& node)
        -> const lowering::TypedExpression* {
        if (node.kind != "binary" || node.width != 1 || node.operands.size() != 2) return nullptr;
        const auto& lhs = node.operands[0];
        const auto& rhs = node.operands[1];
        if (node.value == "==" && lhs.width >= 8 && lhs.width <= 64 && lhs.width == rhs.width &&
            ((lhs.kind == "binary" && lhs.value == "^") ||
             (rhs.kind == "binary" && rhs.value == "^"))) return &node;
        if (node.value != "&&" && node.value != "||") return nullptr;
        for (std::size_t side = 0; side < 2; ++side) {
            path.push_back(side);
            if (const auto* found = self(self, node.operands[side])) return found;
            path.pop_back();
        }
        return nullptr;
    };
    const auto* equality = find_equality(find_equality, predicate);
    if (!equality) return {};

    std::vector<lowering::TypedExpression> parts;
    parts.reserve(static_cast<std::size_t>(equality->operands[0].width));
    for (std::uint64_t bit = 0; bit < equality->operands[0].width; ++bit) {
        auto part = predicate;
        auto* node = &part;
        for (auto side : path) node = &node->operands[side];
        for (auto& operand : node->operands) {
            const auto location = operand.location;
            operand = {"select", "bit", 1, false, location,
                {std::move(operand), {"constant", std::to_string(bit), 32, false, location, {}}}};
        }
        parts.push_back(std::move(part));
    }
    return parts;
}

} // namespace q3a::sat
