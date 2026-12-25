#include "pdr.hpp"
#include "assertion_parts.hpp"
#include "../lowering/event_mask_source.hpp"
#include "../lowering/sequence_monitor.hpp"
#include "../replay/property_replay.hpp"

#include "proof_artifact.hpp"
#include "transition_encoder.hpp"
#include "windows_file_path.hpp"
#include "write_locked_input.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace q3a::pdr {
namespace {

using sat::Literal;
using Clause = std::vector<Literal>;
using lowering::TypedExpression;
constexpr std::size_t kMaxStateBits = 65536;
constexpr std::size_t kMaxInvariantLiterals = 1000000;
constexpr std::size_t kMaxEvidenceLine = 512 * 1024;
constexpr std::streamoff kMaxProofBodyBytes = 8 * 1024 * 1024;
constexpr std::array<const char*, 3> kObligations{"initiation", "consecution", "safety"};
constexpr std::array<const char*, 2> kInductionObligations{"base", "step"};

bool same_sample_cover(const lowering::TIRProperty& property) {
    if (!lowering::is_same_sample_sequence(property.antecedent)) return false;
    if (property.consequent) {
        return property.implication == "overlapped" &&
               lowering::is_same_sample_sequence(*property.consequent);
    }
    return property.implication.empty() || property.implication == "sequence";
}

struct PreparedModel {
    std::optional<lowering::TIRModule> monitored;
    std::uint64_t assumption_horizon = 0;
    std::string startup_state;
};

std::string guard_initial_inputs(lowering::TIRModule& model,
                          const std::vector<lowering::TIRInitialValue>& initial_inputs) {
    const auto& location = initial_inputs.front().location;
    std::string state = "__q3a_pdr_started";
    while (std::any_of(model.signals.begin(), model.signals.end(),
                       [&](const auto& signal) { return signal.name == state; })) {
        state += '_';
    }
    std::string assumption_name = "__q3a_pdr_initial_inputs";
    while (std::any_of(model.properties.begin(), model.properties.end(),
                       [&](const auto& property) { return property.name == assumption_name; })) {
        assumption_name += '_';
    }
    // Retain the raw constraints for the base query. Also make them an
    // admissibility condition whenever the state still denotes frame zero.
    model.signals.emplace_back(state, 1, false, "state", location);
    model.initial_values.emplace_back(state, 0, location);
    model.next_state_equations.push_back({
        state, 1, {"literal", "1'b1", 1, false, location, {}}, location});
    TypedExpression initial_match;
    bool first = true;
    for (const auto& initial : initial_inputs) {
        TypedExpression match{"signal", initial.signal, 1, false, initial.location, {}};
        if (!initial.value.bit(0)) {
            match = {"unary", "!", 1, false, initial.location, {std::move(match)}};
        }
        if (first) initial_match = std::move(match);
        else initial_match = {"binary", "&&", 1, false, location,
                              {std::move(initial_match), std::move(match)}};
        first = false;
    }
    TypedExpression admissible{"binary", "||", 1, false, location,
        {{"signal", state, 1, false, location, {}}, std::move(initial_match)}};
    lowering::TIRProperty assumption{};
    assumption.name = assumption_name;
    assumption.kind = "assume";
    assumption.clock = model.clocks.front();
    assumption.antecedent = {{{0, 1, 1, admissible, location}},
        {2, 0, 1, {{0, 1, 0, 1, 1, std::move(admissible), location}}}, {1}};
    assumption.location = location;
    model.properties.push_back(std::move(assumption));
    return state;
}

PreparedModel prepare_model(const lowering::TIRModule& model,
    const std::string& name, const MemoryBudget& memory, bool guard_startup_inputs) {
    if (!model.symbolic_memories.empty())
        throw std::invalid_argument("PDR does not support symbolic memory; use bounded search or induction");
    const auto target = std::find_if(model.properties.begin(), model.properties.end(),
        [&](const auto& candidate) { return candidate.name == name; });
    if (target == model.properties.end() || (target->kind != "assert" && target->kind != "cover")) {
        throw std::invalid_argument("PDR requires an assertion or cover goal");
    }
    if (lowering::is_eventual_response(*target)) {
        throw std::invalid_argument("s_eventually requires the liveness engine");
    }
    const bool goal_needs_monitor = target->kind == "cover" ? !same_sample_cover(*target)
        : lowering::bounded_induction_property_horizon(*target) != 0;
    const auto needs_assumption_monitor = [](const auto& property) {
        return property.kind == "assume" && lowering::bounded_induction_property_horizon(property) != 0;
    };
    std::vector<lowering::TIRInitialValue> initial_inputs;
    if (guard_startup_inputs && !model.clocks.empty()) {
        for (const auto& initial : model.initial_values) {
            if (std::any_of(model.signals.begin(), model.signals.end(), [&](const auto& signal) {
                    return signal.name == initial.signal && signal.role == "input" &&
                           signal.width == 1 && !signal.is_signed && initial.value.width() == 1;
                })) {
                initial_inputs.push_back(initial);
            }
        }
    }
    if (!goal_needs_monitor && initial_inputs.empty() &&
        std::none_of(model.properties.begin(), model.properties.end(), needs_assumption_monitor)) {
        return {};
    }

    memory.check();
    PreparedModel prepared{model, 0, {}};
    auto& monitored = *prepared.monitored;
    std::size_t generated_signals = 0;
    if (goal_needs_monitor) {
        auto& selected = monitored.properties.at(static_cast<std::size_t>(target - model.properties.begin()));
        lowering::lower_sequence_monitor(monitored, selected, generated_signals, kMaximumDepth);
    }
    for (auto& property : monitored.properties) {
        if (needs_assumption_monitor(property)) {
            memory.check();
            prepared.assumption_horizon = std::max(prepared.assumption_horizon,
                lowering::lower_sequence_monitor(monitored, property, generated_signals, kMaximumDepth));
        }
    }
    if (!initial_inputs.empty()) prepared.startup_state = guard_initial_inputs(monitored, initial_inputs);
    return prepared;
}

std::size_t bit_index(Literal lit) {
    const auto value = static_cast<std::int64_t>(lit);
    return static_cast<std::size_t>(value < 0 ? -value : value);
}

struct Problem {
    Problem(const lowering::TIRModule& original, const std::string& name,
            const MemoryBudget& memory, bool guard_startup_inputs = true)
        : prepared(prepare_model(original, name, memory, guard_startup_inputs)), original(original),
          model(prepared.monitored ? *prepared.monitored : original), property(name), memory(memory) {
        const auto target = std::find_if(model.properties.begin(), model.properties.end(),
            [&](const auto& candidate) { return candidate.name == name; });
        cover = target->kind == "cover";
        for (const auto& equation : model.next_state_equations) {
            if (equation.target_width > kMaxStateBits - state_bits) {
                throw MemoryBudgetExceeded("PDR state-bit limit reached");
            }
            state_bits += static_cast<std::size_t>(equation.target_width);
        }
    }
    const PreparedModel prepared;
    const lowering::TIRModule& original;
    const lowering::TIRModule& model;
    const std::string& property;
    const MemoryBudget& memory;
    std::size_t state_bits = 0;
    bool cover = false;
};

// Follow only Boolean identities whose components must each have the
// requested value. A falsified scalar event property implies these facts.
const TypedExpression* forced_equality(const TypedExpression& expression, bool truth, unsigned depth = 0) {
    if (depth == 64) return nullptr;
    if (expression.kind == "unary" && expression.value == "!" && expression.operands.size() == 1) {
        return forced_equality(expression.operands.front(), !truth, depth + 1);
    }
    if (expression.kind != "binary" || expression.operands.size() != 2) return nullptr;
    if ((expression.value == "&&" && truth) || (expression.value == "||" && !truth)) {
        const auto* left = forced_equality(expression.operands[0], truth, depth + 1);
        return left ? left : forced_equality(expression.operands[1], truth, depth + 1);
    }
    if ((expression.value == "==" && truth) || (expression.value == "!=" && !truth)) {
        return &expression;
    }
    return nullptr;
}

std::optional<lowering::TIRModule> specialize_failure_model(
    const lowering::TIRModule& model, const std::string& name, const MemoryBudget& memory) {
    if (model.cnf_encoding != "compact-v3" && model.cnf_encoding != "compact-v4" &&
        model.cnf_encoding != "compact-v5" && model.cnf_encoding != "compact-v6") return std::nullopt;
    const auto property = std::find_if(model.properties.begin(), model.properties.end(),
        [&](const auto& item) { return item.name == name; });
    if (property == model.properties.end() || property->kind != "assert" || property->consequent ||
        !lowering::is_same_sample_sequence(property->antecedent) ||
        property->antecedent.automaton.transitions.size() != 1) {
        return std::nullopt;
    }
    const auto* predicate = forced_equality(property->antecedent.automaton.transitions.front().predicate, false);
    if (!predicate) return std::nullopt;
    const auto& first = predicate->operands[0];
    const auto& second = predicate->operands[1];
    const auto& input = first.kind == "signal" ? first : second;
    const auto& value = first.kind == "signal" ? second : first;
    if (input.kind != "signal" || (value.kind != "constant" && value.kind != "literal") ||
        input.width != value.width || input.is_signed != value.is_signed || input.value == property->clock) {
        return std::nullopt;
    }
    const auto signal = std::find_if(model.signals.begin(), model.signals.end(),
        [&](const auto& item) { return item.name == input.value; });
    if (signal == model.signals.end() || signal->role != "input" ||
        signal->width != input.width || signal->is_signed != input.is_signed) {
        return std::nullopt;
    }
    // This equality is a consequence of the violation already required by
    // the query. Keep the assertion itself and the other model equations.
    memory.check();
    auto restricted = model;
    restricted.signals[static_cast<std::size_t>(signal - model.signals.begin())].role = "internal";
    restricted.combinational_equations.push_back({input.value, input.width, value, input.location});
    return restricted;
}

struct Query {
    Query(const Problem& problem, bool initial, bool transition, bool assumptions,
          const lowering::TIRModule* cone = nullptr, const std::vector<std::size_t>* positions = nullptr,
          bool require_failure = false)
        : solver([&memory = problem.memory](std::uint64_t pending) { memory.check(pending); }),
          specialized(require_failure && !transition
              ? specialize_failure_model(cone ? *cone : problem.model, problem.property, problem.memory)
              : std::nullopt),
          encoder(solver, specialized ? *specialized : (cone ? *cone : problem.model)) {
        encoder.encode(transition ? 1 : 0, initial);
        // A constraint on the current sample only. Successor input
        // admissibility is considered when that sample is explored.
        if (assumptions) encoder.constrain_assumptions(0);
        // Keep full-model literal positions even when this query omitted
        // entire state signals. The proof checker uses the same positions.
        const auto encode_positions = [&](std::size_t frame) {
            Clause bits(problem.state_bits, 0);
            std::size_t index = 0;
            const auto& equations = cone ? cone->next_state_equations : problem.model.next_state_equations;
            for (const auto& equation : equations) {
                for (const auto lit : encoder.frames()[frame].at(equation.target)) {
                    bits.at(positions ? positions->at(index) : index) = lit;
                    ++index;
                }
            }
            return bits;
        };
        current = encode_positions(0);
        if (transition) next = encode_positions(1);
    }

    static Literal translate(Literal lit, const Clause& variables) {
        const auto variable = variables.at(bit_index(lit) - 1);
        if (variable == 0) throw std::logic_error("PDR clause refers to a state bit outside the query cone");
        return lit < 0 ? -variable : variable;
    }

    void constrain(const Invariant& clauses, const Clause& variables) {
        for (const auto& clause : clauses) constrain_clause(clause, variables);
    }

    void constrain_clause(const Clause& clause, const Clause& variables) {
        Clause encoded;
        encoded.reserve(clause.size());
        for (const auto lit : clause) encoded.push_back(translate(lit, variables));
        solver.add_clause(encoded);
    }

    sat::Result solve_cube(const Clause& cube, const Clause& variables, const sat::Limits& limits) const {
        Clause assumptions;
        assumptions.reserve(cube.size());
        for (const auto lit : cube) assumptions.push_back(translate(lit, variables));
        return solver.solve(limits, assumptions);
    }

    void constrain_target(const Problem& problem) {
        if (!problem.cover) {
            solver.add_clause({-encoder.encode_induction_assertion_at_frame(problem.property, 0)});
            return;
        }
        // Search for the actual cover hit. Bounded cover encoding supplies the
        // same history guards and nonvacuous implication semantics for sample 0.
        const auto hit = encoder.add_cover_hit(problem.property);
        if (encoder.frames().size() != 1 || hit.boundary_limited ||
            hit.hit_frames.size() != 1 || hit.hit_frames.front() != 0 ||
            hit.hit_literals.size() != 1) {
            throw std::logic_error("PDR cover encoding did not yield one complete sample-zero hit");
        }
        solver.add_clause({hit.hit_literals.front()});
    }

    void violate(const Invariant& clauses, const Clause& variables) {
        Clause selectors;
        for (const auto& clause : clauses) {
            const auto selector = static_cast<Literal>(solver.new_variable());
            selectors.push_back(selector);
            for (const auto lit : clause) {
                solver.add_clause({-selector, -translate(lit, variables)});
            }
        }
        solver.add_clause(selectors);
    }

    Clause state(const sat::Result& result, const std::vector<std::size_t>& projection) const {
        Clause cube;
        cube.reserve(projection.size());
        for (const auto index : projection) {
            const auto value = result.assignment.at(current.at(index));
            if (value < 0) throw std::logic_error("PDR SAT model has an unassigned state bit");
            const auto position = static_cast<Literal>(index + 1);
            cube.push_back(value == 0 ? -position : position);
        }
        return cube;
    }

    sat::Solver solver;
    std::optional<lowering::TIRModule> specialized;
    sat::TransitionCnfEncoder encoder;
    Clause current;
    Clause next;
};

void append_references(const TypedExpression& expression, std::vector<std::string_view>& pending) {
    if (expression.kind == "signal" || expression.kind == "history_ref") {
        pending.push_back(expression.value);
    }
    for (const auto& operand : expression.operands) append_references(operand, pending);
}

struct SearchCone {
    lowering::TIRModule model;
    std::vector<std::size_t> encoded_positions;
    std::vector<std::size_t> positions;
    std::vector<bool> initially_zero;
    std::vector<bool> initially_one;
    std::size_t signal_bits = 0;
    std::size_t full_signal_bits = 0;
    std::unordered_map<std::string, std::vector<bool>> allocation_masks;
};

bool positionwise_binary(const TypedExpression& expression) {
    return expression.kind == "binary" &&
        (expression.value == "&" || expression.value == "|" || expression.value == "^") &&
        expression.operands.size() == 2 && expression.operands[0].width == expression.width &&
        expression.operands[1].width == expression.width;
}

std::optional<std::size_t> packed_offset(const TypedExpression& expression) {
    if (expression.kind != "select" || expression.operands.size() != 2 ||
        expression.operands[1].kind != "constant") return std::nullopt;
    const auto& value = expression.operands[1].value;
    std::size_t offset = 0;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), offset);
    if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() ||
        offset >= expression.operands[0].width ||
        expression.width > expression.operands[0].width - offset) return std::nullopt;
    return offset;
}

