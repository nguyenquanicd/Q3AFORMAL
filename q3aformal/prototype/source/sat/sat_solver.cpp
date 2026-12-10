#include "sat_solver.hpp"
#include "witness_reduction.hpp"
#include "../source_manager/platform_support.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <exception>
#include <limits>
#include <memory>
#include <ostream>
#include <set>
#include <stdexcept>
#include <unordered_map>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <atomic>
#include <filesystem>
#include <fcntl.h>
#include <io.h>
#endif

namespace q3a::sat {

struct Solver::ClauseView {
    const Literal* wide = nullptr;
    const std::uint16_t* narrow = nullptr;
    const Literal* dictionary = nullptr;
    std::size_t count = 0;

    ClauseView(const Literal* first, std::size_t size) : wide(first), count(size) {}
    ClauseView(const std::uint16_t* first, const Literal* lookup, std::size_t size)
        : narrow(first), dictionary(lookup), count(size) {}

    std::size_t size() const noexcept { return count; }
    Literal front() const noexcept { return (*this)[0]; }
    Literal operator[](std::size_t position) const noexcept {
        if (!narrow) return wide[position];
        const auto slot = narrow[position];
        const auto variable = dictionary[slot >> 1U];
        return (slot & 1U) != 0 ? -variable : variable;
    }

    struct Iterator {
        const ClauseView* clause;
        std::size_t position;
        Literal operator*() const noexcept { return (*clause)[position]; }
        Iterator& operator++() noexcept { ++position; return *this; }
        bool operator!=(const Iterator& other) const noexcept { return position != other.position; }
    };
    Iterator begin() const noexcept { return {this, 0}; }
    Iterator end() const noexcept { return {this, count}; }
};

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

class DecisionActivity {
public:
    DecisionActivity(std::size_t variables, bool sparse, bool prioritize_recent)
        : sparse_(sparse), prioritize_recent_(prioritize_recent),
          dense_(sparse ? 0 : variables + 1, 0) {}

    void bump(std::uint32_t variable) {
        auto& score = sparse_ ? scores_[variable] : dense_[variable];
        if (score > std::numeric_limits<std::uint64_t>::max() - increment_) rescale();
        // Conflict analysis only bumps assigned variables, which are not ranked.
        score += increment_;
    }

    void next_conflict() {
        if (!prioritize_recent_) return;
        if (increment_ > std::numeric_limits<std::uint64_t>::max() / 2) rescale();
        // Increasing the bump is equivalent to decaying previous activity.
        increment_ += std::max<std::uint64_t>(increment_ / 16, 1);
    }

    void assign(std::uint32_t variable) {
        if (uses_ranking()) {
            const auto score = activity(variable);
            if (score) ranked_.erase({score, tie_break(variable)});
        }
    }

    void unassign(std::uint32_t variable) {
        if (uses_ranking()) {
            const auto score = activity(variable);
            if (score) ranked_.emplace(score, tie_break(variable));
        }
    }

    std::uint32_t strongest(const std::vector<std::int8_t>& assignment) const {
        if (uses_ranking()) return ranked_.empty() ? 0 : tie_break(ranked_.rbegin()->second);
        std::uint32_t selected = 0;
        for (std::uint32_t variable = 1; variable < assignment.size(); ++variable) {
            if (assignment[variable] < 0 && (selected == 0 || dense_[variable] > dense_[selected]))
                selected = variable;
        }
        return selected;
    }

private:
    using Rank = std::pair<std::uint64_t, std::uint32_t>;
    static std::uint32_t tie_break(std::uint32_t variable) noexcept {
        return std::numeric_limits<std::uint32_t>::max() - variable;
    }

    bool uses_ranking() const noexcept { return sparse_ || prioritize_recent_; }

    std::uint64_t activity(std::uint32_t variable) const {
        if (!sparse_) return dense_[variable];
        const auto item = scores_.find(variable);
        return item == scores_.end() ? 0 : item->second;
    }

    void rescale() {
        for (auto& score : dense_) score /= 2;
        for (auto& entry : scores_) entry.second /= 2;
        std::set<Rank> refreshed;
        for (const auto& [previous, tie] : ranked_) {
            if (previous > 1) refreshed.emplace(previous / 2, tie);
        }
        ranked_.swap(refreshed);
        increment_ = std::max<std::uint64_t>(1, increment_ / 2);
    }

    bool sparse_;
    bool prioritize_recent_;
    std::uint64_t increment_ = 1;
    std::vector<std::uint64_t> dense_;
    std::unordered_map<std::uint32_t, std::uint64_t> scores_;
    std::set<Rank> ranked_;
};

class ScratchFile {
public:
    ScratchFile() : file_(open_file(), &std::fclose) {
        if (std::setvbuf(file_.get(), nullptr, _IONBF, 0) != 0)
            throw ScratchUnavailable("cannot configure the SAT scratch stream");
    }

    void seek(std::uint64_t offset) {
#ifdef _WIN32
        const auto failed = _fseeki64(file_.get(), static_cast<std::int64_t>(offset), SEEK_SET);
#else
        const auto failed = ::fseeko(file_.get(), static_cast<off_t>(offset), SEEK_SET);
#endif
        if (failed != 0) throw ScratchUnavailable("cannot seek in SAT scratch storage");
    }

    template<typename T> void write(const T* values, std::size_t count) {
        if (std::fwrite(values, sizeof(T), count, file_.get()) != count)
            throw ScratchUnavailable("cannot write SAT scratch storage");
    }

    template<typename T> void read(T* values, std::size_t count) {
        if (std::fread(values, sizeof(T), count, file_.get()) != count)
            throw ScratchUnavailable("cannot read SAT scratch storage");
    }

private:
    static std::FILE* open_file() {
#ifdef _WIN32
        std::error_code error;
        const auto dir = std::filesystem::temp_directory_path(error);
        if (error) throw ScratchUnavailable("cannot locate the SAT scratch directory");
        static std::atomic<unsigned long> sequence{0};
        for (int attempt = 0; attempt < 16; ++attempt) {
            const auto name = dir / (L"q3a-sat-" + std::to_wstring(GetCurrentProcessId()) +
                                    L"-" + std::to_wstring(sequence++) + L".tmp");
            const auto handle = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_RANDOM_ACCESS, nullptr);
            if (handle == INVALID_HANDLE_VALUE) {
                if (GetLastError() == ERROR_FILE_EXISTS) continue;
                break;
            }
            const int fd = _open_osfhandle(reinterpret_cast<std::intptr_t>(handle),
                _O_BINARY | _O_RDWR | _O_NOINHERIT);
            if (fd < 0) {
                CloseHandle(handle);
                break;
            }
            if (auto* file = _fdopen(fd, "w+b")) return file;
            _close(fd);
            break;
        }
#else
        if (auto* file = std::tmpfile()) return file;
#endif
        throw ScratchUnavailable("cannot open temporary storage for SAT data");
    }

