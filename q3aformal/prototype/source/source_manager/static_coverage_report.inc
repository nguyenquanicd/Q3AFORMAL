static void write_coverage_overlaps(std::ostream& out, const q3a::lowering::TIRModule& model) {
    if (model.coverage_overlaps.empty()) return;
    using q3a::bundle::json_string;
    out << ",\"overlaps\":[";
    const char* separator = "";
    for (const auto& overlap : model.coverage_overlaps) {
        const auto& location = overlap.location;
        out << separator << "{\"instance\":" << json_string(overlap.instance)
            << ",\"coverpoint\":" << json_string(overlap.point)
            << ",\"first\":" << json_string(overlap.first) << ",\"second\":" << json_string(overlap.second)
            << ",\"kind\":\"" << (overlap.transition ? "transition" : "value")
            << "\",\"file\":" << json_string(location.file) << ",\"line\":" << location.line
            << ",\"column\":" << location.column << '}';
        std::cerr << "Q3A_COVERAGE_WARNING " << location.file << ':' << location.line << ':' << location.column
                  << ": " << overlap.instance << '.' << overlap.point << " bins '" << overlap.first
                  << "' and '" << overlap.second << "' overlap\n";
        separator = ",";
    }
    out << ']';
}

class SimulationCoverage {
public:
    SimulationCoverage(const q3a::lowering::TIRModule& model, std::string path,
                       const q3a::MemoryBudget& memory,
                       const std::map<std::string, std::string>& instance_clocks,
                       const q3a::lowering::EventStateBindings* events = nullptr,
                       const q3a::lowering::EventMaskModel* witness = nullptr)
        : model_(model), scope_(std::move(path)), memory_(memory), events_(events), witness_(witness),
          instance_clocks_(instance_clocks) {
        if (model_.coverage_scores.empty() || (!events_ && model_.clocks.size() != 1))
            throw std::invalid_argument("simulation coverage requires instantiated covergroups with supported clocks");
        if (!events_) domains_.try_emplace(model_.clocks.front());
        for (const auto& [instance, clock] : instance_clocks_) domains_.try_emplace(clock);
        for (const auto& signal : model_.signals) signals_.emplace(signal.name, &signal);
        for (const auto& equation : model_.next_state_equations) next_.emplace(equation.target, &equation);
        for (const auto& equation : model_.combinational_equations) combinational_.emplace(equation.target, &equation);
        for (const auto& value : model_.initial_values) initial_.emplace(value.signal, &value.value);
        for (const auto& instance : model_.coverage_scores) {
            for (const auto& item : instance.items) {
                for (const auto& name : item.targets) hits_.emplace(name, 0);
            }
        }
        for (const auto& property : model_.properties) {
            if (!hits_.count(property.name)) continue;
            if (property.kind != "cover" || property.antecedent.terms.size() != 1 || property.falling_edge)
                throw std::logic_error("simulation coverage target must have a single rising-edge sampled predicate");
            const auto& clock = witness_ ? witness_->property_domains.at(property.name) : property.clock;
            auto& domain = domains_.at(clock);
            if (!excluded(property.name)) domain.targets.push_back(&property);
        }
    }

    void run(std::istream& input) {
        q3a::trace::observe_vcd(input, {
            [&](const auto& declarations, auto timescale) { bind(declarations, timescale); },
            [&](auto index, auto bits) { change(index, bits); },
            [&](auto timestamp) { timestamp_complete(timestamp); }}, memory_, witness_ != nullptr);
        if (!witness_ && samples_ == 0)
            throw std::invalid_argument("VCD contains no observed rising clock edge");
    }