// Keep full-width equations in SAT, but identify the particular state bits
// needed in cubes. Unrecognized operators conservatively read all operands.
class StateBitDemand {
public:
    explicit StateBitDemand(const lowering::TIRModule& model, bool project_equations = false,
                            bool project_shifts = false)
        : project_equations_(project_equations), project_shifts_(project_shifts) {
        for (const auto& signal : model.signals) {
            demanded_.emplace(signal.name, std::vector<bool>(signal.width));
        }
        for (const auto* equations : {&model.combinational_equations, &model.next_state_equations}) {
            for (const auto& equation : *equations) drivers_.emplace(equation.target, &equation.expression);
        }
        for (const auto& guard : model.history_guards) {
            for (const auto& state : guard.state_chain) demand(state, 0);
        }
    }

    void all(const TypedExpression& expression) {
        for (std::size_t bit = 0; bit < expression.width; ++bit) visit(expression, bit);
    }

    void all(std::string_view signal) {
        const auto width = demanded_.at(signal).size();
        for (std::size_t bit = 0; bit < width; ++bit) demand(signal, bit);
    }

    void propagate() {
        while (!pending_.empty()) {
            const auto [expression, bit] = pending_.back();
            pending_.pop_back();
            visit(*expression, bit);
        }
    }

    bool contains(std::string_view name, std::size_t bit) const {
        return demanded_.at(name).at(bit);
    }

    bool has_signal(std::string_view name) const { return demanded_.count(name) != 0; }
    const std::vector<bool>& mask(std::string_view name) const { return demanded_.at(name); }
    void link_startup(std::string_view state, std::string_view image) { startup_.emplace(state, image); }

private:
    void demand(std::string_view name, std::size_t bit) {
        auto& bits = demanded_.at(name);
        if (bits.at(bit)) return;
        bits[bit] = true;
        const auto driver = drivers_.find(name);
        if (driver != drivers_.end()) pending_.emplace_back(driver->second, bit);
        const auto image = startup_.find(name);
        if (image != startup_.end()) demand(image->second, bit);
    }

    void resize(const TypedExpression& expression, std::size_t bit, bool sign_extend) {
        if (bit < expression.width) visit(expression, bit);
        else if (sign_extend) visit(expression, expression.width - 1);
    }

    void visit(const TypedExpression& expression, std::size_t bit) {
        const auto& kind = expression.kind;
        const auto& operands = expression.operands;
        if (kind == "signal" || kind == "history_ref") {
            demand(expression.value, bit);
            return;
        }
        if (const auto offset = packed_offset(expression)) {
            visit(operands[0], *offset + bit);
            return;
        }
        if (kind == "concatenation") {
            for (auto operand = operands.rbegin(); operand != operands.rend(); ++operand) {
                if (bit < operand->width) {
                    visit(*operand, bit);
                    return;
                }
                bit -= operand->width;
            }
        }
        if (kind == "assignment_resize" && operands.size() == 1) {
            resize(operands.front(), bit, operands.front().is_signed);
            return;
        }
        if (kind == "conditional" && operands.size() == 3) {
            all(operands[0]);
            const bool signed_branches = operands[1].is_signed && operands[2].is_signed;
            resize(operands[1], bit, signed_branches);
            resize(operands[2], bit, signed_branches);
            return;
        }
        if (project_equations_ && positionwise_binary(expression)) {
            visit(operands[0], bit);
            visit(operands[1], bit);
            return;
        }
        if (project_shifts_ && kind == "binary" && expression.value == ">>" &&
            operands.size() == 2 && operands[0].width == expression.width &&
            (operands[1].kind == "constant" || operands[1].kind == "literal")) {
            const auto& amount = operands[1];
            const auto& value = amount.value;
            std::size_t offset = 0;
            const auto parsed = std::from_chars(value.data(), value.data() + value.size(), offset);
            const auto usable_width = amount.width - (amount.is_signed && amount.width != 0 ? 1 : 0);
            if (parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size() &&
                (usable_width >= sizeof(offset) * 8 || (offset >> usable_width) == 0)) {
                if (offset < expression.width - bit) visit(operands[0], bit + offset);
                return;
            }
        }
        if (!whole_expressions_.insert(&expression).second) return;
        for (const auto& operand : operands) all(operand);
    }

    std::unordered_map<std::string_view, std::vector<bool>> demanded_;
    std::unordered_map<std::string_view, const TypedExpression*> drivers_;
    std::unordered_set<const TypedExpression*> whole_expressions_;
    std::vector<std::pair<const TypedExpression*, std::size_t>> pending_;
    std::unordered_map<std::string_view, std::string_view> startup_;
    bool project_equations_;
    bool project_shifts_;
};

bool any_demanded(const std::vector<bool>& mask) {
    return std::find(mask.begin(), mask.end(), true) != mask.end();
}

TypedExpression zero_vector(const TypedExpression& shape) {
    return {"constant", "0", shape.width, shape.is_signed, shape.location, {}};
}

// Keep T-IR types intact. Push masks through wiring and same-position gates so
// the compact bit-blaster sees constants on unused paths before building gates.
TypedExpression apply_bit_mask(TypedExpression value, const std::vector<bool>& mask) {
    if (std::find(mask.begin(), mask.end(), false) == mask.end()) return value;
    if (!any_demanded(mask)) return zero_vector(value);
    if (const auto offset = packed_offset(value)) {
        auto& source = value.operands[0];
        std::vector<bool> inner(source.width, false);
        std::copy(mask.begin(), mask.end(), inner.begin() + *offset);
        source = apply_bit_mask(std::move(source), inner);
        return value;
    }
    if (value.kind == "concatenation") {
        auto right = mask.end();
        for (auto& operand : value.operands) {
            const auto left = right - operand.width;
            operand = apply_bit_mask(std::move(operand), std::vector<bool>(left, right));
            right = left;
        }
        return value;
    }
    if (value.kind == "assignment_resize" && value.operands[0].width >= value.width) {
        auto& source = value.operands[0];
        auto inner = mask;
        inner.resize(source.width, false);
        source = apply_bit_mask(std::move(source), inner);
        return value;
    }
    if (value.kind == "conditional" && value.operands[1].width == value.width &&
        value.operands[2].width == value.width) {
        for (std::size_t branch = 1; branch != 3; ++branch)
            value.operands[branch] = apply_bit_mask(std::move(value.operands[branch]), mask);
        return value;
    }
    if (positionwise_binary(value)) {
        for (auto& operand : value.operands) operand = apply_bit_mask(std::move(operand), mask);
        return value;
    }
    lowering::PackedValue bits(value.width, 0);
    for (std::size_t bit = 0; bit < mask.size(); ++bit) if (mask[bit]) bits.set_bit(bit);
    TypedExpression mask_value{"literal", std::to_string(value.width) + "'h" + bits.hex(),
        value.width, value.is_signed, value.location, {}};
    TypedExpression result{"binary", "&", value.width, value.is_signed, value.location, {}};
    result.operands.reserve(2);
    result.operands.push_back(std::move(value));
    result.operands.push_back(std::move(mask_value));
    return result;
}

std::size_t refine_event_cone_bits(lowering::TIRModule& model, const std::vector<std::string_view>& extra_roots,
    std::unordered_map<std::string, std::vector<bool>>& allocation_masks) {
    StateBitDemand demand(model, true);
    // Own these names because the startup equations are rewritten in place.
    std::map<std::string, std::string, std::less<>> startup_predicates;
    std::unordered_set<std::string_view> initial_predicates;
    std::unordered_set<std::string_view> states;
    for (const auto& signal : model.signals) {
        if (signal.role == "state") states.insert(signal.name);
        if (signal.role == "initial_predicate") initial_predicates.insert(signal.name);
    }
    for (const auto& equation : model.combinational_equations) {
        const auto& equality = equation.expression;
        if (!initial_predicates.count(equation.target) ||
            equation.target.rfind("__q3a_startup_reset_", 0) != 0 ||
            equality.kind != "binary" || equality.value != "==" || equality.operands.size() != 2) continue;
        const auto& state = equality.operands[0];
        const auto& image = equality.operands[1];
        if (state.kind != "signal" || image.kind != "signal" || state.width != image.width ||
            !states.count(state.value) || image.value.rfind("__q3a_startup_reset_", 0) != 0) continue;
        startup_predicates.emplace(equation.target, state.value);
        demand.link_startup(state.value, image.value);
    }
    const auto root = [&](std::string_view name) {
        if (demand.has_signal(name)) demand.all(name);
    };
    for (const auto& value : model.initial_values) {
        if (!startup_predicates.count(value.signal)) root(value.signal);
    }
    for (const auto& clock : model.clocks) root(clock);
    for (const auto name : extra_roots) root(name);
    for (const auto& guard : model.history_guards) {
        root(guard.clock);
        root(guard.valid_signal);
    }
    const auto visit_properties = [&](const auto& on_expression) {
        for (auto& property : model.properties) {
            const auto sequence = [&](auto& item) {
                for (auto& term : item.terms) on_expression(term.predicate);
                for (auto& edge : item.automaton.transitions) on_expression(edge.predicate);
            };
            sequence(property.antecedent);
            if (property.consequent) sequence(*property.consequent);
            if (property.disable_iff) on_expression(*property.disable_iff);
        }
    };
    for (const auto& property : model.properties) {
        root(property.clock);
        root(property.history_guard_signal);
        root(lowering::antecedent_history_guard(property));
        root(lowering::consequent_history_guard(property));
    }
    visit_properties([&](const auto& predicate) { demand.all(predicate); });
    demand.propagate();

    const auto retained = [&](std::string_view name) {
        const auto startup = startup_predicates.find(name);
        return any_demanded(demand.mask(startup == startup_predicates.end() ? name : std::string_view(startup->second)));
    };
    const auto replace_dead = [&](const auto& self, TypedExpression& node) -> void {
        if ((node.kind == "signal" || node.kind == "history_ref") && !retained(node.value)) {
            node = zero_vector(node);
            return;
        }
        for (auto& operand : node.operands) self(self, operand);
    };
    for (auto* equations : {&model.combinational_equations, &model.next_state_equations}) {
        equations->erase(std::remove_if(equations->begin(), equations->end(),
            [&](const auto& equation) { return !retained(equation.target); }), equations->end());
        for (auto& equation : *equations) {
            auto& expression = equation.expression;
            if (const auto startup = startup_predicates.find(equation.target);
                startup != startup_predicates.end()) {
                for (auto& side : expression.operands)
                    side = apply_bit_mask(std::move(side), demand.mask(startup->second));
            } else {
                expression = apply_bit_mask(std::move(expression), demand.mask(equation.target));
            }
            replace_dead(replace_dead, expression);
        }
    }
    visit_properties([&](auto& predicate) { replace_dead(replace_dead, predicate); });
    model.initial_values.erase(std::remove_if(model.initial_values.begin(), model.initial_values.end(),
        [&](const auto& value) { return !retained(value.signal); }), model.initial_values.end());
    std::vector<bool> preserve;
    preserve.reserve(model.signals.size());
    std::size_t bits = 0;
    for (const auto& signal : model.signals) {
        preserve.push_back(retained(signal.name));
        if (!preserve.back()) continue;
        bits += signal.width;
        if (signal.role == "input" || signal.role == "state" || signal.role == "history_data") {
            const auto& mask = demand.mask(signal.name);
            if (std::find(mask.begin(), mask.end(), false) != mask.end())
                allocation_masks.emplace(signal.name, mask);
        }
    }
    std::size_t last = 0;
    for (std::size_t i = 0; i < preserve.size(); ++i) {
        if (!preserve[i]) continue;
        if (last != i) model.signals[last] = std::move(model.signals[i]);
        ++last;
    }
    model.signals.resize(last);
    return bits;
}

