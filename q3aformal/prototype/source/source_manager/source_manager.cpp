#include "source_manager.hpp"
#include "write_locked_input.hpp"
#include "../bundle/windows_file_path.hpp"
#include "../elaborator/elaborator.hpp"
#include "../frontend/preprocessor.hpp"
#include "../frontend/parser.hpp"
#include "../lowering/lowering.hpp"
#include "../lowering/event_mask_source.hpp"

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <deque>
#include <charconv>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace q3a {
namespace {

constexpr const char* kProfileId = "Q3A-P0-R0.9.1";
constexpr const char* kManifestHeader = "Q3AFORMAL_PROJECT";

bool is_identifier(const std::string& value) {
    if (value.empty()) {
        return false;
    }
    const auto first = static_cast<unsigned char>(value.front());
    if (!(std::isalpha(first) || value.front() == '_')) {
        return false;
    }
    return std::all_of(value.begin() + 1, value.end(), [](char ch) {
        const auto c = static_cast<unsigned char>(ch);
        return std::isalnum(c) || ch == '_' || ch == '$';
    });
}

std::filesystem::path relative_include_path(const std::string& text) {
    const auto path = std::filesystem::u8path(text);
    if (text.empty() || text.find(':') != std::string::npos || text.find('\0') != std::string::npos ||
        path.has_root_path() || std::any_of(path.begin(), path.end(), [](const auto& part) { return part == ".."; })) {
        throw std::invalid_argument("include path must be relative and may not contain '..'");
    }
    auto normalized = path.lexically_normal();
    if (normalized.filename().empty()) normalized = normalized.parent_path();
    return normalized;
}

std::filesystem::path relative_include_request(const std::string& text) {
    const auto path = std::filesystem::u8path(text);
    if (text.empty() || text.find(':') != std::string::npos || text.find('\0') != std::string::npos ||
        path.has_root_path()) {
        throw std::invalid_argument("include path must be relative");
    }
    return path.lexically_normal();
}

bool include_stays_in_root(const std::filesystem::path& base, const std::filesystem::path& include,
                           std::size_t external_root_count) {
    auto component = base.begin();
    if (external_root_count && component != base.end() && *component == "q3a_external") {
        ++component;
        if (component != base.end()) {
            const auto index = component->generic_u8string();
            std::size_t root = 0;
            const auto parsed = std::from_chars(index.data(), index.data() + index.size(), root);
            if (parsed.ec == std::errc{} && parsed.ptr == index.data() + index.size() &&
                index == std::to_string(root) && root < external_root_count) {
                ++component;
            } else {
                component = base.begin();
            }
        } else {
            component = base.begin();
        }
    }
    std::size_t depth = 0;
    for (; component != base.end(); ++component) {
        if (!component->empty() && *component != ".") ++depth;
    }
    for (const auto& part : include) {
        if (part == "..") {
            if (!depth) return false;
            --depth;
        } else if (!part.empty() && part != ".") {
            ++depth;
        }
    }
    return true;
}

std::string trim(const std::string& input) {
    const auto first = input.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        return {};
    }
    const auto last = input.find_last_not_of(" \t\r\n");
    return input.substr(first, last - first + 1);
}

[[noreturn]] void manifest_error(const std::filesystem::path& manifest,
                                 std::size_t line,
                                 const std::string& message) {
    throw std::runtime_error(manifest.filename().u8string() + ":" +
                             std::to_string(line) + ": " + message);
}

void ensure_no_extra(std::istringstream& stream,
                     const std::filesystem::path& manifest,
                     std::size_t line) {
    std::string extra;
    if (stream >> extra) {
        manifest_error(manifest, line, "unexpected trailing token: " + extra);
    }
}

void read_initial_directive(std::istringstream& row, ProjectInput& project,
                            const std::filesystem::path& manifest, std::size_t line) {
    std::string signal;
    std::string value;
    if (project.manifest_version != 2 || !(row >> signal >> value) ||
        !is_identifier(signal) || value.empty()) {
        manifest_error(manifest, line,
            "initial syntax is: initial STATE_SIGNAL VALUE (project version 2; VALUE is unsigned decimal, 0b..., or 0x...)");
    }
    ensure_no_extra(row, manifest, line);
    if (!project.initial_state_values.emplace(signal, value).second) {
        manifest_error(manifest, line, "duplicate initial state signal: " + signal);
    }
}

std::string reset_clock_domain(std::string name, const std::filesystem::path& manifest, std::size_t line) {
    bool falling = false;
    const auto separator = name.find(':');
    if (separator != std::string::npos) {
        const auto edge = name.substr(separator + 1);
        if (edge != "rise" && edge != "fall") manifest_error(manifest, line, "reset clock edge must be rise or fall");
        falling = edge == "fall";
        name.resize(separator);
    }
    for (std::size_t first = 0;;) {
        const auto last = name.find('.', first);
        if (!is_identifier(name.substr(first, last == std::string::npos ? last : last - first)))
            manifest_error(manifest, line, "invalid reset clock domain: " + name);
        if (last == std::string::npos) break;
        first = last + 1;
    }
    return falling ? "negedge " + name : name;
}

void read_reset_directive(std::istringstream& row, ProjectInput& project,
                          const std::filesystem::path& manifest, std::size_t line) {
    std::string signal, polarity, cycles_word, count;
    if (project.manifest_version != 2 || !(row >> signal >> polarity >> cycles_word >> count) ||
        !is_identifier(signal) || (polarity != "active_low" && polarity != "active_high") ||
        cycles_word != "cycles") {
        manifest_error(manifest, line,
            "reset syntax is: reset SIGNAL active_low|active_high cycles N [clock DOMAIN] (project version 2)");
    }
    std::string clock, clock_word;
    if (row >> clock_word) {
        if (clock_word != "clock" || !(row >> clock))
            manifest_error(manifest, line, "expected clock DOMAIN after reset cycle count");
        clock = reset_clock_domain(std::move(clock), manifest, line);
    }
    ensure_no_extra(row, manifest, line);
    unsigned cycles = 0;
    const auto parsed = std::from_chars(count.data(), count.data() + count.size(), cycles);
    if (parsed.ec != std::errc() || parsed.ptr != count.data() + count.size() || cycles == 0 || cycles > 32) {
        manifest_error(manifest, line, "reset cycles must be in 1..32");
    }
    if (!project.startup_resets.emplace(signal, StartupReset{polarity == "active_high", cycles, std::move(clock)}).second) {
        manifest_error(manifest, line, "duplicate reset signal: " + signal);
    }
}

void read_reset_step(std::istringstream& row, ProjectInput& project,
                     const std::filesystem::path& manifest, std::size_t line) {
    std::string domain;
    if (project.manifest_version != 2 || !(row >> domain) || project.startup_reset_steps.size() == 128)
        manifest_error(manifest, line, "reset_step requires a domain list or none, with up to 128 steps");
    std::set<std::string> domains;
    if (domain == "none") {
        ensure_no_extra(row, manifest, line);
    } else {
        do {
            if (!domains.insert(reset_clock_domain(std::move(domain), manifest, line)).second)
                manifest_error(manifest, line, "duplicate clock domain in reset_step");
        } while (row >> domain);
    }
    project.startup_reset_steps.emplace_back(domains.begin(), domains.end());
}

bool read_startup_directive(const std::string& directive, std::istringstream& row, ProjectInput& project,
                            const std::filesystem::path& manifest, std::size_t line) {
    if (directive == "initial") read_initial_directive(row, project, manifest, line);
    else if (directive == "reset") read_reset_directive(row, project, manifest, line);
    else if (directive == "reset_step") read_reset_step(row, project, manifest, line);
    else return false;
    return true;
}