    int write(std::ostream& output, const std::string& waveform_sha, const std::string& source_sha) const {
        using q3a::bundle::json_string;
        output << "{\"schema\":\"Q3A-SIMULATION-COVERAGE-1\",\"metric\":"
               << json_string(witness_ ? "EVENT_WITNESS_TRACE_COVERAGE" : "SIMULATION_TRACE_COVERAGE")
               << ",\"profile\":" << json_string(model_.semantic_profile)
               << ",\"source_set_sha256\":" << json_string(events_ ? source_sha : model_.input_hash)
               << ",\"vcd_sha256\":" << json_string(waveform_sha) << ",\"scope\":" << json_string(scope_);
        if (events_) {
            output << ",\"model_input_sha256\":" << json_string(model_.input_hash) << ",\"clock_samples\":{";
            const char* separator = "";
            for (const auto& [clock, domain] : domains_) {
                output << separator << json_string(clock) << ':' << domain.samples;
                separator = ",";
            }
            output << '}';
        } else {
            output << ",\"clock\":" << json_string(model_.clocks.front());
        }
        if (witness_) output << ",\"formal_evidence\":false,\"frames\":" << witness_frames_;
        output << ",\"timescale\":" << json_string(timescale_)
               << ",\"sampling\":" << json_string(witness_ ? "EVENT_MASK_GLOBAL_STEP" : "PRE_TIMESTAMP_RISING_EDGE")
               << ",\"samples\":" << samples_ << ",\"instances\":[";
        const char* instance_separator = "";
        WeightedScore project_instances;
        std::map<std::string_view, TypeScore> types;
        std::uint64_t illegal_hits = 0;
        for (const auto& instance : model_.coverage_scores) {
            auto& type = types[instance.type];
            type.options = instance.type_options;
            type.merge = instance.merge_instances;
            ++type.instances;
            output << instance_separator << "{\"name\":" << json_string(instance.name) << ",\"covergroup\":"
                   << json_string(instance.type) << ",\"weight\":" << instance.weight << ",\"per_instance\":"
                   << (instance.per_instance ? "true" : "false");
            if (events_) {
                const auto& clock = instance_clocks_.at(instance.name);
                output << ",\"domain\":" << json_string(clock) << ",\"samples\":" << domains_.at(clock).samples;
            }
            output << ",\"items\":[";
            const char* item_separator = "";
            WeightedScore instance_score;
            for (const auto& item : instance.items) {
                auto& type_item = type.items[item.name];
                type_item.options = item.type_options;
                type_item.threshold = std::max(type_item.threshold, item.at_least);
                output << item_separator << "{\"name\":" << json_string(item.name) << ",\"weight\":" << item.weight
                       << ",\"at_least\":" << item.at_least << ",\"bins\":[";
                const char* bin_separator = "";
                std::size_t eligible = 0;
                std::size_t covered = 0;
                for (const auto& name : item.targets) {
                    const auto count = hits_.at(name);
                    const bool skip = excluded(name);
                    const bool forbidden = illegal(name);
                    const bool fallback = name.rfind("__q3a_coverage.default.", 0) == 0;
                    const bool scored = !skip && !forbidden && !fallback;
                    eligible += scored;
                    covered += scored && count >= item.at_least;
                    if (type.merge && scored) {
                        const auto kind_end = name.find('.', std::string_view("__q3a_coverage.").size());
                        const auto offset = kind_end + instance.name.size() + item.name.size() + 3;
                        auto& total = type_item.hits[std::string_view(name).substr(offset)];
                        total += std::min(count, std::numeric_limits<std::uint64_t>::max() - total);
                    }
                    if (forbidden) illegal_hits += count;
                    output << bin_separator << "{\"property\":" << json_string(name) << ",\"hits\":" << count
                           << ",\"status\":\"" << (skip ? "EXCLUDED" : forbidden ? (count ? "ILLEGAL_HIT" : "ILLEGAL_UNHIT")
                                                   : fallback ? (count ? "DEFAULT_HIT" : "DEFAULT_UNHIT")
                                                   : count >= item.at_least ? "COVERED" : "BELOW_THRESHOLD")
                           << "\"}";
                    bin_separator = ",";
                }
                const auto score = eligible ? 100.0L * covered / eligible : 0.0L;
                if (eligible) {
                    instance_score.add(score, item.weight);
                    if (!type.merge) type_item.average.add(score, item.weight);
                }
                output << "],\"eligible\":" << eligible << ",\"covered\":" << covered << ",\"percent\":";
                write_percent(output, eligible != 0, score);
                write_goal(output, item.goal, eligible != 0, score);
                output << '}';
                item_separator = ",";
            }
            if (instance_score.weight) {
                project_instances.add(instance_score.percent(), instance.weight);
                if (!type.merge) type.average.add(instance_score.percent(), instance.weight);
            }
            output << "],\"percent\":";
            write_percent(output, instance_score.weight != 0, instance_score.percent());
            write_goal(output, instance.goal, instance_score.weight != 0, instance_score.percent());
            output << '}';
            instance_separator = ",";
        }
        output << "],\"instance_weighted_percent\":";
        write_percent(output, project_instances.weight != 0, project_instances.percent());
        write_types(output, types);
        output << ",\"illegal_hits\":" << illegal_hits;
        write_coverage_overlaps(output, model_);
        output << "}\n";
        return illegal_hits ? 1 : 0;
    }

private:
    struct Domain {
        std::set<std::string> observed;
        std::vector<const q3a::lowering::TIREquation*> derived, history;
        std::vector<const q3a::lowering::TIRProperty*> targets;
        std::uint64_t samples = 0;
    };

    struct WeightedScore {
        long double total = 0;
        std::uint64_t weight = 0;

        void add(long double percent, std::uint64_t contribution) {
            total += percent * contribution;
            weight += contribution;
        }

        long double percent() const { return weight ? total / weight : 0.0L; }
    };

    struct TypeItemScore {
        q3a::lowering::TIRCoverageTypeOptions options;
        std::uint64_t threshold = 0;
        WeightedScore average;
        std::map<std::string_view, std::uint64_t> hits;
    };

    struct TypeScore {
        q3a::lowering::TIRCoverageTypeOptions options;
        bool merge = false;
        std::size_t instances = 0;
        WeightedScore average;
        std::map<std::string_view, TypeItemScore> items;
    };