SearchCone build_search_cone(const lowering::TIRModule& model, std::string_view goal,
                             std::optional<std::size_t> state_bits,
                             const std::vector<std::string_view>& extra_roots = {},
                             lowering::TIRModule* consume = nullptr, bool project_bits = false) {
    std::optional<StateBitDemand> bit_demand;
    if (state_bits && (project_bits || !model.cnf_encoding.empty()))
        bit_demand.emplace(model, project_bits, project_bits);
    std::unordered_map<std::string_view, const TypedExpression*> drivers;
    for (const auto* equations : {&model.combinational_equations, &model.next_state_equations}) {
        for (const auto& equation : *equations) {
            drivers.emplace(equation.target, &equation.expression);
        }
    }
    std::vector<std::string_view> pending(model.clocks.begin(), model.clocks.end());
    pending.insert(pending.end(), extra_roots.begin(), extra_roots.end());
    std::unordered_map<std::string_view, std::string_view> startup_equalities;
    std::unordered_set<std::string_view> directly_initialized;
    if (!state_bits) {
        for (const auto& initial : model.initial_values) directly_initialized.insert(initial.signal);
    }
    for (const auto& signal : model.signals) {
        if (signal.role != "initial_predicate") continue;
        if (!state_bits && signal.name.rfind("__q3a_startup_reset_", 0) == 0) {
            const auto driver = drivers.find(signal.name);
            if (driver != drivers.end()) {
                const auto& equality = *driver->second;
                const auto& sides = equality.operands;
                if (equality.kind == "binary" && equality.value == "==" &&
                    sides.size() == 2 && sides[0].kind == "signal" && sides[1].kind == "signal" &&
                    sides[0].value.rfind("__q3a_startup_reset_", 0) != 0 &&
                    sides[1].value.rfind("__q3a_startup_reset_", 0) == 0 &&
                    !directly_initialized.count(sides[0].value) &&
                    startup_equalities.emplace(sides[0].value, signal.name).second) {
                    // The generated startup image gives this source state one
                    // value. An unobserved state may take that value freely.
                    // If either side constrains a needed state through other
                    // logic, closure reaches the source state and its equality.
                    continue;
                }
            }
        }
        pending.push_back(signal.name);
        if (bit_demand) bit_demand->all(signal.name);
    }
    std::unordered_set<std::string_view> initially_zero;
    std::vector<bool> retained_history_guards(model.history_guards.size(), false);
    for (const auto& property : model.properties) {
        if (property.name != goal && property.kind != "assume") continue;
        if (property.disable_iff) {
            append_references(*property.disable_iff, pending);
            if (bit_demand) bit_demand->all(*property.disable_iff);
        }
        const auto add_sequence = [&](const auto& sequence) {
            if (consume) {
                for (const auto& term : sequence.terms) append_references(term.predicate, pending);
            }
            for (const auto& edge : sequence.automaton.transitions) {
                append_references(edge.predicate, pending);
                if (bit_demand) bit_demand->all(edge.predicate);
            }
        };
        add_sequence(property.antecedent);
        if (property.consequent) add_sequence(*property.consequent);
        for (const auto* guard : {&property.history_guard_signal, &lowering::antecedent_history_guard(property),
                &lowering::consequent_history_guard(property)}) {
            if (guard->empty()) continue;
            pending.push_back(*guard);
            if (bit_demand) bit_demand->all(*guard);
        }
    }
    if (bit_demand) bit_demand->propagate();
    std::unordered_set<std::string_view> cone;
    for (;;) {
        while (!pending.empty()) {
            const auto name = pending.back();
            pending.pop_back();
            if (!cone.insert(name).second) continue;
            const auto startup = startup_equalities.find(name);
            if (startup != startup_equalities.end()) pending.push_back(startup->second);
            const auto producer = drivers.find(name);
            if (producer != drivers.end()) append_references(*producer->second, pending);
        }
        bool added_history = false;
        for (std::size_t index = 0; index < model.history_guards.size(); ++index) {
            const auto& guard = model.history_guards[index];
            const bool referenced = cone.count(guard.valid_signal) != 0 ||
                std::any_of(guard.state_chain.begin(), guard.state_chain.end(),
                    [&](const auto& state) { return cone.count(state) != 0; });
            if (!referenced || retained_history_guards[index]) continue;
            retained_history_guards[index] = true;
            pending.push_back(guard.clock);
            pending.push_back(guard.valid_signal);
            pending.insert(pending.end(), guard.state_chain.begin(), guard.state_chain.end());
            initially_zero.insert(guard.state_chain.begin(), guard.state_chain.end());
            added_history = true;
        }
        if (pending.empty() && !added_history) break;
    }
    SearchCone slice;
    if (consume) {
        // Dependency names are borrowed from the source, so compute every
        // selection before moving any object that could own a name.
        const auto mark = [&](const auto& items, const auto& name) {
            std::vector<bool> selected;
            selected.reserve(items.size());
            for (const auto& item : items) selected.push_back(cone.count(name(item)) != 0);
            return selected;
        };
        const auto signals = mark(model.signals, [](const auto& signal) -> const auto& { return signal.name; });
        const auto initial = mark(model.initial_values, [](const auto& value) -> const auto& { return value.signal; });
        const auto target = [](const auto& equation) -> const auto& { return equation.target; };
        const auto combinational = mark(model.combinational_equations, target);
        const auto sequential = mark(model.next_state_equations, target);
        std::vector<bool> properties;
        properties.reserve(model.properties.size());
        for (const auto& property : model.properties)
            properties.push_back(property.name == goal || property.kind == "assume");
        for (std::size_t i = 0; i < signals.size(); ++i) {
            const auto width = static_cast<std::size_t>(model.signals[i].width);
            slice.full_signal_bits += width;
            if (signals[i]) slice.signal_bits += width;
        }
        for (const auto root : extra_roots) {
            if (std::none_of(model.signals.begin(), model.signals.end(),
                    [&](const auto& signal) { return signal.name == root; })) {
                throw std::logic_error("property cone omitted a required signal '" + std::string(root) + "'");
            }
        }
        const auto compact = [](auto& items, const std::vector<bool>& selected) {
            std::size_t last = 0;
            for (std::size_t i = 0; i < items.size(); ++i) {
                if (!selected[i]) continue;
                if (last != i) items[last] = std::move(items[i]);
                ++last;
            }
            items.resize(last);
        };
        compact(consume->signals, signals);
        compact(consume->initial_values, initial);
        compact(consume->combinational_equations, combinational);
        compact(consume->next_state_equations, sequential);
        compact(consume->history_guards, retained_history_guards);
        compact(consume->properties, properties);
        if (frontend::is_event_mask_synthesis_profile(consume->semantic_profile))
            slice.signal_bits = refine_event_cone_bits(*consume, extra_roots, slice.allocation_masks);
        slice.model = std::move(*consume);
        return slice;
    }
    slice.model.schema_version = model.schema_version;
    slice.model.semantic_profile = model.semantic_profile;
    slice.model.cnf_encoding = model.cnf_encoding;
    slice.model.input_hash = model.input_hash;
    slice.model.name = model.name;
    slice.model.parameters = model.parameters;
    slice.model.clocks = model.clocks;
    for (std::size_t index = 0; index < model.history_guards.size(); ++index) {
        if (retained_history_guards[index]) {
            slice.model.history_guards.push_back(model.history_guards[index]);
        }
    }
    slice.model.four_state_async_resets = model.four_state_async_resets;
    // Frame-zero constraints must survive projection for any retained signal.
    for (const auto& initial : model.initial_values) {
        if (cone.count(initial.signal)) slice.model.initial_values.push_back(initial);
    }
    std::unordered_map<std::string_view, const lowering::PackedValue*> initial_state;
    if (state_bits) {
        slice.initially_zero.resize(*state_bits);
        slice.initially_one.resize(*state_bits);
        for (const auto& initial : slice.model.initial_values) {
            initial_state.emplace(initial.signal, &initial.value);
        }
    }
    for (const auto& property : model.properties) {
        if (property.name == goal || property.kind == "assume") {
            slice.model.properties.push_back(property);
        }
    }
    for (const auto& signal : model.signals) {
        slice.full_signal_bits += static_cast<std::size_t>(signal.width);
        if (cone.count(signal.name)) {
            slice.signal_bits += static_cast<std::size_t>(signal.width);
            slice.model.signals.push_back(signal);
        }
    }
    for (const auto& equation : model.combinational_equations) {
        if (cone.count(equation.target)) slice.model.combinational_equations.push_back(equation);
    }
    std::size_t index = 0;
    for (const auto& equation : model.next_state_equations) {
        const auto width = static_cast<std::size_t>(equation.target_width);
        if (cone.count(equation.target)) {
            slice.model.next_state_equations.push_back(equation);
            if (!state_bits) continue;
            // The transition encoder constrains bit zero of each validity
            // register to false at the initial sample.
            if (initially_zero.count(equation.target)) slice.initially_zero.at(index) = true;
            const auto initial = initial_state.find(equation.target);
            for (std::size_t bit = 0; bit < width; ++bit) {
                if (initial != initial_state.end()) {
                    if (initial->second->bit(bit)) slice.initially_one.at(index + bit) = true;
                    else slice.initially_zero.at(index + bit) = true;
                }
                slice.encoded_positions.push_back(index + bit);
                if (!bit_demand || bit_demand->contains(equation.target, bit)) {
                    slice.positions.push_back(index + bit);
                }
            }
        }
        index += width;
    }
    return slice;
}

SearchCone build_search_cone(const Problem& problem) {
    return build_search_cone(problem.model, problem.property, problem.state_bits);
}

void validate_property_cone(const lowering::TIRModule& full, std::string_view goal,
                            const SearchCone& cone) {
    const auto& projected = cone.model;
    std::unordered_set<std::string_view> retained;
    auto original = full.signals.begin();
    for (const auto& signal : projected.signals) {
        original = std::find_if(original, full.signals.end(),
            [&](const auto& candidate) { return candidate.name == signal.name; });
        if (original == full.signals.end() || original->width != signal.width ||
            original->is_signed != signal.is_signed || original->role != signal.role ||
            original->location.file != signal.location.file || original->location.line != signal.location.line ||
            original->location.column != signal.location.column || !retained.insert(signal.name).second) {
            throw std::logic_error("PDR property cone contains a missing, altered, or duplicate signal");
        }
        ++original;
    }

    const auto check_references = [&](const auto& self, const TypedExpression& expression) -> void {
        if ((expression.kind == "signal" || expression.kind == "history_ref") &&
            !retained.count(expression.value)) {
            throw std::logic_error("PDR property cone omits referenced signal '" + expression.value + "'");
        }
        for (const auto& operand : expression.operands) self(self, operand);
    };
    const auto require_references_retained = [&](const TypedExpression& expression) {
        check_references(check_references, expression);
    };
    const auto same_expression = [](const auto& self, const TypedExpression& left,
                                    const TypedExpression& right) -> bool {
        return left.kind == right.kind && left.value == right.value && left.width == right.width &&
            left.is_signed == right.is_signed &&
            std::equal(left.operands.begin(), left.operands.end(), right.operands.begin(), right.operands.end(),
                [&](const auto& lhs, const auto& rhs) { return self(self, lhs, rhs); });
    };
    const auto validate_ordered_slice = [&](const auto& source, const auto& slice, const auto& name,
                                             const auto& check, const char* message) {
        auto next = slice.begin();
        for (const auto& item : source) {
            if (!retained.count(name(item))) continue;
            if (next == slice.end() || name(*next) != name(item) || !check(item, *next))
                throw std::logic_error(message + std::string(name(item)));
            ++next;
        }
        if (next != slice.end()) throw std::logic_error(message + std::string(name(*next)));
    };
    const auto validate_equations = [&](const auto& source, const auto& slice) {
        validate_ordered_slice(source, slice, [](const auto& equation) -> const auto& { return equation.target; },
            [&](const auto& first, const auto& second) {
                require_references_retained(second.expression);
                return first.target_width == second.target_width &&
                    same_expression(same_expression, first.expression, second.expression);
            }, "PDR property cone altered, omitted, or added an equation for ");
    };
    validate_equations(full.combinational_equations, projected.combinational_equations);
    validate_equations(full.next_state_equations, projected.next_state_equations);

    std::size_t expected_properties = 0;
    for (const auto& property : full.properties) {
        if (property.name != goal && property.kind != "assume") continue;
        ++expected_properties;
        const auto match = std::find_if(projected.properties.begin(), projected.properties.end(),
            [&](const auto& candidate) { return candidate.name == property.name; });
        lowering::TIRModule original_property, projected_property;
        original_property.properties.push_back(property);
        if (match != projected.properties.end()) projected_property.properties.push_back(*match);
        if (match == projected.properties.end() ||
            lowering::serialize_tir(original_property) != lowering::serialize_tir(projected_property)) {
            throw std::logic_error("PDR property cone omitted or altered property '" + property.name + "'");
        }
        const auto validate_sequence = [&](const lowering::TIRSequence& sequence) {
            for (const auto& term : sequence.terms) require_references_retained(term.predicate);
            for (const auto& edge : sequence.automaton.transitions) {
                require_references_retained(edge.predicate);
            }
        };
        validate_sequence(property.antecedent);
        if (property.consequent) validate_sequence(*property.consequent);
        if (property.disable_iff) require_references_retained(*property.disable_iff);
        for (const auto* guard : {&property.history_guard_signal,
                &lowering::antecedent_history_guard(property),
                &lowering::consequent_history_guard(property)}) {
            if (!guard->empty() && !retained.count(*guard)) {
                throw std::logic_error("PDR property cone omits history guard '" + *guard + "'");
            }
        }
    }
    if (projected.properties.size() != expected_properties) {
        throw std::logic_error("PDR property cone contains unrelated or duplicate properties");
    }
    if (projected.clocks != full.clocks ||
        projected.four_state_async_resets != full.four_state_async_resets) {
        throw std::logic_error("PDR property cone altered clock, history, or asynchronous-reset metadata");
    }
    for (const auto& clock : full.clocks) {
        const auto clock_signal = std::find_if(full.signals.begin(), full.signals.end(),
            [&](const auto& signal) { return signal.name == clock; });
        if (clock_signal != full.signals.end() && !retained.count(clock)) {
            throw std::logic_error("PDR property cone omits clock signal '" + clock + "'");
        }
    }
    for (const auto& guard : full.history_guards) {
        const bool relevant = retained.count(guard.valid_signal) != 0 ||
            std::any_of(guard.state_chain.begin(), guard.state_chain.end(),
                [&](const auto& state) { return retained.count(state) != 0; });
        const auto projected_guard = std::find_if(projected.history_guards.begin(),
            projected.history_guards.end(), [&](const auto& candidate) {
                return candidate.clock == guard.clock && candidate.delay == guard.delay &&
                    candidate.valid_signal == guard.valid_signal &&
                    candidate.state_chain == guard.state_chain;
            });
        if (relevant != (projected_guard != projected.history_guards.end())) {
            throw std::logic_error(relevant
                ? "PDR property cone omits a relevant history guard"
                : "PDR property cone retains an unrelated history guard");
        }
        if (!relevant) continue;
        const auto clock_signal = std::find_if(full.signals.begin(), full.signals.end(),
            [&](const auto& signal) { return signal.name == guard.clock; });
        if (clock_signal != full.signals.end() && !retained.count(guard.clock)) {
            throw std::logic_error("PDR property cone omits history-guard clock signal '" + guard.clock + "'");
        }
        if (!retained.count(guard.valid_signal)) {
            throw std::logic_error("PDR property cone omits history-valid signal '" + guard.valid_signal + "'");
        }
        for (const auto& state : guard.state_chain) {
            if (!retained.count(state)) throw std::logic_error("PDR property cone omits history state");
        }
    }
    validate_ordered_slice(full.initial_values, projected.initial_values,
        [](const auto& initial) -> const auto& { return initial.signal; },
        [](const auto& first, const auto& second) { return first.value == second.value; },
        "PDR property cone altered, omitted, or added an initial constraint for ");
}

struct SearchLimit {
    const char* reason;
    std::string detail;
    explicit SearchLimit(const char* why, std::string message = {})
        : reason(why), detail(std::move(message)) {}
};

sat::Limits proof_limits(const lowering::TIRModule& model) {
    sat::Limits limits;
    limits.decisions = 100000;
    limits.propagations = 2000000;
    limits.proof_records = 100000;
    limits.restart_search = model.cnf_encoding == "compact-v2" ||
        model.cnf_encoding == "compact-v3" || model.cnf_encoding == "compact-v4" ||
        model.cnf_encoding == "compact-v5" || model.cnf_encoding == "compact-v6";
    return limits;
}

struct FeasiblePrefix {
    sat::Status status;
    std::size_t bound;
};

template <typename Solve>
FeasiblePrefix check_feasible_prefix(const Problem& problem, std::size_t maximum_depth,
                                     std::size_t minimum_feasibility_bound, Solve solve) {
    {
        Query initial(problem, true, false, true);
        const auto status = solve(initial.solver);
        if (status != sat::Status::Satisfiable) return {status, 0};
    }
    const auto bound = std::max<std::uint64_t>(minimum_feasibility_bound,
        std::min<std::uint64_t>(problem.prepared.assumption_horizon, maximum_depth));
    if (bound == 0) return {sat::Status::Satisfiable, 0};
    sat::Solver solver([&memory = problem.memory](std::uint64_t pending) { memory.check(pending); });
    sat::TransitionCnfEncoder original(solver, problem.original);
    original.encode(bound);
    original.constrain_assumptions();
    return {solve(solver), static_cast<std::size_t>(bound)};
}