template <class Project>
std::vector<frontend::SyntaxUnit> parse_sources(Project&& project, frontend::SyntaxProfile profile,
                                                const std::function<void()>& checkpoint = {}) {
    std::vector<frontend::SyntaxUnit> units;
    frontend::PackageTypeContext package_types;
    const bool v2 = project.manifest_version == 2;
    units.reserve(project.sources.size());
    std::vector<frontend::ParseDiagnostic> diagnostics;
    const auto collect = [&](const auto& load) {
        try {
            units.push_back(frontend::parse_source(load(), v2, profile, &package_types));
        } catch (const frontend::ParseError& error) {
            const auto& entries = error.diagnostics();
            const auto available = frontend::max_parse_diagnostics - diagnostics.size();
            diagnostics.insert(diagnostics.end(), entries.begin(),
                               entries.begin() + std::min(available, entries.size()));
        } catch (const frontend::LexError& error) {
            diagnostics.push_back({error.location(), error.what(), frontend::InputDiagnosticKind::Invalid, true});
        }
    };
    if (!project.preprocessed_units.empty()) {
        for (auto& tokens : project.preprocessed_units) {
            if (checkpoint) checkpoint();
            // A const project is available for later commands. Reopened snapshots own these tokens.
            collect([&]() -> decltype(auto) { return std::move(tokens); });
            if (diagnostics.size() == frontend::max_parse_diagnostics) break;
        }
    } else {
        frontend::Preprocessor preprocessor(project.macros);
        for (const auto& file : project.sources) {
            if (checkpoint) checkpoint();
            const std::string text(file.contents.begin(), file.contents.end());
            collect([&] {
                return v2 ? preprocessor.tokenize_unit(text, file.relative_path) :
                    frontend::tokenize(text, file.relative_path);
            });
            if (diagnostics.size() == frontend::max_parse_diagnostics) break;
        }
    }
    if (!diagnostics.empty()) throw frontend::ParseError(std::move(diagnostics));
    return units;
}

std::string canonical_input_text(const ProjectInput& project) {
    std::ostringstream canonical;
    canonical << "Q3A_INPUT_ID 1\n";
    const auto append_field = [&canonical](char tag, const std::string& value) {
        canonical << tag << value.size() << ':' << value << '\n';
    };
    const auto append_binding = [&](char tag, const std::string& name, const std::string& value) {
        canonical << tag << '\n';
        append_field('N', name);
        append_field('V', value);
    };
    append_field('P', project.profile_id);
    append_field('T', project.top_module);
    for (const auto& [signal, active_high] : project.initial_resets)
        append_binding('R', signal, active_high ? "active_high" : "active_low");
    for (const auto& [signal, value] : project.initial_state_values)
        append_binding('J', signal, value);
    for (const auto& [signal, reset] : project.startup_resets) {
        append_binding('K', signal, reset.active_high ? "active_high" : "active_low");
        append_field('L', std::to_string(reset.cycles));
        if (!reset.clock.empty()) append_field('E', reset.clock);
    }
    for (const auto& step : project.startup_reset_steps) {
        canonical << "U\n";
        for (const auto& domain : step) append_field('E', domain);
    }
    if (project.slice_startup_image) append_field('Y', "sliced-v1");
    for (const auto& [signal, clock] : project.input_domains)
        append_binding('C', signal, clock);
    for (const auto& [signal, value] : project.fixed_inputs)
        append_binding('Z', signal, value ? "1" : "0");
    for (const auto& memory : project.abstract_memories) append_field('M', memory);
    for (const auto& [name, value] : project.parameters) append_binding('A', name, value);
    for (const auto& [name, value] : project.macros) append_binding('D', name, value);
    for (const auto& path : project.include_dirs) append_field('I', path);
    const auto append_file = [&](char tag, const SourceFile& file) {
        canonical << tag << '\n';
        append_field('F', file.relative_path);
        append_field('H', file.sha256);
    };
    for (const auto& source : project.sources) append_file('S', source);
    for (const auto& header : project.headers) append_file('H', header);
    return canonical.str();
}

#ifdef _WIN32
using FileIdentity = std::pair<ULONGLONG, std::array<BYTE, 16>>;

std::optional<FileIdentity> file_identity(const WriteLockedInput& input) {
    FILE_ID_INFO info{};
    if (!GetFileInformationByHandleEx(reinterpret_cast<HANDLE>(input.native_handle()),
            FileIdInfo, &info, sizeof(info))) {
        return std::nullopt;
    }
    FileIdentity identity{info.VolumeSerialNumber, {}};
    std::copy_n(info.FileId.Identifier, identity.second.size(), identity.second.begin());
    return identity;
}
#else
using FileIdentity = std::pair<dev_t, ino_t>;

std::optional<FileIdentity> file_identity(const WriteLockedInput& input) {
    struct stat info {};
    if (fstat(static_cast<int>(input.native_handle()), &info) != 0) return std::nullopt;
    return FileIdentity{info.st_dev, info.st_ino};
}
#endif

std::vector<std::uint8_t> read_binary_file(std::istream& input, const std::string& display_path,
                                         std::size_t limit = std::numeric_limits<std::size_t>::max()) {
    input.seekg(0, std::ios::end);
    const auto end_position = input.tellg();
    if (end_position < 0) {
        throw std::runtime_error("cannot determine source file size: " +
                                 display_path);
    }
    const auto length = static_cast<std::streamoff>(end_position);
    if (static_cast<unsigned long long>(length) >
        static_cast<unsigned long long>(limit) ||
        static_cast<unsigned long long>(length) >
        static_cast<unsigned long long>(
            std::numeric_limits<std::streamsize>::max())) {
        throw std::runtime_error("source file is too large: " + display_path);
    }

    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(length));
    input.seekg(0, std::ios::beg);
    if (!bytes.empty()) {
        input.read(reinterpret_cast<char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
        if (!input) {
            throw std::runtime_error("cannot read source file: " +
                                     display_path);
        }
    }
    return bytes;
}

bool is_within_root(const std::filesystem::path& root,
                    const std::filesystem::path& candidate) {
    const auto relative = candidate.lexically_relative(root);
    if (relative.empty() || relative.is_absolute()) {
        return false;
    }
    return *relative.begin() != std::filesystem::path("..");
}

std::string relative_path_utf8(const std::filesystem::path& root,
                               const std::filesystem::path& candidate) {
    return candidate.lexically_relative(root).generic_u8string();
}

} // namespace

std::vector<frontend::SyntaxUnit> parse_project_sources(const ProjectInput& project, frontend::SyntaxProfile profile) {
    return parse_sources(project, profile);
}

std::vector<frontend::SyntaxUnit> parse_project_sources(const ProjectInput& project, frontend::SyntaxProfile profile,
                                                       const std::function<void()>& checkpoint) {
    return parse_sources(project, profile, checkpoint);
}

std::vector<frontend::SyntaxUnit> parse_project_sources(ProjectInput&& project, frontend::SyntaxProfile profile) {
    return parse_sources(std::move(project), profile);
}

void restore_initial_directives(ProjectInput& project, std::string_view manifest,
                                const std::filesystem::path& manifest_path) {
    std::istringstream input{std::string(manifest)};
    std::string line;
    std::size_t line_number = 0;
    while (std::getline(input, line)) {
        ++line_number;
        std::istringstream row(line);
        std::string directive;
        if (!(row >> directive)) continue;
        // Archived roots form a contiguous namespace. Some manifest declarations
        // can resolve inside the project, so their total is an upper bound.
        if (directive == "source_root" && project.manifest_version == 2) {
            ++project.external_source_root_count;
        }
        if (directive == "option" && project.manifest_version == 2) {
            std::string key, value;
            if (row >> key >> value && key == "startup_image" && value == "sliced-v1")
                project.slice_startup_image = true;
        }
        read_startup_directive(directive, row, project, manifest_path, line_number);
    }
}

