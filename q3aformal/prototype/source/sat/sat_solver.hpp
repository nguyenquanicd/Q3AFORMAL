#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <initializer_list>
#include <iosfwd>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace q3a::sat {

// Literals use the DIMACS convention: +n is variable n and -n is its negation.
using Literal = std::int32_t;

enum class Status {
    Satisfiable,
    Unsatisfiable,
    Unknown
};

struct InterruptedSearch {
    bool recorded = false;
    std::uint64_t decisions = 0;
    std::uint64_t propagations = 0;
    std::uint64_t conflicts = 0;
};

struct Limits {
    // A zero limit means unlimited. Limits are checked deterministically.
    std::uint64_t decisions = 0;
    std::uint64_t propagations = 0;
    // Record a RUP proof for a standalone CNF query. This rejects assumptions,
    // which must instead be encoded as clauses in the proof input.
    bool record_drat_proof = false;
    // A zero proof-record limit means unlimited.
    std::uint64_t proof_records = 0;
    // A sink receives records during search. Discard its output unless the
    // result is UNSAT with a nonzero proof_record_count.
    std::function<void(const std::vector<Literal>&)> proof_sink = {};
    // Keep learned clauses and saved variable phases across deterministic restarts.
    bool restart_search = false;
    // Spill the compact watch arena at this size. Zero keeps it in memory.
    std::uint64_t watch_scratch_minimum_bytes = 0;
    // A bounded query may reserve a larger page cache after encoding.
    std::function<bool(std::uint64_t)> watch_scratch_cache_fits = {};
    // Optional caller-owned storage for search work when a checkpoint throws.
    InterruptedSearch* interrupted_search = nullptr;
};

class ScratchUnavailable : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct Result {
    Status status = Status::Unknown;
    // Index zero is unused; values are -1 (unassigned), 0 (false), or 1 (true).
    std::vector<std::int8_t> assignment;
    std::uint64_t decisions = 0;
    std::uint64_t propagations = 0;
    std::uint64_t conflicts = 0;
    std::uint64_t learned_clauses = 0;
    std::size_t reused_clauses = 0;
    std::uint64_t backjumps = 0;
    std::uint64_t nonchronological_backjumps = 0;
    // Complete only when status is UNSAT, recording was requested, and the
    // final entry is the empty clause. Assumption queries are not logged.
    std::vector<std::vector<Literal>> drat_additions;
    std::uint64_t proof_record_count = 0;
    const char* limit_reason = nullptr;
    std::uint64_t restarts = 0;
};

class Solver {
public:
    Solver();
    explicit Solver(std::function<void(std::uint64_t)> memory_check, bool compact_storage = false,
                    bool compress_literal_pages = false, std::size_t spill_after_pages = 0);
    Solver(Solver&&);
    Solver& operator=(Solver&&);
    ~Solver();

    std::uint32_t new_variable();
    // Keep the memory preflight before lvalue copies, while allowing rvalue
    // callers to transfer consumed clause buffers without another copy.
    void add_clause(const std::vector<Literal>& literals);
    void add_clause(std::vector<Literal>&& literals);
    void add_clause(std::initializer_list<Literal> literals);
    // Check a known upcoming allocation before its container is resized.
    void preflight_memory(std::uint64_t pending_bytes) const {
        if (memory_check_) memory_check_(pending_bytes);
    }
    // Assumptions are temporary unit literals for this solve call only.
    Result solve(const Limits& limits = {},
                 const std::vector<Literal>& assumptions = {}) const;
    // Reuse learned consequences across permanent clause additions only.
    // Standalone proofs use the original CNF.
    Result solve_incremental();
    // Scoped queries may read the base cache. Their learned clauses are
    // discarded instead of being promoted to permanent consequences.
    Result solve_incremental(const Limits& limits,
                             const std::vector<Literal>& assumptions = {});