class Frames {
public:
    Frames(const Problem& problem, std::size_t maximum_search_queries,
           bool project_bits)
        : problem_(problem), frames_(2),
          cone_(build_search_cone(problem.model, problem.property, problem.state_bits, {}, nullptr, project_bits)),
          maximum_search_queries_(maximum_search_queries) {}

    Result run(std::size_t maximum_depth, std::size_t minimum_feasibility_bound) {
        // Validate the complete model and environment before entering reduced search.
        const auto feasible = check_feasible_prefix(problem_, maximum_depth, minimum_feasibility_bound,
            [&](sat::Solver& solver) {
                ++cnf_builds_;
                const auto status = solve(solver).status;
                if (status == sat::Status::Satisfiable && !feasible_prefix_bound_) feasible_prefix_bound_ = 0;
                return status;
            });
        if (feasible.status == sat::Status::Unsatisfiable) {
            return {Status::Inconsistent, feasible.bound, {}};
        }
        feasible_prefix_bound_ = feasible.bound;
        if (bad_state(0)) return {Status::CounterexampleCandidate, 0, {}};
        bad_query_.reset();
        std::vector<std::size_t> last_push_size(maximum_depth + 1);
        for (depth_ = 1; depth_ <= maximum_depth; ++depth_) {
            // Keep the configured depth as a ceiling and grow storage only
            // when the search reaches that frame under the real memory cap.
            if (frames_.size() == frames_.capacity()) {
                const auto capacity = std::min(maximum_depth + 2, frames_.size() * 2);
                problem_.memory.check(capacity * sizeof(Invariant));
                frames_.reserve(capacity);
            }
            frames_.emplace_back();
            while (const auto bad = bad_state(depth_)) {
                if (!block(*bad, depth_)) return {Status::CounterexampleCandidate, candidate_depth_, {}};
            }
            bad_query_.reset();
            for (std::size_t level = 1; level <= depth_; ++level) {
                // Frames only gain clauses. A previously failed push can
                // succeed only after its predecessor frame is strengthened.
                if (last_push_size[level] != frames_[level].size()) {
                    for (const auto& clause : frames_[level]) {
                        if (frames_[level + 1].count(clause)) continue;
                        auto& push = transition_query(level);
                        Clause violation;
                        violation.reserve(clause.size());
                        for (const auto lit : clause) violation.push_back(-lit);
                        if (solve_cube(push, violation, push.next).status == sat::Status::Unsatisfiable) {
                            add(level + 1, clause);
                        }
                    }
                    last_push_size[level] = frames_[level].size();
                }
                if (frames_[level] == frames_[level + 1]) {
                    return {Status::InvariantFound, depth_, std::move(frames_[level])};
                }
            }
        }
        return {Status::Unknown, maximum_depth, {}};
    }

    std::size_t depth() const noexcept { return depth_; }
    std::size_t queries() const noexcept { return queries_; }
    std::size_t initial_zero_rejections() const noexcept { return initial_zero_rejections_; }
    std::size_t cnf_builds() const noexcept { return cnf_builds_; }
    std::size_t projected_bits() const noexcept { return cone_.positions.size(); }
    std::size_t signal_bits() const noexcept { return cone_.signal_bits; }
    std::size_t full_signal_bits() const noexcept { return cone_.full_signal_bits; }
    std::optional<std::size_t> feasible_prefix_bound() const noexcept { return feasible_prefix_bound_; }

private:
    std::unique_ptr<Query> make_query(bool initial, bool transition, bool assumptions,
                                      bool require_failure = false) {
        ++cnf_builds_;
        return std::make_unique<Query>(problem_, initial, transition, assumptions,
                                       &cone_.model, &cone_.encoded_positions, require_failure);
    }

    void begin_query() {
        if (queries_ == maximum_search_queries_) throw SearchLimit{"search_queries"};
        ++queries_;
    }

    static sat::Result require_decision(sat::Result result) {
        if (result.status == sat::Status::Unknown) {
            throw SearchLimit{result.limit_reason ? result.limit_reason : "sat_unknown"};
        }
        return result;
    }

    sat::Result solve(Query& query) {
        return solve(query.solver);
    }

    sat::Result solve(sat::Solver& solver) {
        begin_query();
        return require_decision(solver.solve(proof_limits(problem_.model)));
    }

    sat::Result solve_cube(const Query& query, const Clause& cube, const Clause& variables) {
        begin_query();
        return require_decision(query.solve_cube(cube, variables, proof_limits(problem_.model)));
    }

    std::optional<Clause> bad_state(std::size_t level) {
        if (!bad_query_) {
            bad_query_ = make_query(level == 0, false, true, true);
            bad_query_->constrain(frames_[level], bad_query_->current);
            bad_query_->constrain_target(problem_);
        }
        auto& query = *bad_query_;
        const auto result = solve(query);
        if (result.status == sat::Status::Unsatisfiable) return std::nullopt;
        return query.state(result, cone_.positions);
    }

    bool intersects_initial(const Clause& cube) {
        // A literal that contradicts a fixed bit makes this cube disjoint
        // from the initial states. Use the SAT query for every other case.
        for (const auto lit : cube) {
            const auto bit = bit_index(lit) - 1;
            if (lit > 0 && cone_.initially_zero.at(bit)) {
                ++initial_zero_rejections_;
                return false;
            }
            if (lit < 0 && cone_.initially_one.at(bit)) return false;
        }
        if (!initial_query_) initial_query_ = make_query(true, false, false);
        return solve_cube(*initial_query_, cube, initial_query_->current).status == sat::Status::Satisfiable;
    }

    Query& transition_query(std::size_t level) {
        if (!transition_query_ || transition_level_ != level) {
            transition_query_.reset();
            transition_query_ = make_query(level == 0, true, true);
            transition_query_->constrain(frames_[level], transition_query_->current);
            transition_level_ = level;
        }
        return *transition_query_;
    }

    std::optional<Clause> predecessor(const Clause& cube, std::size_t level) {
        auto& query = transition_query(level);
        const auto result = solve_cube(query, cube, query.next);
        if (result.status == sat::Status::Unsatisfiable) return std::nullopt;
        return query.state(result, cone_.positions);
    }

    bool block(Clause cube, std::size_t level) {
        if (intersects_initial(cube)) {
            candidate_depth_ = depth_ - level;
            return false;
        }
        if (level == 0) throw std::logic_error("PDR predecessor missed initial-state restriction");
        while (const auto prior = predecessor(cube, level - 1)) {
            if (!block(*prior, level - 1)) return false;
        }
        const auto group_size = cube.size() < 8 ? std::size_t{1} : cube.size() / 2;
        for (std::size_t first = 0; first < cube.size();) {
            const auto size = std::min(group_size, cube.size() - first);
            first += retain_required_literals(cube, first, size, level - 1);
        }
        for (auto& lit : cube) lit = -lit;
        for (std::size_t i = 1; i <= level; ++i) add(i, cube);
        return true;
    }

    // Return the number of retained literals so the caller can find the next group
    // after erasures. A failed group is split until each remaining literal is needed.
    std::size_t retain_required_literals(Clause& cube, std::size_t first,
                                         std::size_t count, std::size_t predecessor_level) {
        auto reduced = cube;
        reduced.erase(reduced.begin() + first, reduced.begin() + first + count);
        if (!intersects_initial(reduced) && !predecessor(reduced, predecessor_level)) {
            cube = std::move(reduced);
            return 0;
        }
        if (count == 1) return 1;

        const auto half = count / 2;
        const auto retained = retain_required_literals(cube, first, half, predecessor_level);
        return retained + retain_required_literals(
            cube, first + retained, count - half, predecessor_level);
    }

    void add(std::size_t level, const Clause& clause) {
        if (clause.size() > kMaxInvariantLiterals - stored_literals_) throw SearchLimit{"invariant_literals"};
        problem_.memory.check(clause.size() * sizeof(Literal));
        if (!frames_[level].insert(clause).second) return;
        stored_literals_ += clause.size();
        if (bad_query_ && level == depth_) bad_query_->constrain_clause(clause, bad_query_->current);
        if (transition_query_ && level == transition_level_) {
            transition_query_->constrain_clause(clause, transition_query_->current);
        }
    }

    const Problem& problem_;
    std::vector<Invariant> frames_;
    const SearchCone cone_;
    const std::size_t maximum_search_queries_;
    std::unique_ptr<Query> bad_query_;
    std::unique_ptr<Query> initial_query_;
    std::unique_ptr<Query> transition_query_;
    std::size_t transition_level_ = 0;
    std::size_t queries_ = 0;
    std::size_t cnf_builds_ = 0;
    std::size_t stored_literals_ = 0;
    std::size_t initial_zero_rejections_ = 0;
    std::size_t depth_ = 0;
    std::size_t candidate_depth_ = 0;
    std::optional<std::size_t> feasible_prefix_bound_;
};

constexpr std::string_view kEventHistoryInvariant = "@q3a:event-history";

const TypedExpression* event_history_predicate(const lowering::TIRModule& model,
                                                const lowering::TIRProperty& property) {
    if (!lowering::is_event_mask_profile(model.semantic_profile) || property.kind != "assert" ||
        property.consequent || !lowering::is_same_sample_sequence(property.antecedent) ||
        property.antecedent.terms.size() != 1) return nullptr;
    const auto guarded = [](const TypedExpression& node) {
        return node.kind == "binary" && node.value == "||" && node.operands.size() == 2;
    };
    const auto* predicate = &property.antecedent.terms.front().predicate;
    if (guarded(*predicate)) {
        const auto& disable = predicate->operands.front();
        if (disable.kind == "signal" && disable.value.compare(0, 14, "__q3a_disable_") == 0)
            predicate = &predicate->operands.back();
    }
    if (!guarded(*predicate)) return nullptr;
    const auto& negated = predicate->operands.front();
    if (negated.kind != "unary" || negated.value != "!" || negated.operands.size() != 1) return nullptr;
    const auto& edge = negated.operands.front();
    if (edge.kind != "signal" || edge.value.compare(0, 12, "__q3a_event_") != 0) return nullptr;
    const auto& body = predicate->operands.back();
    const auto has_history = [&](const auto& self, const TypedExpression& node) -> bool {
        return node.kind == "history_ref" || std::any_of(node.operands.begin(), node.operands.end(),
            [&](const auto& child) { return self(self, child); });
    };
    return has_history(has_history, body) ? &body : nullptr;
}

const TypedExpression* required_event_history_predicate(const Problem& problem) {
    const auto& properties = problem.original.properties;
    const auto target = std::find_if(properties.begin(), properties.end(),
        [&](const auto& property) { return property.name == problem.property; });
    if (target != properties.end()) {
        if (const auto* body = event_history_predicate(problem.original, *target)) return body;
    }
    throw std::invalid_argument("certificate does not identify a sampled Event Mask history assertion");
}

void validate_invariant_signal(const Problem& problem, std::string_view name) {
    if (name.empty()) return;
    if (name == kEventHistoryInvariant) {
        (void)required_event_history_predicate(problem);
        return;
    }
    const auto& signals = problem.original.signals;
    const auto signal = std::find_if(signals.begin(), signals.end(),
        [&](const auto& item) { return item.name == name; });
    if (problem.cover || signal == signals.end() || signal->width != 1 ||
        name.find_first_of("\r\n") != std::string_view::npos) {
        throw std::invalid_argument("invariant signal must name a one-bit source signal for an assertion proof");
    }
}

void build_obligation(Query& query, const Problem& problem,
                      const Invariant& invariant, std::size_t id, std::string_view invariant_signal) {
    if (!invariant_signal.empty()) {
        const auto add_predicate = [&](std::size_t frame, bool require) {
            const auto& signals = query.encoder.frames().at(frame);
            const auto bit = invariant_signal == kEventHistoryInvariant
                ? query.encoder.encode_query_predicate(frame, *required_event_history_predicate(problem))
                : signals.at(std::string(invariant_signal)).front();
            const auto& startup = problem.prepared.startup_state;
            if (startup.empty()) {
                query.solver.add_clause({require ? bit : -bit});
                return;
            }
            // The pre-start branch denotes the actual initial frame. In
            // particular, reset history must have its seeded value here.
            const auto started = signals.at(startup).front();
            Clause initial;
            for (const auto& value : problem.model.initial_values) {
                if (value.signal == startup) continue;
                const auto& bits = signals.at(value.signal);
                for (std::size_t bit_index = 0; bit_index < bits.size(); ++bit_index) {
                    const auto literal = bits[bit_index];
                    initial.push_back(value.value.bit(bit_index) ? literal : -literal);
                }
            }
            for (const auto& guard : problem.model.history_guards) {
                for (const auto& state : guard.state_chain) {
                    initial.push_back(-signals.at(state).front());
                }
            }
            query.solver.add_clause({-started, require ? bit : -bit});
            if (require) {
                for (const auto literal : initial) query.solver.add_clause({started, literal});
            } else {
                for (auto& literal : initial) literal = -literal;
                initial.push_back(started);
                query.solver.add_clause(initial);
            }
        };
        if (id != 0) add_predicate(0, true);
        if (id == 2) query.constrain_target(problem);
        else add_predicate(id, false);
        return;
    }
    if (id == 0) {
        query.violate(invariant, query.current);
    } else if (id == 1) {
        query.constrain(invariant, query.current);
        query.violate(invariant, query.next);
    } else {
        query.constrain(invariant, query.current);
        query.constrain_target(problem);
    }
}

Clause add_parity_safety_goals(Query& query, const Problem& problem) {
    if (!lowering::is_event_mask_profile(problem.model.semantic_profile)) return {};
    const auto target = std::find_if(problem.model.properties.begin(), problem.model.properties.end(),
        [&](const auto& item) { return item.name == problem.property; });
    if (target == problem.model.properties.end()) return {};
    const auto parts = sat::parity_assertion_parts(*target);
    Clause failures;
    failures.reserve(parts.size());
    for (const auto& part : parts) failures.push_back(-query.encoder.encode_query_predicate(0, part));
    if (!failures.empty()) query.solver.add_clause(failures);
    return failures;
}

