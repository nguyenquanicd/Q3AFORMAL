struct CoverageCube {
    std::uint64_t mask;
    std::uint64_t bits;
};

using CoverageValueSet = std::vector<CoverageCube>;
// Each path is the Cartesian product of its per-sample sets.
using CoveragePath = std::vector<CoverageValueSet>;

static constexpr std::size_t max_coverage_path_samples = 64;
static constexpr std::size_t max_coverage_paths = 4096;
static constexpr std::size_t max_coverage_cubes = 4096;

static std::uint64_t coverage_mask(std::uint64_t width) {
    return (std::uint64_t{1} << width) - 1;
}

static bool coverage_contains(const CoverageCube& outer, const CoverageCube& inner) {
    return (outer.mask & inner.mask) == outer.mask && (inner.bits & outer.mask) == outer.bits;
}

static bool coverage_disjoint(const CoverageCube& left, const CoverageCube& right) {
    return ((left.bits ^ right.bits) & left.mask & right.mask) != 0;
}

static bool coverage_values_overlap(const CoverageValueSet& a, const CoverageValueSet& b) {
    return std::any_of(a.begin(), a.end(), [&](const auto& left) {
        return std::any_of(b.begin(), b.end(), [&](const auto& right) {
            return !coverage_disjoint(left, right);
        });
    });
}

static bool coverage_paths_overlap(const std::vector<CoveragePath>& a, const std::vector<CoveragePath>& b) {
    return std::any_of(a.begin(), a.end(), [&](const auto& left) {
        return std::any_of(b.begin(), b.end(), [&](const auto& right) {
            return left.size() == right.size() &&
                std::equal(left.begin(), left.end(), right.begin(), coverage_values_overlap);
        });
    });
}

static void add_coverage_cube(CoverageValueSet& set, const CoverageCube& cube,
                              const frontend::SourceLocation& location) {
    if (std::any_of(set.begin(), set.end(), [&](const auto& member) { return coverage_contains(member, cube); }))
        return;
    set.erase(std::remove_if(set.begin(), set.end(),
        [&](const auto& member) { return coverage_contains(cube, member); }), set.end());
    if (set.size() == max_coverage_cubes)
        throw LoweringError(location, "coverage value set exceeds 4096 symbolic masks",
                            frontend::InputDiagnosticKind::Unsupported);
    set.push_back(cube);
}

static CoverageValueSet subtract_coverage_sets(CoverageValueSet values, const CoverageValueSet& exclusions,
                                               const frontend::SourceLocation& location) {
    for (const auto& excluded : exclusions) {
        CoverageValueSet remaining;
        for (auto part : values) {
            if (coverage_disjoint(part, excluded)) {
                add_coverage_cube(remaining, part, location);
                continue;
            }
            // Split only on additional bits fixed by the exclusion. Each piece
            // differs for the first time at one such bit.
            auto unmatched = excluded.mask & ~part.mask;
            while (unmatched != 0) {
                const auto bit = unmatched & (0 - unmatched);
                unmatched ^= bit;
                const auto expected = excluded.bits & bit;
                part.mask |= bit;
                add_coverage_cube(remaining, {part.mask, part.bits | (expected ^ bit)}, location);
                part.bits |= expected;
            }
        }
        values = std::move(remaining);
        if (values.empty()) break;
    }
    return values;
}

static CoverageValueSet intersect_coverage_sets(const CoverageValueSet& a, const CoverageValueSet& b,
                                                const frontend::SourceLocation& location) {
    CoverageValueSet result;
    for (const auto& left : a) {
        for (const auto& right : b) {
            if (!coverage_disjoint(left, right))
                add_coverage_cube(result, {left.mask | right.mask, left.bits | right.bits}, location);
        }
    }
    return result;
}

static void append_coverage_range(CoverageValueSet& set, std::int64_t low, std::int64_t high,
                                  std::uint64_t width, const frontend::SourceLocation& location) {
    const auto full = coverage_mask(width);
    const auto append_unsigned = [&](std::uint64_t first, std::uint64_t last) {
        for (;;) {
            // Decompose a numeric range into aligned prefix masks in O(width).
            auto block = first == 0 ? full + 1 : first & (0 - first);
            while (block - 1 > last - first) block >>= 1;
            add_coverage_cube(set, {full & ~(block - 1), first}, location);
            if (block - 1 == last - first) break;
            first += block;
        }
    };
    const auto first = static_cast<std::uint64_t>(low) & full;
    const auto last = static_cast<std::uint64_t>(high) & full;
    if (low < 0 && high >= 0) {
        append_unsigned(first, full);
        append_unsigned(0, last);
    } else {
        append_unsigned(first, last);
    }
}

static std::optional<CoverageValueSet> coverage_wildcard(const frontend::Token& token, std::uint64_t width) {
    if (token.kind != frontend::TokenKind::Number) return std::nullopt;
    const auto quote = token.text.find('\'');
    if (quote == std::string::npos || token.text.find_first_of("xXzZ?", quote + 1) == std::string::npos)
        return std::nullopt;
    if (is_fill_literal(token.text)) return CoverageValueSet{{0, 0}};
    const auto reject = [&] {
        throw LoweringError(token.location, "wildcard requires a valid binary, octal, hexadecimal, or X/Z fill literal",
                            frontend::InputDiagnosticKind::Unsupported);
    };
    if (quote == 0) reject();
    const auto declared = literal_width(token);
    const auto full = coverage_mask(width);
    if (declared == 0 || declared > 63)
        throw LoweringError(token.location, "wildcard literal width must be in 1..63",
                            frontend::InputDiagnosticKind::Unsupported);
    std::size_t radix_index = quote + 1;
    const bool sign_extend = token.text[radix_index] == 's' || token.text[radix_index] == 'S';
    radix_index += sign_extend;
    const auto radix = static_cast<char>(std::tolower(static_cast<unsigned char>(token.text.at(radix_index))));
    const unsigned digit_width = radix == 'b' ? 1 : radix == 'o' ? 3 : radix == 'h' ? 4 : 0;
    std::string digits = token.text.substr(radix_index + 1);
    digits.erase(std::remove(digits.begin(), digits.end(), '_'), digits.end());
    if (digits.empty()) reject();
    const auto unknown = [](char digit) {
        return digit == 'x' || digit == 'X' || digit == 'z' || digit == 'Z' || digit == '?';
    };
    CoverageCube result{0, 0};
    if (radix != 'd' || digits.size() != 1 || !unknown(digits.front())) {
        if (digit_width == 0) reject();
        const auto literal_mask = coverage_mask(declared);
        std::size_t offset = 0;
        for (auto digit = digits.rbegin(); digit != digits.rend(); ++digit, offset += digit_width) {
            if (unknown(*digit)) continue;
            const auto code = std::tolower(static_cast<unsigned char>(*digit));
            const int raw = code >= '0' && code <= '9' ? code - '0' : code >= 'a' && code <= 'f' ? code - 'a' + 10 : -1;
            if (raw < 0 || static_cast<unsigned>(raw) > coverage_mask(digit_width)) reject();
            if (offset >= declared) continue;
            result.mask |= (coverage_mask(digit_width) << offset) & literal_mask;
            result.bits |= (static_cast<std::uint64_t>(raw) << offset) & literal_mask;
        }
        if (offset < declared && !unknown(digits.front()))
            result.mask |= literal_mask & ~coverage_mask(offset);
    }
    if (declared >= width) return CoverageValueSet{{result.mask & full, result.bits & full}};
    const auto upper = full & ~coverage_mask(declared);
    const auto sign = std::uint64_t{1} << (declared - 1);
    if (!sign_extend) return CoverageValueSet{{result.mask | upper, result.bits}};
    if (result.mask & sign)
        return CoverageValueSet{{result.mask | upper, result.bits | ((result.bits & sign) ? upper : 0)}};
    // A wildcard sign bit, when extended, must agree with every extension bit.
    return CoverageValueSet{{result.mask | sign | upper, result.bits},
                            {result.mask | sign | upper, result.bits | sign | upper}};
}

