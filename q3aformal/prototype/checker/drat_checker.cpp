#include "drat_checker.hpp"
#include "checker_input.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <limits>
#include <new>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace q3a::checker {
namespace {

using Literal = std::int32_t;
using Clause = std::vector<Literal>;
using Formula = std::vector<Clause>;

struct ParsedFormula {
    std::uint32_t variables = 0;
    Formula clauses;
};

using detail::ResourceLimitError;
using detail::MemoryPoller;
using detail::append_allocation;

std::int64_t parse_integer(const std::string& token, const std::string& where) {
    std::int64_t value = 0;
    const auto parsed = std::from_chars(
        token.data(), token.data() + token.size(), value);
    if (token.empty() || parsed.ec != std::errc{} ||
        parsed.ptr != token.data() + token.size()) {
        throw std::runtime_error(where + ": malformed integer '" + token + "'");
    }
    return value;
}

bool literal_less(Literal left, Literal right) {
    const auto left_variable = left < 0 ? -static_cast<std::int64_t>(left) : left;
    const auto right_variable = right < 0 ? -static_cast<std::int64_t>(right) : right;
    return left_variable == right_variable ? left < right : left_variable < right_variable;
}

Clause normalize(Clause clause) {
    std::sort(clause.begin(), clause.end(), literal_less);
    clause.erase(std::unique(clause.begin(), clause.end()), clause.end());
    return clause;
}

bool tautological(const Clause& clause) {
    return std::adjacent_find(clause.begin(), clause.end(), [](Literal left, Literal right) {
        return left == -right;
    }) != clause.end();
}

ParsedFormula parse_dimacs(std::istream& input, const CheckerLimits& limits, MemoryPoller& memory) {
    ParsedFormula result;
    bool saw_header = false;
    std::uint64_t declared_clauses = 0;
    std::uint64_t total_literals = 0;
    Clause current_clause;
    std::string line;
    std::size_t line_number = 0;
    while (detail::read_bounded_line(input, line, limits, "checker DIMACS input")) {
        memory.poll(line.size());
        ++line_number;
        std::istringstream row(line);
        std::string token;
        if (!(row >> token)) continue;
        if (token == "c") continue;
        if (token == "p") {
            if (saw_header || !result.clauses.empty() || !current_clause.empty()) {
                throw std::runtime_error("DIMACS line " + std::to_string(line_number) +
                    ": duplicate or misplaced problem header");
            }
            std::string format;
            std::string variable_token;
            std::string clause_token;
            std::string extra;
            if (!(row >> format >> variable_token >> clause_token) ||
                (row >> extra) || format != "cnf") {
                throw std::runtime_error("DIMACS line " + std::to_string(line_number) +
                    ": expected 'p cnf <variables> <clauses>'");
            }
            const auto variables = parse_integer(variable_token, "DIMACS header");
            const auto clauses = parse_integer(clause_token, "DIMACS header");
            if (variables < 0 || variables > std::numeric_limits<Literal>::max() ||
                clauses < 0) {
                throw std::runtime_error("DIMACS header count is outside the supported range");
            }
            if (static_cast<std::uint64_t>(variables) > limits.maximum_variables) {
                throw ResourceLimitError("DRAT checker variable limit exceeded");
            }
            if (static_cast<std::uint64_t>(clauses) > limits.maximum_cnf_clauses) {
                throw ResourceLimitError("DRAT checker CNF clause limit exceeded");
            }
            result.variables = static_cast<std::uint32_t>(variables);
            declared_clauses = static_cast<std::uint64_t>(clauses);
            saw_header = true;
            continue;
        }
        if (!saw_header) {
            throw std::runtime_error("DIMACS data appears before the problem header");
        }

        do {
            if (result.clauses.size() == declared_clauses) {
                throw std::runtime_error("DIMACS clause count disagrees with the problem header");
            }
            const auto value = parse_integer(token,
                "DIMACS line " + std::to_string(line_number));
            if (value == 0) {
                memory.poll(append_allocation(result.clauses));
                result.clauses.push_back(normalize(std::move(current_clause)));
                current_clause.clear();
                continue;
            }
            if (value < std::numeric_limits<Literal>::min() ||
                value > std::numeric_limits<Literal>::max()) {
                throw std::runtime_error("DIMACS literal is outside the supported range");
            }
            const auto variable = value < 0 ? -value : value;
            if (variable == 0 ||
                static_cast<std::uint64_t>(variable) > result.variables) {
                throw std::runtime_error("DIMACS literal references an undeclared variable");
            }
            if (total_literals >= limits.maximum_cnf_literals) {
                throw ResourceLimitError("DRAT checker CNF literal limit exceeded");
            }
            ++total_literals;
            memory.poll(append_allocation(current_clause));
            current_clause.push_back(static_cast<Literal>(value));
        } while (row >> token);
    }
    if (input.bad() || !input.eof()) throw std::runtime_error("failed while reading checker DIMACS input");
    if (!saw_header) throw std::runtime_error("DIMACS input has no problem header");
    if (!current_clause.empty()) {
        throw std::runtime_error("DIMACS input ends before a clause terminator 0");
    }
    if (result.clauses.size() != declared_clauses) {
        throw std::runtime_error("DIMACS clause count disagrees with the problem header");
    }
    return result;
}

bool literal_true(const std::vector<std::int8_t>& assignment, Literal literal) {
    const auto variable = static_cast<std::size_t>(
        literal < 0 ? -static_cast<std::int64_t>(literal) : literal);
    const auto value = assignment[variable];
    return value >= 0 && ((literal > 0) == (value != 0));
}

bool literal_false(const std::vector<std::int8_t>& assignment, Literal literal) {
    const auto variable = static_cast<std::size_t>(
        literal < 0 ? -static_cast<std::int64_t>(literal) : literal);
    const auto value = assignment[variable];
    return value >= 0 && ((literal > 0) != (value != 0));
}

std::size_t literal_index(Literal literal) {
    const auto variable = static_cast<std::size_t>(
        literal < 0 ? -static_cast<std::int64_t>(literal) : literal);
    return variable * 2 + (literal < 0 ? 1 : 0);
}

// Clause indices and watch slots remain stable across proof records.
class RupDatabase {
public:
    RupDatabase(Formula& formula, std::uint32_t variables, MemoryPoller& memory)
        : formula_(formula), memory_(memory) {
        const auto slots = std::uint64_t{variables} + 1;
        memory_.check(slots * (sizeof(std::int8_t) + sizeof(Literal) + 2 * sizeof(WatchId)) +
            formula_.size() * (2 * sizeof(Watch) + sizeof(bool)));
        assignment_.assign(static_cast<std::size_t>(slots), -1);
        trail_.reserve(static_cast<std::size_t>(slots));
        heads_.assign(static_cast<std::size_t>(slots) * 2, no_watch);
        check_clause_index(formula_.size());
        watches_.reserve(formula_.size() * 2);
        live_.reserve(formula_.size());
        for (std::size_t row = 0; row < formula_.size(); ++row) attach(row);
    }