Clause add_source_consecution_goals(Query& query, const Problem& problem, std::string_view invariant_signal) {
    if (invariant_signal.empty() || invariant_signal == kEventHistoryInvariant ||
        !problem.prepared.startup_state.empty() || !lowering::is_event_mask_profile(problem.model.semantic_profile))
        return {};

    std::map<std::string, const TypedExpression*> aliases;
    for (const auto& equation : problem.model.combinational_equations) {
        if (equation.target_width == 1) aliases.emplace(equation.target, &equation.expression);
    }
    const auto invariant = aliases.find(std::string(invariant_signal));
    if (invariant == aliases.end()) return {};

    constexpr std::size_t limit = 1024;
    using Parts = std::vector<TypedExpression>;
    std::size_t visited = 0;
    bool split_equality = false;
    const auto split = [&](const auto& self, const TypedExpression& expr, unsigned depth) -> Parts {
        if (++visited > 8192 || depth == 48 || expr.width != 1) return {expr};
        if (expr.kind == "signal") {
            const auto found = aliases.find(expr.value);
            if (found == aliases.end()) return {expr};
            auto parts = self(self, *found->second, depth + 1);
            return parts.size() > 1 ? std::move(parts) : Parts{expr};
        }
        if (expr.kind != "binary" || expr.operands.size() != 2) return {expr};
        const auto& lhs = expr.operands[0];
        const auto& rhs = expr.operands[1];
        if (expr.value == "==" && lhs.width > 1 && lhs.width <= limit && lhs.width == rhs.width) {
            split_equality = true;
            problem.memory.check();
            Parts parts;
            parts.reserve(static_cast<std::size_t>(lhs.width));
            for (std::uint64_t bit = 0; bit < lhs.width; ++bit) {
                auto equality = expr;
                for (auto& operand : equality.operands) {
                    const auto location = operand.location;
                    operand = {"select", "bit", 1, false, location,
                        {std::move(operand), {"constant", std::to_string(bit), 32, false, location, {}}}};
                }
                parts.push_back(std::move(equality));
            }
            return parts;
        }
        if (expr.value != "&&" && expr.value != "||") return {expr};
        auto left = self(self, lhs, depth + 1);
        auto right = self(self, rhs, depth + 1);
        if (expr.value == "&&") {
            if (left.size() + right.size() > limit) return {expr};
            left.insert(left.end(), std::make_move_iterator(right.begin()), std::make_move_iterator(right.end()));
            return left;
        }
        // Distribute OR over one conjunctive operand. Distributing both
        // would multiply the goal count while proving the same predicate.
        const auto index = left.size() >= right.size() ? 0U : 1U;
        auto parts = index == 0 ? std::move(left) : std::move(right);
        if (parts.size() == 1) return {expr};
        for (auto& part : parts) {
            auto guarded = expr;
            guarded.operands[index] = std::move(part);
            part = std::move(guarded);
        }
        return parts;
    };
    const auto parts = split(split, *invariant->second, 0);
    if (!split_equality || parts.size() <= 1) return {};
    Clause failures;
    failures.reserve(parts.size());
    for (const auto& part : parts) {
        problem.memory.check();
        failures.push_back(-query.encoder.encode_query_predicate(1, part));
    }
    // The next-state invariant is the conjunction of these parts: each
    // failed part supplies one way to satisfy the original negative goal.
    query.solver.add_clause(failures);
    return failures;
}

std::string model_hash(const Problem& problem) {
    return sha256_hex(lowering::serialize_tir(problem.model));
}

std::optional<std::string> legacy_model_hash(const lowering::TIRModule& model) {
    if (model.schema_version != "Q3A-TIR-0.5" || !model.initial_values.empty() ||
        !model.cnf_encoding.empty() || !model.four_state_async_resets.empty() || model.four_state_falling_edge) {
        return std::nullopt;
    }
    auto text = lowering::serialize_tir(model);
    constexpr std::string_view modern = "{\"schema_version\":\"Q3A-TIR-0.5\"";
    constexpr std::string_view legacy = "{\"schema_version\":\"Q3A-TIR-0.4\"";
    constexpr std::string_view empty_initial_values = ",\"initial_values\":[]";
    const auto initial = text.find(empty_initial_values);
    if (text.compare(0, modern.size(), modern) != 0 || initial == std::string::npos) return std::nullopt;
    text.erase(initial, empty_initial_values.size());
    text.replace(0, modern.size(), legacy);
    return sha256_hex(text);
}

void require_output(std::ofstream& output) {
    output.close();
    if (!output) throw std::runtime_error("PDR evidence could not be written");
}

void remove_certificate_payload(const std::filesystem::path& path) {
    std::error_code ignored;
    if (bundle::detail::canonical_directory(path, ignored) != path || ignored) return;
    for (const auto* name : kObligations) {
        std::filesystem::remove(path / (std::string(name) + ".cnf"), ignored);
        std::filesystem::remove(path / (std::string(name) + ".q3adrat"), ignored);
    }
    for (const auto* name : kInductionObligations) {
        std::filesystem::remove(path / (std::string(name) + ".cnf"), ignored);
        std::filesystem::remove(path / (std::string(name) + ".q3adrat"), ignored);
    }
    std::filesystem::remove(path / kEventInductionCertificateFile, ignored);
    std::filesystem::remove(path / "proof-body.tmp", ignored);
    std::filesystem::remove(path / "invariant.txt", ignored);
    std::filesystem::remove(path / kInvariantSeedFile, ignored);
    std::filesystem::remove(path / kCertificateRunConfigurationFile, ignored);
    std::filesystem::remove(path, ignored);
}

class CertificateStaging {
public:
    explicit CertificateStaging(const std::filesystem::path& destination, std::vector<std::string> children = {})
        : children_(std::move(children)) {
        auto absolute = bundle::detail::absolute_windows_file_path(destination);
        if (absolute.has_relative_path() && absolute.filename().empty()) {
            absolute = absolute.parent_path();
        }
        if (absolute.filename().empty()) throw std::runtime_error("PDR evidence needs a directory name");
        std::error_code error;
        const auto parent = bundle::detail::canonical_directory(absolute.parent_path(), error);
        if (error) throw std::runtime_error("cannot resolve PDR evidence parent directory: " + error.message());
        destination_ = parent / absolute.filename();
        if (std::filesystem::exists(destination_)) {
            throw std::runtime_error("PDR evidence directory already exists");
        }
        static std::atomic<std::uint64_t> sequence{0};
        const auto nonce = std::chrono::high_resolution_clock::now().time_since_epoch().count();
        const std::string prefix = children_.empty() ? ".q3apdr-" : ".q3apdr-group-";
        path_ = parent / (prefix + std::to_string(nonce) + "-" + std::to_string(sequence.fetch_add(1)));
        if (!std::filesystem::create_directory(path_)) {
            throw std::runtime_error("cannot create temporary PDR evidence directory");
        }
    }

    CertificateStaging(const CertificateStaging&) = delete;
    CertificateStaging& operator=(const CertificateStaging&) = delete;

    ~CertificateStaging() {
        if (published_) return;
        try {
            if (children_.empty()) {
                remove_certificate_payload(path_);
                return;
            }
            std::error_code ignored;
            if (bundle::detail::canonical_directory(path_, ignored) != path_ || ignored) return;
            for (const auto& child : children_) remove_certificate_payload(path_ / child);
            std::filesystem::remove(path_, ignored);
        } catch (...) {
            // Cleanup must preserve the original error during exception unwinding.
        }
    }

    const std::filesystem::path& path() const noexcept { return path_; }

    void publish() {
        if (const auto error = q3a::publish_no_replace(path_, destination_)) {
            throw std::runtime_error("cannot publish checked PDR evidence: " + error.message());
        }
        published_ = true;
    }

private:
    std::filesystem::path destination_;
    std::filesystem::path path_;
    std::vector<std::string> children_;
    bool published_ = false;
};

std::string invariant_header(const Problem& problem, const std::string& digest,
                             std::string_view invariant_signal = {},
                             bool property_cone = false) {
    if (!invariant_signal.empty()) {
        return "Q3A_PDR_INVARIANT 2\n" + digest + "\n" + problem.property + "\n" +
            std::string(invariant_signal) + "\n";
    }
    if (property_cone) {
        return "Q3A_PDR_INVARIANT " + std::to_string(kPropertyConeInvariantSchema) +
            "\n" + digest + "\n" + problem.property +
            "\nproperty-cone-v1\n";
    }
    return "Q3A_PDR_INVARIANT 1\n" + digest + "\n" + problem.property + "\n";
}

Invariant read_invariant_clauses(std::istream& input, std::size_t state_bits, const MemoryBudget& memory) {
    Invariant invariant;
    std::size_t literals = 0;
    std::string line;
    memory.check(kMaxEvidenceLine);
    std::vector<char> buffer(kMaxEvidenceLine);
    while (input.getline(buffer.data(), buffer.size())) {
        if (input.eof()) throw std::runtime_error("PDR invariant line must end with a newline");
        memory.check(static_cast<std::uint64_t>(input.gcount()) * 2);
        line.assign(buffer.data(), static_cast<std::size_t>(input.gcount() - 1));
        std::istringstream row(line);
        Clause clause;
        std::string token;
        std::size_t previous = 0;
        bool ended = false;
        while (row >> token) {
            Literal literal = 0;
            const auto parsed = std::from_chars(token.data(), token.data() + token.size(), literal);
            if (parsed.ec != std::errc() || parsed.ptr != token.data() + token.size()) {
                throw std::runtime_error("invalid PDR invariant literal");
            }
            if (literal == 0) {
                ended = !(row >> token);
                break;
            }
            const auto position = bit_index(literal);
            if (position <= previous || position > state_bits || ++literals > kMaxInvariantLiterals) {
                throw std::runtime_error("PDR invariant literal is out of range, repeated, or unordered");
            }
            previous = position;
            clause.push_back(literal);
        }
        if (!ended || !invariant.insert(std::move(clause)).second) {
            throw std::runtime_error("invalid or duplicate PDR invariant clause");
        }
    }
    if (!input.eof() || input.bad()) throw std::runtime_error("invalid PDR invariant input");
    return invariant;
}

Invariant read_invariant(const Problem& problem, const std::string& digest,
                         std::istream& input, std::string_view invariant_signal,
                         bool property_cone = false) {
    const auto header = invariant_header(problem, digest, invariant_signal, property_cone);
    std::string actual(header.size(), '\0');
    if (!input.read(actual.data(), actual.size()) || actual != header) {
        throw CertificateIdentityMismatch{};
    }
    if (!invariant_signal.empty() && input.peek() != std::char_traits<char>::eof()) {
        throw std::runtime_error("source invariant certificate contains unexpected state clauses");
    }
    return read_invariant_clauses(input, problem.state_bits, problem.memory);
}

constexpr std::string_view kSeedHeader = "Q3A_PDR_SEED 1";

void write_invariant_seed(const Problem& problem, const Invariant& invariant,
                          const std::filesystem::path& directory) {
    const auto& equations = problem.model.next_state_equations;
    std::ofstream output(directory / kInvariantSeedFile, std::ios::binary);
    output << kSeedHeader << '\n' << equations.size() << '\n';
    for (const auto& equation : equations) {
        problem.memory.check();
        output << equation.target_width << '\t' << equation.target << '\n';
    }
    for (const auto& clause : invariant) {
        problem.memory.check();
        for (const auto literal : clause) output << literal << ' ';
        output << "0\n";
    }
    require_output(output);
}

Invariant read_invariant_seed(const Problem& problem, std::istream& input) {
    struct StateRange { std::size_t offset; std::size_t width; };
    std::unordered_map<std::string_view, StateRange> states;
    std::size_t offset = 1;
    for (const auto& equation : problem.model.next_state_equations) {
        const auto width = static_cast<std::size_t>(equation.target_width);
        if (!states.emplace(equation.target, StateRange{offset, width}).second) {
            throw std::runtime_error("duplicate state name in the target model");
        }
        offset += width;
    }

    problem.memory.check(kMaxEvidenceLine + kMaxStateBits * sizeof(Literal));
    std::vector<char> buffer(kMaxEvidenceLine);
    const auto read_row = [&] {
        if (!input.getline(buffer.data(), buffer.size()) || input.eof()) {
            throw std::runtime_error("invalid PDR seed line");
        }
        problem.memory.check();
        return std::string_view(buffer.data(), static_cast<std::size_t>(input.gcount() - 1));
    };
    const auto read_size = [](std::string_view value, std::size_t maximum) {
        std::size_t size = 0;
        const auto parsed = std::from_chars(value.data(), value.data() + value.size(), size);
        if (parsed.ec != std::errc() || parsed.ptr != value.data() + value.size() || size > maximum) {
            throw std::runtime_error("invalid PDR seed state count or width");
        }
        return size;
    };
    if (read_row() != kSeedHeader) throw std::runtime_error("invalid PDR seed header");
    const auto count = read_size(read_row(), kMaxStateBits);
    std::vector<Literal> positions{0};
    std::set<std::string> old_names;
    for (std::size_t index = 0; index < count; ++index) {
        const auto row = read_row();
        const auto separator = row.find('\t');
        if (separator == std::string_view::npos) throw std::runtime_error("invalid PDR seed state row");
        const auto width = read_size(row.substr(0, separator), kMaxStateBits - (positions.size() - 1));
        const auto name = row.substr(separator + 1);
        if (width == 0 || name.empty() || name.find_first_of("\r\t\0", 0, 3) != std::string_view::npos ||
            !old_names.emplace(name).second) throw std::runtime_error("invalid or duplicate PDR seed state");
        const auto current = states.find(name);
        for (std::size_t bit = 0; bit < width; ++bit) {
            positions.push_back(current != states.end() && current->second.width == width
                ? static_cast<Literal>(current->second.offset + bit) : 0);
        }
    }
    auto old_clauses = read_invariant_clauses(input, positions.size() - 1, problem.memory);
    Invariant translated;
    while (!old_clauses.empty()) {
        problem.memory.check();
        auto entry = old_clauses.extract(old_clauses.begin());
        auto& clause = entry.value();
        if (clause.empty()) throw std::runtime_error("empty PDR seed clause");
        for (auto& literal : clause) {
            const auto position = positions[bit_index(literal)];
            if (position == 0) throw std::runtime_error("PDR seed references an incompatible state");
            literal = literal < 0 ? -position : position;
        }
        std::sort(clause.begin(), clause.end(), [](Literal left, Literal right) {
            return bit_index(left) < bit_index(right);
        });
        translated.insert(std::move(entry));
    }
    return translated;
}

checker::ArtifactMetadata metadata(std::size_t id, const std::string& model,
                                   const std::string& query) {
    return {std::string("pdr-") + kObligations[id], checker::kCheckerId, model, query};
}

void check_result(const checker::CheckResult& result) {
    if (result.accepted) return;
    if (result.resource_limited) throw SearchLimit{"proof_checker", result.message};
    throw std::runtime_error("independent PDR DRAT check failed: " + result.message);
}

CertificateObligation check_certificate_obligation(WriteLockedInput& cnf, const std::filesystem::path& path,
    const checker::ArtifactMetadata& identity, const MemoryBudget& memory) {
    WriteLockedInput artifact(path);
    auto limits = checker::artifact_checker_limits(identity.query_kind);
    limits.check_memory = [&memory](std::uint64_t pending) { memory.check(pending); };
    check_result(checker::verify_drat_artifact(cnf.stream(), artifact.stream(), identity, limits));
    artifact.rewind();
    return {identity.query_kind, identity.query_sha256, sha256_stream(artifact.stream())};
}

} // namespace

std::string_view event_history_invariant(const lowering::TIRModule& model,
                                         const lowering::TIRProperty& property) {
    return event_history_predicate(model, property) ? kEventHistoryInvariant : std::string_view{};
}