static std::int64_t coverage_wildcard_bound(const CoverageValueSet& values, std::uint64_t width,
                                          bool signed_sample, bool lower) {
    const auto full = coverage_mask(width);
    const auto sign = std::uint64_t{1} << (width - 1);
    auto bound = lower ? std::numeric_limits<std::int64_t>::max() : std::numeric_limits<std::int64_t>::min();
    for (const auto& cube : values) {
        const auto free = full & ~cube.mask;
        auto bits = cube.bits | (lower ? 0 : free);
        if (signed_sample && (free & sign)) bits ^= sign;
        const auto integer = signed_sample && (bits & sign) ?
            -1 - static_cast<std::int64_t>(full ^ bits) : static_cast<std::int64_t>(bits);
        bound = lower ? std::min(bound, integer) : std::max(bound, integer);
    }
    return bound;
}

static void subtract_transition_at(const CoveragePath& pattern, CoveragePath path, std::size_t start,
                                   std::vector<CoveragePath>& remaining,
                                   const frontend::SourceLocation& location) {
    std::vector<CoverageValueSet> overlaps;
    overlaps.reserve(pattern.size());
    for (std::size_t step = 0; step < pattern.size(); ++step) {
        auto overlap = intersect_coverage_sets(path[start + step], pattern[step], location);
        if (overlap.empty()) {
            remaining.push_back(std::move(path));
            return;
        }
        overlaps.push_back(std::move(overlap));
    }
    // Keep the first differing position in each branch. The excluded
    // matching prefix then constrains the next branch without counting it twice.
    for (std::size_t step = 0; step < pattern.size(); ++step) {
        auto& candidate = path[start + step];
        auto difference = subtract_coverage_sets(candidate, overlaps[step], location);
        if (!difference.empty()) {
            auto branch = path;
            branch[start + step] = std::move(difference);
            remaining.push_back(std::move(branch));
        }
        candidate = std::move(overlaps[step]);
    }
}

static std::vector<CoveragePath> subtract_coverage_transitions(
    std::vector<CoveragePath> paths, const std::vector<CoveragePath>& exclusions,
    const frontend::SourceLocation& location) {
    for (const auto& exclusion : exclusions) {
        std::size_t length = 0;
        for (const auto& path : paths) length = std::max(length, path.size());
        for (std::size_t start = 0; start + exclusion.size() <= length; ++start) {
            std::vector<CoveragePath> remaining;
            for (auto& path : paths) {
                if (start + exclusion.size() <= path.size()) {
                    subtract_transition_at(exclusion, std::move(path), start, remaining, location);
                } else {
                    remaining.push_back(std::move(path));
                }
                if (remaining.size() > max_coverage_paths)
                    throw LoweringError(location, "transition exclusion exceeds 4096 symbolic paths",
                                        frontend::InputDiagnosticKind::Unsupported);
            }
            paths = std::move(remaining);
        }
        if (paths.empty()) break;
    }
    return paths;
}

static TypedExpression coverage_membership(const TypedExpression& sample, const CoverageValueSet& values,
                                          const frontend::SourceLocation& location) {
    const auto literal = [&](std::uint64_t bits) {
        return TypedExpression{"constant", elaboration::packed_literal_text(PackedValue(sample.width, bits)),
                               sample.width, false, location, {}};
    };
    const auto full = coverage_mask(sample.width);
    std::vector<TypedExpression> alternatives;
    for (const auto& cube : values) {
        if (cube.mask == 0)
            return {"literal", "1'b1", 1, false, location, {}};
        if (cube.mask == full) {
            alternatives.push_back({"binary", "==", 1, false, location, {sample, literal(cube.bits)}});
        } else {
            alternatives.push_back({"casez_match", "masked-equality", 1, false, location,
                {sample, literal(cube.bits), literal(cube.mask)}});
        }
    }
    return join_sva_predicates(std::move(alternatives), "||", location);
}

using TransitionExclusions = std::map<std::size_t, TypedExpression>;

static TypedExpression transition_membership(HistoryStateLowerer& history, const TypedExpression& sample,
    const TypedExpression& enable, const std::vector<CoveragePath>& alternatives,
    const frontend::SourceLocation& location, const TransitionExclusions* exclusions = nullptr) {
    // All transition bins sampling an identical expression on this gate share
    // one initialized history chain. The longest path needs one validity check.
    std::vector<TypedExpression> matches;
    std::map<std::size_t, std::optional<TypedExpression>> blockers_by_length;
    for (const auto& path : alternatives) {
        std::vector<TypedExpression> terms;
        if (exclusions && !exclusions->empty()) {
            auto [blocker, inserted] = blockers_by_length.try_emplace(path.size());
            if (inserted) {
                std::vector<TypedExpression> blocked;
                for (const auto& [length, veto] : *exclusions) {
                    if (length > path.size()) break;
                    for (std::size_t delay = 0; delay <= path.size() - length; ++delay) {
                        // Check the guard at the excluded transition's own
                        // endpoint, including endpoints hidden in a prefix.
                        std::vector<TypedExpression> readiness;
                        blocked.push_back(delay == 0 ? veto : history.coverpoint_history(veto, enable, delay, readiness));
                    }
                }
                if (!blocked.empty())
                    blocker->second = TypedExpression{"unary", "!", 1, false, location,
                        {join_sva_predicates(std::move(blocked), "||", location)}};
            }
            if (blocker->second) terms.push_back(*blocker->second);
        }
        for (std::size_t step = 0; step < path.size(); ++step) {
            const auto delay = path.size() - step - 1;
            std::vector<TypedExpression> readiness;
            auto value = delay == 0 ? sample : history.coverpoint_history(sample, enable, delay, readiness);
            if (step == 0 && !readiness.empty()) terms.push_back(std::move(readiness.front()));
            terms.push_back(coverage_membership(value, path[step], location));
        }
        matches.push_back(join_sva_predicates(std::move(terms), "&&", location));
    }
    return join_sva_predicates(std::move(matches), "||", location);
}

static void append_transition_activity(std::vector<TypedExpression>& active, HistoryStateLowerer& history,
    const TypedExpression& sample, const TypedExpression& enable, const std::vector<CoveragePath>& alternatives,
    const std::optional<TypedExpression>& completion_gate, const frontend::SourceLocation& location) {
    for (const auto& path : alternatives) {
        auto prefix = coverage_membership(sample, path.front(), location);
        // A newly started match does not suppress the fallback. Only a match
        // that was already active and survives this sample, or finishes here, does.
        for (std::size_t stage = 1; stage < path.size(); ++stage) {
            std::vector<TypedExpression> terms;
            auto previous = history.coverpoint_history(prefix, enable, 1, terms);
            terms.push_back(std::move(previous));
            terms.push_back(coverage_membership(sample, path[stage], location));
            if (stage + 1 == path.size() && completion_gate) terms.push_back(*completion_gate);
            prefix = join_sva_predicates(std::move(terms), "&&", location);
            active.push_back(prefix);
        }
    }
}

static void add_coverage_target(TIRModule& model, std::string name, const std::string& clock,
                                TypedExpression predicate, const frontend::SourceLocation& location) {
    TIRProperty property;
    property.name = std::move(name);
    property.kind = "cover";
    property.clock = clock;
    property.implication = "sequence";
    property.location = location;
    property.antecedent.terms.push_back({0, 1, 1, std::move(predicate), location});
    build_sva_sequence_automaton(property.antecedent);
    append_named_property(model, std::move(property));
}

static TypedExpression coverage_exclusion_signal(TIRModule& model, std::string name,
        std::vector<TypedExpression> alternatives, const frontend::SourceLocation& location) {
    model.signals.push_back({name, 1, false, "internal", location});
    model.combinational_equations.push_back({name, 1,
        join_sva_predicates(std::move(alternatives), "||", location), location});
    return {"signal", std::move(name), 1, false, location, {}};
}

