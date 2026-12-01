#include "sat_solver.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <deque>
#include <limits>
#include <ostream>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace q3a::sat {
namespace {

std::size_t literal_index(Literal literal) {
    const auto variable = static_cast<std::uint32_t>(
        literal < 0 ? -static_cast<std::int64_t>(literal) : literal);
    return static_cast<std::size_t>(variable - 1) * 2 + (literal < 0 ? 1 : 0);
}

enum class PropagationKind {
    Stable,
    Conflict,
    LimitReached
};

struct PropagationResult {
    PropagationKind kind = PropagationKind::Stable;
    std::size_t conflict_clause = std::numeric_limits<std::size_t>::max();
};

constexpr std::size_t kNoClause = std::numeric_limits<std::size_t>::max();
constexpr std::uint64_t kCompactWatchHeaderSavingsThreshold = 1024 * 1024;
constexpr std::size_t kCompactWatchClauseThreshold = 65536;

struct ClauseView {
    const Literal* first;
    const Literal* last;

    const Literal* begin() const noexcept { return first; }
    const Literal* end() const noexcept { return last; }
    std::size_t size() const noexcept { return static_cast<std::size_t>(last - first); }
    Literal front() const noexcept { return *first; }
    Literal operator[](std::size_t position) const noexcept { return first[position]; }
};

struct WatchPositions {
    // A normalized clause contains at most one literal per DIMACS variable.
    std::uint32_t watch_a = 0;
    std::uint32_t watch_b = 0;
};

class ClauseWatchPositions {
public:
    using Small = std::array<std::uint8_t, 2>;

    ClauseWatchPositions(std::size_t base_count, bool compact)
        : base_count_(base_count), compact_(compact) {
        if (compact_) small_base_.reserve(base_count);
        else base_.reserve(base_count);
    }

    std::size_t size() const noexcept { return size_; }

    void add(std::uint8_t second) {
        if (compact_) {
            if (size_ < base_count_) small_base_.push_back({0, second});
            else small_learned_.push_back({0, second});
        } else {
            if (size_ < base_count_) base_.push_back({0, second});
            else learned_.push_back({0, second});
        }
        ++size_;
    }

    WatchPositions get(std::size_t clause) {
        if (!compact_) return large(clause);
        const auto& entry = small(clause);
        return {position(clause, 0, entry[0]), position(clause, 1, entry[1])};
    }

    void set(std::size_t clause, std::size_t slot, std::uint32_t value) {
        if (!compact_) {
            auto& entry = large(clause);
            (slot == 0 ? entry.watch_a : entry.watch_b) = value;
            return;
        }
        auto& entry = small(clause)[slot];
        const auto key = clause * 2 + slot;
        if (value >= overflow) {
            wide_.insert_or_assign(key, value);
            entry = overflow;
        } else {
            if (entry == overflow) wide_.erase(key);
            entry = static_cast<std::uint8_t>(value);
        }
    }

private:
    static constexpr auto overflow = std::numeric_limits<std::uint8_t>::max();

    WatchPositions& large(std::size_t clause) {
        return clause < base_count_ ? base_[clause] : learned_[clause - base_count_];
    }

    Small& small(std::size_t clause) {
        return clause < base_count_ ? small_base_[clause] : small_learned_[clause - base_count_];
    }

    std::uint32_t position(std::size_t clause, std::size_t slot, std::uint8_t byte) const {
        return byte == overflow ? wide_.at(clause * 2 + slot) : byte;
    }

    std::size_t base_count_;
    std::size_t size_ = 0;
    bool compact_;
    std::vector<WatchPositions> base_;
    std::deque<WatchPositions> learned_;
    std::vector<Small> small_base_;
    std::deque<Small> small_learned_;
    std::unordered_map<std::size_t, std::uint32_t> wide_;
};

class WatchLists {
public:
    static constexpr auto no_link = std::numeric_limits<std::uint32_t>::max();
    static constexpr auto maximum_clauses = no_link / 2U;

    struct Cursor {
        std::size_t literal;
        std::size_t current;
        std::uint32_t previous = no_link;
    };

    WatchLists(std::size_t literals, std::size_t base_clauses, bool compact)
        : compact_(compact), lists_(compact ? 0 : literals),
          heads_(compact ? literals : 0, no_link), base_links_(compact ? base_clauses * 2 : 0, no_link) {}

