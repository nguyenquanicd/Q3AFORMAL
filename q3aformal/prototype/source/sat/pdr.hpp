#pragma once

#include "lowering.hpp"
#include "sat_solver.hpp"
#include "source_manager.hpp"

#include <cstddef>
#include <filesystem>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace q3a::lowering {
struct EventMaskModel;
}

namespace q3a::pdr {

// Literals identify one-based state bit positions in next-state equation order.
using Invariant = std::set<std::vector<sat::Literal>>;
enum class Status { InvariantFound, CounterexampleCandidate, Inconsistent, Unknown, ResourceLimited };
inline constexpr unsigned kPropertyConeInvariantSchema = 3;
inline constexpr std::size_t kMaximumDepth = 128;
inline constexpr std::size_t kDefaultSearchQueries = 10000;

std::string_view event_history_invariant(const lowering::TIRModule& model,
                                         const lowering::TIRProperty& property);

struct Result {
    Status status;
    std::size_t depth;
    Invariant invariant;
    std::size_t search_queries = 0;
    std::size_t search_cnf_builds = 0;
    std::size_t search_state_bits = 0;
    std::size_t full_state_bits = 0;
    std::size_t search_signal_bits = 0;
    std::size_t full_signal_bits = 0;
    std::size_t initial_zero_rejections = 0;
    std::optional<std::size_t> feasible_prefix_bound = std::nullopt;
    const char* limit_reason = nullptr;
    std::size_t abstraction_rounds = 0;
    std::size_t spurious_candidates = 0;
    std::size_t restored_equations = 0;
    std::size_t abstraction_checks = 0;
};

// Violation of the derived assertion is exactly activation of the source
// assertion. The derived model has a different proof identity.
lowering::TIRModule activation_model(const lowering::TIRModule& model, const std::string& property);

struct BoundedCone {
    lowering::TIRModule model;
    std::size_t signal_bits;
    std::size_t full_signal_bits;
    std::unordered_map<std::string, std::vector<bool>> allocation_masks;
};

// Checked signal-level projection. Extra roots identify engine metadata
// consulted outside of the Transition Intermediate Representation properties.
BoundedCone project_bounded_model(const lowering::TIRModule& model, std::string_view property,
                                  const std::vector<std::string_view>& extra_roots = {});
// Consume an already validated source model and move the retained equations.
BoundedCone project_bounded_model(lowering::TIRModule&& model, std::string_view property,
                                  const std::vector<std::string_view>& extra_roots = {});

Result search(const lowering::TIRModule& model, const std::string& property,
              std::size_t maximum_depth, std::size_t maximum_search_queries,
              const MemoryBudget& memory, std::size_t minimum_feasibility_bound = 0);

Result search_with_state_refinement(const lowering::TIRModule& model, const std::string& property,
    std::size_t maximum_depth, std::size_t maximum_search_queries, const MemoryBudget& memory,
    std::size_t minimum_feasibility_bound = 0);

Result search_with_event_state_refinement(const lowering::EventMaskModel& model, const std::string& property,
    std::size_t maximum_depth, std::size_t maximum_search_queries, const MemoryBudget& memory,
    std::size_t minimum_feasibility_bound = 0);

class CertificateIdentityMismatch : public std::runtime_error {
public:
    CertificateIdentityMismatch()
        : std::runtime_error("PDR certificate model or property identity does not match") {}
};
// Rebuild and solve the full initiation, consecution, and safety obligations.
// A bounded checker can use a checked invariant to dismiss violation goals.
bool check_safety_invariant(const lowering::TIRModule& model, const std::string& property,
                           const Invariant& invariant, const MemoryBudget& memory);

inline constexpr const char* kInvariantSeedFile = "invariant-seed.txt";

// Seed clauses are untrusted candidates. Translate by state name and width, then
// check the new model before invoking certificate generation.
std::optional<Invariant> load_invariant_seed(const lowering::TIRModule& model, const std::string& property,
    const std::filesystem::path& certificate_directory, const MemoryBudget& memory);
bool check_invariant_seed(const lowering::TIRModule& model, const std::string& property,
    const Invariant& invariant, const MemoryBudget& memory,
    std::size_t maximum_depth, std::size_t minimum_feasibility_bound);

struct CertificateObligation {
    std::string kind;
    std::string query_sha256;
    std::string proof_sha256;
};

inline constexpr const char* kCertificateRunConfigurationFile = "run-configuration.json";

struct CheckedCertificate {
    std::string model_sha256;
    std::vector<CertificateObligation> obligations;
    std::string run_configuration_sha256;
};

struct CertificateLimit {
    const char* reason = nullptr;
    const char* obligation = nullptr;
    std::string detail;
    CertificateLimit() = default;
    CertificateLimit(const char* why, const char* item, std::string message = {})
        : reason(why), obligation(item), detail(std::move(message)) {}
};

inline constexpr const char* kEventInductionCertificateFile = "event-induction.txt";

enum class EventInductionStatus { Proven, BaseCounterexample, NotInductive, Inconsistent, ResourceLimited };

struct EventInductionResult {
    EventInductionStatus status;
    std::optional<CheckedCertificate> certificate;
    CertificateLimit limit;
    std::optional<std::size_t> counterexample_frame = std::nullopt;
};

EventInductionResult prove_event_induction(const lowering::TIRModule& model, const std::string& property,
    std::size_t k, const std::filesystem::path& directory, const MemoryBudget& memory);

std::optional<CheckedCertificate> verify_event_induction(const lowering::TIRModule& model,
    const std::string& property, const std::filesystem::path& directory, const MemoryBudget& memory);

// A certificate identity is returned only after all checks and publication succeed.
std::optional<CheckedCertificate> certify(const lowering::TIRModule& model, const std::string& property,
             const Invariant& invariant, const std::filesystem::path& directory,
             const MemoryBudget& memory, std::string_view run_configuration = {},
             CertificateLimit* limit = nullptr, std::string_view invariant_signal = {},
             bool speculative = false);

struct CertificateGroupEntry {
    std::string property;
    std::string folder;
    Invariant invariant;
};

// Publish all checked certificates together. Return the property whose
// certificate could not be checked, or nullopt after successful publication.
std::optional<std::string> certify_group(const lowering::TIRModule& model,
    const std::vector<CertificateGroupEntry>& entries, const std::filesystem::path& directory,
    const MemoryBudget& memory);

// Regenerates all three queries and returns the identities of the checked files.
std::optional<CheckedCertificate> verify(const lowering::TIRModule& model, const std::string& property,
            const std::filesystem::path& directory, const MemoryBudget& memory,
            std::string_view invariant_signal = {});

} // namespace q3a::pdr