static void apply_coverage_exclusion(std::vector<TypedExpression>& terms, const TypedExpression& exclusion) {
    terms.push_back({"unary", "!", 1, false, exclusion.location, {exclusion}});
}

struct NamedCoverageBin {
    std::string name;
    std::string property;
    TypedExpression predicate;
    std::vector<CoverageValueSet> endpoints;
};

struct CoveragePointBins {
    TIRSignal cross_item;
    std::set<std::string> declarations;
    std::vector<NamedCoverageBin> eligible;
};

using CoverageTuples = std::vector<std::uint8_t>;

namespace {

// The predicate sees abstract cross values. Compile it once, then constrain
// each SAT query to the ranges or masks of the candidate bin tuple.
class CrossValueFilter {
public:
    CrossValueFilter(const frontend::CoverageSelectionSyntax& node,
                     const std::vector<const CoveragePointBins*>& points,
                     const std::map<std::string, TIRSignal>& items,
                     const std::vector<frontend::Token>& tokens,
                     const std::map<std::string, TIRConstant>& constants,
                     std::uint64_t minimum)
        : node_(node), minimum_(minimum),
          solver_([&](std::uint64_t) {
              if (solver_.variable_count() >= 100000 || solver_.clause_count() >= 400000)
                  reject("cross with predicate exceeds the symbolic encoding limit");
          }), blaster_(solver_, true, true) {
        ExpressionParser parser(tokens, *node.filter, items, constants, 0);
        const auto expression = parser.parse();
        const auto check = [&](const auto& self, const TypedExpression& part) -> void {
            if (part.kind == "binary" && (part.value == "/" || part.value == "%")) {
                bool defined = false;
                try {
                    defined = parser.evaluate_constant_bits(part.operands[1]).any();
                } catch (const LoweringError&) {
                    // A runtime divisor can produce an undefined value.
                }
                if (!defined) reject("cross with division or remainder requires a nonzero constant divisor");
            }
            for (const auto& child : part.operands) self(self, child);
        };
        check(check, expression);
        predicate_ = blaster_.encode_predicate(lower_boolean_condition(expression));
        for (const auto* point : points) domains_.emplace_back(point->eligible.size());
    }

    bool matches(const TIRCoverageCross& cross, const std::vector<const CoveragePointBins*>& points,
                 std::size_t tuple) {
        std::vector<sat::Literal> assumptions{node_.all_matches ? -predicate_ : predicate_};
        for (std::size_t i = 0; i < cross.axes.size(); ++i) {
            const auto& axis = cross.axes[i];
            const auto coordinate = axis.coordinate(tuple);
            auto& domain = domains_[i][coordinate];
            if (domain == 0) {
                const auto& point = *points[i];
                const TypedExpression sample{"signal", axis.point, point.cross_item.width, point.cross_item.is_signed, node_.location, {}};
                std::vector<TypedExpression> endpoints;
                for (const auto& values : point.eligible[coordinate].endpoints)
                    endpoints.push_back(coverage_membership(sample, values, node_.location));
                domain = blaster_.encode_predicate(join_sva_predicates(std::move(endpoints), "||", node_.location));
            }
            assumptions.push_back(domain);
        }
        if (minimum_ == 1) {
            const bool has_model = solve(assumptions).status == sat::Status::Satisfiable;
            return node_.all_matches ? !has_model : has_model;
        }

        // A selector scopes blockers to this candidate. Block only cross
        // values, never auxiliary circuit variables or prior tuple choices.
        const auto selector = static_cast<sat::Literal>(solver_.new_variable());
        assumptions.push_back(selector);
        std::vector<sat::Literal> value_bits;
        for (std::size_t i = 0; i < cross.axes.size(); ++i) {
            const auto& item = *points[i];
            const auto& bits = blaster_.encode_signal(cross.axes[i].point, item.cross_item.width, item.cross_item.is_signed, node_.location);
            value_bits.insert(value_bits.end(), bits.begin(), bits.end());
        }
        bool enough = true;
        for (std::uint64_t count = 1; count <= minimum_; ++count) {
            const auto result = solve(assumptions);
            if (result.status == sat::Status::Unsatisfiable) {
                enough = false;
                break;
            }
            if (count == minimum_) break;
            std::vector<sat::Literal> block{-selector};
            for (const auto bit : value_bits)
                block.push_back(result.assignment[static_cast<std::size_t>(bit)] == 1 ? -bit : bit);
            if (block.size() > blocking_literals_) reject("cross with matches exceeds the projected counting limit");
            blocking_literals_ -= block.size();
            solver_.add_clause(std::move(block));
        }
        solver_.add_clause({-selector});
        return enough;
    }

private:
    [[noreturn]] void reject(const char* message) const {
        throw LoweringError(node_.location, message, frontend::InputDiagnosticKind::Unsupported);
    }

    sat::Result solve(const std::vector<sat::Literal>& assumptions) {
        if (!queries_ || !decisions_ || !propagations_) reject("cross with exceeds the symbolic search limit");
        --queries_;
        auto result = solver_.solve({decisions_, propagations_}, assumptions);
        if (result.status == sat::Status::Unknown) reject("cross with exceeds the symbolic search limit");
        decisions_ -= result.decisions;
        propagations_ -= result.propagations;
        return result;
    }