    void add(std::size_t clause, ClauseView literals) {
        if (compact_ && clause >= base_links_.size() / 2) {
            if (clause >= maximum_clauses) throw std::length_error("compact SAT watch storage exhausted");
            learned_links_.push_back(no_link);
            learned_links_.push_back(no_link);
        }
        attach(literal_index(literals.front()), clause, 0);
        if (literals.size() > 1) attach(literal_index(literals[1]), clause, 1);
    }

    Cursor begin(Literal literal) const {
        const auto index = literal_index(literal);
        return {index, compact_ ? heads_[index] : 0};
    }

    bool valid(const Cursor& cursor) const {
        return compact_ ? cursor.current != no_link : cursor.current < lists_[cursor.literal].size();
    }

    std::size_t clause(const Cursor& cursor) const {
        return compact_ ? cursor.current / 2 : lists_[cursor.literal][cursor.current];
    }

    void advance(Cursor& cursor) {
        if (compact_) {
            cursor.previous = static_cast<std::uint32_t>(cursor.current);
            cursor.current = link(cursor.current);
        } else {
            ++cursor.current;
        }
    }

    void move(Cursor& cursor, Literal replacement, std::size_t slot) {
        const auto destination = literal_index(replacement);
        if (compact_) {
            const auto entry = static_cast<std::uint32_t>(cursor.current);
            cursor.current = link(entry);
            auto& incoming = cursor.previous == no_link ? heads_[cursor.literal] : link(cursor.previous);
            incoming = static_cast<std::uint32_t>(cursor.current);
            attach(destination, entry / 2, slot);
        } else {
            auto& list = lists_[cursor.literal];
            attach(destination, list[cursor.current], slot);
            list[cursor.current] = list.back();
            list.pop_back();
        }
    }

private:
    std::uint32_t& link(std::size_t index) {
        return index < base_links_.size() ? base_links_[index] : learned_links_[index - base_links_.size()];
    }

    void attach(std::size_t literal, std::size_t clause, std::size_t slot) {
        if (compact_) {
            const auto entry = static_cast<std::uint32_t>(clause * 2 + slot);
            link(entry) = heads_[literal];
            heads_[literal] = entry;
        } else {
            lists_[literal].push_back(clause);
        }
    }

    bool compact_;
    std::vector<std::vector<std::size_t>> lists_;
    std::vector<std::uint32_t> heads_;
    std::vector<std::uint32_t> base_links_;
    std::deque<std::uint32_t> learned_links_;
};

} // namespace

std::uint32_t Solver::new_variable() {
    poll_memory();
    if (variable_count_ == static_cast<std::uint32_t>(
            std::numeric_limits<Literal>::max())) {
        throw std::overflow_error("SAT variable identifier exceeds DIMACS literal range");
    }
    return ++variable_count_;
}

void Solver::add_clause(const std::vector<Literal>& input_literals) {
    poll_memory(input_literals.size() * sizeof(Literal));
    add_clause_owned(input_literals);
}

void Solver::add_clause(std::vector<Literal>&& literals) {
    poll_memory(literals.size() * sizeof(Literal));
    add_clause_owned(std::move(literals));
}