    bool rup(const Clause& candidate) {
        if (!roots_valid_) rebuild_roots();
        if (root_conflict_) return true;
        const auto root_size = trail_.size();
        bool conflict = false;
        for (const auto literal : candidate) {
            if (!enqueue(-literal)) {
                conflict = true;
                break;
            }
        }
        if (!conflict) conflict = propagate(root_size);
        rollback(root_size);
        return conflict;
    }

    bool rat(const Clause& candidate) {
        // Any literal may be the RAT pivot. The input may have been normalized.
        for (const auto pivot : candidate) {
            bool valid = true;
            for (std::size_t row = 0; row < formula_.size(); ++row) {
                memory_.poll();
                if (!live_[row]) continue;
                const auto& clause = formula_[row];
                if (!std::binary_search(clause.begin(), clause.end(), -pivot, literal_less)) continue;
                Clause resolvent;
                memory_.poll((candidate.size() + clause.size()) * sizeof(Literal));
                resolvent.reserve(candidate.size() + clause.size());
                for (const auto literal : candidate) {
                    if (literal != pivot) resolvent.push_back(literal);
                }
                for (const auto literal : clause) {
                    if (literal != -pivot) resolvent.push_back(literal);
                }
                resolvent = normalize(std::move(resolvent));
                if (!tautological(resolvent) && !rup(resolvent)) {
                    valid = false;
                    break;
                }
            }
            if (valid) return true;
        }
        return false;
    }

    void add(Clause clause) {
        check_clause_index(formula_.size() + 1);
        memory_.poll(append_allocation(formula_));
        formula_.push_back(std::move(clause));
        attach(formula_.size() - 1);
    }

    bool erase(const Clause& clause) {
        for (std::size_t row = 0; row < formula_.size(); ++row) {
            memory_.poll();
            if (!live_[row] || formula_[row] != clause) continue;
            live_[row] = false;
            roots_valid_ = false;
            if (clause.empty()) --empty_clauses_;
            Clause{}.swap(formula_[row]);
            return true;
        }
        return false;
    }

private:
    using WatchId = std::uint32_t;
    static constexpr auto no_watch = std::numeric_limits<WatchId>::max();
    struct Watch {
        WatchId next = no_watch;
        std::uint32_t position = 0;
    };

