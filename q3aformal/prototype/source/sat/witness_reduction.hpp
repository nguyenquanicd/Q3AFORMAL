#pragma once

#include "sat_solver.hpp"

#include <algorithm>
#include <optional>
#include <stdexcept>

namespace q3a::sat::detail {

// A short-lived, existentially quantified copy of a witness query. Only
// resolution and unit propagation remove clauses. The caller retains the
// original query for proof recording, replay and witness validation.
class WitnessReduction {
public:
    WitnessReduction(std::uint32_t variables, std::size_t clauses,
                     std::function<void(const std::vector<Literal>&)> record = {})
        : metadata_(2 * (variables + 1U)), values_(variables + 1U, -1),
          clause_limit_(clauses + clauses / 2), record_(std::move(record)) {
        clauses_.reserve(clause_limit_);
    }

    void add(std::vector<Literal> terms) {
        const auto index = static_cast<std::uint32_t>(clauses_.size());
        for (const auto lit : terms) metadata_[key(lit)].push_back(index);
        if (terms.size() == 1) units_.push_back(terms.front());
        clauses_.push_back({std::move(terms), true});
    }

    bool reduce(const std::function<void()>& checkpoint) {
        if (!propagate_units(checkpoint)) return false;
        std::vector<std::uint32_t> positive, negative;
        std::vector<std::vector<Literal>> consequences;
        for (auto var = static_cast<Literal>(values_.size() - 1); var > 0; --var) {
            checkpoint();
            if (values_[variable(var)] >= 0) continue;
            live_clauses(var, positive);
            live_clauses(-var, negative);
            const auto removed_count = positive.size() + negative.size();
            if (removed_count == 0 || removed_count > 32 || positive.size() * negative.size() > 24)
                continue;
            consequences.clear();
            bool within_budget = true;
            for (const auto left : positive) {
                for (const auto right : negative) {
                    auto clause = resolve(clauses_[left].terms, clauses_[right].terms, var);
                    if (!clause) continue; // A tautological resolvent adds no constraint.
                    if (clause->empty()) return false;
                    if (clause->size() > 8 || consequences.size() == removed_count ||
                        clauses_.size() + consequences.size() == clause_limit_) {
                        within_budget = false;
                        break;
                    }
                    consequences.push_back(std::move(*clause));
                }
                if (!within_budget) break;
            }
            if (!within_budget) continue;
            RemovedVariable entry{var, positive};
            entry.clauses.insert(entry.clauses.end(), negative.begin(), negative.end());
            for (const auto row : entry.clauses) clauses_[row].live = false;
            for (auto& clause : consequences) {
                if (record_) record_(clause);
                add(std::move(clause));
            }
            removed_.push_back(std::move(entry));
        }
        return propagate_units(checkpoint);
    }