    // Optionally seed this query with globally entailed clauses and preferred
    // decision phases. Optional goal ordering prefers the last live literal.
    // Temporary consequences never persist as constraints.
    Result solve_with_temporary_clause(const std::vector<Literal>& literals,
                                       const Limits& limits = {}, bool reuse_base_learning = false,
                                       bool prioritize_goal = false);
    // Drop all permanent and retained clauses after the final query or after
    // optional DIMACS publication. Invalidates every variable and clause ID.
    void release_clause_storage() noexcept;

    std::uint32_t variable_count() const noexcept { return variable_count_; }
    std::size_t clause_count() const noexcept {
        return permanent_clause_count() + (contains_empty_clause_ ? 1U : 0U);
    }
    struct LiteralStorage {
        std::uint64_t literals = 0;
        std::uint64_t compressed = 0;
        std::uint64_t allocated_bytes = 0;
        std::uint64_t scratch_bytes = 0;
    };
    LiteralStorage literal_storage() const noexcept;
    std::uint64_t watch_scratch_bytes() const noexcept { return watch_scratch_bytes_; }
    void write_dimacs(std::ostream& output) const;

private:
    std::optional<Result> solve_reduced(const Limits& limits) const;
    Result solve_internal(const Limits& limits, const std::vector<Literal>& assumptions,
                          std::vector<std::vector<Literal>>* retained,
                          bool retain_learned = false,
                          std::vector<std::int8_t>* preferred_phase = nullptr,
                          const std::vector<Literal>* goal_order = nullptr) const;
    std::size_t permanent_clause_count() const noexcept {
        return compact_storage_ ? compact_clause_offsets_.size() : clause_offsets_.size();
    }
    void normalize_and_store_clause(Literal* literals, std::size_t count);
    struct ClauseView;
    ClauseView permanent_clause(std::size_t index) const;
    void append_compact_clause(const Literal* literals, std::size_t count);
    void poll_memory(std::uint64_t pending_bytes = 0) const;
    std::uint32_t variable_count_ = 0;
    bool contains_empty_clause_ = false;
    // Each offset starts a nonempty range. Empty clauses are tracked separately.
    std::vector<std::size_t> clause_offsets_;
    std::vector<Literal> clause_literals_;
    std::vector<std::vector<Literal>> retained_clauses_;
    std::vector<std::int8_t> incremental_phase_;
    std::function<void(std::uint64_t)> memory_check_;
    bool compact_storage_ = false;
    bool compress_literal_pages_ = false;
    std::size_t spill_after_pages_ = 0;
    struct CompactClausePage {
        std::size_t first_clause;
        std::vector<Literal> literals;
        std::vector<std::uint16_t> slots;
        std::vector<Literal> dictionary;
        std::uint64_t file_offset = 0;
        std::uint32_t disk_slots = 0;
        std::uint32_t disk_dictionary = 0;

        bool compressed() const noexcept { return disk_slots != 0 || !dictionary.empty(); }
        std::size_t size() const noexcept {
            return disk_slots ? disk_slots : compressed() ? slots.size() : literals.size();
        }
        std::uint64_t scratch_bytes() const noexcept {
            return std::uint64_t{disk_slots} * sizeof(std::uint16_t) +
                std::uint64_t{disk_dictionary} * sizeof(Literal);
        }
        // A sealed page cannot take a temporary clause or change its length.
        void restore_tail(std::size_t count) {
            if (disk_slots) return;
            if (compressed()) slots.resize(count);
            else literals.resize(count);
        }
    };
    void compress_page(CompactClausePage& page);
    struct ClauseScratch;
    std::unique_ptr<ClauseScratch> clause_scratch_;
    // A block's anchor gives the page holding its first clause. Page
    // boundaries resolve the few blocks that straddle two or more pages.
    static constexpr std::size_t compact_clause_block_size_ = 128;
    std::deque<std::uint32_t> compact_clause_page_anchors_;
    std::deque<std::uint16_t> compact_clause_offsets_;
    std::vector<CompactClausePage> compact_clause_pages_;
    mutable std::uint32_t memory_operations_ = 0;
    mutable std::uint64_t watch_scratch_bytes_ = 0;
};

const char* status_name(Status status) noexcept;

} // namespace q3a::sat