    static void check_clause_index(std::size_t count) {
        if (count > static_cast<std::size_t>(no_watch) / 2)
            throw ResourceLimitError("DRAT checker watch index limit exceeded");
    }

    void attach(std::size_t row) {
        memory_.poll(append_allocation(live_));
        live_.push_back(true);
        // Two slots per row let a watch recover both its clause and peer.
        if (watches_.capacity() - watches_.size() < 2) {
            const auto capacity = std::max(watches_.size() + 2, watches_.capacity() * 2);
            memory_.check(std::uint64_t{capacity} * sizeof(Watch));
            watches_.reserve(capacity);
        }
        watches_.resize(watches_.size() + 2);
        const auto& clause = formula_[row];
        const auto root_size = trail_.size();
        const bool have_roots = roots_valid_ && !root_conflict_;
        if (clause.empty()) {
            ++empty_clauses_;
            root_conflict_ = true;
        } else if (clause.size() == 1) {
            memory_.poll(append_allocation(units_));
            units_.push_back(static_cast<WatchId>(row));
            if (have_roots) root_conflict_ = !enqueue(clause.front()) || propagate(root_size);
        } else {
            std::size_t first = 0;
            std::size_t second = 1;
            if (have_roots) {
                while (first < clause.size() && literal_false(assignment_, clause[first])) ++first;
                if (first == clause.size()) {
                    root_conflict_ = true;
                    first = 0;
                } else {
                    second = first + 1;
                    while (second < clause.size() && literal_false(assignment_, clause[second])) ++second;
                }
            }
            const bool root_unit = second == clause.size();
            if (root_unit) second = first == 0 ? 1 : 0;
            link(static_cast<WatchId>(2 * row), clause[first], static_cast<std::uint32_t>(first));
            link(static_cast<WatchId>(2 * row + 1), clause[second], static_cast<std::uint32_t>(second));
            if (root_unit) root_conflict_ = !enqueue(clause[first]) || propagate(root_size);
        }
    }

    void link(WatchId id, Literal literal, std::uint32_t position) {
        auto& head = heads_[literal_index(literal)];
        watches_[id] = {head, position};
        head = id;
    }

    bool enqueue(Literal literal) {
        auto& current = assignment_[literal_index(literal) / 2];
        const auto value = static_cast<std::int8_t>(literal > 0);
        if (current >= 0) return current == value;
        current = value;
        trail_.push_back(literal);
        return true;
    }

    void rollback(std::size_t size) {
        for (auto index = size; index < trail_.size(); ++index)
            assignment_[literal_index(trail_[index]) / 2] = -1;
        trail_.resize(size);
    }

    void rebuild_roots() {
        rollback(0);
        roots_valid_ = true;
        root_conflict_ = empty_clauses_ != 0;
        if (root_conflict_) return;
        for (const auto row : units_) {
            memory_.poll();
            if (live_[row] && !enqueue(formula_[row].front())) {
                root_conflict_ = true;
                return;
            }
        }
        root_conflict_ = propagate(0);
    }

    bool propagate(std::size_t head) {
        for (; head < trail_.size(); ++head) {
            memory_.poll();
            const auto falsified = static_cast<Literal>(-trail_[head]);
            auto* next = &heads_[literal_index(falsified)];
            std::size_t scanned = 0;
            while (*next != no_watch) {
                // Propagation uses preallocated storage. Check long watch lists
                // periodically so a single variable cannot defer cancellation.
                if (++scanned % 4096 == 0) memory_.check();
                const auto id = *next;
                auto& watch = watches_[id];
                const auto row = id / 2;
                if (!live_[row]) {
                    *next = watch.next;
                    continue;
                }

                const auto& clause = formula_[row];
                const auto peer = watches_[id ^ 1U].position;
                const auto other = clause[peer];
                if (literal_true(assignment_, other)) {
                    next = &watch.next;
                    continue;
                }

                std::size_t replacement = 0;
                while (replacement < clause.size() &&
                    (replacement == peer || replacement == watch.position ||
                     literal_false(assignment_, clause[replacement]))) ++replacement;
                if (replacement < clause.size()) {
                    *next = watch.next;
                    link(id, clause[replacement], static_cast<std::uint32_t>(replacement));
                } else {
                    if (!enqueue(other)) return true;
                    next = &watch.next;
                }
            }
        }
        return false;
    }