    const frontend::CoverageSelectionSyntax& node_;
    std::uint64_t minimum_;
    sat::Solver solver_;
    sat::TirBitBlaster blaster_;
    sat::Literal predicate_;
    std::vector<std::vector<sat::Literal>> domains_;
    std::uint64_t queries_ = 65536;
    std::uint64_t decisions_ = 2000000;
    std::uint64_t propagations_ = 20000000;
    std::size_t blocking_literals_ = 2000000;
};

template <typename Constant>
std::size_t cross_match_count(const frontend::CoverageSelectionSyntax& node, const Constant& constant) {
    const auto count = node.minimum_matches ? constant(*node.minimum_matches) : 1;
    if (count < 1 || count > 4096)
        throw LoweringError(node.location, "cross matches requires a count from 1 to 4096 or $",
                            frontend::InputDiagnosticKind::Unsupported);
    return static_cast<std::size_t>(count);
}

CoverageTuples select_cross_value_set(const frontend::CoverageSelectionSyntax& node, const TIRCoverageCross& cross,
    const std::vector<const CoveragePointBins*>& points, std::size_t tuple_count, std::size_t threshold,
    const std::vector<frontend::Token>& tokens, const std::map<std::string, TIRConstant>& constants) {
    using Row = std::vector<std::uint64_t>;
    using BinIndices = std::vector<std::uint16_t>;
    struct Axis {
        std::map<std::uint64_t, BinIndices> bins_by_value;
        std::vector<std::size_t> cardinality;
    };

    std::set<Row> rows;
    const std::map<std::string, TIRSignal> no_signals;
    for (const auto& entry : node.value_tuples) {
        Row row;
        row.reserve(entry.size());
        for (std::size_t i = 0; i < entry.size(); ++i) {
            const auto& type = points[i]->cross_item;
            ExpressionParser parser(tokens, entry[i], no_signals, constants, type.width);
            const auto value = parser.parse(true);
            if (type.enum_type && value.enum_type != type.enum_type)
                throw LoweringError(value.location, "cross set tuple field requires the coverpoint enum type",
                                    frontend::InputDiagnosticKind::Unsupported);
            row.push_back(parser.evaluate_constant_bits(value).resized(type.width, value.is_signed).to_uint64());
        }
        rows.insert(std::move(row));
    }

    CoverageTuples result(tuple_count);
    if (!tuple_count || rows.empty() || rows.size() < threshold) return result;

    // Index only the values present in the source literal. For matches ($),
    // every cube must be fully covered by its column before a bin can qualify.
    std::vector<Axis> axes(points.size());
    for (const auto& row : rows)
        for (std::size_t axis = 0; axis < axes.size(); ++axis)
            axes[axis].bins_by_value.try_emplace(row[axis]);
    std::size_t remaining_probes = 32000000;
    for (std::size_t axis = 0; axis < axes.size(); ++axis) {
        auto& index = axes[axis];
        const auto& point = *points[axis];
        const auto& bins = point.eligible;
        index.cardinality.resize(bins.size());
        for (std::size_t bin = 0; bin < bins.size(); ++bin) {
            std::vector<bool> members(index.bins_by_value.size());
            bool complete = true;
            for (const auto& values : bins[bin].endpoints) {
                for (const auto& cube : values) {
                    const auto free_bits = point.cross_item.width - PackedValue(point.cross_item.width, cube.mask).count_ones();
                    const auto cube_size = std::uint64_t{1} << free_bits;
                    if (node.all_matches && cube_size > members.size()) {
                        complete = false;
                        break;
                    }
                    if (members.size() > remaining_probes)
                        throw LoweringError(node.location, "cross set exceeds the value-membership work limit",
                                            frontend::InputDiagnosticKind::Unsupported);
                    remaining_probes -= members.size();
                    std::size_t j = 0;
                    std::size_t matched = 0;
                    for (const auto& value : index.bins_by_value) {
                        const bool inside = (value.first & cube.mask) == cube.bits;
                        members[j] = members[j] || inside;
                        matched += inside;
                        ++j;
                    }
                    if (node.all_matches && matched != cube_size) {
                        complete = false;
                        break;
                    }
                }
                if (!complete) break;
            }
            if (!complete) continue;
            std::size_t j = 0;
            for (auto& [value, matches] : index.bins_by_value) {
                if (members[j++]) {
                    matches.push_back(static_cast<std::uint16_t>(bin));
                    ++index.cardinality[bin];
                }
            }
        }
    }

    std::vector<std::size_t> counts(tuple_count);
    std::vector<const BinIndices*> compatible(axes.size());
    const auto distribute = [&](const auto& self, std::size_t axis, std::size_t offset) -> void {
        if (axis == axes.size()) {
            ++counts[offset];
            return;
        }
        for (const auto coordinate : *compatible[axis])
            self(self, axis + 1, offset + coordinate * cross.axes[axis].stride);
    };
    for (const auto& row : rows) {
        for (std::size_t axis = 0; axis < axes.size(); ++axis)
            compatible[axis] = &axes[axis].bins_by_value.at(row[axis]);
        if (std::none_of(compatible.begin(), compatible.end(), [](const auto* bins) { return bins->empty(); }))
            distribute(distribute, 0, 0);
    }

    for (std::size_t tuple = 0; tuple < tuple_count; ++tuple) {
        if (!node.all_matches) {
            result[tuple] = counts[tuple] >= threshold;
            continue;
        }
        std::size_t domain = 1;
        for (std::size_t axis = 0; axis < axes.size(); ++axis) {
            const auto cardinality = axes[axis].cardinality[cross.axes[axis].coordinate(tuple)];
            if (!cardinality || cardinality > counts[tuple] / domain) {
                domain = 0;
                break;
            }
            domain *= cardinality;
        }
        result[tuple] = domain != 0 && domain == counts[tuple];
    }
    return result;
}

} // namespace

template <typename Constant>
static CoverageTuples select_coverage_tuples(const frontend::CoverageCrossBinSyntax& bin,
    const TIRCoverageCross& cross, const std::vector<const CoveragePointBins*>& points,
    std::size_t tuple_count, const Constant& constant, const std::vector<frontend::Token>& tokens,
    const std::map<std::string, TIRConstant>& constants) {
    using Kind = frontend::CoverageSelectionKind;
    std::vector<CoverageTuples> evaluations;
    evaluations.reserve(bin.selection.size());
    std::map<std::string, TIRSignal> items;
    for (const auto& node : bin.selection) {
        CoverageTuples result;
        if (node.kind == Kind::Binsof) {
            result.resize(tuple_count);
            const auto axis = std::find_if(cross.axes.begin(), cross.axes.end(),
                [&](const auto& candidate) { return candidate.point == node.point; });
            if (axis == cross.axes.end())
                throw LoweringError(node.location, "binsof coverpoint '" + node.point + "' is outside this cross");
            const auto* side = points[static_cast<std::size_t>(axis - cross.axes.begin())];
            if (node.bin && !side->declarations.count(*node.bin))
                throw LoweringError(node.location, "unknown cross coverpoint bin '" + node.point + '.' + *node.bin + "'");
            CoverageValueSet range_mask;
            const auto magnitude = coverage_mask(side->cross_item.is_signed ? side->cross_item.width - 1 : side->cross_item.width);
            const auto maximum = static_cast<std::int64_t>(magnitude);
            const auto minimum = side->cross_item.is_signed ? -maximum - 1 : 0;
            for (const auto& range : node.ranges) {
                const auto first = range.lower ? constant(*range.lower) : minimum;
                const auto last = range.upper ? constant(*range.upper) : maximum;
                if (first < minimum || last > maximum || last < first)
                    throw LoweringError(node.location, "cross intersect range is outside the coverpoint type or descending",
                                        frontend::InputDiagnosticKind::Unsupported);
                append_coverage_range(range_mask, first, last, side->cross_item.width, node.location);
            }
            CoverageTuples matching_bins;
            matching_bins.reserve(side->eligible.size());
            for (const auto& point_bin : side->eligible) {
                const bool overlaps = range_mask.empty() || std::any_of(point_bin.endpoints.begin(), point_bin.endpoints.end(),
                    [&](const CoverageValueSet& endpoint) {
                        return coverage_values_overlap(endpoint, range_mask);
                    });
                matching_bins.push_back((!node.bin || *node.bin == point_bin.name) && overlaps);
            }
            for (std::size_t tuple = 0; tuple < tuple_count; ++tuple)
                result[tuple] = matching_bins[axis->coordinate(tuple)];
        } else if (node.kind == Kind::All) {
            result.assign(tuple_count, true);
        } else if (node.kind == Kind::Set) {
            result = select_cross_value_set(node, cross, points, tuple_count, cross_match_count(node, constant),
                                            tokens, constants);
        } else {
            result = std::move(evaluations[node.left]);
            if (node.kind == Kind::Not) {
                for (auto& bit : result) bit = !bit;
            } else if (node.kind == Kind::With) {
                const auto minimum = cross_match_count(node, constant);
                if (items.empty())
                    for (std::size_t i = 0; i < points.size(); ++i) {
                        const auto& item = points[i]->cross_item;
                        items.emplace(item.name, item);
                    }
                try {
                    CrossValueFilter filter(node, points, items, tokens, constants, static_cast<std::uint64_t>(minimum));
                    for (std::size_t tuple = 0; tuple < tuple_count; ++tuple)
                        if (result[tuple]) result[tuple] = filter.matches(cross, points, tuple);
                } catch (const sat::BitBlastError& error) {
                    throw LoweringError(error.location(), error.what(), frontend::InputDiagnosticKind::Unsupported);
                }
            } else {
                const auto right = std::move(evaluations[node.right]);
                for (std::size_t tuple = 0; tuple < tuple_count; ++tuple)
                    result[tuple] = node.kind == Kind::And ? result[tuple] && right[tuple]
                                                         : result[tuple] || right[tuple];
            }
        }
        evaluations.push_back(std::move(result));
    }
    return std::move(evaluations.back());
}