    static void write_types(std::ostream& output, const std::map<std::string_view, TypeScore>& types) {
        using q3a::quote_json_string;
        output << ",\"types\":[";
        const char* type_separator = "";
        WeightedScore project_types;
        for (const auto& [name, type] : types) {
            output << type_separator << "{\"name\":" << quote_json_string(name)
                   << ",\"merge_instances\":" << (type.merge ? "true" : "false")
                   << ",\"instance_count\":" << type.instances << ",\"weight\":" << type.options.weight
                   << ",\"items\":[";
            const char* item_separator = "";
            auto type_score = type.average;
            for (const auto& [item_name, item] : type.items) {
                output << item_separator << "{\"name\":" << quote_json_string(item_name)
                       << ",\"weight\":" << item.options.weight;
                bool valid = item.average.weight != 0;
                auto percent = item.average.percent();
                if (type.merge) {
                    output << ",\"at_least\":" << item.threshold << ",\"bins\":[";
                    std::size_t covered = 0;
                    const char* bin_separator = "";
                    for (const auto& [bin, count] : item.hits) {
                        const bool reached = count >= item.threshold;
                        covered += reached;
                        output << bin_separator << "{\"name\":" << quote_json_string(bin) << ",\"hits\":" << count
                               << ",\"status\":\"" << (reached ? "COVERED" : "BELOW_THRESHOLD") << "\"}";
                        bin_separator = ",";
                    }
                    const auto eligible = item.hits.size();
                    output << "],\"eligible\":" << eligible << ",\"covered\":" << covered;
                    valid = eligible != 0;
                    if (valid) {
                        percent = 100.0L * covered / eligible;
                        type_score.add(percent, item.options.weight);
                    }
                }
                output << ",\"percent\":";
                write_percent(output, valid, percent);
                write_goal(output, item.options.goal, valid, percent);
                output << '}';
                item_separator = ",";
            }
            if (type_score.weight) project_types.add(type_score.percent(), type.options.weight);
            output << "],\"percent\":";
            write_percent(output, type_score.weight != 0, type_score.percent());
            write_goal(output, type.options.goal, type_score.weight != 0, type_score.percent());
            output << '}';
            type_separator = ",";
        }
        output << "],\"type_weighted_percent\":";
        write_percent(output, project_types.weight != 0, project_types.percent());
    }

    static bool excluded(std::string_view property) { return property.rfind("__q3a_coverage.excluded.", 0) == 0; }
    static bool illegal(std::string_view property) { return property.rfind("__q3a_coverage.illegal.", 0) == 0; }

    static void write_percent(std::ostream& output, bool valid, long double percent) {
        if (valid) output << std::setprecision(10) << percent;
        else output << "null";
    }

    static void write_goal(std::ostream& output, std::uint64_t goal, bool valid, long double percent) {
        output << ",\"goal_percent\":" << goal << ",\"goal_met\":"
               << (!valid ? "null" : percent >= goal ? "true" : "false");
    }

    void bind(const std::vector<q3a::trace::VcdSignalDeclaration>& declarations, std::string_view timescale) {
        timescale_ = timescale;
        names_.resize(declarations.size());
        std::map<std::string, std::vector<std::size_t>> possible;
        const auto prefix = scope_ + '.';
        for (std::size_t index = 0; index < declarations.size(); ++index) {
            std::string path;
            for (const auto& part : declarations[index].scope) path += part + '.';
            path += declarations[index].name;
            if (path.compare(0, prefix.size(), prefix) == 0)
                possible[path.substr(prefix.size())].push_back(index);
        }
        const auto observe = [&](const std::string& name, std::uint64_t width) {
            const auto found = possible.find(name);
            if (found == possible.end()) return false;
            if (found->second.size() != 1)
                throw std::invalid_argument("ambiguous VCD signal '" + prefix + name + "'");
            const auto index = found->second.front();
            if (declarations[index].width != width || declarations[index].type == "event")
                throw std::invalid_argument("VCD width or type differs for '" + prefix + name + "'");
            names_[index] = name;
            return true;
        };

        if (witness_) {
            std::optional<std::size_t> marker;
            for (std::size_t index = 0; index < declarations.size(); ++index) {
                const auto& signal = declarations[index];
                if (signal.name != q3a::lowering::kGlobalEventStep || signal.type != "event" ||
                        signal.width != 1 || signal.scope.size() < 2) continue;
                std::string parent;
                for (auto it = signal.scope.begin(); it != signal.scope.end() - 1; ++it) parent += *it + '.';
                if (parent != prefix || signal.scope.back().rfind("__q3a_sampling", 0) != 0) continue;
                if (marker) throw std::invalid_argument("ambiguous Event Mask VCD global step marker");
                marker = index;
            }
            if (!marker || timescale_ != "1ns")
                throw std::invalid_argument("expected a Q3AFORMAL Event Mask VCD with a 1ns global step marker");
        }
        for (auto& [clock, domain] : domains_) {
            const auto& input = witness_ ? witness_->edge_signals.at(clock) : clock;
            if (!observe(input, 1))
                throw std::invalid_argument((events_ ? "VCD clock '" + clock + "'" : "VCD clock") +
                                            " is missing from scope '" + scope_ + "'");
            domain.observed.insert(input);
            bind_domain(clock, domain, observe, prefix);
        }
    }