    std::unique_ptr<std::FILE, decltype(&std::fclose)> file_;
};

// Adjacent slots form a small cache set. Keep the most recently used
// page when unrolled frames map different pages to the same set.
template<class Slot, std::size_t Capacity>
std::size_t scratch_slot(std::array<Slot, Capacity>& slots, std::size_t index,
                         std::uint64_t key, std::uint64_t& clock) {
    constexpr std::size_t ways = 4;
    static_assert(Capacity % ways == 0);
    const auto first = (index % (Capacity / ways)) * ways;
    auto selected = first;
    for (auto i = first; i < first + ways; ++i) {
        if (slots[i].key == key) {
            selected = i;
            break;
        }
        if (slots[i].age < slots[selected].age) selected = i;
    }
    slots[selected].age = ++clock;
    return selected;
}

class WatchLinkScratch {
public:
    using Link = std::uint32_t;
    static constexpr auto nil = std::numeric_limits<Link>::max();
    static constexpr std::size_t block_links = (16 * 1024) / sizeof(Link);
    static constexpr std::size_t cache_blocks = 1024;
    static constexpr std::size_t expanded_cache_blocks = 4096;

    static std::uint64_t resident_bytes(std::size_t links, std::size_t blocks) noexcept {
        const auto count = block_count(links);
        return std::min(count, blocks) * (block_links * sizeof(Link) + sizeof(CacheSlot)) +
            count * (sizeof(CacheIndex) + sizeof(std::uint8_t));
    }

    explicit WatchLinkScratch(std::size_t links, std::size_t blocks = cache_blocks)
        : written_(block_count(links), 0), resident_(written_.size(), no_slot),
          slots_(std::min(written_.size(), blocks)), pages_(slots_.size() * block_links) {}

    Link get(std::size_t index) {
        return pages_[load(index) * block_links + index % block_links];
    }
    void set(std::size_t index, Link value) {
        const auto slot = load(index);
        pages_[slot * block_links + index % block_links] = value;
        slots_[slot].dirty = true;
    }

private:
    using CacheIndex = std::uint16_t;
    static constexpr auto no_slot = std::numeric_limits<CacheIndex>::max();
    static constexpr auto no_block = std::numeric_limits<std::size_t>::max();
    static_assert(expanded_cache_blocks < no_slot);

    struct CacheSlot {
        std::size_t key = no_block;
        bool referenced = false;
        bool dirty = false;
    };

    static std::size_t block_count(std::size_t links) noexcept {
        return (links + block_links - 1) / block_links;
    }

    std::size_t load(std::size_t index) {
        const auto block = index / block_links;
        if (const auto resident = resident_[block]; resident != no_slot) {
            slots_[resident].referenced = true;
            return resident;
        }
        // A dense reverse index serves hits directly. On a miss, give recently
        // used pages a second chance before evicting the next unreferenced page.
        const auto next = [this] {
            const auto slot = hand_;
            if (++hand_ == slots_.size()) hand_ = 0;
            return slot;
        };
        auto slot_index = next();
        while (slots_[slot_index].referenced) {
            slots_[slot_index].referenced = false;
            slot_index = next();
        }
        auto& slot = slots_[slot_index];
        auto* page = pages_.data() + slot_index * block_links;
        if (slot.dirty) {
            file_.seek(slot.key * block_links * sizeof(Link));
            file_.write(page, block_links);
            written_[static_cast<std::size_t>(slot.key)] = 1;
        }
        if (slot.key != no_block) resident_[slot.key] = no_slot;
        if (written_[block]) {
            file_.seek(std::uint64_t{block} * block_links * sizeof(Link));
            file_.read(page, block_links);
        } else {
            std::fill_n(page, block_links, nil);
        }
        slot = {block, true, false};
        resident_[block] = static_cast<CacheIndex>(slot_index);
        return slot_index;
    }

    ScratchFile file_;
    std::vector<std::uint8_t> written_;
    std::vector<CacheIndex> resident_;
    std::vector<CacheSlot> slots_;
    std::vector<Link> pages_;
    std::size_t hand_ = 0;
};

class WatchLists {
public:
    static constexpr auto no_link = WatchLinkScratch::nil;
    static constexpr auto maximum_clauses = no_link / 2U;

    struct Cursor {
        std::size_t literal;
        std::size_t current;
        std::uint32_t previous = no_link;
    };

    WatchLists(std::size_t literals, std::size_t base_clauses, bool compact, std::size_t scratch_blocks)
        : compact_(compact), lists_(compact ? 0 : literals),
          heads_(compact ? literals : 0, no_link), base_link_count_(compact ? base_clauses * 2 : 0),
          base_links_(scratch_blocks ? 0 : base_link_count_, no_link),
          scratch_(scratch_blocks
              ? std::make_unique<WatchLinkScratch>(base_link_count_, scratch_blocks) : nullptr) {}

    template <typename Clause>
    void add(std::size_t clause, Clause literals) {
        if (compact_ && clause >= base_link_count_ / 2) {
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

    bool tracks_slot() const noexcept { return compact_; }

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
            const auto successor = static_cast<std::uint32_t>(cursor.current);
            if (cursor.previous == no_link) heads_[cursor.literal] = successor;
            else set_link(cursor.previous, successor);
            attach(destination, entry / 2, slot);
        } else {
            auto& list = lists_[cursor.literal];
            attach(destination, list[cursor.current], slot);
            list[cursor.current] = list.back();
            list.pop_back();
        }
    }

private:
    std::uint32_t link(std::size_t index) {
        if (index >= base_link_count_) return learned_links_[index - base_link_count_];
        return scratch_ ? scratch_->get(index) : base_links_[index];
    }

    void set_link(std::size_t index, std::uint32_t value) {
        if (index >= base_link_count_) learned_links_[index - base_link_count_] = value;
        else if (scratch_) scratch_->set(index, value);
        else base_links_[index] = value;
    }