static std::optional<TypedExpression> coverage_cross_predicate(const CoverageTuples& tuples,
    const std::vector<const CoveragePointBins*>& points, const std::vector<TIRCoverageCrossAxis>& axes,
    const frontend::SourceLocation& location, const std::vector<std::string>* vetoes,
    std::size_t axis = 0, std::size_t first = 0) {
    // Factor the tuple predicate by its common prefix along each coverpoint axis.
    const auto& bins = points[axis]->eligible;
    const auto stride = axes[axis].stride;
    const bool last = axis + 1 == points.size();
    std::vector<TypedExpression> rows;
    for (std::size_t i = 0; i < bins.size(); ++i) {
        const auto offset = first + i * stride;
        if (last) {
            if (!tuples[offset]) continue;
            const auto* name = vetoes && !vetoes->empty() ? &(*vetoes)[offset] : nullptr;
            if (name && !name->empty()) {
                std::vector<TypedExpression> terms{bins[i].predicate};
                apply_coverage_exclusion(terms, {"signal", *name, 1, false, location, {}});
                rows.push_back(join_sva_predicates(std::move(terms), "&&", location));
            } else {
                rows.push_back(bins[i].predicate);
            }
        } else if (auto tail = coverage_cross_predicate(tuples, points, axes, location, vetoes, axis + 1, offset)) {
            rows.push_back(join_sva_predicates({bins[i].predicate, std::move(*tail)}, "&&", location));
        }
    }
    if (rows.empty()) return std::nullopt;
    return join_sva_predicates(std::move(rows), "||", location);
}

template <typename Constant, typename Test>
static void lower_coverage_cross(TIRModule& model, const frontend::CoverageCrossSyntax& cross,
    const frontend::CovergroupInstanceSyntax& instance, const std::string& clock,
    const std::map<std::string, CoveragePointBins>& points, const Constant& constant, const Test& add_iff,
    TIRCoverageScoreItem& score, const std::vector<frontend::Token>& tokens,
    const std::map<std::string, TIRConstant>& constants) {
    TIRCoverageCross definition{instance.name, cross.name, {}, {}, {}};
    std::vector<const CoveragePointBins*> axes;
    std::set<std::string> axis_names;
    bool empty_axis = false;
    for (const auto& name : cross.points) {
        const auto point = points.find(name);
        if (point == points.end() || !axis_names.insert(name).second)
            throw LoweringError(cross.location, "static cross requires distinct declared coverpoints: '" + name + "'",
                                frontend::InputDiagnosticKind::Unsupported);
        axes.push_back(&point->second);
        auto& axis = definition.axes.emplace_back(TIRCoverageCrossAxis{name, {}, 0});
        for (const auto& bin : point->second.eligible) axis.bins.push_back({bin.name, bin.property});
        empty_axis |= axis.bins.empty();
    }
    constexpr std::size_t max_tuples = 4096;
    std::size_t size = empty_axis ? 0 : 1;
    if (!empty_axis) {
        for (auto axis = definition.axes.rbegin(); axis != definition.axes.rend(); ++axis) {
            axis->stride = size;
            if (axis->bins.size() > max_tuples / size)
                throw LoweringError(cross.location, "static cross exceeds 4096 eligible bin tuples",
                                    frontend::InputDiagnosticKind::Unsupported);
            size *= axis->bins.size();
        }
    }
    const auto suffix = instance.name + '.' + cross.name + '.';
    const auto add = [&](std::string_view kind, const std::string& name, TypedExpression predicate,
                         const frontend::SourceLocation& location, std::optional<frontend::ExpressionSpan> iff) {
        std::vector<TypedExpression> guards{std::move(predicate)};
        if (kind != "excluded") {
            add_iff(guards, cross.iff);
            add_iff(guards, iff);
        }
        auto property = "__q3a_coverage." + std::string(kind) + '.' + suffix + name;
        score.targets.push_back(property);
        add_coverage_target(model, property, clock,
                            join_sva_predicates(std::move(guards), "&&", location), location);
        return property;
    };

    CoverageTuples excluded(size);
    CoverageTuples user_defined(size);
    const auto accumulate = [](CoverageTuples& membership, const CoverageTuples& additional) {
        for (std::size_t i = 0; i < membership.size(); ++i) membership[i] |= additional[i];
    };
    std::vector<CoverageTuples> definitions;
    std::vector<std::size_t> guarded_exclusions;
    std::set<std::string> labels;
    for (const auto& bin : cross.bins) {
        if (!labels.insert(bin.name).second)
            throw LoweringError(bin.location, "duplicate cross bin '" + bin.name + "'");
        auto chosen = select_coverage_tuples(bin, definition, axes, size, constant, tokens, constants);
        if (bin.kind == frontend::CoverageBinKind::Value) accumulate(user_defined, chosen);
        else if (bin.iff) guarded_exclusions.push_back(definitions.size());
        else accumulate(excluded, chosen);
        definitions.push_back(std::move(chosen));
    }
    if (!guarded_exclusions.empty()) {
        definition.tuple_vetoes.resize(size);
        std::map<std::vector<std::size_t>, std::string> shared;
        for (std::size_t tuple = 0; tuple < size; ++tuple) {
            if (excluded[tuple]) continue;
            std::vector<std::size_t> guards;
            for (const auto index : guarded_exclusions)
                if (definitions[index][tuple]) guards.push_back(index);
            if (guards.empty()) continue;
            const auto [entry, inserted] = shared.try_emplace(guards);
            if (inserted) {
                std::vector<TypedExpression> alternatives;
                for (const auto index : guards) add_iff(alternatives, cross.bins[index].iff);
                auto name = "__q3a_coverage_guard." + suffix + std::to_string(shared.size());
                entry->second = coverage_exclusion_signal(model, std::move(name), std::move(alternatives),
                                                           cross.location).value;
            }
            definition.tuple_vetoes[tuple] = entry->second;
        }
    }
    for (std::size_t i = 0; i < definitions.size(); ++i) {
        const auto& bin = cross.bins[i];
        auto& chosen = definitions[i];
        const bool normal = bin.kind == frontend::CoverageBinKind::Value;
        if (normal) {
            for (std::size_t j = 0; j < size; ++j) chosen[j] &= !excluded[j];
        }
        const bool empty = std::none_of(chosen.begin(), chosen.end(), [](auto member) { return member != 0; });
        if (empty || bin.kind == frontend::CoverageBinKind::Ignore) {
            add("excluded", bin.name, {"literal", "1'b0", 1, false, bin.location, {}}, bin.location, {});
        } else {
            const auto property = add(normal ? "cross" : "illegal", bin.name,
                coverage_cross_predicate(chosen, axes, definition.axes, bin.location,
                                         normal ? &definition.tuple_vetoes : nullptr).value(), bin.location, bin.iff);
            auto& tuples = definition.targets[property];
            for (std::size_t j = 0; j < chosen.size(); ++j) {
                if (chosen[j]) tuples.push_back(j);
            }
        }
    }

    if (cross.retain_automatic || cross.bins.empty()) {
        for (std::size_t tuple = 0; tuple < size; ++tuple) {
            if (excluded[tuple] || user_defined[tuple]) continue;
            std::string name;
            std::vector<TypedExpression> terms;
            for (std::size_t i = 0; i < axes.size(); ++i) {
                const auto& bin = axes[i]->eligible[definition.axes[i].coordinate(tuple)];
                if (i != 0) name += '.';
                name += bin.name;
                terms.push_back(bin.predicate);
            }
            if (!definition.tuple_vetoes.empty() && !definition.tuple_vetoes[tuple].empty())
                apply_coverage_exclusion(terms, {"signal", definition.tuple_vetoes[tuple], 1, false, cross.location, {}});
            const auto property = add("cross", name,
                join_sva_predicates(std::move(terms), "&&", cross.location), cross.location, {});
            definition.targets[property].push_back(tuple);
        }
    }
    if (!definition.targets.empty()) model.coverage_crosses.push_back(std::move(definition));
}