void Solver::add_clause_owned(std::vector<Literal> literals) {
    for (const auto literal : literals) {
        if (literal == 0) {
            throw std::invalid_argument("SAT clauses cannot contain the DIMACS terminator 0");
        }
        const auto variable = static_cast<std::uint64_t>(
            literal < 0 ? -static_cast<std::int64_t>(literal) : literal);
        if (variable == 0 || variable > variable_count_) {
            throw std::invalid_argument("SAT clause references an undeclared variable");
        }
    }

    std::sort(literals.begin(), literals.end(), [](Literal left, Literal right) {
        const auto left_var = std::abs(static_cast<std::int64_t>(left));
        const auto right_var = std::abs(static_cast<std::int64_t>(right));
        return left_var == right_var ? left < right : left_var < right_var;
    });
    literals.erase(std::unique(literals.begin(), literals.end()), literals.end());
    for (std::size_t index = 1; index < literals.size(); ++index) {
        if (literals[index - 1] == -literals[index]) {
            return; // A tautology is always satisfied and need not be stored.
        }
    }

    if (literals.empty()) {
        contains_empty_clause_ = true;
        return;
    }

    if (compact_storage_) {
        append_compact_clause(literals);
        return;
    }

    const auto reserve_append = [this](auto& storage, std::size_t count) {
        if (count > storage.max_size() - storage.size()) {
            throw std::length_error("SAT clause arena exceeds its storage limit");
        }
        const auto required = storage.size() + count;
        if (required <= storage.capacity()) return;
        const auto current = storage.capacity();
        const auto growth = current + std::min(current, storage.max_size() - current);
        const auto capacity = std::max(required, growth);
        if (memory_check_) memory_check_(capacity * sizeof(storage.front()));
        storage.reserve(capacity);
    };
    reserve_append(clause_offsets_, 1);
    reserve_append(clause_literals_, literals.size());
    clause_offsets_.push_back(clause_literals_.size());
    clause_literals_.insert(clause_literals_.end(), literals.begin(), literals.end());
}

void Solver::append_compact_clause(const std::vector<Literal>& literals) {
    constexpr std::size_t page_size = 64 * 1024;
    const auto current_page_size = compact_clause_pages_.empty()
        ? 0 : compact_clause_pages_.back().size();
    // Use the encoded offset range, not vector::capacity(): an allocator may
    // provide more capacity than requested, but offsets are only 16 bits.
    // A clause larger than one page gets a dedicated page at offset zero.
    const bool current_page_is_oversized = current_page_size > page_size;
    const bool clause_fits_page = !current_page_is_oversized &&
        literals.size() <= page_size - current_page_size;
    const bool needs_page = compact_clause_pages_.empty() || !clause_fits_page;
    if (needs_page) {
        if (compact_clause_pages_.size() >= std::numeric_limits<std::uint32_t>::max()) {
            throw std::length_error("SAT literal page index exceeds storage limit");
        }
        const auto capacity = std::max(page_size, literals.size());
        if (memory_check_) memory_check_(capacity * sizeof(Literal));
        std::vector<Literal> page;
        page.reserve(capacity);
        compact_clause_pages_.push_back(std::move(page));
    }
    auto& page = compact_clause_pages_.back();
    if (page.size() > std::numeric_limits<std::uint16_t>::max()) {
        throw std::length_error("SAT literal page offset exceeds compact location storage");
    }
    const auto page_index = static_cast<std::uint32_t>(compact_clause_pages_.size() - 1);
    const auto page_offset = static_cast<std::uint16_t>(page.size());
    bool page_index_added = false;
    try {
        compact_clause_page_indices_.push_back(page_index);
        page_index_added = true;
        compact_clause_offsets_.push_back(page_offset);
    } catch (...) {
        if (page_index_added) compact_clause_page_indices_.pop_back();
        if (needs_page) compact_clause_pages_.pop_back();
        throw;
    }
    page.insert(page.end(), literals.begin(), literals.end());
}

std::pair<const Literal*, const Literal*> Solver::permanent_clause(std::size_t index) const noexcept {
    if (compact_storage_) {
        const auto page_index = compact_clause_page_indices_[index];
        const auto offset = compact_clause_offsets_[index];
        const auto& page = compact_clause_pages_[page_index];
        auto end = page.size();
        if (index + 1 < compact_clause_page_indices_.size() &&
            compact_clause_page_indices_[index + 1] == page_index) {
            end = compact_clause_offsets_[index + 1];
        }
        return {page.data() + offset, page.data() + end};
    }
    const auto end = index + 1 < clause_offsets_.size()
        ? clause_offsets_[index + 1] : clause_literals_.size();
    return {clause_literals_.data() + clause_offsets_[index], clause_literals_.data() + end};
}

void Solver::write_dimacs(std::ostream& output) const {
    output << "p cnf " << variable_count_ << ' ' << clause_count() << '\n';
    for (std::size_t index = 0; index < permanent_clause_count(); ++index) {
        const auto [begin, end] = permanent_clause(index);
        for (auto literal = begin; literal != end; ++literal) output << *literal << ' ';
        output << "0\n";
    }
    if (contains_empty_clause_) output << "0\n";
}