    void attach(std::size_t literal, std::size_t clause, std::size_t slot) {
        if (compact_) {
            const auto entry = static_cast<std::uint32_t>(clause * 2 + slot);
            set_link(entry, heads_[literal]);
            heads_[literal] = entry;
        } else {
            lists_[literal].push_back(clause);
        }
    }

    bool compact_;
    std::vector<std::vector<std::size_t>> lists_;
    std::vector<std::uint32_t> heads_;
    std::size_t base_link_count_;
    std::vector<std::uint32_t> base_links_;
    std::unique_ptr<WatchLinkScratch> scratch_;
    std::deque<std::uint32_t> learned_links_;
};

} // namespace

struct Solver::ClauseScratch {
    void spill(CompactClausePage& page) {
        file.seek(end);
        file.write(page.slots.data(), page.slots.size());
        file.write(page.dictionary.data(), page.dictionary.size());
        page.file_offset = end;
        page.disk_slots = static_cast<std::uint32_t>(page.slots.size());
        page.disk_dictionary = static_cast<std::uint32_t>(page.dictionary.size());
        end += page.scratch_bytes();
        std::vector<std::uint16_t>().swap(page.slots);
        std::vector<Literal>().swap(page.dictionary);
    }

    struct DecodedPage {
        std::uint64_t key = std::numeric_limits<std::uint64_t>::max();
        std::uint64_t age = 0;
        std::vector<std::uint16_t> slots;
        std::vector<Literal> dictionary;
    };

    // The returned view remains valid until another clause lookup.
    const DecodedPage& read(const Solver& solver, const CompactClausePage& page, std::size_t index) {
        auto& cached = index < pinned.size() ? pinned[index]
            : cache[scratch_slot(cache, index, page.file_offset, clock)];
        if (cached.key != page.file_offset) {
            const auto slots_bytes = page.disk_slots > cached.slots.capacity()
                ? std::uint64_t{page.disk_slots} * sizeof(std::uint16_t) : 0;
            const auto dictionary_bytes = page.disk_dictionary > cached.dictionary.capacity()
                ? std::uint64_t{page.disk_dictionary} * sizeof(Literal) : 0;
            if (slots_bytes || dictionary_bytes) {
                const auto required = slots_bytes + dictionary_bytes;
                try {
                    solver.preflight_memory(required);
                } catch (const MemoryBudgetExceeded&) {
                    // Clause views expire at the next lookup. Drop decoded
                    // pages before retrying an allocation under memory pressure.
                    const auto evict = [&](auto& pages) {
                        for (auto& page : pages) {
                            if (&page != &cached) page = {};
                        }
                    };
                    evict(cache);
                    evict(pinned);
                    solver.preflight_memory(required);
                }
            }
            cached.key = std::numeric_limits<std::uint64_t>::max();
            cached.slots.reserve(page.disk_slots);
            cached.slots.resize(page.disk_slots);
            cached.dictionary.reserve(page.disk_dictionary);
            cached.dictionary.resize(page.disk_dictionary);
            file.seek(page.file_offset);
            file.read(cached.slots.data(), cached.slots.size());
            file.read(cached.dictionary.data(), cached.dictionary.size());
            cached.key = page.file_offset;
        }
        return cached;
    }

    std::uint64_t resident_bytes() const noexcept {
        std::uint64_t bytes = 0;
        const auto add_pages = [&](const auto& pages) {
            for (const auto& page : pages) {
                bytes += page.slots.capacity() * sizeof(std::uint16_t) +
                    page.dictionary.capacity() * sizeof(Literal);
            }
        };
        add_pages(cache);
        add_pages(pinned);
        return bytes + pinned.capacity() * sizeof(DecodedPage);
    }

    ScratchFile file;
    std::array<DecodedPage, 64> cache;
    std::vector<DecodedPage> pinned;
    std::uint64_t clock = 0;
    std::uint64_t end = 0;
};

Solver::Solver() = default;

Solver::Solver(std::function<void(std::uint64_t)> memory_check, bool compact_storage,
               bool compress_literal_pages, std::size_t spill_after_pages)
    : memory_check_(std::move(memory_check)), compact_storage_(compact_storage),
      compress_literal_pages_(compress_literal_pages), spill_after_pages_(spill_after_pages) {}

Solver::Solver(Solver&&) = default;
Solver& Solver::operator=(Solver&&) = default;
Solver::~Solver() = default;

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
    auto copy = input_literals;
    normalize_and_store_clause(copy.data(), copy.size());
}

void Solver::add_clause(std::vector<Literal>&& literals) {
    poll_memory(literals.size() * sizeof(Literal));
    auto owned = std::move(literals);
    normalize_and_store_clause(owned.data(), owned.size());
}

void Solver::add_clause(std::initializer_list<Literal> literals) {
    std::array<Literal, 4> local;
    if (literals.size() > local.size()) {
        poll_memory(literals.size() * sizeof(Literal));
        std::vector<Literal> owned(literals);
        normalize_and_store_clause(owned.data(), owned.size());
        return;
    }
    poll_memory();
    if (literals.size() != 0) std::copy(literals.begin(), literals.end(), local.begin());
    normalize_and_store_clause(local.data(), literals.size());
}