    template<class Observe>
    void bind_domain(const std::string& clock, Domain& domain, const Observe& observe, const std::string& prefix) {
        std::set<std::string> visiting;
        std::set<std::string> visited = domain.observed;
        const auto visit_signal = [&](const auto& self, const std::string& name) -> void {
            if (visited.count(name)) return;
            if (visiting.size() == 512 || !visiting.insert(name).second)
                throw std::invalid_argument("cyclic or deep coverage dependency at '" + name + "'");
            const auto& signal = *signals_.at(name);
            const auto visit = [&](const auto& recurse, const q3a::lowering::TypedExpression& expression) -> void {
                if (expression.kind == "signal" || expression.kind == "history_ref")
                    self(self, expression.value);
                for (const auto& child : expression.operands) recurse(recurse, child);
            };
            const auto driver = combinational_.find(name);
            if (witness_) {
                if (!observe(name, signal.width))
                    throw std::invalid_argument("Event Mask VCD is missing sampled signal '" + prefix + name + "'");
                domain.observed.insert(name);
            } else if (signal.role == "history_data" || signal.role == "history_valid") {
                const auto equation = next_.at(name);
                // A gated history chain can depend on its own previous value.
                visited.insert(name);
                const auto bias = initial_.find(name);
                state_.emplace(name, bias == initial_.end() ? q3a::lowering::PackedValue(signal.width, 0) : *bias->second);
                visit(visit, equation->expression);
                if (events_ && events_->state_domains.at(equation->target) != clock)
                    throw std::logic_error("simulation coverage history belongs to another clock");
                domain.history.push_back(equation);
            } else if (observe(name, signal.width)) {
                domain.observed.insert(name);
            } else if (driver != combinational_.end()) {
                visit(visit, driver->second->expression);
                domain.derived.push_back(driver->second);
            } else {
                throw std::invalid_argument("VCD is missing required sampled signal '" + prefix + name + "'");
            }
            visiting.erase(name);
            visited.insert(name);
        };
        const auto use_expression = [&](const auto& self, const q3a::lowering::TypedExpression& expression) -> void {
            if (expression.kind == "signal" || expression.kind == "history_ref")
                visit_signal(visit_signal, expression.value);
            for (const auto& child : expression.operands) self(self, child);
        };
        for (const auto* target : domain.targets) use_expression(use_expression, target->antecedent.terms.front().predicate);
    }

    void change(std::size_t index, std::string_view bits) {
        const auto& name = names_.at(index);
        if (name.empty()) return;
        const auto prior = pending_.find(name);
        if (domains_.count(name) && prior != pending_.end() && prior->second != bits)
            throw std::invalid_argument("multiple clock levels at one VCD timestamp");
        pending_.insert_or_assign(name, bits);
    }

    void timestamp_complete(std::uint64_t timestamp) {
        if (witness_) {
            ++witness_frames_;
            bool sampled = false;
            for (auto& [clock, domain] : domains_) {
                const auto mask = pending_.find(witness_->edge_signals.at(clock));
                if (mask == pending_.end() || (mask->second != "0" && mask->second != "1"))
                    throw std::invalid_argument("missing or non-Boolean Event Mask VCD edge for '" + clock + "'");
                if (mask->second == "0") continue;
                q3a::replay::Frame frame;
                for (const auto& name : domain.observed) {
                    const auto value = pending_.find(name);
                    if (value == pending_.end() || value->second.find_first_of("xz") != std::string::npos)
                        throw std::invalid_argument("missing or X/Z sampled Event Mask VCD value for '" + name + "'");
                    const auto& bits = value->second;
                    frame.emplace(name, q3a::lowering::PackedValue::parse_unsigned(bits.size(), bits, 2));
                }
                count_hits(domain, frame);
                sampled = true;
            }
            if (sampled) ++samples_;
            pending_.clear();
            return;
        }
        bool sampled = false;
        for (auto& [clock, domain] : domains_) {
            const auto edge = pending_.find(clock);
            if (edge == pending_.end()) continue;
            if (edge->second != "0" && edge->second != "1")
                throw std::invalid_argument("VCD clock '" + clock + "' contains X/Z at timestamp " +
                                            std::to_string(timestamp));
            const auto previous = values_.find(clock);
            if (edge->second == "1" && previous != values_.end() && !previous->second.any()) {
                sample(domain, timestamp);
                sampled = true;
            }
        }
        if (sampled) ++samples_;
        for (const auto& [name, bits] : pending_) {
            if (bits.find_first_of("xz") != std::string::npos) values_.erase(name);
            else values_.insert_or_assign(name, q3a::lowering::PackedValue::parse_unsigned(bits.size(), bits, 2));
        }
        pending_.clear();
    }

    void sample(Domain& domain, std::uint64_t timestamp) {
        memory_.check();
        q3a::replay::Frame frame;
        for (const auto* equation : domain.history)
            frame.emplace(equation->target, state_.at(equation->target));
        for (const auto& name : domain.observed) {
            const auto value = values_.find(name);
            if (value == values_.end())
                throw std::invalid_argument("VCD value is missing or X/Z for '" + name +
                                            "' before sample at " + std::to_string(timestamp));
            frame.emplace(name, value->second);
        }
        for (const auto* equation : domain.derived)
            frame.emplace(equation->target, q3a::replay::evaluate_packed(equation->expression, frame));
        count_hits(domain, frame);
        // A domain only owns its own history. All domains at this timestamp
        // still read the same VCD data from before the clock changes.
        for (const auto* equation : domain.history)
            state_.at(equation->target) = q3a::replay::evaluate_packed(equation->expression, frame);
    }

    void count_hits(Domain& domain, const q3a::replay::Frame& frame) {
        memory_.check();
        for (const auto* target : domain.targets) {
            if (q3a::replay::evaluate_packed(target->antecedent.terms.front().predicate, frame).any())
                ++hits_.at(target->name);
        }
        ++domain.samples;
    }