static void lower_static_coverage(TIRModule& model, const frontend::ParsedModule& module,
    const std::vector<frontend::Token>& tokens, const std::map<std::string, TIRSignal>& module_signals,
    const std::map<std::string, TIRConstant>& module_constants, HistoryStateLowerer& history) {
    using frontend::CoverageBinKind;
    const auto reject = [](const frontend::SourceLocation& location, const std::string& message) {
        throw LoweringError(location, message, frontend::InputDiagnosticKind::Unsupported);
    };
    const std::map<std::string, TIRSignal> no_signals;
    const auto evaluate_integer = [&](frontend::ExpressionSpan span, const auto& signals, const auto& constants) {
        ExpressionParser parser(tokens, span, signals, constants, 0);
        return parser.evaluate_constant_integer(parser.parse());
    };

    std::map<std::string, const frontend::CovergroupSyntax*> groups;
    for (const auto& group : module.covergroups) {
        if (!groups.emplace(group.name, &group).second)
            throw LoweringError(group.location, "duplicate covergroup '" + group.name + "'");
    }
    std::set<std::string> instances;
    for (const auto& instance : module.covergroup_instances) {
        if (!instances.insert(instance.name).second)
            throw LoweringError(instance.location, "duplicate covergroup instance '" + instance.name + "'");
        const auto& group = *groups.at(instance.type);
        if (instance.arguments.size() > group.formals.size())
            reject(instance.location, "too many static covergroup constructor arguments");
        std::map<std::string, TIRSignal> input_signals;
        std::map<std::string, TIRConstant> input_constants;
        std::map<std::string, TIRConstant> constant_scope;
        if (!group.formals.empty()) {
            input_signals = module_signals;
            constant_scope = module_constants;
            for (const auto& formal : group.formals) {
                input_signals.erase(formal.name);
                constant_scope.erase(formal.name);
            }
            input_constants = constant_scope;
            for (std::size_t i = 0; i < group.formals.size(); ++i) {
                const auto& formal = group.formals[i];
                const bool supplied = i < instance.arguments.size();
                if (!supplied && !formal.fallback)
                    reject(instance.location, "missing static covergroup constructor argument '" + formal.name + "'");
                const auto range_value = [&](auto span) { return evaluate_integer(span, no_signals, constant_scope); };
                frontend::PackedBounds bounds{formal.integer ? 31 : 0, 0};
                if (formal.range)
                    bounds = {range_value(formal.range->left), range_value(formal.range->right)};
                const auto distance = static_cast<std::uint64_t>(std::max(bounds.first, bounds.second)) -
                    static_cast<std::uint64_t>(std::min(bounds.first, bounds.second));
                if (distance >= 63) reject(formal.location, "static covergroup constructor inputs support up to 63 bits");
                const auto width = distance + 1;
                const auto span = supplied ? instance.arguments[i] : *formal.fallback;
                ExpressionParser parser(tokens, span, no_signals, supplied ? module_constants : input_constants, width);
                const auto value = parser.parse(true);
                const auto bits = parser.evaluate_constant_bits(value).resized(width, value.is_signed);
                input_constants.emplace(formal.name, TIRConstant{formal.name, "covergroup_input", 0,
                    width, formal.is_signed, formal.location, bounds, bits});
            }
        }
        const auto& signals = group.formals.empty() ? module_signals : input_signals;
        const auto& constants = group.formals.empty() ? module_constants : input_constants;
        const auto& type_constants = group.formals.empty() ? module_constants : constant_scope;
        const auto expression = [&](frontend::ExpressionSpan span) {
            auto value = ExpressionParser(tokens, span, signals, constants, 0).parse();
            if (has_runtime_history(value, true))
                reject(value.location, "static coverage expressions do not support sampled-value history");
            return value;
        };
        const auto add_iff = [&](std::vector<TypedExpression>& terms, std::optional<frontend::ExpressionSpan> span) {
            if (span) terms.push_back(lower_boolean_condition(expression(*span)));
        };

        const auto constant = [&](frontend::ExpressionSpan span) {
            return evaluate_integer(span, signals, constants);
        };

        const auto numeric_option = [&](std::optional<frontend::ExpressionSpan> span, std::uint64_t fallback,
                                        std::uint64_t minimum, std::uint64_t maximum, const char* option, bool type_scope = false) {
            if (!span) return fallback;
            const auto value = type_scope
                ? evaluate_integer(*span, no_signals, type_constants)
                : constant(*span);
            if (value < 0 || static_cast<std::uint64_t>(value) < minimum ||
                    static_cast<std::uint64_t>(value) > maximum)
                reject(tokens.at(span->first_token).location, std::string("coverage option ") + option + " is out of range");
            return static_cast<std::uint64_t>(value);
        };
        const auto weight = [&](std::optional<frontend::ExpressionSpan> span) {
            return numeric_option(span, 1, 0, std::numeric_limits<std::uint32_t>::max(), "weight");
        };

        const auto type_options = [&](const auto& options) {
            return TIRCoverageTypeOptions{
                numeric_option(options.type_weight, 1, 0, std::numeric_limits<std::uint32_t>::max(), "type weight", true),
                numeric_option(options.type_goal, 100, 0, 100, "type goal", true)};
        };
        const auto merge = numeric_option(group.options.merge_instances, 0, 0, 1, "merge_instances", true) != 0;
        const auto clock = signals.find(group.clock);
        if (clock == signals.end() || clock->second.width != 1 || clock->second.role != "input")
            reject(group.location, "covergroup sampling clock must be a declared one-bit input");
        const bool event_mask = model.semantic_profile == frontend::kEventMaskSynthesisProfile;
        if (model.clocks.empty() || (event_mask &&
            std::find(model.clocks.begin(), model.clocks.end(), group.clock) == model.clocks.end()))
            model.clocks.push_back(group.clock);
        if (!event_mask && (model.clocks.size() != 1 || model.clocks.front() != group.clock))
            reject(group.location, "covergroup sampling clock must match the single-clock proof model");
        history.set_coverpoint_clock(group.clock);

        const auto inherited_hits = numeric_option(group.options.at_least, 1, 1,
            std::numeric_limits<std::uint32_t>::max(), "at_least");
        const auto per_instance = numeric_option(group.options.per_instance, 0, 0, 1, "per_instance") != 0;
        constexpr std::uint64_t maximum_automatic_bins = 4096;
        const auto inherited_auto_bins = numeric_option(group.options.auto_bin_max, 64, 1,
            maximum_automatic_bins, "auto_bin_max");
        const auto inherited_overlap = numeric_option(group.options.detect_overlap, 0, 0, 1, "detect_overlap");
        const auto goal = [&](const auto& options) { return numeric_option(options.goal, 100, 0, 100, "goal"); };
        TIRCoverageScoreInstance scoring{instance.name, group.name, weight(group.options.weight), per_instance,
            goal(group.options), {}, type_options(group.options), merge};
        const auto score_item = [&](const std::string& name, const frontend::CoverageOptionsSyntax& options) {
            return TIRCoverageScoreItem{name, weight(options.weight),
                numeric_option(options.at_least, inherited_hits, 1, std::numeric_limits<std::uint32_t>::max(),
                               "at_least"), goal(options), {}, type_options(options)};
        };
        std::map<std::string, CoveragePointBins> point_bins;
        std::set<std::string> labels;
        const auto lower_point = [&](const frontend::CoverpointSyntax& point, const TypedExpression& value) {
            auto score = score_item(point.name, point.options);
            const auto auto_limit = numeric_option(point.options.auto_bin_max, inherited_auto_bins, 1,
                maximum_automatic_bins, "auto_bin_max");
            if (!labels.insert(point.name).second)
                throw LoweringError(point.location, "duplicate coverage item '" + point.name + "'");
            auto& point_info = point_bins[point.name];
            if (value.width == 0 || value.width > 63)
                reject(point.location, "static coverpoint requires a packed integral expression of up to 63 bits");
            auto& cross_item = point_info.cross_item;
            cross_item = TIRSignal{point.name, value.width, value.is_signed, "input", point.location,
                static_cast<std::int64_t>(value.width) - 1, 0};
            if (value.kind == "signal" && signals.count(value.value)) {
                const auto& source = signals.at(value.value);
                if (source.packed_left_index && source.packed_right_index) {
                    cross_item.packed_left_index = source.packed_left_index;
                    cross_item.packed_right_index = source.packed_right_index;
                    cross_item.packed_dimensions = source.packed_dimensions;
                }
                cross_item.packed_members = source.packed_members;
                cross_item.enum_type = source.enum_type;
            }
            const auto magnitude_bits = value.is_signed ? value.width - 1 : value.width;
            const auto maximum = static_cast<std::int64_t>((std::uint64_t{1} << magnitude_bits) - 1);
            const auto minimum = value.is_signed ? -maximum - 1 : 0;
            const auto bound = [&](frontend::ExpressionSpan span) {
                const auto number = constant(span);
                if (number < minimum || number > maximum)
                    reject(tokens.at(span.first_token).location, "coverage bin value is outside the coverpoint type range");
                return number;
            };
            const auto collect_ranges = [&](const auto& declared, const frontend::CoverageBinSyntax& bin) {
                const auto wildcard = [&](frontend::ExpressionSpan span) -> std::optional<CoverageValueSet> {
                    if (!bin.wildcard || span.after_last_token != span.first_token + 1) return std::nullopt;
                    return coverage_wildcard(tokens.at(span.first_token), value.width);
                };
                CoverageValueSet values;
                for (const auto& range : declared) {
                    const auto lower = wildcard(range.lower);
                    if (!range.upper && lower) {
                        for (const auto& cube : *lower) add_coverage_cube(values, cube, bin.location);
                        continue;
                    }
                    const auto upper = range.upper ? wildcard(*range.upper) : std::nullopt;
                    const auto first = lower ? coverage_wildcard_bound(*lower, value.width, value.is_signed, true) : bound(range.lower);
                    const auto last = upper ? coverage_wildcard_bound(*upper, value.width, value.is_signed, false)
                        : range.upper ? bound(*range.upper) : first;
                    if (last < first) reject(bin.location, "descending coverage bin ranges are outside the static profile");
                    append_coverage_range(values, first, last, value.width, bin.location);
                }
                return values;
            };

            struct BinPatterns {
                CoverageValueSet values;
                std::vector<CoveragePath> transitions;
            };
            std::map<std::string, BinPatterns> patterns;
            CoverageValueSet excluded_values;
            std::vector<CoveragePath> excluded_transitions;
            std::size_t exclusion_paths = 0;
            for (const auto& bin : point.bins) {
                const auto [found, inserted] = patterns.try_emplace(bin.name);
                if (!inserted) throw LoweringError(bin.location, "duplicate coverage bin '" + bin.name + "'");
                point_info.declarations.insert(bin.name);
                auto& pattern = found->second;
                pattern.values = collect_ranges(bin.ranges, bin);
                for (const auto& alternative : bin.transitions) {
                    std::vector<CoveragePath> paths(1);
                    for (const auto& stage : alternative) {
                        const auto values = collect_ranges(stage.ranges, bin);
                        const auto lo = stage.repetition ? constant(stage.repetition->lower) : 1;
                        const auto hi = stage.repetition && stage.repetition->upper
                            ? constant(*stage.repetition->upper) : lo;
                        if (lo < 1 || hi < lo || hi > static_cast<std::int64_t>(max_coverage_path_samples))
                            reject(bin.location, "transition repetition requires positive bounds within 64 samples");
                        std::vector<CoveragePath> extended;
                        for (const auto& prefix : paths) {
                            if (prefix.size() + static_cast<std::size_t>(hi) > max_coverage_path_samples)
                                reject(bin.location, "transition path exceeds 64 samples");
                            for (auto repeat = lo; repeat <= hi; ++repeat) {
                                if (extended.size() + pattern.transitions.size() == max_coverage_paths)
                                    reject(bin.location, "transition bin exceeds 4096 symbolic paths");
                                auto path = prefix;
                                path.insert(path.end(), static_cast<std::size_t>(repeat), values);
                                extended.push_back(std::move(path));
                            }
                        }
                        paths = std::move(extended);
                    }
                    for (auto& path : paths) {
                        if (path.size() < 2) reject(bin.location, "transition bins require at least two qualified samples");
                        pattern.transitions.push_back(std::move(path));
                    }
                }
                if (bin.kind != CoverageBinKind::Value) {
                    exclusion_paths += pattern.transitions.size();
                    if (exclusion_paths > max_coverage_paths)
                        reject(bin.location, "coverpoint exclusions exceed 4096 symbolic transition paths");
                    if (!bin.iff) {
                        for (const auto& cube : pattern.values) add_coverage_cube(excluded_values, cube, bin.location);
                        excluded_transitions.insert(excluded_transitions.end(),
                            pattern.transitions.begin(), pattern.transitions.end());
                    }
                }
            }

            if (numeric_option(point.options.detect_overlap, inherited_overlap, 0, 1, "detect_overlap")) {
                std::vector<const frontend::CoverageBinSyntax*> previous;
                for (const auto& bin : point.bins) {
                    if (bin.kind != CoverageBinKind::Value || bin.fallback != frontend::CoverageDefault::None)
                        continue;
                    const auto& current = patterns.at(bin.name);
                    for (const auto* other : previous) {
                        const auto& earlier = patterns.at(other->name);
                        const bool transition = !current.transitions.empty();
                        if (transition ? coverage_paths_overlap(earlier.transitions, current.transitions)
                                       : coverage_values_overlap(earlier.values, current.values)) {
                            model.coverage_overlaps.push_back({instance.name, point.name, other->name, bin.name,
                                                               transition, bin.location});
                        }
                    }
                    previous.push_back(&bin);
                }
            }

            const auto point_enable = point.iff ? lower_boolean_condition(expression(*point.iff))
                : TypedExpression{"literal", "1'b1", 1, false, point.location, {}};
            using frontend::CoverageDefault;
            std::vector<TypedExpression> value_blockers;
            std::map<std::size_t, std::vector<TypedExpression>> transition_blockers;
            for (const auto& bin : point.bins) {
                if (bin.kind == CoverageBinKind::Value || !bin.iff) continue;
                const auto& pattern = patterns.at(bin.name);
                const auto guard = lower_boolean_condition(expression(*bin.iff));
                if (!pattern.values.empty()) {
                    value_blockers.push_back(join_sva_predicates(
                        {coverage_membership(value, pattern.values, bin.location), guard}, "&&", bin.location));
                }
                std::map<std::size_t, std::vector<CoveragePath>> groups;
                for (const auto& path : pattern.transitions) groups[path.size()].push_back(path);
                for (const auto& [length, paths] : groups) {
                    transition_blockers[length].push_back(join_sva_predicates(
                        {transition_membership(history, value, point_enable, paths, bin.location), guard},
                        "&&", bin.location));
                }
            }
            const auto signal_prefix = "__q3a_coverage_guard." + instance.name + '.' + point.name + '.';
            std::optional<TypedExpression> value_exclusion;
            if (!value_blockers.empty())
                value_exclusion = coverage_exclusion_signal(model, signal_prefix + "value",
                                                            std::move(value_blockers), point.location);
            TransitionExclusions transition_exclusions;
            for (auto& [length, blockers] : transition_blockers)
                transition_exclusions.emplace(length, coverage_exclusion_signal(model,
                    signal_prefix + "transition." + std::to_string(length), std::move(blockers), point.location));
            const bool automatic = std::none_of(point.bins.begin(), point.bins.end(), [](const auto& bin) {
                return bin.kind == CoverageBinKind::Value || bin.fallback != CoverageDefault::None;
            });
            if (automatic) {
                const auto append = [&](std::string label, std::int64_t low, std::int64_t high) {
                    CoverageValueSet values;
                    append_coverage_range(values, low, high, value.width, point.location);
                    values = subtract_coverage_sets(std::move(values), excluded_values, point.location);
                    point_info.declarations.insert(label);
                    if (values.empty()) return;
                    auto name = "__q3a_coverage.hit." + instance.name + '.' + point.name + '.' + label;
                    auto predicate = coverage_membership(value, values, point.location);
                    if (point.iff || value_exclusion) {
                        std::vector<TypedExpression> terms{std::move(predicate)};
                        if (point.iff) terms.push_back(point_enable);
                        if (value_exclusion) apply_coverage_exclusion(terms, *value_exclusion);
                        predicate = join_sva_predicates(std::move(terms), "&&", point.location);
                    }
                    point_info.eligible.push_back({std::move(label), name, predicate, {std::move(values)}});
                    score.targets.push_back(name);
                    add_coverage_target(model, std::move(name), group.clock, std::move(predicate), point.location);
                };
                if (value.enum_type) {
                    std::size_t members = 0;
                    for (const auto& declaration : module.localparams) {
                        if (!declaration.enum_member || declaration.enum_member->imported_alias) continue;
                        const auto entry = constants.find(declaration.name);
                        if (entry == constants.end() || entry->second.enum_type != value.enum_type) continue;
                        if (++members > maximum_automatic_bins)
                            reject(point.location, "enumerated coverpoint exceeds 4096 automatic bins");
                        const auto& member = entry->second;
                        const auto raw = member.value & coverage_mask(value.width);
                        const auto number = value.is_signed && raw > static_cast<std::uint64_t>(maximum)
                            ? minimum + static_cast<std::int64_t>(raw - (std::uint64_t{1} << magnitude_bits))
                            : static_cast<std::int64_t>(raw);
                        const auto scope = declaration.name.rfind("::");
                        append("auto[" + declaration.name.substr(scope == std::string::npos ? 0 : scope + 2) + ']',
                               number, number);
                    }
                    if (members == 0) reject(point.location, "cannot resolve members of automatic enum coverpoint");
                } else {
                    const auto cardinality = std::uint64_t{1} << value.width;
                    const auto bins = std::min(cardinality, auto_limit);
                    const auto stride = cardinality / bins;
                    for (std::uint64_t index = 0; index < bins; ++index) {
                        const auto first = stride * index;
                        const auto last = (index + 1 == bins ? cardinality : first + stride) - 1;
                        const auto low = minimum + static_cast<std::int64_t>(first);
                        const auto high = minimum + static_cast<std::int64_t>(last);
                        const auto range = low == high ? std::to_string(low)
                            : std::to_string(low) + ':' + std::to_string(high);
                        append("auto[" + range + ']', low, high);
                    }
                }
            }
            const auto default_bin = std::find_if(point.bins.begin(), point.bins.end(),
                [](const auto& bin) { return bin.fallback == CoverageDefault::Value; });
            std::optional<TypedExpression> default_match;
            if (default_bin != point.bins.end()) {
                // Membership is independent of bin iff guards. A sample in a
                // disabled explicit value bin does not fall into the default.
                std::vector<TypedExpression> defined;
                for (const auto& bin : point.bins) {
                    const auto& values = patterns.at(bin.name).values;
                    if (!values.empty())
                        defined.push_back(coverage_membership(value, values, bin.location));
                }
                const auto& location = default_bin->location;
                default_match = defined.empty()
                    ? TypedExpression{"literal", "1'b1", 1, false, location, {}}
                    : TypedExpression{"unary", "!", 1, false, location,
                        {join_sva_predicates(std::move(defined), "||", location)}};
            }
            std::optional<TypedExpression> default_sequence_match;
            const auto default_sequence = std::find_if(point.bins.begin(), point.bins.end(),
                [](const auto& bin) { return bin.fallback == CoverageDefault::Sequence; });
            if (default_sequence != point.bins.end()) {
                std::vector<TypedExpression> active;
                for (const auto& bin : point.bins) {
                    const auto& paths = patterns.at(bin.name).transitions;
                    if (paths.empty()) continue;
                    const auto completion_gate = bin.iff
                        ? std::optional<TypedExpression>{lower_boolean_condition(expression(*bin.iff))}
                        : std::nullopt;
                    append_transition_activity(active, history, value, point_enable, paths,
                                               completion_gate, bin.location);
                }
                const auto& location = default_sequence->location;
                std::vector<TypedExpression> ready;
                history.coverpoint_history({"literal", "1'b1", 1, false, location, {}}, point_enable, 1, ready);
                if (!active.empty()) {
                    ready.push_back({"unary", "!", 1, false, location,
                        {join_sva_predicates(std::move(active), "||", location)}});
                }
                default_sequence_match = join_sva_predicates(std::move(ready), "&&", location);
            }
            for (const auto& bin : point.bins) {
                auto pattern = std::move(patterns.at(bin.name));
                const bool transition = !bin.transitions.empty();
                const bool fallback = bin.fallback != CoverageDefault::None;
                if (bin.kind == CoverageBinKind::Value) {
                    if (transition) {
                        pattern.transitions = subtract_coverage_transitions(
                            std::move(pattern.transitions), excluded_transitions, bin.location);
                    } else {
                        pattern.values = subtract_coverage_sets(std::move(pattern.values), excluded_values, bin.location);
                    }
                }
                const bool excluded = bin.kind == CoverageBinKind::Ignore ||
                    (!fallback && pattern.values.empty() && pattern.transitions.empty());
                const auto kind = excluded ? "excluded" : bin.kind == CoverageBinKind::Illegal ? "illegal"
                    : fallback ? "default" : transition ? "transition" : "hit";
                const auto name = "__q3a_coverage." + std::string(kind) + '.' + instance.name + '.' + point.name + '.' + bin.name;
                TypedExpression predicate{"literal", "1'b0", 1, false, bin.location, {}};
                if (!excluded) {
                    std::vector<TypedExpression> terms;
                    if (bin.fallback == CoverageDefault::Sequence) {
                        terms.push_back(std::move(*default_sequence_match));
                    } else if (bin.fallback == CoverageDefault::Value) {
                        terms.push_back(std::move(*default_match));
                    } else {
                        terms.push_back(transition
                            ? transition_membership(history, value, point_enable, pattern.transitions, bin.location,
                                bin.kind == CoverageBinKind::Value ? &transition_exclusions : nullptr)
                            : coverage_membership(value, pattern.values, bin.location));
                    }
                    if (point.iff) terms.push_back(point_enable);
                    add_iff(terms, bin.iff);
                    if (bin.kind == CoverageBinKind::Value && !fallback && !transition && value_exclusion)
                        apply_coverage_exclusion(terms, *value_exclusion);
                    predicate = join_sva_predicates(std::move(terms), "&&", bin.location);
                    if (bin.kind == CoverageBinKind::Value && !fallback) {
                        NamedCoverageBin entry{bin.name, name, predicate, {}};
                        if (transition) {
                            for (auto& path : pattern.transitions) entry.endpoints.push_back(std::move(path.back()));
                        } else {
                            entry.endpoints.push_back(std::move(pattern.values));
                        }
                        point_info.eligible.push_back(std::move(entry));
                    }
                }
                score.targets.push_back(name);
                add_coverage_target(model, name, group.clock, std::move(predicate), bin.location);
            }
            scoring.items.push_back(std::move(score));
        };
        for (const auto& point : group.points) lower_point(point, expression(point.expression));

        for (const auto& cross : group.crosses) {
            for (const auto& name : cross.points) {
                if (point_bins.count(name)) continue;
                const auto source = signals.find(name);
                if (source == signals.end() || source->second.unpacked_array || source->second.unpacked_memory)
                    reject(cross.location, "cross item '" + name + "' must name a coverpoint or packed integral signal");
                const auto& signal = source->second;
                const frontend::CoverpointSyntax point{name, cross.location, {}, {}, {}, {}};
                lower_point(point, {"signal", name, signal.width, signal.is_signed, cross.location, {}, signal.enum_type});
            }
        }
        for (const auto& cross : group.crosses) {
            if (!labels.insert(cross.name).second)
                throw LoweringError(cross.location, "duplicate coverage item '" + cross.name + "'");
            auto score = score_item(cross.name, cross.options);
            lower_coverage_cross(model, cross, instance, group.clock, point_bins, constant, add_iff, score, tokens, constants);
            scoring.items.push_back(std::move(score));
        }
        model.coverage_scores.push_back(std::move(scoring));
    }
}