namespace {

q3a::lowering::PackedValue parse_initial_packed_value(std::string text, std::size_t width) {
    unsigned base = 10;
    if (text.rfind("0x", 0) == 0 || text.rfind("0X", 0) == 0) {
        base = 16;
        text.erase(0, 2);
    } else if (text.rfind("0b", 0) == 0 || text.rfind("0B", 0) == 0) {
        base = 2;
        text.erase(0, 2);
    } else if (text.rfind("0o", 0) == 0 || text.rfind("0O", 0) == 0) {
        base = 8;
        text.erase(0, 2);
    }
    if (text.empty()) throw std::invalid_argument("initial value has no digits");
    return q3a::lowering::PackedValue::parse_unsigned(width, text, base);
}

void apply_startup_reset_constraints(lowering::TIRModule& model, const ProjectInput& project,
                                     const lowering::EventMaskModel* events, bool projected_startup) {
    if (project.startup_resets.empty()) return;
    const auto resolve_domain = [&](const std::string& domain) -> const std::string& {
        if (events) {
            const auto alias = events->clock_domain_aliases.find(domain);
            if (alias != events->clock_domain_aliases.end()) return alias->second;
        }
        return domain;
    };
    auto steps = project.startup_reset_steps;
    for (auto& step : steps) {
        for (auto& domain : step) domain = resolve_domain(domain);
        std::sort(step.begin(), step.end());
        step.erase(std::unique(step.begin(), step.end()), step.end());
    }
    if (model.clocks.size() != 1 ||
        (events ? (!frontend::is_event_mask_synthesis_profile(model.semantic_profile) || steps.empty()) :
            (model.semantic_profile != kProfileId && model.semantic_profile != frontend::kExpandedTwoStateProfile))) {
        throw std::invalid_argument("event-mask reset requires reset_step entries; product reset requires one clock");
    }
    const auto& source_signals = model.signals;
    const auto source_comb_count = model.combinational_equations.size();
    const auto& source_next = model.next_state_equations;
    std::map<std::string, const lowering::TIRSignal*> symbols;
    std::set<std::string> used;
    for (const auto& signal : source_signals) {
        symbols.emplace(signal.name, &signal);
        used.insert(signal.name);
    }
    unsigned cycles = 0;
    std::map<std::string, unsigned> edge_counts;
    if (events) {
        for (const auto& step : steps) {
            for (const auto& domain : step) {
                if (!events->edge_signals.count(domain))
                    throw std::invalid_argument("reset_step names an unknown clock domain: " + domain);
                ++edge_counts[domain];
            }
        }
    }
    std::map<std::string, bool> pre_reset_levels;
    for (const auto& [name, reset] : project.startup_resets) {
        const auto found = symbols.find(name);
        if (found == symbols.end() || found->second->role != "input" ||
            found->second->width != 1 || name == model.clocks.front() ||
            (events && (events->clock_history.count(name) ||
                std::any_of(events->edge_signals.begin(), events->edge_signals.end(),
                    [&](const auto& domain) { return name == domain.second; })))) {
            throw std::invalid_argument("reset must name a one-bit data input other than the clock: " + name);
        }
        if (events) {
            if (reset.clock.empty() || edge_counts[resolve_domain(reset.clock)] < reset.cycles) {
                throw std::invalid_argument("startup schedule lacks the required edges for reset input: " + name);
            }
            for (const auto& [state, controls] : events->async_resets) {
                (void)state;
                for (const auto& reset_source : controls) {
                    if (reset_source.signal != name) continue;
                    if (reset.active_high != reset_source.active_high)
                        throw std::invalid_argument("startup reset polarity disagrees with RTL: " + name);
                    pre_reset_levels.emplace("__q3a_reset_previous_" + name, !reset.active_high);
                }
            }
        } else if (!reset.clock.empty()) {
            throw std::invalid_argument("clock DOMAIN on reset is only available in the event-mask profile");
        }
        cycles = std::max(cycles, reset.cycles);
    }
    if (events) cycles = static_cast<unsigned>(steps.size());
    edge_counts.clear();

    // Represent the exact image of the reset sequence. Fresh input values
    // witness the pre-reset state and the unspecified inputs at each edge.
    // The equalities are enforced only in the initial proof frame.
    std::vector<lowering::TIRSignal> startup_signals;
    std::size_t next_name = 0;
    const auto add_signal = [&](const lowering::TIRSignal& shape, const char* role) {
        const auto name = "__q3a_startup_reset_" + std::to_string(next_name++);
        if (!used.insert(name).second)
            throw std::invalid_argument("startup reset generated signal conflicts with RTL: " + name);
        startup_signals.emplace_back(name, shape.width, shape.is_signed, role, shape.location);
        return name;
    };
    const auto drive_level = [&](const std::string& name, const lowering::TIRSignal& shape, bool value) {
        model.combinational_equations.push_back({name, 1,
            {"constant", value ? "1" : "0", 1, shape.is_signed, shape.location, {}}, shape.location});
    };
    const auto add_predicate = [&](lowering::TypedExpression value) {
        const auto location = value.location;
        const auto name = add_signal({"", 1, false, "initial_predicate", location}, "initial_predicate");
        model.combinational_equations.push_back({name, 1, std::move(value), location});
        model.initial_values.emplace_back(name, 1, location);
    };
    std::map<std::string, std::size_t> drivers;
    for (std::size_t index = 0; index < source_comb_count; ++index)
        drivers.emplace(model.combinational_equations[index].target, index);
    std::map<std::string, std::string> previous_state;
    auto previous_levels = pre_reset_levels;
    std::map<std::string_view, const lowering::TIRInitialValue*> declarations;
    for (const auto& initial : model.initial_values) {
        if (initial.from_declaration) declarations.emplace(initial.signal, &initial);
    }
    for (const auto& equation : source_next) {
        const auto& signal = *symbols.at(equation.target);
        if (signal.role != "state") continue;
        const auto declaration = declarations.find(signal.name);
        const auto level = pre_reset_levels.find(signal.name);
        const bool constant = level != pre_reset_levels.end() || declaration != declarations.end();
        const auto copy = add_signal(signal, constant ? "internal" : "input");
        previous_state.emplace(signal.name, copy);
        if (level != pre_reset_levels.end()) {
            drive_level(copy, signal, level->second);
        } else if (declaration != declarations.end()) {
            const auto& initial = *declaration->second;
            model.combinational_equations.push_back({copy, signal.width,
                {"literal", elaboration::packed_literal_text(initial.value, signal.is_signed), signal.width,
                 signal.is_signed, initial.location, {}}, initial.location});
            if (signal.width == 1) previous_levels.emplace(signal.name, initial.value.bit(0));
        }
    }
    // Declaration initializers take effect before the scheduled reset image.
    // The visible first sample observes the resulting post-reset state.
    model.initial_values.erase(std::remove_if(model.initial_values.begin(), model.initial_values.end(),
        [](const auto& initial) { return initial.from_declaration; }), model.initial_values.end());
    if (previous_state.empty() && !projected_startup)
        throw std::invalid_argument("reset requires clocked RTL state");

    for (unsigned cycle = 0; cycle < cycles; ++cycle) {
        auto names = previous_state;
        auto levels = previous_levels;
        for (const auto& signal : source_signals) {
            if (names.count(signal.name)) continue;
            const auto reset = project.startup_resets.find(signal.name);
            const bool is_reset = reset != project.startup_resets.end();
            const bool is_clock = !events && signal.name == model.clocks.front();
            if (project.slice_startup_image && drivers.count(signal.name) && !is_reset && !is_clock) continue;
            const auto copy = add_signal(signal, is_reset || is_clock || drivers.count(signal.name) ? "internal" : "input");
            names.emplace(signal.name, copy);
            if (is_reset || is_clock) {
                const bool level = is_clock || (((events ? edge_counts[resolve_domain(reset->second.clock)] : cycle) <
                    reset->second.cycles) == reset->second.active_high);
                drive_level(copy, signal, level);
                levels.emplace(signal.name, level);
            }
        }
        if (project.slice_startup_image) {
            for (const auto& [domain, edge] : events->edge_signals)
                levels.emplace(edge, std::binary_search(steps[cycle].begin(), steps[cycle].end(), domain));
        }
        std::map<std::string, std::optional<bool>> computed_levels;
        const auto truth = [&](const auto& self, const lowering::TypedExpression& expression) -> std::optional<bool> {
            if (expression.width != 1) return std::nullopt;
            if (expression.kind == "constant" || expression.kind == "literal") {
                if (expression.value == "0" || expression.value == "'0" || expression.value == "1'b0") return false;
                if (expression.value == "1" || expression.value == "'1" || expression.value == "1'b1") return true;
            }
            if (expression.kind == "signal") {
                if (const auto known = levels.find(expression.value); known != levels.end()) return known->second;
                const auto driver = drivers.find(expression.value);
                if (driver == drivers.end()) return std::nullopt;
                auto [memo, inserted] = computed_levels.try_emplace(expression.value);
                if (inserted) memo->second = self(self, model.combinational_equations[driver->second].expression);
                return memo->second;
            }
            if (expression.kind == "assignment_resize") return self(self, expression.operands.front());
            if (expression.kind == "unary" && (expression.value == "!" || expression.value == "~")) {
                if (const auto operand = self(self, expression.operands.front())) return !*operand;
            }
            if (expression.kind == "conditional") {
                if (const auto guard = self(self, expression.operands.front()))
                    return self(self, expression.operands[*guard ? 1 : 2]);
            }
            if (expression.kind == "binary" && (expression.value == "&&" || expression.value == "||")) {
                const auto left = self(self, expression.operands[0]);
                const auto right = self(self, expression.operands[1]);
                const bool controlling = expression.value == "||";
                if (left == controlling || right == controlling) return controlling;
                if (left && right) return !controlling;
            }
            return std::nullopt;
        };
        // Stage compact definitions separately so recursive driver visits
        // cannot invalidate references into the original equation vector.
        std::vector<lowering::TIREquation> sliced;
        const auto specialize = [&](const auto& self, const lowering::TypedExpression& expression)
                -> lowering::TypedExpression {
            if (expression.kind == "conditional") {
                if (const auto guard = truth(truth, expression.operands.front())) {
                    auto selected = self(self, expression.operands[*guard ? 1 : 2]);
                    if (selected.width != expression.width || selected.is_signed != expression.is_signed)
                        return {"assignment_resize", "", expression.width, expression.is_signed,
                            expression.location, {std::move(selected)}};
                    return selected;
                }
            }
            if (expression.kind == "signal") {
                if (const auto value = truth(truth, expression))
                    return {"constant", *value ? "1" : "0", 1, expression.is_signed, expression.location, {}};
            }
            lowering::TypedExpression copy{expression.kind, expression.value, expression.width,
                expression.is_signed, expression.location, {}, expression.enum_type, expression.module_capture};
            if (expression.kind == "signal" || expression.kind == "history_ref") {
                auto name = names.find(expression.value);
                if (name == names.end()) {
                    const auto& driver = model.combinational_equations[drivers.at(expression.value)];
                    const auto generated = add_signal(*symbols.at(expression.value), "internal");
                    name = names.emplace(expression.value, generated).first;
                    sliced.push_back({generated, driver.target_width, self(self, driver.expression), driver.location});
                }
                copy.value = name->second;
            }
            copy.operands.reserve(expression.operands.size());
            for (const auto& operand : expression.operands) copy.operands.push_back(self(self, operand));
            return copy;
        };
        const auto remap = [&](const auto& self, lowering::TypedExpression& expression) -> void {
            if (expression.kind == "signal" || expression.kind == "history_ref")
                expression.value = names.at(expression.value);
            for (auto& operand : expression.operands) self(self, operand);
        };
        const auto emit = [&](const lowering::TIREquation& equation, const std::string& target) {
            auto copy = equation;
            copy.target = target;
            remap(remap, copy.expression);
            model.combinational_equations.push_back(std::move(copy));
        };
        // The generated equations can reallocate the vector. Copy just the
        // source equation being emitted, then reacquire the next by index.
        for (std::size_t index = 0; !project.slice_startup_image && index < source_comb_count; ++index) {
            const auto& equation = model.combinational_equations[index];
            emit(equation, names.at(equation.target));
        }
        if (events) {
            const auto& step = steps[cycle];
            for (const auto& [domain, edge] : events->edge_signals) {
                const auto& shape = *symbols.at(edge);
                const bool active = std::binary_search(step.begin(), step.end(), domain);
                // Keep the actual event equations in the startup predicates.
                // Only the data-path copies may assume these predicates hold.
                if (project.slice_startup_image && !names.count(edge)) {
                    const auto& driver = model.combinational_equations[drivers.at(edge)];
                    const auto generated = add_signal(shape, "internal");
                    names.emplace(edge, generated);
                    sliced.push_back({generated, shape.width, specialize(specialize, driver.expression), shape.location});
                }
                lowering::TypedExpression value{"signal", names.at(edge), 1, false, shape.location, {}};
                if (!active) value = {"unary", "!", 1, false, shape.location, {std::move(value)}};
                add_predicate(std::move(value));
                if (active) ++edge_counts[domain];
            }
        }
        previous_levels.clear();
        for (const auto& equation : source_next) {
            const auto state = previous_state.find(equation.target);
            if (state == previous_state.end()) continue;
            state->second = add_signal(*symbols.at(equation.target), "internal");
            if (project.slice_startup_image) {
                if (const auto known = truth(truth, equation.expression)) previous_levels.emplace(equation.target, *known);
                sliced.push_back({state->second, equation.target_width,
                    specialize(specialize, equation.expression), equation.location});
            } else {
                emit(equation, state->second);
            }
        }
        model.combinational_equations.insert(model.combinational_equations.end(),
            std::make_move_iterator(sliced.begin()), std::make_move_iterator(sliced.end()));
    }

    for (const auto& [name, post_reset] : previous_state) {
        const auto& state = *symbols.at(name);
        add_predicate({"binary", "==", 1, false, state.location, {
                {"signal", name, state.width, state.is_signed, state.location, {}},
                {"signal", post_reset, state.width, state.is_signed, state.location, {}}}});
    }
    model.signals.insert(model.signals.end(),
        std::make_move_iterator(startup_signals.begin()), std::make_move_iterator(startup_signals.end()));
}

} // namespace