    Result solve(Solver& solver, const Limits& limits, const std::function<void()>& checkpoint) {
        std::vector<Literal> remap(values_.size(), 0);
        std::vector<std::uint32_t> inverse{0};
        for (const auto& clause : clauses_) {
            checkpoint();
            if (!clause.live) continue;
            std::vector<Literal> renamed;
            renamed.reserve(clause.terms.size());
            for (const auto lit : clause.terms) {
                auto& mapped = remap[variable(lit)];
                if (!mapped) {
                    mapped = static_cast<Literal>(solver.new_variable());
                    inverse.push_back(variable(lit));
                }
                renamed.push_back(lit > 0 ? mapped : -mapped);
            }
            solver.add_clause(std::move(renamed));
        }
        // Occurrence lists are only needed during reduction. Keep the
        // eliminated clauses for witness reconstruction, and release the
        // temporary occurrence arena before starting the SAT search.
        decltype(metadata_){}.swap(metadata_);
        decltype(units_){}.swap(units_);
        decltype(remap){}.swap(remap);
        auto residual_limits = limits;
        if (record_) {
            // The residual solver numbers only surviving variables. Proof
            // records must still refer to the unmodified input formula.
            residual_limits.proof_records = 0;
            residual_limits.proof_sink = [&](const std::vector<Literal>& clause) {
                std::vector<Literal> original;
                original.reserve(clause.size());
                for (const auto lit : clause) {
                    const auto var = static_cast<Literal>(inverse.at(variable(lit)));
                    original.push_back(lit < 0 ? -var : var);
                }
                record_(original);
            };
        }
        auto result = solver.solve(residual_limits);
        if (result.status != Status::Satisfiable) return result;
        for (std::size_t index = 1; index < inverse.size(); ++index)
            values_[inverse[index]] = result.assignment[index];
        // Variables absent from the residual CNF are free.
        for (std::size_t index = 1; index < values_.size(); ++index)
            if (values_[index] < 0) values_[index] = 0;
        for (auto entry = removed_.rbegin(); entry != removed_.rend(); ++entry) {
            checkpoint();
            std::int8_t required = -1;
            for (const auto row : entry->clauses) {
                const auto& terms = clauses_[row].terms;
                const auto present = std::find_if(terms.begin(), terms.end(), [&](auto lit) {
                    return variable(lit) == variable(entry->var);
                });
                if (std::any_of(terms.begin(), terms.end(), [&](auto lit) {
                    return variable(lit) != variable(entry->var) && holds(lit);
                })) continue;
                if (present == terms.end()) throw std::logic_error("SAT reduction lost an eliminated variable");
                const std::int8_t phase = *present > 0 ? 1 : 0;
                if (required >= 0 && required != phase)
                    throw std::logic_error("inconsistent SAT variable reconstruction");
                required = phase;
            }
            values_[variable(entry->var)] = required < 0 ? 0 : required;
        }
        result.assignment = std::move(values_);
        return result;
    }

private:
    struct Clause { std::vector<Literal> terms; bool live; };
    struct RemovedVariable { Literal var; std::vector<std::uint32_t> clauses; };

    static std::uint32_t variable(Literal lit) { return static_cast<std::uint32_t>(lit < 0 ? -lit : lit); }

    static std::size_t key(Literal lit) { return 2U * variable(lit) + (lit < 0 ? 1U : 0U); }

    bool holds(Literal lit) const {
        const auto value = values_[variable(lit)];
        return value >= 0 && (value == 1) == (lit > 0);
    }

    void live_clauses(Literal lit, std::vector<std::uint32_t>& rows) const {
        rows.clear();
        for (const auto row : metadata_[key(lit)])
            if (clauses_[row].live) rows.push_back(row);
    }

    bool propagate_units(const std::function<void()>& checkpoint) {
        while (next_unit_ < units_.size()) {
            checkpoint();
            const auto lit = units_[next_unit_++];
            auto& value = values_[variable(lit)];
            if (holds(lit)) continue;
            if (value >= 0) return false;
            value = lit > 0 ? 1 : 0;
            for (const auto row : metadata_[key(lit)]) clauses_[row].live = false;
            for (const auto row : metadata_[key(-lit)]) {
                auto& clause = clauses_[row];
                if (!clause.live) continue;
                clause.terms.erase(std::remove(clause.terms.begin(), clause.terms.end(), -lit), clause.terms.end());
                if (clause.terms.empty()) return false;
                if (record_) record_(clause.terms);
                if (clause.terms.size() == 1) units_.push_back(clause.terms.front());
            }
        }
        return true;
    }

    static std::optional<std::vector<Literal>> resolve(
        const std::vector<Literal>& left, const std::vector<Literal>& right, Literal var) {
        std::vector<Literal> clause;
        for (const auto lit : left) if (lit != var) clause.push_back(lit);
        for (const auto lit : right) {
            if (lit == -var) continue;
            if (std::find(clause.begin(), clause.end(), -lit) != clause.end()) return std::nullopt;
            if (std::find(clause.begin(), clause.end(), lit) == clause.end()) clause.push_back(lit);
        }
        return clause;
    }

    std::vector<Clause> clauses_;
    std::vector<std::vector<std::uint32_t>> metadata_;
    std::vector<std::int8_t> values_;
    std::vector<Literal> units_;
    std::vector<RemovedVariable> removed_;
    const std::size_t clause_limit_;
    std::function<void(const std::vector<Literal>&)> record_;
    std::size_t next_unit_ = 0;
};

} // namespace q3a::sat::detail