BoundedCone project_bounded_model(const lowering::TIRModule& model, std::string_view property,
                                  const std::vector<std::string_view>& extra_roots) {
    auto cone = build_search_cone(model, property, std::nullopt, extra_roots);
    validate_property_cone(model, property, cone);
    for (const auto root : extra_roots) {
        if (std::none_of(cone.model.signals.begin(), cone.model.signals.end(),
                [&](const auto& signal) { return signal.name == root; })) {
            throw std::logic_error("property cone omitted a required signal '" + std::string(root) + "'");
        }
    }
    return {std::move(cone.model), cone.signal_bits, cone.full_signal_bits, {}};
}

BoundedCone project_bounded_model(lowering::TIRModule&& model, std::string_view property,
                                  const std::vector<std::string_view>& extra_roots) {
    auto cone = build_search_cone(model, property, std::nullopt, extra_roots, &model);
    return {std::move(cone.model), cone.signal_bits, cone.full_signal_bits, std::move(cone.allocation_masks)};
}

lowering::TIRModule activation_model(const lowering::TIRModule& model, const std::string& property) {
    const auto source = std::find_if(model.properties.begin(), model.properties.end(),
        [&](const auto& candidate) { return candidate.name == property && candidate.kind == "assert"; });
    if (source == model.properties.end()) {
        throw std::invalid_argument("PDR activation analysis requires an assertion");
    }
    auto derived = model;
    auto& assertion = derived.properties.at(static_cast<std::size_t>(source - model.properties.begin()));
    auto& sequence = assertion.consequent ? *assertion.consequent : assertion.antecedent;
    // Retain every sampling offset and validity guard. Force the obligation
    // to fail only when the original assertion was eligible for evaluation.
    for (auto& term : sequence.terms) {
        term.predicate = {"literal", "1'b0", 1, false, term.predicate.location, {}};
    }
    for (auto& edge : sequence.automaton.transitions) {
        edge.predicate = {"literal", "1'b0", 1, false, edge.predicate.location, {}};
    }
    derived.input_hash = sha256_hex("Q3A-PDR-ASSERTION-ACTIVATION-1\n" + model.input_hash);
    return derived;
}

Result search(const lowering::TIRModule& model, const std::string& property,
              std::size_t maximum_depth, std::size_t maximum_search_queries,
              const MemoryBudget& memory, std::size_t minimum_feasibility_bound) {
    if (maximum_depth == 0 || maximum_depth > kMaximumDepth) {
        throw std::invalid_argument("PDR depth must be in 1..128");
    }
    if (maximum_search_queries == 0) throw std::invalid_argument("PDR search query limit must be positive");
    if (minimum_feasibility_bound > kMaximumDepth) {
        throw std::invalid_argument("PDR feasibility bound must be in 0..128");
    }
    const auto search_model = [&](const lowering::TIRModule& input, std::size_t query_budget,
                                  bool project_bits) -> Result {
        const Problem problem(input, property, memory);
        Frames frames(problem, query_budget, project_bits);
        try {
            auto result = frames.run(maximum_depth, minimum_feasibility_bound);
            result.search_queries = frames.queries();
            result.search_cnf_builds = frames.cnf_builds();
            result.search_state_bits = frames.projected_bits();
            result.full_state_bits = problem.state_bits;
            result.search_signal_bits = frames.signal_bits();
            result.full_signal_bits = frames.full_signal_bits();
            result.initial_zero_rejections = frames.initial_zero_rejections();
            result.feasible_prefix_bound = frames.feasible_prefix_bound();
            return result;
        } catch (const SearchLimit& limit) {
            return {Status::ResourceLimited, frames.depth(), {}, frames.queries(), frames.cnf_builds(),
                frames.projected_bits(), problem.state_bits, frames.signal_bits(), frames.full_signal_bits(),
                frames.initial_zero_rejections(), frames.feasible_prefix_bound(), limit.reason};
        }
    };
    const auto goal = std::find_if(model.properties.begin(), model.properties.end(),
        [&](const auto& item) { return item.name == property; });
    if (goal == model.properties.end() || !lowering::is_event_mask_profile(model.semantic_profile)) {
        return search_model(model, maximum_search_queries, false);
    }
    const auto parts = sat::parity_assertion_parts(*goal);
    if (parts.empty()) return search_model(model, maximum_search_queries, false);

    memory.check();
    auto projected = model;
    auto& sequence = projected.properties[static_cast<std::size_t>(goal - model.properties.begin())].antecedent;
    Result combined{Status::InvariantFound, 0, {}};
    for (const auto& part : parts) {
        sequence.terms.front().predicate = part;
        sequence.automaton.transitions.front().predicate = part;
        auto lane = search_model(projected, maximum_search_queries - combined.search_queries, true);
        combined.search_queries += lane.search_queries;
        combined.search_cnf_builds += lane.search_cnf_builds;
        combined.initial_zero_rejections += lane.initial_zero_rejections;
        if (lane.status != Status::InvariantFound) {
            if (lane.status != Status::Inconsistent && combined.search_queries < maximum_search_queries) {
                auto fallback = search_model(model, maximum_search_queries - combined.search_queries, false);
                fallback.search_queries += combined.search_queries;
                fallback.search_cnf_builds += combined.search_cnf_builds;
                return fallback;
            }
            lane.search_queries = combined.search_queries;
            lane.search_cnf_builds = combined.search_cnf_builds;
            return lane;
        }
        combined.depth = std::max(combined.depth, lane.depth);
        combined.search_state_bits = std::max(combined.search_state_bits, lane.search_state_bits);
        combined.search_signal_bits = std::max(combined.search_signal_bits, lane.search_signal_bits);
        combined.full_state_bits = lane.full_state_bits;
        combined.full_signal_bits = lane.full_signal_bits;
        combined.feasible_prefix_bound = lane.feasible_prefix_bound;
        combined.invariant.merge(lane.invariant);
        if (&part != &parts.back() && combined.search_queries == maximum_search_queries) {
            combined.status = Status::ResourceLimited;
            combined.invariant.clear();
            combined.limit_reason = "search_queries";
            return combined;
        }
    }
    // The caller independently certifies these clauses against the original goal.
    return combined;
}

static Result refine_state(const lowering::TIRModule& model, const std::string& property,
    std::size_t maximum_depth, std::size_t maximum_search_queries, const MemoryBudget& memory,
    std::size_t minimum_feasibility_bound, const lowering::EventStateBindings* event_bindings) {
    constexpr std::size_t maximum_rounds = 4;
    // Keep most of the Event Mask budget available for the exact fallback.
    const auto pilot_budget = event_bindings ? maximum_search_queries / 8 : maximum_search_queries;
    const auto goal = std::find_if(model.properties.begin(), model.properties.end(),
        [&](const auto& check) { return check.name == property && check.kind == "assert"; });
    if (goal == model.properties.end() || pilot_budget < 4)
        return search(model, property, maximum_depth, maximum_search_queries, memory, minimum_feasibility_bound);

    // A cut replaces a next-state function with a fresh input. Every
    // concrete execution embeds in the abstract system by choosing that
    // input to equal the concrete next value. State and initial numbering
    // remain unchanged, so a candidate invariant can be checked on source.
    const auto targets = [&] {
        auto cone = build_search_cone(model, property, std::nullopt);
        std::unordered_set<std::string> names;
        for (auto& equation : cone.model.next_state_equations) names.insert(std::move(equation.target));
        return names;
    }();
    std::unordered_set<std::string_view> state;
    std::set<std::string> names;
    for (const auto& signal : model.signals) {
        names.insert(signal.name);
        if (signal.role == "state" || signal.role == "output_state") state.insert(signal.name);
    }
    std::vector<std::size_t> cuts;
    for (std::size_t i = 0; i < model.next_state_equations.size(); ++i) {
        const auto& equation = model.next_state_equations[i];
        if (!targets.count(equation.target) || !state.count(equation.target)) continue;
        if (event_bindings) {
            // Keep global clock history and reset scheduling in the abstract model.
            const auto owner = event_bindings->state_domains.find(equation.target);
            if (owner == event_bindings->state_domains.end() || owner->second == lowering::kGlobalEventStep)
                continue;
        }
        cuts.push_back(i);
    }
    if (cuts.empty())
        return search(model, property, maximum_depth, maximum_search_queries, memory, minimum_feasibility_bound);

    Result stats{Status::Unknown, 0, {}};
    const auto account = [&](const Result& step) {
        stats.search_queries += step.search_queries;
        stats.search_cnf_builds += step.search_cnf_builds;
    };
    const auto publish = [&](Result result) {
        result.search_queries = stats.search_queries;
        result.search_cnf_builds = stats.search_cnf_builds;
        result.abstraction_rounds = stats.abstraction_rounds;
        result.spurious_candidates = stats.spurious_candidates;
        result.restored_equations = stats.restored_equations;
        result.abstraction_checks = stats.abstraction_checks;
        return result;
    };

    const auto bounded = [&](const lowering::TIRModule& input, std::size_t depth, bool violation,
                              std::vector<std::size_t>* mismatches = nullptr) {
        ++stats.search_queries;
        ++stats.search_cnf_builds;
        ++stats.abstraction_checks;
        sat::Solver solver([&](std::uint64_t bytes) { memory.check(bytes); },
            sat::use_compact_bmc_clause_storage(depth));
        sat::TransitionCnfEncoder encoder(solver, input);
        encoder.encode(depth, true, sat::use_compact_bmc_frame_aliasing(depth));
        encoder.constrain_assumptions();
        std::optional<sat::TransitionCnfEncoder::AssertionQuery> query;
        if (violation) {
            query.emplace(encoder.add_assertion_violation(property));
            solver.add_clause(query->violation_literals);
        }
        sat::Limits limits;
        limits.decisions = 100000;
        limits.propagations = 4000000;
        const auto witness = solver.solve_incremental(limits);
        if (witness.status != sat::Status::Satisfiable || !mismatches) return witness.status;

        const auto holds = [&](Literal literal) {
            const auto index = literal < 0 ? -static_cast<std::int64_t>(literal) : literal;
            const auto bit = witness.assignment.at(static_cast<std::size_t>(index));
            if (bit < 0) throw std::logic_error("state refinement witness has an unassigned bit");
            return bit == (literal > 0 ? 1 : 0);
        };
        const auto match = std::find_if(query->violation_literals.begin(), query->violation_literals.end(), holds);
        if (match == query->violation_literals.end())
            throw std::logic_error("state refinement witness has no violating sample");
        const auto end = query->violation_frames.at(
            static_cast<std::size_t>(match - query->violation_literals.begin()));
        const auto sample = [&](std::size_t frame) {
            replay::Frame values;
            encoder.frames().at(frame).for_each([&](const auto& name, auto bits) {
                lowering::PackedValue value(bits.size(), 0);
                for (std::size_t bit = 0; bit < bits.size(); ++bit)
                    if (holds(bits[bit])) value.set_bit(bit);
                values.emplace(name, std::move(value));
            });
            return values;
        };
        auto previous = sample(0);
        for (std::size_t frame = 1; frame <= end; ++frame) {
            memory.check();
            auto current = sample(frame);
            for (const auto index : cuts) {
                const auto& equation = model.next_state_equations[index];
                const auto expected = replay::evaluate_packed(equation.expression, previous);
                if (expected != current.at(equation.target)) mismatches->push_back(index);
            }
            if (!mismatches->empty()) break;
            previous = std::move(current);
        }
        return witness.status;
    };

    std::vector<std::string> inputs(model.next_state_equations.size());
    for (const auto index : cuts) {
        const auto stem = "__q3a_refine_" + std::to_string(index);
        auto name = stem;
        for (std::size_t suffix = 1; !names.insert(name).second; ++suffix)
            name = stem + "_" + std::to_string(suffix);
        inputs[index] = std::move(name);
    }
    for (std::size_t round = 0; round < maximum_rounds && !cuts.empty(); ++round) {
        const auto remaining = pilot_budget - stats.search_queries;
        if (remaining < 4) break;
        try {
            memory.check();
            auto abstract = model;
            for (const auto index : cuts) {
                auto& equation = abstract.next_state_equations[index];
                const auto& name = inputs[index];
                abstract.signals.push_back({name, equation.target_width, equation.expression.is_signed,
                                            "input", equation.location});
                equation.expression = {"signal", name, equation.target_width, equation.expression.is_signed,
                                       equation.location, {}};
            }
            ++stats.abstraction_rounds;
            auto candidate = search(abstract, property, maximum_depth, remaining / 2, memory,
                                    minimum_feasibility_bound);
            account(candidate);
            if (candidate.status == Status::Inconsistent) {
                if (bounded(model, candidate.depth, false) == sat::Status::Unsatisfiable)
                    return publish(std::move(candidate));
                break;
            }
            if (candidate.status == Status::InvariantFound || candidate.status == Status::CounterexampleCandidate) {
                const bool violation = candidate.status == Status::CounterexampleCandidate;
                const auto prefix = candidate.feasible_prefix_bound.value_or(minimum_feasibility_bound);
                if (violation && prefix > candidate.depth) break;
                const auto bound = violation ? candidate.depth : prefix;
                const auto concrete = bounded(model, bound, violation);
                if (concrete == sat::Status::Satisfiable) {
                    candidate.feasible_prefix_bound = bound;
                    return publish(std::move(candidate));
                }
                if (concrete == sat::Status::Unknown) break;
                if (!violation) return publish({Status::Inconsistent, bound, {}});
                ++stats.spurious_candidates;
                std::vector<std::size_t> mismatches;
                bounded(abstract, bound, true, &mismatches);
                if (mismatches.empty()) break;
                stats.restored_equations += mismatches.size();
                cuts.erase(std::remove_if(cuts.begin(), cuts.end(), [&](std::size_t index) {
                    return std::binary_search(mismatches.begin(), mismatches.end(), index);
                }), cuts.end());
            } else {
                break;
            }
        } catch (const MemoryBudgetExceeded&) {
            break;
        }
    }
    if (stats.search_queries >= maximum_search_queries) {
        stats.status = Status::ResourceLimited;
        stats.limit_reason = "search_queries";
        return stats;
    }
    auto exact = search(model, property, maximum_depth, maximum_search_queries - stats.search_queries,
                        memory, minimum_feasibility_bound);
    account(exact);
    return publish(std::move(exact));
}

Result search_with_state_refinement(const lowering::TIRModule& model, const std::string& property,
    std::size_t maximum_depth, std::size_t maximum_search_queries, const MemoryBudget& memory,
    std::size_t minimum_feasibility_bound) {
    return refine_state(model, property, maximum_depth, maximum_search_queries, memory,
                        minimum_feasibility_bound, nullptr);
}

Result search_with_event_state_refinement(const lowering::EventMaskModel& model, const std::string& property,
    std::size_t maximum_depth, std::size_t maximum_search_queries, const MemoryBudget& memory,
    std::size_t minimum_feasibility_bound) {
    return refine_state(model.transition, property, maximum_depth, maximum_search_queries, memory,
                        minimum_feasibility_bound, &model);
}