void apply_initial_state_constraints(q3a::lowering::TIRModule& model,
                                     const q3a::ProjectInput& project, const lowering::EventMaskModel* events,
                                     bool projected_startup) {
    apply_startup_reset_constraints(model, project, events, projected_startup);
    for (const auto& [name, text] : project.initial_state_values) {
        const auto signal = std::find_if(model.signals.begin(), model.signals.end(),
            [&](const auto& candidate) { return candidate.name == name; });
        const auto state = std::find_if(model.next_state_equations.begin(), model.next_state_equations.end(),
            [&](const auto& equation) { return equation.target == name; });
        if (signal == model.signals.end() || state == model.next_state_equations.end() ||
            signal->width != state->target_width) {
            throw std::invalid_argument("initial directive must name a sequential state signal: " + name);
        }
        if (std::any_of(model.initial_values.begin(), model.initial_values.end(),
                [&](const auto& item) { return item.signal == name; })) {
            throw std::invalid_argument("initial value conflicts with another frame-zero constraint: " + name);
        }
        try {
            model.initial_values.emplace_back(name,
                parse_initial_packed_value(text, static_cast<std::size_t>(signal->width)), signal->location);
        } catch (const std::exception& error) {
            throw std::invalid_argument("initial value for '" + name + "' is invalid for width " +
                std::to_string(signal->width) + ": " + error.what());
        }
    }
}

std::string source_set_sha256(const ProjectInput& project) {
    return sha256_hex(canonical_input_text(project));
}