    Formula& formula_;
    MemoryPoller& memory_;
    std::vector<std::int8_t> assignment_;
    std::vector<Literal> trail_;
    std::vector<WatchId> heads_;
    std::vector<Watch> watches_;
    std::vector<bool> live_;
    std::vector<WatchId> units_;
    std::size_t empty_clauses_ = 0;
    bool roots_valid_ = false;
    bool root_conflict_ = false;
};

struct ProofRecord {
    bool deletion = false;
    Clause clause;
};

ProofRecord parse_proof_record(std::istringstream& row, std::string token,
                               std::size_t line_number, std::uint32_t variables,
                               std::uint64_t& total_literals, const CheckerLimits& limits,
                               MemoryPoller& memory) {
    ProofRecord record;
    if (token == "d") {
        record.deletion = true;
        if (!(row >> token)) {
            throw std::runtime_error("DRAT line " + std::to_string(line_number) +
                ": deletion record has no clause");
        }
    }
    bool terminated = false;
    for (;;) {
        const auto value = parse_integer(token,
            "DRAT line " + std::to_string(line_number));
        if (value == 0) {
            terminated = true;
            std::string extra;
            if (row >> extra) {
                throw std::runtime_error("DRAT line " + std::to_string(line_number) +
                    ": tokens appear after clause terminator 0");
            }
            break;
        }
        if (value < std::numeric_limits<Literal>::min() ||
            value > std::numeric_limits<Literal>::max()) {
            throw std::runtime_error("DRAT literal is outside the supported range");
        }
        const auto variable = value < 0 ? -value : value;
        if (static_cast<std::uint64_t>(variable) > variables) {
            throw std::runtime_error("DRAT literal references an undeclared variable");
        }
        if (total_literals >= limits.maximum_proof_literals) {
            throw ResourceLimitError("DRAT checker proof literal limit exceeded");
        }
        ++total_literals;
        memory.poll(append_allocation(record.clause));
        record.clause.push_back(static_cast<Literal>(value));
        if (!(row >> token)) break;
    }
    if (!terminated) {
        throw std::runtime_error("DRAT line " + std::to_string(line_number) +
            ": clause has no terminating 0");
    }
    record.clause = normalize(std::move(record.clause));
    return record;
}

} // namespace

CheckResult verify_drat_records(std::istream& cnf_input,
                                const ProofLineReader& next_line,
                                const CheckerLimits& limits,
                                std::optional<std::uint64_t> declared_records) {
    try {
        if (declared_records && *declared_records == 0) {
            throw std::runtime_error("artifact requires at least one proof record");
        }
        MemoryPoller memory(limits);
        memory.check();
        auto formula = parse_dimacs(cnf_input, limits, memory);
        RupDatabase database(formula.clauses, formula.variables, memory);
        bool derived_empty = false;
        std::uint64_t checked_records = 0;
        std::uint64_t total_literals = 0;
        std::size_t line_number = 0;
        std::string line;
        while (next_line(line)) {
            memory.poll(line.size());
            ++line_number;
            std::istringstream row(line);
            std::string token;
            if (!(row >> token) || token == "c") continue;
            if (declared_records && checked_records == *declared_records) {
                throw std::runtime_error("proof_records does not match the artifact body");
            }
            if (checked_records >= limits.maximum_proof_records) {
                throw ResourceLimitError("DRAT checker proof record limit exceeded");
            }
            if (derived_empty) {
                throw std::runtime_error("proof contains a record after the empty clause");
            }
            auto record = parse_proof_record(row, std::move(token), line_number,
                                            formula.variables, total_literals, limits, memory);
            ++checked_records;
            if (record.deletion) {
                if (!database.erase(record.clause)) {
                    throw std::runtime_error("DRAT line " + std::to_string(line_number) + ": deletion record names a clause not in the database");
                }
                continue;
            }
            if (!database.rup(record.clause) && !database.rat(record.clause)) {
                throw std::runtime_error("DRAT line " + std::to_string(line_number) + ": added clause is neither RUP nor RAT");
            }
            derived_empty = record.clause.empty();
            database.add(std::move(record.clause));
        }
        if (declared_records && checked_records != *declared_records) {
            throw std::runtime_error("proof_records does not match the artifact body");
        }
        if (!derived_empty) {
            throw std::runtime_error("incomplete DRAT proof: empty clause was not derived");
        }
        memory.check();
        return {true, checked_records, "DRAT proof accepted"};
    } catch (const ResourceLimitError& error) {
        return {false, 0, error.what(), true};
    } catch (const std::bad_alloc&) {
        return {false, 0, "DRAT checker memory allocation failed", true};
    } catch (const std::exception& error) {
        return {false, 0, error.what()};
    }
}

CheckResult verify_drat(std::istream& cnf_input, std::istream& proof_input,
                        const CheckerLimits& limits) {
    return verify_drat_records(cnf_input, [&](std::string& line) {
        return detail::read_bounded_line(proof_input, line, limits, "DRAT proof");
    }, limits);
}

} // namespace q3a::checker
