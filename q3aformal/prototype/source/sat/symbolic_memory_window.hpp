#pragma once

#include "sat_solver.hpp"

#include <cstddef>
#include <stdexcept>
#include <utility>
#include <vector>

namespace q3a::sat {

// Exact history for a single memory in a finite transition window.
// Submit all reads of a frame before its writes. Writes are submitted in
// increasing priority order. Address bits must have a common numeric encoding.
class SymbolicMemoryWindow {
public:
    using Word = std::vector<Literal>;

    enum class Encoding { LatestWrite, LatestAccess };

    SymbolicMemoryWindow(Solver& solver, std::size_t address_bits, std::size_t data_bits,
                         Encoding encoding)
        : solver_(solver), address_bits_(address_bits), data_bits_(data_bits),
          encoding_(encoding), true_(new_literal()) {
        if (address_bits_ == 0 || data_bits_ == 0)
            throw std::invalid_argument("symbolic memory dimensions must be positive");
        solver_.add_clause({true_});
    }

    struct Access {
        Word address;
        Literal enabled;
        Word data;
    };

    template<typename Equal>
    void read_frame(std::vector<Access> reads, Equal equal) {
        if (encoding_ == Encoding::LatestAccess) {
            for (auto& access : reads) read_latest_access(std::move(access));
            return;
        }
        const auto prior_initial_reads = initial_reads_.size();
        for (std::size_t i = 0; i < reads.size(); ++i) {
            const auto& access = reads[i];
            validate(access.address, access.enabled, access.data);
            // All reads in this frame see the same pre-write memory. Retain
            // direct coherence so SAT need not derive it through write history.
            for (std::size_t earlier = 0; earlier < i; ++earlier) {
                const auto& other = reads[earlier];
                solver_.add_clause({-access.enabled, -other.enabled,
                    -equal(access.address, other.address), equal(access.data, other.data)});
            }
        }
        for (auto& access : reads)
            read(std::move(access.address), access.enabled, std::move(access.data), prior_initial_reads);
    }

    void write(Word address, Literal enabled_in_range, Word data) {
        validate(address, enabled_in_range, data);
        append(accesses_, std::move(address), enabled_in_range, std::move(data));
    }

private:
    void read_latest_access(Access access) {
        validate(access.address, access.enabled, access.data);
        auto no_later_access = access.enabled;
        for (auto previous = accesses_.rbegin();
             previous != accesses_.rend() && no_later_access != -true_; ++previous) {
            const auto matches = match(access.address, *previous);
            equate_if(conjunction(no_later_access, matches), access.data, previous->data);
            no_later_access = conjunction(no_later_access, -matches);
        }
        append(accesses_, std::move(access.address), access.enabled, std::move(access.data));
    }

    void read(Word address, Literal in_range, Word data, std::size_t prior_initial_reads) {
        // A read after a matching write is tied directly to the newest write.
        // This avoids having to prove the value through intervening reads.
        auto initial = in_range;
        for (auto previous = accesses_.rbegin(); previous != accesses_.rend() && initial != -true_; ++previous) {
            const auto matches = match(address, *previous);
            equate_if(conjunction(initial, matches), data, previous->data);
            initial = conjunction(initial, -matches);
        }
        // Reads with no matching earlier write all observe the same
        // unconstrained initial word when their addresses alias.
        if (initial != -true_) {
            for (std::size_t i = 0; i < prior_initial_reads; ++i) {
                const auto& previous = initial_reads_[i];
                equate_if(conjunction(initial, match(address, previous)), data, previous.data);
            }
        }
        append(initial_reads_, std::move(address), initial, std::move(data));
    }

    void validate(const Word& address, Literal enabled, const Word& data) const {
        if (address.size() != address_bits_ || data.size() != data_bits_ || enabled == 0)
            throw std::invalid_argument("invalid symbolic memory access");
    }

    Literal match(const Word& address, const Access& access) {
        auto enabled = access.enabled;
        for (std::size_t bit = 0; bit < address_bits_ && enabled != -true_; ++bit)
            enabled = conjunction(enabled, equivalent(address[bit], access.address[bit]));
        return enabled;
    }

    void equate_if(Literal selected, const Word& actual, const Word& expected) {
        if (selected == -true_) return;
        for (std::size_t bit = 0; bit < data_bits_; ++bit) {
            solver_.add_clause({-selected, -actual[bit], expected[bit]});
            solver_.add_clause({-selected, actual[bit], -expected[bit]});
        }
    }

    void append(std::vector<Access>& accesses, Word address, Literal enabled, Word data) {
        if (enabled == -true_) return;
        if (accesses.size() == accesses.capacity()) {
            const auto capacity = accesses.capacity() == 0 ? 8 : accesses.capacity() * 2;
            solver_.preflight_memory(capacity * sizeof(Access));
            accesses.reserve(capacity);
        }
        accesses.push_back({std::move(address), enabled, std::move(data)});
    }

    Literal new_literal() {
        return static_cast<Literal>(solver_.new_variable());
    }

    Literal conjunction(Literal left, Literal right) {
        if (left == -true_ || right == -true_ || left == -right) return -true_;
        if (left == true_ || left == right) return right;
        if (right == true_) return left;
        const auto both = new_literal();
        solver_.add_clause({-both, left});
        solver_.add_clause({-both, right});
        solver_.add_clause({both, -left, -right});
        return both;
    }

    Literal equivalent(Literal left, Literal right) {
        if (left == right) return true_;
        if (left == -right) return -true_;
        if (left == true_ || left == -true_) return left == true_ ? right : -right;
        if (right == true_ || right == -true_) return right == true_ ? left : -left;
        const auto same = new_literal();
        solver_.add_clause({-same, -left, right});
        solver_.add_clause({-same, left, -right});
        solver_.add_clause({same, left, right});
        solver_.add_clause({same, -left, -right});
        return same;
    }

    Solver& solver_;
    std::size_t address_bits_;
    std::size_t data_bits_;
    Encoding encoding_;
    Literal true_;
    // Contains writes in LatestWrite mode and all accesses in LatestAccess mode.
    std::vector<Access> accesses_;
    std::vector<Access> initial_reads_;
};

} // namespace q3a::sat