    const q3a::lowering::TIRModule& model_;
    std::string scope_;
    const q3a::MemoryBudget& memory_;
    std::string timescale_;
    std::vector<std::string> names_;
    const q3a::lowering::EventStateBindings* events_;
    const q3a::lowering::EventMaskModel* witness_;
    std::map<std::string, Domain> domains_;
    const std::map<std::string, std::string>& instance_clocks_;
    std::map<std::string, const q3a::lowering::TIRSignal*> signals_;
    std::map<std::string, const q3a::lowering::TIREquation*> next_, combinational_;
    std::map<std::string, const q3a::lowering::PackedValue*> initial_;
    std::map<std::string, std::uint64_t> hits_;
    std::map<std::string, std::string> pending_;
    q3a::replay::Frame state_, values_;
    std::uint64_t samples_ = 0;
    std::uint64_t witness_frames_ = 0;
};

int product_simulation_coverage(int argc, const char* const* argv) {
    try {
        std::string scope;
        bool event_vcd = false;
        for (int i = 4; i < argc; ++i) {
            const std::string_view option = argv[i];
            if (option == "--scope" && scope.empty() && i + 1 < argc && *argv[i + 1])
                scope = argv[++i];
            else if (option == "--event-vcd" && !event_vcd)
                event_vcd = true;
            else
                throw std::invalid_argument("usage: coverage-sim PROJECT FILE.vcd [--scope PATH] [--event-vcd]");
        }
        ProofCommand control(true);
        control.console_control = install_console_control();
        const auto project = load_proof_project(std::filesystem::u8path(argv[2]), control);
        const auto memory = control.budget();
        q3a::lowering::EventStateBindings bindings;
        std::map<std::string, std::string> instance_clocks;
        const bool event_profile = project.profile_id == q3a::frontend::kEventMaskSynthesisProfile;
        if (event_vcd && !event_profile)
            throw std::invalid_argument("--event-vcd requires an Event Mask synthesis project");
        std::optional<q3a::lowering::EventMaskModel> witness;
        const auto raw_model = [&] {
            if (!event_profile) return lower_project_tir(project);
#ifdef Q3A_ENABLE_DEVELOPMENT_EVENT_MASK
            const auto checkpoint = [&memory] { memory.check(); };
            if (event_vcd) {
                witness.emplace(lower_event_project(project, true, checkpoint, std::nullopt, &instance_clocks));
                return q3a::lowering::TIRModule{};
            }
            return lower_event_coverage_source(project, bindings, instance_clocks, checkpoint);
#else
            throw std::invalid_argument("coverage-sim requires an Event Mask synthesis development build");
#endif
        }();
        const auto waveform = q3a::bundle::detail::windows_file_path(
            std::filesystem::absolute(std::filesystem::u8path(argv[3])));
        q3a::WriteLockedInput data(waveform);
        const auto sha = q3a::sha256_stream(data.stream());
        data.rewind();
        const auto& model = witness ? witness->transition : raw_model;
        if (scope.empty()) scope = model.name;
        SimulationCoverage score(model, scope, memory, instance_clocks,
                                 event_profile ? &bindings : nullptr, witness ? &*witness : nullptr);
        score.run(data.stream());
        return score.write(std::cout, sha, project.input_hash);
    } catch (ProofStop) {
        std::cerr << "Q3A_SIM_COVERAGE_CANCELLED\n";
        return 2;
    } catch (const std::exception& error) {
        std::cerr << "Q3A_SIM_COVERAGE_ERROR " << error.what() << '\n';
        return 2;
    }
}

struct CoverageSharedResult {
    std::string status = "UNKNOWN";
    std::filesystem::path bundle;
    std::filesystem::path cross_witness;
    bool boundary_incomplete = false;
};

struct CoverageSharedSearch {
    std::vector<CoverageSharedResult> results;
    std::size_t encoding_passes = 0;
    std::size_t feasibility_queries = 0;
    std::size_t goal_queries = 0;
    std::size_t satisfying_queries = 0;
    std::size_t replayed_bundles = 0;
};

