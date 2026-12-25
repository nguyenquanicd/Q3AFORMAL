#include "source_manager.hpp"
#include "batch_worker.hpp"
#include "proof_composition.hpp"
#include "equivalence.hpp"
#include "vcd_import.hpp"
#include "indexed_trace.hpp"
#include "induction_feasibility.hpp"
#include "trace_capture.hpp"
#include "write_locked_input.hpp"
#include "../bundle/windows_file_path.hpp"
#include "lexer.hpp"
#include "parser.hpp"
#include "preprocessor.hpp"
#include "elaborator.hpp"
#include "lowering.hpp"
#include "../lowering/event_mask_source.hpp"
#include "dimacs.hpp"
#include "sat_solver.hpp"
#include "transition_encoder.hpp"
#include "pdr.hpp"
#include "property_replay.hpp"
#include "drat_prover.hpp"
#include "proof_artifact.hpp"
#include "run_bundle.hpp"
#include "verify_bundle.hpp"
#include "native_debug_win32.hpp"
#include "../cache/proof_cache.hpp"
#include "q3a_build_info.hpp"
#ifdef Q3A_ENABLE_DEVELOPMENT_FOUR_STATE
#include "../four_state/proof.hpp"
#include "../replay/replay_timing.hpp"
#endif
#ifdef Q3A_ENABLE_DEVELOPMENT_LIVENESS
#include "../liveness/evidence.hpp"
#include "../liveness/symbolic.hpp"
#endif
#include "../bundle/event_witness.hpp"
#include "../bundle/event_debug.hpp"
#include "../sat/event_window.hpp"
#ifdef Q3A_ENABLE_DEVELOPMENT_MEMORY
#include "../bundle/memory_debug.hpp"
#include "memory_proof.hpp"
#include "state_transition.hpp"
#endif
#include "../lowering/json_string.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>
#ifndef _WIN32
#include <csignal>
#include <sys/file.h>
#endif

namespace {

std::filesystem::path gExecutablePath;
#ifdef __APPLE__
pid_t gBatchCoordinator = 0;
#endif

enum class ProofExit { Conclusive = 0, Inconclusive = 1, SetupError = 2, EngineError = 3, BoundedPass = 4 };
using q3a::sat::use_compact_bmc_clause_storage;
using q3a::sat::use_compact_bmc_frame_aliasing;

// A run-control signal bypasses component error translators and unwinds staged evidence.
enum class ProofStop { Timeout, CancelFile, CtrlC, CtrlBreak, ControlError };

#ifdef _WIN32
constexpr DWORD kNoConsoleEvent = std::numeric_limits<DWORD>::max();
std::atomic<DWORD> gConsoleEvent{kNoConsoleEvent};

BOOL WINAPI proof_console_handler(DWORD event) {
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT) return FALSE;
    auto expected = kNoConsoleEvent;
    gConsoleEvent.compare_exchange_strong(expected, event, std::memory_order_relaxed);
    return TRUE;
}

bool install_console_control() {
    return SetConsoleCtrlHandler(proof_console_handler, TRUE) != FALSE;
}

std::optional<ProofStop> console_stop() {
    const auto event = gConsoleEvent.load(std::memory_order_relaxed);
    if (event == CTRL_C_EVENT) return ProofStop::CtrlC;
    if (event == CTRL_BREAK_EVENT) return ProofStop::CtrlBreak;
    return std::nullopt;
}
#else
volatile std::sig_atomic_t console_signal = 0;

void proof_console_handler(int signal) {
    if (console_signal == 0) console_signal = signal;
}

bool install_console_control() {
    struct sigaction action {};
    action.sa_handler = proof_console_handler;
    sigemptyset(&action.sa_mask);
    sigaddset(&action.sa_mask, SIGINT);
    sigaddset(&action.sa_mask, SIGTERM);
    action.sa_flags = SA_RESTART;
    struct sigaction prior {};
    if (sigaction(SIGINT, &action, &prior) != 0) return false;
    if (sigaction(SIGTERM, &action, nullptr) == 0) return true;
    sigaction(SIGINT, &prior, nullptr);
    return false;
}

std::optional<ProofStop> console_stop() {
    if (console_signal == SIGINT) return ProofStop::CtrlC;
    if (console_signal == SIGTERM) return ProofStop::CtrlBreak;
    return std::nullopt;
}
#endif

std::string_view cancellation_cause(std::optional<ProofStop> stop) {
    if (stop == ProofStop::CancelFile) return "cancel_file";
#ifdef _WIN32
    if (stop == ProofStop::CtrlC) return "ctrl_c";
#else
    if (stop == ProofStop::CtrlC) return "sigint";
#endif
#ifdef _WIN32
    if (stop == ProofStop::CtrlBreak) return "ctrl_break";
#else
    if (stop == ProofStop::CtrlBreak) return "sigterm";
#endif
    return {};
}

std::filesystem::file_type control_path_type(const std::filesystem::path& path) {
    std::error_code error;
    const auto type = std::filesystem::symlink_status(
        q3a::bundle::detail::windows_file_path(path), error).type();
    if (type == std::filesystem::file_type::not_found) return type;
    if (error) throw std::system_error(error, "cannot inspect run-control path");
    return type;
}

std::filesystem::path default_witness_directory() {
    static std::atomic<std::uint64_t> sequence{0};
    const auto nonce = std::chrono::high_resolution_clock::now().time_since_epoch().count();
    return std::filesystem::current_path() / "q3aformal-results" /
        ("witness-" + std::to_string(q3a::process_id()) + "-" + std::to_string(nonce) +
         "-" + std::to_string(sequence.fetch_add(1)));
}

struct ProofCommand {
    explicit ProofCommand(bool product_cli = false)
        : progress(product_cli ? std::cerr : std::cout), product_cli(product_cli) {}

    std::ostream& progress;
    bool product_cli;
    ProofExit exit = ProofExit::SetupError;
    std::string status = "SETUP_ERROR";
    std::string_view resource_limit;
    using Clock = std::chrono::steady_clock;
    Clock::time_point started = Clock::now();
    std::chrono::milliseconds timeout{0};
    std::string_view stage = "setup";
    std::filesystem::path cancel_file;
    std::filesystem::path run_record;
    std::filesystem::path saved_bundle;
    std::filesystem::path cross_witness;
    std::filesystem::path certificate_dir;
    std::optional<q3a::pdr::CheckedCertificate> certificate;
    std::string run_configuration;
    std::string interruption_configuration;
    mutable Clock::time_point next_cancel_poll = started;
    std::vector<std::string_view> completed_work;
    std::string source_identity;
    std::string engine;
    bool console_control = false;
    bool distinct_exit_codes = false;
    std::uint64_t job_memory_mib = 0;

    struct Activation {
        std::optional<std::uint64_t> bound;
        std::optional<bool> incomplete_boundary;
        std::string_view feasibility = "NOT_CHECKED";
        std::string_view activity = "NOT_CHECKED";
        bool complete = false;
        std::optional<std::uint64_t> witness_frame = std::nullopt;
    };
    std::optional<Activation> activation;
    bool activation_analysis = false;
    bool state_refinement = false;
    std::string refinement_report;

    struct Endpoint {
        q3a::frontend::SourceLocation location;
        std::uint64_t bound;
        bool incomplete_boundary;
        std::optional<std::uint64_t> witness_frame = std::nullopt;
    };
    bool endpoint_analysis = false;
    std::optional<Endpoint> endpoint;

    struct EnvironmentFeasibility {
        std::uint64_t bound;
        q3a::sat::Status status;
    };
    std::optional<EnvironmentFeasibility> environment_feasibility;

    struct InputFailure {
        std::string_view code;
        std::optional<q3a::frontend::SourceLocation> location;
        std::string message;
    };
    std::optional<InputFailure> input_diagnostic;
    std::vector<q3a::frontend::ParseDiagnostic> parse_diagnostics;

    bool has_control() const {
        return console_control || timeout.count() != 0 || !cancel_file.empty();
    }

    void check_control(bool force_poll = false) const {
#ifdef __APPLE__
        if (gBatchCoordinator != 0 && getppid() != gBatchCoordinator) throw ProofStop::ControlError;
#endif
        if (!has_control()) return;
        if (console_control) {
            if (const auto event = console_stop()) throw *event;
        }
        if (timeout.count() == 0 && cancel_file.empty()) return;
        const auto now = Clock::now();
        if (!cancel_file.empty() && (force_poll || now >= next_cancel_poll)) {
            next_cancel_poll = now + std::chrono::milliseconds(20);
            std::filesystem::file_type type;
            try {
                type = control_path_type(cancel_file);
            } catch (const std::system_error&) {
                throw ProofStop::ControlError;
            }
            if (type == std::filesystem::file_type::regular) throw ProofStop::CancelFile;
            if (type != std::filesystem::file_type::not_found) throw ProofStop::ControlError;
        }
        if (timeout.count() != 0 && now - started >= timeout) throw ProofStop::Timeout;
    }

    void enter_stage(std::string_view next) {
        stage = next;
        if (product_cli && console_control && next == "elaboration") {
            progress << "Q3A_PROVE_STAGE ELABORATION\n" << std::flush;
        }
        check_control(true);
    }

    q3a::MemoryBudget budget() const {
        if (!has_control()) return q3a::MemoryBudget{{}, job_memory_mib};
        return q3a::MemoryBudget{[this] { check_control(); }, job_memory_mib};
    }

    void completed(std::string_view item) {
        if ((!run_record.empty() || has_control()) &&
            std::find(completed_work.begin(), completed_work.end(), item) == completed_work.end()) {
            completed_work.push_back(item);
        }
    }

    void loaded(const q3a::ProjectInput& project) {
        if (!run_record.empty() || has_control()) source_identity = project.input_hash;
        completed("project_loaded");
    }

    void bundle_created(const std::filesystem::path& path) {
        if (product_cli) saved_bundle = std::filesystem::absolute(path).lexically_normal();
        progress << "Q3A_BUNDLE_CREATED " << std::quoted(path.u8string()) << '\n';
    }

    int finish(int legacy_exit, ProofExit product_exit, std::string property_status) {
        exit = distinct_exit_codes && property_status == "BOUNDED_PASS" ? ProofExit::BoundedPass : product_exit;
        status = std::move(property_status);
        resource_limit = {};
        return legacy_exit;
    }

    int finish_resource(int legacy_exit, std::string_view kind) {
        finish(legacy_exit, ProofExit::Inconclusive, "RESOURCE_LIMIT");
        resource_limit = kind;
        return legacy_exit;
    }

    int reject_input(const char* status, std::string_view code,
                     const q3a::frontend::SourceLocation& location, const char* message) {
        if (product_cli) input_diagnostic = InputFailure{code, location, message};
        return finish(1, ProofExit::SetupError, status);
    }

    int reject_input(const q3a::frontend::LexError& error) {
        return reject_input("SETUP_ERROR", "Q3A_LEX_ERROR", error.location(), error.what());
    }

    int reject_input(const q3a::frontend::ParseError& error) {
        const bool unsupported = error.kind() == q3a::frontend::InputDiagnosticKind::Unsupported;
        if (product_cli) parse_diagnostics = error.diagnostics();
        return reject_input(unsupported ? "UNSUPPORTED" : "SETUP_ERROR",
            error.diagnostics().front().lexical ? "Q3A_LEX_ERROR" : "Q3A_PARSE_ERROR",
            error.location(), error.what());
    }

    int reject_input(const q3a::elaboration::ElaborationError& error) {
        return reject_input("ELABORATION_ERROR", "Q3A_ELABORATION_ERROR", error.location(), error.what());
    }

    int reject_input(const q3a::lowering::LoweringError& error) {
        const bool unsupported = error.kind() == q3a::frontend::InputDiagnosticKind::Unsupported;
        return reject_input(unsupported ? "UNSUPPORTED" : "ELABORATION_ERROR",
            "Q3A_LOWERING_ERROR", error.location(), error.what());
    }

    int reject_bit_blast(const q3a::sat::BitBlastError& error) {
        if (error.unsupported()) {
            return reject_input("UNSUPPORTED", "Q3A_BITBLAST_ERROR", error.location(), error.what());
        }
        return finish(1, ProofExit::EngineError, "ENGINE_ERROR");
    }
};

void report_parse_diagnostics(const q3a::frontend::ParseError& error, const char* override_code = nullptr) {
    for (const auto& diagnostic : error.diagnostics()) {
        const auto code = override_code ? override_code : diagnostic.lexical ? "Q3A_LEX_ERROR" : "Q3A_PARSE_ERROR";
        std::cerr << code << ' ' << diagnostic.message << '\n';
    }
}

void report_elaboration_warnings(const q3a::elaboration::ElaborationResult& design) {
    for (const auto& warning : design.warnings)
        std::cerr << "Q3A_UNUSED_MODULE_WARNING " << warning.message << '\n';
}

enum class ProofOperation { Induction, Bmc, Product, Inspection };

// Called from a command catch block while the original exception is active.
int finish_proof_diagnostic(ProofCommand& command, ProofOperation operation) {
    const bool induction = operation == ProofOperation::Induction;
    const bool inspection = operation == ProofOperation::Inspection;
    const bool product = inspection || operation == ProofOperation::Product;
    const auto prefix = inspection ? "Q3A_INSPECT_ERROR" :
        induction ? "Q3A_INDUCTION_ERROR" : product ? "Q3A_PROVE_ERROR" : "Q3A_BMC_ERROR";
    const auto log = [](const char* code, const std::exception& error) {
        std::cerr << code << ' ' << error.what() << '\n';
    };
    try {
        throw;
    } catch (const q3a::frontend::LexError& error) {
        log(induction ? prefix : "Q3A_LEX_ERROR", error);
        return command.reject_input(error);
    } catch (const q3a::frontend::ParseError& error) {
        report_parse_diagnostics(error, induction ? prefix : nullptr);
        return command.reject_input(error);
    } catch (const q3a::elaboration::ElaborationError& error) {
        log(induction ? prefix : "Q3A_ELABORATION_ERROR", error);
        return command.reject_input(error);
    } catch (const q3a::lowering::LoweringError& error) {
        log(induction ? prefix : "Q3A_LOWERING_ERROR", error);
        return command.reject_input(error);
    } catch (const q3a::sat::BitBlastError& error) {
        log(induction ? prefix : "Q3A_BITBLAST_ERROR", error);
        return command.reject_bit_blast(error);
    } catch (const q3a::MemoryBudgetExceeded& error) {
        if (!product) command.progress << (induction ? "Q3A_INDUCTION_STATUS" : "Q3A_BMC_STATUS") << " UNKNOWN\n";
        log("Q3A_RESOURCE_LIMIT MEMORY", error);
        return command.finish_resource(product ? 1 : 3, "memory");
    } catch (const std::bad_alloc& error) {
        log(product ? "Q3A_RESOURCE_LIMIT MEMORY" : prefix, error);
        return command.finish_resource(1, "memory");
    } catch (const std::invalid_argument& error) {
        log(prefix, error);
        if (!inspection && command.product_cli && command.exit == ProofExit::SetupError) {
            command.input_diagnostic = ProofCommand::InputFailure{"Q3A_INPUT_ERROR", std::nullopt, error.what()};
        }
        return 1;
    } catch (const std::exception& error) {
        log(prefix, error);
        if (operation == ProofOperation::Product && command.exit == ProofExit::SetupError) {
            command.input_diagnostic = ProofCommand::InputFailure{"Q3A_INPUT_ERROR", std::nullopt, error.what()};
        }
        return product ? 1 : command.finish(1, ProofExit::EngineError, "ENGINE_ERROR");
    }
}

q3a::ProjectInput load_proof_project(const std::filesystem::path& path, ProofCommand& command) {
    if (command.job_memory_mib != 0) {
        command.enter_stage("source_loading");
        const auto memory = command.budget();
        return q3a::SourceManager::load(path, [&memory] { memory.check(); });
    }
    if (!command.has_control()) return q3a::SourceManager::load(path);
    command.enter_stage("source_loading");
    return q3a::SourceManager::load(path, [&command] { command.check_control(); });
}

void write_event_project_options(std::ostream& out, const q3a::ProjectInput& project);

void set_proof_configuration(ProofCommand& command, const q3a::ProjectInput& project,
                                     const q3a::lowering::TIRModule& model,
                                     const q3a::lowering::TIRProperty& selected,
                                     const q3a::MemoryBudget& memory, std::string_view engine,
                                     std::uint64_t depth, bool activation = false,
                                     std::optional<std::uint64_t> maximum_search_queries = std::nullopt,
                                     std::uint64_t minimum_feasibility_bound = 0);

q3a::replay::FrameView proof_replay_view(const std::vector<q3a::replay::Frame>& trace,
                                        const ProofCommand& command) {
    if (!command.has_control()) return q3a::replay::FrameView(trace);
    return {trace.size(), [&trace, &command](std::size_t index) -> const q3a::replay::Frame& {
        command.check_control();
        return trace.at(index);
    }};
}

void write_run_record(const std::filesystem::path& destination, std::string_view payload) {
    const auto stage = destination.parent_path() /
        (".q3a-record-" + std::to_string(q3a::process_id()) + "-" +
         std::to_string(ProofCommand::Clock::now().time_since_epoch().count()));
    const auto native_stage = q3a::bundle::detail::windows_file_path(stage);
    const auto native_target = q3a::bundle::detail::windows_file_path(destination);
#ifdef _WIN32
    const auto file = CreateFileW(native_stage.c_str(), GENERIC_WRITE, 0, nullptr,
        CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot stage run record");
    DWORD written = 0;
    const auto complete = WriteFile(file, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr) &&
        written == payload.size() && FlushFileBuffers(file);
    const auto closed = CloseHandle(file);
    if (!complete || !closed || !MoveFileExW(native_stage.c_str(), native_target.c_str(), MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(native_stage.c_str());
        throw std::runtime_error("cannot publish run record without replacing an existing path");
    }
#else
    const auto fd = open(native_stage.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) throw std::runtime_error("cannot stage run record");
    while (!payload.empty()) {
        const auto count = write(fd, payload.data(), payload.size());
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) break;
        payload.remove_prefix(static_cast<std::size_t>(count));
    }
    const bool complete = payload.empty() && fsync(fd) == 0;
    const bool closed = close(fd) == 0;
    if (!complete || !closed || q3a::publish_no_replace(native_stage, native_target)) {
        unlink(native_stage.c_str());
        throw std::runtime_error("cannot publish run record without replacing an existing path");
    }
#endif
}

std::string read_text_file(const std::filesystem::path& path,
                           const std::string& description) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("cannot read " + description);
    const std::string content((std::istreambuf_iterator<char>(input)),
                              std::istreambuf_iterator<char>());
    if (input.bad()) throw std::runtime_error("failed while reading " + description);
    return content;
}

void copy_evidence_to_stream(const std::filesystem::path& path, std::ostream& output) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("cannot open staged evidence for copying");
    std::array<char, 64 * 1024> buffer;
    do {
        input.read(buffer.data(), buffer.size());
        output.write(buffer.data(), input.gcount());
        if (!output) throw std::runtime_error("failed while writing evidence copy");
    } while (input);
    if (input.bad() || !input.eof()) {
        throw std::runtime_error("failed while reading staged evidence");
    }
}

std::vector<q3a::bundle::ComponentFingerprint> component_fingerprints() {
    return {
        {"source_manager", q3a::build_info::kComponentHash_source_manager},
        {"frontend", q3a::build_info::kComponentHash_frontend},
        {"elaborator", q3a::build_info::kComponentHash_elaborator},
        {"lowering_sva", q3a::build_info::kComponentHash_lowering_sva},
        {"sat_bit_blaster", q3a::build_info::kComponentHash_sat_bit_blaster},
        {"witness_replay", q3a::build_info::kComponentHash_witness_replay},
        {"proof_checker", q3a::build_info::kComponentHash_proof_checker},
        {"result_bundle", q3a::build_info::kComponentHash_result_bundle},
        {"proof_cache", q3a::build_info::kComponentHash_proof_cache}
    };
}

void populate_bundle_identity(
    q3a::bundle::RunBundleRequest& request,
    const ProofCommand& command,
    const q3a::lowering::TIRModule& model,
    const std::filesystem::path& manifest_path,
    std::string serialized_model,
    bool proof_checker_used) {
    request.executable_path = gExecutablePath;
    request.compiler = q3a::build_info::kCompiler;
    request.build_id = q3a::build_info::kBuildId;
    request.components = component_fingerprints();
    request.run_configuration = command.run_configuration;
    request.model_schema = model.schema_version;
    request.model_json = std::move(serialized_model);
    request.project_manifest_content = read_text_file(manifest_path, "project manifest");
    for (const auto& property : model.properties) {
        if (property.kind == "assume") request.assumptions.push_back(property.name);
        if (property.name == request.property && property.kind != "assume") {
            request.sampling_clock = property.clock;
            request.property_signals = q3a::trace::PropertySignalIndex(model).for_property(property);
        }
    }
    request.checker_id = proof_checker_used
        ? q3a::checker::kCheckerId : "q3a-property-replay-0.1";
    request.checker_fingerprint = proof_checker_used
        ? q3a::build_info::kComponentHash_proof_checker
        : q3a::build_info::kComponentHash_witness_replay;
    request.checker_artifact_schema = proof_checker_used
        ? std::to_string(q3a::checker::kProofArtifactSchema) : "";
}

void write_bounded_feasibility_bundle(
    const q3a::ProjectInput& project, const q3a::lowering::TIRModule& model,
    const std::filesystem::path& manifest_path, const std::filesystem::path& destination,
    const std::string& property_name, std::uint64_t bound, bool boundary_incomplete,
    q3a::sat::Status feasibility, ProofCommand::Clock::time_point started,
    const q3a::sat::Solver& solver, const ProofCommand& command) {
    const bool inconsistent = feasibility == q3a::sat::Status::Unsatisfiable;
    q3a::bundle::RunBundleRequest request;
    request.output_directory = destination;
    request.command = "bmc";
    request.status = inconsistent ? "INCONSISTENT_MODEL_OR_ASSUMPTIONS" : "UNKNOWN";
    request.property = property_name;
    request.algorithm = "bounded-model-checking";
    request.detail = inconsistent
        ? "bounded model or assumptions are inconsistent before the property query"
        : "bounded model feasibility could not be decided within resource limits";
    request.boundary_obligations = boundary_incomplete ? "INCOMPLETE" : "COMPLETE";
    request.bound = bound;
    request.duration_ms = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            ProofCommand::Clock::now() - started).count());
    const q3a::sat::Limits default_limits;
    request.decision_limit = default_limits.decisions;
    request.propagation_limit = default_limits.propagations;
    populate_bundle_identity(request, command, model, manifest_path, q3a::lowering::serialize_tir(model), false);
    request.queries.push_back({
        "feasibility", "model-feasibility", "bounded-model-checking",
        property_name, bound, inconsistent ? "UNSAT" : "UNKNOWN",
        q3a::bundle::query_artifact_prefix(property_name) + ".feasibility.cnf", {},
        [&](std::ostream& output) { solver.write_dimacs(output); }});
    command.check_control(true);
    q3a::bundle::write_result_bundle(project, request);
}

void report_instances(
    const std::vector<q3a::elaboration::ElaboratedInstance>& instances,
    const std::string& parent_path = {}) {
    for (const auto& instance : instances) {
        const auto path = parent_path.empty()
            ? instance.instance_name
            : parent_path + "." + instance.instance_name;
        std::cout << "instance " << path << " module="
                  << instance.module_type << '\n';
        for (const auto& parameter : instance.parameters) {
            std::cout << "  parameter " << parameter.name << " value="
                      << q3a::elaboration::constant_value_text(parameter)
                      << " width=" << parameter.width << '\n';
        }
        for (const auto& localparam : instance.localparams) {
            std::cout << "  localparam " << localparam.name << " value="
                      << q3a::elaboration::constant_value_text(localparam)
                      << " width=" << localparam.width << '\n';
        }
        for (const auto& port : instance.ports) {
            std::cout << "  port "
                      << q3a::frontend::port_direction_name(port.direction) << ' '
                      << port.name << " width=" << port.width << '\n';
        }
        for (const auto& connection : instance.connections) {
            std::cout << "  connection " << connection.formal_port << " <- "
                      << connection.actual_expression << " width="
                      << connection.actual_width << " direction="
                      << q3a::frontend::port_direction_name(connection.direction) << '\n';
        }
        report_instances(instance.child_instances, path);
    }
}

void report_syntax(const q3a::frontend::SyntaxUnit& syntax, const std::string& name) {
    std::cout << "Q3A_SYNTAX_OK " << std::quoted(name) << " modules="
              << syntax.modules.size() << '\n';
    for (const auto& module : syntax.modules) {
        std::cout << "module " << module.name << ' '
                  << module.location.line << ':' << module.location.column
                  << " continuous_assignments=" << module.continuous_assignments.size()
                  << " processes=" << module.processes.size()
                  << " property_declarations=" << module.property_declarations.size()
                  << " property_checks=" << module.property_checks.size()
                  << " generate_items=" << module.generate_items.size() << '\n';
    }
    for (const auto& binding : syntax.binds) {
        std::cout << "bind " << binding.target << ' ' << binding.instance.module_type
                  << ' ' << binding.instance.instance_name << ' '
                  << binding.location.line << ':' << binding.location.column << '\n';
    }
    if (!syntax.standalone_declarations.empty() || !syntax.standalone_checks.empty()) {
        std::cout << "standalone property_declarations=" << syntax.standalone_declarations.size()
                  << " property_checks=" << syntax.standalone_checks.size() << '\n';
    }
}

int parse_and_report(const std::string& source, const std::string& name) {
    try {
        report_syntax(q3a::frontend::parse_source(q3a::frontend::tokenize(source, name)), name);
        return 0;
    } catch (const q3a::frontend::LexError& error) {
        std::cerr << "Q3A_LEX_ERROR " << error.what() << '\n';
    } catch (const q3a::frontend::ParseError& error) {
        report_parse_diagnostics(error);
    }
    return 1;
}

std::vector<q3a::frontend::SyntaxUnit> parse_project_units(
    const q3a::ProjectInput& project,
    std::optional<q3a::frontend::SyntaxProfile> requested_profile = std::nullopt,
    const std::function<void()>& checkpoint = {}) {
    const auto declared_profile = q3a::frontend::project_syntax_profile(project.profile_id).value();
    using q3a::frontend::SyntaxProfile;
    if (declared_profile == SyntaxProfile::EventMaskSynthesisDevelopment) {
        if (requested_profile != declared_profile) {
            throw std::invalid_argument(
                "event-mask synthesis profile requires a development event command. Use properties to list "
                "the goals or select a check, prove, or verify command for the project's Event Mask profile");
        }
    } else if (requested_profile && declared_profile != SyntaxProfile::Released) {
        throw std::invalid_argument("the selected command requires a baseline project profile");
    }
    return q3a::parse_project_sources(project, requested_profile.value_or(declared_profile), checkpoint);
}

std::vector<q3a::frontend::SyntaxUnit> parse_inspection_units(const q3a::ProjectInput& project) {
    const auto profile = q3a::frontend::project_syntax_profile(project.profile_id).value();
    return q3a::parse_project_sources(project, profile);
}

int elaborate_and_report(const q3a::ProjectInput& project) {
    try {
        const auto units = parse_inspection_units(project);
        const auto result = q3a::elaboration::elaborate_top(
            units, project.top_module, project.parameters,
            project.profile_id, project.input_hash);
        report_elaboration_warnings(result);
        std::cout << "Q3A_ELABORATED 1\n"
                  << "profile " << result.profile_id << '\n'
                  << "input_sha256 " << result.input_hash << '\n'
                  << "top " << result.top.name << '\n';
        for (const auto& parameter : result.top.parameters) {
            std::cout << "parameter " << parameter.name << " value="
                      << q3a::elaboration::constant_value_text(parameter)
                      << " type="
                      << q3a::elaboration::scalar_type_name(parameter.type)
                      << " width=" << parameter.width
                      << " signed=" << (parameter.is_signed ? 1 : 0) << '\n';
        }
        for (const auto& localparam : result.top.localparams) {
            std::cout << "localparam " << localparam.name << " value="
                      << q3a::elaboration::constant_value_text(localparam)
                      << " type="
                      << q3a::elaboration::scalar_type_name(localparam.type)
                      << " width=" << localparam.width
                      << " signed=" << (localparam.is_signed ? 1 : 0) << '\n';
        }
        for (const auto& port : result.top.ports) {
            std::cout << "port "
                      << q3a::frontend::port_direction_name(port.direction) << ' '
                      << port.name << " width=" << port.width
                      << " type=" << q3a::elaboration::scalar_type_name(port.type)
                      << " signed=" << (port.is_signed ? 1 : 0) << '\n';
        }
        for (const auto& signal : result.top.signals) {
            std::cout << "signal " << signal.name << " width=" << signal.width
                      << " type=" << q3a::elaboration::scalar_type_name(signal.type)
                      << " signed=" << (signal.is_signed ? 1 : 0) << '\n';
        }
        for (const auto& scope : result.top.generate_scopes) {
            std::cout << "generate " << scope.kind << " path="
                      << std::quoted(scope.path) << " selected="
                      << (scope.selected ? 1 : 0);
            if (scope.iteration_value) {
                std::cout << " index=" << *scope.iteration_value;
            }
            if (scope.kind == "for") {
                std::cout << " iterations=" << scope.iteration_count;
            }
            for (const auto& genvar : scope.genvar_values) {
                std::cout << " genvar " << genvar.first << "=" << genvar.second;
            }
            std::cout << '\n';
        }
        report_instances(result.top.instances);
        return 0;
    } catch (const q3a::frontend::LexError& error) {
        std::cerr << "Q3A_LEX_ERROR " << error.what() << '\n';
    } catch (const q3a::frontend::ParseError& error) {
        report_parse_diagnostics(error);
    } catch (const q3a::elaboration::ElaborationError& error) {
        std::cerr << "Q3A_ELABORATION_ERROR " << error.what() << '\n';
    } catch (const std::exception& error) {
        std::cerr << "Q3A_ELABORATION_ERROR " << error.what() << '\n';
    }
    return 1;
}

q3a::lowering::TIRModule lower_project_tir(const q3a::ProjectInput& project,
                                           std::vector<q3a::elaboration::TypedSignal>* ports = nullptr) {
    if (project.profile_id == q3a::frontend::kFourStateProfile) {
        throw q3a::lowering::LoweringError({std::string{}, 1, 1, 0},
            "four-state profile requires a four-state development command", q3a::frontend::InputDiagnosticKind::Unsupported);
    }
    const auto units = parse_project_units(project);
    const auto elaborated = q3a::elaboration::elaborate_top(
        units, project.top_module, project.parameters,
        project.profile_id, project.input_hash);
    if (ports) *ports = elaborated.top.ports;
    auto model = q3a::lowering::lower_continuous_assignments(units, elaborated);
    apply_initial_state_constraints(model, project);
    return model;
}

q3a::lowering::EventMaskModel lower_event_project(const q3a::ProjectInput& project,
    bool build_startup_image, const std::function<void()>& checkpoint,
    std::optional<std::string_view> liveness_target, std::map<std::string, std::string>* coverage_clocks);

q3a::lowering::TIRModule lower_inspection_tir(const q3a::ProjectInput& project) {
    if (q3a::frontend::is_event_mask_synthesis_profile(project.profile_id))
        return lower_event_project(project, true, {}, std::nullopt, nullptr).transition;
    return lower_project_tir(project);
}

int lower_and_report(const q3a::ProjectInput& project) {
    try {
        const auto lowered = lower_inspection_tir(project);
        std::cout << q3a::lowering::serialize_tir(lowered) << '\n';
        return 0;
    } catch (const q3a::frontend::LexError& error) {
        std::cerr << "Q3A_LEX_ERROR " << error.what() << '\n';
    } catch (const q3a::frontend::ParseError& error) {
        report_parse_diagnostics(error);
    } catch (const q3a::elaboration::ElaborationError& error) {
        std::cerr << "Q3A_ELABORATION_ERROR " << error.what() << '\n';
    } catch (const q3a::lowering::LoweringError& error) {
        std::cerr << "Q3A_LOWERING_ERROR " << error.what() << '\n';
    } catch (const std::exception& error) {
        std::cerr << "Q3A_LOWERING_ERROR " << error.what() << '\n';
    }
    return 1;
}

int transition_cnf_project(const q3a::ProjectInput& project,
                           std::uint64_t transition_count) {
    try {
        const auto lowered = lower_project_tir(project);
        q3a::sat::Solver solver;
        q3a::sat::TransitionCnfEncoder encoder(solver, lowered);
        encoder.encode(transition_count);

        std::cout << "c q3a_transition_cnf schema=" << lowered.schema_version
                  << " top=" << lowered.name
                  << " transitions=" << transition_count
                  << " frames=" << (transition_count + 1)
                  << " input_sha256=" << lowered.input_hash << '\n';
        for (std::size_t frame = 0; frame < encoder.frames().size(); ++frame) {
            encoder.frames()[frame].for_each([&](const auto& name, const auto& bits) {
                for (std::size_t bit = 0; bit < bits.size(); ++bit) {
                    std::cout << "c q3a_signal frame=" << frame
                              << " name=" << name
                              << " bit=" << bit
                              << " var=" << bits[bit] << '\n';
                }
            });
        }
        solver.write_dimacs(std::cout);
        return std::cout ? 0 : 1;
    } catch (const q3a::frontend::LexError& error) {
        std::cerr << "Q3A_LEX_ERROR " << error.what() << '\n';
    } catch (const q3a::frontend::ParseError& error) {
        report_parse_diagnostics(error);
    } catch (const q3a::elaboration::ElaborationError& error) {
        std::cerr << "Q3A_ELABORATION_ERROR " << error.what() << '\n';
    } catch (const q3a::lowering::LoweringError& error) {
        std::cerr << "Q3A_LOWERING_ERROR " << error.what() << '\n';
    } catch (const q3a::sat::BitBlastError& error) {
        std::cerr << "Q3A_BITBLAST_ERROR " << error.what() << '\n';
    } catch (const std::exception& error) {
        std::cerr << "Q3A_TRANSITION_CNF_ERROR " << error.what() << '\n';
    }
    return 1;
}

struct InductionObligation {
    q3a::checker::ProofStatus status = q3a::checker::ProofStatus::Unknown;
    std::uint64_t search_nodes = 0;
    std::uint64_t proof_records = 0;
    bool replay_validated = false;
    bool engine_error = false;
    std::string_view resource_limit;
    std::string cache_key;
    std::string cache_status;
    std::string cache_diagnostic;
    std::size_t failure_frame = static_cast<std::size_t>(-1);
    std::filesystem::path staged_cnf;
    std::filesystem::path staged_artifact;
    // Keep verified staging files write-locked through result publication.
    std::unique_ptr<q3a::WriteLockedInput> locked_cnf;
    std::unique_ptr<q3a::WriteLockedInput> locked_artifact;
    std::filesystem::path staged_witness;
    std::filesystem::path staged_index;
    std::string diagnostic;
};

class InductionProofStaging {
public:
    explicit InductionProofStaging(const std::filesystem::path& prefix) {
        auto requested_parent = prefix.parent_path();
#ifdef _WIN32
        const auto* scratch = _wgetenv(L"Q3A_SCRATCH_DIR");
#else
        const auto* scratch = std::getenv("Q3A_SCRATCH_DIR");
#endif
        if (scratch && *scratch) {
            requested_parent = scratch;
        }
        const auto absolute = std::filesystem::absolute(
            requested_parent.empty() ? std::filesystem::path(".") : requested_parent);
        std::error_code parent_error;
        const auto parent = q3a::bundle::detail::canonical_directory(absolute, parent_error);
        if (parent_error) {
            throw std::system_error(parent_error,
                "cannot resolve the induction proof staging parent: " + absolute.u8string());
        }
        const auto nonce = std::chrono::high_resolution_clock::now().time_since_epoch().count();
        for (int attempt = 0; attempt < 8; ++attempt) {
            auto path = parent / (".q3ap-" + std::to_string(nonce) + "-" + std::to_string(attempt));
            if (std::filesystem::create_directory(path)) {
                directory_ = std::move(path);
                return;
            }
        }
        throw std::runtime_error("cannot create an exclusive induction proof staging directory");
    }

    InductionProofStaging(const InductionProofStaging&) = delete;
    InductionProofStaging& operator=(const InductionProofStaging&) = delete;

    ~InductionProofStaging() {
        std::error_code ignored;
        for (const auto* name : {"base.raw", "step.raw", "base.checked", "step.checked",
                                 "base.cnf", "step.cnf", "base.witness.txt", "step.witness.txt",
                                 "base.trace.q3atrace", "step.trace.q3atrace"}) {
            std::filesystem::remove(directory_ / name, ignored);
        }
        std::filesystem::remove(directory_, ignored);
    }

    std::filesystem::path body(bool base) const {
        return directory_ / (base ? "base.raw" : "step.raw");
    }

    std::filesystem::path artifact(bool base) const {
        return directory_ / (base ? "base.checked" : "step.checked");
    }

    std::filesystem::path cnf(bool base) const {
        return directory_ / (base ? "base.cnf" : "step.cnf");
    }

    std::filesystem::path witness(bool base) const {
        return directory_ / (base ? "base.witness.txt" : "step.witness.txt");
    }

    std::filesystem::path indexed_witness(bool base) const {
        return directory_ / (base ? "base.trace.q3atrace" : "step.trace.q3atrace");
    }

private:
    std::filesystem::path directory_;
};

bool is_supported_induction_property(
    const q3a::lowering::TIRProperty& property) {
    return q3a::lowering::bounded_induction_property_horizon(property).has_value();
}

int prove_inductive_project(const q3a::ProjectInput& project,
                            const std::filesystem::path& manifest_path,
                            const std::string& property_name,
                            const std::filesystem::path& output_prefix,
                            const std::filesystem::path& bundle_directory,
                            const std::filesystem::path& cache_directory,
                            std::uint64_t induction_depth,
                            const q3a::trace::CaptureRequest& capture,
                            ProofCommand& command) {
    try {
        const auto run_started = std::chrono::steady_clock::now();
        command.loaded(project);
        command.enter_stage("elaboration");
        const auto memory_budget = command.budget();
        memory_budget.check();
        q3a::checker::CheckerLimits checker_limits;
        checker_limits.check_memory = [&](std::uint64_t pending) { memory_budget.check(pending); };
        if (induction_depth == 0 || induction_depth > 10000) {
            throw std::invalid_argument(
                "induction depth must be between 1 and the transition-frame limit 10000");
        }
        const auto lowered = lower_project_tir(project);
        command.completed("model_elaborated");
        memory_budget.check();
        const auto target = std::find_if(
            lowered.properties.begin(), lowered.properties.end(),
            [&](const q3a::lowering::TIRProperty& candidate) {
                return candidate.name == property_name;
            });
        if (target == lowered.properties.end()) {
            throw std::invalid_argument("unknown property name '" + property_name + "'");
        }
        if (target->kind != "assert") {
            throw std::invalid_argument(
                "k-induction target must be an assertion property");
        }
        if (!is_supported_induction_property(*target)) {
            constexpr auto message =
                "k-induction supports scalar and bounded fixed-delay linear sequence assertions/implications with positive repetition; delayed properties cannot use guarded $past";
            std::cerr << "Q3A_INDUCTION_ERROR " << message << '\n';
            return command.reject_input("UNSUPPORTED", "Q3A_INDUCTION_PROFILE", target->location, message);
        }
        if (command.product_cli) {
            set_proof_configuration(command,
                project, lowered, *target, memory_budget, "induction", induction_depth);
        }
        command.enter_stage("induction_obligations");
        const auto feasibility_bound = q3a::induction_feasibility_bound(lowered, *target, induction_depth);

        // The induction queries include the negated goal. Their UNSAT
        // results alone cannot distinguish a proof from an empty environment.
        {
            q3a::sat::Solver feasibility_solver([&memory_budget](std::uint64_t pending) {
                memory_budget.check(pending);
            });
            q3a::sat::TransitionCnfEncoder feasibility_encoder(feasibility_solver, lowered);
            feasibility_encoder.encode(feasibility_bound);
            feasibility_encoder.constrain_assumptions();
            std::optional<q3a::sat::TransitionCnfEncoder::AssertionQuery> activation_query;
            if (command.product_cli || !bundle_directory.empty()) {
                activation_query = feasibility_encoder.add_assertion_violation(property_name);
            }
            if (command.product_cli) {
                command.activation = ProofCommand::Activation{feasibility_bound,
                    feasibility_encoder.boundary_incomplete(*activation_query)};
            }
            const auto feasible = feasibility_solver.solve_incremental();
            command.environment_feasibility = ProofCommand::EnvironmentFeasibility{
                feasibility_bound, feasible.status};
            if (feasible.status == q3a::sat::Status::Unsatisfiable) {
                if (command.activation) command.activation->feasibility = "UNSAT";
                if (!bundle_directory.empty()) {
                    write_bounded_feasibility_bundle(project, lowered, manifest_path, bundle_directory,
                        property_name, feasibility_bound, feasibility_encoder.boundary_incomplete(*activation_query),
                        feasible.status, run_started, feasibility_solver, command);
                    command.bundle_created(bundle_directory);
                }
                command.progress << "Q3A_INDUCTION_STATUS INCONSISTENT_MODEL_OR_ASSUMPTIONS\n"
                                 << "Q3A_INDUCTION_FEASIBILITY_BOUND " << feasibility_bound << '\n';
                return command.finish(1, ProofExit::Inconclusive, "INCONSISTENT_MODEL_OR_ASSUMPTIONS");
            }
            if (feasible.status == q3a::sat::Status::Unknown) {
                if (command.activation) command.activation->feasibility = "UNKNOWN";
                command.progress << "Q3A_INDUCTION_FEASIBILITY UNKNOWN\n";
                return command.finish_resource(3, "search");
            }
            if (command.activation) {
                command.activation->feasibility = "SAT";
                const auto result = feasibility_encoder.assertion_activity(*activation_query, feasible.assignment);
                command.activation->activity = result == q3a::sat::Status::Satisfiable ? "REACHED" :
                    result == q3a::sat::Status::Unsatisfiable ? "NOT_REACHED" : "UNKNOWN";
            }
        }

        q3a::trace::CaptureSignals capture_signals;
        if (!bundle_directory.empty() || command.product_cli) {
            capture_signals = q3a::trace::select_capture_signals(lowered, *target, capture);
        }
        std::string serialized_model = q3a::lowering::serialize_tir(lowered);
        const auto model_hash = q3a::sha256_hex(serialized_model);
        const InductionProofStaging proof_staging(output_prefix);

        const auto build_obligation = [&](bool base) {
            InductionObligation result;
            q3a::sat::Solver solver([&memory_budget](std::uint64_t pending) {
                memory_budget.check(pending);
            });
            q3a::sat::TransitionCnfEncoder encoder(solver, lowered);
            encoder.encode_induction_obligation(
                *target, induction_depth, base);
            result.staged_cnf = proof_staging.cnf(base);
            {
                std::ofstream cnf_output(result.staged_cnf, std::ios::binary);
                if (!cnf_output) throw std::runtime_error("cannot open staged induction CNF");
                solver.write_dimacs(cnf_output);
                cnf_output.close();
                if (!cnf_output) throw std::runtime_error("failed while writing staged induction CNF");
            }
            const auto cnf_hash = q3a::sha256_generated(
                [&](std::ostream& output) { solver.write_dimacs(output); });
            result.locked_cnf = std::make_unique<q3a::WriteLockedInput>(result.staged_cnf);
            if (q3a::sha256_stream(result.locked_cnf->stream()) != cnf_hash) {
                throw std::runtime_error("staged induction CNF differs from the solver query");
            }
            result.locked_cnf->rewind();
            const auto query_kind = induction_depth == 1
                ? (base ? std::string("induction-base") : std::string("induction-step"))
                : ("induction-k" + std::to_string(induction_depth) +
                   (base ? "-base" : "-step"));
            const q3a::checker::ArtifactMetadata metadata{
                query_kind, q3a::checker::kCheckerId,
                model_hash, cnf_hash};
            q3a::cache::ProofIdentity cache_identity;
            cache_identity.profile_id = project.profile_id;
            cache_identity.input_sha256 = lowered.input_hash;
            cache_identity.manifest_sha256 = project.manifest_sha256;
            cache_identity.model_sha256 = model_hash;
            cache_identity.model_schema = lowered.schema_version;
            cache_identity.build_id = q3a::build_info::kBuildId;
            cache_identity.checker_fingerprint =
                q3a::build_info::kComponentHash_proof_checker;
            cache_identity.algorithm = "k-induction-cdcl-rup";
            cache_identity.property = property_name;
            cache_identity.obligation = base ? "base" : "step";
            cache_identity.solver_options =
                "decisions=1000000;propagations=10000000;proof_records=1000000;drat=1";
            cache_identity.depth = induction_depth;
            bool proof_cache_hit = false;
            if (!cache_directory.empty()) {
                const auto cached_proof_path = proof_staging.artifact(base);
                auto cached = q3a::cache::lookup_checked_proof(
                    cache_directory, cache_identity, result.staged_cnf, metadata,
                    checker_limits, cached_proof_path);
                result.cache_key = cached.key;
                if (cached.state == q3a::cache::LookupState::Hit) {
                    result.locked_artifact =
                        std::make_unique<q3a::WriteLockedInput>(cached_proof_path);
                    if (q3a::sha256_stream(result.locked_artifact->stream()) !=
                        cached.artifact_sha256) {
                        throw std::runtime_error("staged cache proof differs from the checked artifact");
                    }
                    result.status = q3a::checker::ProofStatus::Unsatisfiable;
                    result.staged_artifact = cached_proof_path;
                    result.proof_records = cached.proof_records;
                    result.cache_status = "HIT";
                    result.cache_diagnostic = cached.message;
                    result.diagnostic =
                        "cached DRAT proof passed current independent checker";
                    proof_cache_hit = true;
                } else if (cached.state == q3a::cache::LookupState::ResourceLimited) {
                    result.cache_status = "RESOURCE_LIMIT";
                    result.resource_limit = "proof_check";
                    result.diagnostic = cached.message;
                    return result;
                } else {
                    result.cache_status = cached.state == q3a::cache::LookupState::Rejected
                        ? "REJECTED" : "MISS";
                    result.cache_diagnostic = cached.message;
                }
            } else {
                result.cache_status = "DISABLED";
            }
            if (proof_cache_hit) return result;

            q3a::sat::Limits sat_limits;
            sat_limits.decisions = 1000000;
            sat_limits.propagations = 10000000;
            sat_limits.record_drat_proof = true;
            sat_limits.proof_records = 1000000;
            const auto body_path = proof_staging.body(base);
            std::ofstream proof_body(body_path, std::ios::binary);
            if (!proof_body) throw std::runtime_error("cannot open staged proof body");
            sat_limits.proof_sink = [&](const std::vector<q3a::sat::Literal>& clause) {
                for (const auto literal : clause) proof_body << literal << ' ';
                proof_body << "0\n";
                if (!proof_body) throw std::runtime_error("failed while recording staged proof");
            };
            const auto sat_result = solver.solve(sat_limits);
            proof_body.close();
            if (!proof_body) throw std::runtime_error("failed while closing staged proof");
            if (sat_result.status == q3a::sat::Status::Satisfiable) {
                std::vector<q3a::replay::Frame> replay_trace;
                replay_trace.reserve(encoder.frames().size());
                for (std::size_t frame = 0; frame < encoder.frames().size(); ++frame) {
                    q3a::replay::Frame decoded_frame;
                    encoder.frames()[frame].for_each([&](const auto& name, const auto& bits) {
                        q3a::lowering::PackedValue value(bits.size(), 0);
                        for (std::size_t bit = 0; bit < bits.size(); ++bit) {
                            const auto literal = bits[bit];
                            const auto variable = static_cast<std::size_t>(
                                literal < 0 ? -static_cast<std::int64_t>(literal) : literal);
                            if (sat_result.assignment[variable] < 0) {
                                throw std::logic_error(
                                    "SAT solver left a T-IR signal bit unassigned");
                            }
                            const bool bit_value = sat_result.assignment[variable] != 0;
                            if (literal < 0 ? !bit_value : bit_value) {
                                value.set_bit(bit);
                            }
                        }
                        decoded_frame.emplace(name, value);
                    });
                    replay_trace.push_back(std::move(decoded_frame));
                }
                const auto obligation = base ? q3a::replay::InductionObligation::Base
                                             : q3a::replay::InductionObligation::Step;
                const auto replay = q3a::replay::validate_induction_countermodel_view(
                    lowered, proof_replay_view(replay_trace, command), property_name,
                    static_cast<std::size_t>(induction_depth), obligation);
                if (!replay.validated) {
                    result.status = q3a::checker::ProofStatus::Unknown;
                    result.search_nodes = sat_result.decisions;
                    result.engine_error = true;
                    result.diagnostic =
                        "SAT model failed independent induction witness replay: " +
                        replay.message;
                    return result;
                }
                result.status = q3a::checker::ProofStatus::Satisfiable;
                result.replay_validated = true;
                result.failure_frame = replay.failure_frame;
                result.staged_witness = proof_staging.witness(base);
                std::ofstream text_output(result.staged_witness, std::ios::binary);
                q3a::bundle::write_induction_witness_text(text_output, lowered, replay_trace,
                    property_name, obligation, induction_depth, replay.failure_frame,
                    model_hash, metadata.query_sha256);
                text_output.close();
                if (!text_output) throw std::runtime_error("cannot close staged induction witness");
                if (!bundle_directory.empty() || (base && command.product_cli)) {
                    result.staged_index = proof_staging.indexed_witness(base);
                    std::ofstream indexed_output(result.staged_index, std::ios::binary);
                    q3a::trace::write_indexed_trace(indexed_output, lowered, replay_trace,
                                                   property_name, replay.failure_frame);
                    indexed_output.close();
                    if (!indexed_output) throw std::runtime_error("cannot close staged indexed induction witness");
                }
                result.search_nodes = sat_result.decisions;
                result.diagnostic = "SAT model independently replayed and saved as witness";
                return result;
            }
            if (sat_result.status == q3a::sat::Status::Unknown) {
                result.status = q3a::checker::ProofStatus::Unknown;
                result.search_nodes = sat_result.decisions;
                result.diagnostic = "induction query SAT search limit reached";
                result.resource_limit = "search";
                return result;
            }
            result.search_nodes = sat_result.decisions + sat_result.conflicts;
            if (sat_result.proof_record_count == 0) {
                result.engine_error = true;
                result.diagnostic = "CDCL SAT query did not provide a complete RUP refutation";
                return result;
            }

            const auto artifact_path = proof_staging.artifact(base);
            {
                std::ifstream body_input(body_path, std::ios::binary);
                std::ofstream artifact_output(artifact_path, std::ios::binary);
                if (!body_input || !artifact_output) {
                    throw std::runtime_error("cannot open staged induction proof");
                }
                const auto written = q3a::checker::write_drat_artifact(
                    body_input, sat_result.proof_record_count, metadata, artifact_output);
                artifact_output.close();
                if (!written.accepted || !artifact_output) {
                    throw std::runtime_error("cannot write induction proof artifact: " + written.message);
                }
            }
            result.locked_artifact = std::make_unique<q3a::WriteLockedInput>(artifact_path);
            const auto checked = q3a::checker::verify_drat_artifact(
                result.locked_cnf->stream(), result.locked_artifact->stream(),
                metadata, checker_limits);
            if (!checked.accepted) {
                if (checked.resource_limited) {
                    result.resource_limit = "proof_check";
                    result.diagnostic = checked.message;
                    return result;
                }
                throw std::runtime_error(
                    "independent DRAT checker rejected generated obligation: " + checked.message);
            }
            result.status = q3a::checker::ProofStatus::Unsatisfiable;
            result.proof_records = checked.proof_records;
            result.staged_artifact = artifact_path;
            result.diagnostic = "CDCL RUP refutation passed independent DRAT checking";
            if (!cache_directory.empty()) {
                try {
                    const auto saved = q3a::cache::store_checked_proof(
                        cache_directory, cache_identity, result.staged_cnf, artifact_path,
                        metadata, checker_limits);
                    result.cache_status = saved.stored ? "STORED" : "STORE_FAILED";
                    result.cache_diagnostic = saved.message;
                } catch (const q3a::MemoryBudgetExceeded& error) {
                    result.cache_status = "STORE_FAILED";
                    result.cache_diagnostic = error.what();
                }
            }
            return result;
        };

        auto base = build_obligation(true);
        if (base.status != q3a::checker::ProofStatus::Unknown) command.completed("induction_base_resolved");
        auto step = build_obligation(false);
        if (step.status != q3a::checker::ProofStatus::Unknown) command.completed("induction_step_resolved");
        memory_budget.check();
        std::filesystem::path base_cnf_path = output_prefix;
        base_cnf_path += ".base.cnf";
        std::filesystem::path base_proof_path = output_prefix;
        base_proof_path += ".base.q3adrat";
        std::filesystem::path step_cnf_path = output_prefix;
        step_cnf_path += ".step.cnf";
        std::filesystem::path step_proof_path = output_prefix;
        step_proof_path += ".step.q3adrat";
        std::filesystem::path base_witness_path = output_prefix;
        base_witness_path += ".base.witness.txt";
        std::filesystem::path step_witness_path = output_prefix;
        step_witness_path += ".step.witness.txt";
        const std::vector<std::filesystem::path> output_paths{
            base_cnf_path, base_proof_path, step_cnf_path, step_proof_path,
            base_witness_path, step_witness_path};
        const auto native_output = [](const std::filesystem::path& path) {
            return q3a::bundle::detail::absolute_windows_file_path(path);
        };
        for (const auto& path : output_paths) {
            std::error_code error;
            if (std::filesystem::exists(native_output(path), error) && !error) {
                throw std::runtime_error(
                    "induction output already exists: " + path.u8string());
            }
            if (error) {
                throw std::system_error(error, "cannot inspect induction output path: " + path.u8string());
            }
        }

        command.check_control(true);
        std::filesystem::copy_file(base.staged_cnf, native_output(base_cnf_path));
        std::filesystem::copy_file(step.staged_cnf, native_output(step_cnf_path));
        const auto publish_proof = [&](const auto& path, const InductionObligation& obligation) {
            if (obligation.status != q3a::checker::ProofStatus::Unsatisfiable) return;
            std::filesystem::copy_file(obligation.staged_artifact, native_output(path));
        };
        publish_proof(base_proof_path, base);
        publish_proof(step_proof_path, step);
        if (!base.staged_witness.empty())
            std::filesystem::copy_file(base.staged_witness, native_output(base_witness_path));
        if (!step.staged_witness.empty())
            std::filesystem::copy_file(step.staged_witness, native_output(step_witness_path));

        const auto save_result_bundle = [&](const std::string& status,
                                            const std::string& detail) {
            q3a::bundle::RunBundleRequest request;
            request.output_directory = bundle_directory;
            if (request.output_directory.empty()) {
                if (!command.product_cli || status != "FAIL") return;
                request.output_directory = default_witness_directory();
            }
            request.command = "k-induction";
            request.status = status;
            request.property = property_name;
            request.algorithm = "k-induction";
            request.detail = detail;
            request.bound = induction_depth;
            request.duration_ms = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - run_started).count());
            request.decision_limit = 1000000;
            request.propagation_limit = 10000000;
            request.checker_id = q3a::checker::kCheckerId;
            request.checker_fingerprint = q3a::build_info::kComponentHash_proof_checker;
            request.checker_artifact_schema =
                std::to_string(q3a::checker::kProofArtifactSchema);
            populate_bundle_identity(
                request, command, lowered, manifest_path, std::move(serialized_model), true);
            for (auto* entry : {&base, &step}) {
                const bool is_base = entry == &base;
                const auto name = is_base ? std::string("base") : std::string("step");
                const auto query_kind = induction_depth == 1
                    ? (is_base ? std::string("induction-base") : std::string("induction-step"))
                    : ("induction-k" + std::to_string(induction_depth) +
                       (is_base ? "-base" : "-step"));
                const auto query_status = entry->status == q3a::checker::ProofStatus::Unsatisfiable
                    ? std::string("UNSAT_CHECKED")
                    : entry->status == q3a::checker::ProofStatus::Satisfiable
                        ? std::string("SAT_REPLAY_VALIDATED") : std::string("UNKNOWN");
                request.queries.push_back({
                        name, query_kind, "k-induction", property_name,
                    induction_depth, query_status,
                    q3a::bundle::query_artifact_prefix(property_name) + "." + name + ".cnf", {},
                    [entry](std::ostream& output) {
                        copy_evidence_to_stream(entry->staged_cnf, output);
                    }});
                if (!entry->staged_artifact.empty()) {
                    request.artifacts.push_back({
                        q3a::bundle::property_artifact_prefix(property_name) + name + ".q3adrat",
                        "checked_drat_proof", [entry](std::ostream& output) {
                            copy_evidence_to_stream(entry->staged_artifact, output);
                        }});
                }
                if (!entry->staged_witness.empty()) {
                    request.artifacts.push_back({
                        q3a::bundle::property_artifact_prefix(property_name) + name + ".witness.txt",
                        "replay_validated_witness", [entry](std::ostream& output) {
                            copy_evidence_to_stream(entry->staged_witness, output);
                        }});
                }
                if (!entry->staged_index.empty()) {
                    request.artifacts.push_back({
                        q3a::bundle::property_artifact_prefix(property_name) + name + ".trace.q3atrace",
                        q3a::trace::kIndexedInductionRole, [entry](std::ostream& output) {
                            copy_evidence_to_stream(entry->staged_index, output);
                        }});
                }
            }
            if (!base.staged_index.empty() || !step.staged_index.empty()) {
                request.artifacts.push_back({
                    "trace/capture.json", q3a::trace::kCaptureRole, [&](std::ostream& output) {
                        q3a::trace::write_capture_manifest(output, property_name, capture, capture_signals);
                    }});
            }
            q3a::bundle::write_result_bundle(project, request);
            command.bundle_created(request.output_directory);
        };

        const auto report_obligation = [&command](const char* name,
                                          const InductionObligation& obligation) {
            const char* status = obligation.status == q3a::checker::ProofStatus::Unsatisfiable
                ? "UNSAT" : obligation.status == q3a::checker::ProofStatus::Satisfiable
                ? "SAT" : "UNKNOWN";
            command.progress << "Q3A_INDUCTION_OBLIGATION " << name << ' ' << status << '\n';
            if (!obligation.cache_status.empty()) {
                command.progress << "Q3A_INDUCTION_CACHE " << name << ' '
                          << obligation.cache_status;
                if (!obligation.cache_key.empty()) {
                    command.progress << " key=" << obligation.cache_key;
                }
                if (!obligation.cache_diagnostic.empty()) {
                    command.progress << " detail=" << std::quoted(obligation.cache_diagnostic);
                }
                command.progress << '\n';
            }
            if (obligation.status == q3a::checker::ProofStatus::Unsatisfiable) {
                command.progress << "Q3A_INDUCTION_OBLIGATION " << name << " CHECKED records="
                          << obligation.proof_records << '\n';
            } else if (obligation.status == q3a::checker::ProofStatus::Satisfiable &&
                       obligation.replay_validated) {
                command.progress << "Q3A_INDUCTION_REPLAY " << name << " VALIDATED frame="
                          << obligation.failure_frame << '\n';
            } else if (!obligation.diagnostic.empty()) {
                command.progress << "Q3A_INDUCTION_DIAGNOSTIC " << name << ' '
                          << obligation.diagnostic << '\n';
            }
        };
        report_obligation("base", base);
        report_obligation("step", step);
        command.progress << "Q3A_INDUCTION_DEPTH " << induction_depth << '\n'
                  << "Q3A_INDUCTION_BASE_FRAMES 0.." << (induction_depth - 1) << '\n'
                  << "Q3A_INDUCTION_STEP_FRAMES 0.." << induction_depth << '\n'
                  << "Q3A_INDUCTION_PROPERTY " << std::quoted(property_name) << '\n'
                  << "Q3A_INDUCTION_MODEL_SHA256 " << model_hash << '\n'
                  << "Q3A_INDUCTION_INPUT_SHA256 " << lowered.input_hash << '\n'
                  << "Q3A_INDUCTION_CHECKER_ID " << q3a::checker::kCheckerId << '\n'
                  << "Q3A_INDUCTION_MODEL_SCHEMA " << lowered.schema_version << '\n'
                  << "Q3A_INDUCTION_CNF_BASE " << std::quoted(base_cnf_path.u8string()) << '\n'
                  << "Q3A_INDUCTION_CNF_STEP " << std::quoted(step_cnf_path.u8string()) << '\n';
        if (!base.staged_witness.empty()) {
            command.progress << "Q3A_INDUCTION_WITNESS_BASE "
                      << std::quoted(base_witness_path.u8string()) << '\n';
        }
        if (!step.staged_witness.empty()) {
            command.progress << "Q3A_INDUCTION_WITNESS_STEP "
                      << std::quoted(step_witness_path.u8string()) << '\n';
        }
        if (base.status == q3a::checker::ProofStatus::Unsatisfiable &&
            step.status == q3a::checker::ProofStatus::Unsatisfiable) {
            save_result_bundle("PROVEN", "base and induction step are UNSAT and checked");
            command.progress << "Q3A_INDUCTION_STATUS PROVEN\n"
                      << "Q3A_INDUCTION_CERTIFICATE INDUCTIVE_PROOF_ACCEPTED\n"
                      << "Q3A_INDUCTION_SCOPE GENERATED_TIR_MODEL\n"
                      << "Q3A_INDUCTION_PROOF_BASE "
                      << std::quoted(base_proof_path.u8string()) << '\n'
                      << "Q3A_INDUCTION_PROOF_STEP "
                      << std::quoted(step_proof_path.u8string()) << '\n';
            return command.finish(0, ProofExit::Conclusive, "PROVEN");
        }
        if (base.status == q3a::checker::ProofStatus::Satisfiable &&
            base.replay_validated) {
            save_result_bundle("FAIL", "base counterexample passed independent replay");
            command.progress << "Q3A_INDUCTION_STATUS FAIL\n"
                      << "Q3A_INDUCTION_CERTIFICATE COUNTEREXAMPLE_REPLAYED\n"
                      << "Q3A_INDUCTION_SCOPE GENERATED_TIR_MODEL\n"
                      << "Q3A_INDUCTION_COUNTEREXAMPLE_FRAME "
                      << base.failure_frame << '\n';
            return command.finish(0, ProofExit::Conclusive, "FAIL");
        }
        if (base.status == q3a::checker::ProofStatus::Unknown ||
            step.status == q3a::checker::ProofStatus::Unknown) {
            save_result_bundle("UNKNOWN", "an induction obligation is inconclusive");
            command.progress << "Q3A_INDUCTION_STATUS UNKNOWN\n";
            if (base.status == q3a::checker::ProofStatus::Unknown &&
                !base.diagnostic.empty()) {
                command.progress << "Q3A_INDUCTION_BASE_DIAGNOSTIC "
                          << std::quoted(base.diagnostic) << '\n';
            }
            if (step.status == q3a::checker::ProofStatus::Unknown &&
                !step.diagnostic.empty()) {
                command.progress << "Q3A_INDUCTION_STEP_DIAGNOSTIC "
                          << std::quoted(step.diagnostic) << '\n';
            }
            const bool engine_error = base.engine_error || step.engine_error;
            const auto limit = !base.resource_limit.empty() ? base.resource_limit : step.resource_limit;
            if (!engine_error && !limit.empty()) return command.finish_resource(3, limit);
            return command.finish(3, engine_error ? ProofExit::EngineError : ProofExit::Inconclusive,
                engine_error ? "ENGINE_ERROR" : "UNKNOWN");
        }
        save_result_bundle("NOT_" + std::to_string(induction_depth) + "_INDUCTIVE",
            "induction step is satisfiable; model may be unreachable");
        command.progress << "Q3A_INDUCTION_STATUS NOT_" << induction_depth
                  << "_INDUCTIVE\n";
        return command.finish(0, ProofExit::Inconclusive,
            "NOT_" + std::to_string(induction_depth) + "_INDUCTIVE");
    } catch (const std::exception&) {
        return finish_proof_diagnostic(command, ProofOperation::Induction);
    }
}

void validate_trace_output_path(
    const std::filesystem::path& output_path, const std::filesystem::path& manifest_path,
    const q3a::ProjectInput& project, const std::string& format) {
    const auto normalized_output = std::filesystem::absolute(output_path).lexically_normal();
    const auto normalized_manifest = std::filesystem::absolute(manifest_path).lexically_normal();
    std::error_code path_error;
    if (!std::filesystem::exists(normalized_output, path_error) || path_error) return;
    if (std::filesystem::equivalent(normalized_output, normalized_manifest, path_error) && !path_error) {
        throw std::invalid_argument(format + " output path must not overwrite the project manifest");
    }
    for (const auto* roster : {&project.sources, &project.headers}) {
        for (const auto& source : *roster) {
            path_error.clear();
            const auto source_path = std::filesystem::weakly_canonical(
                normalized_manifest.parent_path() / std::filesystem::u8path(source.relative_path), path_error);
            if (path_error) {
                throw std::runtime_error("cannot resolve an RTL source while checking " + format + " output path");
            }
            if (std::filesystem::equivalent(normalized_output, source_path, path_error) && !path_error) {
                throw std::invalid_argument(format + " output path must not overwrite an RTL source file");
            }
        }
    }
}

void write_bounded_trace_vcd(
    const std::filesystem::path& output_path,
    const std::filesystem::path& manifest_path,
    const q3a::ProjectInput& project,
    const q3a::lowering::TIRModule& module,
    const std::vector<q3a::replay::Frame>& trace,
    const q3a::trace::CaptureSignals& emitted_signals) {
    validate_trace_output_path(output_path, manifest_path, project, "VCD");

    std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
    if (!output) throw std::runtime_error("cannot open VCD output path");
    q3a::trace::write_witness_vcd(output, module, q3a::replay::FrameView(trace), emitted_signals);
    output.close();
    if (!output) throw std::runtime_error("failed while closing VCD trace");
}

std::string html_escape(const std::string& value) {
    std::string result;
    result.reserve(value.size());
    for (const char character : value) {
        switch (character) {
        case '&': result += "&amp;"; break;
        case '<': result += "&lt;"; break;
        case '>': result += "&gt;"; break;
        case '"': result += "&quot;"; break;
        case '\'': result += "&#39;"; break;
        default: result += character; break;
        }
    }
    return result;
}

std::string javascript_string(const std::string& value) {
    return q3a::quote_json_string(value, q3a::JsonStringFormat::Embedded);
}

void write_bounded_trace_html(
    const std::filesystem::path& output_path,
    const std::filesystem::path& manifest_path,
    const q3a::ProjectInput& project,
    const q3a::lowering::TIRModule& module,
    const std::vector<q3a::replay::Frame>& trace,
    std::size_t candidate_frame,
    const q3a::trace::CaptureSignals& emitted_signals) {
    validate_trace_output_path(output_path, manifest_path, project, "HTML");

    std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
    if (!output) throw std::runtime_error("cannot open waveform HTML output path");
    const std::unordered_set<std::string> clocks(module.clocks.begin(), module.clocks.end());

    output << "<!doctype html>\n<html lang=\"en\"><head><meta charset=\"utf-8\">\n"
           << "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">\n"
           << "<title>Q3AFormal waveform â€” " << html_escape(module.name) << "</title>\n"
           << R"HTML(<style>
:root{color-scheme:light;--ink:#18212f;--muted:#5c6675;--line:#d5dbe3;--accent:#147d78;--paper:#fff;--wash:#f4f7fa}
*{box-sizing:border-box}body{margin:0;background:var(--wash);color:var(--ink);font:14px/1.45 system-ui,Segoe UI,Arial,sans-serif}
header{padding:18px 22px;background:var(--paper);border-bottom:1px solid var(--line)}h1{font-size:20px;margin:0 0 4px}.sub{color:var(--muted)}
.toolbar{position:sticky;top:0;z-index:2;display:flex;flex-wrap:wrap;gap:12px;align-items:center;padding:12px 22px;background:#fff;border-bottom:1px solid var(--line)}
input[type=search]{width:min(360px,90vw);padding:8px 10px;border:1px solid #aeb9c7;border-radius:5px;font:inherit}
input[type=range]{width:min(420px,65vw);accent-color:var(--accent)}button{padding:7px 11px;border:1px solid #aeb9c7;border-radius:5px;background:#fff;color:var(--ink);cursor:pointer}
#cursor{font-variant-numeric:tabular-nums;font-weight:650;min-width:118px}.hint{color:var(--muted)}main{padding:16px 22px}.status{margin:0 0 10px;color:var(--muted)}
.viewport{overflow:auto;background:#fff;border:1px solid var(--line);border-radius:6px;max-height:72vh}.wave{display:block}.lane{fill:#fff}.grid{stroke:#e5e9ee;stroke-width:1}.axis{stroke:#9aa6b5;stroke-width:1}.waveform{fill:none;stroke:#101820;stroke-width:2}.bus{fill:#fff;stroke:#101820;stroke-width:1.6}.cursorline{stroke:var(--accent);stroke-width:2}.label{fill:#263241;font-size:13px}.value{fill:#17212d;font-size:12px;font-family:ui-monospace,Consolas,monospace}.tick{fill:#586577;font-size:11px}.cursorbox{fill:#e8f5f2;stroke:var(--accent)}
@media(max-width:640px){header,.toolbar,main{padding-left:12px;padding-right:12px}}
</style></head><body><header><h1>Q3AFormal waveform</h1><div class=\"sub\">Module: )HTML"
           << html_escape(module.name)
           << R"HTML( Â· Sampling events represent abstract positive edges. Sampled clock bits are shown separately.</div></header>
<div class="toolbar"><input id="filter" type="search" placeholder="Filter signals by name" aria-label="Filter signals">
<label for="frame">Cursor</label><input id="frame" type="range" min="0" value="0">
<span id="cursor">Frame 0</span><button id="home" type="button">First frame</button><button id="witness" type="button">Witness frame</button>
<span class="hint">Click the waveform to move the cursor. Vector values are shown in hexadecimal.</span></div>
<main><p id="status" class="status"></p><div class="viewport" id="viewport"><svg id="wave" class="wave" role="img" aria-label="Digital signal waveforms"></svg></div></main>
<script>
const traceFrames = )HTML" << trace.size() << R"HTML(;
const witnessFrame = )HTML" << candidate_frame << R"HTML(;
const sampleClockNames = [)HTML";
    for (std::size_t i = 0; i < module.clocks.size(); ++i) {
        if (i != 0) output << ',';
        output << javascript_string(module.clocks[i]);
    }
    output << R"HTML(];
const signalData = [)HTML";
    for (std::size_t signal_index = 0;
         signal_index < emitted_signals.size(); ++signal_index) {
        const auto& signal = *emitted_signals[signal_index];
        if (signal_index != 0) output << ',';
        output << "{name:" << javascript_string(clocks.count(signal.name)
                       ? signal.name + " (sampled bit)" : signal.name)
               << ",width:" << signal.width << ",values:[";
        for (std::size_t frame = 0; frame < trace.size(); ++frame) {
            if (frame != 0) output << ',';
            output << javascript_string(trace.at(frame).at(signal.name).binary(signal.width));
        }
        output << "]}";
    }
    output << R"HTML(];
const svg=document.getElementById('wave'), slider=document.getElementById('frame');
const filter=document.getElementById('filter'), status=document.getElementById('status');
const cursor=document.getElementById('cursor'), spacing=28, left=220, top=34, lane=72, maxVisible=64;
slider.max=String(Math.max(0,traceFrames-1));
slider.value=String(witnessFrame);
const eventRows=sampleClockNames.map(clock=>({name:'posedge '+clock,event:true}));
const escapeText=s=>String(s).replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
function hex(bits){let n=BigInt('0b'+bits);return '0x'+n.toString(16).toUpperCase().padStart(Math.ceil(bits.length/4),'0')}
function render(){
 const selected=Math.max(0,Math.min(traceFrames-1,Number(slider.value)||0));
 cursor.textContent=`Frame ${selected} Â· ${selected} ns`;
 const query=filter.value.trim().toLowerCase();
 const matches=eventRows.concat(signalData).filter(s=>s.name.toLowerCase().includes(query));
 const visible=matches.slice(0,maxVisible), width=Math.max(900,left+40+Math.max(1,traceFrames-1)*spacing);
 const height=top+visible.length*lane+32;
 status.textContent=`${matches.length} matching signals Â· showing ${visible.length}${matches.length>maxVisible?' (first 64; filter to narrow the list)':''} Â· ${traceFrames} frames`;
 let out=`<rect x="0" y="0" width="${width}" height="${height}" fill="#fff"/>`;
 for(let f=0;f<traceFrames;f+=Math.max(1,Math.ceil(traceFrames/40))){const x=left+f*spacing;out+=`<line class="grid" x1="${x}" y1="${top-12}" x2="${x}" y2="${height-15}"/><text class="tick" x="${x+3}" y="18">${f}</text>`}
 out+=`<line class="axis" x1="${left}" y1="${top-10}" x2="${left}" y2="${height-15}"/>`;
 visible.forEach((s,row)=>{
   const y=top+row*lane, yHigh=y+14, yLow=y+48;
   const displayName=s.name.length>24?s.name.slice(0,21)+'â€¦':s.name;
   if(s.event){
     out+=`<text class="label" x="10" y="${y+27}">${escapeText(displayName)}</text><text class="value" x="10" y="${y+48}">sampling event</text>`;
     let marks='';
     for(let f=0;f<traceFrames;f++){
       const x=left+f*spacing;
       marks+=` M ${x} ${yHigh+20} V ${yHigh} m -4 4 l 4 -4 l 4 4`;
     }
     out+=`<path class="waveform" d="${marks}"/>`;
     return;
   }
   const current=s.width===1?`1'b${s.values[selected]}`:hex(s.values[selected]);
   out+=`<line class="grid" x1="0" y1="${y+lane-3}" x2="${width}" y2="${y+lane-3}"/><text class="label" x="10" y="${y+27}" title="${escapeText(s.name)}">${escapeText(displayName)}</text><text class="value" x="10" y="${y+48}">${current}</text>`;
   if(s.width===1){let d=`M ${left} ${s.values[0]==='1'?yHigh:yLow}`;for(let f=1;f<traceFrames;f++){const x=left+f*spacing,prev=s.values[f-1]==='1'?yHigh:yLow,next=s.values[f]==='1'?yHigh:yLow;d+=` L ${x} ${prev} L ${x} ${next}`}d+=` L ${left+Math.max(1,traceFrames-1)*spacing+12} ${s.values[traceFrames-1]==='1'?yHigh:yLow}`;out+=`<path class="waveform" d="${d}"/>`}
   else{let start=0;for(let f=1;f<=traceFrames;f++){if(f<traceFrames&&s.values[f]===s.values[start])continue;const x1=left+start*spacing,x2=left+Math.max(start+1,f)*spacing,w=Math.max(1,x2-x1);out+=`<rect class="bus" x="${x1}" y="${y+12}" width="${w}" height="38" rx="3"/>`;if(w>38)out+=`<text class="value" text-anchor="middle" x="${(x1+x2)/2}" y="${y+36}">${hex(s.values[start])}</text>`;start=f}}
   const cx=left+selected*spacing;out+=`<line class="cursorline" x1="${cx}" y1="${y+4}" x2="${cx}" y2="${y+lane-8}"/>`;
 });
 const witnessX=left+witnessFrame*spacing;
 out+=`<line x1="${witnessX}" y1="24" x2="${witnessX}" y2="${height-15}" stroke="#ae5020" stroke-dasharray="4 4"><title>Witness frame ${witnessFrame}</title></line>`;
 svg.setAttribute('width',String(width));svg.setAttribute('height',String(height));svg.setAttribute('viewBox',`0 0 ${width} ${height}`);svg.innerHTML=out;
}
slider.addEventListener('input',render);filter.addEventListener('input',render);
document.getElementById('home').addEventListener('click',()=>{slider.value='0';render()});
document.getElementById('witness').addEventListener('click',()=>{slider.value=String(witnessFrame);render()});
svg.addEventListener('click',event=>{const point=svg.createSVGPoint();point.x=event.clientX;point.y=event.clientY;const p=point.matrixTransform(svg.getScreenCTM().inverse());slider.value=String(Math.max(0,Math.min(traceFrames-1,Math.round((p.x-left)/spacing))));render()});
render();
</script></body></html>
)HTML";
    if (!output) throw std::runtime_error("failed while writing waveform HTML output");
}

static std::optional<std::size_t> bounded_candidate(
    const std::vector<q3a::sat::Literal>& goals, const std::vector<std::size_t>& goal_frames,
    const std::vector<std::int8_t>& assignment) {
    for (std::size_t i = 0; i < goals.size(); ++i) {
        const auto literal = goals[i];
        const auto variable = static_cast<std::size_t>(literal < 0 ? -static_cast<std::int64_t>(literal) : literal);
        if (assignment.at(variable) == (literal > 0 ? 1 : 0)) return goal_frames.at(i);
    }
    return std::nullopt;
}

static bool decode_bounded_frames(const q3a::sat::TransitionCnfEncoder& encoder,
    const std::vector<std::int8_t>& assignment, std::vector<q3a::replay::Frame>& trace) {
    trace.resize(encoder.frames().size());
    for (std::size_t frame = 0; frame < trace.size(); ++frame) {
        bool unassigned = false;
        encoder.frames()[frame].for_each([&](const auto& name, const auto& bits) {
            q3a::lowering::PackedValue value(bits.size(), 0);
            for (std::size_t bit = 0; bit < bits.size(); ++bit) {
                const auto state = assignment.at(static_cast<std::size_t>(bits[bit]));
                if (state < 0) {
                    unassigned = true;
                    return;
                }
                if (state != 0) value.set_bit(bit);
            }
            trace[frame].emplace(name, std::move(value));
        });
        if (unassigned) return false;
    }
    return true;
}

struct BoundedCoverWitness {
    const std::vector<q3a::replay::Frame>& trace;
    std::size_t endpoint;
};

int bounded_check_project(const q3a::ProjectInput& project,
                          const std::filesystem::path& manifest_path,
                          const std::string& property_name,
                          std::uint64_t transition_count,
                          const std::filesystem::path& vcd_output,
                          const std::filesystem::path& html_output,
                          const std::filesystem::path& bundle_directory,
                          const q3a::trace::CaptureRequest& capture,
                          ProofCommand& command,
                          const q3a::lowering::TIRModule* derived_model = nullptr,
                          const q3a::lowering::TIRModule* source_model = nullptr,
                          bool archive_contradiction_only = false,
                          const BoundedCoverWitness* shared_witness = nullptr) {
    try {
        const auto run_started = std::chrono::steady_clock::now();
        command.loaded(project);
        command.enter_stage("elaboration");
        const auto memory_budget = command.budget();
        memory_budget.check();
        if (derived_model && !source_model) {
            throw std::logic_error("activation replay requires the original source model");
        }
        std::optional<q3a::lowering::TIRModule> original_model;
        if (!source_model) original_model.emplace(lower_project_tir(project));
        const auto& source_tir = source_model ? *source_model : *original_model;
        command.completed("model_elaborated");
        memory_budget.check();
        const auto selected_property = std::find_if(
            source_tir.properties.begin(), source_tir.properties.end(),
            [&](const q3a::lowering::TIRProperty& candidate) {
                return candidate.name == property_name &&
                    (candidate.kind == "assert" || candidate.kind == "cover");
            });
        if (selected_property == source_tir.properties.end()) {
            const auto named_property = std::find_if(
                source_tir.properties.begin(), source_tir.properties.end(),
                [&](const q3a::lowering::TIRProperty& candidate) {
                    return candidate.name == property_name;
                });
            if (named_property == source_tir.properties.end()) {
                throw std::invalid_argument("unknown assertion or cover property name '" +
                    property_name + "'");
            }
            throw std::invalid_argument(
                "bounded query target must have kind 'assert' or 'cover'");
        }
        if (q3a::lowering::is_eventual_response(*selected_property)) {
            return command.reject_input("UNSUPPORTED", "Q3A_BMC_PROFILE", selected_property->location,
                "s_eventually requires dev-check-liveness");
        }
        const bool is_cover = selected_property->kind == "cover";
        const bool activation = derived_model || (command.engine == "bmc" && command.activation_analysis);
        const bool endpoint = command.endpoint_analysis;
        if ((activation || endpoint) && is_cover) {
            throw std::invalid_argument("activation and endpoint analysis require an assertion");
        }
        const bool match = is_cover || endpoint;
        std::optional<q3a::lowering::TIRModule> activation_model;
        if (activation && !derived_model) {
            activation_model.emplace(q3a::pdr::activation_model(source_tir, property_name));
            derived_model = &*activation_model;
        }
        const auto& lowered = activation ? *derived_model : source_tir;
        if (shared_witness && (!is_cover || activation || archive_contradiction_only ||
                shared_witness->trace.size() != transition_count + 1 ||
                shared_witness->endpoint >= shared_witness->trace.size())) {
            throw std::logic_error("invalid shared BMC cover evidence");
        }
        q3a::trace::CaptureSignals capture_signals;
        const bool save_default_witness = command.product_cli && !match && !activation;
        if (!vcd_output.empty() || !html_output.empty() || !bundle_directory.empty() || save_default_witness) {
            capture_signals = q3a::trace::select_capture_signals(source_tir, *selected_property, capture);
        }
        if (command.product_cli && command.engine == "bmc") {
            set_proof_configuration(command,
                project, source_tir, *selected_property, memory_budget, "bmc", transition_count, activation);
        }
        command.enter_stage("bounded_query");
        q3a::sat::Solver solver([&memory_budget](std::uint64_t pending) {
            memory_budget.check(pending);
        }, use_compact_bmc_clause_storage(transition_count));
        q3a::sat::TransitionCnfEncoder encoder(solver, lowered);
        encoder.encode(transition_count, true,
            use_compact_bmc_frame_aliasing(transition_count));
        encoder.constrain_assumptions();
        q3a::sat::TransitionCnfEncoder::AssertionQuery assertion_query;
        q3a::sat::TransitionCnfEncoder::CoverQuery cover_query;
        if (match) {
            cover_query = endpoint ? encoder.add_assertion_endpoint(property_name) :
                encoder.add_cover_hit(property_name);
        } else {
            assertion_query = encoder.add_assertion_violation(property_name);
        }
        const bool boundary_incomplete = match
            ? encoder.boundary_incomplete(cover_query)
            : encoder.boundary_incomplete(assertion_query);
        if (endpoint) {
            command.endpoint = ProofCommand::Endpoint{
                selected_property->location, transition_count, boundary_incomplete};
        } else if (command.product_cli && !is_cover) {
            command.activation = ProofCommand::Activation{transition_count, boundary_incomplete};
        }

        std::filesystem::path written_bundle;
        const auto report_bundle_created = [&] {
            if (!written_bundle.empty()) command.bundle_created(written_bundle);
        };
        const auto save_feasibility_bundle = [&](q3a::sat::Status status) {
            if (bundle_directory.empty() || activation || endpoint) return;
            write_bounded_feasibility_bundle(project, lowered, manifest_path, bundle_directory,
                property_name, transition_count, boundary_incomplete, status, run_started, solver, command);
            written_bundle = bundle_directory;
        };

        q3a::sat::Result feasibility;
        if (shared_witness) feasibility.status = q3a::sat::Status::Satisfiable;
        else feasibility = solver.solve_incremental();
        const auto& prior_feasibility = command.environment_feasibility;
        if (!archive_contradiction_only &&
            (feasibility.status == q3a::sat::Status::Unsatisfiable ||
            !prior_feasibility || prior_feasibility->status != q3a::sat::Status::Satisfiable ||
            (feasibility.status == q3a::sat::Status::Satisfiable &&
             transition_count > prior_feasibility->bound))) {
            command.environment_feasibility = ProofCommand::EnvironmentFeasibility{
                transition_count, feasibility.status};
        }
        if (feasibility.status != q3a::sat::Status::Unknown) command.completed("feasibility_decided");
        memory_budget.check();
        if (feasibility.status == q3a::sat::Status::Unsatisfiable) {
            if (command.activation) command.activation->feasibility = "UNSAT";
            save_feasibility_bundle(feasibility.status);
            command.progress << "Q3A_BMC_STATUS INCONSISTENT_MODEL_OR_ASSUMPTIONS\n"
                      << "Q3A_BMC_PROPERTY " << std::quoted(property_name) << '\n'
                      << "Q3A_BMC_BOUND transitions=" << transition_count
                      << " frames=" << (transition_count + 1) << '\n'
                      << "Q3A_BMC_BOUNDARY_OBLIGATIONS "
                      << (boundary_incomplete ? "INCOMPLETE" : "COMPLETE") << '\n';
            report_bundle_created();
            return command.finish(0, ProofExit::Inconclusive, "INCONSISTENT_MODEL_OR_ASSUMPTIONS");
        }
        if (feasibility.status == q3a::sat::Status::Unknown) {
            if (command.activation) command.activation->feasibility = "UNKNOWN";
            if (!archive_contradiction_only) save_feasibility_bundle(feasibility.status);
            command.progress << "Q3A_BMC_STATUS UNKNOWN\n"
                      << "Q3A_BMC_PROPERTY " << std::quoted(property_name) << '\n'
                      << "Q3A_BMC_BOUNDARY_OBLIGATIONS "
                      << (boundary_incomplete ? "INCOMPLETE" : "COMPLETE") << '\n';
            report_bundle_created();
            return command.finish_resource(3, "search");
        }
        if (archive_contradiction_only) {
            throw std::runtime_error("PDR environment contradiction did not reproduce in the source prefix");
        }

        std::string vacuity = "NOT_APPLICABLE";
        if (activation && command.activation) command.activation->feasibility = "SAT";
        if (!match && !activation) {
            const auto activity = encoder.assertion_activity(assertion_query, feasibility.assignment);
            vacuity = activity == q3a::sat::Status::Satisfiable ? "NONVACUOUS" :
                activity == q3a::sat::Status::Unsatisfiable ? "VACUOUS" : "UNKNOWN";
            if (command.activation) {
                command.activation->feasibility = "SAT";
                command.activation->activity = activity == q3a::sat::Status::Satisfiable ? "REACHED" :
                    activity == q3a::sat::Status::Unsatisfiable ? "NOT_REACHED" : "UNKNOWN";
            }
        }
        feasibility = {};

        solver.add_clause(match ? cover_query.hit_literals :
            assertion_query.violation_literals);
        q3a::sat::Result result;
        if (shared_witness) result.status = q3a::sat::Status::Satisfiable;
        else result = solver.solve_incremental();
        const auto query_variable_count = solver.variable_count();
        const auto query_clause_count = solver.clause_count();
        const bool satisfiable = result.status == q3a::sat::Status::Satisfiable;
        if (activation && command.activation && result.status == q3a::sat::Status::Unsatisfiable) {
            command.activation->activity = "NOT_REACHED";
            vacuity = boundary_incomplete ? "UNKNOWN" : "VACUOUS";
        }
        const bool bundle_will_be_written =
            (!bundle_directory.empty() && ((!activation && !endpoint) || satisfiable)) ||
            (save_default_witness && satisfiable);
        if (result.status != q3a::sat::Status::Satisfiable) {
            std::vector<std::int8_t>().swap(result.assignment);
            encoder.release_frame_storage();
        }
        if (!bundle_will_be_written) solver.release_clause_storage();
        memory_budget.check();
        std::vector<q3a::replay::Frame> local_trace;
        const auto& decoded_trace = shared_witness ? shared_witness->trace : local_trace;
        std::size_t candidate_frame = 0;
        bool waveform_written = false;
        bool waveform_html_written = false;
        if (result.status == q3a::sat::Status::Satisfiable) {
            if (shared_witness) {
                candidate_frame = shared_witness->endpoint;
            } else {
                const auto candidate = bounded_candidate(
                    match ? cover_query.hit_literals : assertion_query.violation_literals,
                    match ? cover_query.hit_frames : assertion_query.violation_frames, result.assignment);
                if (!candidate) {
                    std::cerr << "Q3A_BMC_REPLAY_ERROR SAT model has no active property-goal literal\n";
                    return command.finish(1, ProofExit::EngineError, "ENGINE_ERROR");
                }
                candidate_frame = *candidate;
                if (!decode_bounded_frames(encoder, result.assignment, local_trace)) {
                    std::cerr << "Q3A_BMC_REPLAY_ERROR SAT model left a signal bit unassigned\n";
                    return command.finish(1, ProofExit::EngineError, "ENGINE_ERROR");
                }
            }
            // The replay trace now owns the decoded values; retaining the
            // solver's one-byte-per-variable assignment would duplicate data
            // throughout replay, waveform export, and bundle publication.
            std::vector<std::int8_t>().swap(result.assignment);
            encoder.release_frame_storage();
            command.completed("bounded_query_decided");
            command.enter_stage("witness_replay");
            const auto replay_view = proof_replay_view(decoded_trace, command);
            const auto replay = endpoint
                ? q3a::replay::validate_bounded_endpoint_view(
                    lowered, replay_view, property_name, candidate_frame)
                : is_cover ? q3a::replay::validate_bounded_cover_view(
                    lowered, replay_view, property_name, candidate_frame)
                : q3a::replay::validate_bounded_counterexample_view(
                    lowered, replay_view, property_name, candidate_frame);
            if (!replay.validated) {
                std::cerr << "Q3A_BMC_REPLAY_ERROR " << replay.message << '\n';
                return command.finish(1, ProofExit::EngineError, "ENGINE_ERROR");
            }
            if (replay.boundary_incomplete != boundary_incomplete) {
                std::cerr << "Q3A_BMC_REPLAY_ERROR inconsistent temporal boundary\n";
                return command.finish(1, ProofExit::EngineError, "ENGINE_ERROR");
            }
            if (endpoint) command.endpoint->witness_frame = candidate_frame;
            if (!match) {
                vacuity = "NONVACUOUS";
                if (command.activation) {
                    command.activation->activity = "REACHED";
                    if (activation) command.activation->witness_frame = candidate_frame;
                }
            }
            command.completed("witness_replayed");
            command.check_control(true);
            memory_budget.check();
            if (!vcd_output.empty()) {
                write_bounded_trace_vcd(
                    vcd_output, manifest_path, project, lowered, decoded_trace, capture_signals);
                waveform_written = true;
            }
            if (!html_output.empty()) {
                write_bounded_trace_html(
                    html_output, manifest_path, project, lowered, decoded_trace, candidate_frame, capture_signals);
                waveform_html_written = true;
            }
        }
        const char* status = "UNKNOWN";
        if (satisfiable) {
            status = endpoint ? "ENDPOINT_REACHED" : is_cover ? "COVERED" :
                activation ? "ACTIVATION_REACHED" : "BOUNDED_FAIL";
        } else if (result.status == q3a::sat::Status::Unsatisfiable) {
            status = endpoint ? "ENDPOINT_BOUNDED_MISS" : activation ? "ACTIVATION_BOUNDED_MISS" :
                is_cover ? "UNKNOWN" : "BOUNDED_PASS";
        }
        if (result.status != q3a::sat::Status::Satisfiable) {
            if (result.status == q3a::sat::Status::Unsatisfiable) command.completed("bounded_query_decided");
            command.check_control(true);
        }
        if (bundle_will_be_written) {
            q3a::bundle::RunBundleRequest request;
            request.output_directory = bundle_directory.empty()
                ? default_witness_directory() : bundle_directory;
            request.command = "bmc";
            request.status = status;
            request.property = property_name;
            request.algorithm = "bounded-model-checking";
            request.detail = endpoint ? "replay-validated assertion endpoint" :
                activation ? "replay-validated assertion activation" : "validated bounded query result";
            request.vacuity = vacuity;
            request.boundary_obligations = boundary_incomplete ? "INCOMPLETE" : "COMPLETE";
            request.bound = transition_count;
            request.duration_ms = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - run_started).count());
            const q3a::sat::Limits default_limits;
            request.decision_limit = default_limits.decisions;
            request.propagation_limit = default_limits.propagations;
            populate_bundle_identity(
                request, command, source_tir, manifest_path,
                q3a::lowering::serialize_tir(source_tir), false);
            const auto query_status = result.status == q3a::sat::Status::Satisfiable
                ? "SAT_REPLAY_VALIDATED" : result.status == q3a::sat::Status::Unsatisfiable
                    ? "UNSAT" : "UNKNOWN";
            request.queries.push_back({
                "property", endpoint ? "assertion-endpoint" :
                    activation ? "assertion-activation" : is_cover ? "cover" : "assertion",
                "bounded-model-checking", property_name, transition_count,
                query_status, q3a::bundle::query_artifact_prefix(property_name) + ".cnf", {},
                [&](std::ostream& output) { solver.write_dimacs(output); }});
            const auto* cross = is_cover && satisfiable
                ? q3a::bundle::find_coverage_cross(source_tir, property_name) : nullptr;
            if (result.status == q3a::sat::Status::Satisfiable) {
                if (cross) {
                    request.artifacts.push_back({q3a::bundle::cross_witness_path(property_name),
                        q3a::bundle::kCrossWitnessRole, [&](std::ostream& output) {
                            q3a::bundle::write_cross_witness(output, source_tir, *cross,
                                decoded_trace.at(candidate_frame), property_name, candidate_frame);
                        }});
                }
                request.artifacts.push_back({
                    "trace/capture.json", q3a::trace::kCaptureRole,
                    [&](std::ostream& output) {
                        q3a::trace::write_capture_manifest(output, property_name, capture, capture_signals);
                    }});
                request.artifacts.push_back({
                    q3a::bundle::property_artifact_prefix(property_name) + "trace.json",
                    "replay_validated_trace",
                    [&](std::ostream& output) {
                        q3a::bundle::write_trace_json(
                            output, decoded_trace, property_name, candidate_frame);
                    }});
                request.artifacts.push_back({
                    q3a::bundle::property_artifact_prefix(property_name) + "trace.q3atrace",
                    q3a::trace::kIndexedTraceRole,
                    [&](std::ostream& output) {
                        q3a::trace::write_indexed_trace(
                            output, source_tir, decoded_trace, property_name, candidate_frame);
                    }});
            }
            if (waveform_written && !vcd_output.empty()) {
                request.artifacts.push_back({
                    "trace/" + property_name + ".vcd", "vcd_export",
                    [&](std::ostream& output) { copy_evidence_to_stream(vcd_output, output); }});
            }
            if (waveform_html_written && !html_output.empty()) {
                request.artifacts.push_back({
                    "trace/" + property_name + ".html", "waveform_html_viewer",
                    [&](std::ostream& output) { copy_evidence_to_stream(html_output, output); }});
            }
            q3a::bundle::write_result_bundle(project, request);
            solver.release_clause_storage();
            written_bundle = request.output_directory;
            if (cross) command.cross_witness = std::filesystem::absolute(written_bundle) /
                std::filesystem::u8path(q3a::bundle::cross_witness_path(property_name));
        }
        command.progress << "Q3A_BMC_STATUS " << status << '\n'
                  << "Q3A_BMC_PROPERTY " << std::quoted(property_name) << '\n'
                  << "Q3A_BMC_BOUND transitions=" << transition_count
                  << " frames=" << (transition_count + 1) << '\n'
                  << "Q3A_BMC_STATS variables=" << query_variable_count
                  << " clauses=" << query_clause_count
                  << " decisions=" << result.decisions
                  << " propagations=" << result.propagations
                  << " conflicts=" << result.conflicts
                  << " learned=" << result.learned_clauses
                  << " backjumps=" << result.backjumps
                  << " nonchrono_backjumps=" << result.nonchronological_backjumps << '\n';
        if (endpoint) {
            command.progress << "Q3A_BMC_BOUNDARY_OBLIGATIONS "
                      << (boundary_incomplete ? "INCOMPLETE" : "COMPLETE") << '\n';
        } else if (is_cover) {
            command.progress << "Q3A_BMC_COVER_SCOPE BOUNDED"
                      << " boundary_limited="
                      << (boundary_incomplete ? "yes" : "no") << '\n'
                      << "Q3A_BMC_COVER_RESULT "
                      << (result.status == q3a::sat::Status::Satisfiable
                          ? "WITNESS_FOUND"
                          : result.status == q3a::sat::Status::Unsatisfiable
                              ? "NOT_FOUND_WITHIN_BOUND" : "INCONCLUSIVE") << '\n';
        } else {
            command.progress << "Q3A_BMC_VACUITY " << vacuity << '\n'
                      << "Q3A_BMC_BOUNDARY_OBLIGATIONS "
                      << (boundary_incomplete ? "INCOMPLETE" : "COMPLETE") << '\n';
        }
        if (!vcd_output.empty()) {
            if (waveform_written) {
                command.progress << "Q3A_BMC_WAVEFORM WRITTEN\n"
                          << "Q3A_BMC_WAVEFORM_PATH "
                          << std::quoted(vcd_output.u8string()) << '\n';
            } else {
                command.progress << "Q3A_BMC_WAVEFORM NOT_WRITTEN reason=no_validated_witness\n";
            }
        }
        if (!html_output.empty()) {
            if (waveform_html_written) {
                command.progress << "Q3A_BMC_WAVEFORM_HTML WRITTEN\n"
                          << "Q3A_BMC_WAVEFORM_HTML_PATH "
                          << std::quoted(html_output.u8string()) << '\n';
            } else {
                command.progress << "Q3A_BMC_WAVEFORM_HTML NOT_WRITTEN reason=no_validated_witness\n";
            }
        }
        if (result.status == q3a::sat::Status::Satisfiable) {
            command.progress << "Q3A_BMC_REPLAY VALIDATED\n"
                      << (endpoint ? "Q3A_BMC_ENDPOINT_WITNESS frame=" :
                          activation ? "Q3A_BMC_ACTIVATION_WITNESS frame=" :
                          is_cover ? "Q3A_BMC_COVER_WITNESS frame="
                                   : "Q3A_BMC_COUNTEREXAMPLE_CANDIDATE frame=")
                      << candidate_frame << '\n';
            for (std::size_t frame = 0; frame < decoded_trace.size(); ++frame) {
                command.progress << "Q3A_BMC_TRACE_FRAME frame=" << frame << '\n';
                for (const auto& signal : lowered.signals) {
                    command.progress << "Q3A_BMC_TRACE_SIGNAL frame=" << frame
                              << " name=" << signal.name
                              << " width=" << signal.width
                              << " value=0x" << decoded_trace[frame].at(signal.name).hex() << '\n';
                }
            }
        }
        report_bundle_created();
        if (result.status == q3a::sat::Status::Satisfiable) {
            return command.finish(0, ProofExit::Conclusive, status);
        }
        if (result.status == q3a::sat::Status::Unknown) {
            return command.finish_resource(3, "search");
        }
        return command.finish(0, ProofExit::Inconclusive,
            is_cover ? "BOUNDED_COVER_MISS" : status);
    } catch (const std::exception&) {
        return finish_proof_diagnostic(command, ProofOperation::Bmc);
    }
}

bool parse_limit(const std::string& text, std::uint64_t& value) {
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    return !text.empty() && parsed.ec == std::errc{} &&
        parsed.ptr == text.data() + text.size();
}

bool parse_pdr_query_limit(const std::string& text, std::uint64_t& value) {
    return parse_limit(text, value) && value != 0 && value <= std::numeric_limits<std::size_t>::max();
}

int solve_dimacs_file(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "Q3A_SAT_ERROR --sat-dimacs requires an input file\n";
        return 2;
    }
    q3a::sat::Limits limits;
    std::vector<q3a::sat::Literal> assumptions;
    for (int index = 3; index < argc;) {
        const std::string option(argv[index++]);
        if (option == "--assume") {
            if (index >= argc) {
                std::cerr << "Q3A_SAT_ERROR --assume requires a signed literal\n";
                return 2;
            }
            std::int64_t literal = 0;
            const std::string text(argv[index++]);
            const auto parsed = std::from_chars(
                text.data(), text.data() + text.size(), literal);
            if (text.empty() || parsed.ec != std::errc{} ||
                parsed.ptr != text.data() + text.size() || literal == 0 ||
                literal < std::numeric_limits<q3a::sat::Literal>::min() ||
                literal > std::numeric_limits<q3a::sat::Literal>::max()) {
                std::cerr << "Q3A_SAT_ERROR invalid signed assumption literal '"
                          << text << "'\n";
                return 2;
            }
            assumptions.push_back(static_cast<q3a::sat::Literal>(literal));
            continue;
        }
        if (index >= argc) {
            std::cerr << "Q3A_SAT_ERROR option '" << option
                      << "' is missing its value\n";
            return 2;
        }
        std::uint64_t value = 0;
        if (!parse_limit(argv[index++], value)) {
            std::cerr << "Q3A_SAT_ERROR invalid non-negative limit '"
                      << argv[index - 1] << "'\n";
            return 2;
        }
        if (option == "--decision-limit") {
            limits.decisions = value;
        } else if (option == "--propagation-limit") {
            limits.propagations = value;
        } else {
            std::cerr << "Q3A_SAT_ERROR unknown SAT option '" << option << "'\n";
            return 2;
        }
    }

    const std::filesystem::path path = std::filesystem::u8path(argv[2]);
    std::ifstream input(path);
    if (!input) {
        std::cerr << "Q3A_SAT_ERROR cannot open DIMACS input\n";
        return 1;
    }
    try {
        auto solver = q3a::sat::read_dimacs(input);
        const auto result = solver.solve(limits, assumptions);
        std::cout << "Q3A_SAT_STATUS " << q3a::sat::status_name(result.status) << '\n'
                  << "Q3A_SAT_STATS variables=" << solver.variable_count()
                  << " clauses=" << solver.clause_count()
                  << " assumptions=" << assumptions.size()
                  << " decisions=" << result.decisions
                  << " propagations=" << result.propagations
                  << " conflicts=" << result.conflicts
                  << " learned=" << result.learned_clauses
                  << " backjumps=" << result.backjumps
                  << " nonchrono_backjumps=" << result.nonchronological_backjumps << '\n';
        if (result.status == q3a::sat::Status::Satisfiable) {
            std::cout << "Q3A_SAT_MODEL v";
            for (std::uint32_t variable = 1;
                 variable <= solver.variable_count(); ++variable) {
                std::cout << ' ' << (result.assignment[variable] == 0
                    ? -static_cast<std::int64_t>(variable)
                    : static_cast<std::int64_t>(variable));
            }
            std::cout << " 0\n";
        }
        return result.status == q3a::sat::Status::Unknown ? 3 : 0;
    } catch (const q3a::sat::DimacsError& error) {
        std::cerr << "Q3A_SAT_INPUT_ERROR " << error.what() << '\n';
    } catch (const std::exception& error) {
        std::cerr << "Q3A_SAT_ERROR " << error.what() << '\n';
    }
    return 1;
}

int run_proof_command(int argc, const char* const* argv, ProofCommand& command,
                      const q3a::ProjectInput* preloaded = nullptr) {
    if (argc >= 2 && std::string(argv[1]) == "--prove-inductive") {
        if (argc < 7 || std::string(argv[3]) != "--property") {
            std::cerr << "Q3A_INDUCTION_ERROR usage: --prove-inductive <project.q3a> "
                         "--property <scalar-assertion> [--k <positive-depth>] "
                         "--output-prefix <path-prefix> [--bundle-dir <directory>] "
                         "[--cache-dir <directory>] [--trace-all] [--trace-signal <name> ...]\n";
            return 2;
        }
        std::uint64_t induction_depth = 1;
        int option_index = 5;
        if (option_index < argc && std::string(argv[option_index]) == "--k") {
            if (option_index + 1 >= argc ||
                !parse_limit(argv[option_index + 1], induction_depth) || induction_depth == 0 ||
                induction_depth > 10000) {
                std::cerr << "Q3A_INDUCTION_ERROR induction depth must be between 1 and 10000\n";
                return 2;
            }
            option_index += 2;
        }
        if (option_index + 1 >= argc ||
            std::string(argv[option_index]) != "--output-prefix") {
            std::cerr << "Q3A_INDUCTION_ERROR usage: --prove-inductive <project.q3a> "
                         "--property <scalar-assertion> [--k <positive-depth>] "
                         "--output-prefix <path-prefix> [--bundle-dir <directory>] "
                         "[--cache-dir <directory>] [--trace-all] [--trace-signal <name> ...]\n";
            return 2;
        }
        const auto output_prefix = std::filesystem::u8path(argv[option_index + 1]);
        option_index += 2;
        std::filesystem::path bundle_directory;
        std::filesystem::path cache_directory;
        q3a::trace::CaptureRequest capture;
        bool bundle_seen = false;
        bool cache_seen = false;
        while (option_index < argc) {
            const std::string option(argv[option_index++]);
            if (option == "--trace-all" && !capture.all) {
                capture.all = true;
                continue;
            }
            if (option_index >= argc) {
                std::cerr << "Q3A_INDUCTION_ERROR option is missing its value\n";
                return 2;
            }
            if (option == "--trace-signal") {
                capture.extra.emplace_back(argv[option_index++]);
                continue;
            }
            const auto value = std::filesystem::u8path(argv[option_index++]);
            if (option == "--bundle-dir" && !bundle_seen) {
                bundle_directory = value;
                bundle_seen = true;
            } else if (option == "--cache-dir" && !cache_seen) {
                cache_directory = value;
                cache_seen = true;
            } else {
                std::cerr << "Q3A_INDUCTION_ERROR unknown or duplicate option '"
                          << option << "'\n";
                return 2;
            }
        }
        if ((capture.all || !capture.extra.empty()) && bundle_directory.empty()) {
            std::cerr << "Q3A_INDUCTION_ERROR trace selection requires a witness bundle output\n";
            return 2;
        }
        try {
            const auto manifest_path = std::filesystem::u8path(argv[2]);
            std::optional<q3a::ProjectInput> loaded;
            if (!preloaded) loaded.emplace(load_proof_project(manifest_path, command));
            return prove_inductive_project(
                preloaded ? *preloaded : *loaded, manifest_path, argv[4], output_prefix,
                bundle_directory, cache_directory, induction_depth, capture, command);
        } catch (const q3a::MemoryBudgetExceeded& error) {
            std::cerr << "Q3A_RESOURCE_LIMIT MEMORY " << error.what() << '\n';
            return command.finish_resource(1, "memory");
        } catch (const std::bad_alloc& error) {
            std::cerr << "Q3A_RESOURCE_LIMIT MEMORY " << error.what() << '\n';
            return command.finish_resource(1, "memory");
        } catch (const q3a::frontend::LexError& error) {
            std::cerr << "Q3A_LEX_ERROR " << error.what() << '\n';
            return command.reject_input(error);
        } catch (const q3a::frontend::ParseError& error) {
            report_parse_diagnostics(error);
            return command.reject_input(error);
        } catch (const std::exception& error) {
            std::cerr << "Q3A_INDUCTION_ERROR " << error.what() << '\n';
            return 1;
        }
    }

    if (argc >= 2 && std::string(argv[1]) == "--bmc") {
        if (argc < 7 ||
            std::string(argv[3]) != "--property" ||
            std::string(argv[5]) != "--frames") {
            std::cerr << "Q3A_BMC_ERROR usage: --bmc <project.q3a> "
                         "--property <property-name> --frames <transition-count> "
                         "[--vcd <output.vcd>] [--html <output.html>] "
                         "[--bundle-dir <directory>] [--trace-all] [--trace-signal <name> ...] "
                         "[--check-activation|--check-endpoint]\n";
            return 2;
        }
        std::uint64_t transition_count = 0;
        if (!parse_limit(argv[6], transition_count)) {
            std::cerr << "Q3A_BMC_ERROR invalid transition count\n";
            return 2;
        }
        std::filesystem::path vcd_path;
        std::filesystem::path html_path;
        std::filesystem::path bundle_directory;
        q3a::trace::CaptureRequest capture;
        bool vcd_seen = false;
        bool html_seen = false;
        bool bundle_seen = false;
        for (int option_index = 7; option_index < argc;) {
            const std::string option(argv[option_index++]);
            if (command.product_cli && (option == "--check-activation" || option == "--check-endpoint")) {
                if (command.activation_analysis || command.endpoint_analysis) {
                    std::cerr << "Q3A_BMC_ERROR select one activation or endpoint query\n";
                    return 2;
                }
                command.activation_analysis = option == "--check-activation";
                command.endpoint_analysis = option == "--check-endpoint";
                continue;
            }
            if (option == "--trace-all" && !capture.all) {
                capture.all = true;
                continue;
            }
            if (option_index >= argc) {
                std::cerr << "Q3A_BMC_ERROR option is missing its value\n";
                return 2;
            }
            if (option == "--trace-signal") {
                capture.extra.emplace_back(argv[option_index++]);
                continue;
            }
            const auto value = std::filesystem::u8path(argv[option_index++]);
            if (option == "--vcd" && !vcd_seen) {
                vcd_path = value;
                vcd_seen = true;
            } else if (option == "--html" && !html_seen) {
                html_path = value;
                html_seen = true;
            } else if (option == "--bundle-dir" && !bundle_seen) {
                bundle_directory = value;
                bundle_seen = true;
            } else {
                std::cerr << "Q3A_BMC_ERROR unknown or duplicate option '"
                          << option << "'\n";
                return 2;
            }
        }
        if ((capture.all || !capture.extra.empty()) &&
            vcd_path.empty() && html_path.empty() && bundle_directory.empty()) {
            std::cerr << "Q3A_BMC_ERROR trace selection requires VCD, HTML, or a bundle output\n";
            return 2;
        }
        if (!vcd_path.empty() && !html_path.empty() &&
            std::filesystem::absolute(vcd_path).lexically_normal() ==
                std::filesystem::absolute(html_path).lexically_normal()) {
            std::cerr << "Q3A_BMC_ERROR VCD and HTML output paths must be different\n";
            return 2;
        }
        try {
            const auto manifest_path = std::filesystem::u8path(argv[2]);
            std::optional<q3a::ProjectInput> loaded;
            if (!preloaded) loaded.emplace(load_proof_project(manifest_path, command));
            return bounded_check_project(
                preloaded ? *preloaded : *loaded, manifest_path, argv[4], transition_count, vcd_path,
                html_path, bundle_directory, capture, command);
        } catch (const q3a::MemoryBudgetExceeded& error) {
            std::cerr << "Q3A_RESOURCE_LIMIT MEMORY " << error.what() << '\n';
            return command.finish_resource(1, "memory");
        } catch (const std::bad_alloc& error) {
            std::cerr << "Q3A_RESOURCE_LIMIT MEMORY " << error.what() << '\n';
            return command.finish_resource(1, "memory");
        } catch (const q3a::frontend::LexError& error) {
            std::cerr << "Q3A_LEX_ERROR " << error.what() << '\n';
            return command.reject_input(error);
        } catch (const q3a::frontend::ParseError& error) {
            report_parse_diagnostics(error);
            return command.reject_input(error);
        } catch (const std::exception& error) {
            std::cerr << "Q3A_BMC_ERROR " << error.what() << '\n';
            return 1;
        }
    }

    return 2;
}

void write_event_project_options(std::ostream& out, const q3a::ProjectInput& project);

void set_proof_configuration(ProofCommand& command, const q3a::ProjectInput& project,
                                     const q3a::lowering::TIRModule& model,
                                     const q3a::lowering::TIRProperty& selected,
                                     const q3a::MemoryBudget& memory, std::string_view engine,
                                     std::uint64_t depth, bool activation,
                                     std::optional<std::uint64_t> maximum_search_queries,
                                     std::uint64_t minimum_feasibility_bound) {
    using q3a::bundle::json_string;
    std::ostringstream out;
    const auto write_settings = [&](const std::map<std::string, std::string>& settings) {
        const char* separator = "";
        out << '{';
        for (const auto& [name, value] : settings) {
            out << separator << json_string(name) << ':' << json_string(value);
            separator = ",";
        }
        out << '}';
    };
    const auto write_sources = [&](const std::vector<q3a::SourceFile>& sources) {
        const char* separator = "";
        out << '[';
        for (const auto& source : sources) {
            out << separator << "{\"path\":" << json_string(source.relative_path)
                << ",\"sha256\":" << std::quoted(source.sha256) << '}';
            separator = ",";
        }
        out << ']';
    };
    const auto* goal = command.endpoint_analysis ? "endpoint" :
        activation ? "activation" : selected.kind == "cover" ? "cover" : "safety";
    std::ostringstream limits;
    if (engine == "bmc") limits << ",\"transition_count\":" << depth;
    if (engine == "induction") limits << ",\"induction_depth\":" << depth;
    if (maximum_search_queries) {
        limits << ",\"maximum_depth\":" << depth
               << ",\"maximum_search_queries\":" << *maximum_search_queries
               << ",\"minimum_feasibility_bound\":" << minimum_feasibility_bound;
        if (command.state_refinement) limits << ",\"state_refinement\":true";
    }
    std::uint64_t peak_resident_bytes = 0;
    const bool peak_resident_measured = q3a::process_peak_resident_memory_bytes(peak_resident_bytes);
    limits << ",\"search_private_limit_bytes\":" << memory.private_limit_bytes()
           << ",\"search_configured_private_limit_bytes\":"
           << memory.configured_private_limit_bytes()
           << ",\"search_host_private_limit_bytes\":" << memory.host_private_limit_bytes()
           << ",\"search_private_baseline_bytes\":" << memory.private_baseline_bytes()
           << ",\"search_available_at_start_bytes\":" << memory.available_at_start_bytes()
           << ",\"search_available_memory_source\":" << std::quoted(memory.available_memory_source())
           << ",\"search_physical_reserve_bytes\":" << memory.physical_reserve_bytes()
           << ",\"process_peak_resident_memory_bytes\":" << peak_resident_bytes
           << ",\"process_peak_resident_memory_measured\":"
           << (peak_resident_measured ? "true" : "false")
           << ",\"search_private_limit_policy\":\"min(configured, baseline + available_at_start / 2)\""
           << ",\"search_physical_reserve_policy\":\"min(512 MiB, available_at_start / 4)\"";
    const auto resolved_limits = limits.str();
    out << "{\"engine\":" << std::quoted(engine)
        << ",\"build_id\":" << std::quoted(q3a::build_info::kBuildId)
        << ",\"source_set_sha256\":" << std::quoted(project.input_hash)
        << ",\"project_manifest_sha256\":" << std::quoted(project.manifest_sha256)
        << ",\"manifest_version\":" << project.manifest_version
        << ",\"top_module\":" << json_string(project.top_module)
        << ",\"semantic_profile\":" << json_string(model.semantic_profile)
        << ",\"property\":" << json_string(selected.name)
        << ",\"property_kind\":" << json_string(selected.kind)
        << ",\"goal\":" << std::quoted(goal)
        << ",\"clock\":" << json_string(selected.clock)
        << ",\"reset_initial_policy\":" << json_string(q3a::bundle::reset_initial_policy(!project.startup_resets.empty()))
        << ",\"workers\":1" << resolved_limits
        << ",\"timeout_ms\":" << command.timeout.count() << ",\"parameters\":";
    write_settings(project.parameters);
    out << ",\"macros\":";
    write_settings(project.macros);
    out << ",\"include_dirs\":[";
    const char* separator = "";
    for (const auto& dir : project.include_dirs) {
        out << separator << json_string(dir);
        separator = ",";
    }
    out << "],\"sources\":";
    write_sources(project.sources);
    out << ",\"headers\":";
    write_sources(project.headers);
    if (!project.startup_resets.empty()) {
        out << ",\"startup_resets\":[";
        separator = "";
        for (const auto& [name, reset] : project.startup_resets) {
            out << separator << "{\"signal\":" << json_string(name)
                << ",\"polarity\":" << json_string(reset.active_high ? "active_high" : "active_low")
                << ",\"cycles\":" << reset.cycles;
            if (!reset.clock.empty()) out << ",\"clock\":" << json_string(reset.clock);
            out << '}';
            separator = ",";
        }
        out << ']';
    }
    if (!project.startup_reset_steps.empty()) {
        out << ",\"startup_reset_steps\":[";
        for (std::size_t index = 0; index < project.startup_reset_steps.size(); ++index) {
            if (index != 0) out << ',';
            out << '[';
            separator = "";
            for (const auto& domain : project.startup_reset_steps[index]) {
                out << separator << json_string(domain);
                separator = ",";
            }
            out << ']';
        }
        out << ']';
    }
    write_event_project_options(out, project);
    out << ",\"assumptions\":[";
    separator = "";
    for (const auto& property : model.properties) {
        if (property.kind != "assume") continue;
        out << separator << json_string(property.name);
        separator = ",";
    }
    out << "]}";
    command.run_configuration = out.str();

    if (command.has_control()) {
        // The complete source roster can exceed the interruption reader's size limit.
        std::ostringstream compact;
        compact << "{\"project_manifest_sha256\":" << std::quoted(project.manifest_sha256)
                << ",\"manifest_version\":" << project.manifest_version
                << ",\"configuration_sha256\":" << std::quoted(q3a::sha256_hex(command.run_configuration))
                << ",\"goal\":" << std::quoted(goal)
                << resolved_limits << '}';
        command.interruption_configuration = compact.str();
    }
}

std::string pdr_refinement_report(const q3a::pdr::Result& result) {
    std::ostringstream report;
    report << "{\"rounds\":" << result.abstraction_rounds
           << ",\"spurious_candidates\":" << result.spurious_candidates
           << ",\"restored_equations\":" << result.restored_equations
           << ",\"bounded_checks\":" << result.abstraction_checks
           << ",\"search_queries\":" << result.search_queries
           << ",\"cnf_builds\":" << result.search_cnf_builds << '}';
    return report.str();
}

void run_pdr_command(const q3a::ProjectInput& project, const std::filesystem::path& manifest,
                     const std::string& property, const std::vector<const char*>& options,
                     ProofCommand& command) {
    std::uint64_t depth = 32;
    std::uint64_t maximum_search_queries = q3a::pdr::kDefaultSearchQueries;
    std::uint64_t minimum_feasibility_bound = 0;
    std::filesystem::path evidence;
    std::filesystem::path witness_bundle;
    q3a::trace::CaptureRequest capture;
    std::unordered_set<std::string_view> seen;
    for (std::size_t i = 0; i < options.size();) {
        const std::string_view key = options[i++];
        if (key == "--trace-all" && !capture.all) {
            capture.all = true;
            continue;
        }
        if (key == "--check-activation" && seen.insert(key).second) {
            command.activation_analysis = true;
            continue;
        }
        if (key == "--state-refinement" && seen.insert(key).second) {
            command.state_refinement = true;
            continue;
        }
        if (i == options.size() || (key != "--trace-signal" && !seen.insert(key).second) || !*options[i]) {
            throw std::invalid_argument("missing value or duplicate PDR option");
        }
        const char* value = options[i++];
        if (key == "--max-depth") {
            if (!parse_limit(value, depth) || depth == 0 || depth > q3a::pdr::kMaximumDepth) {
                throw std::invalid_argument("PDR depth must be in 1..128");
            }
        } else if (key == "--max-queries") {
            if (!parse_pdr_query_limit(value, maximum_search_queries)) {
                throw std::invalid_argument("PDR search query limit must be a positive integer");
            }
        } else if (key == "--feasibility-frames") {
            if (!parse_limit(value, minimum_feasibility_bound) ||
                minimum_feasibility_bound > q3a::pdr::kMaximumDepth) {
                throw std::invalid_argument("PDR feasibility bound must be in 0..128");
            }
        } else if (key == "--evidence-dir") {
            evidence = std::filesystem::u8path(value);
        } else if (key == "--bundle-dir") {
            witness_bundle = std::filesystem::u8path(value);
        } else if (key == "--trace-signal") {
            capture.extra.emplace_back(value);
        } else {
            throw std::invalid_argument("unsupported PDR option: " + std::string(key));
        }
    }
    if (evidence.empty()) throw std::invalid_argument("PDR requires --evidence-dir");
    if ((capture.all || !capture.extra.empty()) && witness_bundle.empty()) {
        throw std::invalid_argument("PDR trace selection requires a witness bundle output");
    }
    command.loaded(project);
    command.enter_stage("elaboration");
    const auto model = lower_project_tir(project);
    command.completed("model_elaborated");
    command.check_control(true);
    const auto selected = std::find_if(model.properties.begin(), model.properties.end(),
        [&](const auto& candidate) { return candidate.name == property; });
    if (selected != model.properties.end() && q3a::lowering::is_eventual_response(*selected)) {
        command.reject_input("UNSUPPORTED", "Q3A_PDR_PROFILE", selected->location,
            "s_eventually requires dev-check-liveness");
        return;
    }
    const bool cover = selected != model.properties.end() && selected->kind == "cover";
    if (!cover && selected != model.properties.end() && selected->kind == "assert") command.activation.emplace();
    if (!capture.extra.empty() && selected != model.properties.end()) {
        q3a::trace::select_capture_signals(model, *selected, capture);
    }
    try {
        const auto memory = command.budget();
        if (selected != model.properties.end() && (selected->kind == "assert" || cover)) {
            set_proof_configuration(command,
                project, model, *selected, memory, "pdr", depth,
                command.activation_analysis, maximum_search_queries, minimum_feasibility_bound);
        }
        command.enter_stage("pdr_search");
        memory.check();
        std::optional<q3a::lowering::TIRModule> activation_model;
        if (command.activation_analysis) activation_model.emplace(q3a::pdr::activation_model(model, property));
        const auto& query_model = activation_model ? *activation_model : model;
        const auto search = command.state_refinement ? q3a::pdr::search_with_state_refinement : q3a::pdr::search;
        const auto result = search(query_model, property, static_cast<std::size_t>(depth),
            static_cast<std::size_t>(maximum_search_queries), memory,
            static_cast<std::size_t>(minimum_feasibility_bound));
        if (command.state_refinement) {
            command.refinement_report = pdr_refinement_report(result);
            command.progress << "Q3A_PDR_REFINEMENT rounds=" << result.abstraction_rounds
                             << " spurious=" << result.spurious_candidates
                             << " restored_equations=" << result.restored_equations
                             << " bounded_checks=" << result.abstraction_checks << '\n';
        }
        if (result.status == q3a::pdr::Status::Inconsistent) {
            command.environment_feasibility = ProofCommand::EnvironmentFeasibility{
                result.depth, q3a::sat::Status::Unsatisfiable};
        } else if (result.feasible_prefix_bound) {
            command.environment_feasibility = ProofCommand::EnvironmentFeasibility{
                *result.feasible_prefix_bound, q3a::sat::Status::Satisfiable};
        }
        if (result.status == q3a::pdr::Status::InvariantFound ||
            result.status == q3a::pdr::Status::CounterexampleCandidate ||
            result.status == q3a::pdr::Status::Inconsistent) command.completed("pdr_search_resolved");
        command.check_control(true);
        command.progress << "Q3A_PDR_DEPTH " << result.depth << '\n';
        command.progress << "Q3A_PDR_SEARCH_STATS queries=" << result.search_queries
                         << " cnf_builds=" << result.search_cnf_builds
                         << " state_bits=" << result.search_state_bits
                         << " full_state_bits=" << result.full_state_bits
                         << " signal_bits=" << result.search_signal_bits
                         << " full_signal_bits=" << result.full_signal_bits
                         << " initial_zero_rejections=" << result.initial_zero_rejections << '\n';
        switch (result.status) {
        case q3a::pdr::Status::InvariantFound:
            command.enter_stage("pdr_certificate");
            command.certificate_dir = std::filesystem::absolute(evidence).lexically_normal();
            command.certificate = q3a::pdr::certify(
                query_model, property, result.invariant, evidence, memory, command.run_configuration);
            if (command.certificate) {
                command.completed("pdr_certificate_checked");
                command.progress << "Q3A_PDR_CERTIFICATE VERIFIED clauses=" << result.invariant.size() << '\n';
                if (command.activation_analysis) {
                    command.activation->activity = "NOT_REACHED";
                    command.activation->feasibility = "SAT";
                    command.activation->complete = true;
                    command.finish(0, ProofExit::Conclusive, "ACTIVATION_UNREACHABLE");
                } else {
                    command.finish(0, ProofExit::Conclusive, cover ? "UNREACHABLE" : "PROVEN");
                }
            } else {
                command.progress << "Q3A_PDR_LIMIT certificate production or checker limit reached\n";
                command.finish_resource(1, "proof");
            }
            break;
        case q3a::pdr::Status::CounterexampleCandidate:
            // Solve the reachable prefix again and require independent T-IR replay.
            bounded_check_project(project, manifest, property, result.depth, {}, {}, witness_bundle, capture, command,
                activation_model ? &*activation_model : nullptr, activation_model ? &model : nullptr);
            if ((cover && command.status == "COVERED") ||
                (command.activation_analysis && command.status == "ACTIVATION_REACHED")) {
                break;
            }
            if (!cover && command.status == "BOUNDED_FAIL") {
                command.finish(0, ProofExit::Conclusive, "FAIL");
            } else if (command.status != "RESOURCE_LIMIT" && command.status != "ENGINE_ERROR") {
                throw std::runtime_error("PDR candidate did not yield an independently replayed witness");
            }
            break;
        case q3a::pdr::Status::Inconsistent:
            if (command.activation) {
                command.activation->bound = result.depth;
                command.activation->feasibility = "UNSAT";
            }
            if (witness_bundle.empty()) {
                command.finish(1, ProofExit::Inconclusive, "INCONSISTENT_MODEL_OR_ASSUMPTIONS");
            } else {
                bounded_check_project(project, manifest, property, result.depth,
                    {}, {}, witness_bundle, {}, command, nullptr, &model, true);
            }
            break;
        case q3a::pdr::Status::Unknown:
            if (command.activation_analysis) {
                command.activation->bound = result.depth;
                command.activation->activity = "NOT_REACHED";
                command.activation->feasibility = "SAT";
            }
            command.progress << "Q3A_PDR_LIMIT frame bound reached\n";
            command.finish(1, ProofExit::Inconclusive, "UNKNOWN");
            break;
        case q3a::pdr::Status::ResourceLimited:
            command.progress << "Q3A_PDR_LIMIT SAT search budget reached\n";
            command.finish_resource(1, "search");
            break;
        }
    } catch (const q3a::lowering::LoweringError&) {
        throw;
    } catch (const q3a::sat::BitBlastError&) {
        throw;
    } catch (const std::invalid_argument&) {
        throw;
    } catch (const q3a::MemoryBudgetExceeded&) {
        throw;
    } catch (const std::bad_alloc&) {
        throw;
    } catch (const std::exception& error) {
        std::cerr << "Q3A_PDR_ERROR " << error.what() << '\n';
        command.finish(3, ProofExit::EngineError, "ENGINE_ERROR");
    }
}

void read_parameter_override(int argc, const char* const* argv, int& position,
                             std::map<std::string, std::string>& overrides) {
    if (position + 2 >= argc || std::string_view(argv[position + 1]).substr(0, 2) == "--" ||
        std::string_view(argv[position + 2]).substr(0, 2) == "--") {
        throw std::invalid_argument("--parameter requires NAME VALUE");
    }
    if (!overrides.emplace(argv[position + 1], argv[position + 2]).second) {
        throw std::invalid_argument("duplicate command-line parameter: " + std::string(argv[position + 1]));
    }
    position += 3;
}

std::map<std::string, std::string> read_parameter_overrides(
    int argc, const char* const* argv, int& position) {
    std::map<std::string, std::string> overrides;
    while (position < argc && std::string_view(argv[position]) == "--parameter") {
        read_parameter_override(argc, argv, position, overrides);
    }
    return overrides;
}

int verify_pdr_command(int argc, const char* const* argv) {
    try {
        int position = 3;
        const auto overrides = read_parameter_overrides(argc, argv, position);
        const bool activation = argc == position + 5 && std::string_view(argv[position + 4]) == "--check-activation";
        if ((!activation && argc != position + 4) || std::string_view(argv[position]) != "--property" ||
            std::string_view(argv[position + 2]) != "--evidence-dir") {
            throw std::invalid_argument("expected verify-pdr <project.q3a> [--parameter NAME VALUE] --property <name> --evidence-dir <dir> [--check-activation]");
        }
        const q3a::MemoryBudget memory;
        memory.check();
        auto project = q3a::SourceManager::load(std::filesystem::u8path(argv[2]));
        q3a::SourceManager::apply_parameter_overrides(project, overrides);
        const auto model = lower_project_tir(project);
        try {
            std::optional<q3a::lowering::TIRModule> derived;
            if (activation) derived.emplace(q3a::pdr::activation_model(model, argv[position + 1]));
            const auto directory = std::filesystem::u8path(argv[position + 3]);
            const auto checked = q3a::pdr::verify(derived ? *derived : model, argv[position + 1], directory, memory);
            if (!checked) {
                std::cerr << "Q3A_PDR_LIMIT independent checker limit reached\n";
                return 1;
            }
            const auto configuration = q3a::bundle::verify_pdr_run_configuration(
                directory, project, model, argv[position + 1], activation, *checked, memory);
            if (configuration) {
                std::cout << "Q3A_PDR_RUN_CONFIGURATION VERIFIED sha256=" << *configuration << '\n';
            }
        } catch (const q3a::MemoryBudgetExceeded&) {
            throw;
        } catch (const std::bad_alloc&) {
            throw;
        } catch (const std::exception& error) {
            std::cerr << "Q3A_PDR_CERTIFICATE REJECTED " << error.what() << '\n';
            return 3;
        }
        std::cout << "Q3A_PDR_CERTIFICATE VERIFIED\n";
        if (activation) {
            std::cout << "Q3A_PDR_RESULT ACTIVATION_UNREACHABLE\n";
            return 0;
        }
        const auto name = std::string_view(argv[position + 1]);
        const auto target = std::find_if(model.properties.begin(), model.properties.end(),
            [&](const auto& candidate) { return candidate.name == name; });
        if (target != model.properties.end() && target->kind == "cover") {
            std::cout << "Q3A_PDR_RESULT UNREACHABLE\n";
        }
        return 0;
    } catch (const q3a::MemoryBudgetExceeded& error) {
        std::cerr << "Q3A_RESOURCE_LIMIT MEMORY " << error.what() << '\n';
        return 1;
    } catch (const std::bad_alloc& error) {
        std::cerr << "Q3A_RESOURCE_LIMIT MEMORY " << error.what() << '\n';
        return 1;
    } catch (const std::exception& error) {
        std::cerr << "Q3A_PDR_ERROR " << error.what() << '\n';
        return 2;
    }
}

void write_event_project_options(std::ostream& out, const q3a::ProjectInput& project) {
    using q3a::bundle::json_string;
    if (!project.fixed_inputs.empty()) {
        out << ",\"fixed_inputs\":{";
        const char* separator = "";
        for (const auto& [name, value] : project.fixed_inputs) {
            out << separator << json_string(name) << ':' << (value ? '1' : '0');
            separator = ",";
        }
        out << '}';
    }
    if (!project.abstract_memories.empty()) {
        out << ",\"abstract_memories\":[";
        const char* separator = "";
        for (const auto& memory : project.abstract_memories) {
            out << separator << json_string(memory);
            separator = ",";
        }
        out << ']';
    }
}

void write_property_inventory(std::ostream& output, const q3a::lowering::TIRModule& model,
                              bool diagnostics_mode,
                              const std::map<std::string, std::string>* event_domains = nullptr,
                              const std::string* source_hash = nullptr,
                              const q3a::ProjectInput* event_project = nullptr) {
    const q3a::trace::PropertySignalIndex index(model);
    output << "{\"schema_version\":1";
    if (diagnostics_mode) output << ",\"status\":\"PROPERTIES\",\"exit_code\":0";
    if (event_domains) output << ",\"profile\":" << q3a::bundle::json_string(model.semantic_profile);
    output << ",\"source_set_sha256\":"
              << q3a::bundle::json_string(source_hash ? *source_hash : model.input_hash);
    if (event_project) write_event_project_options(output, *event_project);
    output << ",\"properties\":[";
    const char* separator = "";
    for (const auto& property : model.properties) {
        const auto& clock = event_domains ? event_domains->at(property.name) : property.clock;
        output << separator << "{\"name\":" << q3a::bundle::json_string(property.name)
                  << ",\"kind\":" << q3a::bundle::json_string(property.kind)
                  << ",\"clock\":" << q3a::bundle::json_string(clock)
                  << ",\"edge\":" << std::quoted(property.falling_edge ? "negedge" : "posedge")
                  << ",\"source\":{\"file\":"
                  << q3a::bundle::json_string(property.location.file)
                  << ",\"line\":" << property.location.line
                  << ",\"column\":" << property.location.column << "},\"signals\":";
        q3a::trace::write_property_signals(output, index.for_property(property));
        output << '}';
        separator = ",";
    }
    output << "]}\n";
}

q3a::lowering::EventMaskModel lower_event_project(const q3a::ProjectInput& project,
                                                  bool build_startup_image = true,
                                                  const std::function<void()>& checkpoint = {},
                                                  std::optional<std::string_view> liveness_target = std::nullopt,
                                                  std::map<std::string, std::string>* coverage_clocks = nullptr);

void write_project_property_inventory(std::ostream& output, const q3a::ProjectInput& project,
                                      bool diagnostics_mode) {
    if (q3a::frontend::is_event_mask_synthesis_profile(project.profile_id)) {
        const auto model = lower_event_project(project);
        write_property_inventory(output, model.transition, diagnostics_mode, &model.property_domains,
                                 &project.input_hash, &project);
        return;
    }
    write_property_inventory(output, lower_project_tir(project), diagnostics_mode);
}

void write_input_diagnostic_item(std::ostream& output, std::string_view code, const char* message,
                                 const q3a::frontend::SourceLocation* location) {
    output << "{\"code\":" << std::quoted(code)
           << ",\"severity\":\"error\",\"message\":" << q3a::bundle::json_string(message);
    if (location) {
        output << ",\"location\":{\"file\":" << q3a::bundle::json_string(location->file)
               << ",\"line\":" << location->line << ",\"column\":" << location->column << '}';
    }
    output << '}';
}

void write_input_diagnostic(std::ostream& output, std::string_view code, const char* message,
                            const q3a::frontend::SourceLocation* location) {
    output << ",\"diagnostics\":[";
    write_input_diagnostic_item(output, code, message, location);
    output << ']';
}

void write_parse_diagnostics(std::ostream& output, const std::vector<q3a::frontend::ParseDiagnostic>& diagnostics) {
    output << ",\"diagnostics\":[";
    bool first = true;
    for (const auto& diagnostic : diagnostics) {
        if (!first) output << ',';
        first = false;
        write_input_diagnostic_item(output, diagnostic.lexical ? "Q3A_LEX_ERROR" : "Q3A_PARSE_ERROR",
                                    diagnostic.message.c_str(), &diagnostic.location);
    }
    output << ']';
}

void write_input_diagnostic(std::ostream& output, const ProofCommand& command) {
    if (!command.parse_diagnostics.empty()) {
        write_parse_diagnostics(output, command.parse_diagnostics);
        return;
    }
    if (!command.input_diagnostic) return;
    const auto& diagnostic = *command.input_diagnostic;
    write_input_diagnostic(output, diagnostic.code, diagnostic.message.c_str(),
        diagnostic.location ? &*diagnostic.location : nullptr);
}

void write_profile_stop(std::ostream& output, std::string_view stage, std::string_view reason) {
    output << ",\"stop_detail\":{\"stage\":" << std::quoted(stage)
           << ",\"reason\":" << std::quoted(reason) << '}';
}

void write_proof_stop(std::ostream& output, std::string_view stage, std::string_view status,
                      ProofExit exit, std::string_view resource = {}) {
    std::string_view reason;
    if (exit == ProofExit::SetupError) reason = "rejected_input";
    else if (exit == ProofExit::EngineError) reason = "engine_error";
    else if (status == "TIMEOUT") reason = "wall_time";
    else if (status == "CANCELLED") reason = "cancelled";
    else if (!resource.empty()) reason = resource;
    else if (status == "INCONSISTENT_MODEL_OR_ASSUMPTIONS") reason = "inconsistent_model_or_assumptions";
    else if (status == "BOUNDED_COVER_MISS" || status == "NOT_FOUND_WITHIN_BOUND") reason = "no_witness_in_bound";
    else if (exit == ProofExit::Inconclusive && status != "BOUNDED_PASS") reason = "search_inconclusive";
    if (!reason.empty()) write_profile_stop(output, stage, reason);
}

[[maybe_unused]] int report_profile_status(const char* stage, const char* status, int code,
                                           const char* reason = nullptr, const std::exception* error = nullptr) {
    std::cout << "{\"schema_version\":1,\"status\":" << std::quoted(status) << ",\"exit_code\":" << code;
    if (reason) write_profile_stop(std::cout, stage, reason);
    if (error) {
        if (const auto* lex = dynamic_cast<const q3a::frontend::LexError*>(error)) {
            write_input_diagnostic(std::cout, "Q3A_LEX_ERROR", lex->what(), &lex->location());
        } else if (const auto* parse = dynamic_cast<const q3a::frontend::ParseError*>(error)) {
            write_parse_diagnostics(std::cout, parse->diagnostics());
        } else if (const auto* elaboration = dynamic_cast<const q3a::elaboration::ElaborationError*>(error)) {
            write_input_diagnostic(std::cout, "Q3A_ELABORATION_ERROR", elaboration->what(), &elaboration->location());
        } else if (const auto* lowering = dynamic_cast<const q3a::lowering::LoweringError*>(error)) {
            write_input_diagnostic(std::cout, "Q3A_LOWERING_ERROR", lowering->what(), &lowering->location());
        } else if (const auto* bitblast = dynamic_cast<const q3a::sat::BitBlastError*>(error)) {
            write_input_diagnostic(std::cout, "Q3A_BITBLAST_ERROR", bitblast->what(), &bitblast->location());
        } else {
            write_input_diagnostic(std::cout, "Q3A_INPUT_ERROR", error->what(), nullptr);
        }
    }
    std::cout << "}\n";
    return code;
}

int inspect_project_json(int argc, const char* const* argv) {
    const std::string_view action = argv[1];
    const bool inventory = action == "properties";
    const bool elaborate = action == "--elaborate-project";
    const bool lower = action == "--lower-project";
    ProofCommand command(true);
    std::optional<std::string> generic_failure;
    try {
        int position = 3;
        const auto overrides = read_parameter_overrides(argc, argv, position);
        if (position != argc || (!inventory && !overrides.empty())) {
            throw std::invalid_argument("expected a project manifest followed by --json, optionally with properties parameter overrides");
        }
        auto project = q3a::SourceManager::load(std::filesystem::u8path(argv[2]));
        q3a::SourceManager::apply_parameter_overrides(project, overrides);
        if (inventory) {
#ifndef Q3A_ENABLE_DEVELOPMENT_EVENT_MASK
            if (project.profile_id == q3a::frontend::kEventMaskSynthesisProfile) {
                throw q3a::lowering::LoweringError({std::filesystem::u8path(argv[2]).filename().u8string(), 1, 1, 0},
                    "event-mask synthesis profile requires a development event command",
                    q3a::frontend::InputDiagnosticKind::Unsupported);
            }
#endif
            std::ostringstream result;
            write_project_property_inventory(result, project, true);
            std::cout << result.str();
            return 0;
        }
        if (lower) {
            const auto model = lower_inspection_tir(project);
            std::cout << "{\"schema_version\":1,\"exit_code\":0,\"status\":\"LOWERED\",\"profile\":"
                      << q3a::bundle::json_string(project.profile_id)
                      << ",\"top\":" << q3a::bundle::json_string(project.top_module)
                      << ",\"source_set_sha256\":" << q3a::bundle::json_string(project.input_hash);
            write_event_project_options(std::cout, project);
            std::cout << ",\"tir\":" << q3a::bundle::json_string(q3a::lowering::serialize_tir(model)) << "}\n";
            return 0;
        }
        const auto units = parse_inspection_units(project);
        if (elaborate) {
            const auto design = q3a::elaboration::elaborate_top(units, project.top_module, project.parameters,
                project.profile_id, project.input_hash);
            report_elaboration_warnings(design);
        }
        std::cout << "{\"schema_version\":1,\"exit_code\":0,\"status\":"
                  << std::quoted(elaborate ? "ELABORATED" : "PARSED")
                  << ",\"profile\":" << q3a::bundle::json_string(project.profile_id)
                  << ",\"top\":" << q3a::bundle::json_string(project.top_module)
                  << ",\"source_set_sha256\":" << q3a::bundle::json_string(project.input_hash)
                  << ",\"source_count\":" << project.sources.size() << "}\n";
        return 0;
    } catch (const std::exception& error) {
        finish_proof_diagnostic(command, ProofOperation::Inspection);
        if (command.exit == ProofExit::SetupError && !command.input_diagnostic) generic_failure = error.what();
    }
    std::cout << "{\"schema_version\":1,\"exit_code\":" << static_cast<int>(command.exit)
              << ",\"status\":" << std::quoted(command.status);
    write_input_diagnostic(std::cout, command);
    if (generic_failure) {
        std::cout << ",\"diagnostics\":[{\"code\":\"Q3A_INSPECT_ERROR\",\"severity\":\"error\",\"message\":"
                  << q3a::bundle::json_string(*generic_failure) << "}]";
    }
    std::cout << "}\n";
    return static_cast<int>(command.exit);
}

int product_prove(int argc, const char* const* argv, std::ostream& output, bool console_control,
                  const q3a::ProjectInput* batch_project = nullptr, std::uint64_t job_memory_mib = 0,
                  std::string* job_status = nullptr) {
    ProofCommand command(true);
    command.console_control = console_control;
    command.job_memory_mib = job_memory_mib;
    std::string property;
    std::optional<ProofStop> stop;
    std::filesystem::path cancel_file;
    std::filesystem::path run_record;
    std::unordered_set<std::string_view> control_options;
    const auto parse_run_control = [&](std::string_view option, const char* value) {
        if (!value || !*value || !control_options.insert(option).second) {
            throw std::invalid_argument("missing or duplicate run-control option");
        }
        if (option == "--timeout-ms") {
            std::uint64_t limit = 0;
            if (!parse_limit(value, limit) || limit == 0 || limit > 86400000) {
                throw std::invalid_argument("--timeout-ms must be an integer in 1..86400000");
            }
            command.timeout = std::chrono::milliseconds(limit);
            return;
        }
        if (option == "--exit-codes") {
            if (std::string_view(value) != "distinct") throw std::invalid_argument("--exit-codes expects distinct");
            command.distinct_exit_codes = true;
            return;
        }
        auto& path = option == "--cancel-file" ? cancel_file : run_record;
        path = std::filesystem::absolute(std::filesystem::u8path(value)).lexically_normal();
        if (!std::filesystem::is_directory(q3a::bundle::detail::windows_file_path(path.parent_path()))) {
            throw std::invalid_argument("run-control path must have an existing parent directory");
        }
    };
    const auto finalize_run_controls = [&] {
        if (!cancel_file.empty()) {
            const auto type = control_path_type(cancel_file);
            if (type != std::filesystem::file_type::not_found && type != std::filesystem::file_type::regular) {
                throw std::invalid_argument("cancel-file path must name a regular file or an absent file");
            }
            if (run_record.empty()) {
                run_record = cancel_file;
                run_record += ".result.json";
            }
            if (q3a::same_native_path(cancel_file, run_record)) {
                throw std::invalid_argument("cancel-file and run-record paths must be distinct");
            }
        }
        if (!run_record.empty() && control_path_type(run_record) != std::filesystem::file_type::not_found) {
            throw std::invalid_argument("run-record output already exists");
        }
        command.cancel_file = cancel_file;
        command.run_record = run_record;
    };
    const char* selection_reason = nullptr;
    const auto invoke = [&](std::string engine, std::vector<const char*> options,
                            const q3a::ProjectInput* preloaded,
                            const std::map<std::string, std::string>& overrides = {},
                            std::optional<std::uint64_t> auto_depth = std::nullopt) {
        if (property.empty() || !std::all_of(property.begin(), property.end(), [](unsigned char ch) {
                return ch >= 0x21 && ch <= 0x7e;
            })) {
            property.clear();
            throw std::invalid_argument("expected a printable nonempty property name");
        }
        std::string manifest_depth;
        if (engine == "auto") {
            const auto find_option = [&](std::string_view key) {
                return std::find_if(options.begin(), options.end(),
                    [&](std::string_view argument) { return argument == key; });
            };
            const auto has_option = [&](std::string_view key) { return find_option(key) != options.end(); };
            const auto move_option_first = [&](std::string_view key) {
                const auto found = find_option(key);
                if (found != options.end()) std::rotate(options.begin(), found, found + 2);
            };
            const bool bounded = has_option("--frames");
            const bool induction = has_option("--k") || has_option("--output-prefix") ||
                has_option("--cache-dir");
            const bool pdr_options = has_option("--evidence-dir") || has_option("--max-depth") ||
                has_option("--max-queries") || has_option("--feasibility-frames") ||
                has_option("--state-refinement") || (!bounded && has_option("--check-activation"));
            if (static_cast<int>(bounded) + static_cast<int>(induction) +
                static_cast<int>(pdr_options) > 1) {
                throw std::invalid_argument("automatic engine selection received conflicting BMC, induction, or PDR options");
            }

            if (bounded) {
                engine = "bmc";
                selection_reason = "bounded_window";
                move_option_first("--frames");
            } else if (induction) {
                engine = "induction";
                selection_reason = "induction_requested";
                move_option_first("--output-prefix");
                if (has_option("--k")) {
                    move_option_first("--k");
                } else if (auto_depth) {
                    manifest_depth = std::to_string(*auto_depth);
                    options.insert(options.begin(), {"--k", manifest_depth.c_str()});
                }
            } else {
                engine = "pdr";
                selection_reason = "unbounded_reachability";
                if (auto_depth && !has_option("--max-depth")) {
                    manifest_depth = std::to_string(*auto_depth);
                    options.insert(options.end(), {"--max-depth", manifest_depth.c_str()});
                }
            }
        }
        if (engine != "bmc" && engine != "induction" && engine != "pdr") {
            throw std::invalid_argument("expected bmc, induction, pdr, or auto engine");
        }
        command.engine = engine;
        std::optional<q3a::ProjectInput> overridden_project;
        if (!overrides.empty()) {
            if (preloaded) {
                command.budget().check();
                overridden_project.emplace(*preloaded);
            } else {
                overridden_project.emplace(load_proof_project(std::filesystem::u8path(argv[2]), command));
            }
            q3a::SourceManager::apply_parameter_overrides(*overridden_project, overrides);
            preloaded = &*overridden_project;
        }
        if (engine == "pdr") {
            const auto manifest = std::filesystem::u8path(argv[2]);
            std::optional<q3a::ProjectInput> loaded;
            if (!preloaded) loaded.emplace(load_proof_project(manifest, command));
            run_pdr_command(preloaded ? *preloaded : *loaded, manifest, property, options, command);
            return;
        }

        const char* mode = engine == "bmc" ? "--bmc" : "--prove-inductive";
        std::vector<const char*> arguments{argv[0], mode, argv[2], "--property", property.c_str()};
        arguments.insert(arguments.end(), options.begin(), options.end());
        run_proof_command(static_cast<int>(arguments.size()), arguments.data(), command, preloaded);
    };
    try {
        std::map<std::string, std::string> overrides;
        std::vector<const char*> remaining;
        for (auto index = 3; index < argc;) {
            const std::string_view option = argv[index];
            if (option == "--parameter") {
                read_parameter_override(argc, argv, index, overrides);
                continue;
            }
            if (option.substr(0, 2) != "--") {
                throw std::invalid_argument("expected a proof option, found '" + std::string(option) + "'");
            }
            if (option == "--trace-all" || option == "--check-activation" ||
                option == "--check-endpoint" || option == "--state-refinement") {
                remaining.push_back(argv[index++]);
                continue;
            }
            if (index + 1 >= argc || std::string_view(argv[index + 1]).substr(0, 2) == "--") {
                throw std::invalid_argument(std::string(option) + " requires a value");
            }
            if (option == "--timeout-ms" || option == "--cancel-file" || option == "--run-record" ||
                option == "--exit-codes") {
                parse_run_control(option, argv[index + 1]);
            } else {
                remaining.push_back(argv[index]);
                remaining.push_back(argv[index + 1]);
            }
            index += 2;
        }
        finalize_run_controls();

        if (remaining.size() >= 4 && std::string_view(remaining[0]) == "--engine" &&
            std::string_view(remaining[2]) == "--property") {
            property = remaining[3];
            invoke(remaining[1], std::vector<const char*>(remaining.begin() + 4, remaining.end()),
                   batch_project, overrides);
        } else if (remaining.empty() || std::string_view(remaining[0]) != "--engine") {
            auto project = load_proof_project(std::filesystem::u8path(argv[2]), command);
            q3a::SourceManager::apply_parameter_overrides(project, overrides);
            if (project.default_engine.empty() || project.default_property.empty()) {
                throw std::invalid_argument("provide --engine and --property, or select both in the version 2 manifest");
            }
            property = project.default_property;
            if (project.default_engine == "auto") {
                invoke("auto", std::move(remaining), &project, {}, project.default_depth);
            } else {
                const bool bounded = project.default_engine == "bmc";
                if (bounded && !project.default_depth) {
                    throw std::invalid_argument("manifest-selected bmc requires option depth");
                }
                const bool pdr = project.default_engine == "pdr";
                const auto depth = std::to_string(project.default_depth.value_or(pdr ? 32 : 1));
                std::vector<const char*> options{bounded ? "--frames" : pdr ? "--max-depth" : "--k", depth.c_str()};
                options.insert(options.end(), remaining.begin(), remaining.end());
                invoke(project.default_engine, std::move(options), &project);
            }
        } else {
            throw std::invalid_argument("expected prove <project.q3a> [--parameter NAME VALUE] [--timeout-ms N] [--cancel-file PATH] [--run-record PATH] [--engine <mode> --property <name>] <engine options>");
        }
    } catch (ProofStop reason) {
        stop = reason;
        switch (reason) {
        case ProofStop::Timeout:
            std::cerr << "Q3A_PROVE_TIMEOUT phase=" << command.stage << '\n';
            command.finish(1, ProofExit::Inconclusive, "TIMEOUT");
            break;
        case ProofStop::CancelFile:
        case ProofStop::CtrlC:
        case ProofStop::CtrlBreak:
            std::cerr << "Q3A_PROVE_CANCELLED cause=" << cancellation_cause(reason)
                      << " phase=" << command.stage << '\n';
            command.finish(1, ProofExit::Inconclusive, "CANCELLED");
            break;
        case ProofStop::ControlError:
            std::cerr << "Q3A_PROVE_ERROR cannot inspect cancel-file control\n";
            command.finish(3, ProofExit::EngineError, "ENGINE_ERROR");
            break;
        }
    } catch (const std::exception&) {
        finish_proof_diagnostic(command, ProofOperation::Product);
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        ProofCommand::Clock::now() - command.started).count();
    const auto cause = cancellation_cause(stop);
    const auto summary = [&](std::string_view record_failure) {
        std::ostringstream out;
        out << "{\"schema_version\":1,\"exit_code\":" << static_cast<int>(command.exit)
            << ",\"status\":" << std::quoted(command.status);
        if (selection_reason) {
            out << ",\"engine_selection\":{\"requested\":\"auto\",\"selected\":" << std::quoted(command.engine)
                << ",\"reason\":" << std::quoted(selection_reason) << '}';
        }
        if (!stop && !command.saved_bundle.empty()) {
            out << ",\"bundle_dir\":" << q3a::bundle::json_string(command.saved_bundle.u8string());
        }
        if (!stop && !command.cross_witness.empty())
            out << ",\"cross_witness\":" << q3a::bundle::json_string(command.cross_witness.u8string());
        if (!command.refinement_report.empty()) out << ",\"state_refinement\":" << command.refinement_report;
        if (!stop && !command.run_configuration.empty()) {
            out << ",\"run_configuration\":" << command.run_configuration;
            if (command.engine == "pdr") out << ",\"pdr_configuration\":" << command.run_configuration;
        } else if ((stop == ProofStop::Timeout || !cause.empty()) &&
                   !command.interruption_configuration.empty()) {
            out << ",\"resolved_configuration\":" << command.interruption_configuration;
        }
        if (!stop && command.certificate && command.exit == ProofExit::Conclusive) {
            const auto& certificate = *command.certificate;
            out << ",\"certificate\":{\"directory\":"
                << q3a::bundle::json_string(command.certificate_dir.u8string())
                << ",\"build_id\":" << std::quoted(q3a::build_info::kBuildId)
                << ",\"checker_id\":" << std::quoted(q3a::checker::kCheckerId)
                << ",\"model_sha256\":" << std::quoted(certificate.model_sha256)
                << ",\"run_configuration_sha256\":" << std::quoted(certificate.run_configuration_sha256)
                << ",\"obligations\":[";
            const char* separator = "";
            for (const auto& obligation : certificate.obligations) {
                out << separator << "{\"kind\":" << std::quoted(obligation.kind)
                    << ",\"query_sha256\":" << std::quoted(obligation.query_sha256)
                    << ",\"proof_sha256\":" << std::quoted(obligation.proof_sha256) << '}';
                separator = ",";
            }
            out << "]}";
        }
        if (!command.resource_limit.empty()) out << ",\"resource_limit\":" << std::quoted(command.resource_limit);
        if (command.timeout.count() != 0) out << ",\"timeout_ms\":" << command.timeout.count();
        if (command.timeout.count() != 0 || !command.cancel_file.empty() ||
            !command.run_record.empty() || !cause.empty() || !command.run_configuration.empty()) {
            out << ",\"elapsed_ms\":" << elapsed;
        }
        if (stop == ProofStop::Timeout) out << ",\"timeout_stage\":" << std::quoted(command.stage);
        if (!cause.empty()) {
            out << ",\"cancellation_cause\":" << std::quoted(cause)
                << ",\"cancellation_stage\":" << std::quoted(command.stage);
        }
        if (stop || !command.run_record.empty()) {
            out << ",\"build_id\":" << std::quoted(q3a::build_info::kBuildId);
            if (!command.engine.empty()) out << ",\"engine\":" << std::quoted(command.engine);
            if (!command.source_identity.empty()) {
                out << ",\"source_set_sha256\":" << std::quoted(command.source_identity);
            }
            out << ",\"completed_work\":[";
            const char* separator = "";
            for (const auto work : command.completed_work) {
                out << separator << std::quoted(work);
                separator = ",";
            }
            out << ']';
        }
        if (!record_failure.empty()) out << ",\"unrecorded_status\":" << std::quoted(record_failure);
        write_proof_stop(out, command.stage, command.status, command.exit, command.resource_limit);
        write_input_diagnostic(out, command);
        out << ",\"properties\":[";
        if (!property.empty()) {
            out << "{\"name\":" << std::quoted(property)
                << ",\"status\":" << std::quoted(command.status);
            if (!stop && command.environment_feasibility &&
                (command.exit == ProofExit::Conclusive || command.exit == ProofExit::Inconclusive)) {
                const auto& environment = *command.environment_feasibility;
                const auto* status = environment.status == q3a::sat::Status::Satisfiable ? "SAT" :
                    environment.status == q3a::sat::Status::Unsatisfiable ? "UNSAT" : "UNKNOWN";
                out << ",\"environment_feasibility\":{\"status\":" << std::quoted(status)
                    << ",\"scope\":" << std::quoted(environment.bound == 0 ? "INITIAL_SAMPLE" : "FINITE_PREFIX")
                    << ",\"bound\":" << environment.bound << '}';
            }
            if (!stop && command.endpoint &&
                (command.exit == ProofExit::Conclusive || command.exit == ProofExit::Inconclusive)) {
                const auto& result = *command.endpoint;
                out << ",\"endpoint\":{\"scope\":\"BOUNDED\",\"bound\":" << result.bound
                    << ",\"boundary_obligations\":"
                    << std::quoted(result.incomplete_boundary ? "INCOMPLETE" : "COMPLETE")
                    << ",\"source\":{\"file\":" << q3a::bundle::json_string(result.location.file)
                    << ",\"line\":" << result.location.line << ",\"column\":" << result.location.column << '}';
                if (result.witness_frame) out << ",\"witness_frame\":" << *result.witness_frame;
                out << '}';
            }
            if (!stop && command.activation &&
                (command.exit == ProofExit::Conclusive || command.exit == ProofExit::Inconclusive)) {
                const auto& activity = *command.activation;
                out << ",\"vacuity\":{\"status\":"
                    << std::quoted(activity.complete ? "DETECTED" :
                        activity.activity == "REACHED" ? "NOT_DETECTED_WITHIN_SCOPE" : "INCOMPLETE")
                    << ",\"scope\":" << std::quoted(activity.complete ? "COMPLETE" :
                        activity.bound ? "BOUNDED" : "UNAVAILABLE")
                    << ",\"activation\":" << std::quoted(activity.activity)
                    << ",\"feasibility\":" << std::quoted(activity.feasibility);
                if (activity.bound) out << ",\"bound\":" << *activity.bound;
                if (activity.witness_frame) out << ",\"witness_frame\":" << *activity.witness_frame;
                if (activity.incomplete_boundary) {
                    out << ",\"boundary_obligations\":"
                        << std::quoted(*activity.incomplete_boundary ? "INCOMPLETE" : "COMPLETE");
                }
                out << '}';
            }
            out << '}';
        }
        out << "]}\n";
        return out.str();
    };
    auto payload = summary({});
    if (!command.run_record.empty() || !cause.empty()) {
        try {
            if (command.run_record.empty()) {
                command.run_record = std::filesystem::current_path() /
                    ("q3a-cancelled-" + std::to_string(q3a::process_id()) + "-" +
                     std::to_string(command.started.time_since_epoch().count()) + ".json");
            }
            write_run_record(command.run_record, payload);
            if (stop == ProofStop::CtrlC || stop == ProofStop::CtrlBreak) {
                std::cerr << "Q3A_RUN_RECORD " << std::quoted(command.run_record.u8string()) << '\n';
            }
        } catch (const std::exception& error) {
            std::cerr << "Q3A_RUN_RECORD_ERROR " << error.what() << '\n';
            const auto undelivered = command.status;
            command.finish(3, ProofExit::EngineError, "ENGINE_ERROR");
            payload = summary(undelivered);
        }
    }
    if (job_status) *job_status = command.status;
    output << payload;
    return static_cast<int>(command.exit);
}

q3a::lowering::TIRModule lower_event_coverage_source(const q3a::ProjectInput& project,
    q3a::lowering::EventStateBindings& bindings, std::map<std::string, std::string>& clocks,
    const std::function<void()>& checkpoint);
enum class DevelopmentEventMode { Check, Replay, ExportVcd, Prove, VerifyProof, Debug };
int development_events(int argc, const char* const* argv, DevelopmentEventMode mode,
                       std::ostream& output = std::cout, std::string* outcome = nullptr,
                       const q3a::ProjectInput* preloaded = nullptr,
                       const q3a::lowering::EventMaskModel* prepared = nullptr, bool release_profile_only = false);
#include "static_coverage_report.inc"

struct ProofBatchJob {
    std::string id;
    std::string engine;
    std::string property;
    std::string goal;
    std::uint64_t depth = 0;
    std::uint64_t timeout_ms = 0;
    std::optional<std::uint64_t> maximum_search_queries;
    std::optional<std::uint64_t> minimum_feasibility_bound;
    std::map<std::string, std::string> parameters;
};

struct ProofBatchPlan {
    unsigned version = 1;
    std::uint64_t memory_mib = 0;
    std::string sha256;
    std::vector<ProofBatchJob> jobs;
};

ProofBatchPlan read_proof_batch(const std::filesystem::path& path) {
    const auto absolute = q3a::bundle::detail::windows_file_path(std::filesystem::absolute(path));
    q3a::WriteLockedInput input(absolute);
    std::array<char, 64 * 1024 + 1> bytes{};
    auto& file = input.stream();
    file.read(bytes.data(), bytes.size());
    const auto size = static_cast<std::size_t>(file.gcount());
    if (file.bad() || size == bytes.size()) throw std::invalid_argument("batch plan exceeds its read limit");
    const std::string text(bytes.data(), size);
    std::istringstream lines(text);
    std::string line;
    ProofBatchPlan result;
    std::unordered_set<std::string> ids;
    for (std::size_t line_number = 1; std::getline(lines, line); ++line_number) {
        std::istringstream fields(line);
        std::string kind, value, trailing;
        fields >> kind;
        if (line_number == 1) {
            if (!(fields >> value) || kind != "Q3AFORMAL_BATCH" ||
                (value != "1" && value != "2" && value != "3") || fields >> trailing) {
                throw std::invalid_argument("expected Q3AFORMAL_BATCH 1, 2 or 3");
            }
            result.version = static_cast<unsigned>(value.front() - '0');
            continue;
        }
        if (kind.empty()) continue;
        const auto invalid = [line_number] {
            return std::invalid_argument("invalid batch record at line " + std::to_string(line_number));
        };
        if (kind == "memory_mib") {
            if (result.memory_mib != 0 || !result.jobs.empty() || !(fields >> value) ||
                !parse_limit(value, result.memory_mib) || result.memory_mib == 0 ||
                result.memory_mib > 65536 || fields >> trailing) throw invalid();
            continue;
        }
        ProofBatchJob job;
        std::string depth, deadline;
        if (kind != "job" || result.memory_mib == 0 || result.jobs.size() == 128 ||
            !(fields >> job.id >> job.engine >> job.property >> depth >> deadline) ||
            job.id.size() > 48 || !std::all_of(job.id.begin(), job.id.end(), [](char ch) {
                return (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_';
            }) || !ids.insert(job.id).second || !parse_limit(depth, job.depth) ||
            !parse_limit(deadline, job.timeout_ms) || job.timeout_ms == 0 || job.timeout_ms > 86400000) {
            throw invalid();
        }
        const bool valid_depth = (job.engine == "bmc" && job.depth <= 10000) ||
            (job.engine == "induction" && job.depth > 0 && job.depth <= 10000) ||
            (job.engine == "pdr" && job.depth > 0 && job.depth <= q3a::pdr::kMaximumDepth);
        if (!valid_depth || !std::all_of(job.property.begin(), job.property.end(), [](unsigned char ch) {
                return ch >= 0x21 && ch <= 0x7e;
            })) throw invalid();
        while (fields >> trailing) {
            if (trailing == "goal" && result.version == 3) {
                if (!job.goal.empty() || !(fields >> job.goal) ||
                    !((job.goal == "activation" && (job.engine == "bmc" || job.engine == "pdr")) ||
                      (job.goal == "endpoint" && job.engine == "bmc"))) throw invalid();
                continue;
            }
            if (trailing == "param" && result.version == 3) {
                std::string name, parameter;
                if (!(fields >> name >> parameter) || job.parameters.size() == 32 ||
                    !job.parameters.emplace(std::move(name), std::move(parameter)).second) throw invalid();
                continue;
            }
            std::uint64_t parsed = 0;
            if (result.version < 2 || job.engine != "pdr" || !(fields >> value)) throw invalid();
            if (trailing == "max_queries" && !job.maximum_search_queries &&
                parse_pdr_query_limit(value, parsed)) {
                job.maximum_search_queries = parsed;
            } else if (trailing == "feasibility_frames" && !job.minimum_feasibility_bound &&
                       parse_limit(value, parsed) && parsed <= q3a::pdr::kMaximumDepth) {
                job.minimum_feasibility_bound = parsed;
            } else {
                throw invalid();
            }
        }
        result.jobs.push_back(std::move(job));
    }
    if (result.jobs.empty()) throw std::invalid_argument("batch plan requires at least one job");
    result.sha256 = q3a::sha256_hex(text);
    return result;
}

std::string read_checkpoint_file(const std::filesystem::path& path, std::uint64_t limit) {
    const auto native = q3a::bundle::detail::absolute_windows_file_path(path);
    const q3a::MemoryBudget memory;
    const auto size = std::filesystem::file_size(native);
    if (size > limit) throw std::runtime_error("batch checkpoint file exceeds its read limit");
    memory.check(size);
    q3a::WriteLockedInput input(native);
    std::string bytes(static_cast<std::size_t>(size), '\0');
    auto& stream = input.stream();
    stream.read(bytes.data(), static_cast<std::streamsize>(size));
    if (stream.gcount() != static_cast<std::streamsize>(size) || stream.peek() != std::char_traits<char>::eof() ||
        stream.bad()) throw std::runtime_error("batch checkpoint file changed while reading");
    return bytes;
}

class BatchCheckpoint {
public:
#ifdef _WIN32
    explicit BatchCheckpoint(const std::filesystem::path& root)
        : lock_(CreateFileW(q3a::bundle::detail::absolute_windows_file_path(root / "batch.lock").c_str(),
              GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr)) {
        if (lock_ == INVALID_HANDLE_VALUE) throw std::invalid_argument("cannot acquire exclusive batch checkpoint lock");
    }
    ~BatchCheckpoint() { CloseHandle(lock_); }
#else
    explicit BatchCheckpoint(const std::filesystem::path& root) {
        lock_ = open((root / "batch.lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (lock_ < 0 || flock(lock_, LOCK_EX | LOCK_NB) != 0) {
            if (lock_ >= 0) close(lock_);
            throw std::invalid_argument("cannot acquire exclusive batch checkpoint lock");
        }
    }

    ~BatchCheckpoint() { close(lock_); }
#endif
    BatchCheckpoint(const BatchCheckpoint&) = delete;
    BatchCheckpoint& operator=(const BatchCheckpoint&) = delete;

private:
#ifdef _WIN32
    HANDLE lock_;
#else
    int lock_;
#endif
};

std::string batch_commit(const std::string& identity, std::uint64_t attempt, const std::string& id,
                         std::string_view payload) {
    return q3a::sha256_hex(identity + '\n' + std::to_string(attempt) + '\n' +
        id + '\n' + q3a::sha256_hex(payload)) + '\n';
}

int product_batch_worker(int argc, const char* const* argv) {
    try {
        std::vector<std::string> args;
        for (int i = 2; i < argc; ++i) args.push_back(q3a::decode_batch_worker_argument(argv[i]));
        std::uint64_t memory = 0, timeout = 0;
        constexpr std::size_t proof_index = 4;
        auto timeout_index = proof_index + 3;
        while (timeout_index + 2 < args.size() && args[timeout_index] == "--parameter") {
            timeout_index += 3;
        }
        if (args.size() < proof_index + 7 || !parse_limit(args[0], memory) || memory == 0 ||
            args[proof_index + 1] != "prove" || timeout_index + 1 >= args.size() ||
            args[timeout_index] != "--timeout-ms" || !parse_limit(args[timeout_index + 1], timeout) ||
            timeout == 0 || timeout > 86400000) {
            throw std::invalid_argument("invalid batch worker invocation");
        }
        const auto log = q3a::bundle::detail::absolute_windows_file_path(std::filesystem::u8path(args[3]));
#ifdef _WIN32
        if (!_wfreopen(log.c_str(), L"wb", stderr)) return 3;
        wchar_t executable[32768];
        const auto length = GetModuleFileNameW(nullptr, executable, 32768);
        if (length == 0 || length >= 32768) return 3;
        gExecutablePath = std::filesystem::path(executable);
#else
        if (!std::freopen(log.c_str(), "wb", stderr)) return 3;
#ifdef __APPLE__
        gBatchCoordinator = getppid();
        if (gBatchCoordinator <= 1) return 3;
#endif
#endif
        ProofCommand load(true);
        load.job_memory_mib = memory;
        load.timeout = std::chrono::milliseconds(timeout);
        auto project = load_proof_project(std::filesystem::u8path(args[proof_index + 2]), load);
        if (project.input_hash != args[1] || project.manifest_sha256 != args[2]) {
            std::cerr << "Q3A_BATCH_WORKER_ERROR source or manifest changed after admission\n";
            return 2;
        }
        std::vector<const char*> proof;
        for (std::size_t i = proof_index; i < args.size(); ++i) proof.push_back(args[i].c_str());
#ifdef _WIN32
        std::ofstream discard("NUL");
#else
        std::ofstream discard("/dev/null");
#endif
        if (!discard) return 3;
        return product_prove(static_cast<int>(proof.size()), proof.data(), discard, false, &project, memory);
    } catch (ProofStop stop) {
        return stop == ProofStop::Timeout ? 65 : 3;
    } catch (const q3a::MemoryBudgetExceeded& error) {
        std::cerr << "Q3A_RESOURCE_LIMIT MEMORY " << error.what() << '\n';
        return 66;
    } catch (const std::bad_alloc&) {
        return 66;
    } catch (const std::exception& error) {
        std::cerr << "Q3A_BATCH_WORKER_ERROR " << error.what() << '\n';
        return 3;
    }
}

struct ParallelBatchJob {
    const ProofBatchJob* job;
    std::filesystem::path folder;
    std::string directory;
    std::vector<std::string> arguments;
    std::string* report;
    std::unique_ptr<q3a::BatchWorker> worker;
    ProofCommand::Clock::time_point deadline{};
};

struct ParallelBatchLimits {
    unsigned workers = 1;
    std::uint64_t coordinator_mib = 0;
    std::uint64_t worker_mib = 0;
    unsigned peak_workers = 0;
};

void run_parallel_batch(std::vector<ParallelBatchJob>& jobs, ParallelBatchLimits& limits,
                        const q3a::MemoryBudget& budget, const std::function<bool(bool)>& cancelled_now,
                        const std::string& identity, std::uint64_t attempt, int& aggregate, bool& cancelled) {
    constexpr std::uint64_t mib = 1024 * 1024;
    std::size_t next = 0;
    std::vector<ParallelBatchJob*> active;
    const auto finish = [&](ParallelBatchJob& entry, int code, std::string_view status) {
        const auto record = entry.folder / "result.json";
        std::string payload;
        if (status.empty()) {
            const auto bytes = std::filesystem::file_size(q3a::bundle::detail::absolute_windows_file_path(record));
            budget.check(bytes);
            payload = read_checkpoint_file(record, 64ULL * mib);
            if (!payload.empty() && payload.back() == '\n') payload.pop_back();
        } else {
            std::ostringstream result;
            result << "{\"schema_version\":1,\"exit_code\":" << code << ",\"status\":" << std::quoted(std::string(status));
            if (status == "RESOURCE_LIMIT") result << ",\"resource_limit\":\"memory\"";
            result << '}';
            payload = result.str();
            auto event = record;
            if (std::filesystem::exists(q3a::bundle::detail::absolute_windows_file_path(record))) {
                event = entry.folder / "controller-result.json";
                *entry.report += ",\"result_record\":\"controller-result.json\"";
            }
            write_run_record(event, payload + '\n');
        }
        if (code == 0) {
            write_run_record(entry.folder / "checkpoint.commit", batch_commit(identity, attempt, entry.job->id, payload));
        }
        aggregate = std::max(aggregate, code);
        std::ostringstream suffix;
        suffix << ",\"result_directory\":" << std::quoted(entry.directory) << ",\"reused\":false";
        if (entry.worker) {
#ifdef _WIN32
            suffix << ",\"worker_peak_commit_bytes\":";
#else
            suffix << ",\"worker_peak_rss_bytes\":";
#endif
            suffix << entry.worker->peak_memory_bytes();
        }
        suffix << ",\"result\":" << payload << '}';
        *entry.report += suffix.str();
        entry.worker.reset();
    };

    while (next < jobs.size() || !active.empty()) {
        cancelled = cancelled || cancelled_now(true);
        for (auto it = active.begin(); it != active.end();) {
            auto& entry = **it;
            const auto exit = entry.worker->poll();
            if (!exit && !cancelled && ProofCommand::Clock::now() < entry.deadline) {
                ++it;
                continue;
            }
            if (!exit) {
                entry.worker->stop(1);
                finish(entry, 1, cancelled ? "CANCELLED" : "TIMEOUT");
            } else if (*exit <= 3 && std::filesystem::is_regular_file(
                           q3a::bundle::detail::absolute_windows_file_path(entry.folder / "result.json"))) {
                finish(entry, static_cast<int>(*exit), {});
            } else {
                const bool memory = *exit == 66 || *exit == 0xc0000017UL || *exit == 0xc000012dUL;
                const bool timeout = *exit == 65;
                finish(entry, memory || timeout ? 1 : *exit == 2 ? 2 : 3,
                       memory ? "RESOURCE_LIMIT" : timeout ? "TIMEOUT" : *exit == 2 ? "SETUP_ERROR" : "ENGINE_ERROR");
            }
            it = active.erase(it);
        }
        if (cancelled) {
            while (next < jobs.size()) *jobs[next++].report += ",\"result\":{\"status\":\"NOT_RUN\"}}";
            break;
        }
        while (next < jobs.size() && active.size() < limits.workers) {
            if (cancelled_now(true)) { cancelled = true; break; }
            // Current host/cgroup availability already includes memory in use
            // by active children. Reserve the new child's full cap once here;
            // each running worker's own MemoryBudget checks its future growth.
            if (limits.worker_mib > std::numeric_limits<std::uint64_t>::max() / mib) {
                throw std::invalid_argument("batch worker memory limit overflows byte accounting");
            }
            const auto reservation = limits.worker_mib * mib;
            if (!q3a::can_reserve_physical_memory(reservation, budget.physical_reserve_bytes())) {
                if (!active.empty()) break;
                finish(jobs[next++], 1, "RESOURCE_LIMIT");
                continue;
            }
            auto& entry = jobs[next++];
            budget.check();
            std::cerr << "Q3A_BATCH_JOB " << entry.job->id << '\n';
            entry.deadline = ProofCommand::Clock::now() + std::chrono::milliseconds(entry.job->timeout_ms);
            entry.worker = std::make_unique<q3a::BatchWorker>(entry.arguments, limits.worker_mib);
            active.push_back(&entry);
            limits.peak_workers = std::max(limits.peak_workers, static_cast<unsigned>(active.size()));
        }
        if (!active.empty()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

int product_batch(int argc, const char* const* argv) {
    constexpr std::array<const char*, 4> statuses{
        "COMPLETED", "INCONCLUSIVE", "SETUP_ERROR", "ENGINE_ERROR"};
    int error_exit = 2;
    try {
        if (argc < 7 || std::string_view(argv[3]) != "--plan" ||
            std::string_view(argv[5]) != "--output-dir") {
            throw std::invalid_argument("expected prove-batch <project.q3a> --plan <file> --output-dir <directory> [--cancel-file <path>] [--checkpoint|--resume]");
        }
        const char* cancel_file = nullptr;
        bool checkpoint = false;
        bool resume = false;
        bool workers_given = false;
        ParallelBatchLimits parallel;
        for (int i = 7; i < argc; ++i) {
            const std::string_view option(argv[i]);
            if (option == "--cancel-file" && !cancel_file && i + 1 < argc) {
                cancel_file = argv[++i];
            } else if ((option == "--checkpoint" || option == "--resume") && !checkpoint) {
                checkpoint = true;
                resume = option == "--resume";
            } else if (option == "--workers" && !workers_given && i + 1 < argc) {
                std::uint64_t count = 0;
                if (!parse_limit(argv[++i], count) || count < 1 || count > 8) {
                    throw std::invalid_argument("batch workers must be between 1 and 8");
                }
                parallel.workers = static_cast<unsigned>(count);
                workers_given = true;
            } else {
                throw std::invalid_argument("invalid or repeated batch option");
            }
        }
        const bool console_control = install_console_control();
        const auto plan = read_proof_batch(std::filesystem::u8path(argv[4]));
        if (parallel.workers > 1) {
            if (!checkpoint) throw std::invalid_argument("parallel batch requires --checkpoint or --resume");
            parallel.coordinator_mib = std::max<std::uint64_t>(64, plan.memory_mib / 4);
            if (plan.memory_mib < parallel.coordinator_mib + 32ULL * parallel.workers) {
                throw std::invalid_argument("parallel batch needs 64 MiB for coordination and at least 32 MiB per worker");
            }
            parallel.worker_mib = (plan.memory_mib - parallel.coordinator_mib) / parallel.workers;
        }
        ProofCommand load_control(true);
        load_control.job_memory_mib = parallel.coordinator_mib;
        load_control.console_control = console_control;
        if (cancel_file) {
            load_control.cancel_file = std::filesystem::absolute(std::filesystem::u8path(cancel_file)).lexically_normal();
        }
        std::optional<q3a::ProjectInput> project;
        std::string_view load_cancellation;
        try {
            project.emplace(load_proof_project(std::filesystem::u8path(argv[2]), load_control));
            load_control.check_control(true);
        } catch (ProofStop reason) {
            load_cancellation = cancellation_cause(reason);
            if (load_cancellation.empty()) {
                error_exit = 3;
                throw std::runtime_error("cannot inspect batch cancel-file control");
            }
            project.reset();
            std::cerr << "Q3A_BATCH_CANCELLED cause=" << load_cancellation << " phase=source_loading\n";
        }
        const auto root = std::filesystem::absolute(std::filesystem::u8path(argv[6])).lexically_normal();
        if (checkpoint && !project) {
            std::cout << "{\"schema_version\":1,\"exit_code\":1,\"status\":\"CANCELLED\","
                "\"cancellation_stage\":\"source_loading\",\"jobs\":[]}\n";
            return 1;
        }
        if (!resume && !std::filesystem::create_directory(q3a::bundle::detail::windows_file_path(root))) {
            throw std::invalid_argument("batch output directory already exists");
        }
        std::optional<BatchCheckpoint> checkpoint_lock;
        std::uint64_t attempt = 0;
        auto run_directory = root;
        std::string checkpoint_identity;
        const auto attempt_directory = [&](std::uint64_t index) {
            return root / ("attempt-" + std::to_string(index));
        };
        const auto is_directory = [](const std::filesystem::path& directory) {
            return std::filesystem::is_directory(q3a::bundle::detail::absolute_windows_file_path(directory));
        };
        if (checkpoint) {
            checkpoint_lock.emplace(root);
            const auto identity_file = root / "checkpoint.identity";
            const auto identity = std::string("Q3AFORMAL_BATCH_CHECKPOINT 1\n") + plan.sha256 + '\n' +
                project->input_hash + '\n' + project->manifest_sha256 + '\n' + q3a::build_info::kBuildId + '\n' +
                q3a::build_info::kComponentHash_proof_checker + '\n';
            checkpoint_identity = q3a::sha256_hex(identity);
            if (resume) {
                if (read_checkpoint_file(identity_file, 1024) != identity) {
                    throw std::invalid_argument("batch checkpoint identity differs from the current inputs or build");
                }
            } else {
                write_run_record(identity_file, identity);
            }
            attempt = 1;
            while (is_directory(attempt_directory(attempt))) ++attempt;
            run_directory = attempt_directory(attempt);
            if (!std::filesystem::create_directory(q3a::bundle::detail::absolute_windows_file_path(run_directory))) {
                throw std::runtime_error("cannot create a new checkpoint attempt directory");
            }
        }
        error_exit = 3;
        if (checkpoint && parallel.workers == 1) load_control.job_memory_mib = plan.memory_mib;
        const auto checkpoint_budget = load_control.budget();
        const auto checkpoint_cancelled = [&](bool force) {
            try {
                load_control.check_control(force);
                return false;
            } catch (ProofStop reason) {
                const auto cause = cancellation_cause(reason);
                if (cause.empty()) throw std::runtime_error("cannot inspect checkpoint cancel-file control");
                std::cerr << "Q3A_BATCH_CANCELLED cause=" << cause << " phase=checkpoint\n";
                return true;
            }
        };
        std::vector<std::string> job_reports(plan.jobs.size());
        std::vector<ParallelBatchJob> pending;
        int aggregate = 0;
        bool cancelled = !load_cancellation.empty();
        for (std::size_t index = 0; index < plan.jobs.size(); ++index) {
            const auto& job = plan.jobs[index];
            auto& job_report = job_reports[index];
            std::ostringstream jobs;
            const auto folder_name = "job-" + job.id;
            jobs << "{\"id\":" << std::quoted(job.id)
                 << ",\"engine\":" << std::quoted(job.engine)
                 << ",\"property\":" << std::quoted(job.property)
                 << ",\"depth\":" << job.depth << ",\"timeout_ms\":" << job.timeout_ms;
            if (!job.goal.empty()) jobs << ",\"goal\":" << std::quoted(job.goal);
            if (job.maximum_search_queries) {
                jobs << ",\"max_queries\":" << *job.maximum_search_queries;
            }
            if (job.minimum_feasibility_bound) {
                jobs << ",\"feasibility_frames\":" << *job.minimum_feasibility_bound;
            }
            if (plan.version == 3) {
                jobs << ",\"parameter_overrides\":{";
                const char* separator = "";
                for (const auto& [name, value] : job.parameters) {
                    jobs << separator << q3a::bundle::json_string(name) << ':' << q3a::bundle::json_string(value);
                    separator = ",";
                }
                jobs << '}';
            }
            if (!cancelled && checkpoint) cancelled = checkpoint_cancelled(true);
            if (cancelled) {
                jobs << ",\"result\":{\"status\":\"NOT_RUN\"}}";
                job_report = jobs.str();
                continue;
            }
            bool reused = false;
            for (auto prior = attempt; resume && prior > 1 && !reused;) {
                --prior;
                const auto folder = attempt_directory(prior) / folder_name;
                const auto marker = folder / "checkpoint.commit";
                if (!std::filesystem::exists(q3a::bundle::detail::absolute_windows_file_path(marker))) continue;
                auto payload = read_checkpoint_file(folder / "result.json", 64ULL * 1024 * 1024);
                if (!payload.empty() && payload.back() == '\n') payload.pop_back();
                if (read_checkpoint_file(marker, 128) != batch_commit(checkpoint_identity, prior, job.id, payload)) {
                    throw std::runtime_error("committed batch result digest differs for job " + job.id);
                }
                try {
                    std::optional<q3a::lowering::TIRModule> pdr_model;
                    std::optional<q3a::ProjectInput> configured;
                    checkpoint_budget.check();
                    if (!job.parameters.empty()) {
                        configured.emplace(*project);
                        q3a::SourceManager::apply_parameter_overrides(*configured, job.parameters);
                    }
                    const auto& effective = configured ? *configured : *project;
                    if (job.engine == "pdr") pdr_model.emplace(lower_project_tir(effective));
                    q3a::bundle::verify_batch_checkpoint(folder, effective, payload, job.engine, job.property,
                        job.goal, job.depth, job.timeout_ms, plan.memory_mib,
                        job.maximum_search_queries.value_or(q3a::pdr::kDefaultSearchQueries),
                        job.minimum_feasibility_bound.value_or(0), pdr_model ? &*pdr_model : nullptr, checkpoint_budget);
                    cancelled = checkpoint_cancelled(true);
                } catch (ProofStop reason) {
                    const auto cause = cancellation_cause(reason);
                    if (cause.empty()) throw std::runtime_error("cannot inspect checkpoint cancel-file control");
                    std::cerr << "Q3A_BATCH_CANCELLED cause=" << cause << " phase=checkpoint\n";
                    cancelled = true;
                }
                if (cancelled) break;
                jobs << ",\"result_directory\":" << std::quoted("attempt-" + std::to_string(prior) + "/" + folder_name)
                     << ",\"reused\":true,\"result\":" << payload << '}';
                reused = true;
            }
            if (reused || cancelled) {
                if (cancelled) jobs << ",\"result\":{\"status\":\"NOT_RUN\"}}";
                job_report = jobs.str();
                continue;
            }
            const auto folder = run_directory / folder_name;
            if (!std::filesystem::create_directory(q3a::bundle::detail::windows_file_path(folder))) {
                throw std::runtime_error("batch job output directory already exists");
            }
            const auto record = (folder / "result.json").u8string();
            const auto depth_option = job.engine == "pdr" ? "--max-depth" :
                job.engine == "induction" ? "--k" : "--frames";
            std::vector<std::string> arguments{
                argv[0], "prove", argv[2], "--timeout-ms", std::to_string(job.timeout_ms),
                "--run-record", record, "--engine", job.engine, "--property", job.property,
                depth_option, std::to_string(job.depth)};
            if (cancel_file && parallel.workers == 1) {
                arguments.insert(arguments.begin() + 5, {"--cancel-file", cancel_file});
            }
            std::vector<std::string> overrides;
            for (const auto& [name, value] : job.parameters) {
                overrides.insert(overrides.end(), {"--parameter", name, value});
            }
            arguments.insert(arguments.begin() + 3, overrides.begin(), overrides.end());
            if (!job.goal.empty()) arguments.push_back("--check-" + job.goal);
            if (job.engine == "bmc") {
                arguments.insert(arguments.end(), {"--bundle-dir", (folder / "bundle").u8string()});
            } else if (job.engine == "induction") {
                arguments.insert(arguments.end(),
                    {"--output-prefix", (folder / "proof").u8string(), "--bundle-dir", (folder / "bundle").u8string()});
            } else {
                arguments.insert(arguments.end(),
                    {"--evidence-dir", (folder / "certificate").u8string(), "--bundle-dir", (folder / "bundle").u8string()});
                if (job.maximum_search_queries) {
                    arguments.insert(arguments.end(), {"--max-queries", std::to_string(*job.maximum_search_queries)});
                }
                if (job.minimum_feasibility_bound) {
                    arguments.insert(arguments.end(),
                        {"--feasibility-frames", std::to_string(*job.minimum_feasibility_bound)});
                }
            }
            const auto result_directory = checkpoint
                ? "attempt-" + std::to_string(attempt) + "/" + folder_name : folder_name;
            if (parallel.workers > 1) {
                arguments.insert(arguments.begin(), {project->input_hash, project->manifest_sha256,
                    (folder / "worker.stderr.txt").u8string()});
                job_report = jobs.str();
                pending.push_back({&job, folder, result_directory, std::move(arguments), &job_report, nullptr, {}});
                continue;
            }
            std::vector<const char*> pointers;
            for (const auto& argument : arguments) pointers.push_back(argument.c_str());
            std::ostringstream result;
            std::string status;
            std::cerr << "Q3A_BATCH_JOB " << job.id << '\n';
            const auto code = product_prove(static_cast<int>(pointers.size()), pointers.data(),
                result, console_control, &*project, plan.memory_mib, &status);
            auto payload = result.str();
            if (!payload.empty() && payload.back() == '\n') payload.pop_back();
            aggregate = std::max(aggregate, code);
            cancelled = status == "CANCELLED";
            if (checkpoint && code == 0) {
                write_run_record(folder / "checkpoint.commit", batch_commit(checkpoint_identity, attempt, job.id, payload));
            }
            jobs << ",\"result_directory\":" << std::quoted(result_directory);
            if (checkpoint) jobs << ",\"reused\":false";
            jobs << ",\"result\":" << payload << '}';
            job_report = jobs.str();
        }
        if (parallel.workers > 1) {
            const q3a::MemoryBudget scheduler_budget({}, parallel.coordinator_mib);
            run_parallel_batch(pending, parallel, scheduler_budget, checkpoint_cancelled,
                               checkpoint_identity, attempt, aggregate, cancelled);
        }
        const auto code = cancelled ? 1 : aggregate;
        std::ostringstream report;
        report << "{\"schema_version\":1,\"exit_code\":" << code
               << ",\"status\":" << std::quoted(cancelled ? "CANCELLED" : statuses.at(aggregate))
               << ",\"plan_sha256\":" << std::quoted(plan.sha256)
               << ",\"build_id\":" << std::quoted(q3a::build_info::kBuildId);
        if (project) {
            report << ",\"source_set_sha256\":" << std::quoted(project->input_hash);
        } else {
            report << ",\"cancellation_cause\":" << std::quoted(load_cancellation)
                   << ",\"cancellation_stage\":\"source_loading\"";
        }
        report << ",\"memory_mib\":" << plan.memory_mib << ",\"workers\":" << parallel.workers;
        if (parallel.workers > 1) {
            report << ",\"coordinator_memory_mib\":" << parallel.coordinator_mib
                   << ",\"worker_memory_mib\":" << parallel.worker_mib
                   << ",\"peak_workers\":" << parallel.peak_workers;
        }
        if (plan.version >= 2) report << ",\"plan_schema_version\":" << plan.version;
        if (checkpoint) report << ",\"checkpoint_attempt\":" << attempt;
        if (cancelled) write_profile_stop(report, project ? "batch_jobs" : "source_loading", "cancelled");
        else if (aggregate != 0) write_profile_stop(report, "batch_jobs", "job_outcomes");
        report << ",\"jobs\":[";
        if (parallel.workers > 1) {
            std::uint64_t total = 0;
            for (const auto& row : job_reports) total += row.size();
            q3a::MemoryBudget({}, parallel.coordinator_mib).check(3 * total);
        }
        for (std::size_t i = 0; i < job_reports.size(); ++i) {
            if (i != 0) report << ',';
            report << job_reports[i];
        }
        report << "]}\n";
        const auto payload = report.str();
        write_run_record(run_directory / "batch.json", payload);
        std::cout << payload;
        return code;
    } catch (const q3a::MemoryBudgetExceeded& error) {
        std::cerr << "Q3A_RESOURCE_LIMIT MEMORY " << error.what() << '\n';
        std::cout << "{\"schema_version\":1,\"exit_code\":1,\"status\":\"INCONCLUSIVE\","
            "\"resource_limit\":\"memory\"";
        write_profile_stop(std::cout, "batch", "memory");
        std::cout << ",\"jobs\":[]}\n";
        return 1;
    } catch (const std::bad_alloc&) {
        std::cerr << "Q3A_RESOURCE_LIMIT MEMORY batch allocation failed\n";
        std::cout << "{\"schema_version\":1,\"exit_code\":1,\"status\":\"INCONCLUSIVE\","
            "\"resource_limit\":\"memory\"";
        write_profile_stop(std::cout, "batch", "memory");
        std::cout << ",\"jobs\":[]}\n";
        return 1;
    } catch (const std::exception& error) {
        std::cerr << "Q3A_BATCH_ERROR " << error.what() << '\n';
        std::cout << "{\"schema_version\":1,\"exit_code\":" << error_exit << ",\"status\":"
                  << std::quoted(statuses.at(error_exit));
        write_profile_stop(std::cout, "batch", error_exit == 2 ? "rejected_input" : "engine_error");
        if (error_exit == 2) write_input_diagnostic(std::cout, "Q3A_BATCH_ERROR", error.what(), nullptr);
        std::cout << ",\"jobs\":[]}\n";
        return error_exit;
    }
}


int product_bmc_sweep(int argc, const char* const* argv) {
    ProofCommand control(true);
    control.console_control = install_console_control();
    control.engine = "bmc";
    std::uint64_t bound = 0;
    std::optional<q3a::pdr::BoundedCone> cone;
    const auto report = [&](std::string_view status, ProofExit exit, std::string_view resource = {}) {
        std::cout << "{\"schema_version\":1,\"transitions\":" << bound
                  << ",\"status\":" << std::quoted(status)
                  << ",\"exit_code\":" << static_cast<int>(exit);
        if (!control.saved_bundle.empty()) {
            std::cout << ",\"bundle\":" << q3a::bundle::json_string(control.saved_bundle.u8string());
        }
        write_proof_stop(std::cout, control.stage, status, exit, resource);
        write_input_diagnostic(std::cout, control);
        std::cout << "}\n";
        return static_cast<int>(exit);
    };
    try {
        if (argc < 7 || std::string_view(argv[3]) != "--property" || !*argv[4] ||
            std::string_view(argv[5]) != "--frames") {
            throw std::invalid_argument("expected PROJECT --property NAME --frames N");
        }
        std::uint64_t maximum = 0;
        if (!parse_limit(argv[6], maximum) || maximum > 10000) {
            throw std::invalid_argument("--frames must be an integer in 0..10000");
        }
        std::filesystem::path bundle;
        bool reduce_model = false;
        for (int i = 7; i < argc; i += 2) {
            if (i + 1 == argc || !*argv[i + 1]) {
                throw std::invalid_argument("missing incremental BMC option value");
            }
            const std::string_view option(argv[i]);
            if (option == "--bundle-dir" && bundle.empty()) {
                bundle = std::filesystem::u8path(argv[i + 1]);
                continue;
            }
            if (option == "--model" && !reduce_model && std::string_view(argv[i + 1]) == "cone") {
                reduce_model = true;
                continue;
            }
            if (option == "--exit-codes" && !control.distinct_exit_codes &&
                std::string_view(argv[i + 1]) == "distinct") {
                control.distinct_exit_codes = true;
                continue;
            }
            std::uint64_t limit = 0;
            if (!parse_limit(argv[i + 1], limit) || limit == 0) {
                throw std::invalid_argument("expected a positive incremental BMC resource limit");
            }
            if (option == "--timeout-ms" && control.timeout.count() == 0 && limit <= 86400000) {
                control.timeout = std::chrono::milliseconds(limit);
            } else if (option == "--memory-mib" && control.job_memory_mib == 0 && limit <= 65536) {
                control.job_memory_mib = limit;
            } else {
                throw std::invalid_argument("unknown, repeated or out-of-range incremental BMC option");
            }
        }
        const auto manifest = std::filesystem::u8path(argv[2]);
        const std::string name(argv[4]);
        const auto project = load_proof_project(manifest, control);
        using q3a::frontend::SyntaxProfile;
        const auto profile = q3a::frontend::project_syntax_profile(project.profile_id);
        if (profile != SyntaxProfile::Released && profile != SyntaxProfile::ExpandedReleased) {
            throw std::invalid_argument("bmc-sweep requires a two-state product profile");
        }
        control.enter_stage("elaboration");
        const auto model = lower_project_tir(project);
        const auto target = std::find_if(model.properties.begin(), model.properties.end(),
            [&](const auto& item) {
                return item.name == name && (item.kind == "assert" || item.kind == "cover");
            });
        if (target == model.properties.end()) {
            throw std::invalid_argument("unknown assertion or cover '" + name + "'");
        }
        const bool cover = target->kind == "cover";
        const auto memory = control.budget();
        if (reduce_model) {
            control.enter_stage("property_cone");
            q3a::sat::Solver validation([&](std::uint64_t bytes) { memory.check(bytes); });
            q3a::sat::TransitionCnfEncoder validate(validation, model);
            cone.emplace(q3a::pdr::project_bounded_model(model, name));
            memory.check();
        }
        {
            q3a::sat::Solver solver([&](std::uint64_t pending) { memory.check(pending); }, true);
            q3a::sat::TransitionCnfEncoder encoder(solver, cone ? cone->model : model);
            for (; bound <= maximum; ++bound) {
                control.enter_stage("incremental_encoding");
                encoder.extend_bounded(bound);
                const auto encoded_clauses = solver.clause_count();
                control.enter_stage("incremental_feasibility");
                const auto feasibility = solver.solve_incremental().status;
                if (feasibility == q3a::sat::Status::Unsatisfiable) {
                    return report("INCONSISTENT_MODEL_OR_ASSUMPTIONS", ProofExit::Inconclusive);
                }
                if (feasibility == q3a::sat::Status::Unknown) {
                    return report("UNKNOWN", ProofExit::Inconclusive);
                }
                control.enter_stage("incremental_goal");
                bool incomplete = false;
                std::vector<q3a::sat::Literal> goals;
                if (cover) {
                    auto query = encoder.add_cover_hit(name, true);
                    incomplete = encoder.boundary_incomplete(query);
                    goals = std::move(query.hit_literals);
                } else {
                    auto query = encoder.add_assertion_violation(name, true);
                    incomplete = encoder.boundary_incomplete(query);
                    goals = std::move(query.violation_literals);
                }
                q3a::sat::Result result;
                result.status = q3a::sat::Status::Unsatisfiable;
                if (!goals.empty()) result = solver.solve_with_temporary_clause(goals, {}, true);
                if (result.status == q3a::sat::Status::Unknown) {
                    return report("UNKNOWN", ProofExit::Inconclusive);
                }
                if (result.status == q3a::sat::Status::Satisfiable) break;
                std::cout << "{\"schema_version\":1,\"transitions\":" << bound
                          << ",\"status\":"
                          << (cover ? "\"BOUNDED_COVER_MISS\"" : "\"BOUNDED_PASS\"")
                          << ",\"boundary_incomplete\":" << (incomplete ? "true" : "false")
                          << ",\"clauses_before_goal\":" << encoded_clauses
                          << ",\"variables\":" << solver.variable_count()
                          << ",\"reused_goal_clauses\":" << result.reused_clauses;
                if (cone) {
                    std::cout << ",\"cone_signal_bits\":" << cone->signal_bits
                              << ",\"full_signal_bits\":" << cone->full_signal_bits;
                }
                const auto exit = !cover && control.distinct_exit_codes ? ProofExit::BoundedPass : ProofExit::Inconclusive;
                if (cover) write_proof_stop(std::cout, control.stage, "BOUNDED_COVER_MISS", exit);
                std::cout << ",\"exit_code\":" << static_cast<int>(exit) << "}\n";
                if (bound == maximum) return static_cast<int>(exit);
            }
        }
        // Publish only a canonical witness after releasing the reduced model and solver.
        cone.reset();
        bounded_check_project(project, manifest, name, bound, {}, {}, bundle, {}, control, nullptr, &model);
        if (control.exit == ProofExit::Inconclusive && control.resource_limit.empty()) {
            std::cerr << "Q3A_BMC_SWEEP_ERROR incremental goal did not reproduce in canonical BMC\n";
            return report("ENGINE_ERROR", ProofExit::EngineError);
        }
        return report(control.status, control.exit, control.resource_limit);
    } catch (ProofStop stop) {
        if (stop == ProofStop::ControlError) return report("ENGINE_ERROR", ProofExit::EngineError);
        return report(stop == ProofStop::Timeout ? "TIMEOUT" : "CANCELLED", ProofExit::Inconclusive);
    } catch (const q3a::MemoryBudgetExceeded& error) {
        std::cerr << "Q3A_BMC_SWEEP_MEMORY " << error.what() << '\n';
        return report("RESOURCE_LIMIT", ProofExit::Inconclusive, "memory");
    } catch (const std::bad_alloc&) {
        return report("RESOURCE_LIMIT", ProofExit::Inconclusive, "memory");
    } catch (const std::logic_error& error) {
        std::cerr << "Q3A_BMC_SWEEP_ERROR " << error.what() << '\n';
        const bool input = dynamic_cast<const std::invalid_argument*>(&error) != nullptr;
        if (input) {
            control.input_diagnostic = ProofCommand::InputFailure{"Q3A_INPUT_ERROR", std::nullopt, error.what()};
        }
        return report(input ? "SETUP_ERROR" : "ENGINE_ERROR",
                      input ? ProofExit::SetupError : ProofExit::EngineError);
    } catch (const std::exception&) {
        finish_proof_diagnostic(control, ProofOperation::Product);
        return report(control.status, control.exit, control.resource_limit);
    }
}

int product_composition(int argc, const char* const* argv, bool reopen) {
    try {
        const auto directory_option = reopen ? "--evidence-dir" : "--output-dir";
        if (argc < 7 || std::string_view(argv[3]) != "--plan" || std::string_view(argv[5]) != directory_option) {
            throw std::invalid_argument("expected PROJECT --plan FILE and an evidence directory");
        }
        ProofCommand control(true);
        control.console_control = install_console_control();
        for (int i = 7; i < argc; i += 2) {
            if (i + 1 == argc) throw std::invalid_argument("composition option is missing a value");
            const std::string_view option(argv[i]);
            if (option == "--cancel-file" && control.cancel_file.empty()) {
                control.cancel_file = std::filesystem::absolute(std::filesystem::u8path(argv[i + 1]));
                continue;
            }
            std::uint64_t number = 0;
            if (!parse_limit(argv[i + 1], number) || number == 0) {
                throw std::invalid_argument("composition limits must be positive integers");
            }
            if (option == "--timeout-ms" && control.timeout.count() == 0 && number <= 86400000) {
                control.timeout = std::chrono::milliseconds(number);
            } else if (option == "--memory-mib" && control.job_memory_mib == 0 && number <= 65536) {
                control.job_memory_mib = number;
            } else {
                throw std::invalid_argument("invalid or repeated composition limit");
            }
        }
        const auto memory = control.budget();
        memory.check();
        const auto project = load_proof_project(std::filesystem::u8path(argv[2]), control);
        const auto model = lower_project_tir(project);
        memory.check();
        return q3a::composition::check(model, std::filesystem::u8path(argv[4]), std::filesystem::u8path(argv[6]),
            project.manifest_sha256, reopen, memory, std::cout);
    } catch (ProofStop stop) {
        const auto status = stop == ProofStop::Timeout ? "TIMEOUT" :
            cancellation_cause(stop).empty() ? "ENGINE_ERROR" : "CANCELLED";
        std::cout << "{\"status\":" << std::quoted(status) << "}\n";
        return stop == ProofStop::ControlError ? 3 : 1;
    } catch (const q3a::MemoryBudgetExceeded& error) {
        std::cerr << "Q3A_COMPOSITION_RESOURCE " << error.what() << '\n';
    } catch (const std::bad_alloc&) {
        std::cerr << "Q3A_COMPOSITION_RESOURCE allocation failed\n";
    } catch (const std::exception& error) {
        std::cerr << "Q3A_COMPOSITION_ERROR " << error.what() << '\n';
        std::cout << "{\"status\":\"REJECTED\"}\n";
        return 2;
    }
    std::cout << "{\"status\":\"RESOURCE_LIMIT\"}\n";
    return 1;
}

int product_equivalence(int argc, const char* const* argv, bool reopen) {
    try {
        const auto directory_option = reopen ? "--evidence-dir" : "--output-dir";
        if (argc < 8 || std::string_view(argv[4]) != "--plan" || std::string_view(argv[6]) != directory_option) {
            throw std::invalid_argument("expected REFERENCE IMPLEMENTATION --plan FILE and an evidence directory");
        }
        ProofCommand control(true);
        control.console_control = install_console_control();
        std::size_t depth = 32;
        bool depth_given = false;
        for (int i = 8; i < argc; i += 2) {
            if (i + 1 == argc) throw std::invalid_argument("equivalence option is missing a value");
            const std::string_view option(argv[i]);
            if (option == "--cancel-file" && control.cancel_file.empty()) {
                control.cancel_file = std::filesystem::absolute(std::filesystem::u8path(argv[i + 1]));
                continue;
            }
            std::uint64_t value = 0;
            if (!parse_limit(argv[i + 1], value) || value == 0) {
                throw std::invalid_argument("equivalence limits must be positive integers");
            }
            if (option == "--timeout-ms" && control.timeout.count() == 0 && value <= 86400000) {
                control.timeout = std::chrono::milliseconds(value);
            } else if (option == "--memory-mib" && control.job_memory_mib == 0 && value <= 65536) {
                control.job_memory_mib = value;
            } else if (option == "--max-depth" && !reopen && !depth_given && value <= q3a::pdr::kMaximumDepth) {
                depth = static_cast<std::size_t>(value);
                depth_given = true;
            } else {
                throw std::invalid_argument("invalid or repeated equivalence option");
            }
        }
        const auto memory = control.budget();
        const auto load = [&](const char* path) {
            memory.check();
            const auto project = load_proof_project(std::filesystem::u8path(path), control);
            q3a::equivalence::Design design;
            if (!project.startup_resets.empty()) {
                throw std::invalid_argument("equivalence uses the reset sequence in its own plan");
            }
            design.manifest_sha256 = project.manifest_sha256;
            design.model = lower_project_tir(project, &design.ports);
            return design;
        };
        const auto reference = load(argv[2]);
        const auto implementation = load(argv[3]);
        return q3a::equivalence::check(reference, implementation, std::filesystem::u8path(argv[5]),
            std::filesystem::u8path(argv[7]), reopen, depth, memory, std::cout);
    } catch (ProofStop stop) {
        const auto status = stop == ProofStop::Timeout ? "TIMEOUT" :
            cancellation_cause(stop).empty() ? "ENGINE_ERROR" : "CANCELLED";
        std::cout << "{\"status\":" << std::quoted(status) << "}\n";
        return stop == ProofStop::ControlError ? 3 : 1;
    } catch (const q3a::MemoryBudgetExceeded& error) {
        std::cerr << "Q3A_EQUIVALENCE_RESOURCE " << error.what() << '\n';
    } catch (const std::bad_alloc&) {
        std::cerr << "Q3A_EQUIVALENCE_RESOURCE allocation failed\n";
    } catch (const std::exception& error) {
        std::cerr << "Q3A_EQUIVALENCE_ERROR " << error.what() << '\n';
        std::cout << "{\"status\":\"REJECTED\"}\n";
        return 2;
    }
    std::cout << "{\"status\":\"RESOURCE_LIMIT\"}\n";
    return 1;
}

#ifdef Q3A_ENABLE_DEVELOPMENT_MEMORY
enum class DevelopmentMemoryMode { Prove, VerifyProof, VerifyRange, DebugRange };

int development_memory(int argc, const char* const* argv, DevelopmentMemoryMode mode) {
    const bool proving = mode == DevelopmentMemoryMode::Prove;
    const bool verify_range = mode == DevelopmentMemoryMode::VerifyRange;
    const bool debug_range = mode == DevelopmentMemoryMode::DebugRange;
    const auto report = [](const char* status, int exit_code, const char* reason = nullptr,
                           const std::exception* error = nullptr) {
        return report_profile_status("memory_proof", status, exit_code, reason, error);
    };
    try {
        const auto evidence_option = (verify_range || debug_range) ? "--trace" : proving ? "--output-dir" : "--evidence-dir";
        if (argc < 9 || std::string_view(argv[3]) != "--property" || std::string_view(argv[5]) != evidence_option ||
            std::string_view(argv[7]) != "--max-cells") {
            throw std::invalid_argument("expected PROJECT --property NAME, the evidence path, and --max-cells N");
        }
        std::uint64_t cells = 0;
        if (!parse_limit(argv[8], cells) || cells == 0) {
            throw std::invalid_argument("maximum memory cell count must be positive");
        }
        ProofCommand control(true);
        control.console_control = install_console_control();
        std::set<std::string_view> seen;
        std::size_t depth = 32;
        std::size_t queries = q3a::pdr::kDefaultSearchQueries;
        bool diagnose_range = false;
        std::filesystem::path range_trace;
        std::filesystem::path test_session;
        std::optional<std::size_t> activation_bound;
        for (int i = 9; i < argc;) {
            const std::string_view option(argv[i++]);
            if (!seen.insert(option).second) throw std::invalid_argument("memory proof option is repeated");
            if (option == "--diagnose-range") {
                if (!proving) throw std::invalid_argument("range diagnosis applies only to memory proof search");
                diagnose_range = true;
                continue;
            }
            if (i == argc) throw std::invalid_argument("memory proof option has no value");
            const auto* raw = argv[i++];
            if (option == "--test-session" && debug_range) {
                test_session = std::filesystem::absolute(std::filesystem::u8path(raw));
                continue;
            }
            if (option == "--range-trace" && proving) {
                range_trace = std::filesystem::u8path(raw);
                if (range_trace.empty()) throw std::invalid_argument("memory range trace requires a file path");
                continue;
            }
            if (option == "--cancel-file") {
                control.cancel_file = std::filesystem::absolute(std::filesystem::u8path(raw));
                continue;
            }
            std::uint64_t value = 0;
            if (!parse_limit(raw, value)) throw std::invalid_argument("invalid memory proof limit");
            if (option == "--activation-frames" && !verify_range && !debug_range && value <= q3a::pdr::kMaximumDepth) {
                activation_bound = static_cast<std::size_t>(value);
                continue;
            }
            if (value == 0) throw std::invalid_argument("memory proof limits must be positive integers");
            if (option == "--max-depth" && proving && value <= q3a::pdr::kMaximumDepth) {
                depth = static_cast<std::size_t>(value);
            } else if (option == "--max-queries" && proving && value <= std::numeric_limits<std::size_t>::max()) {
                queries = static_cast<std::size_t>(value);
            } else if (option == "--timeout-ms" && value <= 86400000) {
                control.timeout = std::chrono::milliseconds(value);
            } else if (option == "--memory-mib" && value <= 65536) {
                control.job_memory_mib = value;
            } else {
                throw std::invalid_argument("invalid memory proof limit");
            }
        }

        const auto memory = control.budget();
        memory.check();
        const auto project = load_proof_project(std::filesystem::u8path(argv[2]), control);
        constexpr auto profile = "Q3A-EXACT-MEMORY-DEVELOPMENT";
        const auto input_identity = q3a::sha256_hex(std::string(profile) + "\n" + project.input_hash +
                                                   "\n" + project.manifest_sha256);
        const auto units = parse_project_units(project, q3a::frontend::SyntaxProfile::ExactMemoryDevelopment);
        if (units.size() != 1) {
            throw std::invalid_argument("the development memory project requires one source unit");
        }
        const auto design = q3a::elaboration::elaborate_top(units, project.top_module,
            project.parameters, profile, input_identity);
        const auto model = q3a::lowering::lower_exact_memory_source(units.front(), design, cells, &memory);
        memory.check();

        using q3a::memory_proof::Outcome;
        const auto evidence = std::filesystem::u8path(argv[6]);
        if (debug_range) {
            const auto session = q3a::bundle::open_memory_range_debug_session(evidence, model, project, argv[4], memory);
            const auto result = q3a::debug::run_native_debug(session, test_session);
            return result == 0 && !test_session.empty() ? report("DEBUG_SESSION_VERIFIED", 0) : result;
        }
        const auto result = verify_range
            ? q3a::memory_proof::Result{Outcome::RangeUnproved, argv[4],
                q3a::memory_proof::reopen_range_trace(model, argv[4], evidence, memory)}
            : q3a::memory_proof::check(model, argv[4], evidence, !proving, depth, queries, memory,
                                      diagnose_range, range_trace, activation_bound);
        const char* status = result.outcome == Outcome::Proven ? (proving ? "PROVEN" : "REVALIDATED")
            : result.outcome == Outcome::Inconsistent ? "INCONSISTENT"
            : result.outcome == Outcome::RangeUnproved ? "RANGE_UNPROVED" : "PROPERTY_UNPROVED";
        int exit_code = result.outcome == Outcome::Proven ? 0 : 1;
        if (verify_range) {
            const bool pending = result.range_witness->boundary_incomplete;
            status = pending ? "RANGE_WITNESS_PENDING_ASSUMPTION" : "RANGE_WITNESS_REVALIDATED";
            exit_code = pending ? 1 : 0;
        }
        using q3a::bundle::json_string;
        std::cout << "{\"schema_version\":1,\"status\":" << std::quoted(status) << ",\"exit_code\":" << exit_code
                  << ",\"profile\":" << json_string(profile) << ",\"property\":" << json_string(result.property)
                  << ",\"model_input_sha256\":" << json_string(input_identity)
                  << ",\"source_set_sha256\":" << json_string(project.input_hash)
                  << ",\"manifest_sha256\":" << json_string(project.manifest_sha256);
        if (result.inconsistent_bound) {
            std::cout << ",\"inconsistent_bound\":" << *result.inconsistent_bound;
        }
        if (verify_range && exit_code == 1) {
            write_profile_stop(std::cout, "memory_proof", "pending_assumption");
        } else if (!verify_range && result.outcome == Outcome::Inconsistent) {
            write_profile_stop(std::cout, "memory_proof", "infeasible_environment");
        } else if (!verify_range && result.outcome == Outcome::RangeUnproved) {
            write_profile_stop(std::cout, "memory_proof", "range_unproved");
        } else if (!verify_range && result.outcome == Outcome::PropertyUnproved) {
            write_profile_stop(std::cout, "memory_proof", "property_unproved");
        }
        if (result.activation) {
            using q3a::memory_proof::ActivationStatus;
            const auto& checked = *result.activation;
            const char* label = "UNKNOWN";
            switch (checked.status) {
                case ActivationStatus::Activated: label = "ACTIVATED"; break;
                case ActivationStatus::PendingAssumption: label = "PENDING_ASSUMPTION"; break;
                case ActivationStatus::NotFoundWithinBound: label = "NOT_FOUND_WITHIN_BOUND"; break;
                case ActivationStatus::Inconsistent: label = "INCONSISTENT"; break;
                case ActivationStatus::Unknown: break;
            }
            std::cout << ",\"activation\":{\"status\":" << json_string(label)
                      << ",\"transition_bound\":" << checked.bound;
            if (checked.frame) std::cout << ",\"frame\":" << *checked.frame;
            std::cout << '}';
        }
        if (result.range_witness) {
            if (!range_trace.empty()) std::cout << ",\"range_trace_saved\":true";
            const auto& witness = *result.range_witness;
            std::cout << ",\"range_witness\":{\"frame\":" << witness.frame
                      << ",\"boundary_incomplete\":" << (witness.boundary_incomplete ? "true" : "false")
                      << ",\"accesses\":[";
            const char* separator = "";
            for (const auto& access : witness.accesses) {
                std::cout << separator << "{\"property\":" << json_string(access.property)
                          << ",\"file\":" << json_string(access.location.file)
                          << ",\"line\":" << access.location.line << ",\"column\":" << access.location.column
                          << ",\"address_signal\":" << json_string(access.address_signal)
                          << ",\"address\":" << json_string(std::to_string(access.address))
                          << ",\"first\":" << json_string(std::to_string(access.first))
                          << ",\"last\":" << json_string(std::to_string(access.last)) << '}';
                separator = ",";
            }
            std::cout << "]}";
        }
        std::cout << "}\n";
        return exit_code;
    } catch (ProofStop stop) {
        if (stop == ProofStop::ControlError) return report("ENGINE_ERROR", 3, "control_error");
        return stop == ProofStop::Timeout ? report("TIMEOUT", 1, "wall_time") : report("CANCELLED", 1, "cancelled");
    } catch (const q3a::MemoryBudgetExceeded& error) {
        std::cerr << "Q3A_MEMORY_RESOURCE " << error.what() << '\n';
        return report("RESOURCE_LIMIT", 1, "memory_budget");
    } catch (const std::bad_alloc&) {
        return report("RESOURCE_LIMIT", 1, "allocation_failed");
    } catch (const std::exception& error) {
        std::cerr << "Q3A_MEMORY_ERROR " << error.what() << '\n';
        return report("REJECTED", 2, "rejected_input", &error);
    }
}
#endif

void apply_input_domain_bindings(q3a::lowering::EventMaskModel& model,
                                const q3a::ProjectInput& project,
                                const q3a::elaboration::ElaboratedModule& top) {
    if (project.input_domains.empty()) return;
    using q3a::lowering::TypedExpression;
    auto& transition = model.transition;
    std::map<std::string, const TypedExpression*> definitions;
    for (const auto& equation : transition.combinational_equations) {
        definitions.emplace(equation.target, &equation.expression);
    }
    std::set<std::string> clock_dependencies;
    const auto visit = [&](const auto& self, const TypedExpression& expression) -> void {
        if (expression.kind == "signal" && clock_dependencies.insert(expression.value).second) {
            const auto source = definitions.find(expression.value);
            if (source != definitions.end()) self(self, *source->second);
        }
        for (const auto& operand : expression.operands) self(self, operand);
    };
    for (const auto& [clock, edge] : model.edge_signals) {
        visit(visit, TypedExpression{"signal", clock, 1, false, {}, {}});
        visit(visit, TypedExpression{"signal", edge, 1, false, {}, {}});
    }
    // Build the clock dependency set before adding equations so its
    // expression pointers refer only to the original model.
    const auto find_signal = [&](const std::string& name) {
        return std::find_if(transition.signals.begin(), transition.signals.end(),
            [&](const auto& signal) { return signal.name == name; });
    };
    for (const auto& [name, clock] : project.input_domains) {
        const auto edge = model.edge_signals.find(clock);
        if (edge == model.edge_signals.end()) {
            throw std::invalid_argument("input_domain clock is not a modeled event domain: " + clock);
        }
        const auto port = std::find_if(top.ports.begin(), top.ports.end(), [&](const auto& candidate) {
            return candidate.name == name && candidate.direction == q3a::frontend::PortDirection::Input;
        });
        const auto signal = find_signal(name);
        if (port == top.ports.end() || signal == transition.signals.end() || signal->role != "input") {
            throw std::invalid_argument("input_domain must name a top-level data input: " + name);
        }
        if (clock_dependencies.count(name) || std::any_of(model.async_resets.begin(), model.async_resets.end(),
                [&](const auto& entry) {
                    return std::any_of(entry.second.begin(), entry.second.end(),
                        [&](const auto& control) { return control.signal == name; });
                })) {
            throw std::invalid_argument("input_domain cannot bind a clock dependency or asynchronous reset: " + name);
        }
        const auto next_name = "__q3a_input_domain_fresh_" + name;
        const auto held_name = "__q3a_input_domain_held_" + name;
        if (find_signal(next_name) != transition.signals.end() || find_signal(held_name) != transition.signals.end()) {
            throw std::invalid_argument("input_domain generated signal conflicts with RTL: " + name);
        }
        const auto width = signal->width;
        const auto is_signed = signal->is_signed;
        const auto location = signal->location;
        signal->role = "internal";
        transition.signals.emplace_back(next_name, width, is_signed, "input", location);
        transition.signals.emplace_back(held_name, width, is_signed, "state", location);
        transition.combinational_equations.push_back({name, width,
            {"conditional", "?:", width, is_signed, location, {
                {"signal", edge->second, 1, false, location, {}},
                {"signal", next_name, width, is_signed, location, {}},
                {"signal", held_name, width, is_signed, location, {}}}}, location});
        // The selected value becomes the prior value for the next global
        // step. Before the first domain edge, its initial value is free.
        transition.next_state_equations.push_back({held_name, width,
            {"signal", name, width, is_signed, location, {}}, location});
        model.state_domains.emplace(held_name, q3a::lowering::kGlobalEventStep);
    }
}

void apply_initial_reset_constraints(q3a::lowering::EventMaskModel& model,
                                     const q3a::ProjectInput& project) {
    for (const auto& [reset_signal, active_high] : project.initial_resets) {
        bool reset_found = false;
        for (const auto& [target, controls] : model.async_resets) {
            (void)target;
            for (const auto& reset : controls) {
                if (reset.signal != reset_signal) continue;
                reset_found = true;
                if (reset.active_high != active_high) {
                    throw std::invalid_argument("initial_reset polarity does not match RTL asynchronous reset: " +
                                                reset_signal);
                }
            }
        }
        if (!reset_found) {
            throw std::invalid_argument("initial_reset signal is not used by a supported asynchronous reset: " +
                                        reset_signal);
        }
        const auto source = std::find_if(model.transition.signals.begin(), model.transition.signals.end(),
            [&](const auto& signal) { return signal.name == reset_signal; });
        if (source == model.transition.signals.end() || source->role != "input" || source->width != 1) {
            throw std::invalid_argument("initial_reset must name a one-bit input: " + reset_signal);
        }
        const auto history_name = "__q3a_reset_previous_" + reset_signal;
        const auto history = std::find_if(model.transition.signals.begin(), model.transition.signals.end(),
            [&](const auto& signal) { return signal.name == history_name; });
        if (history == model.transition.signals.end() || history->role != "state" || history->width != 1) {
            throw std::invalid_argument("initial_reset is missing its asynchronous reset history state: " +
                                        reset_signal);
        }
        model.transition.initial_values.push_back(
            {reset_signal, active_high ? 1U : 0U, source->location});
        // Initialize the remembered reset level to the deasserted value. The
        // first transition then models reset assertion at the initial sample.
        model.transition.initial_values.push_back(
            {history_name, active_high ? 0U : 1U, history->location});
    }
}

template<class Lower>
auto with_event_source(const q3a::ProjectInput& project,
                       const std::function<void()>& checkpoint, const Lower& lower) {
    const bool synthesis = q3a::frontend::is_event_mask_synthesis_profile(project.profile_id);
    const auto profile = synthesis ? project.profile_id : q3a::lowering::kFreeEventMaskProfile;
    const auto input_identity = q3a::sha256_hex(std::string(profile) + "\n" + project.input_hash +
                                               "\n" + project.manifest_sha256);
    const auto units = parse_project_units(project, synthesis
        ? q3a::frontend::SyntaxProfile::EventMaskSynthesisDevelopment
        : q3a::frontend::SyntaxProfile::EventMaskDevelopment, checkpoint);
    if (checkpoint) checkpoint();
    auto design = q3a::elaboration::elaborate_top(units, project.top_module,
        project.parameters, profile, input_identity);
    report_elaboration_warnings(design);
    design.allow_undriven_packed = project.allow_undriven_packed;
    design.loop_expansion_nodes = project.loop_expansion_nodes;
    design.event_fixed_inputs = project.fixed_inputs;
    design.event_abstract_memories = project.abstract_memories;
    for (const auto& name : project.abstract_memories) {
        const auto memory = std::find_if(design.top.memories.begin(), design.top.memories.end(),
            [&](const auto& array) { return array.element.name == name; });
        if (memory == design.top.memories.end())
            throw std::invalid_argument("abstract_memory must name a top-level unpacked memory: " + name);
    }
    if (checkpoint) checkpoint();
    return lower(units, design);
}

void collect_covergroup_clocks(const std::vector<q3a::frontend::SyntaxUnit>& units, const std::string& top,
                              std::map<std::string, std::string>& clocks) {
    for (const auto& unit : units) {
        for (const auto& module : unit.modules) {
            if (module.name != top) continue;
            std::map<std::string, std::string> declared;
            for (const auto& group : module.covergroups) declared.emplace(group.name, group.clock);
            for (const auto& instance : module.covergroup_instances)
                clocks.emplace(instance.name, declared.at(instance.type));
        }
    }
}

q3a::lowering::TIRModule lower_event_coverage_source(const q3a::ProjectInput& project,
    q3a::lowering::EventStateBindings& bindings, std::map<std::string, std::string>& clocks,
    const std::function<void()>& checkpoint) {
    if (!project.fixed_inputs.empty() || !project.abstract_memories.empty())
        throw std::invalid_argument("coverage source analysis requires the unrestricted, exact RTL model");
    return with_event_source(project, checkpoint, [&](const auto& units, const auto& design) {
        auto model = q3a::lowering::lower_event_domain_equations(
            units, design, bindings, q3a::lowering::PackedReadEncoding::Legacy, checkpoint);
        collect_covergroup_clocks(units, design.top.name, clocks);
        return model;
    });
}

q3a::lowering::EventMaskModel lower_event_project(const q3a::ProjectInput& project,
                                                  bool build_startup_image, const std::function<void()>& checkpoint,
                                                  std::optional<std::string_view> liveness_target,
                                                  std::map<std::string, std::string>* coverage_clocks) {
    if (liveness_target && !project.abstract_memories.empty())
        throw std::invalid_argument("abstract_memory supports safety assertions and bounded cover goals");
    // Release the parsed and elaborated source before constructing the reset image.
    auto model = with_event_source(project, checkpoint, [&](const auto& units, const auto& design) {
        auto result = q3a::lowering::lower_free_event_mask(units, design, project.event_cnf_encoding,
                                                           checkpoint, liveness_target);
        if (coverage_clocks) collect_covergroup_clocks(units, design.top.name, *coverage_clocks);
        apply_initial_reset_constraints(result, project);
        apply_input_domain_bindings(result, project, design.top);
        return result;
    });
    if (checkpoint) checkpoint();
    if (build_startup_image) apply_initial_state_constraints(model.transition, project, &model);
    if (checkpoint) checkpoint();
    return model;
}


std::string_view event_source_invariant(const q3a::lowering::TIRModule& model,
                                        const q3a::lowering::TIRProperty& property) {
    if (property.kind != "assert" || property.consequent ||
        !q3a::lowering::is_same_sample_sequence(property.antecedent) ||
        property.antecedent.terms.size() != 1) return {};
    const auto* predicate = &property.antecedent.terms.front().predicate;
    // Event lowering wraps the source predicate in disable and edge guards.
    const auto unwrap = [&](std::string_view prefix, bool negated) {
        if (predicate->kind != "binary" || predicate->value != "||" ||
            predicate->operands.size() != 2) return;
        const auto* guard = &predicate->operands.front();
        if (negated) {
            if (guard->kind != "unary" || guard->value != "!" || guard->operands.size() != 1) return;
            guard = &guard->operands.front();
        }
        if (guard->kind == "signal" && std::string_view{guard->value}.substr(0, prefix.size()) == prefix)
            predicate = &predicate->operands.back();
    };
    unwrap("__q3a_disable_", false);
    unwrap("__q3a_event_", true);
    if (predicate->kind != "signal" || predicate->width != 1 ||
        predicate->value.compare(0, 6, "__q3a_") == 0) return q3a::pdr::event_history_invariant(model, property);
    const auto signal = std::find_if(model.signals.begin(), model.signals.end(), [&](const auto& item) {
        return item.name == predicate->value && item.width == 1 && item.role != "input";
    });
    return signal == model.signals.end() ? std::string_view{} : std::string_view{signal->name};
}

// Own the decoded values across source-model reload without keeping a map per
// frame. Missing startup-only values are marked until rebuilt from equations.
class PackedEventFrames {
public:
    PackedEventFrames(const q3a::lowering::TIRModule& model, std::size_t count,
                      const q3a::MemoryBudget& memory) {
        std::size_t frame_bits = 0;
        fields_.reserve(model.signals.size());
        for (const auto& signal : model.signals) {
            const auto inserted = fields_.emplace(signal.name, Field{
                fields_.size(), frame_bits, signal.width});
            if (!inserted.second) throw std::logic_error("duplicate event frame signal");
            frame_bits += signal.width;
        }
        frame_words_ = word_count(frame_bits);
        if (count == 0 || frame_words_ > words_.max_size() / count ||
            fields_.size() > present_.max_size() / count) {
            throw std::length_error("event frame storage exceeds container limits");
        }
        memory.check((count * frame_words_ + word_count(count * fields_.size())) *
            sizeof(std::uint64_t));
        words_.resize(count * frame_words_);
        present_.resize(count * fields_.size());
    }

    void put(std::size_t frame, const std::string& name, const q3a::lowering::PackedValue& value) {
        const auto& field = fields_.at(name);
        if (!value.fits(field.width)) throw std::logic_error("event frame value exceeds signal width");
        if (has(frame, field)) throw std::logic_error("duplicate event frame value");
        const auto start = frame * frame_words_ + field.offset / 64;
        const auto shift = field.offset % 64;
        for (std::size_t word = 0; word < word_count(field.width); ++word) {
            const auto data = value.limb(word);
            words_[start + word] |= data << shift;
            if (limb_bits(field, word) > 64 - shift)
                words_[start + word + 1] |= data >> (64 - shift);
        }
        present_[frame * fields_.size() + field.index] = true;
    }

    q3a::lowering::PackedValue get(std::size_t frame, const std::string& name) const {
        const auto& field = fields_.at(name);
        if (!has(frame, field)) throw std::logic_error("missing event frame value");
        return value(frame, field);
    }

    q3a::replay::Frame unpack(std::size_t frame) const {
        q3a::replay::Frame result;
        for (const auto& [name, field] : fields_)
            if (has(frame, field)) result.emplace(name, value(frame, field));
        return result;
    }

private:
    struct Field { std::size_t index, offset, width; };

    static std::size_t word_count(std::size_t bits) { return bits / 64 + (bits % 64 != 0); }
    static std::size_t limb_bits(const Field& field, std::size_t word) {
        return std::min<std::size_t>(64, field.width - word * 64);
    }

    bool has(std::size_t frame, const Field& field) const {
        return present_[frame * fields_.size() + field.index] != 0;
    }

    q3a::lowering::PackedValue value(std::size_t frame, const Field& field) const {
        const auto start = frame * frame_words_ + field.offset / 64;
        const auto shift = field.offset % 64;
        return q3a::lowering::PackedValue::from_limbs(field.width, [&](std::size_t word) {
            const auto bits = limb_bits(field, word);
            auto data = words_[start + word] >> shift;
            if (bits > 64 - shift) data |= words_[start + word + 1] << (64 - shift);
            return bits == 64 ? data : data & ((std::uint64_t{1} << bits) - 1);
        });
    }

    std::unordered_map<std::string, Field> fields_;
    std::vector<std::uint64_t> words_;
    std::vector<bool> present_;
    std::size_t frame_words_ = 0;
};

using EventInputSeed = q3a::sat::TransitionCnfEncoder::InputSeed;

struct EventInitialSeed {
    q3a::lowering::PackedValue value;
    std::vector<bool> mask;
};

using EventInitialSeeds = std::unordered_map<std::string, EventInitialSeed>;

bool event_state_role(std::string_view role) {
    return role == "state" || role == "history_data" || role == "history_valid";
}

q3a::lowering::PackedValue decode_event_bits(q3a::sat::TransitionCnfEncoder::LiteralView bits,
                                              const std::vector<std::int8_t>& assignment) {
    q3a::lowering::PackedValue value(bits.size(), 0);
    for (std::size_t bit = 0; bit < bits.size(); ++bit) {
        const auto literal = static_cast<std::int64_t>(bits[bit]);
        const auto assigned = assignment.at(static_cast<std::size_t>(literal < 0 ? -literal : literal));
        if (assigned < 0) throw std::invalid_argument("event seed has an unassigned bit");
        if ((literal > 0) == (assigned == 1)) value.set_bit(bit);
    }
    return value;
}

std::vector<const q3a::lowering::TIREquation*> order_event_equations(
    const q3a::lowering::TIRModule& model, const q3a::MemoryBudget& memory) {
    std::unordered_map<std::string_view, std::size_t> drivers;
    const auto& equations = model.combinational_equations;
    for (std::size_t i = 0; i < equations.size(); ++i) {
        if (!drivers.emplace(equations[i].target, i).second)
            throw std::invalid_argument("duplicate driver: " + equations[i].target);
    }
    std::vector<std::uint8_t> marks(equations.size(), 0);
    std::vector<const q3a::lowering::TIREquation*> ordered;
    ordered.reserve(equations.size());
    const auto visit = [&](const auto& self, std::size_t i, std::size_t depth) -> void {
        if (depth > 512) throw std::invalid_argument("forward event dependency depth exceeds limit");
        if (marks[i] == 2) return;
        if (marks[i] == 1) throw std::invalid_argument("combinational cycle: " + equations[i].target);
        marks[i] = 1;
        const auto dependencies = [&](const auto& inspect, const q3a::lowering::TypedExpression& operand) -> void {
            if (operand.kind == "signal" || operand.kind == "history_ref") {
                const auto driver = drivers.find(operand.value);
                if (driver != drivers.end()) self(self, driver->second, depth + 1);
            }
            for (const auto& arg : operand.operands) inspect(inspect, arg);
        };
        dependencies(dependencies, equations[i].expression);
        marks[i] = 2;
        ordered.push_back(&equations[i]);
    };
    for (std::size_t i = 0; i < equations.size(); ++i) {
        memory.check();
        visit(visit, i, 0);
    }
    return ordered;
}

std::optional<PackedEventFrames> extend_event_witness(const q3a::lowering::TIRModule& model,
    const EventInputSeed& inputs, const EventInitialSeeds& initial_seeds, std::size_t count,
    const q3a::MemoryBudget& memory) {
    namespace sat = q3a::sat;
    namespace lowering = q3a::lowering;
    using q3a::lowering::TIREquation;
    using q3a::lowering::TypedExpression;
    using q3a::replay::Frame;
    if (model.cnf_encoding != "compact-v7" || initial_seeds.empty()) return std::nullopt;
    const auto ordered = order_event_equations(model, memory);
    Frame states, startup_inputs;
    {
        // Keep only the combinational closure of frame-zero constraints. A
        // generated reset equality may be evaluated after the solve when its
        // state is neither seeded nor read by another initial constraint.
        sat::Solver solver([&](std::uint64_t bytes) { memory.check(bytes); }, true, true, 16);
        const auto shapes = std::make_shared<sat::TirBitBlaster::MuxShapes>();
        sat::TirBitBlaster blaster(solver, true, true, true, shapes);
        for (const auto& [name, values] : inputs)
            blaster.bind_packed_input(name, values.front());
        std::unordered_map<std::string_view, const TIREquation*> drivers;
        for (const auto* equation : ordered) drivers.emplace(equation->target, equation);
        std::unordered_map<std::string_view, const lowering::TIRSignal*> declarations;
        for (const auto& signal : model.signals) declarations.emplace(signal.name, &signal);
        for (const auto& [name, seed] : initial_seeds) {
            const auto it = declarations.find(name);
            if (it == declarations.end() || !event_state_role(it->second->role) ||
                it->second->width != seed.value.width() ||
                (!seed.mask.empty() && seed.mask.size() != seed.value.width())) return std::nullopt;
            // Bind known bits before lowering the reset image so Boolean
            // simplification can remove gates that unit clauses would retain.
            blaster.bind_packed_input(name, seed.value, seed.mask);
        }
        struct ResetAlias { std::string_view predicate; std::string_view value; };
        std::map<std::string_view, ResetAlias> aliases;
        std::set<std::string_view> explicit_states, duplicates, skipped;
        for (const auto& value : model.initial_values) explicit_states.insert(value.signal);
        for (const auto& guard : model.history_guards)
            for (const auto& name : guard.state_chain) explicit_states.insert(name);
        for (const auto& initial : model.initial_values) {
            if (initial.value != 1 || initial.signal.rfind("__q3a_startup_reset_", 0) != 0) continue;
            const auto it = drivers.find(initial.signal);
            if (it == drivers.end()) continue;
            const auto& predicate = it->second->expression;
            if (predicate.kind != "binary" || predicate.value != "==" || predicate.operands.size() != 2) continue;
            const auto& lhs = predicate.operands[0];
            const auto& rhs = predicate.operands[1];
            if (lhs.kind != "signal" || rhs.kind != "signal" || lhs.width != rhs.width ||
                rhs.value.rfind("__q3a_startup_reset_", 0) != 0 ||
                explicit_states.count(lhs.value) || initial_seeds.count(lhs.value) ||
                declarations.at(lhs.value)->role != "state") continue;
            if (!aliases.emplace(lhs.value, ResetAlias{initial.signal, rhs.value}).second)
                duplicates.insert(lhs.value);
        }
        for (const auto name : duplicates) aliases.erase(name);
        for (const auto& [name, binding] : aliases) skipped.insert(binding.predicate);
        std::set<std::string_view> needed;
        const auto demand = [&](const auto& self, std::string_view name, std::size_t depth) -> void {
            if (depth > 512) throw std::invalid_argument("startup dependency depth exceeds limit");
            const auto alias = aliases.find(name);
            if (alias != aliases.end()) self(self, alias->second.predicate, depth + 1);
            const auto found = drivers.find(name);
            if (found == drivers.end() || !needed.insert(name).second) return;
            const auto walk = [&](const auto& visit, const TypedExpression& value) -> void {
                if (value.kind == "signal" || value.kind == "history_ref") self(self, value.value, depth + 1);
                for (const auto& child : value.operands) visit(visit, child);
            };
            walk(walk, found->second->expression);
        };
        for (const auto& value : model.initial_values)
            if (!skipped.count(value.signal)) demand(demand, value.signal, 0);
        for (const auto* equation : ordered) {
            if (!needed.count(equation->target)) continue;
            memory.check();
            blaster.bind_combinational_signal(equation->target, blaster.encode_bits(equation->expression));
        }
        for (const auto& initial : model.initial_values) {
            if (skipped.count(initial.signal) && !needed.count(initial.signal)) continue;
            const auto* signal = declarations.at(initial.signal);
            const auto& values = blaster.encode_signal(signal->name, signal->width, signal->is_signed, signal->location);
            for (std::size_t bit = 0; bit < values.size(); ++bit)
                solver.add_clause({initial.value.bit(bit) ? values[bit] : -values[bit]});
        }
        for (const auto& guard : model.history_guards) {
            for (const auto& name : guard.state_chain)
                solver.add_clause({-blaster.encode_signal(name, 1, false).front()});
        }
        blaster.release_gate_caches();
        decltype(shapes->gates){}.swap(shapes->gates);
        std::unordered_set<std::string_view> retained;
        for (const auto& signal : model.signals) {
            if (signal.role == "input" || event_state_role(signal.role)) retained.insert(signal.name);
        }
        blaster.retain_signal_values(retained);
        decltype(declarations){}.swap(declarations);
        decltype(retained){}.swap(retained);
        decltype(explicit_states){}.swap(explicit_states);
        decltype(duplicates){}.swap(duplicates);
        decltype(skipped){}.swap(skipped);
        sat::Limits startup_limits;
        startup_limits.watch_scratch_minimum_bytes = 1;
        const auto assignment = solver.solve(startup_limits);
        if (assignment.status != sat::Status::Satisfiable) return std::nullopt;
        for (const auto& signal : model.signals) {
            if (signal.role != "input" && !event_state_role(signal.role)) continue;
            const auto variables = blaster.signal_variables().find(signal.name);
            lowering::PackedValue value(signal.width, 0);
            if (variables != blaster.signal_variables().end()) {
                const auto& values = variables->second;
                for (std::size_t bit = 0; bit < values.size(); ++bit) {
                    const auto literal = static_cast<std::int64_t>(values[bit]);
                    if ((literal > 0) == (assignment.assignment.at(literal > 0 ? literal : -literal) == 1))
                        value.set_bit(bit);
                }
            }
            (signal.role == "input" ? startup_inputs : states).emplace(signal.name, std::move(value));
        }
        solver.release_clause_storage();
        Frame startup = startup_inputs;
        startup.insert(states.begin(), states.end());
        std::set<std::string_view> resolved_aliases, active;
        const auto resolve = [&](const auto& self, std::string_view name, std::size_t depth) -> void {
            if (depth > 512) throw std::invalid_argument("startup value dependency depth exceeds limit");
            const auto alias = aliases.find(name);
            if (alias != aliases.end() && !needed.count(alias->second.predicate)) {
                if (!resolved_aliases.insert(name).second) {
                    if (active.count(name)) throw std::invalid_argument("cyclic reset alias");
                    return;
                }
                active.insert(name);
                self(self, alias->second.value, depth + 1);
                states.at(std::string(name)) = startup.at(std::string(alias->second.value));
                startup.insert_or_assign(std::string(name), states.at(std::string(name)));
                active.erase(name);
                return;
            }
            if (startup.find(std::string(name)) != startup.end()) return;
            if (!active.insert(name).second) throw std::invalid_argument("cyclic startup equation");
            const auto& expression = drivers.at(name)->expression;
            const auto walk = [&](const auto& visit, const TypedExpression& node) -> void {
                if (node.kind == "signal" || node.kind == "history_ref") self(self, node.value, depth + 1);
                for (const auto& child : node.operands) visit(visit, child);
            };
            walk(walk, expression);
            startup.emplace(name, q3a::replay::evaluate_packed(expression, startup));
            active.erase(name);
        };
        for (const auto& [name, alias] : aliases) resolve(resolve, name, 0);
    }
    PackedEventFrames result(model, count, memory);
    for (std::size_t index = 0; index < count; ++index) {
        memory.check();
        Frame frame;
        frame.swap(states);
        for (const auto& signal : model.signals) {
            if (signal.role != "input") continue;
            if (index == 0) {
                frame.emplace(signal.name, startup_inputs.at(signal.name));
            } else {
                const auto seed = inputs.find(signal.name);
                if (seed != inputs.end()) frame.emplace(signal.name, seed->second.at(index));
                else frame.emplace(signal.name, lowering::PackedValue(signal.width, 0));
            }
        }
        for (const auto* equation : ordered)
            frame.emplace(equation->target, q3a::replay::evaluate_packed(equation->expression, frame));
        if (frame.size() != model.signals.size()) return std::nullopt;
        if (index + 1 < count) {
            for (const auto& equation : model.next_state_equations)
                states.emplace(equation.target, q3a::replay::evaluate_packed(equation.expression, frame));
        }
        for (const auto& [name, value] : frame) result.put(index, name, value);
    }
    return result;
}

int development_events(int argc, const char* const* argv, DevelopmentEventMode mode,
                       std::ostream& output, std::string* outcome, const q3a::ProjectInput* preloaded,
                       const q3a::lowering::EventMaskModel* prepared, bool release_profile_only) {
    const bool bounded = mode == DevelopmentEventMode::Check;
    const bool proving = mode == DevelopmentEventMode::Prove;
    const bool debug = mode == DevelopmentEventMode::Debug;
    const bool export_vcd = mode == DevelopmentEventMode::ExportVcd;
    const bool reopen = debug || export_vcd || mode == DevelopmentEventMode::Replay ||
        mode == DevelopmentEventMode::VerifyProof;
    std::optional<q3a::MemoryBudget> resource_budget;
    const char* stage = "setup";
    auto stage_started = std::chrono::steady_clock::now();
    auto command_started = stage_started;
    std::chrono::milliseconds command_timeout{0};
    std::map<std::string_view, std::int64_t> phase_us, window_phase_us;
    if (bounded) phase_us.emplace(stage, 0);
    struct QueryTotals {
        std::uint64_t queries = 0, decisions = 0, propagations = 0, conflicts = 0;
    };
    std::map<std::string_view, QueryTotals> window_sat;
    q3a::sat::InterruptedSearch interrupted_search;
    const auto observe_query = [&](q3a::sat::EventQuery query, const q3a::sat::Result& result) {
        if (!bounded) return;
        using q3a::sat::EventQuery;
        std::string_view name;
        switch (query) {
        case EventQuery::Feasibility: name = "feasibility"; break;
        case EventQuery::Property: name = "property"; break;
        case EventQuery::Boundary: name = "boundary"; break;
        case EventQuery::Prefix: name = "incremental_prefix"; break;
        case EventQuery::Encode: return;
        }
        auto& totals = window_sat[name];
        ++totals.queries;
        totals.decisions += result.decisions;
        totals.propagations += result.propagations;
        totals.conflicts += result.conflicts;
    };
    const char* stage_detail = nullptr;
    const auto enter_stage = [&](const char* next, const char* detail = nullptr) {
        if (bounded) {
            const auto now = std::chrono::steady_clock::now();
            const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(now - stage_started).count();
            phase_us.at(stage) += elapsed;
            if (stage_detail) window_phase_us.at(stage_detail) += elapsed;
            phase_us.try_emplace(next, 0);
            if (detail) window_phase_us.try_emplace(detail, 0);
            stage_started = now;
        }
        interrupted_search = {};
        stage = next;
        stage_detail = detail;
    };
    const auto emit_phases = [&](std::ostream& out) {
        if (!bounded) return;
        const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - stage_started).count();
        const auto emit = [&](const char* field, const auto& times, const char* active) {
            if (times.empty()) return;
            const char* separator = "";
            out << ',' << std::quoted(field) << ":{";
            for (const auto& [name, time] : times) {
                out << separator << std::quoted(name) << ':' << (time + (active && name == active ? elapsed : 0));
                separator = ",";
            }
            out << '}';
        };
        emit("phase_us", phase_us, stage);
        emit("window_phase_us", window_phase_us, stage_detail);
        if (interrupted_search.recorded) {
            out << ",\"interrupted_sat\":{\"stage\":" << std::quoted(stage)
                << ",\"decisions\":" << interrupted_search.decisions
                << ",\"propagations\":" << interrupted_search.propagations
                << ",\"conflicts\":" << interrupted_search.conflicts << '}';
        }
        if (window_sat.empty()) return;
        out << ",\"window_sat\":{";
        const char* separator = "";
        for (const auto& [name, totals] : window_sat) {
            out << separator << std::quoted(name) << ":{\"queries\":" << totals.queries
                << ",\"decisions\":" << totals.decisions << ",\"propagations\":" << totals.propagations
                << ",\"conflicts\":" << totals.conflicts << '}';
            separator = ",";
        }
        out << '}';
    };
    struct PdrMetrics {
        std::size_t depth, queries, cnf_builds, depth_limit, query_limit;
        bool compact_retry = false;
    };
    std::optional<PdrMetrics> pdr_metrics;
    const char* seed_status = nullptr;
    const auto emit_seed = [&](std::ostream& out) {
        if (seed_status) out << ",\"invariant_seed\":{\"status\":" << std::quoted(seed_status) << '}';
    };
    std::optional<q3a::sat::EventSweepStats> event_sweep;
    const auto emit_event_sweep = [&](std::ostream& out) {
        if (!event_sweep) return;
        out << ",\"search\":\"incremental\",\"incremental_bmc\":{\"encoded_transitions\":"
            << event_sweep->encoded_transitions << ",\"prefix_queries\":" << event_sweep->prefix_queries
            << ",\"closed_goals\":" << event_sweep->closed_goals
            << ",\"invariant_closed_goals\":" << event_sweep->invariant_closed_goals
            << ",\"reused_base_clauses\":" << event_sweep->reused_base_clauses
            << ",\"sat_variables\":" << event_sweep->sat_variables
            << ",\"sat_clauses\":" << event_sweep->sat_clauses << '}';
    };
    bool portfolio = false;
    std::vector<std::string_view> portfolio_attempts;
    const auto emit_portfolio = [&](std::ostream& out, std::string_view status) {
        if (!portfolio) return;
        out << ",\"engine\":\"portfolio\",\"attempts\":[";
        const char* separator = "";
        for (const auto engine : portfolio_attempts) {
            out << separator << std::quoted(engine);
            separator = ",";
        }
        out << ']';
        if (!portfolio_attempts.empty() && (status == "PROVEN" || status == "UNREACHABLE" ||
            status == "FAIL" || status == "COVERED" || status == "INCONSISTENT")) {
            out << ",\"resolved_engine\":" << std::quoted(portfolio_attempts.back());
        }
    };
    const auto emit_stop_detail = [&](const char* reason, const char* obligation,
                                      const std::string* detail = nullptr) {
        if (!reason) return;
        output << ",\"stop_detail\":{\"stage\":" << std::quoted(stage)
                  << ",\"reason\":" << std::quoted(reason);
        if (pdr_metrics && std::string_view(reason) == "max_depth") {
            output << ",\"reached\":" << pdr_metrics->depth << ",\"limit\":" << pdr_metrics->depth_limit;
        }
        if (pdr_metrics && std::string_view(reason) == "search_queries") {
            output << ",\"reached\":" << pdr_metrics->queries << ",\"limit\":" << pdr_metrics->query_limit;
        }
        if (std::string_view(reason) == "wall_time" && command_timeout.count() != 0) {
            const auto reached = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - command_started);
            output << ",\"reached\":" << reached.count() << ",\"limit\":" << command_timeout.count()
                      << ",\"unit\":\"ms\"";
        }
        if (obligation) output << ",\"obligation\":" << std::quoted(obligation);
        if (detail && !detail->empty()) {
            output << ",\"detail\":" << q3a::bundle::json_string(*detail);
        }
        output << '}';
    };
    const auto emit_resource_budget = [&](std::ostream& out) {
        if (!resource_budget) return;
        const auto& memory = *resource_budget;
        std::uint64_t peak_resident_bytes = 0;
        const bool peak_resident_measured = q3a::process_peak_resident_memory_bytes(peak_resident_bytes);
        out << ",\"resource_limits\":{\"search_private_limit_bytes\":"
            << memory.private_limit_bytes()
            << ",\"search_configured_private_limit_bytes\":"
            << memory.configured_private_limit_bytes()
            << ",\"search_host_private_limit_bytes\":" << memory.host_private_limit_bytes()
            << ",\"search_private_baseline_bytes\":" << memory.private_baseline_bytes()
            << ",\"search_available_at_start_bytes\":" << memory.available_at_start_bytes()
            << ",\"search_available_memory_source\":" << std::quoted(memory.available_memory_source())
            << ",\"search_physical_reserve_bytes\":" << memory.physical_reserve_bytes()
            << ",\"process_peak_resident_memory_bytes\":" << peak_resident_bytes
            << ",\"process_peak_resident_memory_measured\":"
            << (peak_resident_measured ? "true" : "false")
            << ",\"search_private_limit_policy\":\"min(configured, baseline + available_at_start / 2)\""
            << ",\"search_physical_reserve_policy\":\"min(512 MiB, available_at_start / 4)\"}";
    };
    std::size_t cone_signal_bits = 0;
    std::size_t full_signal_bits = 0;
    std::size_t pre_startup_source_bits = 0;
    std::size_t pre_startup_cone_bits = 0;
    std::size_t projected_constant_bits = 0;
    std::uint32_t reduced_sat_variables = 0;
    std::size_t reduced_sat_clauses = 0;
    std::size_t reduced_encoded_frames = 0;
    q3a::sat::Solver::LiteralStorage reduced_literals;
    std::uint64_t watch_scratch_bytes = 0;
    q3a::sat::TransitionCnfEncoder::InputPatterns input_patterns;
    std::size_t seed_input_count = 0;
    bool seed_fallback = false;
    const char* reduced_window_outcome = nullptr;
    const auto emit_cone_metrics = [&](std::ostream& out) {

        if (reduced_window_outcome)
            out << ",\"reduced_window_outcome\":" << std::quoted(reduced_window_outcome);
        if (watch_scratch_bytes)
            out << ",\"watch_scratch_bytes\":" << watch_scratch_bytes;
        if (!input_patterns.empty())
            out << ",\"pattern_inputs\":" << input_patterns.size();
        if (seed_input_count != 0)
            out << ",\"seed_inputs\":" << seed_input_count
                << ",\"seed_fallback\":" << (seed_fallback ? "true" : "false");
        if (full_signal_bits != 0)
            out << ",\"cone_signal_bits\":" << cone_signal_bits
                << ",\"full_signal_bits\":" << full_signal_bits;
        if (pre_startup_source_bits != 0)
            out << ",\"pre_startup_source_bits\":" << pre_startup_source_bits
                << ",\"pre_startup_cone_bits\":" << pre_startup_cone_bits;
        if (projected_constant_bits != 0)
            out << ",\"projected_constant_bits\":" << projected_constant_bits;
        if (reduced_sat_variables != 0)
            out << ",\"reduced_sat_variables\":" << reduced_sat_variables
                << ",\"reduced_sat_clauses\":" << reduced_sat_clauses
                << ",\"reduced_encoded_frames\":" << reduced_encoded_frames
                << ",\"reduced_stored_literals\":" << reduced_literals.literals
                << ",\"reduced_compressed_literals\":" << reduced_literals.compressed
                << ",\"reduced_literal_capacity_bytes\":" << reduced_literals.allocated_bytes
                << ",\"reduced_literal_scratch_bytes\":" << reduced_literals.scratch_bytes;
    };
    const auto plain = [&](const char* status, int code, const char* reason = nullptr,
                           const char* diagnostic = nullptr, const char* message = nullptr,
                           const q3a::frontend::SourceLocation* location = nullptr,
                           const q3a::frontend::ParseError* parse_error = nullptr) {
        if (outcome) *outcome = status;
        if (export_vcd) {
            std::cerr << "Q3A_EVENT_VCD " << status << '\n';
            return code;
        }
        output << "{\"schema_version\":1,\"status\":" << std::quoted(status)
                  << ",\"exit_code\":" << code;
        emit_cone_metrics(output);
        emit_resource_budget(output);
        emit_phases(output);
        emit_stop_detail(reason, nullptr);
        emit_event_sweep(output);
        emit_portfolio(output, status);
        emit_seed(output);
        if (parse_error) write_parse_diagnostics(output, parse_error->diagnostics());
        else if (diagnostic) write_input_diagnostic(output, diagnostic, message, location);
        output << "}\n";
        return code;
    };
    const auto reject = [&](const char* code, const char* message,
                            const q3a::frontend::SourceLocation* location = nullptr) {
        std::cerr << "Q3A_EVENT_ERROR " << message << '\n';
        return plain("REJECTED", 2, "rejected_input", code, message, location);
    };
    try {
        const auto directory_option = reopen ? "--evidence-dir" : "--output-dir";
        std::uint64_t steps = 0;
        std::string property;
        std::string evidence_path;
        bool have_property = false;
        bool have_evidence_path = false;
        bool have_frames = false;
        bool reduce_model = false;
        ProofCommand control(true);
        command_started = control.started;
        control.console_control = install_console_control();
        std::set<std::string_view> seen;
        std::size_t maximum_depth = 32;
        std::size_t maximum_queries = q3a::pdr::kDefaultSearchQueries;
        std::size_t feasibility_bound = 0;
        std::size_t induction_depth = 1;
        bool induction = false;
        std::filesystem::path test_session;
        std::string invariant_signal;
        std::filesystem::path invariant_seed;
        // All event-command switches are parsed as name/value pairs after the
        // project path. Do not make --property, evidence paths, frames, or
        // resource limits depend on one fixed ordering.
        for (int i = 3; i < argc; i += 2) {
            const std::string_view option(argv[i]);
            if (i + 1 == argc || !seen.insert(option).second) {
                throw std::invalid_argument("event command option has no value or is repeated");
            }
            if (option == "--property") {
                property = argv[i + 1];
                if (property.empty()) throw std::invalid_argument("expected a nonempty property name");
                have_property = true;
                continue;
            }
            if (proving && option == "--engine") {
                const std::string_view engine(argv[i + 1]);
                if (engine != "pdr" && engine != "induction" && engine != "portfolio") {
                    throw std::invalid_argument("event proof engine must be pdr, induction, or portfolio");
                }
                induction = engine == "induction";
                portfolio = engine == "portfolio";
                continue;
            }
            if (option == directory_option) {
                evidence_path = argv[i + 1];
                if (evidence_path.empty()) throw std::invalid_argument("expected a nonempty event evidence path");
                have_evidence_path = true;
                continue;
            }
            if (bounded && option == "--cover-input-pattern") {
                std::string_view remainder(argv[i + 1]);
                for (;;) {
                    const auto comma = remainder.find(',');
                    const auto item = remainder.substr(0, comma);
                    const auto equal = item.find('=');
                    if (equal == std::string_view::npos || equal == 0 || equal + 1 == item.size() ||
                        item.size() - equal - 1 > 10001 ||
                        item.substr(equal + 1).find_first_not_of("01?") != std::string_view::npos ||
                        !input_patterns.emplace(item.substr(0, equal), item.substr(equal + 1)).second) {
                        throw std::invalid_argument("expected unique NAME=LEVELS input patterns with levels 0, 1, or ?");
                    }
                    if (comma == std::string_view::npos) break;
                    remainder.remove_prefix(comma + 1);
                }
                continue;
            }
            if (bounded && option == "--search" && std::string_view(argv[i + 1]) == "incremental") {
                event_sweep.emplace();
                continue;
            }
            if (bounded && option == "--model" && std::string_view(argv[i + 1]) == "cone") {
                reduce_model = true;
                continue;
            }
            if (bounded && option == "--exit-codes" && std::string_view(argv[i + 1]) == "distinct") {
                control.distinct_exit_codes = true;
                continue;
            }
            if (bounded && option == "--frames") {
                if (!parse_limit(argv[i + 1], steps) || steps > 10000) {
                    throw std::invalid_argument("event window transition count must be in 0..10000");
                }
                have_frames = true;
                continue;
            }
            if (option == "--cancel-file") {
                control.cancel_file = std::filesystem::absolute(std::filesystem::u8path(argv[i + 1]));
                continue;
            }
            if (debug && option == "--test-session") {
                test_session = std::filesystem::absolute(std::filesystem::u8path(argv[i + 1]));
                continue;
            }
            if (proving && option == "--state-refinement") {
                if (std::string_view(argv[i + 1]) != "on")
                    throw std::invalid_argument("expected --state-refinement on");
                control.state_refinement = true;
                continue;
            }
            if ((proving || mode == DevelopmentEventMode::VerifyProof) && option == "--invariant-signal") {
                invariant_signal = argv[i + 1];
                if (invariant_signal.empty()) throw std::invalid_argument("expected a one-bit invariant signal name");
                continue;
            }
            if ((proving || bounded) && option == "--seed-invariant") {
                invariant_seed = std::filesystem::u8path(argv[i + 1]);
                if (invariant_seed.empty()) throw std::invalid_argument("--seed-invariant needs a previous PDR proof directory");
                seed_status = "NOT_TRIED";
                continue;
            }
            std::uint64_t value = 0;
            if (!parse_limit(argv[i + 1], value) || value == 0) {
                throw std::invalid_argument("event command limits must be positive integers");
            }
            if (option == "--timeout-ms" && value <= 86400000) control.timeout = std::chrono::milliseconds(value);
            else if (option == "--memory-mib" && value <= 65536) control.job_memory_mib = value;
            else if (proving && option == "--k" && value <= q3a::pdr::kMaximumDepth) {
                induction_depth = static_cast<std::size_t>(value);
            }
            else if (proving && option == "--max-depth" && value <= q3a::pdr::kMaximumDepth) {
                maximum_depth = static_cast<std::size_t>(value);
            } else if (proving && option == "--max-queries" && value <= std::numeric_limits<std::size_t>::max()) {
                maximum_queries = static_cast<std::size_t>(value);
            } else if (proving && option == "--feasibility-frames" && value <= q3a::pdr::kMaximumDepth) {
                feasibility_bound = static_cast<std::size_t>(value);
            } else throw std::invalid_argument("invalid event command limit");
        }
        if (!have_property || !have_evidence_path || (bounded && !have_frames)) {
            throw std::invalid_argument("expected PROJECT, --property NAME, and the command evidence path; checking also takes --frames N");
        }
        if (seen.count("--k") && !induction && !portfolio) {
            throw std::invalid_argument("--k requires --engine induction or portfolio");
        }
        if (induction && (seen.count("--max-depth") || seen.count("--max-queries") ||
                          seen.count("--feasibility-frames") || !invariant_signal.empty())) {
            throw std::invalid_argument("event induction does not use PDR search limits or --invariant-signal");
        }
        if (portfolio && !invariant_signal.empty()) {
            throw std::invalid_argument("--invariant-signal requires the PDR engine");
        }
        if (!invariant_seed.empty() && bounded && !event_sweep) {
            throw std::invalid_argument("--seed-invariant requires --search incremental for event BMC");
        }
        if (!invariant_seed.empty() && (induction || !invariant_signal.empty())) {
            throw std::invalid_argument("--seed-invariant requires PDR search and cannot be combined with --invariant-signal");
        }
        struct ProbeDeadlineReached {};
        std::optional<ProofCommand::Clock::time_point> probe_deadline;
        if (portfolio && control.timeout.count() == 0) control.timeout = std::chrono::seconds(60);
        command_timeout = control.timeout;
        if (portfolio || event_sweep) {
            resource_budget.emplace([&] {
                control.check_control();
                if (probe_deadline && ProofCommand::Clock::now() >= *probe_deadline) throw ProbeDeadlineReached{};
            }, control.job_memory_mib);
        } else {
            resource_budget.emplace(control.budget());
        }
        const auto& memory = *resource_budget;
        memory.check();
        enter_stage("source_model");
        std::optional<q3a::ProjectInput> loaded_project;
        if (!preloaded) loaded_project.emplace(load_proof_project(std::filesystem::u8path(argv[2]), control));
        const auto& project = preloaded ? *preloaded : *loaded_project;
        if (release_profile_only && project.profile_id != q3a::frontend::kReleasedEventMaskProfile) {
            throw std::invalid_argument("event command requires option profile Q3A-EVENT-MASK-R18");
        }
        const bool consume_model = reduce_model && project.slice_startup_image;
        const std::function<void()> source_checkpoint = [&memory] { memory.check(); };
        auto model = prepared ? *prepared : lower_event_project(project, !consume_model, source_checkpoint);
        if (prepared) memory.check();
        const bool symbolic_memory = !model.transition.symbolic_memories.empty();
        if (symbolic_memory && (reduce_model || (proving && !induction) || !invariant_seed.empty())) {
            throw std::invalid_argument(
                "symbolic memory uses the full bounded model or --engine induction without a PDR seed");
        }
        const auto sequence_monitor_state_bits = std::count_if(
            model.transition.signals.begin(), model.transition.signals.end(), [](const auto& signal) {
                return signal.role == "history_valid" && signal.name.rfind("__q3a_pdr_monitor_", 0) == 0;
            });
        // A top-level RTL name in the startup namespace requires the original
        // numbering and collision checks before any source signals are erased.
        const bool early_startup = consume_model && std::none_of(model.transition.signals.begin(),
            model.transition.signals.end(),
            [](const auto& signal) { return signal.name.rfind("__q3a_startup_reset_", 0) == 0; });
        if (consume_model && !early_startup) apply_initial_state_constraints(model.transition, project, &model);
        if (!model.loop_expansion_violations.empty()) {
            std::vector<std::string_view> roots;
            for (const auto& [domain, edge] : model.edge_signals) roots.emplace_back(edge);
            for (const auto& check : model.transition.properties) {
                if (check.name != property && check.kind != "assume") continue;
                const auto pending = model.pending_at_boundary.find(check.name);
                if (pending != model.pending_at_boundary.end()) roots.emplace_back(pending->second);
            }
            for (const auto& value : model.transition.initial_values) roots.emplace_back(value.signal);
            if (early_startup) {
                for (const auto& [name, reset] : project.startup_resets) roots.emplace_back(name);
                for (const auto& [name, value] : project.initial_state_values) roots.emplace_back(name);
            }
            const auto cone = q3a::pdr::project_bounded_model(model.transition, property, roots);
            for (const auto& violation : model.loop_expansion_violations) {
                if (std::any_of(cone.model.signals.begin(), cone.model.signals.end(),
                        [&](const auto& signal) { return violation.targets.count(signal.name) != 0; })) {
                    throw q3a::lowering::ProcessExpansionLimit(violation.location,
                        "expanded procedural loop expression exceeds the size limit in the property cone",
                        q3a::frontend::InputDiagnosticKind::Unsupported);
                }
            }
        }
        const auto profile = model.transition.semantic_profile;
        const auto input_identity = model.transition.input_hash;
        if (bounded && steps >= 4 && model.transition.cnf_encoding.empty()) {
            model.transition.cnf_encoding = use_compact_bmc_frame_aliasing(steps) ? "compact-v8" : "compact-v7";
        }
        for (const auto& range : model.undriven_packed) {
            std::cerr << "Q3A_EVENT_WARNING " << range.location.file << ':'
                      << range.location.line << ':' << range.location.column << ": "
                      << range.signal << " packed offsets " << range.offset << ".."
                      << range.offset + range.width - 1 << " are unconstrained (" << range.input << ")\n";
        }
        const auto requested_evidence = std::filesystem::u8path(evidence_path);
        const auto evidence = q3a::bundle::detail::absolute_windows_file_path(requested_evidence);
        const bool bounded_assertion = bounded && std::any_of(model.transition.properties.begin(),
            model.transition.properties.end(), [&](const auto& check) {
                return check.name == property && check.kind == "assert";
            });
        const auto report = [&](const char* status, int code, const q3a::trace::EventWitnessLocation* witness,
                                const q3a::pdr::CheckedCertificate* certificate = nullptr,
                                const std::string* configuration_hash = nullptr,
                                const char* reason = nullptr, const char* obligation = nullptr,
                                const std::string* detail = nullptr,
                                const q3a::sat::EventWindowResult* boundary = nullptr) {
            const bool abstract_witness = witness && !model.abstract_memories.empty();
            if (abstract_witness && std::string_view(status) == "FAIL") {
                status = "ABSTRACT_COUNTEREXAMPLE";
                code = static_cast<int>(ProofExit::Inconclusive);
            } else if (abstract_witness && std::string_view(status) == "COVERED") {
                status = "ABSTRACT_COVER";
                code = static_cast<int>(ProofExit::Inconclusive);
            }
            if (outcome) *outcome = status;
            using q3a::bundle::json_string;
            const bool bounded_pass = bounded_assertion && (std::string_view(status) == "BOUNDED_COMPLETE" ||
                                                            std::string_view(status) == "BOUNDED_INCOMPLETE");
            if (bounded_pass && control.distinct_exit_codes) code = static_cast<int>(ProofExit::BoundedPass);
            output << "{\"schema_version\":1,\"status\":" << std::quoted(status)
                      << ",\"exit_code\":" << code << ",\"profile\":" << json_string(profile)
                      << ",\"property\":" << json_string(property)
                      << ",\"model_input_sha256\":" << json_string(input_identity)
                      << ",\"source_set_sha256\":" << json_string(project.input_hash)
                      << ",\"manifest_sha256\":" << json_string(project.manifest_sha256)
                      << ",\"schedule\":" << json_string(model.clock_history.empty()
                          ? "FREE_EVENT_MASK" : "LEVEL_DERIVED_EVENT_MASK");
            write_event_project_options(output, project);
            if (abstract_witness)
                output << ",\"witness_scope\":\"ABSTRACT_MEMORY_MODEL\",\"may_be_spurious\":true";
            if (!model.transition.cnf_encoding.empty()) {
                output << ",\"cnf_encoding\":" << json_string(model.transition.cnf_encoding);
            }
            if (project.allow_undriven_packed) {
                output << ",\"undriven_packed\":[";
                const char* separator = "";
                for (const auto& range : model.undriven_packed) {
                    output << separator << "{\"signal\":" << json_string(range.signal)
                              << ",\"offset\":" << range.offset << ",\"width\":" << range.width
                              << ",\"input\":" << json_string(range.input)
                              << ",\"source\":" << json_string(range.location.file)
                              << ",\"line\":" << range.location.line << '}';
                    separator = ",";
                }
                output << ']';
            }
            emit_cone_metrics(output);
            if (!control.refinement_report.empty())
                output << ",\"state_refinement\":" << control.refinement_report;
            if (witness || bounded) {
                output << ",\"global_frames\":" << (witness ? witness->frame_count : steps + 1)
                          << ",\"sequence_monitor_state_bits\":" << sequence_monitor_state_bits;
            }
            emit_event_sweep(output);
            if (induction) output << ",\"engine\":\"induction\",\"k\":" << induction_depth;
            emit_portfolio(output, status);
            emit_seed(output);
            if (bounded_pass) {
                output << ",\"bounded_status\":\"BOUNDED_PASS\"";
            }
            if (pdr_metrics) {
                output << ",\"pdr_search\":{\"depth\":" << pdr_metrics->depth
                          << ",\"search_queries\":" << pdr_metrics->queries
                          << ",\"cnf_builds\":" << pdr_metrics->cnf_builds
                          << ",\"max_depth\":" << pdr_metrics->depth_limit
                          << ",\"max_queries\":" << pdr_metrics->query_limit;
                if (pdr_metrics->compact_retry) output << ",\"compact_retry\":true";
                output << '}';
            }
            if (certificate) {
                output << ",\"certificate_model_sha256\":" << json_string(certificate->model_sha256);
                if (configuration_hash) {
                    output << ",\"run_configuration_sha256\":" << json_string(*configuration_hash);
                }
                output << ",\"obligations\":[";
                const char* separator = "";
                for (const auto& obligation : certificate->obligations) {
                    output << separator << "{\"kind\":" << json_string(obligation.kind)
                              << ",\"query_sha256\":" << json_string(obligation.query_sha256)
                              << ",\"proof_sha256\":" << json_string(obligation.proof_sha256) << '}';
                    separator = ",";
                }
                output << ']';
            }
            if (witness) {
                output << ",\"witness_revalidated\":true,\"global_step\":" << witness->global_step
                          << ",\"domain\":" << json_string(witness->domain)
                          << ",\"domain_sample\":" << witness->domain_sample
                          << ",\"open_assumption\":" << (witness->open_assumption ? "true" : "false");
                if (!witness->cross_attribution.empty())
                    output << ",\"cross_attribution\":" << witness->cross_attribution;
            }
            if (boundary) {
                output << ",\"boundary\":{\"global_step\":" << steps
                       << ",\"target_pending\":" << (boundary->boundary_target_pending ? "true" : "false")
                       << ",\"pending_assumptions\":[";
                const char* separator = "";
                for (const auto& assumption : boundary->boundary_pending_assumptions) {
                    output << separator << json_string(assumption);
                    separator = ",";
                }
                output << "]}";
            }
            emit_resource_budget(output);
            emit_phases(output);
            emit_stop_detail(reason, obligation, detail);
            output << "}\n";
            return code;
        };

        memory.check();
        if (debug) {
            const auto session = q3a::bundle::open_event_debug_session(evidence, model, project, property, memory);
            const auto result = q3a::debug::run_native_debug(session, test_session);
            return result == 0 && !test_session.empty() ? plain("DEBUG_SESSION_VERIFIED", 0) : result;
        }
        if (export_vcd || mode == DevelopmentEventMode::Replay) {
            q3a::WriteLockedInput indexed(evidence / "witness.q3t"), schedule(evidence / "witness.schedule");
            std::function<void(const q3a::replay::FrameView&, std::size_t)> export_trace;
            if (export_vcd) {
                export_trace = [&](const auto& frames, std::size_t candidate) {
                    q3a::trace::CaptureSignals signals;
                    for (const auto& signal : model.transition.signals) signals.push_back(&signal);
                    const auto target = std::find_if(model.transition.properties.begin(),
                        model.transition.properties.end(), [&](const auto& item) { return item.name == property; });
                    q3a::trace::write_witness_vcd(output, model.transition, frames, signals,
                        target->kind == "assert" ? std::optional{candidate} : std::nullopt,
                        model.abstract_memories.empty() ? "event witness" :
                            "abstract memory witness (may be spurious)");
                };
            }
            const auto location = q3a::trace::verify_event_witness(indexed.stream(), schedule.stream(), model,
                property, memory, nullptr, export_trace);
            if (export_vcd) return location.open_assumption ? 1 : 0;
            return location.open_assumption ? report("WITNESS_PENDING_ASSUMPTION", 1, &location, nullptr, nullptr,
                                                      "pending_assumption")
                                            : report("REVALIDATED", 0, &location);
        }

        const auto selected = std::find_if(model.transition.properties.begin(), model.transition.properties.end(),
            [&](const auto& item) { return item.name == property; });
        if (selected == model.transition.properties.end()) {
            throw std::invalid_argument("unknown event assertion or cover '" + property +
                "'; property names are relative to the elaborated top (for example, c.chk, without the top prefix)");
        }
        if (selected->kind != "assert" && selected->kind != "cover") {
            throw std::invalid_argument("event check target '" + property + "' is not a named assertion or cover");
        }
        if (q3a::lowering::is_eventual_response(*selected)) {
            throw std::invalid_argument("Event Mask liveness assertions require dev-check-liveness or dev-verify-liveness");
        }
        if (induction && selected->kind != "assert") {
            throw std::invalid_argument("event induction requires a named assertion");
        }
        if (mode == DevelopmentEventMode::VerifyProof) {
            if (std::filesystem::exists(evidence / "witness.q3t") ||
                std::filesystem::exists(evidence / "witness.schedule")) {
                throw std::invalid_argument("proof directory contains witness artifacts");
            }
            if (std::filesystem::exists(evidence / q3a::pdr::kEventInductionCertificateFile)) {
                if (!invariant_signal.empty()) {
                    throw std::invalid_argument("event induction certificates do not use --invariant-signal");
                }
                enter_stage("induction_verify");
                const auto checked = q3a::pdr::verify_event_induction(model.transition, property,
                    requested_evidence, memory);
                if (!checked) return report("RESOURCE_LIMIT", 1, nullptr, nullptr, nullptr, "certificate_check");
                return report("PROOF_REVALIDATED", 0, nullptr, &*checked);
            }
            if (invariant_signal.empty()) {
                const auto candidate = event_source_invariant(model.transition, *selected);
                if (!candidate.empty()) {
                    q3a::WriteLockedInput invariant(evidence / "invariant.txt");
                    std::array<char, 32> header{};
                    if (invariant.stream().getline(header.data(), header.size()) &&
                        std::string_view{header.data()} == "Q3A_PDR_INVARIANT 2") {
                        invariant_signal = candidate;
                    }
                }
            }
            const auto check = [&] {
                return q3a::pdr::verify(model.transition, property, requested_evidence, memory, invariant_signal);
            };
            const auto checked = [&] {
                if (!model.transition.cnf_encoding.empty()) return check();
                const bool cover = selected->kind == "cover";
                model.transition.cnf_encoding = cover ? "compact-v1" : "";
                try {
                    return check();
                } catch (const q3a::pdr::CertificateIdentityMismatch&) {
                    // Only an identity mismatch permits trying the other
                    // implicit encoding. All regenerated queries still need proof.
                    model.transition.cnf_encoding = cover ? "" : "compact-v1";
                    return check();
                }
            }();
            if (!checked) return report("RESOURCE_LIMIT", 1, nullptr, nullptr, nullptr, "certificate_check");
            const auto configuration = q3a::bundle::verify_pdr_run_configuration(requested_evidence, project,
                model.transition, property, false, *checked, memory, true);
            if (!configuration) throw std::invalid_argument("event proof is missing its run configuration");
            return report("PROOF_REVALIDATED", 0, nullptr, &*checked, &*configuration);
        }
        if (proving && selected->kind == "cover" && model.transition.cnf_encoding.empty()) {
            // Reuse Boolean gates for cover PDR unless the manifest chooses an encoding.
            model.transition.cnf_encoding = "compact-v1";
        }
        const auto write_packed_trace = [&](std::ostream& indexed, std::ostream& schedule,
                                            const PackedEventFrames& packed, std::size_t count,
                                            std::size_t witness_frame) {
            std::array<std::pair<std::size_t, q3a::replay::Frame>, 2> cache;
            for (auto& slot : cache) slot.first = count;
            const q3a::replay::FrameView view(count, [&](std::size_t frame) -> const q3a::replay::Frame& {
                auto& [loaded, values] = cache[frame % cache.size()];
                if (loaded != frame) {
                    memory.check();
                    values.clear();
                    values = packed.unpack(frame);
                    loaded = frame;
                }
                return values;
            });
            return q3a::trace::write_event_witness(indexed, schedule, model, property, view,
                [&](std::size_t frame, const std::string& name) { return packed.get(frame, name); },
                witness_frame, memory);
        };
        const auto publish_event_files = [&](const auto& write, bool expected_open_assumption) {
            std::error_code evidence_error;
            if (std::filesystem::exists(evidence, evidence_error)) {
                if (evidence_error || !std::filesystem::is_directory(evidence, evidence_error) || evidence_error ||
                    std::filesystem::directory_iterator(evidence, evidence_error) !=
                        std::filesystem::directory_iterator{} || evidence_error) {
                    throw std::invalid_argument("event witness output directory must be empty");
                }
            } else if (evidence_error || !std::filesystem::create_directory(evidence, evidence_error) ||
                       evidence_error) {
                throw std::invalid_argument("cannot create event witness output directory");
            }
            const auto indexed_path = evidence / "witness.q3t";
            const auto schedule_path = evidence / "witness.schedule";
            try {
                std::ofstream indexed(indexed_path, std::ios::binary);
                std::ofstream schedule(schedule_path, std::ios::binary);
                if (!indexed || !schedule) throw std::runtime_error("cannot open event witness outputs");
                const auto location = write(indexed, schedule);
                indexed.close();
                schedule.close();
                if (!indexed || !schedule || location.open_assumption != expected_open_assumption) {
                    throw std::runtime_error("event witness publication or assumption replay failed");
                }
                return location;
            } catch (...) {
                std::filesystem::remove(indexed_path, evidence_error);
                std::filesystem::remove(schedule_path, evidence_error);
                throw;
            }
        };
        const auto publish_bounded_witness = [&](q3a::sat::TransitionCnfEncoder& encoder,
                                                 std::vector<std::int8_t>& assignment,
                                                 std::size_t witness_frame,
                                                 bool expected_open_assumption) {
            const auto& deferred = encoder.deferred_startup();
            std::vector<std::pair<std::size_t, std::string>> rebuild_equations;
            if (deferred.expressions_consumed && encoder.frames().size() > 1) {
                for (const auto* equation : deferred.equations) {
                    const auto index = equation - model.transition.combinational_equations.data();
                    rebuild_equations.emplace_back(static_cast<std::size_t>(index), equation->target);
                }
            }
            const auto count = encoder.frames().size();
            std::optional<PackedEventFrames> packed;
            q3a::replay::Frame fixed_startup;
            if (deferred.expressions_consumed) {
                packed.emplace(model.transition, count, memory);
                for (const auto* signal : deferred.free_signals)
                    fixed_startup.emplace(signal->name, q3a::lowering::PackedValue(signal->width, 0));
            }
            std::vector<q3a::replay::Frame> frames(packed ? 0 : count);
            const auto store = [&](std::size_t frame, const std::string& name,
                                   q3a::lowering::PackedValue value) {
                if (packed) packed->put(frame, name, value);
                else frames[frame].emplace(name, std::move(value));
            };
            for (std::size_t frame = 0; frame < count; ++frame) {
                memory.check();
                encoder.frames()[frame].for_each([&](const auto& name, const auto& bits) {
                    q3a::lowering::PackedValue value(bits.size(), 0);
                    for (std::size_t bit = 0; bit < bits.size(); ++bit) {
                        const auto literal = static_cast<std::int64_t>(bits[bit]);
                        const auto assigned = assignment.at(
                            static_cast<std::size_t>(literal < 0 ? -literal : literal));
                        if (assigned < 0) throw std::runtime_error("event witness has an unassigned bit");
                        if ((literal > 0) == (assigned == 1)) value.set_bit(bit);
                    }
                    store(frame, name, std::move(value));
                });
                if (frame != 0) {
                    // Extend runtime samples with the initialization-only
                    // subgraph before the full source-model replay.
                    for (const auto* signal : deferred.free_signals)
                        store(frame, signal->name, q3a::lowering::PackedValue(signal->width, 0));
                    if (!deferred.expressions_consumed) {
                        for (const auto* equation : deferred.equations)
                            frames[frame].emplace(equation->target,
                                q3a::replay::evaluate_packed(equation->expression, frames[frame]));
                    }
                }
            }
            encoder.release_frame_storage();
            std::vector<std::int8_t>().swap(assignment);
            if (packed) {
                // The decoded runtime bindings no longer need the solver or the
                // consumed model. Restore the original startup graph for replay.
                enter_stage("source_model_for_replay");
                const auto replay_encoding = model.transition.cnf_encoding;
                model = {};
                model = lower_event_project(project, true, source_checkpoint);
                if (model.transition.input_hash != input_identity)
                    throw std::runtime_error("source identity changed before event witness replay");
                model.transition.cnf_encoding = replay_encoding;
                enter_stage("bounded_replay");
                // Later frames share the same zero extension of startup-only
                // inputs. Reconstruct the invariant part once; the independent
                // replay still validates every complete frame against source.
                const auto visit_inputs = [&](const auto& self,
                                              const q3a::lowering::TypedExpression& expression,
                                              const auto& visit) -> void {
                    if (expression.kind == "signal" || expression.kind == "history_ref")
                        visit(expression.value);
                    for (const auto& operand : expression.operands) self(self, operand, visit);
                };
                std::vector<const q3a::lowering::TIREquation*> dynamic_equations;
                std::set<std::string_view> dynamic_outputs;
                std::set<std::string_view> runtime_inputs;
                for (const auto& [index, target] : rebuild_equations) {
                    memory.check();
                    const auto& equation = model.transition.combinational_equations.at(index);
                    if (equation.target != target)
                        throw std::runtime_error("event startup equation order changed before replay");
                    bool fixed = true;
                    visit_inputs(visit_inputs, equation.expression, [&](const std::string& name) {
                        if (!fixed_startup.count(name)) fixed = false;
                    });
                    if (fixed) {
                        const auto value = q3a::replay::evaluate_packed(equation.expression, fixed_startup);
                        fixed_startup.emplace(target, value);
                        for (std::size_t frame = 1; frame < count; ++frame) packed->put(frame, target, value);
                    } else {
                        visit_inputs(visit_inputs, equation.expression, [&](std::string_view name) {
                            if (!dynamic_outputs.count(name)) runtime_inputs.insert(name);
                        });
                        dynamic_equations.push_back(&equation);
                        dynamic_outputs.insert(equation.target);
                    }
                }
                fixed_startup.clear();
                for (std::size_t frame = 1; frame < count; ++frame) {
                    memory.check();
                    q3a::replay::Frame values;
                    for (const auto name : runtime_inputs) {
                        const std::string key(name);
                        values.emplace(key, packed->get(frame, key));
                    }
                    for (const auto* equation : dynamic_equations) {
                        auto value = q3a::replay::evaluate_packed(equation->expression, values);
                        packed->put(frame, equation->target, value);
                        values.emplace(equation->target, std::move(value));
                    }
                }
            }
            return publish_event_files([&](std::ostream& indexed, std::ostream& schedule) {
                if (packed) return write_packed_trace(indexed, schedule, *packed, count, witness_frame);
                return q3a::trace::write_event_witness(indexed, schedule, model, property, frames, witness_frame, memory);
            }, expected_open_assumption);
        };
        const bool target_is_cover = selected->kind == "cover";
        if (control.state_refinement && (selected->kind != "assert" || !invariant_signal.empty()))
            throw std::invalid_argument("--state-refinement on requires PDR search for an assertion");
        if (!input_patterns.empty() && (!target_is_cover || !q3a::frontend::is_event_mask_synthesis_profile(profile))) {
            throw std::invalid_argument("--cover-input-pattern requires a synthesis-profile cover");
        }
        if (!input_patterns.empty()) {
            q3a::sat::TransitionCnfEncoder::InputPatterns resolved;
            for (const auto& [name, pattern] : input_patterns) {
                const auto edge = model.edge_signals.find(name);
                // Free event-mask clocks are represented by event inputs.
                // Physical clock levels remain separate input signals.
                const auto& input = model.clock_history.empty() && edge != model.edge_signals.end()
                    ? edge->second : name;
                const auto declared = std::find_if(model.transition.signals.begin(),
                    model.transition.signals.end(), [&](const auto& signal) {
                        return signal.name == input && signal.role == "input";
                    });
                if (declared == model.transition.signals.end()) {
                    throw std::invalid_argument("cover input pattern references a non-input signal '" + name + "'");
                }
                if (!resolved.emplace(input, pattern).second) {
                    throw std::invalid_argument("multiple cover input patterns resolve to '" + input + "'");
                }
            }
            input_patterns = std::move(resolved);
        }
        const auto finish_bounded_witness = [&](q3a::sat::Solver& solver, q3a::sat::TransitionCnfEncoder& encoder,
                                                 q3a::sat::EventWindowResult& result) {
            solver.release_clause_storage();
            const auto location = publish_bounded_witness(encoder, result.assignment,
                result.witness_frame.value(), result.witness_has_open_assumption);
            if (location.open_assumption) {
                return report("WITNESS_PENDING_ASSUMPTION", 1, &location, nullptr, nullptr, "pending_assumption");
            }
            return report(target_is_cover ? "COVERED" : "FAIL", 0, &location);
        };
        const auto portfolio_probe = [&](std::string_view engine, int divisor, const auto& run) -> std::optional<int> {
            control.check_control(true);
            portfolio_attempts.push_back(engine);
            const auto now = ProofCommand::Clock::now();
            probe_deadline = now + (control.started + control.timeout - now) / divisor;
            try {
                auto outcome = run();
                probe_deadline.reset();
                return outcome;
            } catch (const ProbeDeadlineReached&) {
                // A slice can expire before the portfolio's shared deadline.
            } catch (const q3a::MemoryBudgetExceeded&) {
                if (!probe_deadline) throw;
            } catch (const std::bad_alloc&) {
                if (!probe_deadline) throw;
            }
            probe_deadline.reset();
            return std::nullopt;
        };
        const auto portfolio_witness = [&](std::size_t depth) -> std::optional<int> {
            enter_stage("portfolio_bmc_encode");
            q3a::sat::Solver solver([&](std::uint64_t bytes) { memory.check(bytes); });
            q3a::sat::TransitionCnfEncoder encoder(solver, model.transition);
            encoder.encode(depth);
            encoder.constrain_assumptions();
            enter_stage("portfolio_bmc_search");
            auto result = q3a::sat::classify_event_window(model, property, encoder, solver);
            if (result.outcome != q3a::sat::EventWindowOutcome::Witness || result.witness_has_open_assumption) {
                return std::nullopt;
            }
            // Use the shared deadline for source replay and publication.
            probe_deadline.reset();
            enter_stage("portfolio_witness_replay");
            return finish_bounded_witness(solver, encoder, result);
        };
        const auto run_event_induction = [&] {
            enter_stage("induction_obligations");
            return q3a::pdr::prove_event_induction(model.transition, property, induction_depth,
                requested_evidence, memory);
        };
        using InductionStatus = q3a::pdr::EventInductionStatus;
        if (induction) {
            const auto proof = run_event_induction();
            switch (proof.status) {
            case InductionStatus::Proven:
                return report("PROVEN", 0, nullptr, &proof.certificate.value());
            case InductionStatus::BaseCounterexample:
                steps = proof.counterexample_frame.value();
                break;
            case InductionStatus::NotInductive:
                return report("INCONCLUSIVE", 1, nullptr, nullptr, nullptr, "not_k_inductive", proof.limit.obligation);
            case InductionStatus::Inconsistent:
                return report("INCONSISTENT", 1, nullptr, nullptr, nullptr, "infeasible_environment");
            case InductionStatus::ResourceLimited:
                return report("RESOURCE_LIMIT", 1, nullptr, nullptr, nullptr, proof.limit.reason,
                    proof.limit.obligation, &proof.limit.detail);
            }
        }
        if (portfolio) {
            if (const auto result = portfolio_probe("bmc", 4, [&] { return portfolio_witness(4); })) {
                return *result;
            }
            if (!target_is_cover) {
                const auto result = portfolio_probe("induction", 3, [&]() -> std::optional<int> {
                    const auto proof = run_event_induction();
                    switch (proof.status) {
                    case InductionStatus::Proven:
                        return report("PROVEN", 0, nullptr, &proof.certificate.value());
                    case InductionStatus::BaseCounterexample:
                        return portfolio_witness(proof.counterexample_frame.value());
                    case InductionStatus::Inconsistent:
                        return report("INCONSISTENT", 1, nullptr, nullptr, nullptr, "infeasible_environment");
                    case InductionStatus::NotInductive:
                    case InductionStatus::ResourceLimited:
                        return std::nullopt;
                    }
                    throw std::logic_error("invalid event induction result");
                });
                if (result) return *result;
            }
            portfolio_attempts.push_back("pdr");
            control.check_control(true);
        }
        if (proving && !invariant_signal.empty()) {
            if (seen.count("--max-depth") || seen.count("--max-queries") || seen.count("--feasibility-frames")) {
                throw std::invalid_argument("--invariant-signal does not use PDR search limits");
            }
            set_proof_configuration(control, project, model.transition, *selected, memory,
                "pdr", maximum_depth, false, maximum_queries, feasibility_bound);
            enter_stage("pdr_certificate");
            q3a::pdr::CertificateLimit limit;
            const auto certificate = q3a::pdr::certify(model.transition, property, {},
                requested_evidence, memory, control.run_configuration, &limit, invariant_signal);
            if (!certificate) {
                const std::string_view reason = limit.reason ? limit.reason : "";
                const char* status = "RESOURCE_LIMIT";
                if (reason == "invariant_obligation_satisfiable") status = "INCONCLUSIVE";
                else if (reason == "inconsistent_initial_environment") status = "INCONSISTENT";
                return report(status, 1, nullptr, nullptr, nullptr, limit.reason, limit.obligation,
                    &limit.detail);
            }
            return report("PROVEN", 0, nullptr, &*certificate, &certificate->run_configuration_sha256);
        }
        const char* cover_fallback_reason = nullptr;
        if (proving && !induction) {
            if (invariant_seed.empty() && !control.state_refinement && feasibility_bound == 0 && maximum_queries >= 4) {
                const auto candidate = event_source_invariant(model.transition, *selected);
                if (!candidate.empty()) {
                    set_proof_configuration(control, project, model.transition, *selected, memory,
                        "pdr", maximum_depth, false, maximum_queries, feasibility_bound);
                    enter_stage("pdr_source_invariant");
                    q3a::pdr::CertificateLimit limit;
                    const auto certificate = q3a::pdr::certify(model.transition, property, {},
                        requested_evidence, memory, control.run_configuration, &limit, candidate, true);
                    if (certificate) {
                        return report("PROVEN", 0, nullptr, &*certificate, &certificate->run_configuration_sha256);
                    }
                }
            }
            // A short bounded query quickly returns reachable covers with a
            // replay-checked witness. A miss is inconclusive and PDR remains
            // responsible for proving that a cover is unreachable.
            if (selected->kind == "cover" && !portfolio) {
                bool seed_witness_found = false;
                try {
                    const auto seed_depth = std::min<std::size_t>(maximum_depth, 4);
                    enter_stage("cover_seed_encode");
                    q3a::sat::Solver seed_solver(
                        [&](std::uint64_t bytes) { memory.check(bytes); },
                        use_compact_bmc_clause_storage(seed_depth));
                    q3a::sat::TransitionCnfEncoder seed_encoder(seed_solver, model.transition);
                    seed_encoder.encode(seed_depth, true, use_compact_bmc_frame_aliasing(seed_depth));
                    seed_encoder.constrain_assumptions();
                    enter_stage("cover_seed_search");
                    auto seed_result = q3a::sat::classify_event_window(
                        model, property, seed_encoder, seed_solver);
                    if (seed_result.outcome == q3a::sat::EventWindowOutcome::Witness) {
                        seed_witness_found = true;
                        enter_stage("cover_seed_replay");
                        return finish_bounded_witness(seed_solver, seed_encoder, seed_result);
                    }
                } catch (const q3a::MemoryBudgetExceeded&) {
                    // A resource-limited optimization must not prevent the
                    // configured PDR engine from attempting the requested proof.
                    if (seed_witness_found) throw;
                } catch (const std::bad_alloc&) {
                    // Release the bounded-query temporaries and let PDR report
                    // its own outcome under the active host memory policy.
                    if (seed_witness_found) throw;
                }
            }
            if (selected->kind == "assert") {
                if (!seen.count("--max-depth")) maximum_depth = q3a::pdr::kMaximumDepth;
                if (!seen.count("--max-queries")) {
                    // Allow more queries for an explicitly longer run. The wall-clock and
                    // memory checks continue to apply throughout search and certification.
                    maximum_queries = std::max<std::size_t>(50000,
                        static_cast<std::size_t>(control.timeout.count()));
                }
            }
            const auto publish_certificate = [&](const q3a::pdr::Invariant& invariant, bool used_seed) {
                set_proof_configuration(control, project, model.transition, *selected, memory,
                    "pdr", maximum_depth, false, maximum_queries, feasibility_bound);
                enter_stage("pdr_certificate");
                q3a::pdr::CertificateLimit limit;
                const auto certificate = q3a::pdr::certify(model.transition, property, invariant,
                    requested_evidence, memory, control.run_configuration, &limit);
                if (!certificate) {
                    return report("RESOURCE_LIMIT", 1, nullptr, nullptr, nullptr, limit.reason,
                        limit.obligation, &limit.detail);
                }
                if (used_seed) seed_status = "ACCEPTED";
                return report(target_is_cover ? "UNREACHABLE" : "PROVEN", 0, nullptr,
                    &*certificate, &certificate->run_configuration_sha256);
            };
            if (!invariant_seed.empty()) {
                enter_stage("pdr_seed_check");
                seed_status = "UNAVAILABLE";
                std::optional<q3a::pdr::Invariant> checked_seed;
                try {
                    auto seed = q3a::pdr::load_invariant_seed(model.transition, property, invariant_seed, memory);
                    if (seed) {
                        seed_status = "REJECTED";
                        if (q3a::pdr::check_invariant_seed(model.transition, property, *seed, memory,
                                maximum_depth, feasibility_bound)) {
                            checked_seed = std::move(seed);
                        }
                    }
                } catch (const q3a::MemoryBudgetExceeded&) {
                    seed_status = "RESOURCE_LIMIT";
                } catch (const std::bad_alloc&) {
                    seed_status = "RESOURCE_LIMIT";
                }
                if (checked_seed) {
                    seed_status = "CHECKED";
                    return publish_certificate(*checked_seed, true);
                }
            }
            enter_stage("pdr_search");
            auto proof = control.state_refinement
                ? q3a::pdr::search_with_event_state_refinement(model, property, maximum_depth,
                      maximum_queries, memory, feasibility_bound)
                : q3a::pdr::search(model.transition, property, maximum_depth, maximum_queries,
                      memory, feasibility_bound);
            const bool compact_retry = !control.state_refinement && model.transition.cnf_encoding.empty() &&
                proof.status == q3a::pdr::Status::ResourceLimited && proof.limit_reason &&
                std::string_view(proof.limit_reason) == "sat_propagations" && proof.search_queries < maximum_queries;
            if (compact_retry) {
                memory.check();
                model.transition.cnf_encoding = "compact-v1";
                auto retry = q3a::pdr::search(model.transition, property, maximum_depth,
                    maximum_queries - proof.search_queries, memory, feasibility_bound);
                retry.search_queries += proof.search_queries;
                retry.search_cnf_builds += proof.search_cnf_builds;
                proof = std::move(retry);
            }
            if (control.state_refinement) control.refinement_report = pdr_refinement_report(proof);
            pdr_metrics = PdrMetrics{proof.depth, proof.search_queries, proof.search_cnf_builds,
                maximum_depth, maximum_queries, compact_retry};
            switch (proof.status) {
            case q3a::pdr::Status::InvariantFound: return publish_certificate(proof.invariant, false);
            case q3a::pdr::Status::CounterexampleCandidate:
                steps = std::max(proof.depth, proof.feasible_prefix_bound.value_or(0));
                break;
            case q3a::pdr::Status::Inconsistent:
                return report("INCONSISTENT", 1, nullptr, nullptr, nullptr, "infeasible_environment");
            case q3a::pdr::Status::Unknown: return report("INCONCLUSIVE", 1, nullptr, nullptr, nullptr, "max_depth");
            case q3a::pdr::Status::ResourceLimited:
                if (selected->kind == "cover" && maximum_depth > 4 && proof.limit_reason &&
                    std::string_view(proof.limit_reason) == "search_queries") {
                    cover_fallback_reason = proof.limit_reason;
                    steps = std::min<std::size_t>(maximum_depth, 24);
                    if (project.event_cnf_encoding.empty())
                        model.transition.cnf_encoding = "compact-v6";
                    break;
                }
                return report("RESOURCE_LIMIT", 1, nullptr, nullptr, nullptr, proof.limit_reason);
            }
        }

        enter_stage("bounded_encode");
        constexpr std::uint64_t compact_window_threshold = 128;
        const bool compact_window = bounded && steps >= compact_window_threshold;
        const bool compact_sat_storage = (bounded || proving) &&
            (use_compact_bmc_clause_storage(steps) || compact_window);
        const bool compact_frames = compact_window ||
            (bounded && (model.transition.cnf_encoding == "compact-v7" ||
                         model.transition.cnf_encoding == "compact-v8")) ||
            ((bounded || cover_fallback_reason) && use_compact_bmc_frame_aliasing(steps));
        q3a::sat::Limits event_limits;
        if (bounded) event_limits.interrupted_search = &interrupted_search;
        event_limits.restart_search = (bounded || cover_fallback_reason) &&
            use_compact_bmc_clause_storage(steps);
        if (consume_model) {
            event_limits.watch_scratch_minimum_bytes = 192 * 1024 * 1024;
            event_limits.watch_scratch_cache_fits = [&](std::uint64_t pending_bytes) {
                try {
                    memory.check(pending_bytes);
                    return true;
                } catch (const q3a::MemoryBudgetExceeded&) {
                    return false;
                }
            };
        }
        using StartupFrameUse = q3a::sat::TransitionCnfEncoder::StartupFrameUse;
        using InputSeed = q3a::sat::TransitionCnfEncoder::InputSeed;
        InputSeed witness_seed;
        EventInitialSeeds initial_seeds;
        std::optional<std::size_t> forward_candidate;
        const auto pending_roots = [&]() {
            std::vector<std::string_view> roots;
            for (const auto& check : model.transition.properties) {
                if (check.name != property && check.kind != "assume") continue;
                const auto pending = model.pending_at_boundary.find(check.name);
                if (pending != model.pending_at_boundary.end()) roots.push_back(pending->second);
            }
            for (const auto& [name, pattern] : input_patterns) roots.push_back(name);
            return roots;
        };
        // Temporal assumptions may still need to close at the bound.
        const bool has_pending_assumptions = std::any_of(model.transition.properties.begin(),
            model.transition.properties.end(), [&](const auto& item) {
                return item.kind == "assume" && model.pending_at_boundary.count(item.name);
            });
        bool has_checked_seed = false;
        if (event_sweep && !invariant_seed.empty()) {
            seed_status = "UNAVAILABLE";
            if (!target_is_cover && !has_pending_assumptions) {
                enter_stage("incremental_seed_check");
                control.check_control(true);
                const auto now = ProofCommand::Clock::now();
                probe_deadline = now + std::chrono::seconds(5);
                if (control.timeout.count()) {
                    const auto remaining = control.started + control.timeout - now;
                    probe_deadline = std::min(*probe_deadline, now + remaining / 8);
                }
                try {
                    auto canonical = model.transition;
                    canonical.cnf_encoding.clear();
                    if (const auto seed = q3a::pdr::load_invariant_seed(canonical, property, invariant_seed, memory)) {
                        has_checked_seed = q3a::pdr::check_safety_invariant(canonical, property, *seed, memory);
                        seed_status = has_checked_seed ? "ACCEPTED" : "REJECTED";
                    }
                } catch (const ProbeDeadlineReached&) {
                    seed_status = "TIMEOUT";
                } catch (const q3a::MemoryBudgetExceeded&) {
                    seed_status = "RESOURCE_LIMIT";
                } catch (const std::bad_alloc&) {
                    seed_status = "RESOURCE_LIMIT";
                }
                probe_deadline.reset();
            }
        }
        std::optional<bool> checked_incremental_invariant;
        const auto check_incremental_invariant = [&] {
            if (checked_incremental_invariant) return *checked_incremental_invariant;
            checked_incremental_invariant = false;
            if (has_pending_assumptions || symbolic_memory) return false;
            enter_stage("incremental_invariant");
            control.check_control(true);
            const auto now = ProofCommand::Clock::now();
            // Leave time for the bounded SAT queries, including the boundary
            // check, if the optional invariant cannot be checked in time.
            probe_deadline = now + std::chrono::seconds(45);
            if (control.timeout.count()) {
                const auto remaining = control.started + control.timeout - now;
                probe_deadline = std::min(*probe_deadline, now + remaining * 3 / 4);
            }
            try {
                const auto candidate = q3a::pdr::search(model.transition, property, q3a::pdr::kMaximumDepth,
                    50000, memory);
                if (candidate.status == q3a::pdr::Status::InvariantFound) {
                    // Use the compact encoding for discovery and check the
                    // candidate's three obligations on the canonical model.
                    auto invariant_model = model.transition;
                    invariant_model.cnf_encoding.clear();
                    checked_incremental_invariant = q3a::pdr::check_safety_invariant(
                        invariant_model, property, candidate.invariant, memory);
                }
            } catch (const ProbeDeadlineReached&) {
                // Leave the goals in the bounded solver when the optional search expires.
            } catch (const q3a::MemoryBudgetExceeded&) {
            } catch (const std::bad_alloc&) {
            }
            probe_deadline.reset();
            return *checked_incremental_invariant;
        };
        const auto solve_window = [&](q3a::sat::TransitionCnfEncoder& encoder, q3a::sat::Solver& solver,
                                      StartupFrameUse startup = StartupFrameUse::EveryFrame,
                                      const std::vector<std::string_view>& retained_frame_signals = {},
                                      const q3a::sat::TransitionCnfEncoder::AllocationMasks& allocation_masks = {},
                                      const InputSeed& input_seed = {}) {
            if (event_sweep) {
                *event_sweep = {};
                return q3a::sat::search_incremental_event_window(model, property, encoder, solver,
                    steps, input_patterns, event_limits, *event_sweep, [&](q3a::sat::EventQuery query) {
                        using q3a::sat::EventQuery;
                        memory.check();
                        switch (query) {
                        case EventQuery::Encode: enter_stage("incremental_encode"); break;
                        case EventQuery::Prefix: enter_stage("incremental_prefix"); break;
                        case EventQuery::Feasibility: enter_stage("bounded_feasibility"); break;
                        case EventQuery::Property: enter_stage("bounded_property_search"); break;
                        case EventQuery::Boundary: enter_stage("bounded_boundary_search"); break;
                        }
                    }, check_incremental_invariant, has_checked_seed, observe_query);
            }
            const bool reduced_query = startup == StartupFrameUse::ReducedQuery;
            const bool seeded_query = !input_seed.empty();
            enter_stage("bounded_encode", reduced_query ? "cone_encode" : seeded_query ? "seeded_encode" : nullptr);
            const auto record_reduced_encoding = [&]() {
                if (startup == StartupFrameUse::ReducedQuery) {
                    reduced_sat_variables = solver.variable_count();
                    reduced_sat_clauses = solver.clause_count();
                    reduced_encoded_frames = encoder.completed_frames();
                    reduced_literals = solver.literal_storage();
                }
            };
            try {
                const bool consume_startup = startup == StartupFrameUse::ReducedQuery ||
                    (startup == StartupFrameUse::FullTrace && steps != 0 &&
                     (!input_patterns.empty() || !input_seed.empty()));
                encoder.encode(steps, true, compact_frames || startup != StartupFrameUse::EveryFrame,
                    startup, retained_frame_signals, allocation_masks,
                    consume_startup ? &model.transition : nullptr, input_patterns, input_seed,
                    bounded && !target_is_cover ? std::string_view(property) : std::string_view{});
                encoder.constrain_assumptions();
            } catch (...) {
                record_reduced_encoding();
                throw;
            }
            record_reduced_encoding();
            if (startup == StartupFrameUse::ReducedQuery) {
                // This query owns the projected model. Search still needs
                // its properties and frame bindings; a witness rebuilds
                // the full transition relation from source below.
                std::vector<q3a::lowering::TIREquation>().swap(model.transition.combinational_equations);
                std::vector<q3a::lowering::TIREquation>().swap(model.transition.next_state_equations);
            }
            auto search_limits = event_limits;
            if (encoder.deferred_startup().expressions_consumed) {
                // Full witness replay reloads the original equations. Keep
                // the equation entries stable for deferred trace indices.
                for (auto& equation : model.transition.combinational_equations) equation.expression = {};
                std::vector<q3a::lowering::TIREquation>().swap(model.transition.next_state_equations);
                search_limits.watch_scratch_minimum_bytes = 96 * 1024 * 1024;
            }
            enter_stage("bounded_search");
            try {
                auto outcome = q3a::sat::classify_event_window(model, property, encoder, solver, search_limits,
                    target_is_cover && startup != StartupFrameUse::EveryFrame,
                    [&](q3a::sat::EventQuery query) {
                        using q3a::sat::EventQuery;
                        switch (query) {
                        case EventQuery::Encode:
                        case EventQuery::Prefix: break;
                        case EventQuery::Feasibility: enter_stage("bounded_feasibility"); break;
                        case EventQuery::Property:
                            enter_stage("bounded_property_search", reduced_query ? "cone_property_search"
                                : seeded_query ? "seeded_property_search" : nullptr);
                            break;
                        case EventQuery::Boundary: enter_stage("bounded_boundary_search"); break;
                        }
                    }, startup == StartupFrameUse::EveryFrame, nullptr, observe_query);
                watch_scratch_bytes = std::max(watch_scratch_bytes, solver.watch_scratch_bytes());
                return outcome;
            } catch (...) {
                watch_scratch_bytes = std::max(watch_scratch_bytes, solver.watch_scratch_bytes());
                throw;
            }
        };
        using q3a::sat::EventWindowOutcome;
        const auto encoding = model.transition.cnf_encoding;
        if (reduce_model) {
            enter_stage("property_cone");
            auto extra_roots = pending_roots();
            q3a::sat::Solver cone_solver([&](std::uint64_t bytes) { memory.check(bytes); },
                compact_sat_storage, consume_model, consume_model ? 128 : 0);
            {
                q3a::sat::TransitionCnfEncoder validate(cone_solver, model.transition);
            }
            if (early_startup) {
                if (std::none_of(model.transition.signals.begin(), model.transition.signals.end(),
                        [](const auto& signal) { return signal.role == "state"; }))
                    throw std::invalid_argument("reset requires clocked RTL state");
                // Schedule constraints, reset inputs and explicit initial
                // values remain roots, even outside the property's data path.
                auto startup_roots = extra_roots;
                for (const auto& [domain, edge] : model.edge_signals) startup_roots.push_back(edge);
                for (const auto& [name, reset] : project.startup_resets) startup_roots.push_back(name);
                for (const auto& [name, value] : project.initial_state_values) startup_roots.push_back(name);
                auto source_cone = q3a::pdr::project_bounded_model(std::move(model.transition),
                    property, startup_roots);
                pre_startup_source_bits = source_cone.full_signal_bits;
                pre_startup_cone_bits = source_cone.signal_bits;
                model.transition = std::move(source_cone.model);
                enter_stage("startup_image");
                apply_initial_state_constraints(model.transition, project, &model, true);
                enter_stage("property_cone");
            }
            auto cone = consume_model
                ? q3a::pdr::project_bounded_model(std::move(model.transition), property, extra_roots)
                : q3a::pdr::project_bounded_model(model.transition, property, extra_roots);
            cone_signal_bits = cone.signal_bits;
            full_signal_bits = cone.full_signal_bits;
            if (consume_model) model.transition = std::move(cone.model);
            std::vector<std::string_view> seed_names;
            if (early_startup && target_is_cover) {
                for (const auto& signal : model.transition.signals) {
                    if (signal.role == "input" && signal.name.rfind("__q3a_startup_reset_", 0) != 0) {
                        seed_names.push_back(signal.name);
                        extra_roots.push_back(signal.name);
                    }
                }
            }
            q3a::sat::TransitionCnfEncoder cone_encoder(cone_solver, consume_model ? model.transition : cone.model);
            for (const auto& [name, mask] : cone.allocation_masks)
                projected_constant_bits += std::count(mask.begin(), mask.end(), false);
            const auto result = solve_window(cone_encoder, cone_solver,
                consume_model ? StartupFrameUse::ReducedQuery : StartupFrameUse::EveryFrame,
                extra_roots, cone.allocation_masks);
            if (!input_patterns.empty() && result.outcome != EventWindowOutcome::Witness &&
                result.outcome != EventWindowOutcome::Inconclusive)
                return report("PATTERN_MISS", 1, nullptr, nullptr, nullptr, "input_pattern_miss");
            switch (result.outcome) {
            case EventWindowOutcome::Complete:
                reduced_window_outcome = "BOUNDED_COMPLETE";
                return report("BOUNDED_COMPLETE", 1, nullptr);
            case EventWindowOutcome::Inconsistent:
                reduced_window_outcome = "INCONSISTENT";
                return report("INCONSISTENT", 1, nullptr, nullptr, nullptr, "infeasible_environment");
            case EventWindowOutcome::Incomplete:
                reduced_window_outcome = "BOUNDED_INCOMPLETE";
                // The consumed cone retains every pending-obligation root.
                // This outcome publishes neither a witness nor a proof.
                if (consume_model)
                    return report("BOUNDED_INCOMPLETE", 1, nullptr, nullptr, nullptr, "pending_boundary", nullptr, nullptr, &result);
                break;
            case EventWindowOutcome::Inconclusive:
                reduced_window_outcome = "INCONCLUSIVE";
                break;
            case EventWindowOutcome::Witness:
                reduced_window_outcome = "WITNESS";
                for (const auto name : seed_names) {
                    std::vector<q3a::lowering::PackedValue> values;
                    values.reserve(cone_encoder.frames().size());
                    for (const auto& frame : cone_encoder.frames()) {
                        memory.check();
                        values.push_back(decode_event_bits(frame.at(name), result.assignment));
                    }
                    witness_seed.emplace(name, std::move(values));
                }
                seed_input_count = witness_seed.size();
                if (bounded && early_startup && target_is_cover && encoding == "compact-v7" &&
                    !result.witness_has_open_assumption && input_patterns.empty() && !witness_seed.empty()) {
                    const auto& first_frame = cone_encoder.frames().front();
                    for (const auto& signal : model.transition.signals) {
                        if (!event_state_role(signal.role)) continue;
                        const auto mask = cone.allocation_masks.find(signal.name);
                        if (mask != cone.allocation_masks.end() &&
                            std::none_of(mask->second.begin(), mask->second.end(), [](bool kept) { return kept; })) continue;
                        initial_seeds.emplace(signal.name, EventInitialSeed{
                            decode_event_bits(first_frame.at(signal.name), result.assignment),
                            mask == cone.allocation_masks.end() ? std::vector<bool>{} : mask->second});
                    }
                    forward_candidate = result.witness_frame;
                }
                break;
            }
        }
        const auto rebuild_model = [&]() {
            // Rebuild from the frozen project for the full witness or fallback.
            // Neither the source model nor its solver stays live during reduced search.
            enter_stage("source_model_rebuild");
            model = {};
            model = lower_event_project(project, true, source_checkpoint);
            model.transition.cnf_encoding = encoding;
            memory.check();
        };
        if (consume_model) rebuild_model();
        if (!witness_seed.empty()) {
            for (auto seed = witness_seed.begin(); seed != witness_seed.end();) {
                const auto signal = std::find_if(model.transition.signals.begin(),
                    model.transition.signals.end(), [&](const auto& signal) {
                        return signal.name == seed->first;
                    });
                if (signal == model.transition.signals.end() || signal->role != "input" ||
                    signal->width != seed->second.front().width()) {
                    seed = witness_seed.erase(seed);
                } else {
                    ++seed;
                }
            }
            seed_input_count = witness_seed.size();
        }
        if (forward_candidate) {
            enter_stage("bounded_forward");
            try {
                auto packed = extend_event_witness(model.transition, witness_seed, initial_seeds, steps + 1, memory);
                bool open_assumption = false;
                if (packed) {
                    for (const auto& check : model.transition.properties) {
                        if (check.kind != "assume") continue;
                        const auto pending = model.pending_at_boundary.find(check.name);
                        if (pending != model.pending_at_boundary.end() && packed->get(steps, pending->second) != 0)
                            open_assumption = true;
                    }
                }
                if (packed && !open_assumption) {
                    enter_stage("bounded_replay");
                    const auto location = publish_event_files([&](std::ostream& indexed, std::ostream& schedule) {
                        return write_packed_trace(indexed, schedule, *packed, steps + 1, *forward_candidate);
                    }, false);
                    return report("COVERED", 0, &location);
                }
            } catch (const q3a::MemoryBudgetExceeded& error) {
                std::cerr << "Q3A_EVENT_FORWARD " << error.what() << '\n';
            } catch (const q3a::sat::ScratchUnavailable& error) {
                std::cerr << "Q3A_EVENT_FORWARD " << error.what() << '\n';
            } catch (const q3a::sat::BitBlastError& error) {
                std::cerr << "Q3A_EVENT_FORWARD " << error.what() << '\n';
            } catch (const std::invalid_argument& error) {
                std::cerr << "Q3A_EVENT_FORWARD " << error.what() << '\n';
            } catch (const std::bad_alloc&) {
                std::cerr << "Q3A_EVENT_FORWARD allocation failed\n";
            }
            EventInitialSeeds().swap(initial_seeds);
        }
        if (!witness_seed.empty()) {
            q3a::sat::Solver seeded_solver([&](std::uint64_t bytes) { memory.check(bytes); },
                compact_sat_storage, true, 128);
            q3a::sat::TransitionCnfEncoder seeded_encoder(seeded_solver, model.transition);
            std::optional<q3a::sat::EventWindowResult> candidate;
            try {
                candidate = solve_window(seeded_encoder, seeded_solver, StartupFrameUse::FullTrace,
                    pending_roots(), {}, witness_seed);
            } catch (const q3a::MemoryBudgetExceeded& error) {
                std::cerr << "Q3A_EVENT_SEED " << error.what() << '\n';
            } catch (const q3a::sat::ScratchUnavailable& error) {
                std::cerr << "Q3A_EVENT_SEED " << error.what() << '\n';
            } catch (const std::bad_alloc&) {
                std::cerr << "Q3A_EVENT_SEED allocation failed\n";
            }
            if (candidate && candidate->outcome == EventWindowOutcome::Witness) {
                InputSeed().swap(witness_seed);
                enter_stage("bounded_replay");
                return finish_bounded_witness(seeded_solver, seeded_encoder, *candidate);
            }
        }
        if (!witness_seed.empty()) {
            InputSeed().swap(witness_seed);
            seed_fallback = true;
            rebuild_model();
        }
        q3a::sat::Solver solver([&](std::uint64_t bytes) { memory.check(bytes); },
            compact_sat_storage, consume_model, consume_model ? 128 : 0);
        q3a::sat::TransitionCnfEncoder encoder(solver, model.transition);
        auto result = [&] {
            return early_startup ? solve_window(encoder, solver, StartupFrameUse::FullTrace, pending_roots())
                                 : solve_window(encoder, solver);
        }();
        if (proving && result.outcome != EventWindowOutcome::Witness) {
            if (cover_fallback_reason)
                return report("RESOURCE_LIMIT", 1, nullptr, nullptr, nullptr, cover_fallback_reason);
            return report("INCONCLUSIVE", 1, nullptr, nullptr, nullptr,
                result.outcome == EventWindowOutcome::Inconclusive ? "solver_unknown" : "no_bounded_witness");
        }
        if (!input_patterns.empty() && result.outcome != EventWindowOutcome::Witness &&
            result.outcome != EventWindowOutcome::Inconclusive)
            return report("PATTERN_MISS", 1, nullptr, nullptr, nullptr, "input_pattern_miss");
        switch (result.outcome) {
        case EventWindowOutcome::Complete: return report("BOUNDED_COMPLETE", 1, nullptr);
        case EventWindowOutcome::Incomplete:
            return report("BOUNDED_INCOMPLETE", 1, nullptr, nullptr, nullptr, "pending_boundary", nullptr, nullptr, &result);
        case EventWindowOutcome::Inconsistent:
            return report("INCONSISTENT", 1, nullptr, nullptr, nullptr, "infeasible_environment");
        case EventWindowOutcome::Inconclusive:
            return report("INCONCLUSIVE", 1, nullptr, nullptr, nullptr, "solver_unknown");
        case EventWindowOutcome::Witness: break;
        }
        enter_stage("bounded_replay");
        return finish_bounded_witness(solver, encoder, result);
    } catch (ProofStop stop) {
        if (stop == ProofStop::ControlError) return plain("ENGINE_ERROR", 3, "control_error");
        return stop == ProofStop::Timeout ? plain("TIMEOUT", 1, "wall_time")
                                          : plain("CANCELLED", 1, "cancelled");
    } catch (const q3a::MemoryBudgetExceeded& error) {
        std::cerr << "Q3A_EVENT_RESOURCE " << error.what() << '\n';
        return plain("RESOURCE_LIMIT", 1, "memory_budget");
    } catch (const q3a::sat::ScratchUnavailable& error) {
        std::cerr << "Q3A_EVENT_RESOURCE " << error.what() << '\n';
        return plain("RESOURCE_LIMIT", 1, "sat_scratch_io");
    } catch (const std::bad_alloc&) {
        return plain("RESOURCE_LIMIT", 1, "allocation_failed");
    } catch (const q3a::frontend::LexError& error) {
        return reject("Q3A_LEX_ERROR", error.what(), &error.location());
    } catch (const q3a::frontend::ParseError& error) {
        report_parse_diagnostics(error);
        return plain("REJECTED", 2, "rejected_input", nullptr, nullptr, nullptr, &error);
    } catch (const q3a::elaboration::ElaborationError& error) {
        return reject("Q3A_ELABORATION_ERROR", error.what(), &error.location());
    } catch (const q3a::lowering::LoweringError& error) {
        return reject("Q3A_LOWERING_ERROR", error.what(), &error.location());
    } catch (const q3a::sat::BitBlastError& error) {
        return reject("Q3A_BITBLAST_ERROR", error.what(), &error.location());
    } catch (const std::exception& error) {
        return reject("Q3A_EVENT_ERROR", error.what());
    }
}
#ifdef Q3A_ENABLE_DEVELOPMENT_LIVENESS
int development_liveness(int argc, const char* const* argv, bool reopen) {
    std::optional<q3a::liveness::SymbolicSearchMetrics> search_metrics;
    const auto write_search_metrics = [&] {
        if (!search_metrics) return;
        const auto& m = *search_metrics;
        std::cout << ",\"search\":{\"probe_frames\":" << m.probe_frames
                  << ",\"probe_attempts\":" << m.probe_attempts << ",\"probe_hits\":" << m.probe_hits
                  << ",\"graph_probe_vertices\":" << m.graph_probe_vertices
                  << ",\"graph_invariant_clauses\":" << m.graph_invariant_clauses
                  << ",\"pdr_queries\":" << m.pdr_queries << ",\"pdr_cnf_builds\":" << m.pdr_cnf_builds << '}'
                  << ",\"phase_us\":{\"reduction\":" << m.reduction_us
                  << ",\"bounded_encoding\":" << m.bounded_encoding_us
                  << ",\"bounded_search\":" << m.bounded_search_us << ",\"graph_probe\":" << m.graph_probe_us
                  << ",\"pdr_search\":" << m.pdr_search_us
                  << ",\"replay\":" << m.replay_us << ",\"certificate\":" << m.certificate_us << '}';
    };
    const auto plain = [&](const char* status, int code, const char* reason = nullptr,
                           const std::exception* error = nullptr) {
        std::cout << "{\"schema_version\":1,\"status\":" << std::quoted(status)
                  << ",\"exit_code\":" << code;
        write_search_metrics();
        if (reason) write_profile_stop(std::cout, "liveness", reason);
        if (error) write_input_diagnostic(std::cout, "Q3A_INPUT_ERROR", error->what(), nullptr);
        std::cout << "}\n";
        return code;
    };
    try {
        if (argc < 5) throw std::invalid_argument("expected PROJECT and a liveness query");
        q3a::liveness::Query query;
        std::string request_clock;
        std::string response_clock;
        std::vector<std::string> fair_clocks;
        bool symbolic = false;
        std::string proof_kind;
        std::size_t maximum_depth = q3a::pdr::kMaximumDepth;
        std::size_t maximum_queries = q3a::pdr::kDefaultSearchQueries;
        std::size_t probe_frames = q3a::liveness::kDefaultLassoProbeFrames;
        std::filesystem::path evidence;
        std::filesystem::path witness;
        std::filesystem::path vcd;
        ProofCommand control(true);
        control.console_control = install_console_control();
        std::set<std::string_view> seen;
        for (int index = 3; index < argc;) {
            const std::string_view option(argv[index++]);
            if (index == argc || (option != "--justice" && option != "--fair-clock" && !seen.insert(option).second)) {
                throw std::invalid_argument("missing liveness option value or repeated option");
            }
            const auto* value = argv[index++];
            if (option == "--engine") {
                if (std::string_view(value) != "pdr")
                    throw std::invalid_argument("liveness engine must be pdr when explicitly selected");
                symbolic = true;
            } else if (option == "--proof-kind" && reopen) {
                proof_kind = value;
                if (proof_kind != "no-violation" && proof_kind != "no-fair-execution" && proof_kind != "violation")
                    throw std::invalid_argument("liveness proof kind must be no-violation, no-fair-execution, or violation");
            } else if (option == "--property") {
                if (*value == '\0') throw std::invalid_argument("liveness property name is empty");
                query.property = value;
            } else if (option == "--request") {
                if (*value == '\0') throw std::invalid_argument("liveness request name is empty");
                query.request = value;
            } else if (option == "--response") {
                if (*value == '\0') throw std::invalid_argument("liveness response name is empty");
                query.response = value;
            } else if (option == "--request-clock" || option == "--response-clock") {
                if (*value == '\0') throw std::invalid_argument("liveness clock domain name is empty");
                (option == "--request-clock" ? request_clock : response_clock) = value;
            } else if (option == "--fair-clock") {
                if (*value == '\0' || fair_clocks.size() == 64)
                    throw std::invalid_argument("invalid liveness fair clock");
                fair_clocks.emplace_back(value);
            } else if (option == "--justice") {
                if (query.justice.size() == 64) throw std::invalid_argument("too many justice signals");
                query.justice.emplace_back(value);
            } else if (option == "--evidence") {
                if (*value == '\0') throw std::invalid_argument("liveness evidence path is empty");
                evidence = std::filesystem::u8path(value);
            } else if (option == "--witness") {
                if (*value == '\0') throw std::invalid_argument("symbolic liveness witness path is empty");
                witness = std::filesystem::u8path(value);
            } else if (option == "--vcd" && reopen) {
                if (*value == '\0') throw std::invalid_argument("liveness waveform path is empty");
                vcd = std::filesystem::u8path(value);
            } else if (option == "--cancel-file") {
                control.cancel_file = std::filesystem::absolute(std::filesystem::u8path(value));
            } else {
                std::uint64_t limit = 0;
                if (!parse_limit(value, limit) || (limit == 0 && option != "--bounded-probe-frames"))
                    throw std::invalid_argument("invalid liveness limit");
                if (option == "--bounded-probe-frames" && limit <= q3a::liveness::kMaximumLassoProbeFrames) {
                    probe_frames = static_cast<std::size_t>(limit);
                } else if (option == "--max-vertices" && limit <= q3a::liveness::kMaximumVertices) {
                    query.maximum_vertices = static_cast<std::size_t>(limit);
                } else if (option == "--max-edges" && limit <= q3a::liveness::kMaximumEdges) {
                    query.maximum_edges = static_cast<std::size_t>(limit);
                } else if (option == "--max-depth" && limit <= q3a::pdr::kMaximumDepth) {
                    maximum_depth = static_cast<std::size_t>(limit);
                } else if (option == "--max-queries" && limit <= std::numeric_limits<std::size_t>::max()) {
                    maximum_queries = static_cast<std::size_t>(limit);
                } else if (option == "--timeout-ms" && limit <= 86400000) {
                    control.timeout = std::chrono::milliseconds(limit);
                } else if (option == "--memory-mib" && limit <= 65536) {
                    control.job_memory_mib = limit;
                } else {
                    throw std::invalid_argument("invalid liveness option or limit");
                }
            }
        }
        if (query.property.empty() && (query.request.empty() || query.response.empty())) {
            throw std::invalid_argument("use --property NAME or both --request SIGNAL and --response SIGNAL");
        }
        if (reopen && !symbolic && evidence.empty())
            throw std::invalid_argument("liveness verification requires --evidence FILE");
        if (symbolic && (seen.count("--max-vertices") || seen.count("--max-edges")))
            throw std::invalid_argument("symbolic liveness uses PDR search limits");
        if (symbolic && (!reopen || proof_kind != "violation") && evidence.empty())
            throw std::invalid_argument("symbolic liveness exclusions require --evidence DIRECTORY");
        if (!symbolic && !witness.empty())
            throw std::invalid_argument("--witness requires --engine pdr");
        if (!reopen && !witness.empty() && std::filesystem::exists(witness))
            throw std::invalid_argument("symbolic liveness witness output already exists");
        if ((!symbolic || reopen) &&
            (seen.count("--max-depth") || seen.count("--max-queries") || seen.count("--bounded-probe-frames")))
            throw std::invalid_argument("PDR search limits require dev-check-liveness --engine pdr");
        if (reopen && symbolic && proof_kind.empty())
            throw std::invalid_argument("symbolic liveness revalidation requires --proof-kind");
        if (reopen && symbolic && proof_kind == "violation" && (witness.empty() || !evidence.empty()))
            throw std::invalid_argument("symbolic violation replay requires --witness FILE");
        if (reopen && symbolic && proof_kind == "no-fair-execution" && !witness.empty())
            throw std::invalid_argument("no-fair-execution evidence does not have a witness");
        if (reopen && symbolic && !vcd.empty() && witness.empty())
            throw std::invalid_argument("symbolic liveness VCD export requires --witness FILE");
        if (!symbolic && !proof_kind.empty()) throw std::invalid_argument("--proof-kind requires --engine pdr");
        const auto budget = control.budget();
        budget.check();
        const auto project = load_proof_project(std::filesystem::u8path(argv[2]), control);
        const bool event_project = q3a::lowering::is_event_mask_profile(project.profile_id);
        const auto request_name = query.request;
        const auto response_name = query.response;
        const auto write_clocked_query = [&] {
            if (!event_project) return;
            using q3a::bundle::json_string;
            if (query.property.empty()) {
                std::cout << ",\"request\":" << json_string(request_name)
                          << ",\"response\":" << json_string(response_name)
                          << ",\"request_clock\":" << json_string(request_clock)
                          << ",\"response_clock\":" << json_string(response_clock);
            } else {
                std::cout << ",\"property\":" << json_string(query.property);
            }
            std::cout << ",\"fair_clocks\":[";
            const char* separator = "";
            for (const auto& domain : fair_clocks) {
                std::cout << separator << json_string(domain);
                separator = ",";
            }
            std::cout << ']';
        };
        auto model = [&] {
            if (!event_project) {
                if (!request_clock.empty() || !response_clock.empty() || !fair_clocks.empty())
                    throw std::invalid_argument("liveness clock options require an Event Mask project");
                return lower_project_tir(project);
            }
#ifdef Q3A_ENABLE_DEVELOPMENT_EVENT_MASK
            if (!query.property.empty() && (!query.request.empty() || !query.response.empty() ||
                !request_clock.empty() || !response_clock.empty()))
                throw std::invalid_argument("named Event Mask liveness assertions take their operands and clocks from source");
            if (query.property.empty() && (request_clock.empty() || response_clock.empty()))
                throw std::invalid_argument("Event Mask liveness requires direct request and response signals with both clock domains");
            if (query.justice.size() + fair_clocks.size() > 64)
                throw std::invalid_argument("too many liveness justice conditions");
            auto event = lower_event_project(project, true, [&] { budget.check(); }, std::string_view(query.property));
            auto& transition = event.transition;
            const auto edge_signal = [&](const std::string& name) -> const std::string& {
                const auto found = event.edge_signals.find(name);
                if (found == event.edge_signals.end())
                    throw std::invalid_argument("unknown modeled liveness clock domain '" + name + "'");
                return found->second;
            };
            const auto sample = [&](std::string& name, const std::string& clock, const char* sampled_name) {
                using q3a::lowering::TypedExpression;
                const auto find_signal = [&](std::string_view identifier) {
                    return std::find_if(transition.signals.begin(), transition.signals.end(),
                        [&](const auto& signal) { return signal.name == identifier; });
                };
                const auto signal = find_signal(name);
                if (signal == transition.signals.end() || signal->width != 1)
                    throw std::invalid_argument("liveness predicate must name a one-bit model signal: " + name);
                if (find_signal(sampled_name) != transition.signals.end())
                    throw std::invalid_argument("liveness sampled predicate conflicts with a source signal");
                const auto location = signal->location;
                TypedExpression active{"signal", edge_signal(clock), 1, false, location, {}};
                TypedExpression value{"signal", name, 1, false, location, {}};
                transition.signals.push_back({sampled_name, 1, false, "internal", location});
                transition.combinational_equations.push_back({sampled_name, 1,
                    TypedExpression{"binary", "&&", 1, false, location, {std::move(active), std::move(value)}},
                    location});
                name = sampled_name;
            };
            if (query.property.empty()) {
                sample(query.request, request_clock, "__q3a_liveness_clocked_request");
                sample(query.response, response_clock, "__q3a_liveness_clocked_response");
            }
            for (const auto& domain : fair_clocks) query.justice.push_back(edge_signal(domain));
            return std::move(transition);
#else
            throw std::invalid_argument("Event Mask liveness requires the Event Mask development build option");
#endif
        }();
        q3a::liveness::prepare_source_model(model, query);
        const auto model_hash = q3a::sha256_hex(q3a::lowering::serialize_tir(model));
        const q3a::liveness::EvidenceIdentity identity{model_hash, project.manifest_sha256, q3a::build_info::kBuildId};
        if (symbolic) {
            using q3a::liveness::SymbolicStatus;
            using q3a::bundle::json_string;
            if (reopen) {
                const bool violation = proof_kind == "violation";
                std::optional<q3a::pdr::CheckedCertificate> cert;
                if (!violation) {
                    cert = q3a::liveness::verify_symbolic_certificate(
                        model, query, evidence, proof_kind == "no-violation", budget);
                    if (!cert) return plain("RESOURCE_LIMIT", 1);
                }
                std::optional<q3a::liveness::SavedSymbolicWitness> saved;
                if (!witness.empty())
                    saved = q3a::liveness::reopen_symbolic_witness(witness, identity, model, query,
                                                                 violation, vcd, budget);
                const char* status = saved ? (cert ? "EVIDENCE_REVALIDATED" : "WITNESS_REVALIDATED")
                                           : "PROOF_REVALIDATED";
                std::cout << "{\"schema_version\":1,\"status\":" << json_string(status)
                          << ",\"exit_code\":0,\"engine\":\"pdr\",\"proof_kind\":" << json_string(proof_kind);
                write_clocked_query();
                if (cert)
                    std::cout << ",\"certificate_model_sha256\":" << json_string(cert->model_sha256);
                if (saved) {
                    std::cout << ",\"witness_revalidated\":true,\"witness_sha256\":" << json_string(saved->sha256)
                              << ",\"samples\":" << saved->frames << ",\"loop_start\":" << saved->loop_start;
                    if (!saved->vcd_sha256.empty())
                        std::cout << ",\"vcd_sha256\":" << json_string(saved->vcd_sha256);
                }
                std::cout << "}\n";
                return 0;
            }
            search_metrics.emplace();
            const auto result = q3a::liveness::check_symbolic(model, query, evidence,
                maximum_depth, maximum_queries, probe_frames, budget, *search_metrics);
            if (result.status == SymbolicStatus::Inconclusive) return plain("INCONCLUSIVE", 1);
            if (result.status == SymbolicStatus::ResourceLimit) return plain("RESOURCE_LIMIT", 1);
            const auto status = result.status == SymbolicStatus::Violation ? "VIOLATION" :
                result.status == SymbolicStatus::NoViolation ? "NO_VIOLATION" : "NO_FAIR_EXECUTION";
            const int code = result.status == SymbolicStatus::NoFairExecution ? 1 : 0;
            std::string witness_sha256;
            if (result.lasso && !witness.empty())
                witness_sha256 = q3a::liveness::save_symbolic_witness(witness, identity, model, query,
                    *result.lasso, result.status == SymbolicStatus::Violation, budget);
            std::cout << "{\"schema_version\":1,\"status\":" << json_string(status)
                      << ",\"exit_code\":" << code << ",\"engine\":\"pdr\"";
            write_clocked_query();
            write_search_metrics();
            if (result.certificate)
                std::cout << ",\"proof_kind\":" << json_string(result.status == SymbolicStatus::NoViolation
                                 ? "no-violation" : "no-fair-execution")
                          << ",\"certificate_model_sha256\":" << json_string(result.certificate->model_sha256);
            if (!witness_sha256.empty())
                std::cout << ",\"witness_sha256\":" << json_string(witness_sha256);
            if (result.lasso) {
                std::cout << ",\"loop_start\":" << result.lasso->loop_start
                          << ",\"witness_revalidated\":true,\"frames\":[";
                const char* frame_separator = "";
                for (const auto& frame : result.lasso->frames) {
                    std::cout << frame_separator << '{';
                    const char* signal_separator = "";
                    for (const auto& [name, value] : frame) {
                        std::cout << signal_separator << json_string(name) << ':' << json_string("0x" + value.hex());
                        signal_separator = ",";
                    }
                    std::cout << '}';
                    frame_separator = ",";
                }
                std::cout << ']';
            }
            std::cout << "}\n";
            return code;
        }
        const auto graph = q3a::liveness::build_source_graph(model, query, budget);
        budget.check();
        std::string evidence_hash;
        std::string vcd_hash;
        q3a::liveness::Result result;
        if (reopen) {
            auto checked = q3a::liveness::reopen_evidence(evidence, identity, query, graph.graph, budget);
            result = std::move(checked.result);
            evidence_hash = std::move(checked.sha256);
        } else {
            result = q3a::liveness::search(graph.graph);
            if (!q3a::liveness::validate(graph.graph, result)) return plain("ENGINE_ERROR", 3, "evidence_validation");
            budget.check();
            if (!evidence.empty()) {
                evidence_hash = q3a::liveness::save_evidence(evidence, identity, query, graph.graph, result, budget);
            }
        }
        if (!vcd.empty()) {
            if (!result.lasso) throw std::invalid_argument("liveness waveform export requires a checked loop");
            vcd_hash = q3a::liveness::save_lasso_vcd(vcd, model, graph, *result.lasso, budget);
        } else if (reopen || evidence.empty()) {
            budget.check();
        }
        using q3a::bundle::json_string;
        using q3a::liveness::Status;
        const auto status = result.status == Status::Violation ? "VIOLATION" :
            result.status == Status::NoViolation ? "NO_VIOLATION" : "NO_FAIR_EXECUTION";
        const auto code = result.status == Status::NoFairExecution ? 1 : 0;
        std::cout << "{\"schema_version\":1,\"status\":" << json_string(status)
                  << ",\"exit_code\":" << code << ",\"model_sha256\":" << json_string(model_hash)
                  << ",\"manifest_sha256\":" << json_string(project.manifest_sha256)
                  << ",\"build_id\":" << json_string(q3a::build_info::kBuildId)
                  << ",\"vertices\":" << graph.graph.states.size();
        if (result.status == Status::NoFairExecution) write_profile_stop(std::cout, "liveness", "no_fair_execution");
        if (event_project) {
            write_clocked_query();
        } else if (query.property.empty()) {
            std::cout << ",\"request\":" << json_string(query.request)
                      << ",\"response\":" << json_string(query.response);
        } else {
            std::cout << ",\"property\":" << json_string(query.property);
        }
        std::cout << ",\"justice\":[";
        const char* separator = "";
        for (const auto& name : query.justice) {
            std::cout << separator << json_string(name);
            separator = ",";
        }
        std::cout << "],\"checked_graph_evidence\":true";
        if (!evidence_hash.empty()) {
            std::cout << ",\"evidence_sha256\":" << json_string(evidence_hash)
                      << ",\"evidence_revalidated\":" << (reopen ? "true" : "false");
        }
        if (!vcd_hash.empty()) std::cout << ",\"vcd_sha256\":" << json_string(vcd_hash);
        if (result.lasso) {
            const auto layout = [](const char* label, const auto& signals) {
                std::cout << ",\"" << label << "\":[";
                const char* comma = "";
                for (const auto* signal : signals) {
                    std::cout << comma << "{\"name\":" << json_string(signal->name)
                              << ",\"width\":" << signal->width << '}';
                    comma = ",";
                }
                std::cout << ']';
            };
            layout("state_layout", graph.state_layout);
            layout("input_layout", graph.input_layout);
            std::size_t state_bits = 0;
            for (const auto* signal : graph.state_layout) state_bits += signal->width;
            const bool wide = state_bits > 53; // JSON consumers may decode numbers as binary64.
            if (wide) std::cout << ",\"state_encoding\":\"hex\"";
            std::cout << ",\"loop_start\":" << result.lasso->loop_start << ",\"path\":[";
            separator = "";
            for (const auto vertex : result.lasso->path) {
                const auto& sample = graph.samples[vertex];
                const auto state = graph.packed_state(sample.state_index);
                std::cout << separator << "{\"state\":";
                if (wide) std::cout << json_string("0x" + state.hex());
                else std::cout << state.to_uint64();
                std::cout << ",\"input\":" << sample.packed_input
                          << ",\"waiting\":" << (sample.waiting ? "true" : "false") << '}';
                separator = ",";
            }
            std::cout << ']';
        }
        std::cout << "}\n";
        return code;
    } catch (ProofStop stop) {
        if (stop == ProofStop::ControlError) return plain("ENGINE_ERROR", 3, "control_error");
        return stop == ProofStop::Timeout ? plain("TIMEOUT", 1, "wall_time") : plain("CANCELLED", 1, "cancelled");
    } catch (const q3a::MemoryBudgetExceeded& error) {
        std::cerr << "Q3A_LIVENESS_RESOURCE " << error.what() << '\n';
        return plain("RESOURCE_LIMIT", 1, "memory_budget");
    } catch (const std::bad_alloc&) {
        return plain("RESOURCE_LIMIT", 1, "allocation_failed");
    } catch (const std::exception& error) {
        std::cerr << "Q3A_LIVENESS_ERROR " << error.what() << '\n';
        return plain("REJECTED", 2, "rejected_input", &error);
    }
}
#endif

#ifdef Q3A_ENABLE_DEVELOPMENT_FOUR_STATE
q3a::lowering::TIRModule load_four_state_model(const q3a::ProjectInput& project, bool sampled = false, bool assertions = false) {
    if (project.profile_id != q3a::frontend::kFourStateProfile) {
        throw std::invalid_argument("expected option profile Q3A-FOUR-STATE-DEVELOPMENT");
    }
    const auto units = parse_project_units(project);
    const auto design = q3a::elaboration::elaborate_top(units, project.top_module, project.parameters,
        project.profile_id, project.input_hash);
    q3a::four_state::require_combinational_project(units, design.top, sampled, assertions);
    auto model = q3a::lowering::lower_continuous_assignments(units, design);
    q3a::four_state::prune_unused_undriven_storage(model);
    for (const auto& property : model.properties) q3a::four_state::disable_reset_marker(model, property);
    return model;
}

int development_four_state_model(int argc, const char* const* argv) {
    try {
        if (argc != 3) throw std::invalid_argument("expected one four-state PROJECT");
        const auto project = q3a::SourceManager::load(std::filesystem::u8path(argv[2]));
        const auto model = load_four_state_model(project, true, true);
        std::cout << q3a::lowering::serialize_tir(model) << '\n';
        return 0;
    } catch (const std::bad_alloc&) {
        std::cerr << "Q3A_RESOURCE_LIMIT MEMORY four-state model allocation failed\n";
        return report_profile_status("four_state_model", "RESOURCE_LIMIT", 1, "allocation_failed");
    } catch (const std::exception& error) {
        std::cerr << "Q3A_FOUR_STATE_ERROR " << error.what() << '\n';
        return report_profile_status("four_state_model", "REJECTED", 2, "rejected_input", &error);
    }
}

int development_four_state(int argc, const char* const* argv) {
    try {
        if (argc < 3) throw std::invalid_argument("expected PROJECT [--input NAME BITS ...]");
        q3a::four_state::Frame inputs;
        for (int index = 3; index < argc; index += 3) {
            if (argc - index < 3 || std::string_view(argv[index]) != "--input") {
                throw std::invalid_argument("expected --input NAME BITS");
            }
            if (!inputs.emplace(argv[index + 1], q3a::four_state::Word::parse(argv[index + 2])).second) {
                throw std::invalid_argument("duplicate four-state input");
            }
        }
        const auto project = q3a::SourceManager::load(std::filesystem::u8path(argv[2]));
        const auto model = load_four_state_model(project);
        const auto result = q3a::four_state::evaluate_combinational(model, std::move(inputs));
        using q3a::bundle::json_string;
        std::cout << "{\"schema_version\":1,\"status\":\"EVALUATED\",\"exit_code\":0,\"profile\":"
                  << json_string(project.profile_id) << ",\"manifest_sha256\":" << json_string(project.manifest_sha256)
                  << ",\"model_sha256\":" << json_string(q3a::sha256_hex(q3a::lowering::serialize_tir(model)))
                  << ",\"signals\":{";
        const char* separator = "";
        for (const auto& entry : result) {
            std::cout << separator << json_string(entry.first) << ':' << json_string(entry.second.bits());
            separator = ",";
        }
        std::cout << "}}\n";
        return 0;
    } catch (const std::bad_alloc&) {
        return report_profile_status("four_state_eval", "RESOURCE_LIMIT", 1, "allocation_failed");
    } catch (const std::exception& error) {
        std::cerr << "Q3A_FOUR_STATE_ERROR " << error.what() << '\n';
        return report_profile_status("four_state_eval", "REJECTED", 2, "rejected_input", &error);
    }
}
int development_four_state_proof(int argc, const char* const* argv, bool reopen, bool stimulus_replay = false) {
    const auto plain = [](const char* status, int code, const char* reason = nullptr,
                          const std::exception* error = nullptr) {
        return report_profile_status("four_state_query", status, code, reason, error);
    };
    try {
        const bool assertion = argc > 3 && std::string_view(argv[3]) == "--property";
        const bool assertions_only = stimulus_replay && !assertion;
        const int evidence_index = assertion ? 5 : assertions_only ? 3 : 6;
        if (argc <= evidence_index + 1 ||
            (!assertion && !stimulus_replay && std::string_view(argv[3]) != "--expect") ||
            std::string_view(argv[evidence_index]) != (stimulus_replay ? "--stimulus" : "--evidence-dir") ||
            !*argv[evidence_index + 1]) {
            if (stimulus_replay)
                throw std::invalid_argument("expected PROJECT [--property COVER] --stimulus FILE --steps N");
            throw std::invalid_argument("expected PROJECT --property NAME or --expect OUTPUT BITS, then --evidence-dir DIR");
        }
        ProofCommand control(true);
        control.console_control = install_console_control();
        std::set<std::string_view> seen;
        std::optional<std::size_t> sample;
        std::filesystem::path vcd;
        bool save_counterexample = false;
        bool assume_binary_async_reset = false;
        bool check_assertions = false;
        for (int index = evidence_index + 2; index < argc;) {
            const std::string_view option(argv[index++]);
            if (!seen.insert(option).second) {
                throw std::invalid_argument("repeated four-state control option");
            }
            if (option == "--save-witness" && !reopen && !stimulus_replay) {
                save_counterexample = true;
                continue;
            }
            if (option == "--assume-binary-async-reset") {
                assume_binary_async_reset = true;
                continue;
            }
            if (option == "--check-assertions" && stimulus_replay) {
                check_assertions = true;
                continue;
            }
            if (index == argc) throw std::invalid_argument("missing four-state control option value");
            const auto* value = argv[index++];
            if (option == "--exit-codes" && std::string_view(value) == "distinct" && !reopen && !stimulus_replay) {
                control.distinct_exit_codes = true;
                continue;
            }
            if (option == "--cancel-file" && *value) {
                control.cancel_file = std::filesystem::absolute(std::filesystem::u8path(value));
                continue;
            }
            if (option == "--vcd" && *value) {
                vcd = q3a::bundle::detail::absolute_windows_file_path(std::filesystem::u8path(value));
                continue;
            }
            std::uint64_t limit = 0;
            if (!parse_limit(value, limit)) throw std::invalid_argument("invalid four-state limit");
            if (option == "--steps") {
                if (limit > q3a::four_state::kMaximumSampleIndex)
                    throw std::invalid_argument("four-state sample index exceeds profile limit");
                sample = static_cast<std::size_t>(limit);
                continue;
            }
            if (limit == 0) throw std::invalid_argument("four-state resource limits must be positive");
            if (option == "--timeout-ms" && limit <= 86400000) {
                control.timeout = std::chrono::milliseconds(limit);
            } else if (option == "--memory-mib" && limit <= 65536) {
                control.job_memory_mib = limit;
            } else {
                throw std::invalid_argument("invalid four-state control option");
            }
        }
        const auto memory = control.budget();
        memory.check();
        const q3a::replay::ReplayTiming timing(reopen && vcd.empty());
        const auto started = timing.start();
        const auto project = load_proof_project(std::filesystem::u8path(argv[2]), control);
        if ((assertion || stimulus_replay) && !sample)
            throw std::invalid_argument("four-state properties and stimulus replay require --steps");
        const auto model = load_four_state_model(project, sample.has_value(), assertion || stimulus_replay);
        if (!model.four_state_async_resets.empty() && !assume_binary_async_reset)
            throw std::invalid_argument("four-state asynchronous resets require --assume-binary-async-reset");
        const q3a::four_state::Claim claim{assertions_only ? "" : argv[4],
            assertion || stimulus_replay ? std::nullopt : std::optional{q3a::four_state::Word::parse(argv[5])}, sample};
        const auto model_hash = q3a::sha256_hex(q3a::lowering::serialize_tir(model));
        const auto identity = model_hash + "\n" + project.manifest_sha256 + "\n" + q3a::build_info::kBuildId;
        const auto evidence = q3a::bundle::detail::absolute_windows_file_path(
            std::filesystem::u8path(argv[evidence_index + 1]));
        if (!vcd.empty() && (!vcd.has_filename() || std::filesystem::exists(vcd) ||
            !std::filesystem::is_directory(vcd.parent_path()) ||
            q3a::same_native_path(vcd, evidence))) {
            throw std::invalid_argument("four-state VCD requires an unused file path in an existing directory");
        }
        timing.write(std::cerr, "source_model", timing.elapsed(started));
        if (stimulus_replay) {
            using q3a::bundle::json_string;
            std::vector<q3a::four_state::TraceAssertionResult> assertions;
            const auto cover = assertion ? std::optional<std::string_view>{claim.signal} : std::nullopt;
            const bool explicit_clocks = model.clocks.size() > 1;
            if (explicit_clocks && vcd.empty())
                throw std::invalid_argument("explicit-clock replay requires --vcd FILE");
            const auto result = q3a::four_state::replay_stimulus(model, cover, *sample, evidence, memory,
                check_assertions ? &assertions : nullptr);
            const auto hit = result.match_sample.has_value();
            const auto cover_status = result.assumption_boundary_open ? "TRACE_PENDING_ASSUMPTION" :
                hit ? "TRACE_COVERED" : "TRACE_NO_MATCH";
            const auto failures = std::count_if(assertions.begin(), assertions.end(),
                [](const auto& assertion) { return assertion.first_failure_sample.has_value(); });
            const char* status = cover_status;
            bool accepted = hit && !result.assumption_boundary_open;
            if (explicit_clocks && !cover && !check_assertions) {
                status = "TRACE_REPLAYED";
                accepted = true;
            } else if (assertions_only && !result.assumption_boundary_open) {
                const bool pending = std::any_of(assertions.begin(), assertions.end(),
                    [](const auto& row) { return row.pending_attempts != 0; });
                const bool completed = std::any_of(assertions.begin(), assertions.end(),
                    [](const auto& row) { return row.checked_obligations != 0; });
                status = pending ? "TRACE_ASSERTIONS_PENDING" :
                    completed ? "TRACE_ASSERTIONS_CHECKED" : "TRACE_NO_ASSERTION_OBLIGATIONS";
                accepted = completed && !pending;
            }
            if (failures) status = "TRACE_ASSERTION_FAILURE";
            const auto vcd_hash = vcd.empty() ? std::string{} : q3a::four_state::save_waveform(vcd, model, result, memory);
            const int code = accepted && failures == 0 ? 0 : 1;
            std::cout << "{\"schema_version\":1,\"status\":" << json_string(status)
                      << ",\"exit_code\":" << code << ",\"model_sha256\":" << json_string(model_hash);
            if (code == 1 && failures == 0) {
                const char* reason = result.assumption_boundary_open ? "pending_assumption" :
                    assertions_only ? "pending_or_missing_assertion_obligation" : "no_trace_match";
                write_profile_stop(std::cout, "four_state_replay", reason);
            }
            if (cover) std::cout << ",\"property\":" << json_string(claim.signal);
            std::cout << ",\"steps\":" << *sample
                      << ",\"stimulus_sha256\":" << json_string(result.witness_sha256);
            if (explicit_clocks) std::cout << ",\"step_unit\":\"clock_levels\"";
            else if (model.four_state_mixed_edges()) std::cout << ",\"step_unit\":\"clock_edge\"";
            if (hit) std::cout << ",\"attempt_sample\":" << *result.attempt_sample
                               << ",\"match_sample\":" << *result.match_sample;
            if (result.failure_sample) std::cout << ",\"first_assertion_failure_sample\":" << *result.failure_sample;
            if (!vcd_hash.empty()) std::cout << ",\"vcd_sha256\":" << json_string(vcd_hash);
            if (check_assertions) {
                if (cover) std::cout << ",\"cover_status\":" << json_string(cover_status);
                std::cout << ",\"assertion_failures\":" << failures << ",\"assertions\":[";
                const char* separator = "";
                for (const auto& assertion : assertions) {
                    std::cout << separator << "{\"name\":" << json_string(assertion.name)
                              << ",\"checked_obligations\":" << assertion.checked_obligations
                              << ",\"pending_attempts\":" << assertion.pending_attempts;
                    if (assertion.first_failure_sample)
                        std::cout << ",\"first_failure_sample\":" << *assertion.first_failure_sample;
                    std::cout << '}';
                    separator = ",";
                }
                std::cout << ']';
            }
            std::cout << "}\n";
            return code;
        }
        const auto checked = q3a::four_state::check_exact(model, claim, identity, evidence, memory, reopen,
            save_counterexample, &timing);
        const auto vcd_hash = vcd.empty() || checked.trace.empty() ? std::string{} :
            q3a::four_state::save_waveform(vcd, model, checked, memory);
        using q3a::bundle::json_string;
        using q3a::four_state::ProofOutcome;
        const auto status = checked.outcome == ProofOutcome::Proven ?
            (checked.cover ? "NOT_FOUND_WITHIN_BOUND" : sample ? "BOUNDED_PASS" : "PROVEN") :
            checked.outcome == ProofOutcome::Revalidated ? "REVALIDATED" :
            checked.outcome == ProofOutcome::CoverHit || checked.outcome == ProofOutcome::Counterexample ?
                (checked.assumption_boundary_open ? "WITNESS_PENDING_ASSUMPTION" :
                    checked.cover ? "COVERED" : "COUNTEREXAMPLE") :
            checked.outcome == ProofOutcome::Inconsistent ? "INCONSISTENT" : "UNKNOWN";
        const int default_code = checked.outcome == ProofOutcome::Unknown || checked.outcome == ProofOutcome::Inconsistent ||
            checked.assumption_boundary_open || (checked.cover && checked.outcome == ProofOutcome::Proven) ? 1 : 0;
        const int code = control.distinct_exit_codes && std::string_view(status) == "BOUNDED_PASS"
            ? static_cast<int>(ProofExit::BoundedPass) : default_code;
        std::cout << "{\"schema_version\":1,\"status\":" << json_string(status) << ",\"exit_code\":" << code
                  << ",\"profile\":" << json_string(model.semantic_profile)
                  << ",\"model_sha256\":" << json_string(model_hash)
                  << ",\"proof_model_sha256\":" << json_string(checked.proof_model_sha256)
                  << ",\"query_sha256\":" << json_string(checked.query_sha256);
        if (code == 1) {
            const char* reason = checked.outcome == ProofOutcome::Unknown ? "solver_unknown" :
                checked.outcome == ProofOutcome::Inconsistent ? "infeasible_environment" :
                checked.assumption_boundary_open ? "pending_assumption" : "no_bounded_witness";
            write_profile_stop(std::cout, "four_state_query", reason);
        }
        if (!model.four_state_async_resets.empty()) {
            std::cout << ",\"binary_async_reset_inputs\":[";
            const char* separator = "";
            for (const auto& [reset, active_high] : model.four_state_async_resets) {
                std::cout << separator << json_string(reset);
                separator = ",";
            }
            std::cout << ']';
        }
        if (assertion) {
            std::cout << ",\"property\":" << json_string(claim.signal)
                      << ",\"property_kind\":" << json_string(checked.cover ? "cover" : "assert");
        } else {
            std::cout << ",\"output\":" << json_string(claim.signal)
                      << ",\"expected\":" << json_string(claim.expected->bits());
        }
        if (sample) std::cout << ",\"steps\":" << *sample;
        if (model.clocks.size() > 1) std::cout << ",\"step_unit\":\"clock_levels\"";
        else if (model.four_state_mixed_edges()) std::cout << ",\"step_unit\":\"clock_edge\"";
        if (!vcd_hash.empty()) std::cout << ",\"vcd_sha256\":" << json_string(vcd_hash);
        if (!checked.proof_sha256.empty()) std::cout << ",\"proof_sha256\":" << json_string(checked.proof_sha256);
        if (!checked.witness_sha256.empty()) {
            std::cout << ",\"witness_sha256\":" << json_string(checked.witness_sha256)
                      << ",\"witness_revalidated\":" << (checked.witness_revalidated ? "true" : "false");
        }
        if (checked.outcome == ProofOutcome::Counterexample || checked.outcome == ProofOutcome::CoverHit) {
            if (checked.assumption_boundary_open) std::cout << ",\"assumption_boundary_open\":true";
            const auto write_frame = [&](const q3a::four_state::Frame& frame) {
                std::cout << '{';
                const char* separator = "";
                for (const auto& signal : frame) {
                    std::cout << separator << json_string(signal.first) << ':' << json_string(signal.second.bits());
                    separator = ",";
                }
                std::cout << '}';
            };
            if (checked.attempt_sample) std::cout << ",\"attempt_sample\":" << *checked.attempt_sample;
            if (checked.failure_sample) std::cout << ",\"failure_sample\":" << *checked.failure_sample;
            if (checked.match_sample) std::cout << ",\"match_sample\":" << *checked.match_sample;
            if (checked.antecedent_end_sample) {
                std::cout << ",\"antecedent_end_sample\":" << *checked.antecedent_end_sample;
            }
            std::cout << ",\"source_replayed\":true,\"signals\":";
            const auto witness_sample = checked.match_sample.value_or(
                checked.failure_sample.value_or(checked.trace.size() - 1));
            write_frame(checked.trace.at(witness_sample));
            if (sample) {
                std::cout << ",\"trace\":[";
                const char* separator = "";
                for (const auto& frame : checked.trace) {
                    std::cout << separator;
                    write_frame(frame);
                    separator = ",";
                }
                std::cout << ']';
            }
        }
        std::cout << "}\n";
        return code;
    } catch (ProofStop stop) {
        if (stop == ProofStop::ControlError) return plain("ENGINE_ERROR", 3, "control_error");
        return stop == ProofStop::Timeout ? plain("TIMEOUT", 1, "wall_time") : plain("CANCELLED", 1, "cancelled");
    } catch (const q3a::MemoryBudgetExceeded& error) {
        std::cerr << "Q3A_FOUR_STATE_RESOURCE_LIMIT " << error.what() << '\n';
        return plain("RESOURCE_LIMIT", 1, "memory_budget");
    } catch (const std::bad_alloc&) {
        std::cerr << "Q3A_FOUR_STATE_RESOURCE_LIMIT allocation failed\n";
        return plain("RESOURCE_LIMIT", 1, "allocation_failed");
    } catch (const std::invalid_argument& error) {
        std::cerr << "Q3A_FOUR_STATE_ERROR " << error.what() << '\n';
        return plain("REJECTED", 2, "rejected_input", &error);
    } catch (const std::logic_error& error) {
        std::cerr << "Q3A_FOUR_STATE_ERROR " << error.what() << '\n';
        return plain("ENGINE_ERROR", 3, "engine_error");
    } catch (const std::exception& error) {
        std::cerr << "Q3A_FOUR_STATE_ERROR " << error.what() << '\n';
        return plain("REJECTED", 2, "rejected_input", &error);
    }
}
#endif

void write_product_help(std::ostream& out) {
    out << R"Q3AHELP(Q3AFormal: block-level RTL formal verification
Usage: q3aformal-sourcecheck COMMAND [options]

  --help
  --version
  --preprocess-project PROJECT
  properties PROJECT [--parameter NAME VALUE ...] [--json]
  --parse-project PROJECT [--json]
  --elaborate-project PROJECT [--json]
  coverage PROJECT --engine bmc --frames N --output-dir DIR [--timeout-ms N] [--search canonical|shared|incremental]
           [--memory-mib N]
  coverage PROJECT --engine pdr --max-depth N --output-dir DIR [--timeout-ms N] [--memory-mib N]
    shared is for the product profile; incremental is for Event Mask synthesis.
  coverage-sim PROJECT FILE.vcd [--scope PATH] [--event-vcd]
  bmc-sweep PROJECT --property NAME --frames N [--model cone] [--bundle-dir DIR] [--timeout-ms N] [--memory-mib N] [--exit-codes distinct]
  prove PROJECT [--parameter NAME VALUE ...] [--timeout-ms N] [--exit-codes distinct]
        [--cancel-file PATH] [--run-record PATH]
        [--engine bmc|induction|pdr|auto --property NAME] ENGINE_OPTIONS
  prove-batch PROJECT --plan FILE --output-dir DIR [--cancel-file PATH] [--checkpoint|--resume] [--workers N]
  prove-composition PROJECT --plan FILE --output-dir DIR [--timeout-ms N] [--memory-mib N] [--cancel-file PATH]
  verify-composition PROJECT --plan FILE --evidence-dir DIR [--timeout-ms N] [--memory-mib N] [--cancel-file PATH]
  check-equivalence REFERENCE IMPLEMENTATION --plan FILE --output-dir DIR [--max-depth N]
                    [--timeout-ms N] [--memory-mib N] [--cancel-file PATH]
  verify-equivalence REFERENCE IMPLEMENTATION --plan FILE --evidence-dir DIR
                     [--timeout-ms N] [--memory-mib N] [--cancel-file PATH]
  verify-pdr PROJECT [--parameter NAME VALUE ...] --property NAME
             --evidence-dir DIR [--check-activation]
  --verify-bundle DIR_OR_INTERRUPTION_RECORD [--require-source-model]
  gui BUNDLE [--obligation base|step] [--reset SIGNAL high|low]
      [--group LABEL SIGNAL] ...
  debug BUNDLE [--obligation base|step] [--reset SIGNAL high|low]
        [--group LABEL SIGNAL] ...
  trace import-vcd FILE [--q3a-roundtrip]
  trace view-vcd FILE
  trace window FILE --first N --last N [--signal NAME ...]

Engine options
  bmc        --frames N [--vcd FILE] [--html FILE] [--bundle-dir DIR]
             [--check-activation|--check-endpoint]
  induction  --k N --output-prefix PREFIX [--bundle-dir DIR] [--cache-dir DIR]
  pdr        --evidence-dir DIR [--max-depth N] [--max-queries N] [--bundle-dir DIR]
             [--feasibility-frames N] [--check-activation] [--state-refinement]
  auto       --frames selects BMC; --k or --output-prefix selects induction;
             other proof requests use PDR. Use the selected engine's evidence options.

Version 2 project manifests can supply engine, property and depth defaults.
Version 2 batch plans accept optional max_queries N and feasibility_frames N on PDR jobs.
Version 3 batch plans accept goal activation on BMC and PDR jobs, and goal endpoint on BMC jobs.
BMC and induction accept --trace-all and repeatable --trace-signal NAME
with waveform or bundle output. PDR trace selection requires --bundle-dir. PDR defaults to 10,000 search SAT queries.
The prove and prove-batch commands write JSON to standard output.
Their exit codes are 0 conclusive, 1 incomplete, 2 invalid input or setup,
and 3 engine or evidence error. See the User Guide for legacy commands.
)Q3AHELP";
#ifdef Q3A_ENABLE_DEVELOPMENT_FOUR_STATE
    out << "  dev-lower-four-state PROJECT\n"
           "  dev-eval-four-state PROJECT [--input NAME BITS ...]\n"
           "  dev-replay-four-state PROJECT [--property COVER] --stimulus FILE --steps N [--check-assertions] [--vcd FILE] [--assume-binary-async-reset]\n"
           "  dev-replay-four-state PROJECT --stimulus FILE --steps N --vcd FILE (explicit-clock replay)\n"
           "  dev-prove-four-state PROJECT --expect OUTPUT BITS --evidence-dir DIR [--steps N] [--vcd FILE] [--save-witness] [--assume-binary-async-reset]\n"
           "  dev-verify-four-state PROJECT --expect OUTPUT BITS --evidence-dir DIR [--steps N] [--vcd FILE] [--assume-binary-async-reset]\n"
           "  dev-prove-four-state PROJECT --property NAME --evidence-dir DIR --steps N [--vcd FILE] [--save-witness] [--assume-binary-async-reset]\n"
           "  dev-verify-four-state PROJECT --property NAME --evidence-dir DIR --steps N [--vcd FILE] [--assume-binary-async-reset]\n";
#endif
#ifdef Q3A_ENABLE_DEVELOPMENT_LIVENESS
    out << "Development explicit liveness\n"
           "  dev-check-liveness PROJECT QUERY [--justice SIGNAL ...] [--evidence FILE]\n"
           "  dev-check-liveness PROJECT QUERY --engine pdr --evidence DIRECTORY [--witness FILE] [--max-depth N] [--max-queries N] [--bounded-probe-frames N]\n"
           "  dev-verify-liveness PROJECT QUERY --engine pdr --proof-kind KIND [--evidence DIRECTORY] [--witness FILE] [--vcd FILE]\n"
           "  dev-verify-liveness PROJECT QUERY [--justice SIGNAL ...] --evidence FILE [--vcd FILE]\n"
           "      QUERY is --property NAME or --request SIGNAL --response SIGNAL\n"
#ifdef Q3A_ENABLE_DEVELOPMENT_EVENT_MASK
           "      Event Mask queries take [--fair-clock DOMAIN ...]; direct queries also require --request-clock DOMAIN --response-clock DOMAIN\n"
#endif
           "      [--max-vertices N] [--max-edges N] [--timeout-ms N] [--memory-mib N] [--cancel-file PATH]\n";
#endif
    out << "Event-mask profile Q3A-EVENT-MASK-R18\n"
           "  check-events PROJECT --property NAME --output-dir DIR --frames N [--search incremental]\n"
           "  prove-events PROJECT --property NAME --output-dir DIR [--engine pdr|induction|portfolio] [--k N]\n"
           "  verify-events PROJECT --property NAME --evidence-dir DIR\n"
           "  verify-event-proof PROJECT --property NAME --evidence-dir DIR\n";
#ifdef Q3A_ENABLE_DEVELOPMENT_EVENT_MASK
    out << "Development free-event-mask profile\n"
           "  dev-check-events PROJECT --property NAME --output-dir DIR --frames N [--model cone] [--search incremental]\n"
           "      [--seed-invariant DIR] (incremental assertion BMC) [--exit-codes distinct]\n"
           "      [--cover-input-pattern NAME=LEVELS[,NAME=LEVELS...]] (witness-only restriction)\n"
           "  dev-verify-events PROJECT --property NAME --evidence-dir DIR\n"
           "  dev-export-event-vcd PROJECT --property NAME --evidence-dir DIR\n"
           "  dev-gui-events PROJECT --property NAME --evidence-dir DIR\n"
           "  dev-prove-events PROJECT --property NAME --output-dir DIR [--engine pdr|induction|portfolio] [--k N]\n"
           "      [--state-refinement on] [--max-depth N] [--max-queries N] [--feasibility-frames N] [--seed-invariant DIR] or [--invariant-signal NAME]\n"
           "  dev-verify-event-proof PROJECT --property NAME --evidence-dir DIR [--invariant-signal NAME]\n";
#endif
#ifdef Q3A_ENABLE_DEVELOPMENT_MEMORY
    out << "Development exact-memory profile\n"
           "  dev-prove-memory PROJECT --property NAME --output-dir DIR --max-cells N [--diagnose-range] [--range-trace FILE]\n"
           "  dev-verify-memory PROJECT --property NAME --evidence-dir DIR --max-cells N\n"
           "  dev-verify-memory-range PROJECT --property NAME --trace FILE --max-cells N\n"
           "  dev-gui-memory-range PROJECT --property NAME --trace FILE --max-cells N\n"
           "  Proof and certificate revalidation accept --activation-frames N (0..128).\n";
#endif
}

void write_product_version(std::ostream& out) {
    using q3a::bundle::json_string;
    out << "{\"schema_version\":1,\"tool\":\"q3aformal-sourcecheck\",\"build_id\":"
        << json_string(q3a::build_info::kBuildId)
        << ",\"version\":" << json_string(q3a::build_info::kVersion)
        << ",\"source_commit\":" << (q3a::build_info::kSourceCommit[0]
            ? json_string(q3a::build_info::kSourceCommit) : "null")
        << ",\"source_dirty\":" << q3a::build_info::kSourceDirty
        << ",\"compiler\":" << json_string(q3a::build_info::kCompiler)
        << ",\"build_configuration\":" << json_string(q3a::build_info::kBuildConfiguration)
        << ",\"checker_id\":" << json_string(q3a::checker::kCheckerId)
        << ",\"proof_artifact_schema\":" << q3a::checker::kProofArtifactSchema
        << ",\"pdr_invariant_schema\":" << q3a::pdr::kPropertyConeInvariantSchema << "}\n";
}

} // namespace

static int preprocess_project_command(const std::filesystem::path& path, std::ostream& out) {
    using q3a::bundle::json_string;
    using q3a::frontend::MacroExpansion;
    using q3a::frontend::MacroUse;
    const auto location = [&](const q3a::frontend::SourceLocation& at) {
        out << "{\"file\":" << json_string(at.file) << ",\"line\":" << at.line
            << ",\"column\":" << at.column << ",\"byte_offset\":" << at.byte_offset << '}';
    };
    try {
        std::vector<std::vector<MacroExpansion>> expansion_map;
        const auto project = q3a::SourceManager::load(path, {}, &expansion_map);
        out << "{\"schema_version\":1,\"source_set_sha256\":"
            << json_string(project.input_hash) << ",\"units\":[";
        for (std::size_t index = 0; index < project.sources.size(); ++index) {
            if (index != 0) out << ',';
            const auto& tokens = project.preprocessed_units[index];
            out << "{\"path\":" << json_string(project.sources[index].relative_path) << ",\"tokens\":[";
            const char* separator = "";
            for (const auto& token : tokens) {
                out << separator << "{\"kind\":" << json_string(q3a::frontend::token_kind_name(token.kind))
                    << ",\"text\":" << json_string(token.text) << ",\"leading_space\":" << token.leading_space
                    << ",\"location\":";
                location(token.location);
                out << '}';
                separator = ",";
            }
            out << "],\"expansions\":[";
            separator = "";
            for (const auto& expansion : expansion_map[index]) {
                out << separator << "{\"use\":"
                    << json_string(expansion.use == MacroUse::IncludeOperand ? "include_operand" : "source_tokens")
                    << ",\"invocation\":";
                location(expansion.invocation);
                out << ",\"output_begin\":" << expansion.output_begin
                    << ",\"output_end\":" << expansion.output_end << ",\"steps\":[";
                const char* step_separator = "";
                for (const auto& step : expansion.steps) {
                    out << step_separator << "{\"name\":" << json_string(step.name) << ",\"definition\":";
                    location(step.definition);
                    out << '}';
                    step_separator = ",";
                }
                out << "]}";
                separator = ",";
            }
            out << "]}";
        }
        out << "]}\n";
        return out ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "Q3A_PREPROCESS_ERROR " << error.what() << '\n';
        return 1;
    }
}

static q3a::bundle::DebugOptions parse_debug_options(int argc, char** argv, int from) {
    q3a::bundle::DebugOptions options;
    for (int i = from; i < argc;) {
        const std::string_view option = argv[i++];
        if (option == "--obligation" && i < argc && options.obligation.empty()) {
            options.obligation = argv[i++];
            if (options.obligation != "base" && options.obligation != "step") {
                throw std::invalid_argument("debug obligation requires base or step");
            }
        } else if (option == "--reset" && i + 1 < argc) {
            const std::string signal = argv[i++];
            const std::string level = argv[i++];
            if (signal.empty() || (level != "high" && level != "low") ||
                options.resets.size() == 8 || !options.resets.emplace(signal, level).second) {
                throw std::invalid_argument("debug requires at most eight distinct resets with high or low polarity");
            }
        } else if (option == "--group" && i + 1 < argc) {
            const std::string label = argv[i++];
            const std::string signal = argv[i++];
            if (label.empty() || label.size() > 80 || signal.empty()) {
                throw std::invalid_argument("debug group requires a label and a signal");
            }
            auto& members = options.groups[label];
            if (std::find(members.begin(), members.end(), signal) != members.end()) {
                throw std::invalid_argument("duplicate member in debug group");
            }
            members.push_back(signal);
        } else {
            throw std::invalid_argument("invalid debug option: " + std::string(option));
        }
    }
    return options;
}

static int cli_main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        write_product_help(std::cout);
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--version") {
        write_product_version(std::cout);
        return 0;
    }
#ifdef _WIN32
    std::error_code executable_error;
    gExecutablePath = std::filesystem::absolute(
        std::filesystem::u8path(argv[0]), executable_error);
    if (executable_error) gExecutablePath = std::filesystem::u8path(argv[0]);
#else
    try {
        gExecutablePath = q3a::current_executable_path();
    } catch (const std::exception& error) {
        std::cerr << "Q3A_COMMAND_LINE_ERROR " << error.what() << '\n';
        return 2;
    }
#endif
#ifdef Q3A_ENABLE_DEVELOPMENT_FOUR_STATE
    if (argc >= 2 && std::string_view(argv[1]) == "dev-lower-four-state") return development_four_state_model(argc, argv);
    if (argc >= 2 && std::string_view(argv[1]) == "dev-eval-four-state") return development_four_state(argc, argv);
    if (argc >= 2 && std::string_view(argv[1]) == "dev-prove-four-state") return development_four_state_proof(argc, argv, false);
    if (argc >= 2 && std::string_view(argv[1]) == "dev-replay-four-state") return development_four_state_proof(argc, argv, false, true);
    if (argc >= 2 && std::string_view(argv[1]) == "dev-verify-four-state") return development_four_state_proof(argc, argv, true);
#endif
#ifdef Q3A_ENABLE_DEVELOPMENT_LIVENESS
    if (argc >= 2 && std::string_view(argv[1]) == "dev-check-liveness") return development_liveness(argc, argv, false);
    if (argc >= 2 && std::string_view(argv[1]) == "dev-verify-liveness") return development_liveness(argc, argv, true);
#endif
#ifdef Q3A_ENABLE_DEVELOPMENT_EVENT_MASK
    if (argc >= 2 && std::string_view(argv[1]) == "dev-check-events") return development_events(argc, argv, DevelopmentEventMode::Check);
    if (argc >= 2 && std::string_view(argv[1]) == "dev-export-event-vcd") return development_events(argc, argv, DevelopmentEventMode::ExportVcd);
    if (argc >= 2 && std::string_view(argv[1]) == "dev-gui-events") return development_events(argc, argv, DevelopmentEventMode::Debug);
    if (argc >= 2 && std::string_view(argv[1]) == "dev-verify-events") return development_events(argc, argv, DevelopmentEventMode::Replay);
    if (argc >= 2 && std::string_view(argv[1]) == "dev-prove-events") return development_events(argc, argv, DevelopmentEventMode::Prove);
    if (argc >= 2 && std::string_view(argv[1]) == "dev-verify-event-proof") return development_events(argc, argv, DevelopmentEventMode::VerifyProof);
#endif
    if (argc >= 2 && std::string_view(argv[1]) == "check-events") return development_events(argc, argv, DevelopmentEventMode::Check, std::cout, nullptr, nullptr, nullptr, true);
    if (argc >= 2 && std::string_view(argv[1]) == "verify-events") return development_events(argc, argv, DevelopmentEventMode::Replay, std::cout, nullptr, nullptr, nullptr, true);
    if (argc >= 2 && std::string_view(argv[1]) == "prove-events") return development_events(argc, argv, DevelopmentEventMode::Prove, std::cout, nullptr, nullptr, nullptr, true);
    if (argc >= 2 && std::string_view(argv[1]) == "verify-event-proof") return development_events(argc, argv, DevelopmentEventMode::VerifyProof, std::cout, nullptr, nullptr, nullptr, true);
#ifdef Q3A_ENABLE_DEVELOPMENT_MEMORY
    if (argc >= 2 && std::string_view(argv[1]) == "dev-prove-memory") {
        return development_memory(argc, argv, DevelopmentMemoryMode::Prove);
    }
    if (argc >= 2 && std::string_view(argv[1]) == "dev-verify-memory") {
        return development_memory(argc, argv, DevelopmentMemoryMode::VerifyProof);
    }
    if (argc >= 2 && std::string_view(argv[1]) == "dev-verify-memory-range") {
        return development_memory(argc, argv, DevelopmentMemoryMode::VerifyRange);
    }
    if (argc >= 2 && std::string_view(argv[1]) == "dev-gui-memory-range") {
        return development_memory(argc, argv, DevelopmentMemoryMode::DebugRange);
    }
#endif

    if (argc == 7 && std::string_view(argv[1]) == "--capture-native-workload") {
        const auto started = std::chrono::steady_clock::now();
        try {
            const std::string_view kind = argv[2];
            const std::string_view mode = argv[6];
            if ((kind != "witness" && kind != "synthetic") || (mode != "untimed" && mode != "visible"))
                throw std::invalid_argument("invalid workload role or capture mode");
            auto plan = q3a::WriteLockedInput(std::filesystem::u8path(argv[4]));
            auto& plan_text = plan.stream();
            std::uint64_t span = 0;
            unsigned count = 0;
            std::string signature;
            plan_text >> signature >> span >> count;
            if (signature != "Q3A_WIN32_VIEWPORT_SCHEDULE_1" || count == 0 || count > 32)
                throw std::invalid_argument("invalid native workload schedule");
            q3a::debug::NativeCaptureRequest request{span, {}, std::filesystem::u8path(argv[5]),
                mode == "visible", started};
            std::vector<std::string> names(16);
            for (auto& name : names) plan_text >> name;
            for (unsigned i = 0; i < count; ++i) {
                std::uint64_t first = 0, frame = 0;
                plan_text >> first >> frame;
                request.viewports.emplace_back(first, frame);
            }
            if (!plan_text) throw std::invalid_argument("incomplete native workload schedule");
            std::string surplus;
            if (plan_text >> surplus) throw std::invalid_argument("extra native workload schedule content");

            const auto input = std::filesystem::u8path(argv[3]);
            q3a::bundle::VerifiedDebugSession session;
            std::unique_ptr<q3a::WriteLockedInput> trace;
            if (kind == "witness") {
                q3a::bundle::DebugOptions options;
                options.resets.emplace("rst", "high");
                session = q3a::bundle::open_verified_debug_session(input, options);
                if (session.frame_count != 321 || session.candidate_frame != 320)
                    throw std::invalid_argument("unexpected source-backed workload size");
            } else {
                trace = std::make_unique<q3a::WriteLockedInput>(input);
                session.frame_count = 10001;
                session.view.run.emplace("Result", "Synthetic indexed trace");
                for (unsigned lane = 0; lane < 384; ++lane) {
                    const auto name = "lane_" + std::to_string(1000 + lane).substr(1);
                    session.view.signals.emplace_back(name, 32, false, "trace", q3a::frontend::SourceLocation{});
                }
                session.write_window = [&trace](std::ostream& output, std::uint64_t first, std::uint64_t last,
                                                 const std::vector<std::string>& selected) {
                    trace->rewind();
                    q3a::trace::write_indexed_window(trace->stream(), output, first, last, selected);
                };
            }
            session.view.selected = std::move(names);
            return q3a::debug::capture_native_workload(session, request, std::cout);
        } catch (const std::exception& error) {
            std::cerr << "Q3A_GUI_WORKLOAD_ERROR " << error.what() << '\n';
            return 1;
        }
    }

    if (argc >= 2 && std::string_view(argv[1]) == "--qualify-native-gui-empty") {
        if (argc != 3) {
            std::cerr << "usage: q3aformal-sourcecheck --qualify-native-gui-empty <bundle-directory>\n";
            return 2;
        }
        try {
            return q3a::debug::qualify_native_debug_empty(std::filesystem::u8path(argv[2]));
        } catch (const std::exception& error) {
            std::cerr << "Q3A_NATIVE_DEBUG_EMPTY " << error.what() << '\n';
            return 1;
        }
    }

    if (argc >= 2 && (std::string_view(argv[1]) == "gui" ||
                     std::string_view(argv[1]) == "--qualify-native-gui")) {
        if (std::string_view(argv[1]) == "gui" && argc == 2)
            return q3a::debug::run_native_debug_empty();
        const bool smoke = std::string_view(argv[1]) == "--qualify-native-gui";
        const int options_start = smoke ? 4 : 3;
        if (argc < options_start) {
            std::cerr << "usage: q3aformal-sourcecheck gui | gui <bundle-directory> [--obligation base|step] "
                         "[--reset SIGNAL high|low] [--group LABEL SIGNAL] ...\n";
            return 2;
        }
        try {
            const auto options = parse_debug_options(argc, argv, options_start);
            const auto session = q3a::bundle::open_verified_debug_session(std::filesystem::u8path(argv[2]), options);
            return q3a::debug::run_native_debug(session, smoke ? std::filesystem::u8path(argv[3]) : std::filesystem::path{});
        } catch (const std::invalid_argument& error) {
            std::cerr << "Q3A_NATIVE_DEBUG_INPUT " << error.what() << '\n';
            return 2;
        } catch (const std::exception& error) {
            std::cerr << "Q3A_NATIVE_DEBUG " << error.what() << '\n';
            return 1;
        }
    }

    if (argc >= 2 && std::string_view(argv[1]) == "debug") {
        if (argc < 3) {
            std::cerr << "usage: q3aformal-sourcecheck debug <bundle-directory> [--obligation base|step] "
                         "[--reset SIGNAL high|low] [--group LABEL SIGNAL] ...\n";
            return 2;
        }
        try {
            const auto options = parse_debug_options(argc, argv, 3);
            q3a::bundle::write_verified_debug_page(std::filesystem::u8path(argv[2]),
                options, std::cout);
            return 0;
        } catch (const q3a::bundle::VerificationResourceLimit& error) {
            std::cerr << "Q3A_DEBUG_RESOURCE_LIMIT " << error.what() << '\n';
            return 1;
        } catch (const q3a::MemoryBudgetExceeded& error) {
            std::cerr << "Q3A_DEBUG_RESOURCE_LIMIT " << error.what() << '\n';
            return 1;
        } catch (const std::bad_alloc& error) {
            std::cerr << "Q3A_DEBUG_RESOURCE_LIMIT " << error.what() << '\n';
            return 1;
        } catch (const std::invalid_argument& error) {
            std::cerr << "Q3A_DEBUG_INPUT_ERROR " << error.what() << '\n';
            return 2;
        } catch (const std::exception& error) {
            std::cerr << "Q3A_DEBUG_ERROR " << error.what() << '\n';
            return 3;
        }
    }

    if (argc >= 2 && std::string_view(argv[1]) == "trace") {
        if (argc < 4) {
            std::cerr << "usage: q3aformal-sourcecheck trace import-vcd <file.vcd> [--q3a-roundtrip]\n"
                         "       q3aformal-sourcecheck trace view-vcd <file.vcd>\n"
                         "       q3aformal-sourcecheck trace window <file.q3atrace> --first N --last N [--signal NAME ...]\n";
            return 2;
        }
        try {
            const q3a::MemoryBudget memory;
            memory.check();
            const std::string_view operation = argv[2];
            const auto path = std::filesystem::absolute(std::filesystem::u8path(argv[3]));
            std::ifstream input(q3a::bundle::detail::windows_file_path(path), std::ios::binary);
            if (!input) throw std::invalid_argument("cannot open trace input");
            if (operation == "import-vcd") {
                const bool roundtrip = argc == 5 && std::string_view(argv[4]) == "--q3a-roundtrip";
                if (argc != 4 && !roundtrip) throw std::invalid_argument("invalid VCD import options");
                q3a::trace::import_vcd(input, std::cout, roundtrip, memory);
            } else if (operation == "view-vcd") {
                if (argc != 4) throw std::invalid_argument("invalid VCD viewer options");
                q3a::trace::write_vcd_viewer(input, std::cout, memory);
            } else if (operation == "window") {
                std::uint64_t first = 0;
                std::uint64_t last = 0;
                if (argc < 8 || std::string_view(argv[4]) != "--first" ||
                    std::string_view(argv[6]) != "--last" ||
                    !parse_limit(argv[5], first) || !parse_limit(argv[7], last)) {
                    throw std::invalid_argument("trace window requires --first N --last N");
                }
                std::vector<std::string> signals;
                for (int i = 8; i < argc; i += 2) {
                    if (i + 1 >= argc || std::string_view(argv[i]) != "--signal") {
                        throw std::invalid_argument("trace window expects --signal NAME");
                    }
                    signals.emplace_back(argv[i + 1]);
                }
                q3a::trace::write_indexed_window(input, std::cout, first, last, signals);
            } else {
                throw std::invalid_argument("unknown trace command");
            }
            return 0;
        } catch (const q3a::MemoryBudgetExceeded& error) {
            std::cerr << "Q3A_RESOURCE_LIMIT MEMORY " << error.what() << '\n';
            return 1;
        } catch (const std::bad_alloc& error) {
            std::cerr << "Q3A_RESOURCE_LIMIT MEMORY " << error.what() << '\n';
            return 1;
        } catch (const std::invalid_argument& error) {
            std::cerr << "Q3A_TRACE_INPUT_ERROR " << error.what() << '\n';
            return 2;
        } catch (const std::exception& error) {
            std::cerr << "Q3A_TRACE_ERROR " << error.what() << '\n';
            return 3;
        }
    }

    if (argc >= 2 && std::string(argv[1]) == "--verify-bundle") {
        const bool require_source_model = argc == 4 && std::string(argv[3]) == "--require-source-model";
        if (argc != 3 && !require_source_model) {
            std::cerr << "Q3A_BUNDLE_ERROR usage: --verify-bundle <directory-or-interruption-record>"
                         " [--require-source-model]\n";
            return 2;
        }
        try {
            q3a::bundle::reopen_saved_run(
                std::filesystem::u8path(argv[2]), std::cout, require_source_model);
            return 0;
        } catch (const q3a::bundle::VerificationResourceLimit& error) {
            std::cout << "Q3A_BUNDLE_STATUS UNKNOWN\n";
            std::cerr << "Q3A_BUNDLE_RESOURCE_LIMIT " << error.what() << '\n';
            return 3;
        } catch (const q3a::MemoryBudgetExceeded& error) {
            std::cout << "Q3A_BUNDLE_STATUS UNKNOWN\n";
            std::cerr << "Q3A_BUNDLE_RESOURCE_LIMIT " << error.what() << '\n';
            return 3;
        } catch (const std::bad_alloc& error) {
            std::cout << "Q3A_BUNDLE_STATUS UNKNOWN\n";
            std::cerr << "Q3A_BUNDLE_RESOURCE_LIMIT " << error.what() << '\n';
            return 3;
        } catch (const std::exception& error) {
            std::cerr << "Q3A_BUNDLE_ERROR " << error.what() << '\n';
            return 1;
        }
    }

    if (argc >= 2 && std::string(argv[1]) == "--sat-dimacs") {
        return solve_dimacs_file(argc, argv);
    }

    if (argc >= 2 && std::string(argv[1]) == "--transition-cnf") {
        if (argc != 5 || std::string(argv[3]) != "--frames") {
            std::cerr << "Q3A_TRANSITION_CNF_ERROR usage: --transition-cnf "
                         "<project.q3a> --frames <transition-count>\n";
            return 2;
        }
        std::uint64_t transition_count = 0;
        if (!parse_limit(argv[4], transition_count)) {
            std::cerr << "Q3A_TRANSITION_CNF_ERROR invalid transition count\n";
            return 2;
        }
        try {
            const auto project = q3a::SourceManager::load(
                std::filesystem::u8path(argv[2]));
            return transition_cnf_project(project, transition_count);
        } catch (const std::exception& error) {
            std::cerr << "Q3A_TRANSITION_CNF_ERROR " << error.what() << '\n';
            return 1;
        }
    }

    if (argc >= 2 && std::string_view(argv[1]) == "verify-pdr") {
        return verify_pdr_command(argc, argv);
    }
    if (argc >= 2 && std::string_view(argv[1]) == "prove") {
        return product_prove(argc, argv, std::cout,
            install_console_control());
    }
    if (argc >= 2 && std::string_view(argv[1]) == "coverage-sim") {
        return product_simulation_coverage(argc, argv);
    }
    if (argc >= 3 && std::string_view(argv[1]) == "coverage") {
        return product_coverage(argc, argv);
    }
    if (argc >= 2 && std::string_view(argv[1]) == "bmc-sweep") {
        return product_bmc_sweep(argc, argv);
    }
    if (argc >= 2 && std::string_view(argv[1]) == "prove-batch") {
        return product_batch(argc, argv);
    }
    if (argc >= 2 && std::string_view(argv[1]) == "--batch-worker") {
        return product_batch_worker(argc, argv);
    }
    if (argc >= 2 && (std::string_view(argv[1]) == "prove-composition" ||
                      std::string_view(argv[1]) == "verify-composition")) {
        return product_composition(argc, argv, std::string_view(argv[1]) == "verify-composition");
    }
    if (argc >= 2 && (std::string_view(argv[1]) == "check-equivalence" ||
                      std::string_view(argv[1]) == "verify-equivalence")) {
        return product_equivalence(argc, argv, std::string_view(argv[1]) == "verify-equivalence");
    }
    if (argc >= 2 && (std::string_view(argv[1]) == "--bmc" ||
                      std::string_view(argv[1]) == "--prove-inductive")) {
        ProofCommand command;
        return run_proof_command(argc, argv, command);
    }

    if (argc == 3 && std::string(argv[1]) == "--lex") {
        const std::filesystem::path source_path = std::filesystem::u8path(argv[2]);
        std::ifstream input(source_path, std::ios::binary);
        if (!input) {
            std::cerr << "Q3A_LEX_ERROR cannot open input source\n";
            return 1;
        }
        const std::string source((std::istreambuf_iterator<char>(input)),
                                 std::istreambuf_iterator<char>());
        try {
            const auto display_name = source_path.filename().u8string();
            const auto tokens = q3a::frontend::tokenize(source, display_name);
            for (const auto& token : tokens) {
                std::cout << token.location.line << ':' << token.location.column
                          << ' ' << q3a::frontend::token_kind_name(token.kind)
                          << ' ' << std::quoted(token.text) << '\n';
            }
            return 0;
        } catch (const q3a::frontend::LexError& error) {
            std::cerr << "Q3A_LEX_ERROR " << error.what() << '\n';
            return 1;
        }
    }

    if (argc == 3 && std::string(argv[1]) == "--parse") {
        const std::filesystem::path source_path = std::filesystem::u8path(argv[2]);
        std::ifstream input(source_path, std::ios::binary);
        if (!input) {
            std::cerr << "Q3A_PARSE_ERROR cannot open input source\n";
            return 1;
        }
        const std::string source((std::istreambuf_iterator<char>(input)),
                                 std::istreambuf_iterator<char>());
        return parse_and_report(source, source_path.filename().u8string());
    }

    if (argc == 3 && std::string_view(argv[1]) == "--preprocess-project") {
        return preprocess_project_command(std::filesystem::u8path(argv[2]), std::cout);
    }

    if (argc >= 4 && std::string_view(argv[argc - 1]) == "--json" &&
        (std::string_view(argv[1]) == "--parse-project" || std::string_view(argv[1]) == "--elaborate-project" ||
         std::string_view(argv[1]) == "--lower-project" || std::string_view(argv[1]) == "properties")) {
        return inspect_project_json(argc - 1, argv);
    }

    if (argc == 3 && std::string(argv[1]) == "--parse-project") {
        try {
            const auto project = q3a::SourceManager::load(
                std::filesystem::u8path(argv[2]));
            const auto units = parse_inspection_units(project);
            std::cout << "Q3A_PARSE_PROJECT profile=" << project.profile_id
                      << " input_sha256=" << project.input_hash
                      << " sources=" << project.sources.size() << '\n';
            for (std::size_t index = 0; index < units.size(); ++index) {
                report_syntax(units[index], project.sources[index].relative_path);
            }
            return 0;
        } catch (const q3a::frontend::LexError& error) {
            std::cerr << "Q3A_LEX_ERROR " << error.what() << '\n';
            return 1;
        } catch (const q3a::frontend::ParseError& error) {
            report_parse_diagnostics(error);
            return 1;
        } catch (const std::exception& error) {
            std::cerr << "Q3A_PARSE_ERROR " << error.what() << '\n';
            return 1;
        }
    }

    if (argc == 3 && std::string(argv[1]) == "--elaborate-project") {
        try {
            const auto project = q3a::SourceManager::load(
                std::filesystem::u8path(argv[2]));
            return elaborate_and_report(project);
        } catch (const std::exception& error) {
            std::cerr << "Q3A_ELABORATION_ERROR " << error.what() << '\n';
            return 1;
        }
    }

    if (argc >= 3 && std::string_view(argv[1]) == "properties") {
        try {
            int position = 3;
            const auto overrides = read_parameter_overrides(argc, argv, position);
            if (position != argc) {
                throw std::invalid_argument("expected properties <project.q3a> [--parameter NAME VALUE ...]");
            }
            auto project = q3a::SourceManager::load(std::filesystem::u8path(argv[2]));
            q3a::SourceManager::apply_parameter_overrides(project, overrides);
            write_project_property_inventory(std::cout, project, false);
            return 0;
        } catch (const std::exception& error) {
            std::cerr << "Q3A_PROPERTIES_ERROR " << error.what() << '\n';
            return 2;
        }
    }

    if (argc == 3 && std::string(argv[1]) == "--lower-project") {
        try {
            const auto project = q3a::SourceManager::load(
                std::filesystem::u8path(argv[2]));
            return lower_and_report(project);
        } catch (const std::exception& error) {
            std::cerr << "Q3A_LOWERING_ERROR " << error.what() << '\n';
            return 1;
        }
    }

    if (argc != 2) {
        std::cerr << "usage: q3aformal-sourcecheck <project.q3a> | gui | gui <bundle-directory> | "
                     "debug <bundle-directory> [--obligation base|step] [--reset SIGNAL high|low] [--group LABEL SIGNAL] ... | "
                     "--lex <source.sv> | --parse <source.sv> | "
                     "--preprocess-project <project.q3a> | --parse-project <project.q3a> | "
                     "--elaborate-project <project.q3a> | "
                     "--lower-project <project.q3a> | "
                     "properties <project.q3a> [--parameter NAME VALUE ...] | "
                     "--transition-cnf <project.q3a> --frames <transition-count> | "
                     "--prove-inductive <project.q3a> --property <scalar-assertion> "
                     "[--k <positive-depth>] --output-prefix <path-prefix> "
                     "[--bundle-dir <directory>] [--cache-dir <directory>] [--trace-all] "
                     "[--trace-signal <name> ...] | "
                     "prove-batch <project.q3a> --plan <file> --output-dir <directory> [--cancel-file <path>] | "
                     "--verify-bundle <directory-or-interruption-record> [--require-source-model] | "
                     "--bmc <project.q3a> --property <property-name> "
                     "--frames <transition-count> [--vcd <output.vcd>] "
                     "[--bundle-dir <directory>] [--trace-all] [--trace-signal <name> ...] | "
                     "--sat-dimacs <input.cnf> [--decision-limit N] "
                     "[--propagation-limit N] [--assume LIT ...]\n";
        return 2;
    }

    try {
        const auto project = q3a::SourceManager::load(
            std::filesystem::u8path(argv[1]));

        std::cout << "Q3A_SOURCE_SET 1\n";
        std::cout << "profile " << project.profile_id << '\n';
        std::cout << "top " << project.top_module << '\n';
        std::cout << "input_sha256 " << project.input_hash << '\n';
        for (const auto& parameter : project.parameters) {
            std::cout << "parameter " << parameter.first << ' '
                      << parameter.second << '\n';
        }
        for (const auto& source : project.sources) {
            std::cout << "source " << source.sha256 << ' '
                      << std::quoted(source.relative_path) << '\n';
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Q3A_SOURCE_ERROR " << error.what() << '\n';
        return 1;
    }
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    return q3a::run_utf8_command_line(argc, argv, cli_main);
}

#else
int main(int argc, char** argv) { return cli_main(argc, argv); }
#endif