namespace {

using LibraryReader = std::function<std::optional<SourceFile>(const std::string&)>;

void preprocess_project_sources(ProjectInput& project, const HeaderReader& read_header,
                                const std::function<void()>& checkpoint,
                                std::vector<std::vector<frontend::MacroExpansion>>* expansion_map,
                                const LibraryReader& read_library) {
    if (project.manifest_version != 2) {
        if (expansion_map) throw std::invalid_argument("preprocessing diagnostics require manifest version 2");
        return;
    }
    constexpr std::string_view directive = "`include";
    const bool needs_resolution = std::any_of(project.sources.begin(), project.sources.end(), [&](const auto& source) {
        if (checkpoint) checkpoint();
        return std::search(source.contents.begin(), source.contents.end(), directive.begin(), directive.end()) !=
            source.contents.end();
    });
    if (!needs_resolution && !expansion_map && !read_library) return;
    std::map<std::string, std::size_t> header_indexes;
    const auto resolve = [&](const frontend::SourceLocation& at, const std::string& requested)
        -> std::optional<frontend::Preprocessor::Include> {
        try {
            const auto relative = relative_include_request(requested);
            std::vector<std::filesystem::path> roots{std::filesystem::u8path(at.file).parent_path()};
            for (const auto& configured : project.include_dirs) roots.push_back(relative_include_path(configured));
            bool escaped_root = false;
            for (const auto& root : roots) {
                if (checkpoint) checkpoint();
                if (!include_stays_in_root(root, relative, project.external_source_root_count)) {
                    escaped_root = true;
                    continue;
                }
                const auto key = (root / relative).lexically_normal().generic_u8string();
                auto found = header_indexes.find(key);
                if (found == header_indexes.end()) {
                    const auto listed = std::find_if(project.sources.begin(), project.sources.end(),
                        [&](const auto& file) { return file.relative_path == key; });
                    auto bytes = listed != project.sources.end()
                        ? std::optional<std::vector<std::uint8_t>>(listed->contents) : read_header(key);
                    if (!bytes) continue;
                    const auto digest = sha256_hex(*bytes);
                    found = header_indexes.emplace(key, project.headers.size()).first;
                    project.headers.push_back({key, std::move(*bytes), digest});
                }
                const auto& resolved = project.headers[found->second];
                return frontend::Preprocessor::Include{resolved.relative_path,
                    std::string(resolved.contents.begin(), resolved.contents.end())};
            }
            if (escaped_root) throw std::invalid_argument("include path crosses its source root: " + requested);
            return std::nullopt;
        } catch (const std::invalid_argument& error) {
            throw frontend::ParseError(at, error.what());
        } catch (const std::runtime_error& error) {
            throw frontend::ParseError(at, error.what());
        }
    };
    frontend::Preprocessor preprocessor(project.macros, resolve);
    const auto tokenize = [&](const SourceFile& source) {
        if (checkpoint) checkpoint();
        const std::string contents(source.contents.begin(), source.contents.end());
        if (expansion_map) {
            auto unit = preprocessor.tokenize_unit_with_expansions(contents, source.relative_path);
            project.preprocessed_units.push_back(std::move(unit.tokens));
            expansion_map->push_back(std::move(unit.expansions));
        } else {
            project.preprocessed_units.push_back(preprocessor.tokenize_unit(contents, source.relative_path));
        }
    };
    for (const auto& source : project.sources) tokenize(source);
    if (!read_library) return;

    // Parse in compilation order so library files inherit the same macros and
    // package declarations that the final frontend pass will see.
    frontend::PackageTypeContext package_types;
    const auto profile = frontend::project_syntax_profile(project.profile_id).value();
    std::set<std::string> defined_modules;
    std::set<std::string> requested_modules;
    std::vector<std::string> references;
    const auto reference = [&](const std::string& name) {
        if (requested_modules.insert(name).second) references.push_back(name);
    };
    const auto add_generate_refs = [&](const auto& self, const std::vector<frontend::GenerateSyntax>& items) -> void {
        for (const auto& item : items) {
            if (item.instance) reference(item.instance->module_type);
            self(self, item.body);
            self(self, item.else_body);
        }
    };
    const auto parse_dependencies = [&](const std::vector<frontend::Token>& tokens) {
        if (checkpoint) checkpoint();
        const auto unit = frontend::parse_source(tokens, true, profile, &package_types);
        for (const auto& module : unit.modules) {
            defined_modules.insert(module.name);
            for (const auto& instance : module.instances) reference(instance.module_type);
            add_generate_refs(add_generate_refs, module.generate_items);
        }
        for (const auto& bind : unit.binds) {
            if (!bind.hierarchical) reference(bind.target);
            reference(bind.instance.module_type);
        }
    };
    reference(project.top_module);
    for (const auto& tokens : project.preprocessed_units) parse_dependencies(tokens);
    for (std::size_t i = 0; i < references.size(); ++i) {
        if (checkpoint) checkpoint();
        const auto module = references[i];
        if (defined_modules.count(module)) continue;
        auto source = read_library(module);
        if (!source) continue;
        project.sources.push_back(std::move(*source));
        tokenize(project.sources.back());
        parse_dependencies(project.preprocessed_units.back());
        if (!defined_modules.count(module)) {
            throw std::runtime_error("library source '" + project.sources.back().relative_path +
                "' does not define requested module '" + module + "'");
        }
    }
}

struct ManifestRow {
    std::filesystem::path file;
    std::size_t line;
    std::string text;
};

struct FilelistToken {
    std::size_t line;
    std::string value;
    std::vector<std::size_t> unquoted_pluses;
};

std::vector<FilelistToken> tokenize_filelist(std::string_view input, const std::filesystem::path& file,
                                           std::size_t token_limit) {
    std::vector<FilelistToken> tokens;
    std::size_t line = 1;
    std::size_t token_line = 1;
    bool quoted = false;
    std::string token;
    std::vector<std::size_t> unquoted_pluses;
    const auto flush = [&] {
        if (token.empty()) return;
        if (tokens.size() == token_limit) manifest_error(file, token_line, "combined filelist token limit exceeded");
        tokens.push_back({token_line, std::move(token), std::move(unquoted_pluses)});
        token.clear();
        unquoted_pluses.clear();
    };
    std::size_t i = input.substr(0, 3) == "\xef\xbb\xbf" ? 3 : 0;
    for (; i < input.size(); ++i) {
        const auto c = input[i];
        if (c == '\0') manifest_error(file, line, "filelist contains a NUL byte");
        if (!quoted && ((c == '#' && token.empty()) || input.substr(i, 2) == "//")) {
            flush();
            while (i < input.size() && input[i] != '\n') ++i;
            ++line;
            continue;
        }
        if (!quoted && input.substr(i, 2) == "/*") {
            flush();
            const auto end = input.find("*/", i + 2);
            if (end == std::string_view::npos) manifest_error(file, line, "unterminated filelist comment");
            line += std::count(input.begin() + i, input.begin() + end, '\n');
            i = end + 1;
            continue;
        }
        if (c == '\n' && quoted) manifest_error(file, token_line, "unterminated filelist quote");
        if (!quoted && std::isspace(static_cast<unsigned char>(c))) {
            flush();
            if (c == '\n') ++line;
            continue;
        }
        if (token.empty() && !quoted) token_line = line;
        if (c == '\\' && i + 1 < input.size() && input[i + 1] == '"') {
            token.push_back(input[++i]);
        } else if (c == '"') {
            quoted = !quoted;
        } else {
            if (c == '+' && !quoted) unquoted_pluses.push_back(token.size());
            token.push_back(c);
        }
    }
    if (quoted) manifest_error(file, token_line, "unterminated filelist quote");
    flush();
    return tokens;
}

} // namespace

void preprocess_project_includes(ProjectInput& project, const HeaderReader& read_header,
                                 const std::function<void()>& checkpoint,
                                 std::vector<std::vector<frontend::MacroExpansion>>* expansion_map) {
    preprocess_project_sources(project, read_header, checkpoint, expansion_map, {});
}