void Solver::poll_memory(std::uint64_t pending_bytes) const {
    if (memory_check_ &&
        (++memory_operations_ % 1024 == 0 || pending_bytes >= 1024 * 1024)) {
        memory_check_(pending_bytes);
    }
}

Result Solver::solve_with_temporary_clause(const std::vector<Literal>& literals,
                                           const Limits& limits) {
    const auto original_count = permanent_clause_count();
    const auto original_literals = clause_literals_.size();
    const auto original_page_offsets = compact_clause_offsets_.size();
    const auto original_pages = compact_clause_pages_.size();
    const auto original_tail = original_pages ? compact_clause_pages_.back().size() : 0;
    const auto had_empty_clause = contains_empty_clause_;
    const auto restore = [&]() noexcept {
        if (compact_storage_) {
            compact_clause_page_indices_.resize(original_count);
            compact_clause_offsets_.resize(original_page_offsets);
            compact_clause_pages_.resize(original_pages);
            if (original_pages) compact_clause_pages_.back().resize(original_tail);
        } else {
            clause_offsets_.resize(original_count);
            clause_literals_.resize(original_literals);
        }
        contains_empty_clause_ = had_empty_clause;
    };
    try {
        add_clause(literals);
        auto result = solve(limits);
        restore();
        return result;
    } catch (...) {
        restore();
        throw;
    }
}

void Solver::release_clause_storage() noexcept {
    std::vector<std::size_t>().swap(clause_offsets_);
    std::vector<Literal>().swap(clause_literals_);
    std::vector<std::vector<Literal>>().swap(retained_clauses_);
    std::deque<std::uint32_t>().swap(compact_clause_page_indices_);
    std::deque<std::uint16_t>().swap(compact_clause_offsets_);
    std::vector<std::vector<Literal>>().swap(compact_clause_pages_);
    variable_count_ = 0;
    contains_empty_clause_ = false;
    memory_operations_ = 0;
}

Result Solver::solve(const Limits& limits,
                     const std::vector<Literal>& assumptions) const {
    return solve_internal(limits, assumptions, nullptr);
}

Result Solver::solve_incremental() {
    return solve_internal({}, {}, &retained_clauses_);
}