static bool check_invariant_obligations(const Problem& problem, const Invariant& invariant) {
    for (std::size_t id = 0; id < kObligations.size(); ++id) {
        Query query(problem, id == 0, id == 1, id != 0);
        build_obligation(query, problem, invariant, id, {});
        if (query.solver.solve(proof_limits(problem.model)).status != sat::Status::Unsatisfiable) return false;
    }
    return true;
}

bool check_safety_invariant(const lowering::TIRModule& model, const std::string& property,
                           const Invariant& invariant, const MemoryBudget& memory) {
    const Problem problem(model, property, memory);
    return !problem.cover && check_invariant_obligations(problem, invariant);
}

std::optional<Invariant> load_invariant_seed(const lowering::TIRModule& model, const std::string& property,
    const std::filesystem::path& certificate_directory, const MemoryBudget& memory) {
    const Problem problem(model, property, memory);
    try {
        const auto root = bundle::detail::absolute_windows_file_path(certificate_directory);
        WriteLockedInput input(root / kInvariantSeedFile);
        return read_invariant_seed(problem, input.stream());
    } catch (const MemoryBudgetExceeded&) {
        throw;
    } catch (const std::runtime_error&) {
        return std::nullopt;
    }
}

bool check_invariant_seed(const lowering::TIRModule& model, const std::string& property,
    const Invariant& invariant, const MemoryBudget& memory,
    std::size_t maximum_depth, std::size_t minimum_feasibility_bound) {
    const Problem problem(model, property, memory);
    const auto feasible = check_feasible_prefix(problem, maximum_depth, minimum_feasibility_bound,
        [&](sat::Solver& solver) { return solver.solve(proof_limits(problem.model)).status; });
    return feasible.status == sat::Status::Satisfiable && check_invariant_obligations(problem, invariant);
}

std::optional<CheckedCertificate> certify(const lowering::TIRModule& model, const std::string& property,
             const Invariant& invariant, const std::filesystem::path& directory,
             const MemoryBudget& memory, std::string_view run_configuration,
             CertificateLimit* limit, std::string_view invariant_signal, bool speculative) {
    if (limit) *limit = {};
    const Problem problem(model, property, memory);
    validate_invariant_signal(problem, invariant_signal);
    if (!invariant_signal.empty()) {
        Query feasible(problem, true, false, true);
        const auto status = feasible.solver.solve(proof_limits(problem.model));
        if (status.status != sat::Status::Satisfiable) {
            if (limit) *limit = {status.status == sat::Status::Unsatisfiable ?
                "inconsistent_initial_environment" : "sat_unknown", nullptr};
            return std::nullopt;
        }
        // A speculative source invariant must honor the environment
        // feasibility check of ordinary PDR before publishing a proof.
        if (speculative && problem.prepared.assumption_horizon != 0) {
            sat::Solver solver([&](std::uint64_t bytes) { memory.check(bytes); });
            sat::TransitionCnfEncoder original(solver, problem.original);
            original.encode(problem.prepared.assumption_horizon);
            original.constrain_assumptions();
            const auto prefix = solver.solve(proof_limits(problem.model));
            if (prefix.status != sat::Status::Satisfiable) {
                if (limit) *limit = {prefix.status == sat::Status::Unsatisfiable
                    ? "inconsistent_initial_environment" : "sat_unknown", nullptr};
                return std::nullopt;
            }
        }
    }
    CheckedCertificate certificate{model_hash(problem), {}, {}};
    certificate.obligations.reserve(kObligations.size());
    const auto& digest = certificate.model_sha256;
    const bool use_property_cone = invariant_signal.empty();
    std::optional<SearchCone> certificate_cone;
    if (use_property_cone) {
        certificate_cone.emplace(build_search_cone(problem));
        validate_property_cone(problem.model, problem.property, *certificate_cone);
    }
    CertificateStaging staging(directory);
    const auto body_path = staging.path() / "proof-body.tmp";
    const char* obligation = nullptr;
    try {
        for (std::size_t id = 0; id < kObligations.size(); ++id) {
            Query query(problem, id == 0, id == 1, id != 0,
                certificate_cone ? &certificate_cone->model : nullptr,
                certificate_cone ? &certificate_cone->encoded_positions : nullptr,
                id == 2);
            obligation = kObligations[id];
            build_obligation(query, problem, invariant, id, invariant_signal);
            const auto lane_failures = id == 1 && !speculative
                ? add_source_consecution_goals(query, problem, invariant_signal)
                : id == 2 && invariant_signal.empty() ? add_parity_safety_goals(query, problem) : Clause{};
            const auto prefix = staging.path() / kObligations[id];
            auto cnf_path = prefix;
            cnf_path += ".cnf";
            auto artifact_path = prefix;
            artifact_path += ".q3adrat";
            std::ofstream cnf_out(cnf_path, std::ios::binary);
            query.solver.write_dimacs(cnf_out);
            require_output(cnf_out);
            WriteLockedInput cnf(cnf_path);
            const auto identity = metadata(id, digest, sha256_stream(cnf.stream()));
            cnf.rewind();

            std::fstream body(body_path, std::ios::in | std::ios::out | std::ios::binary | std::ios::trunc);
            if (!body) throw std::runtime_error("cannot stage PDR proof records");
            auto limits = proof_limits(certificate_cone ? certificate_cone->model : problem.model);
            if (!invariant_signal.empty() && !speculative) {
                // Guided checking makes only three proof queries. Give each
                // more room while retaining memory, time and artifact caps.
                limits.decisions = 1000000;
                limits.propagations = 50000000;
                limits.proof_records = 500000;
            }
            limits.record_drat_proof = true;
            std::uint64_t records = 0;
            Literal active_failure = 0;
            limits.proof_sink = [&](const auto& clause) {
                // Lift each RUP record from F & failure to F. The empty
                // clause of a lane becomes the unit !failure in the proof.
                if (active_failure && std::find(clause.begin(), clause.end(), active_failure) != clause.end())
                    return;
                if (limits.proof_records && records == limits.proof_records) throw SearchLimit{"proof_records"};
                memory.check(clause.size() * sizeof(Literal));
                for (const auto lit : clause) body << lit << ' ';
                if (active_failure &&
                    std::find(clause.begin(), clause.end(), -active_failure) == clause.end()) {
                    body << -active_failure << ' ';
                }
                ++records;
                body << "0\n";
                const auto bytes = body.tellp();
                if (!body || bytes == std::streampos(-1)) throw std::runtime_error("cannot record PDR proof");
                if (bytes > std::streampos(kMaxProofBodyBytes)) throw SearchLimit{"proof_bytes"};
            };
            for (const auto failure : lane_failures) {
                active_failure = failure;
                const auto lane = query.solver.solve_with_temporary_clause({failure}, limits);
                if (lane.status == sat::Status::Unknown)
                    throw SearchLimit{lane.limit_reason ? lane.limit_reason : "sat_unknown"};
                if ((speculative || !invariant_signal.empty()) && lane.status == sat::Status::Satisfiable) {
                    if (limit) *limit = {"invariant_obligation_satisfiable", obligation};
                    return std::nullopt;
                }
                if (lane.status != sat::Status::Unsatisfiable || lane.proof_record_count == 0)
                    throw std::runtime_error("PDR invariant failed a decomposed proof obligation");
                query.solver.add_clause({-failure});
            }
            active_failure = 0;
            const auto proof = query.solver.solve(limits);
            if (proof.status == sat::Status::Unknown) {
                throw SearchLimit{proof.limit_reason ? proof.limit_reason : "sat_unknown"};
            }
            if ((speculative || !invariant_signal.empty()) && proof.status == sat::Status::Satisfiable) {
                if (limit) *limit = {"invariant_obligation_satisfiable", obligation};
                return std::nullopt;
            }
            if (proof.status != sat::Status::Unsatisfiable || proof.proof_record_count == 0) {
                throw std::runtime_error("PDR invariant failed the regenerated proof obligation");
            }
            body.seekg(0);
            if (!body) throw std::runtime_error("cannot rewind staged PDR proof");
            std::ofstream artifact_out(artifact_path, std::ios::binary);
            check_result(checker::write_drat_artifact(body, records, identity, artifact_out));
            require_output(artifact_out);
            body.clear();
            body.close();
            if (!body) throw std::runtime_error("cannot close staged PDR proof");
            std::filesystem::remove(body_path);
            // The checker reads the staged CNF. Release the solver's in-memory copy first.
            query.encoder.release_frame_storage();
            query.solver.release_clause_storage();
            certificate.obligations.push_back(check_certificate_obligation(cnf, artifact_path, identity, memory));
        }
        std::ofstream invariant_out(staging.path() / "invariant.txt", std::ios::binary);
        invariant_out << invariant_header(problem, digest, invariant_signal, use_property_cone);
        for (const auto& clause : invariant) {
            for (const auto lit : clause) invariant_out << lit << ' ';
            invariant_out << "0\n";
        }
        require_output(invariant_out);
        if (invariant_signal.empty() && lowering::is_event_mask_profile(problem.model.semantic_profile)) {
            write_invariant_seed(problem, invariant, staging.path());
        }
        if (!run_configuration.empty()) {
            std::ostringstream record;
            record << "{\"schema_version\":1,\"model_sha256\":\"" << digest << "\",\"obligations\":[";
            const char* separator = "";
            for (const auto& obligation : certificate.obligations) {
                record << separator << "{\"kind\":\"" << obligation.kind
                       << "\",\"query_sha256\":\"" << obligation.query_sha256
                       << "\",\"proof_sha256\":\"" << obligation.proof_sha256 << "\"}";
                separator = ",";
            }
            record << "],\"run_configuration\":" << run_configuration << "}\n";
            const auto contents = record.str();
            std::ofstream out(staging.path() / kCertificateRunConfigurationFile, std::ios::binary);
            out << contents;
            require_output(out);
            certificate.run_configuration_sha256 = sha256_hex(contents);
        }
        memory.check();
        staging.publish();
        return certificate;
    } catch (const SearchLimit& failure) {
        if (limit) *limit = {failure.reason, obligation, failure.detail};
        return std::nullopt;
    }
}