ProjectInput SourceManager::load(const std::filesystem::path& manifest_path,
                                 const std::function<void()>& checkpoint,
                                 std::vector<std::vector<frontend::MacroExpansion>>* expansion_map) {
    if (checkpoint) checkpoint();
    std::error_code error;
    const auto canonical_manifest =
        std::filesystem::canonical(manifest_path, error);
    if (error) {
        throw std::runtime_error("cannot resolve manifest: " +
                                 manifest_path.u8string() + " (" +
                                 error.message() + ")");
    }

    const auto project_root = canonical_manifest.parent_path();
    struct AllowedSourceRoot {
        std::filesystem::path physical;
        std::string virtual_prefix;
    };
    std::vector<AllowedSourceRoot> allowed_source_roots;
    WriteLockedInput manifest_file(bundle::detail::windows_file_path(canonical_manifest));
    auto& manifest = manifest_file.stream();
    ProjectInput project;
    project.manifest_sha256 = sha256_stream(manifest);
    manifest_file.rewind();
    project.profile_id = kProfileId;
    std::vector<std::filesystem::path> canonical_sources;
    std::vector<std::filesystem::path> sources_without_id;
    std::set<FileIdentity> source_ids;
    std::set<std::string> seen_relative_paths;
    std::set<std::string> seen_options;
    std::vector<std::filesystem::path> library_dirs;
    std::vector<std::string> library_extensions;
    bool header_seen = false;
    bool top_seen = false;
    bool source_seen = false;
    std::size_t line_number = 0;
    std::string line;

    std::deque<ManifestRow> expanded;
    std::set<std::filesystem::path> active_lists;
    std::map<std::string, std::string> recorded_lists;
    constexpr std::size_t filelist_token_limit = 65536;
    std::size_t total_filelist_tokens = 0;
    std::size_t total_filelist_rows = 0;
    std::size_t total_filelist_bytes = 0;
    const auto path_operand = [&](const std::string& value, const std::filesystem::path& file, std::size_t row) {
        const auto path = std::filesystem::u8path(value);
        if (value.empty() || path.has_root_path() || value.find(':') != std::string::npos ||
            value.find('\0') != std::string::npos || value.find('$') != std::string::npos)
            manifest_error(file, row, "filelist paths must be relative and explicit");
        return path;
    };
    const auto virtual_path = [&](const std::filesystem::path& resolved,
                                  const std::filesystem::path& file, std::size_t row) {
        if (is_within_root(project_root, resolved)) return relative_path_utf8(project_root, resolved);
        for (const auto& root : allowed_source_roots) {
            if (is_within_root(root.physical, resolved))
                return root.virtual_prefix + "/" + relative_path_utf8(root.physical, resolved);
        }
        manifest_error(file, row, "filelist path resolves outside the project root and declared source_root directories");
    };
    const auto resolve = [&](const std::filesystem::path& path, const std::filesystem::path& file, std::size_t row) {
        std::error_code failure;
        const auto result = std::filesystem::canonical(path, failure);
        if (failure) manifest_error(file, row, "cannot resolve filelist path '" + path.filename().u8string() + "'");
        return result;
    };
    const auto read_source = [&](const std::filesystem::path& resolved, std::string relative,
                                 const std::filesystem::path& file, std::size_t row, const std::string& display) {
        if (!seen_relative_paths.insert(relative).second)
            manifest_error(file, row, "duplicate source path: " + display);
        WriteLockedInput input(bundle::detail::windows_file_path(resolved));
        const auto id = file_identity(input);
        // Filesystems without FileIdInfo retain the path-based alias check.
        const auto& compare_paths = id ? sources_without_id : canonical_sources;
        if ((id && !source_ids.insert(*id).second) ||
            std::any_of(compare_paths.begin(), compare_paths.end(), [&](const auto& previous) {
                if (checkpoint) checkpoint();
                std::error_code alias_error;
                return std::filesystem::equivalent(previous, resolved, alias_error) && !alias_error;
            })) {
            manifest_error(file, row, "source aliases an already listed file: " + display);
        }
        if (!id) sources_without_id.push_back(resolved);
        auto contents = read_binary_file(input.stream(), relative);
        const auto digest = sha256_hex(contents);
        canonical_sources.push_back(resolved);
        return SourceFile{std::move(relative), std::move(contents), digest};
    };
    const auto expand_filelist = [&](const auto& self, const std::filesystem::path& requested, bool relative_to_list,
                                     const std::filesystem::path& parent, std::size_t parent_line) -> void {
        const auto file = resolve(requested, parent, parent_line);
        const auto archived = virtual_path(file, parent, parent_line);
        if (active_lists.count(file)) manifest_error(parent, parent_line, "cyclic filelist reference: " + archived);
        if (active_lists.size() == 32) manifest_error(parent, parent_line, "filelist nesting exceeds 32");
        std::error_code size_error;
        const auto size = std::filesystem::file_size(file, size_error);
        // Bound the combined input before loading it or queuing expanded rows.
        constexpr std::size_t filelist_limit = 4 * 1024 * 1024;
        if (size_error || size > filelist_limit - total_filelist_bytes)
            manifest_error(parent, parent_line, "filelist is unreadable or exceeds the combined filelist size limit");
        WriteLockedInput input(bundle::detail::windows_file_path(file));
        auto contents = read_binary_file(input.stream(), archived, filelist_limit - total_filelist_bytes);
        total_filelist_bytes += contents.size();
        const std::string text(contents.begin(), contents.end());
        const auto tokens = tokenize_filelist(text, file, filelist_token_limit - total_filelist_tokens);
        total_filelist_tokens += tokens.size();
        const auto digest = sha256_hex(contents);
        const auto [entry, inserted] = recorded_lists.emplace(archived, digest);
        if (inserted) {
            project.filelists.push_back({archived, std::move(contents), digest});
        } else if (entry->second != digest) {
            manifest_error(parent, parent_line, "filelist changed while loading the project: " + archived);
        }
        active_lists.insert(file);
        const auto base = relative_to_list ? file.parent_path() : project_root;
        for (std::size_t i = 0; i < tokens.size(); ++i) {
            if (checkpoint) checkpoint();
            const auto& token = tokens[i];
            const auto append = [&](const std::string& directive, const std::string& value, bool quote) {
                if (total_filelist_rows == filelist_token_limit)
                    manifest_error(file, token.line, "combined filelist directive limit exceeded");
                ++total_filelist_rows;
                std::ostringstream row;
                row << directive << ' ';
                if (quote) row << std::quoted(value);
                else row << value;
                expanded.push_back({file, token.line, row.str()});
            };
            if (token.value == "-f" || token.value == "-F") {
                if (i + 1 == tokens.size()) manifest_error(file, token.line, "filelist option requires a path");
                const auto& operand = tokens[++i];
                const auto relative = path_operand(operand.value, file, operand.line);
                const bool nested_relative = token.value == "-F";
                self(self, base / relative, nested_relative, file, token.line);
            } else if (token.value == "-y") {
                if (i + 1 == tokens.size()) manifest_error(file, token.line, "-y requires a library directory");
                const auto& operand = tokens[++i];
                const auto path = resolve(base / path_operand(operand.value, file, operand.line), file, operand.line);
                virtual_path(path, file, operand.line);
                if (!std::filesystem::is_directory(path))
                    manifest_error(file, operand.line, "-y library path must be a directory");
                if (std::find(library_dirs.begin(), library_dirs.end(), path) == library_dirs.end())
                    library_dirs.push_back(path);
            } else if (token.value.compare(0, 8, "+incdir+") == 0 || token.value.compare(0, 8, "+define+") == 0 ||
                       token.value.compare(0, 8, "+libext+") == 0) {
                const bool include = token.value.compare(0, 8, "+incdir+") == 0;
                const bool extension = token.value.compare(0, 8, "+libext+") == 0;
                auto begin = std::size_t{8};
                auto separator = std::lower_bound(token.unquoted_pluses.begin(), token.unquoted_pluses.end(), begin);
                for (;;) {
                    const auto end = separator == token.unquoted_pluses.end() ? std::string::npos : *separator++;
                    const auto value = token.value.substr(begin, end == std::string::npos ? end : end - begin);
                    if (value.empty()) manifest_error(file, token.line, "empty filelist option value");
                    if (extension) {
                        if (value.size() < 2 || value.front() != '.' ||
                            !std::all_of(value.begin() + 1, value.end(), [](unsigned char ch) {
                                return std::isalnum(ch) || ch == '_';
                            })) {
                            manifest_error(file, token.line, "invalid +libext filename suffix");
                        }
                        if (std::find(library_extensions.begin(), library_extensions.end(), value) ==
                            library_extensions.end()) library_extensions.push_back(value);
                    } else if (include) {
                        const auto path = resolve(base / path_operand(value, file, token.line), file, token.line);
                        if (!std::filesystem::is_directory(path))
                            manifest_error(file, token.line, "filelist include path must be a directory");
                        append("include_dir", virtual_path(path, file, token.line), true);
                    } else {
                        const auto equals = value.find('=');
                        const auto name = value.substr(0, equals);
                        if (!is_identifier(name)) manifest_error(file, token.line, "invalid filelist macro identifier");
                        append("define " + name, equals == std::string::npos ?
                            "1" : value.substr(equals + 1), false);
                    }
                    if (end == std::string::npos) break;
                    begin = end + 1;
                }
            } else if (token.value.front() == '-' || token.value.front() == '+') {
                manifest_error(file, token.line, "unsupported filelist option: " + token.value);
            } else {
                const auto path = resolve(base / path_operand(token.value, file, token.line), file, token.line);
                virtual_path(path, file, token.line);
                append("source systemverilog", relative_path_utf8(project_root, path), true);
            }
        }
        active_lists.erase(file);
    };

    while (!expanded.empty() || std::getline(manifest, line)) {
        if (checkpoint) checkpoint();
        const auto pending = expanded.empty() ? ManifestRow{canonical_manifest, ++line_number, line}
                                              : std::move(expanded.front());
        if (!expanded.empty()) expanded.pop_front();
        const auto& statement_file = pending.file;
        const auto statement_line = pending.line;
        const auto cleaned = trim(pending.text);
        if (cleaned.empty() || cleaned.front() == '#') {
            continue;
        }

        std::istringstream row(cleaned);
        std::string directive;
        row >> directive;

        if (!header_seen) {
            unsigned long version = 0;
            if (directive != kManifestHeader || !(row >> version) ||
                (version != 1 && version != 2)) {
                manifest_error(statement_file,
                               statement_line,
                               "first non-comment line must be "
                               "Q3AFORMAL_PROJECT 1 or Q3AFORMAL_PROJECT 2");
            }
            ensure_no_extra(row, statement_file, statement_line);
            project.manifest_version = static_cast<unsigned>(version);
            header_seen = true;
            continue;
        }

        if (directive == "top") {
            std::string top;
            if (!(row >> top) || !is_identifier(top)) {
                manifest_error(statement_file,
                               statement_line,
                               "top requires one valid module identifier");
            }
            ensure_no_extra(row, statement_file, statement_line);
            if (top_seen) {
                manifest_error(statement_file,
                               statement_line,
                               "top may be declared only once");
            }
            project.top_module = std::move(top);
            top_seen = true;
            continue;
        }

        if (directive == "initial_reset") {
            std::string signal;
            std::string active_level;
            if (project.manifest_version != 2 || !(row >> signal >> active_level) ||
                !is_identifier(signal) ||
                (active_level != "active_high" && active_level != "active_low")) {
                manifest_error(statement_file, statement_line,
                    "initial_reset syntax is: initial_reset SIGNAL active_high|active_low (project version 2)");
            }
            ensure_no_extra(row, statement_file, statement_line);
            const bool active_high = active_level == "active_high";
            if (!project.initial_resets.emplace(signal, active_high).second) {
                manifest_error(statement_file, statement_line, "duplicate initial_reset signal: " + signal);
            }
            continue;
        }

        if (directive == "constant") {
            std::string name, value;
            if (project.manifest_version != 2 || !(row >> name >> value) ||
                !is_identifier(name) || (value != "0" && value != "1")) {
                manifest_error(statement_file, statement_line,
                    "constant syntax is: constant INPUT 0|1 (project version 2)");
            }
            ensure_no_extra(row, statement_file, statement_line);
            if (!project.fixed_inputs.emplace(name, value == "1").second)
                manifest_error(statement_file, statement_line, "duplicate constant input: " + name);
            continue;
        }

        if (directive == "abstract_memory") {
            std::string name;
            if (project.manifest_version != 2 || !(row >> name) || !is_identifier(name)) {
                manifest_error(statement_file, statement_line,
                    "abstract_memory syntax is: abstract_memory TOP_LEVEL_ARRAY (project version 2)");
            }
            ensure_no_extra(row, statement_file, statement_line);
            if (!project.abstract_memories.emplace(name).second)
                manifest_error(statement_file, statement_line, "duplicate abstract_memory: " + name);
            continue;
        }

        if (directive == "input_domain") {
            std::string signal;
            std::string clock;
            if (project.manifest_version != 2 || !(row >> signal >> clock) ||
                !is_identifier(signal) || !is_identifier(clock)) {
                manifest_error(statement_file, statement_line,
                    "input_domain syntax is: input_domain SIGNAL CLOCK (project version 2)");
            }
            ensure_no_extra(row, statement_file, statement_line);
            if (!project.input_domains.emplace(signal, clock).second) {
                manifest_error(statement_file, statement_line, "duplicate input_domain signal: " + signal);
            }
            continue;
        }

        if (read_startup_directive(directive, row, project, statement_file, statement_line)) continue;

        if (directive == "parameter") {
            std::string name;
            std::string value;
            if (!(row >> name >> value) || !is_identifier(name)) {
                manifest_error(statement_file,
                               statement_line,
                               "parameter syntax is: parameter NAME VALUE");
            }
            ensure_no_extra(row, statement_file, statement_line);
            if (!project.parameters.emplace(name, value).second) {
                manifest_error(statement_file,
                               statement_line,
                               "duplicate parameter: " + name);
            }
            continue;
        }

        if (project.manifest_version == 2 && directive == "filelist") {
            row >> std::ws;
            std::string path;
            if (row.peek() != '"' || !(row >> std::quoted(path)))
                manifest_error(statement_file, statement_line, "filelist requires a quoted relative path");
            ensure_no_extra(row, statement_file, statement_line);
            source_seen = true;
            expand_filelist(expand_filelist, project_root / path_operand(path, statement_file, statement_line),
                            true, statement_file, statement_line);
            continue;
        }

        if (project.manifest_version == 2 && directive == "include_dir") {
            row >> std::ws;
            std::string path;
            if (row.peek() != '"' || !(row >> std::quoted(path))) {
                manifest_error(statement_file, statement_line, "include_dir requires a quoted relative directory");
            }
            ensure_no_extra(row, statement_file, statement_line);
            try {
                path = relative_include_path(path).generic_u8string();
            } catch (const std::invalid_argument& error) {
                manifest_error(statement_file, statement_line, error.what());
            }
            if (std::find(project.include_dirs.begin(), project.include_dirs.end(), path) != project.include_dirs.end()) {
                manifest_error(statement_file, statement_line, "duplicate include_dir: " + path);
            }
            project.include_dirs.push_back(std::move(path));
            continue;
        }

        if (project.manifest_version == 2 && directive == "source_root") {
            if (source_seen) {
                manifest_error(statement_file, statement_line,
                    "source_root declarations must appear before source declarations");
            }
            row >> std::ws;
            std::string path_text;
            if (row.peek() != '"' || !(row >> std::quoted(path_text)) || path_text.empty()) {
                manifest_error(statement_file, statement_line,
                    "source_root requires a quoted relative directory");
            }
            ensure_no_extra(row, statement_file, statement_line);
            const auto requested = std::filesystem::u8path(path_text);
            if (requested.has_root_path() || path_text.find(':') != std::string::npos ||
                path_text.find('\0') != std::string::npos) {
                manifest_error(statement_file, statement_line,
                    "source_root must be a relative directory path");
            }
            std::error_code root_error;
            const auto resolved = std::filesystem::canonical(project_root / requested, root_error);
            if (root_error || !std::filesystem::is_directory(resolved, root_error) || root_error) {
                manifest_error(statement_file, statement_line,
                    "cannot resolve source_root '" + path_text + "' as a directory");
            }
            if (std::any_of(allowed_source_roots.begin(), allowed_source_roots.end(),
                    [&](const auto& root) { return root.physical == resolved; })) {
                manifest_error(statement_file, statement_line,
                    "duplicate source_root: " + path_text);
            }
            if (!is_within_root(project_root, resolved)) {
                const auto virtual_prefix = "q3a_external/" +
                    std::to_string(allowed_source_roots.size());
                std::error_code collision_error;
                const auto collision = std::filesystem::symlink_status(
                    project_root / std::filesystem::u8path(virtual_prefix), collision_error);
                if (std::filesystem::exists(collision) ||
                    (collision_error && collision_error != std::errc::no_such_file_or_directory &&
                     collision_error != std::errc::not_a_directory)) {
                    manifest_error(statement_file, statement_line,
                        "external source_root namespace conflicts with project path: " + virtual_prefix);
                }
                allowed_source_roots.push_back({resolved, virtual_prefix});
                project.external_source_root_count = allowed_source_roots.size();
            }
            continue;
        }

        if (project.manifest_version == 2 && directive == "define") {
            std::string name;
            std::string value;
            if (!(row >> name) || !is_identifier(name)) {
                manifest_error(statement_file, statement_line, "define requires a macro identifier");
            }
            std::getline(row, value);
            value = trim(value);
            const auto [existing, inserted] = project.macros.emplace(name, value);
            if (!inserted && existing->second != value) {
                manifest_error(statement_file, statement_line,
                    "conflicting redefinition of macro '" + name + "' (first value '" +
                    existing->second + "', new value '" + value + "')");
            }
            continue;
        }

        if (project.manifest_version == 2 && directive == "option") {
            std::string key;
            std::string value;
            if (!(row >> key >> value)) {
                manifest_error(statement_file, statement_line, "option requires a name and value");
            }
            ensure_no_extra(row, statement_file, statement_line);
            if (!seen_options.insert(key).second) {
                manifest_error(statement_file, statement_line, "duplicate option: " + key);
            }
            if (key == "profile" && frontend::project_syntax_profile(value)) {
                project.profile_id = value;
            } else if (key == "undriven_packed" && value == "unconstrained") {
                project.allow_undriven_packed = true;
            } else if (key == "startup_image" && value == "sliced-v1") {
                project.slice_startup_image = true;
            } else if (key == "event_cnf" && (value == "compact-v1" || value == "compact-v2" ||
                       value == "compact-v3" || value == "compact-v4" || value == "compact-v5" ||
                       value == "compact-v6" || value == "compact-v7" || value == "compact-v8" ||
                       value == "compact-range-v1")) {
                project.event_cnf_encoding = value;
            } else if (key == "loop_expansion_nodes") {
                std::size_t nodes = 0;
                const auto parsed = std::from_chars(value.data(), value.data() + value.size(), nodes);
                if (parsed.ec != std::errc() || parsed.ptr != value.data() + value.size() ||
                    nodes == 0 || nodes > 262144) {
                    manifest_error(statement_file, statement_line, "loop_expansion_nodes must be in 1..262144");
                }
                project.loop_expansion_nodes = nodes;
            } else if (key == "engine" && (value == "bmc" || value == "induction" || value == "pdr" || value == "auto")) {
                project.default_engine = value;
            } else if (key == "property" && std::all_of(value.begin(), value.end(), [](unsigned char ch) {
                return ch >= 0x21 && ch <= 0x7e;
            })) {
                project.default_property = value;
            } else if (key == "depth") {
                std::uint64_t depth = 0;
                const auto parsed = std::from_chars(value.data(), value.data() + value.size(), depth);
                if (parsed.ec != std::errc() || parsed.ptr != value.data() + value.size() || depth > 10000) {
                    manifest_error(statement_file, statement_line, "depth must be in 0..10000");
                }
                project.default_depth = depth;
            } else {
                manifest_error(statement_file, statement_line, "unsupported option or value: " + key + " " + value);
            }
            continue;
        }

        if (directive == "source" || (project.manifest_version == 2 && directive == "property_source")) {
            source_seen = true;
            if (project.manifest_version == 2) {
                std::string language;
                if (!(row >> language) || language != "systemverilog") {
                    manifest_error(statement_file, statement_line, "source language must be systemverilog");
                }
                row >> std::ws;
                if (row.peek() != '"') {
                    manifest_error(statement_file, statement_line, "expected a quoted source path");
                }
            }
            std::string path_text;
            if (!(row >> std::quoted(path_text)) || path_text.empty()) {
                manifest_error(statement_file,
                               statement_line,
                               "source requires a quoted relative path");
            }
            ensure_no_extra(row, statement_file, statement_line);

            const auto requested = std::filesystem::u8path(path_text);
            if (requested.has_root_path()) {
                manifest_error(statement_file,
                               statement_line,
                               "source paths must be relative to the manifest");
            }
            if (project.manifest_version == 1 && std::any_of(requested.begin(), requested.end(),
                    [](const auto& component) { return component == ".."; })) {
                manifest_error(statement_file, statement_line,
                    "version 1 source paths may not contain '..'");
            }
            const auto resolved =
                std::filesystem::canonical(project_root / requested, error);
            if (error) {
                manifest_error(statement_file,
                               statement_line,
                               "cannot resolve source '" + path_text +
                                   "': " + error.message());
            }
            if (!std::filesystem::is_regular_file(resolved, error) || error) {
                manifest_error(statement_file,
                               statement_line,
                               "source is not a regular file: " + path_text);
            }

            std::string relative;
            if (is_within_root(project_root, resolved)) {
                relative = relative_path_utf8(project_root, resolved);
            } else {
                const auto root = std::find_if(allowed_source_roots.begin(), allowed_source_roots.end(),
                    [&](const auto& candidate) { return is_within_root(candidate.physical, resolved); });
                if (root == allowed_source_roots.end()) {
                    manifest_error(statement_file, statement_line,
                        "source resolves outside the project root and declared source_root directories");
                }
                relative = root->virtual_prefix + "/" + relative_path_utf8(root->physical, resolved);
            }
            project.sources.push_back(read_source(resolved, std::move(relative), statement_file, statement_line, path_text));
            continue;
        }

        manifest_error(statement_file,
                       statement_line,
                       "unsupported manifest directive: " + directive);
    }

    if (manifest.bad() || !manifest.eof()) {
        throw std::runtime_error("failed while reading project manifest");
    }
    if (!header_seen) {
        throw std::runtime_error(canonical_manifest.filename().u8string() +
                                 ": missing Q3AFORMAL_PROJECT header");
    }
    if (!top_seen) {
        throw std::runtime_error(canonical_manifest.filename().u8string() +
                                 ": missing top declaration");
    }
    const bool synthesis = frontend::is_event_mask_synthesis_profile(project.profile_id);
    if (project.allow_undriven_packed && !synthesis) {
        throw std::runtime_error(canonical_manifest.filename().u8string() +
            ": option undriven_packed unconstrained requires the event-mask synthesis profile");
    }
    if (!project.event_cnf_encoding.empty() && !synthesis) {
        throw std::runtime_error(canonical_manifest.filename().u8string() +
            ": option event_cnf " + project.event_cnf_encoding + " requires the event-mask synthesis profile");
    }
    if (project.loop_expansion_nodes != 0 && !synthesis) {
        throw std::runtime_error(canonical_manifest.filename().u8string() +
            ": option loop_expansion_nodes requires the event-mask synthesis profile");
    }
    if (project.slice_startup_image && (!synthesis ||
                                       project.startup_resets.empty())) {
        throw std::runtime_error(canonical_manifest.filename().u8string() +
            ": option startup_image sliced-v1 requires event-mask synthesis resets");
    }
    if ((!project.fixed_inputs.empty() || !project.abstract_memories.empty()) && !synthesis) {
        throw std::runtime_error(canonical_manifest.filename().u8string() +
            ": constant and abstract_memory declarations require an Event Mask synthesis profile");
    }
    for (const auto& entry : project.fixed_inputs) {
        const auto& signal = entry.first;
        if (project.initial_resets.count(signal) || project.startup_resets.count(signal) ||
            project.input_domains.count(signal)) {
            throw std::runtime_error(canonical_manifest.filename().u8string() +
                ": constant input conflicts with a reset or input_domain declaration: " + signal);
        }
    }
    if (!project.input_domains.empty() && !synthesis) {
        throw std::runtime_error(canonical_manifest.filename().u8string() +
            ": input_domain declarations require the event-mask synthesis development profile");
    }
    if (!project.startup_resets.empty() && project.profile_id != kProfileId &&
        project.profile_id != frontend::kExpandedTwoStateProfile &&
        !synthesis) {
        throw std::runtime_error(canonical_manifest.filename().u8string() +
            ": reset declarations require a product or event-mask synthesis proof profile");
    }
    if ((!project.startup_reset_steps.empty() &&
         (project.startup_resets.empty() || !synthesis)) ||
        (!project.startup_resets.empty() && !project.initial_resets.empty())) {
        throw std::runtime_error(canonical_manifest.filename().u8string() +
            ": reset_step requires an event-mask reset declaration and cannot be combined with initial_reset");
    }
    if (!project.initial_resets.empty() && !synthesis) {
        throw std::runtime_error(canonical_manifest.filename().u8string() +
            ": initial_reset declarations require the event-mask synthesis development profile");
    }

    LibraryReader read_library;
    if (!library_dirs.empty()) {
        if (library_extensions.empty()) library_extensions = {".v", ".sv"};
        read_library = [&](const std::string& module) -> std::optional<SourceFile> {
            if (!is_identifier(module)) return std::nullopt;
            for (const auto& directory : library_dirs) {
                for (const auto& extension : library_extensions) {
                    if (checkpoint) checkpoint();
                    const auto candidate = directory / std::filesystem::u8path(module + extension);
                    std::error_code failure;
                    const auto resolved = std::filesystem::canonical(candidate, failure);
                    if (failure == std::errc::no_such_file_or_directory ||
                        failure == std::errc::not_a_directory) continue;
                    if (failure) throw std::runtime_error("cannot resolve RTL library file '" +
                        candidate.filename().u8string() + "': " + failure.message());
                    const auto relative = virtual_path(resolved, canonical_manifest, 0);
                    if (!std::filesystem::is_regular_file(resolved))
                        throw std::runtime_error("RTL library candidate is not a regular file: " + relative);
                    return read_source(resolved, relative, canonical_manifest, 0, relative);
                }
            }
            return std::nullopt;
        };
    }
    preprocess_project_sources(project, [&](const std::string& path)
        -> std::optional<std::vector<std::uint8_t>> {
        const auto safe_relative = relative_include_path(path);
        auto physical_root = project_root;
        auto physical_relative = safe_relative;
        for (const auto& root : allowed_source_roots) {
            const auto prefix = std::filesystem::u8path(root.virtual_prefix);
            auto candidate_prefix = prefix.begin();
            auto path_prefix = safe_relative.begin();
            for (; candidate_prefix != prefix.end() && path_prefix != safe_relative.end() &&
                   *candidate_prefix == *path_prefix; ++candidate_prefix, ++path_prefix) {}
            if (candidate_prefix == prefix.end()) {
                physical_root = root.physical;
                physical_relative.clear();
                for (; path_prefix != safe_relative.end(); ++path_prefix) physical_relative /= *path_prefix;
                break;
            }
        }
        const auto candidate = physical_root / physical_relative;
        std::error_code header_error;
        const auto resolved = std::filesystem::canonical(candidate, header_error);
        if (header_error == std::errc::no_such_file_or_directory) return std::nullopt;
        if (header_error) throw std::runtime_error("cannot resolve include '" + path + "': " + header_error.message());
        if (!is_within_root(physical_root, resolved)) {
            throw std::invalid_argument("include resolves outside its declared source root: " + path);
        }
        if (!std::filesystem::is_regular_file(resolved, header_error) || header_error) {
            throw std::runtime_error("include is not a regular file: " + path);
        }
        WriteLockedInput input(bundle::detail::windows_file_path(resolved));
        return read_binary_file(input.stream(), path);
    }, checkpoint, expansion_map, read_library);
    if (project.sources.empty()) {
        throw std::runtime_error(canonical_manifest.filename().u8string() +
                                 ": project must list at least one source");
    }
    if (checkpoint) checkpoint();
    project.input_hash = source_set_sha256(project);
    if (checkpoint) checkpoint();
    return project;
}

void SourceManager::apply_parameter_overrides(
    ProjectInput& project, const std::map<std::string, std::string>& overrides) {
    for (const auto& entry : overrides) {
        if (!is_identifier(entry.first) || entry.second.empty() ||
            entry.second.find_first_of(" \r\n\t") != std::string::npos) {
            throw std::invalid_argument("invalid command-line parameter override: " + entry.first);
        }
    }
    for (const auto& entry : overrides) project.parameters.insert_or_assign(entry.first, entry.second);
    if (!overrides.empty()) project.input_hash = source_set_sha256(project);
}

} // namespace q3a
