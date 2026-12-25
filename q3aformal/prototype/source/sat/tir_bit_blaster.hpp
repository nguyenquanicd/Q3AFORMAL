#pragma once

#include <unordered_set>

#include "sat_solver.hpp"
#include "../lowering/lowering.hpp"

#include <array>
#include <map>
#include <memory>
#include <optional>
#include <unordered_map>
#include <stdexcept>
#include <string>
#include <vector>

namespace q3a::sat {

class BitBlastError : public std::runtime_error {
public:
    BitBlastError(frontend::SourceLocation location, const std::string& message,
                  bool unsupported = false);
    const frontend::SourceLocation& location() const noexcept { return location_; }
    bool unsupported() const noexcept { return unsupported_; }

private:
    frontend::SourceLocation location_;
    bool unsupported_;
};

// Bit vectors are stored least-significant bit first. Signal variables are
// allocated on first reference, in deterministic expression traversal order.
class TirBitBlaster {
public:
    using SignalVariables = std::map<std::string, std::vector<Literal>>;
    struct MuxShapes {
        std::unordered_map<Literal, std::array<Literal, 3>> gates;
        Literal zero = 0;
        unsigned depth = 6;
    };

    explicit TirBitBlaster(Solver& solver, bool compact = false, bool runtime_logical_shifts = false,
                           bool canonical_parity = false, std::shared_ptr<MuxShapes> mux_shapes = {})
        : solver_(solver), compact_(compact), runtime_logical_shifts_(runtime_logical_shifts),
          canonical_parity_(canonical_parity), mux_shapes_(std::move(mux_shapes)) {}

    const std::vector<Literal>& encode_signal(const std::string& name,
                                              std::uint64_t width,
                                              bool is_signed,
                                              frontend::SourceLocation location = {},
                                              const std::vector<bool>* allocation_mask = nullptr);
    std::vector<Literal> encode_bits(const lowering::TypedExpression& expression);
    Literal encode_predicate(const lowering::TypedExpression& expression);
    Literal equal_bits(const std::vector<Literal>& left, const std::vector<Literal>& right);
    void require_true(const lowering::TypedExpression& expression);
    void require_false(const lowering::TypedExpression& expression);
    void constrain_unsigned_sum(const lowering::TypedExpression& expression,
                                const std::vector<Literal>& bits);
    void bind_combinational_signal(const std::string& name, std::vector<Literal> bits);
    void bind_binary_input(const std::string& name, bool value);
    void bind_packed_input(const std::string& name, const lowering::PackedValue& value);
    void bind_packed_input(const std::string& name, const lowering::PackedValue& value,
                           const std::vector<bool>& fixed_bits);
    void release_gate_caches();
    void retain_signal_values(const std::unordered_set<std::string_view>& names);

    const SignalVariables& signal_variables() const noexcept {
        return signal_variables_;
    }

private:
    std::vector<Literal> encode(const lowering::TypedExpression& expression);
    std::vector<Literal> encode_literal(const lowering::TypedExpression& expression);
    Literal encode_unary(const lowering::TypedExpression& expression);
    std::vector<Literal> encode_binary(const lowering::TypedExpression& expression);
    std::vector<Literal> encode_bit_vector_function(const lowering::TypedExpression& expression);
    std::vector<Literal> add_equal_width(const std::vector<Literal>& left,
                                         const std::vector<Literal>& right, bool subtract);
    std::vector<Literal> multiply_equal_width(const std::vector<Literal>& left,
                                              const std::vector<Literal>& right);
    std::vector<Literal> divide_equal_width(std::vector<Literal> dividend, std::vector<Literal> divisor,
                                            bool is_signed, bool remainder);
    std::vector<Literal> encode_conditional(const lowering::TypedExpression& expression);
    std::vector<Literal> encode_concatenation(
        const lowering::TypedExpression& expression);
    std::vector<Literal> encode_casez_match(
        const lowering::TypedExpression& expression);
    std::vector<Literal> extend_bits(std::vector<Literal> bits,
                                     std::size_t width,
                                     bool sign_extend);

    Literal constant(bool value);
    std::optional<bool> known_value(Literal literal) const noexcept;
    Literal make_and(Literal left, Literal right);
    Literal make_or(Literal left, Literal right);
    Literal make_xor(Literal left, Literal right);
    Literal make_xor(Literal left, Literal right, unsigned cofactor_depth, unsigned& cofactor_budget);
    Literal make_xor_gate(Literal left, Literal right);
    Literal make_mux(Literal select, Literal when_true, Literal when_false);
    Literal compare_less(const std::vector<Literal>& left,
                         const std::vector<Literal>& right,
                         bool signed_comparison);
    Literal reduce_or(const std::vector<Literal>& bits);
    Literal reduce_and(const std::vector<Literal>& bits);
    std::vector<Literal>& signal_bits(const lowering::TypedExpression& expression);
    [[noreturn]] void fail(const lowering::TypedExpression& expression,
                           const std::string& message) const;

    using MuxKey = std::array<Literal, 3>;
    struct MuxHash {
        std::size_t operator()(const MuxKey& key) const noexcept;
    };

    Solver& solver_;
    bool compact_;
    bool runtime_logical_shifts_;
    bool canonical_parity_;
    std::shared_ptr<MuxShapes> mux_shapes_;
    SignalVariables signal_variables_;
    bool retained_values_only_ = false;
    std::unordered_map<std::uint64_t, Literal> and_gates_;
    std::unordered_map<std::uint64_t, Literal> xor_gates_;
    std::unordered_map<Literal, std::array<Literal, 2>> xor_operands_;
    std::unordered_map<MuxKey, Literal, MuxHash> mux_gates_;
    Literal true_literal_ = 0;
    Literal false_literal_ = 0;
};

} // namespace q3a::sat