Result Solver::solve_internal(const Limits& limits, const std::vector<Literal>& assumptions,
                              std::vector<std::vector<Literal>>* retained) const {
    const auto reused = retained ? retained->size() : 0;
    const auto permanent = permanent_clause_count();
    const auto base_clauses = permanent + reused;
    const std::uint64_t variable_slots = std::uint64_t{variable_count_} + 1;
    const auto noncompact_watch_headers = variable_slots * 2 * sizeof(std::vector<std::size_t>);
    const auto compact_watch_headers = variable_slots * 2 * sizeof(std::uint32_t);
    const auto estimated_header_savings = noncompact_watch_headers - compact_watch_headers;
    const bool compact = base_clauses < WatchLists::maximum_clauses &&
        (compact_storage_ || estimated_header_savings >= kCompactWatchHeaderSavingsThreshold ||
         base_clauses >= kCompactWatchClauseThreshold);
    if (memory_check_) {
        const auto watch_head_size = compact ? sizeof(std::uint32_t) : sizeof(std::vector<std::size_t>);
        const auto reason_index_size = compact ? sizeof(std::uint32_t) : sizeof(std::size_t);
        const auto variable_storage = variable_slots *
            (2 * watch_head_size + reason_index_size + sizeof(std::uint32_t) + sizeof(std::uint64_t) +
             sizeof(Literal) + sizeof(std::int8_t) * (limits.restart_search ? 2 : 1));
        const auto clause_storage = compact ? sizeof(ClauseWatchPositions::Small) + 2 * sizeof(std::uint32_t)
                                            : sizeof(WatchPositions);
        memory_check_(variable_storage + base_clauses * clause_storage);
    }
    Result result;
    result.reused_clauses = reused;
    result.assignment.assign(static_cast<std::size_t>(variable_count_) + 1, -1);
    for (const auto literal : assumptions) {
        const auto variable = static_cast<std::uint64_t>(
            literal < 0 ? -static_cast<std::int64_t>(literal) : literal);
        if (literal == 0 || variable > variable_count_) {
            throw std::invalid_argument("SAT assumption references an invalid variable");
        }
    }
    if (limits.record_drat_proof && !assumptions.empty()) {
        throw std::invalid_argument(
            "DRAT recording requires assumptions to be encoded as CNF unit clauses");
    }
    if (limits.proof_sink && !limits.record_drat_proof) {
        throw std::invalid_argument("a DRAT proof sink requires proof recording");
    }
    const auto record_clause = [&](const std::vector<Literal>& clause) {
        if (limits.proof_records != 0 &&
            result.proof_record_count >= limits.proof_records) {
            result.limit_reason = "sat_proof_records";
            return false;
        }
        if (limits.proof_sink) limits.proof_sink(clause);
        else result.drat_additions.push_back(clause);
        ++result.proof_record_count;
        return true;
    };
    const auto discard_partial_proof = [&result]() {
        result.drat_additions.clear();
        result.proof_record_count = 0;
    };
    const auto finish_unsat = [&]() {
        if (limits.record_drat_proof && !record_clause({})) {
            discard_partial_proof();
            result.status = Status::Unknown;
        } else {
            result.status = Status::Unsatisfiable;
        }
    };
    if (contains_empty_clause_) {
        result.conflicts = 1;
        finish_unsat();
        return result;
    }

    // Permanent clauses already have offsets in the immutable literal arena.
    // Keep only the watch positions per clause and construct the view on demand.
    std::deque<std::vector<Literal>> learned_literals;
    const auto literals_at = [&](std::size_t index) -> ClauseView {
        if (index < permanent) {
            const auto [begin, end] = permanent_clause(index);
            return {begin, end};
        }
        const auto extra = index - permanent;
        const auto& literals = extra < reused ? (*retained)[extra] : learned_literals[extra - reused];
        return {literals.data(), literals.data() + literals.size()};
    };
    ClauseWatchPositions watch_positions(base_clauses, compact);
    WatchLists watchers(static_cast<std::size_t>(variable_count_) * 2, base_clauses, compact);
    const auto attach_clause = [&](std::size_t clause_index, ClauseView literals) {
        watch_positions.add(literals.size() > 1 ? 1 : 0);
        watchers.add(clause_index, literals);
    };
    for (std::size_t clause_index = 0; clause_index < permanent + reused; ++clause_index) {
        poll_memory();
        attach_clause(clause_index, literals_at(clause_index));
    }

    // A decision assigns one variable, so the DIMACS variable limit also bounds the level.
    std::vector<std::uint32_t> decision_level(
        static_cast<std::size_t>(variable_count_) + 1, 0);
    constexpr auto kNoCompactReason = std::numeric_limits<std::uint32_t>::max();
    std::vector<std::size_t> wide_reason;
    std::vector<std::uint32_t> compact_reason;
    if (compact) {
        // Compact watch lists cap clause IDs below 2^31, leaving UINT32_MAX
        // available as the no-reason sentinel.
        compact_reason.assign(static_cast<std::size_t>(variable_count_) + 1,
                              kNoCompactReason);
    } else {
        wide_reason.assign(static_cast<std::size_t>(variable_count_) + 1, kNoClause);
    }
    const auto reason_at = [&](std::size_t variable) -> std::size_t {
        if (!compact) return wide_reason[variable];
        const auto index = compact_reason[variable];
        return index == kNoCompactReason ? kNoClause : static_cast<std::size_t>(index);
    };
    const auto set_reason = [&](std::size_t variable, std::size_t clause) {
        if (!compact) {
            wide_reason[variable] = clause;
            return;
        }
        if (clause == kNoClause) {
            compact_reason[variable] = kNoCompactReason;
        } else {
            if (clause >= WatchLists::maximum_clauses) {
                throw std::length_error("compact SAT reason clause index exceeds its storage limit");
            }
            compact_reason[variable] = static_cast<std::uint32_t>(clause);
        }
    };
    std::vector<std::uint64_t> activity(
        static_cast<std::size_t>(variable_count_) + 1, 0);
    std::vector<std::int8_t> saved_phase(limits.restart_search ? result.assignment.size() : 0, 1);
    std::vector<Literal> trail;
    trail.reserve(variable_count_);
    // Each entry stores the trail boundary at which that decision level began.
    std::vector<std::size_t> trail_limits;
    std::size_t propagation_head = 0;
    const auto value_of = [&result](Literal literal) -> std::int8_t {
        const auto variable = static_cast<std::size_t>(
            literal < 0 ? -static_cast<std::int64_t>(literal) : literal);
        const auto value = result.assignment[variable];
        if (value < 0) return -1;
        return static_cast<std::int8_t>((literal > 0) == (value != 0) ? 1 : 0);
    };
    const auto enqueue = [&result, &trail, &value_of, &decision_level,
                          &set_reason, &trail_limits](Literal literal,
                                                   std::size_t reason_clause) {
        const auto existing = value_of(literal);
        if (existing >= 0) return existing == 1;
        const auto variable = static_cast<std::size_t>(
            literal < 0 ? -static_cast<std::int64_t>(literal) : literal);
        result.assignment[variable] = literal > 0 ? 1 : 0;
        decision_level[variable] = static_cast<std::uint32_t>(trail_limits.size());
        set_reason(variable, reason_clause);
        trail.push_back(literal);
        return true;
    };
    const auto propagate = [&]() {
        while (propagation_head < trail.size()) {
            poll_memory();
            if (limits.propagations != 0 &&
                result.propagations >= limits.propagations) {
                result.limit_reason = "sat_propagations";
                return PropagationResult{PropagationKind::LimitReached, kNoClause};
            }
            const auto assigned = trail[propagation_head++];
            ++result.propagations;
            const auto falsified = static_cast<Literal>(-assigned);
            auto watch = watchers.begin(falsified);
            while (watchers.valid(watch)) {
                poll_memory();
                const auto clause_index = watchers.clause(watch);
                const auto clause = watch_positions.get(clause_index);
                const auto literals = literals_at(clause_index);
                const bool watch_a_is_falsified =
                    literals[clause.watch_a] == falsified;
                const auto false_watch = watch_a_is_falsified
                    ? clause.watch_a : clause.watch_b;
                const auto other_watch = watch_a_is_falsified
                    ? clause.watch_b : clause.watch_a;
                const auto other_literal = literals[other_watch];

                if (value_of(other_literal) == 1) {
                    watchers.advance(watch);
                    continue;
                }

                std::size_t replacement = literals.size();
                for (std::size_t candidate = 0;
                     candidate < literals.size(); ++candidate) {
                    if (candidate == false_watch || candidate == other_watch) continue;
                    if (value_of(literals[candidate]) != 0) {
                        replacement = candidate;
                        break;
                    }
                }
                if (replacement < literals.size()) {
                    const auto slot = watch_a_is_falsified ? 0U : 1U;
                    watch_positions.set(clause_index, slot, static_cast<std::uint32_t>(replacement));
                    watchers.move(watch, literals[replacement], slot);
                    continue;
                }

                if (!enqueue(other_literal, clause_index)) {
                    return PropagationResult{PropagationKind::Conflict, clause_index};
                }
                watchers.advance(watch);
            }
        }
        return PropagationResult{PropagationKind::Stable, kNoClause};
    };

    for (std::size_t clause_index = 0; clause_index < watch_positions.size(); ++clause_index) {
        const auto literals = literals_at(clause_index);
        if (literals.size() == 1 && !enqueue(literals.front(), clause_index)) {
            result.conflicts = 1;
            finish_unsat();
            return result;
        }
    }
    for (const auto assumption : assumptions) {
        if (!enqueue(assumption, kNoClause)) {
            result.conflicts = 1;
            finish_unsat();
            return result;
        }
    }

    auto propagation = propagate();
    if (propagation.kind == PropagationKind::LimitReached) {
        result.status = Status::Unknown;
        discard_partial_proof();
        return result;
    }
    if (propagation.kind == PropagationKind::Conflict) {
        result.conflicts = 1;
        finish_unsat();
        return result;
    }

    // Keep the root assignments (level zero) and discard every decision level
    // above the conflict-analysis target before asserting the learned clause.
    const auto backtrack = [&result, &trail, &propagation_head,
                            &trail_limits, &decision_level, &set_reason, &saved_phase](
                               std::size_t target_level) {
        if (target_level >= trail_limits.size()) {
            throw std::logic_error("SAT conflict analysis requested an invalid backtrack level");
        }
        const auto target_trail_size = trail_limits[target_level];
        while (trail.size() > target_trail_size) {
            const auto literal = trail.back();
            trail.pop_back();
            const auto variable = static_cast<std::size_t>(
                literal < 0 ? -static_cast<std::int64_t>(literal) : literal);
            if (!saved_phase.empty()) saved_phase[variable] = result.assignment[variable];
            result.assignment[variable] = -1;
            decision_level[variable] = 0;
            set_reason(variable, kNoClause);
        }
        trail_limits.resize(target_level);
        propagation_head = std::min(propagation_head, trail.size());
    };

    const auto bump_activity = [&activity](std::size_t variable) {
        if (activity[variable] == std::numeric_limits<std::uint64_t>::max()) {
            for (auto& score : activity) score /= 2;
        }
        ++activity[variable];
    };

    // Resolve the conflict graph backward through the trail until one current
    // decision-level literal remains (the 1-UIP asserting literal).
    const auto analyze_conflict = [&](std::size_t conflict_clause) {
        const auto current_level = trail_limits.size();
        std::vector<std::uint8_t> seen(
            static_cast<std::size_t>(variable_count_) + 1, 0);
        std::vector<Literal> learned(1, 0);
        std::size_t paths_at_current_level = 0;
        std::size_t trail_index = trail.size();
        Literal resolved = 0;
        auto clause_index = conflict_clause;

        do {
            if (clause_index >= watch_positions.size()) {
                throw std::logic_error("SAT conflict analysis referenced a missing reason clause");
            }
            for (const auto literal : literals_at(clause_index)) {
                const auto variable = static_cast<std::size_t>(
                    literal < 0 ? -static_cast<std::int64_t>(literal) : literal);
                if ((resolved != 0 && variable == static_cast<std::size_t>(
                        resolved < 0 ? -static_cast<std::int64_t>(resolved) : resolved)) ||
                    seen[variable] != 0 || decision_level[variable] == 0) {
                    continue;
                }
                seen[variable] = 1;
                bump_activity(variable);
                if (decision_level[variable] == current_level) {
                    ++paths_at_current_level;
                } else {
                    learned.push_back(literal);
                }
            }

            do {
                if (trail_index == 0) {
                    throw std::logic_error("SAT conflict analysis exhausted the assignment trail");
                }
                resolved = trail[--trail_index];
            } while (seen[static_cast<std::size_t>(resolved < 0
                ? -static_cast<std::int64_t>(resolved) : resolved)] == 0);

            const auto resolved_variable = static_cast<std::size_t>(
                resolved < 0 ? -static_cast<std::int64_t>(resolved) : resolved);
            seen[resolved_variable] = 0;
            if (paths_at_current_level == 0) {
                throw std::logic_error("SAT conflict analysis found no current-level path");
            }
            --paths_at_current_level;
            if (paths_at_current_level != 0) {
                clause_index = reason_at(resolved_variable);
                if (clause_index == kNoClause) {
                    throw std::logic_error("SAT conflict analysis reached a decision before the UIP");
                }
            }
        } while (paths_at_current_level != 0);

        learned[0] = static_cast<Literal>(-resolved);
        std::size_t backtrack_level = 0;
        if (learned.size() > 1) {
            std::size_t highest = 1;
            for (std::size_t index = 1; index < learned.size(); ++index) {
                const auto variable = static_cast<std::size_t>(
                    learned[index] < 0
                        ? -static_cast<std::int64_t>(learned[index])
                        : learned[index]);
                if (decision_level[variable] > backtrack_level) {
                    backtrack_level = decision_level[variable];
                    highest = index;
                }
            }
            std::swap(learned[1], learned[highest]);
        }
        return std::pair<std::vector<Literal>, std::size_t>{
            std::move(learned), backtrack_level};
    };

    std::uint32_t next_unassigned = 1;
    std::uint64_t restart_interval = 64;
    std::uint64_t next_restart = restart_interval;
    for (;;) {
        poll_memory();
        propagation = propagate();
        if (propagation.kind == PropagationKind::LimitReached) {
            result.status = Status::Unknown;
            discard_partial_proof();
            return result;
        }
        if (propagation.kind == PropagationKind::Conflict) {
            ++result.conflicts;
            if (trail_limits.empty()) {
                finish_unsat();
                return result;
            }
            auto learned = analyze_conflict(propagation.conflict_clause);
            const auto current_level = trail_limits.size();
            const auto target_level = learned.second;
            if (target_level < current_level) {
                ++result.backjumps;
                if (current_level - target_level > 1) {
                    ++result.nonchronological_backjumps;
                }
            }
            backtrack(learned.second);
            learned_literals.push_back(std::move(learned.first));
            const auto& literals = learned_literals.back();
            const auto learned_index = watch_positions.size();
            attach_clause(learned_index, {literals.data(), literals.data() + literals.size()});
            ++result.learned_clauses;
            if (limits.record_drat_proof && !record_clause(literals)) {
                result.status = Status::Unknown;
                discard_partial_proof();
                return result;
            }
            if (!enqueue(literals.front(), learned_index)) {
                throw std::logic_error("SAT learned clause is not asserting after backtracking");
            }
            if (limits.restart_search && result.conflicts >= next_restart) {
                if (!trail_limits.empty()) {
                    backtrack(0);
                    ++result.restarts;
                }
                restart_interval = std::min<std::uint64_t>(restart_interval + restart_interval / 2, 1024);
                next_restart = result.conflicts + restart_interval;
            }
            continue;
        }

        std::uint32_t selected = 0;
        if (result.conflicts == 0) {
            // Activity scores are zero and no assignment has been undone.
            // Continue from the first possible unassigned variable.
            while (next_unassigned <= variable_count_ && result.assignment[next_unassigned] >= 0) {
                ++next_unassigned;
            }
            if (next_unassigned <= variable_count_) selected = next_unassigned;
        } else {
            std::uint64_t best_activity = 0;
            for (std::uint32_t variable = 1; variable <= variable_count_; ++variable) {
                if (result.assignment[variable] < 0 &&
                    (selected == 0 || activity[variable] > best_activity)) {
                    selected = variable;
                    best_activity = activity[variable];
                }
            }
        }
        if (selected == 0) {
            for (std::size_t clause_index = 0; clause_index < watch_positions.size(); ++clause_index) {
                bool satisfied = false;
                for (const auto literal : literals_at(clause_index)) {
                    if (value_of(literal) == 1) {
                        satisfied = true;
                        break;
                    }
                }
                if (!satisfied) {
                    throw std::logic_error(
                        "SAT solver produced a model that violates a stored clause");
                }
            }
            for (const auto assumption : assumptions) {
                if (value_of(assumption) != 1) {
                    throw std::logic_error(
                        "SAT solver produced a model that violates an assumption");
                }
            }
            result.status = Status::Satisfiable;
            discard_partial_proof();
            if (retained) {
                // No watches or clause views are read after this point. Reuse
                // only globally entailed clauses from permanent-formula solves.
                constexpr std::size_t maximum_clauses = 1024;
                constexpr std::size_t maximum_literals = 16384;
                std::size_t stored_literals = 0;
                for (const auto& clause : *retained) stored_literals += clause.size();
                for (auto& clause : learned_literals) {
                    if (retained->size() == maximum_clauses) break;
                    if (clause.size() > maximum_literals - stored_literals) continue;
                    stored_literals += clause.size();
                    retained->push_back(std::move(clause));
                }
            }
            return result;
        }
        if (limits.decisions != 0 && result.decisions >= limits.decisions) {
            result.limit_reason = "sat_decisions";
            result.status = Status::Unknown;
            discard_partial_proof();
            return result;
        }
        const auto variable = static_cast<Literal>(selected);
        const auto literal = !saved_phase.empty() && saved_phase[selected] == 0 ? -variable : variable;
        trail_limits.push_back(trail.size());
        ++result.decisions;
        if (!enqueue(literal, kNoClause)) {
            throw std::logic_error("SAT decision attempted to contradict an assigned variable");
        }
    }
}

const char* status_name(Status status) noexcept {
    switch (status) {
    case Status::Satisfiable: return "SAT";
    case Status::Unsatisfiable: return "UNSAT";
    case Status::Unknown: return "UNKNOWN";
    }
    return "UNKNOWN";
}

} // namespace q3a::sat
