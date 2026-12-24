#pragma once

#include "../frontend/preprocessor.hpp"
#include "platform_support.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <map>
#include <set>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace q3a {

namespace lowering { struct TIRModule; struct EventMaskModel; }
namespace frontend { struct SyntaxUnit; enum class SyntaxProfile; }

struct SourceFile {
    std::string relative_path;
    std::vector<std::uint8_t> contents;
    std::string sha256;
};

struct StartupReset {
    bool active_high;
    unsigned cycles;
    std::string clock;
};

struct ProjectInput {
    std::string profile_id;
    std::string top_module;
    std::vector<SourceFile> sources;
    std::map<std::string, std::string> parameters;
    std::map<std::string, std::string> macros;
    std::vector<std::string> include_dirs;
    std::vector<SourceFile> headers;
    std::vector<SourceFile> filelists;
    std::vector<std::vector<frontend::Token>> preprocessed_units;
    std::string input_hash;
    std::string manifest_sha256;
    unsigned manifest_version = 1;
    std::size_t external_source_root_count = 0;
    std::string default_engine;
    std::string default_property;
    std::optional<std::uint64_t> default_depth;
    bool allow_undriven_packed = false;
    bool slice_startup_image = false;
    std::string event_cnf_encoding;
    std::size_t loop_expansion_nodes = 0;
    // Explicit frame-zero reset assumptions for the event-mask development profile.
    // The bool is true for active-high and false for active-low reset.
    std::map<std::string, bool> initial_resets;
    // Explicit frame-zero packed values for sequential state signals (manifest v2).
    std::map<std::string, std::string> initial_state_values;
    std::map<std::string, StartupReset> startup_resets;
    std::vector<std::vector<std::string>> startup_reset_steps;
    std::map<std::string, std::string> input_domains;
    std::map<std::string, bool> fixed_inputs;
    std::set<std::string> abstract_memories;
};

// Hash the resolved project identity in manifest source order.
std::string source_set_sha256(const ProjectInput& project);

// Restore frame-zero directives from the verified manifest snapshot without
// resolving its original filesystem paths.
void restore_initial_directives(ProjectInput& project, std::string_view manifest,
                                const std::filesystem::path& manifest_path);
// Use the same lexer, preprocessing and package context for live and archived source.
std::vector<frontend::SyntaxUnit> parse_project_sources(const ProjectInput& project, frontend::SyntaxProfile profile);
std::vector<frontend::SyntaxUnit> parse_project_sources(const ProjectInput& project, frontend::SyntaxProfile profile,
                                                       const std::function<void()>& checkpoint);
std::vector<frontend::SyntaxUnit> parse_project_sources(ProjectInput&& project, frontend::SyntaxProfile profile);
void apply_initial_state_constraints(lowering::TIRModule& model, const ProjectInput& project,
                                     const lowering::EventMaskModel* events = nullptr,
                                     bool projected_startup = false);

using HeaderReader = std::function<std::optional<std::vector<std::uint8_t>>(const std::string&)>;
// Resolve and capture active includes in first-use order. The same routine
// consumes either original project files or a verified bundle snapshot.
void preprocess_project_includes(ProjectInput& project, const HeaderReader& read_header,
                                 const std::function<void()>& checkpoint = {},
                                 std::vector<std::vector<frontend::MacroExpansion>>* expansion_map = nullptr);

class SourceManager {
public:
    static ProjectInput load(const std::filesystem::path& manifest_path,
                             const std::function<void()>& checkpoint = {},
                             std::vector<std::vector<frontend::MacroExpansion>>* expansion_map = nullptr);
    static void apply_parameter_overrides(
        ProjectInput& project, const std::map<std::string, std::string>& overrides);
};

} // namespace q3a