static CoverageSharedSearch check_coverage_shared(const q3a::ProjectInput& project,
    const q3a::lowering::TIRModule& model, const std::filesystem::path& manifest,
    const std::filesystem::path& output, const std::vector<const q3a::lowering::TIRProperty*>& targets,
    std::uint64_t depth, std::uint64_t timeout_ms, std::uint64_t memory_mib) {
    using Status = q3a::sat::Status;
    CoverageSharedSearch search;
    search.results.resize(targets.size());
    ProofCommand control(true);
    control.engine = "bmc";
    control.timeout = std::chrono::milliseconds(timeout_ms);
    control.job_memory_mib = memory_mib;
    control.console_control = install_console_control();
    const auto mark_unfinished = [&](std::string_view status) {
        for (auto& result : search.results) {
            if (result.status == "UNKNOWN") result.status = status;
        }
    };
    const auto start_operation = [&] {
        control.started = ProofCommand::Clock::now();
        control.check_control(true);
    };
    try {
        const auto memory = control.budget();
        q3a::sat::Solver solver([&](std::uint64_t pending) { memory.check(pending); },
                               use_compact_bmc_clause_storage(depth));
        q3a::sat::TransitionCnfEncoder encoder(solver, model);
        start_operation();
        encoder.encode(depth, true, use_compact_bmc_frame_aliasing(depth));
        encoder.constrain_assumptions();
        ++search.encoding_passes;
        start_operation();
        ++search.feasibility_queries;
        const auto feasible = solver.solve_incremental().status;
        if (feasible != Status::Satisfiable) {
            mark_unfinished(feasible == Status::Unsatisfiable ? "INCONSISTENT_MODEL_OR_ASSUMPTIONS" : "RESOURCE_LIMIT");
            return search;
        }

        // Bound the size of each disjunction. A satisfying model may cover
        // several pending goals, while UNSAT disposes of the entire block.
        constexpr std::size_t group_size = 64;
        for (std::size_t first = 0; first < targets.size(); first += group_size) {
            const auto last = std::min(first + group_size, targets.size());
            start_operation();
            std::vector<q3a::sat::TransitionCnfEncoder::CoverQuery> queries;
            queries.reserve(last - first);
            std::vector<std::size_t> pending;
            for (std::size_t i = first; i < last; ++i) {
                queries.push_back(encoder.add_cover_hit(targets[i]->name));
                auto& result = search.results[i];
                result.boundary_incomplete = encoder.boundary_incomplete(queries.back());
                if (queries.back().hit_literals.empty()) result.status = "BOUNDED_COVER_MISS";
                else pending.push_back(i);
            }
            while (!pending.empty()) {
                start_operation();
                std::vector<q3a::sat::Literal> disjunction;
                for (auto index : pending) {
                    const auto& hits = queries[index - first].hit_literals;
                    disjunction.insert(disjunction.end(), hits.begin(), hits.end());
                }
                ++search.goal_queries;
                auto solved = solver.solve_with_temporary_clause(disjunction, {}, true);
                if (solved.status != Status::Satisfiable) {
                    for (auto index : pending) search.results[index].status =
                        solved.status == Status::Unsatisfiable ? "BOUNDED_COVER_MISS" : "RESOURCE_LIMIT";
                    break;
                }
                ++search.satisfying_queries;
                std::vector<q3a::replay::Frame> trace;
                if (!decode_bounded_frames(encoder, solved.assignment, trace))
                    throw std::runtime_error("shared BMC assignment left a signal bit unassigned");
                auto survivor = pending.begin();
                for (auto index : pending) {
                    const auto& query = queries[index - first];
                    const auto endpoint = bounded_candidate(query.hit_literals, query.hit_frames, solved.assignment);
                    if (!endpoint) {
                        *survivor++ = index;
                        continue;
                    }
                    ProofCommand archive(true);
                    archive.engine = "bmc";
                    archive.timeout = control.timeout;
                    archive.job_memory_mib = memory_mib;
                    archive.console_control = control.console_control;
                    const BoundedCoverWitness witness{trace, *endpoint};
                    const auto item = output / ("target-" + std::to_string(index + 1));
                    std::filesystem::create_directory(q3a::bundle::detail::windows_file_path(item));
                    bounded_check_project(project, manifest, targets[index]->name, depth,
                        {}, {}, item / "bundle", {}, archive, nullptr, &model, false, &witness);
                    search.results[index].status = archive.status;
                    search.results[index].bundle = std::move(archive.saved_bundle);
                    search.results[index].cross_witness = std::move(archive.cross_witness);
                    search.replayed_bundles += archive.status == "COVERED";
                }
                if (survivor == pending.end()) throw std::runtime_error("shared BMC model did not hit a queried bin");
                pending.erase(survivor, pending.end());
            }
        }
    } catch (ProofStop stop) {
        mark_unfinished(stop == ProofStop::Timeout ? "TIMEOUT" :
                        stop == ProofStop::ControlError ? "ENGINE_ERROR" : "CANCELLED");
    } catch (const q3a::MemoryBudgetExceeded&) {
        mark_unfinished("RESOURCE_LIMIT");
    } catch (const std::bad_alloc&) {
        mark_unfinished("RESOURCE_LIMIT");
    } catch (const std::exception& error) {
        std::cerr << "Q3A_SHARED_COVERAGE " << error.what() << '\n';
        mark_unfinished("ENGINE_ERROR");
    }
    return search;
}