void Solver::normalize_and_store_clause(Literal* literals, std::size_t count) {
    if (count == 0) {
        contains_empty_clause_ = true;
        return;
    }
    for (std::size_t index = 0; index < count; ++index) {
        const auto literal = literals[index];
        if (literal == 0) {
            throw std::invalid_argument("SAT clauses cannot contain the DIMACS terminator 0");
        }
        const auto variable = static_cast<std::uint64_t>(
            literal < 0 ? -static_cast<std::int64_t>(literal) : literal);
        if (variable == 0 || variable > variable_count_) {
            throw std::invalid_argument("SAT clause references an undeclared variable");
        }
    }

    const auto ordered = [](Literal left, Literal right) {
        const auto left_var = std::abs(static_cast<std::int64_t>(left));
        const auto right_var = std::abs(static_cast<std::int64_t>(right));
        return left_var == right_var ? left < right : left_var < right_var;
    };
    const auto order_pair = [&](std::size_t first, std::size_t second) {
        if (ordered(literals[second], literals[first])) std::swap(literals[first], literals[second]);
    };
    switch (count) {
    case 1: break;
    case 2:
        order_pair(0, 1);
        break;
    case 3:
        order_pair(0, 1);
        order_pair(1, 2);
        order_pair(0, 1);
        break;
    case 4:
        order_pair(0, 1);
        order_pair(2, 3);
        order_pair(0, 2);
        order_pair(1, 3);
        order_pair(1, 2);
        break;
    default:
        std::sort(literals, literals + count, ordered);
    }
    std::size_t unique_count = 1;
    for (std::size_t index = 1; index < count; ++index) {
        const auto previous = literals[unique_count - 1];
        if (literals[index] == -previous) return; // Tautology.
        if (literals[index] != previous) literals[unique_count++] = literals[index];
    }
    count = unique_count;

    if (compact_storage_) {
        append_compact_clause(literals, count);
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
    reserve_append(clause_literals_, count);
    clause_offsets_.push_back(clause_literals_.size());
    clause_literals_.insert(clause_literals_.end(), literals, literals + count);
}

void Solver::compress_page(CompactClausePage& page) {
    constexpr std::size_t minimum_size = 1024;
    constexpr std::size_t maximum_size = 64 * 1024;
    const auto size = page.literals.size();
    if (size < minimum_size || size > maximum_size) return;
    // A dictionary near half the page size would use as much storage
    // as the original literals. Keep at least one eighth of the bytes.
    const auto max_unique = 3 * size / 8;
    std::size_t table_size = 1;
    while (table_size < 2 * max_unique) table_size *= 2;
    preflight_memory((table_size + size) * sizeof(std::uint16_t) + 2 * max_unique * sizeof(Literal));
    constexpr auto vacant = std::numeric_limits<std::uint16_t>::max();
    std::vector<std::uint16_t> index(table_size, vacant);
    std::vector<Literal> dictionary;
    dictionary.reserve(max_unique);
    std::vector<std::uint16_t> slots;
    slots.reserve(size);
    for (const auto literal : page.literals) {
        const auto variable = literal < 0 ? -literal : literal;
        auto hash = static_cast<std::uint32_t>(variable);
        hash ^= hash >> 16U;
        hash *= 0x7feb352dU;
        hash ^= hash >> 15U;
        std::size_t bucket = hash & (table_size - 1);
        while (index[bucket] != vacant && dictionary[index[bucket]] != variable)
            bucket = (bucket + 1) & (table_size - 1);
        if (index[bucket] == vacant) {
            if (dictionary.size() == max_unique) return;
            index[bucket] = static_cast<std::uint16_t>(dictionary.size());
            dictionary.push_back(variable);
        }
        slots.push_back(static_cast<std::uint16_t>(index[bucket] * 2U + (literal < 0)));
    }
    std::vector<Literal>(dictionary.begin(), dictionary.end()).swap(page.dictionary);
    page.slots.swap(slots);
    std::vector<Literal>().swap(page.literals);
}

void Solver::append_compact_clause(const Literal* literals, std::size_t count) {
    constexpr std::size_t page_size = 64 * 1024;
    const auto clause_index = compact_clause_offsets_.size();
    const auto current_page_size = compact_clause_pages_.empty()
        ? 0 : compact_clause_pages_.back().size();
    // Use the encoded offset range, not vector::capacity(): an allocator may
    // provide more capacity than requested, but offsets are only 16 bits.
    // A clause larger than one page gets a dedicated page at offset zero.
    const bool current_page_is_oversized = current_page_size > page_size;
    const bool clause_fits_page = !current_page_is_oversized &&
        count <= page_size - current_page_size;
    const bool needs_page = compact_clause_pages_.empty() || !clause_fits_page ||
        compact_clause_pages_.back().compressed();
    if (needs_page) {
        if (compress_literal_pages_ && !compact_clause_pages_.empty()) {
            auto& sealed = compact_clause_pages_.back();
            compress_page(sealed);
            if (spill_after_pages_ != 0 && compact_clause_pages_.size() > spill_after_pages_ &&
                !sealed.dictionary.empty()) {
                if (!clause_scratch_) clause_scratch_ = std::make_unique<ClauseScratch>();
                clause_scratch_->spill(sealed);
            }
        }
        if (compact_clause_pages_.size() >= std::numeric_limits<std::uint32_t>::max()) {
            throw std::length_error("SAT literal page index exceeds storage limit");
        }
        const auto capacity = std::max(page_size, count);
        if (memory_check_) memory_check_(capacity * sizeof(Literal));
        std::vector<Literal> page;
        page.reserve(capacity);
        compact_clause_pages_.push_back({clause_index, std::move(page), {}, {}});
    }
    auto& page = compact_clause_pages_.back().literals;
    if (page.size() > std::numeric_limits<std::uint16_t>::max()) {
        throw std::length_error("SAT literal page offset exceeds compact location storage");
    }
    const auto page_index = static_cast<std::uint32_t>(compact_clause_pages_.size() - 1);
    const auto page_offset = static_cast<std::uint16_t>(page.size());
    try {
        compact_clause_offsets_.push_back(page_offset);
        if (clause_index % compact_clause_block_size_ == 0)
            compact_clause_page_anchors_.push_back(page_index);
    } catch (...) {
        compact_clause_offsets_.resize(clause_index);
        if (needs_page) compact_clause_pages_.pop_back();
        throw;
    }
    page.insert(page.end(), literals, literals + count);
}

Solver::ClauseView Solver::permanent_clause(std::size_t index) const {
    if (compact_storage_) {
        const auto block = index / compact_clause_block_size_;
        std::size_t page_index = compact_clause_page_anchors_[block];
        if (page_index + 1 < compact_clause_pages_.size() &&
            compact_clause_pages_[page_index + 1].first_clause <= index) {
            const auto limit = block + 1 == compact_clause_page_anchors_.size()
                ? compact_clause_pages_.size()
                : static_cast<std::size_t>(compact_clause_page_anchors_[block + 1]) + 1;
            const auto begin = compact_clause_pages_.begin();
            const auto after = std::upper_bound(begin + page_index + 1, begin + limit, index,
                [](std::size_t clause, const CompactClausePage& page) { return clause < page.first_clause; });
            page_index = static_cast<std::size_t>(after - begin) - 1;
        }
        const auto offset = compact_clause_offsets_[index];
        const auto& page = compact_clause_pages_[page_index];
        // Every page starts with offset zero, and stored clauses are nonempty.
        const auto next = index + 1 < compact_clause_offsets_.size() ? compact_clause_offsets_[index + 1] : 0;
        const auto end = next == 0 ? page.size() : static_cast<std::size_t>(next);
        if (page.disk_slots) {
            const auto& cached = clause_scratch_->read(*this, page, page_index);
            return {cached.slots.data() + offset, cached.dictionary.data(), end - offset};
        }
        if (page.compressed()) return {page.slots.data() + offset, page.dictionary.data(), end - offset};
        return {page.literals.data() + offset, end - offset};
    }
    const auto end = index + 1 < clause_offsets_.size()
        ? clause_offsets_[index + 1] : clause_literals_.size();
    return {clause_literals_.data() + clause_offsets_[index], end - clause_offsets_[index]};
}

Solver::LiteralStorage Solver::literal_storage() const noexcept {
    LiteralStorage result;
    result.literals = clause_literals_.size();
    result.allocated_bytes = clause_literals_.capacity() * sizeof(Literal);
    for (const auto& page : compact_clause_pages_) {
        result.literals += page.size();
        if (page.compressed()) result.compressed += page.size();
        result.scratch_bytes += page.scratch_bytes();
        result.allocated_bytes += (page.literals.capacity() + page.dictionary.capacity()) * sizeof(Literal)
                                  + page.slots.capacity() * sizeof(std::uint16_t);
    }
    if (clause_scratch_) result.allocated_bytes += clause_scratch_->resident_bytes();
    return result;
}

void Solver::write_dimacs(std::ostream& output) const {
    output << "p cnf " << variable_count_ << ' ' << clause_count() << '\n';
    for (std::size_t index = 0; index < permanent_clause_count(); ++index) {
        for (const auto literal : permanent_clause(index)) output << literal << ' ';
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
                                           const Limits& limits, bool reuse_base_learning,
                                           bool prioritize_goal) {
    const auto original_count = permanent_clause_count();
    const auto original_literals = clause_literals_.size();
    const auto original_anchors = compact_clause_page_anchors_.size();
    const auto original_pages = compact_clause_pages_.size();
    const auto original_tail = original_pages ? compact_clause_pages_.back().size() : 0;
    const auto had_empty_clause = contains_empty_clause_;
    const auto restore = [&]() noexcept {
        if (compact_storage_) {
            compact_clause_page_anchors_.resize(original_anchors);
            compact_clause_offsets_.resize(original_count);
            compact_clause_pages_.resize(original_pages);
            if (original_pages) compact_clause_pages_.back().restore_tail(original_tail);
        } else {
            clause_offsets_.resize(original_count);
            clause_literals_.resize(original_literals);
        }
        contains_empty_clause_ = had_empty_clause;
    };
    try {
        add_clause(literals);
        auto* base_learning = reuse_base_learning && !limits.record_drat_proof
            ? &retained_clauses_ : nullptr;
        auto* preferred_phase = base_learning ? &incremental_phase_ : nullptr;
        auto reduced = !reuse_base_learning && literals.size() >= 5
            ? solve_reduced(limits) : std::nullopt;
        auto result = reduced ? std::move(*reduced) :
            solve_internal(limits, {}, base_learning, false, preferred_phase,
                prioritize_goal ? &literals : nullptr);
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
    std::vector<std::int8_t>().swap(incremental_phase_);
    std::deque<std::uint32_t>().swap(compact_clause_page_anchors_);
    std::deque<std::uint16_t>().swap(compact_clause_offsets_);
    std::vector<CompactClausePage>().swap(compact_clause_pages_);
    clause_scratch_.reset();
    variable_count_ = 0;
    contains_empty_clause_ = false;
    memory_operations_ = 0;
    watch_scratch_bytes_ = 0;
}

std::optional<Result> Solver::solve_reduced(const Limits& limits) const {
    const auto clauses = permanent_clause_count();
    if (!limits.restart_search || limits.record_drat_proof != static_cast<bool>(limits.proof_sink) ||
        !compact_storage_ || clause_scratch_ || contains_empty_clause_ ||
        clauses < 4096 || clauses > 200000 || variable_count_ > 65536) return std::nullopt;
    try {
        // Fall back before recording any proof clauses if the workspace cannot fit.
        preflight_memory(clauses * 160 + std::uint64_t{variable_count_} * 64);
    } catch (const MemoryBudgetExceeded&) {
        return std::nullopt;
    }

    struct ProofRecordLimit {};
    std::uint64_t records = 0;
    const auto emit = [&](const std::vector<Literal>& clause) {
        if (limits.proof_records && records == limits.proof_records) throw ProofRecordLimit{};
        limits.proof_sink(clause);
        ++records;
    };
    const auto checkpoint = [&] { poll_memory(); };
    detail::WitnessReduction reduction(variable_count_, clauses, limits.record_drat_proof
        ? std::function<void(const std::vector<Literal>&)>{emit} : nullptr);
    for (std::size_t index = 0; index < clauses; ++index) {
        checkpoint();
        const auto source = permanent_clause(index);
        std::vector<Literal> terms;
        terms.reserve(source.size());
        for (const auto lit : source) terms.push_back(lit);
        reduction.add(std::move(terms));
    }

    Result answer;
    try {
        if (!reduction.reduce(checkpoint)) {
            answer.status = Status::Unsatisfiable;
            if (limits.record_drat_proof) emit({});
        } else {
            Solver reduced(memory_check_);
            answer = reduction.solve(reduced, limits, checkpoint);
        }
    } catch (const ProofRecordLimit&) {
        answer.status = Status::Unknown;
        answer.limit_reason = "sat_proof_records";
        return answer;
    }
    answer.proof_record_count = answer.status == Status::Unsatisfiable ? records : 0;
    if (answer.status == Status::Satisfiable) {
        for (std::size_t index = 0; index < clauses; ++index) {
            checkpoint();
            bool satisfied = false;
            for (const auto lit : permanent_clause(index)) {
                const auto var = static_cast<std::uint32_t>(lit < 0 ? -lit : lit);
                if ((answer.assignment[var] == 1) == (lit > 0)) {
                    satisfied = true;
                    break;
                }
            }
            if (!satisfied) throw std::logic_error("SAT reduction produced an invalid witness");
        }
    }
    return answer;
}

Result Solver::solve(const Limits& limits,
                     const std::vector<Literal>& assumptions) const {
    if (limits.record_drat_proof && assumptions.empty()) {
        if (auto reduced = solve_reduced(limits)) return std::move(*reduced);
    }
    return solve_internal(limits, assumptions, nullptr);
}

Result Solver::solve_incremental() {
    return solve_incremental({});
}

Result Solver::solve_incremental(const Limits& limits, const std::vector<Literal>& assumptions) {
    if (limits.record_drat_proof)
        throw std::invalid_argument("incremental SAT reuse is unavailable during proof recording");
    return solve_internal(limits, assumptions, &retained_clauses_,
                          assumptions.empty(), &incremental_phase_);
}

Result Solver::solve_internal(const Limits& limits, const std::vector<Literal>& assumptions,
                              std::vector<std::vector<Literal>>* retained, bool retain_learned,
                              std::vector<std::int8_t>* preferred_phase,
                              const std::vector<Literal>* goal_order) const {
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
    const auto base_links = compact ? base_clauses * 2 : 0;
    const auto base_link_bytes = std::uint64_t{base_links} * sizeof(std::uint32_t);
    const bool use_watch_scratch = limits.watch_scratch_minimum_bytes != 0 &&
        base_link_bytes >= limits.watch_scratch_minimum_bytes;
    const bool rank_recent_conflicts = !use_watch_scratch &&
        (!limits.record_drat_proof || limits.proof_sink) && limits.restart_search && variable_slots <= 65536;
    // Resident clause pages stay immutable during a solve. A view into a
    // scratch page cannot be cached because its backing slot may be evicted.
    const bool cache_resident_clauses = compact_storage_ && !clause_scratch_ && permanent <= 131072;
    watch_scratch_bytes_ = use_watch_scratch ? base_link_bytes : 0;
    // Small scratch solves need a cache smaller than the links they replace.
    const auto proportional_blocks = std::max<std::size_t>(1, base_links / (4 * WatchLinkScratch::block_links));
    auto scratch_blocks = use_watch_scratch
        ? std::min(WatchLinkScratch::cache_blocks, proportional_blocks) : 0;
    if (memory_check_) {
        const auto watch_head_size = compact ? sizeof(std::uint32_t) : sizeof(std::vector<std::size_t>);
        const auto reason_index_size = compact ? sizeof(std::uint32_t) : sizeof(std::size_t);
        const auto variable_storage = variable_slots *
            (2 * watch_head_size + reason_index_size + sizeof(std::uint32_t) +
             (use_watch_scratch ? 0 : sizeof(std::uint64_t)) + sizeof(Literal) + sizeof(std::int8_t) * (limits.restart_search ? 2 : 1));
        const auto clause_storage = compact ? sizeof(ClauseWatchPositions::Small) : sizeof(WatchPositions);
        // Reserve space for the activity tree and a second tree during rescaling.
        constexpr auto rank_node_estimate = 64U;
        const auto rank_storage = rank_recent_conflicts ? variable_slots * 2 * rank_node_estimate : 0;
        const auto clause_views = cache_resident_clauses ? permanent * sizeof(ClauseView) : 0;
        const auto other_storage = variable_storage + base_clauses * clause_storage +
            rank_storage + clause_views;
        auto link_storage = base_link_bytes;
        if (use_watch_scratch) {
            constexpr auto expanded = WatchLinkScratch::expanded_cache_blocks;
            const auto expanded_storage = WatchLinkScratch::resident_bytes(base_links, expanded);
            const auto default_storage = WatchLinkScratch::resident_bytes(base_links, scratch_blocks);
            // Prefer the immutable clause pages when all spilled pages fit
            // alongside the default mutable watch cache and search allocations.
            constexpr std::uint64_t search_reserve = 32 * 1024 * 1024;
            const auto page_count = compact_clause_pages_.size();
            const auto page_storage = clause_scratch_ && clause_scratch_->pinned.empty()
                ? clause_scratch_->end + page_count * sizeof(ClauseScratch::DecodedPage) : 0;
            if (page_storage && limits.watch_scratch_cache_fits &&
                limits.watch_scratch_cache_fits(other_storage + default_storage + page_storage + search_reserve)) {
                clause_scratch_->pinned.resize(page_count);
                // Keep the pinned clauses and reserve search headroom first.
                // Remaining capacity can keep more mutable watch pages resident.
                for (auto blocks = expanded; blocks > scratch_blocks; blocks /= 2) {
                    const auto storage = WatchLinkScratch::resident_bytes(base_links, blocks);
                    if (storage == WatchLinkScratch::resident_bytes(base_links, scratch_blocks)) break;
                    if (limits.watch_scratch_cache_fits(other_storage + storage + page_storage + search_reserve)) {
                        scratch_blocks = blocks;
                        break;
                    }
                }
            } else if ((!clause_scratch_ || clause_scratch_->pinned.empty()) &&
                limits.watch_scratch_cache_fits &&
                limits.watch_scratch_cache_fits(other_storage + expanded_storage)) {
                scratch_blocks = expanded;
            }
            link_storage = WatchLinkScratch::resident_bytes(base_links, scratch_blocks);
        }
        memory_check_(other_storage + link_storage);
    }
    Result result;
    struct CaptureInterruptedSearch {
        InterruptedSearch* output;
        const Result& source;
        int exceptions = std::uncaught_exceptions();
        ~CaptureInterruptedSearch() {
            if (output && std::uncaught_exceptions() > exceptions) {
                *output = {true, source.decisions, source.propagations, source.conflicts};
            }
        }
    } capture{limits.interrupted_search, result};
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
    std::vector<ClauseView> resident_clauses;
    if (cache_resident_clauses) {
        resident_clauses.reserve(permanent);
        for (std::size_t index = 0; index < permanent; ++index) {
            poll_memory();
            resident_clauses.push_back(permanent_clause(index));
        }
    }
    std::deque<std::vector<Literal>> learned_literals;
    const auto literals_at = [&](std::size_t index) -> ClauseView {
        if (index < permanent) {
            return cache_resident_clauses ? resident_clauses[index] : permanent_clause(index);
        }
        const auto extra = index - permanent;
        const auto& literals = extra < reused ? (*retained)[extra] : learned_literals[extra - reused];
        return {literals.data(), literals.size()};
    };
    ClauseWatchPositions watch_positions(base_clauses, compact);
    WatchLists watchers(static_cast<std::size_t>(variable_count_) * 2, base_clauses, compact, scratch_blocks);
    const auto attach_clause = [&](std::size_t clause_index, ClauseView literals) {
        watch_positions.add(literals.size() > 1 ? 1 : 0);
        watchers.add(clause_index, literals);
    };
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
    DecisionActivity activity(variable_count_, use_watch_scratch, rank_recent_conflicts);
    std::vector<std::int8_t> saved_phase(limits.restart_search ? result.assignment.size() : 0, 1);
    if (!saved_phase.empty() && preferred_phase) {
        std::copy_n(preferred_phase->begin(), std::min(preferred_phase->size(), saved_phase.size()),
                    saved_phase.begin());
    }
    std::vector<Literal> trail;
    trail.reserve(variable_count_);
    // Each entry stores the trail boundary at which that decision level began.
    std::vector<std::uint32_t> trail_limits;
    std::size_t propagation_head = 0;
    const auto value_of = [&result](Literal literal) -> std::int8_t {
        const auto variable = static_cast<std::size_t>(
            literal < 0 ? -static_cast<std::int64_t>(literal) : literal);
        const auto value = result.assignment[variable];
        if (value < 0) return -1;
        return static_cast<std::int8_t>((literal > 0) == (value != 0) ? 1 : 0);
    };
    const auto enqueue = [&result, &trail, &value_of, &decision_level, &activity,
                          &set_reason, &trail_limits](Literal literal,
                                                   std::size_t reason_clause) {
        const auto existing = value_of(literal);
        if (existing >= 0) return existing == 1;
        const auto variable = static_cast<std::size_t>(
            literal < 0 ? -static_cast<std::int64_t>(literal) : literal);
        result.assignment[variable] = literal > 0 ? 1 : 0;
        activity.assign(static_cast<std::uint32_t>(variable));
        decision_level[variable] = static_cast<std::uint32_t>(trail_limits.size());
        set_reason(variable, reason_clause);
        trail.push_back(literal);
        return true;
    };
    // Watch links and the propagation trail already have reserved storage.
    // Scratch-page growth and wide watch positions retain their own preflights.
    const bool tune_propagation = (rank_recent_conflicts || use_watch_scratch) &&
        !retained && assumptions.empty();
    std::uint32_t propagation_poll = 0;
    const auto propagate = [&]() {
        const auto budget = [&] {
            if (!tune_propagation || ++propagation_poll % 16 == 0) poll_memory();
        };
        while (propagation_head < trail.size()) {
            budget();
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
                budget();
                const auto clause_index = watchers.clause(watch);
                const auto literals = literals_at(clause_index);
                const auto clause = literals.size() == 2 ? WatchPositions{0, 1}
                                                         : watch_positions.get(clause_index);
                // Compact links encode the watch slot in their low bit.
                const bool watch_a_is_falsified = watchers.tracks_slot()
                    ? (watch.current & 1U) == 0 : literals[clause.watch_a] == falsified;
                const auto false_watch = watch_a_is_falsified
                    ? clause.watch_a : clause.watch_b;
                const auto other_watch = watch_a_is_falsified
                    ? clause.watch_b : clause.watch_a;
                const auto other_literal = literals[other_watch];

                if (value_of(other_literal) == 1) {
                    watchers.advance(watch);
                    continue;
                }

                if (literals.size() == 2) {
                    if (!enqueue(other_literal, clause_index))
                        return PropagationResult{PropagationKind::Conflict, clause_index};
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
                    if (use_watch_scratch && replacement >= std::numeric_limits<std::uint8_t>::max()) {
                        preflight_memory(0);
                    }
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

    // Load each base clause once. Unit clauses are assigned permanently at
    // level zero, so they only need a reason index, not a watch.
    for (std::size_t clause_index = 0; clause_index < base_clauses; ++clause_index) {
        poll_memory();
        const auto literals = literals_at(clause_index);
        if (literals.size() != 1) {
            attach_clause(clause_index, literals);
            continue;
        }
        watch_positions.add(0);
        if (!enqueue(literals.front(), clause_index)) {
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
    std::uint32_t next_unassigned = 1;
    const auto backtrack = [&result, &trail, &propagation_head, &activity, &next_unassigned,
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
            const auto id = static_cast<std::uint32_t>(variable);
            next_unassigned = std::min(next_unassigned, id);
            activity.unassign(id);
            decision_level[variable] = 0;
            set_reason(variable, kNoClause);
        }
        trail_limits.resize(target_level);
        propagation_head = std::min(propagation_head, trail.size());
    };

    // Resolve the conflict graph backward through the trail until one current
    // decision-level literal remains (the 1-UIP asserting literal).
    std::vector<std::uint8_t> seen;
    // Reason minimization and clause collection serve bounded searches
    // without retained clauses or proof logging. The ordinary proof path
    // keeps its original clause sequence and watch storage.
    const bool tune_cdcl = rank_recent_conflicts && !compact && !retained && assumptions.empty();
    std::vector<std::uint8_t> learned_members(tune_cdcl ? variable_slots : 0, 0);
    std::vector<std::uint32_t> glue_levels;
    const auto variable_of = [](Literal lit) { return static_cast<std::uint32_t>(lit < 0 ? -lit : lit); };
    const auto minimize_clause = [&](std::vector<Literal>& learned) {
        if (!tune_cdcl || learned.size() < 3) return;
        // A literal can be dropped only if its reason chain terminates in
        // level-zero facts or variables in the rest of the learned clause.
        for (const auto lit : learned) learned_members[variable_of(lit)] = 1;
        const auto implied = [&](const auto& self, std::uint32_t var, unsigned depth, unsigned& nodes) -> bool {
            const auto reason = reason_at(var);
            if (reason == kNoClause || depth == 24 || nodes == 0) return false;
            --nodes;
            for (const auto lit : literals_at(reason)) {
                const auto dependency = variable_of(lit);
                if (dependency == var || decision_level[dependency] == 0 || learned_members[dependency]) continue;
                if (!self(self, dependency, depth + 1, nodes)) return false;
            }
            return true;
        };
        std::size_t kept = 1;
        for (std::size_t i = 1; i < learned.size(); ++i) {
            const auto lit = learned[i];
            const auto var = variable_of(lit);
            unsigned nodes = 128;
            if (!implied(implied, var, 0, nodes)) learned[kept++] = lit;
            else learned_members[var] = 0;
        }
        learned.resize(kept);
        for (const auto lit : learned) learned_members[variable_of(lit)] = 0;
    };
    const auto analyze_conflict = [&](std::size_t conflict_clause) {
        const auto current_level = trail_limits.size();
        if (seen.empty()) {
            poll_memory(variable_slots);
            seen.resize(static_cast<std::size_t>(variable_slots), 0);
        }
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
                activity.bump(static_cast<std::uint32_t>(variable));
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
            // Resolution has already cleared current-level marks. The
            // remaining marks are exactly the lower-level learned literals.
            for (std::size_t index = 1; index < learned.size(); ++index) {
                const auto literal = learned[index];
                const auto variable = static_cast<std::size_t>(
                    literal < 0 ? -static_cast<std::int64_t>(literal) : literal);
                seen[variable] = 0;
            }
        }
        minimize_clause(learned);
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

    std::deque<std::uint32_t> learned_glue;
    std::uint64_t next_reduction = 6000;
    const auto collect_learned = [&] {
        // At level zero only current root reasons must survive. Keep stable
        // base-clause indices and remap root reasons when compacting the rest.
        std::vector<bool> keep(learned_literals.size(), false);
        for (const auto lit : trail) {
            const auto reason = reason_at(variable_of(lit));
            if (reason != kNoClause && reason >= base_clauses) keep[reason - base_clauses] = true;
        }
        std::vector<std::size_t> candidates;
        for (std::size_t i = 0; i < keep.size(); ++i) {
            if (!keep[i] && learned_literals[i].size() > 2 && learned_glue[i] > 2) candidates.push_back(i);
        }
        if (candidates.size() < 500) return;
        const auto middle = candidates.begin() + candidates.size() / 2;
        std::nth_element(candidates.begin(), middle, candidates.end(), [&](auto left, auto right) {
            if (learned_glue[left] != learned_glue[right]) return learned_glue[left] < learned_glue[right];
            return left > right;
        });
        for (auto i = candidates.begin(); i != middle; ++i) keep[*i] = true;
        for (std::size_t i = 0; i < keep.size(); ++i) {
            if (learned_literals[i].size() <= 2 || learned_glue[i] <= 2) keep[i] = true;
        }
        preflight_memory(variable_slots * 2 * sizeof(std::vector<std::size_t>) +
            (base_clauses + keep.size()) * (sizeof(WatchPositions) + 2 * sizeof(std::size_t)));
        std::vector<std::size_t> remap(keep.size(), kNoClause);
        std::deque<std::vector<Literal>> surviving;
        std::deque<std::uint32_t> glue;
        for (std::size_t i = 0; i < keep.size(); ++i) {
            if (!keep[i]) continue;
            remap[i] = surviving.size() + base_clauses;
            surviving.push_back(std::move(learned_literals[i]));
            glue.push_back(learned_glue[i]);
        }
        for (const auto lit : trail) {
            const auto var = variable_of(lit);
            const auto reason = reason_at(var);
            if (reason == kNoClause || reason < base_clauses) continue;
            const auto replacement = remap[reason - base_clauses];
            if (replacement == kNoClause) throw std::logic_error("SAT collection dropped a root reason");
            set_reason(var, replacement);
        }
        learned_literals.swap(surviving);
        learned_glue.swap(glue);
        watch_positions = ClauseWatchPositions(base_clauses, compact);
        watchers = WatchLists(static_cast<std::size_t>(variable_count_) * 2, base_clauses, compact, 0);
        for (std::size_t i = 0; i < base_clauses + learned_literals.size(); ++i) {
            poll_memory();
            auto clause = literals_at(i);
            if (clause.size() == 1) watch_positions.add(0);
            else attach_clause(i, clause);
        }
        propagation_head = 0;
    };
    std::uint64_t restart_interval = 64;
    std::uint64_t next_restart = restart_interval;
    Literal active_goal = 0;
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
            activity.next_conflict();
            const auto current_level = trail_limits.size();
            const auto target_level = learned.second;
            if (target_level < current_level) {
                ++result.backjumps;
                if (current_level - target_level > 1) {
                    ++result.nonchronological_backjumps;
                }
            }
            if (tune_cdcl) {
                glue_levels.clear();
                for (const auto lit : learned.first) glue_levels.push_back(decision_level[variable_of(lit)]);
                std::sort(glue_levels.begin(), glue_levels.end());
                const auto last = std::unique(glue_levels.begin(), glue_levels.end());
                learned_glue.push_back(static_cast<std::uint32_t>(last - glue_levels.begin()));
            }
            backtrack(learned.second);
            learned_literals.push_back(std::move(learned.first));
            const auto& literals = learned_literals.back();
            const auto learned_index = watch_positions.size();
            attach_clause(learned_index, {literals.data(), literals.size()});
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
                if (tune_cdcl && result.conflicts >= next_reduction) {
                    collect_learned();
                    next_reduction = result.conflicts + 2500;
                }
            }
            continue;
        }

        Literal goal_choice = 0;
        if (goal_order && (active_goal == 0 || value_of(active_goal) != 1)) {
            active_goal = 0;
            for (auto it = goal_order->rbegin(); it != goal_order->rend(); ++it) {
                const auto value = value_of(*it);
                if (value == 1) {
                    active_goal = *it;
                    goal_choice = 0;
                    break;
                }
                if (value < 0 && goal_choice == 0) goal_choice = *it;
            }
            if (goal_choice != 0) active_goal = goal_choice;
        }
        std::uint32_t selected = goal_choice == 0
            ? (result.conflicts == 0 ? 0 : activity.strongest(result.assignment))
            : static_cast<std::uint32_t>(goal_choice < 0 ? -goal_choice : goal_choice);
        if (selected == 0) {
            // With no positive ranked candidate, use the same lowest-ID
            // ordering as dense scores. Backtracking rewinds this cursor.
            while (next_unassigned <= variable_count_ && result.assignment[next_unassigned] >= 0)
                ++next_unassigned;
            if (next_unassigned <= variable_count_) selected = next_unassigned;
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
            if (preferred_phase) {
                constexpr std::size_t phase_cache_limit = 1024 * 1024;
                const auto cached = std::min(result.assignment.size(), phase_cache_limit);
                if (cached > preferred_phase->capacity()) poll_memory(cached);
                preferred_phase->assign(result.assignment.begin(), result.assignment.begin() + cached);
            }
            if (retain_learned) {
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
        const auto& phases = !saved_phase.empty() || !preferred_phase ? saved_phase : *preferred_phase;
        const auto literal = goal_choice != 0 ? goal_choice
            : selected < phases.size() && phases[selected] == 0 ? -variable : variable;
        trail_limits.push_back(static_cast<std::uint32_t>(trail.size()));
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