std::optional<std::string> certify_group(const lowering::TIRModule& model,
    const std::vector<CertificateGroupEntry>& entries, const std::filesystem::path& directory,
    const MemoryBudget& memory) {
    if (entries.empty()) throw std::invalid_argument("PDR certificate group is empty");
    std::vector<std::string> folders;
    folders.reserve(entries.size());
    for (const auto& entry : entries) {
        const auto& folder = entry.folder;
        if (folder.empty() || !std::all_of(folder.begin(), folder.end(), [](char ch) {
                return (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-';
            }) || std::find(folders.begin(), folders.end(), folder) != folders.end()) {
            throw std::invalid_argument("invalid or repeated PDR certificate group folder");
        }
        folders.push_back(folder);
    }
    CertificateStaging group(directory, std::move(folders));
    for (const auto& entry : entries) {
        memory.check();
        if (!certify(model, entry.property, entry.invariant, group.path() / entry.folder, memory)) {
            return entry.property;
        }
    }
    memory.check();
    group.publish();
    return std::nullopt;
}

std::optional<CheckedCertificate> verify(const lowering::TIRModule& model, const std::string& property,
            const std::filesystem::path& directory, const MemoryBudget& memory, std::string_view invariant_signal) {
    const Problem current(model, property, memory);
    validate_invariant_signal(current, invariant_signal);
    const auto root = bundle::detail::absolute_windows_file_path(directory);
    WriteLockedInput invariant_input(root / "invariant.txt");
    auto digest = model_hash(current);
    std::string invariant_version;
    std::getline(invariant_input.stream(), invariant_version);
    std::array<char, 65> digest_line{};
    std::string_view recorded_digest;
    if (invariant_version == "Q3A_PDR_INVARIANT 1" && invariant_signal.empty() &&
        invariant_input.stream().read(digest_line.data(), digest_line.size()) && digest_line.back() == '\n') {
        recorded_digest = {digest_line.data(), digest_line.size() - 1};
    }
    invariant_input.rewind();
    const bool use_property_cone =
        invariant_version == "Q3A_PDR_INVARIANT " + std::to_string(kPropertyConeInvariantSchema) &&
        invariant_signal.empty();
    std::unique_ptr<Problem> legacy;
    if (!use_property_cone && !current.prepared.startup_state.empty() && invariant_signal.empty()) {
        const auto expected = invariant_header(current, digest);
        std::string actual(expected.size(), '\0');
        if (invariant_input.stream().read(actual.data(), actual.size()) && actual != expected) {
            // Previously emitted certificates used the unsupplemented model.
            // The full model identity and every obligation are still checked.
            legacy = std::make_unique<Problem>(model, property, memory, false);
            digest = model_hash(*legacy);
        }
        invariant_input.rewind();
    }
    const auto& problem = legacy ? *legacy : current;
    if (!recorded_digest.empty() && recorded_digest != digest) {
        // Version 1 proofs can bind the narrower T-IR schema. The query hashes still
        // have to match every obligation regenerated from the current source model.
        const auto historical = legacy_model_hash(problem.model);
        if (historical && *historical == recorded_digest) digest = *historical;
    }
    std::optional<SearchCone> certificate_cone;
    if (use_property_cone) {
        certificate_cone.emplace(build_search_cone(problem));
        validate_property_cone(problem.model, problem.property, *certificate_cone);
    }
    CheckedCertificate certificate{digest, {}, {}};
    certificate.obligations.reserve(kObligations.size());
    const auto invariant = read_invariant(problem, digest, invariant_input.stream(),
        invariant_signal, use_property_cone);
    try {
        for (std::size_t id = 0; id < kObligations.size(); ++id) {
            Query query(problem, id == 0, id == 1, id != 0,
                certificate_cone ? &certificate_cone->model : nullptr,
                certificate_cone ? &certificate_cone->encoded_positions : nullptr,
                id == 2);
            build_obligation(query, problem, invariant, id, invariant_signal);
            const auto query_digest = [&] {
                return sha256_generated([&](std::ostream& out) { query.solver.write_dimacs(out); });
            };
            auto expected = query_digest();
            auto cnf_path = root / kObligations[id];
            auto proof_path = cnf_path;
            cnf_path += ".cnf";
            proof_path += ".q3adrat";
            WriteLockedInput cnf(cnf_path);
            const auto supplied = sha256_stream(cnf.stream());
            if (supplied != expected) {
                const auto split = id == 1 ? add_source_consecution_goals(query, problem, invariant_signal)
                    : id == 2 && invariant_signal.empty() ? add_parity_safety_goals(query, problem) : Clause{};
                if (!split.empty()) expected = query_digest();
            }
            if (supplied != expected)
                throw std::runtime_error("saved PDR query differs from the regenerated obligation");
            cnf.rewind();
            query.encoder.release_frame_storage();
            query.solver.release_clause_storage();
            certificate.obligations.push_back(check_certificate_obligation(cnf, proof_path,
                metadata(id, digest, expected), memory));
        }
        return certificate;
    } catch (const SearchLimit&) {
        return std::nullopt;
    }
}

namespace {

void validate_event_induction(const lowering::TIRModule& model, const std::string& property, std::size_t k) {
    if (!lowering::is_event_mask_profile(model.semantic_profile) || k == 0 || k > kMaximumDepth) {
        throw std::invalid_argument("event induction requires an event-mask model and k in 1..128");
    }
    const auto target = std::find_if(model.properties.begin(), model.properties.end(),
        [&](const auto& check) { return check.name == property && check.kind == "assert"; });
    if (target == model.properties.end()) throw std::invalid_argument("event induction requires an assertion");
    const auto frame_local = [](const auto& check) {
        return !check.consequent && (check.implication.empty() || check.implication == "sequence") &&
            lowering::bounded_scalar_sequence_horizon(check.antecedent) == 0;
    };
    if (!frame_local(*target) || std::any_of(model.properties.begin(), model.properties.end(),
            [&](const auto& check) { return check.kind == "assume" && !frame_local(check); })) {
        throw std::invalid_argument("event induction requires frame-local assertions and assumptions after monitor lowering");
    }
}

std::optional<lowering::TIRModule> strengthen_event_assertion(const lowering::TIRModule& model,
    const std::string& property, const MemoryBudget& memory) {
    const auto target = std::find_if(model.properties.begin(), model.properties.end(),
        [&](const auto& check) { return check.name == property; });
    const auto& sequence = target->antecedent;
    if (sequence.terms.size() != 1 || sequence.automaton.transitions.size() != 1) return std::nullopt;
    const auto is_or = [](const TypedExpression& term) {
        return term.kind == "binary" && term.value == "||" && term.operands.size() == 2;
    };
    const auto* predicate = &sequence.automaton.transitions.front().predicate;
    if (is_or(*predicate) && predicate->operands[0].kind == "signal" &&
        predicate->operands[0].value == "__q3a_disable_" + property) {
        predicate = &predicate->operands[1];
    }
    if (!is_or(*predicate)) return std::nullopt;
    const auto& event = predicate->operands[0];
    if (event.kind != "unary" || event.value != "!" || event.operands.size() != 1 ||
        event.operands.front().kind != "signal" || event.operands.front().value.rfind("__q3a_event_", 0) != 0) {
        return std::nullopt;
    }
    // A scalar event assertion can hold on idle steps even in a bad state.
    // Proving its ungated OR operand at every step establishes the original
    // assertion as well. Both obligations use the stronger predicate.
    const auto& stronger = predicate->operands[1];
    memory.check();
    auto result = model;
    auto& goal = result.properties[static_cast<std::size_t>(target - model.properties.begin())].antecedent;
    goal.terms.front().predicate = stronger;
    goal.automaton.transitions.front().predicate = stronger;
    return result;
}

enum class InductionQuery { Feasible, Base, Step };

struct EventInductionFormula {
    std::unique_ptr<sat::Solver> solver;
    std::vector<Literal> candidates;
};

EventInductionFormula event_induction_query(const lowering::TIRModule& model,
    const std::string& property, std::size_t k, const MemoryBudget& memory, InductionQuery kind) {
    auto solver = std::make_unique<sat::Solver>([&memory](std::uint64_t bytes) { memory.check(bytes); });
    std::vector<std::string> assumptions;
    std::optional<lowering::TIRModule> prefix_model;
    if (kind == InductionQuery::Base) {
        for (const auto& check : model.properties) {
            if (check.kind == "assume") assumptions.push_back(check.name);
        }
        if (!assumptions.empty()) {
            memory.check();
            prefix_model = model;
            for (auto& check : prefix_model->properties) {
                if (check.kind == "assume") check.kind = "assert";
            }
        }
    }
    sat::TransitionCnfEncoder encoder(*solver, prefix_model ? *prefix_model : model);
    const bool step = kind == InductionQuery::Step;
    encoder.encode(kind == InductionQuery::Feasible ? 0 : k, !step);
    if (kind != InductionQuery::Base) encoder.constrain_assumptions();
    if (kind == InductionQuery::Feasible) return {std::move(solver), {}};

    const auto violations = [&](const std::string& name) {
        auto query = encoder.add_assertion_violation(name);
        if (query.violation_literals.size() != k + 1 || query.violation_frames.size() != k + 1) {
            throw std::logic_error("event induction requires one violation literal per global frame");
        }
        for (std::size_t frame = 0; frame <= k; ++frame) {
            if (query.violation_frames[frame] != frame) throw std::logic_error("event induction violation frame mismatch");
        }
        return std::move(query.violation_literals);
    };
    auto candidates = violations(property);
    if (step) {
        for (std::size_t frame = 0; frame < k; ++frame) solver->add_clause({-candidates[frame]});
        solver->add_clause({candidates.back()});
        return {std::move(solver), {}};
    }

    if (!assumptions.empty()) {
        // Check each reachable prefix using only its sampled assumptions. A
        // legal failure must survive even when later assumptions forbid an extension.
        std::vector<std::vector<Literal>> assumption_violations;
        for (const auto& name : assumptions) assumption_violations.push_back(violations(name));
        Literal previous = 0;
        for (std::size_t frame = 0; frame <= k; ++frame) {
            const auto prefix = static_cast<Literal>(solver->new_variable());
            if (previous) solver->add_clause({-prefix, previous});
            for (const auto& violation : assumption_violations) solver->add_clause({-prefix, -violation[frame]});
            const auto candidate = static_cast<Literal>(solver->new_variable());
            solver->add_clause({-candidate, prefix});
            solver->add_clause({-candidate, candidates[frame]});
            candidates[frame] = candidate;
            previous = prefix;
        }
    }
    solver->add_clause(candidates);
    return {std::move(solver), std::move(candidates)};
}

sat::Status event_induction_feasible(const lowering::TIRModule& model, const std::string& property,
    std::size_t k, const MemoryBudget& memory) {
    const auto outcome = event_induction_query(model, property, k, memory, InductionQuery::Feasible).solver->solve(proof_limits(model));
    if (outcome.status == sat::Status::Unknown) {
        throw SearchLimit{outcome.limit_reason ? outcome.limit_reason : "sat_unknown"};
    }
    return outcome.status;
}

checker::ArtifactMetadata event_induction_metadata(const char* obligation, const std::string& model,
    const std::string& query) {
    return {std::string("event-induction-") + obligation, checker::kCheckerId, model, query};
}

std::optional<CertificateObligation> certify_event_induction_query(const EventInductionFormula& formula,
    const lowering::TIRModule& model, const MemoryBudget& memory, const std::filesystem::path& staging,
    const char* obligation, const std::string& digest, std::optional<std::size_t>& counterexample_frame) {
    auto& solver = *formula.solver;
    const auto cnf_path = staging / (std::string(obligation) + ".cnf");
    std::ofstream output(cnf_path, std::ios::binary);
    solver.write_dimacs(output);
    require_output(output);
    WriteLockedInput cnf(cnf_path);
    const auto identity = event_induction_metadata(obligation, digest, sha256_stream(cnf.stream()));
    cnf.rewind();

    const auto body_path = staging / "proof-body.tmp";
    std::fstream body(body_path, std::ios::in | std::ios::out | std::ios::binary | std::ios::trunc);
    if (!body) throw std::runtime_error("cannot stage event induction proof records");
    auto limits = proof_limits(model);
    limits.record_drat_proof = true;
    limits.proof_sink = [&](const auto& clause) {
        memory.check(clause.size() * sizeof(Literal));
        for (const auto lit : clause) body << lit << ' ';
        body << "0\n";
        const auto bytes = body.tellp();
        if (!body || bytes == std::streampos(-1)) throw std::runtime_error("cannot record event induction proof");
        if (bytes > std::streampos(kMaxProofBodyBytes)) throw SearchLimit{"proof_bytes"};
    };
    const auto proof = solver.solve(limits);
    if (proof.status == sat::Status::Unknown) throw SearchLimit{proof.limit_reason ? proof.limit_reason : "sat_unknown"};
    if (proof.status == sat::Status::Satisfiable) {
        for (std::size_t frame = 0; frame < formula.candidates.size(); ++frame) {
            const auto literal = formula.candidates[frame];
            const auto value = proof.assignment.at(bit_index(literal));
            if ((literal < 0 && value == 0) || (literal > 0 && value == 1)) {
                counterexample_frame = frame;
                break;
            }
        }
        if (!formula.candidates.empty() && !counterexample_frame)
            throw std::logic_error("event induction base SAT result lacks a violating prefix");
        return std::nullopt;
    }
    if (proof.proof_record_count == 0) throw std::runtime_error("event induction proof has no DRAT records");
    body.seekg(0);
    if (!body) throw std::runtime_error("cannot rewind event induction proof");
    const auto artifact_path = staging / (std::string(obligation) + ".q3adrat");
    std::ofstream artifact(artifact_path, std::ios::binary);
    check_result(checker::write_drat_artifact(body, proof.proof_record_count, identity, artifact));
    require_output(artifact);
    body.clear();
    body.close();
    if (!body) throw std::runtime_error("cannot close staged induction proof");
    std::filesystem::remove(body_path);
    return check_certificate_obligation(cnf, artifact_path, identity, memory);
}

constexpr std::string_view kEventInductionHeader = "Q3A_EVENT_INDUCTION 1\n";

std::string event_induction_header(std::size_t k, bool synthesized, const std::string& digest,
    const std::string& property) {
    const auto depth = std::to_string(k);
    return std::string(kEventInductionHeader) + std::string(3 - depth.size(), '0') + depth +
        (synthesized ? "S\n" : "E\n") + digest + '\n' + property + '\n';
}

} // namespace

EventInductionResult prove_event_induction(const lowering::TIRModule& model, const std::string& property,
    std::size_t k, const std::filesystem::path& directory, const MemoryBudget& memory) {
    using Outcome = EventInductionStatus;
    validate_event_induction(model, property, k);
    const char* obligation = "feasibility";
    try {
        if (event_induction_feasible(model, property, k, memory) == sat::Status::Unsatisfiable)
            return {Outcome::Inconsistent, std::nullopt, {"infeasible_environment", obligation}};

        const auto digest = sha256_generated([&](std::ostream& out) { lowering::write_tir(out, model, model.cnf_encoding); });
        CertificateStaging staging(directory);
        const auto certify = [&](const lowering::TIRModule& attempt, bool strengthened) -> EventInductionResult {
            CheckedCertificate certificate{digest, {}, {}};
            for (std::size_t id = 0; id < kInductionObligations.size(); ++id) {
                obligation = kInductionObligations[id];
                auto query = event_induction_query(attempt, property, k, memory,
                    id == 0 ? InductionQuery::Base : InductionQuery::Step);
                std::optional<std::size_t> counterexample_frame;
                auto checked = certify_event_induction_query(query, attempt, memory, staging.path(), obligation, digest,
                    counterexample_frame);
                if (!checked) {
                    if (id == 0 && !strengthened)
                        return {Outcome::BaseCounterexample, std::nullopt, {}, counterexample_frame};
                    return {Outcome::NotInductive, std::nullopt, {"induction_obligation_satisfiable", obligation}};
                }
                certificate.obligations.push_back(std::move(*checked));
            }
            std::ofstream marker(staging.path() / kEventInductionCertificateFile, std::ios::binary);
            marker << event_induction_header(k, strengthened, digest, property);
            require_output(marker);
            memory.check();
            staging.publish();
            return {Outcome::Proven, std::move(certificate), {}};
        };

        auto result = certify(model, false);
        if (result.status == Outcome::NotInductive) {
            if (const auto stronger = strengthen_event_assertion(model, property, memory)) return certify(*stronger, true);
        }
        return result;
    } catch (const SearchLimit& limited) {
        return {Outcome::ResourceLimited, std::nullopt, {limited.reason, obligation, limited.detail}};
    }
}

std::optional<CheckedCertificate> verify_event_induction(const lowering::TIRModule& model,
    const std::string& property, const std::filesystem::path& directory, const MemoryBudget& memory) {
    const auto root = bundle::detail::absolute_windows_file_path(directory);
    WriteLockedInput marker(root / kEventInductionCertificateFile);
    auto& input = marker.stream();
    std::array<char, kEventInductionHeader.size() + 5> prefix{};
    if (!input.read(prefix.data(), prefix.size()) ||
        std::string_view(prefix.data(), kEventInductionHeader.size()) != kEventInductionHeader) {
        throw std::runtime_error("invalid event induction certificate header");
    }
    std::size_t k = 0;
    const auto begin = prefix.data() + kEventInductionHeader.size();
    const auto parsed = std::from_chars(begin, begin + 3, k);
    if (parsed.ec != std::errc() || parsed.ptr != begin + 3 || (begin[3] != 'E' && begin[3] != 'S')) {
        throw std::runtime_error("invalid event induction certificate depth or mode");
    }
    validate_event_induction(model, property, k);
    const bool strengthened = begin[3] == 'S';
    const auto digest = sha256_generated([&](std::ostream& out) { lowering::write_tir(out, model, model.cnf_encoding); });
    const auto header = event_induction_header(k, strengthened, digest, property);
    marker.rewind();
    std::string actual(header.size(), '\0');
    if (!input.read(actual.data(), actual.size()) || actual != header || input.peek() != std::char_traits<char>::eof()) {
        throw std::runtime_error("event induction certificate does not match the model or property");
    }
    try {
        if (event_induction_feasible(model, property, k, memory) != sat::Status::Satisfiable)
            throw std::runtime_error("event induction certificate has an infeasible base environment");
        auto stronger = strengthened ? strengthen_event_assertion(model, property, memory) : std::nullopt;
        if (strengthened && !stronger) throw std::runtime_error("event induction strengthening is unavailable");
        const auto& checked_model = stronger ? *stronger : model;
        CheckedCertificate certificate{digest, {}, {}};
        for (std::size_t id = 0; id < kInductionObligations.size(); ++id) {
            const auto* obligation = kInductionObligations[id];
            auto query = event_induction_query(checked_model, property, k, memory,
                id == 0 ? InductionQuery::Base : InductionQuery::Step);
            const auto expected = sha256_generated([&](std::ostream& out) { query.solver->write_dimacs(out); });
            const auto base = std::string(obligation);
            WriteLockedInput cnf(root / (base + ".cnf"));
            if (sha256_stream(cnf.stream()) != expected) {
                throw std::runtime_error("saved event induction query differs from the regenerated obligation");
            }
            cnf.rewind();
            certificate.obligations.push_back(check_certificate_obligation(cnf, root / (base + ".q3adrat"),
                event_induction_metadata(obligation, digest, expected), memory));
        }
        return certificate;
    } catch (const SearchLimit&) {
        return std::nullopt;
    }
}

} // namespace q3a::pdr