// Run each target through the public proof path so witness replay, proof
// certificates, cancellation and output bundle validation stay in one place.
int product_coverage(int argc, const char* const* argv) {
    ProofCommand setup(true);
    try {
        std::string engine;
        std::filesystem::path output_dir;
        std::uint64_t depth = 0;
        std::uint64_t timeout_ms = 10000;
        std::uint64_t memory_mib = 0;
        std::string search = "canonical";
        std::set<std::string_view> seen;
        for (int index = 3; index < argc; index += 2) {
            const std::string_view option = argv[index];
            if (index + 1 >= argc || !seen.insert(option).second)
                throw std::invalid_argument("coverage options require a value and may appear once");
            const char* value = argv[index + 1];
            if (option == "--engine") engine = value;
            else if (option == "--output-dir") output_dir = std::filesystem::u8path(value);
            else if (option == "--frames" || option == "--max-depth") {
                if (!parse_limit(value, depth))
                    throw std::invalid_argument("invalid coverage depth");
            } else if (option == "--search") {
                search = value;
                if (search != "shared" && search != "canonical" && search != "incremental")
                    throw std::invalid_argument("coverage search must be canonical, shared or incremental");
            } else if (option == "--memory-mib") {
                if (!parse_limit(value, memory_mib) || memory_mib == 0 || memory_mib > 65536)
                    throw std::invalid_argument("coverage memory limit must be in 1..65536 MiB");
            } else if (option == "--timeout-ms") {
                if (!parse_limit(value, timeout_ms) || timeout_ms == 0 || timeout_ms > 86400000)
                    throw std::invalid_argument("coverage timeout must be in 1..86400000 ms per target");
            } else {
                throw std::invalid_argument("unknown coverage option: " + std::string(option));
            }
        }
        const bool bounded = engine == "bmc";
        if ((engine != "pdr" && !bounded) || output_dir.empty() ||
                (bounded && (depth > 10000 || !seen.count("--frames") || seen.count("--max-depth"))) ||
                (!bounded && (depth == 0 || depth > q3a::pdr::kMaximumDepth ||
                    !seen.count("--max-depth") || seen.count("--frames"))))
            throw std::invalid_argument("usage: coverage PROJECT --engine bmc --frames N | --engine pdr --max-depth N; both require --output-dir DIR");

        const auto manifest = std::filesystem::u8path(argv[2]);
        setup.job_memory_mib = memory_mib;
        const auto project = load_proof_project(manifest, setup);
        std::optional<q3a::lowering::EventMaskModel> event_model;
        const bool event_coverage = project.profile_id == q3a::frontend::kEventMaskSynthesisProfile;
        const bool share_search = search == "shared";
        if ((!bounded && seen.count("--search")) || (event_coverage && share_search) ||
                (!event_coverage && search == "incremental") ||
                (!event_coverage && !share_search && memory_mib != 0))
            throw std::invalid_argument("shared BMC is for product coverage; incremental BMC is for Event Mask coverage; "
                                        "memory limits require product shared BMC or Event Mask");
#ifdef Q3A_ENABLE_DEVELOPMENT_EVENT_MASK
        if (event_coverage) {
            const auto memory = setup.budget();
            event_model.emplace(lower_event_project(project, true, [&memory] { memory.check(); }));
        }
#else
        if (event_coverage) throw std::invalid_argument("coverage requires an Event Mask synthesis development build");
#endif
        const auto regular_model = event_coverage ? q3a::lowering::TIRModule{} : lower_project_tir(project);
        const auto& model = event_model ? event_model->transition : regular_model;
        static constexpr std::string_view prefix = "__q3a_coverage.";
        const auto is_target = [&](const auto& property) {
            return property.kind == "cover" && property.name.compare(0, prefix.size(), prefix) == 0;
        };
        if (std::none_of(model.properties.begin(), model.properties.end(), is_target))
            throw std::invalid_argument("no instantiated static coverage targets in the selected top");
        output_dir = std::filesystem::absolute(output_dir).lexically_normal();
        if (!std::filesystem::create_directory(q3a::bundle::detail::windows_file_path(output_dir)))
            throw std::invalid_argument("coverage output must be a new directory with an existing parent");

        CoverageSharedSearch shared;
        if (share_search) {
            std::vector<const q3a::lowering::TIRProperty*> active;
            for (const auto& property : model.properties) {
                if (is_target(property) && property.name.compare(prefix.size(), 9, "excluded.") != 0)
                    active.push_back(&property);
            }
            if (!active.empty())
                shared = check_coverage_shared(project, model, manifest, output_dir, active, depth, timeout_ms, memory_mib);
        }

        std::cout << "{\"schema_version\":1,\"metric\":\"FORMAL_REACHABILITY\",\"profile\":"
                  << q3a::bundle::json_string(model.semantic_profile)
                  << ",\"source_set_sha256\":" << q3a::bundle::json_string(project.input_hash)
                  << ",\"engine\":" << std::quoted(engine) << ",\"bound\":" << depth;
        if (share_search) {
            std::cout << ",\"search\":\"shared\",\"timeout_ms_per_query\":" << timeout_ms
                      << ",\"stats\":{\"shared_encodings\":" << shared.encoding_passes
                      << ",\"feasibility_queries\":" << shared.feasibility_queries
                      << ",\"goal_queries\":" << shared.goal_queries
                      << ",\"satisfying_queries\":" << shared.satisfying_queries
                      << ",\"replayed_bundles\":" << shared.replayed_bundles << '}';
            if (memory_mib != 0) std::cout << ",\"memory_limit_mib\":" << memory_mib;
        } else {
            std::cout << ",\"timeout_ms_per_target\":" << timeout_ms;
            if (event_model) {
                if (bounded) std::cout << ",\"search\":" << std::quoted(search);
                if (memory_mib != 0) std::cout << ",\"memory_limit_mib\":" << memory_mib;
            }
        }
        write_coverage_overlaps(std::cout, model);
        std::cout << ",\"assumptions\":[";
        const char* separator = "";
        for (const auto& property : model.properties) {
            if (property.kind != "assume") continue;
            std::cout << separator << q3a::bundle::json_string(property.name);
            separator = ",";
        }
        std::cout << "],\"targets\":[";
        separator = "";
        std::size_t index = 0;
        std::size_t eligible = 0;
        std::size_t hits = 0;
        std::size_t excluded = 0;
        std::size_t illegal_hits = 0;
        std::size_t unknown = 0;
        for (const auto& target : model.properties) {
            if (!is_target(target)) continue;
            const auto type_end = target.name.find('.', prefix.size());
            const auto type = target.name.substr(prefix.size(), type_end - prefix.size());
            const bool denominator = type == "hit" || type == "transition" || type == "cross";
            eligible += denominator;
            std::ostringstream proof;
            std::filesystem::path event_evidence;
            const char* status = "EXCLUDED";
            if (type == "excluded") {
                ++excluded;
            } else {
                std::string result;
                if (share_search) {
                    const auto& entry = shared.results.at(index++);
                    result = entry.status;
                    proof << "{\"status\":" << std::quoted(result)
                          << ",\"boundary_incomplete\":" << (entry.boundary_incomplete ? "true" : "false");
                    if (!entry.bundle.empty())
                        proof << ",\"bundle_dir\":" << q3a::bundle::json_string(entry.bundle.u8string());
                    if (!entry.cross_witness.empty())
                        proof << ",\"cross_witness\":" << q3a::bundle::json_string(entry.cross_witness.u8string());
                    proof << '}';
#ifdef Q3A_ENABLE_DEVELOPMENT_EVENT_MASK
                } else if (event_model) {
                    auto destination = output_dir / ("target-" + std::to_string(++index));
                    std::vector<std::string> options{argv[0], bounded ? "dev-check-events" : "dev-prove-events",
                        argv[2], "--timeout-ms", std::to_string(timeout_ms), "--property", target.name,
                        bounded ? "--frames" : "--max-depth", std::to_string(depth),
                        "--output-dir", destination.u8string()};
                    if (search == "incremental") options.insert(options.end(), {"--search", "incremental"});
                    if (memory_mib) options.insert(options.end(), {"--memory-mib", std::to_string(memory_mib)});
                    std::vector<const char*> arguments;
                    for (const auto& option : options) arguments.push_back(option.c_str());
                    development_events(static_cast<int>(arguments.size()), arguments.data(),
                        bounded ? DevelopmentEventMode::Check : DevelopmentEventMode::Prove,
                        proof, &result, &project, &*event_model);
                    if (result == "COVERED" || result == "UNREACHABLE" || result == "WITNESS_PENDING_ASSUMPTION")
                        event_evidence = std::move(destination);
#endif
                } else {
                    const auto item = output_dir / ("target-" + std::to_string(++index));
                    std::filesystem::create_directory(q3a::bundle::detail::windows_file_path(item));
                    std::vector<std::string> options{argv[0], "prove", argv[2], "--timeout-ms",
                        std::to_string(timeout_ms), "--engine", engine, "--property", target.name,
                        bounded ? "--frames" : "--max-depth", std::to_string(depth),
                        "--bundle-dir", (item / "bundle").u8string()};
                    if (!bounded)
                        options.insert(options.end(), {"--evidence-dir", (item / "certificate").u8string()});
                    std::vector<const char*> arguments;
                    for (const auto& option : options) arguments.push_back(option.c_str());
                    product_prove(static_cast<int>(arguments.size()), arguments.data(), proof, false, &project, 0, &result);
                }
                if (result == "COVERED") {
                    status = "HIT";
                    hits += denominator;
                    illegal_hits += type == "illegal";
                } else if (result == "BOUNDED_COVER_MISS" || result == "BOUNDED_COMPLETE") {
                    status = "UNREACHED_WITHIN_BOUND";
                } else if (result == "UNREACHABLE") {
                    status = "UNREACHABLE_PROVEN";
                } else {
                    status = "UNKNOWN";
                    ++unknown;
                }
            }
            std::cout << separator << "{\"property\":" << q3a::bundle::json_string(target.name)
                      << ",\"type\":" << q3a::bundle::json_string(type == "hit" ? "bin" : type)
                      << ",\"status\":" << std::quoted(status)
                      << ",\"counts_toward_denominator\":" << (denominator ? "true" : "false")
                      << ",\"source\":{\"file\":" << q3a::bundle::json_string(target.location.file)
                      << ",\"line\":" << target.location.line << ",\"column\":" << target.location.column << '}';
            if (event_model)
                std::cout << ",\"domain\":" << q3a::bundle::json_string(event_model->property_domains.at(target.name));
            if (!event_evidence.empty())
                std::cout << ",\"evidence_dir\":" << q3a::bundle::json_string(event_evidence.u8string());
            if (type != "excluded") std::cout << ",\"proof\":" << proof.str();
            std::cout << '}';
            separator = ",";
        }
        const int exit = unknown || illegal_hits ? 1 : 0;
        std::cout << "],\"totals\":{\"hits\":" << hits << ",\"eligible\":" << eligible
                  << ",\"excluded\":" << excluded << ",\"illegal_hits\":" << illegal_hits
                  << ",\"unknown\":" << unknown << "},\"exit_code\":" << exit << "}\n";
        return exit;
    } catch (const std::exception& error) {
        std::cerr << "Q3A_COVERAGE_ERROR " << error.what() << '\n';
        return 2;
    }
}
