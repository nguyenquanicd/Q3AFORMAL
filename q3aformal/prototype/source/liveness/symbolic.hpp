#pragma once

#include "source_graph.hpp"
#include "../sat/pdr.hpp"

namespace q3a::liveness {

struct SymbolicLasso {
    std::vector<replay::Frame> frames;
    std::size_t loop_start;
};

// Returns the pre-sample obligation state for waveform annotation.
std::vector<bool> validate_symbolic_lasso(const lowering::TIRModule& source, const ResolvedQuery& query,
    const replay::FrameView& frames, std::size_t start, bool unsafe_loop, const MemoryBudget& memory);

enum class SymbolicStatus { Violation, NoViolation, NoFairExecution, Inconclusive, ResourceLimit };

struct SymbolicResult {
    SymbolicStatus status = SymbolicStatus::Inconclusive;
    std::optional<SymbolicLasso> lasso;
    std::optional<pdr::CheckedCertificate> certificate;
};

inline constexpr std::size_t kDefaultLassoProbeFrames = 16;
inline constexpr std::size_t kMaximumLassoProbeFrames = 32;
inline constexpr std::size_t kMaximumSymbolicLassoFrames = 2049;

struct SymbolicSearchMetrics {
    std::size_t probe_frames = 0;
    std::size_t probe_attempts = 0;
    std::size_t probe_hits = 0;
    std::size_t graph_probe_vertices = 0;
    std::size_t graph_invariant_clauses = 0;
    std::size_t pdr_queries = 0;
    std::size_t pdr_cnf_builds = 0;
    std::uint64_t reduction_us = 0;
    std::uint64_t bounded_encoding_us = 0;
    std::uint64_t bounded_search_us = 0;
    std::uint64_t graph_probe_us = 0;
    std::uint64_t pdr_search_us = 0;
    std::uint64_t replay_us = 0;
    std::uint64_t certificate_us = 0;
};

SymbolicResult check_symbolic(const lowering::TIRModule& source, const Query& query,
    const std::filesystem::path& evidence, std::size_t maximum_depth, std::size_t maximum_queries,
    std::size_t probe_frames, const MemoryBudget& memory, SymbolicSearchMetrics& metrics);

std::optional<pdr::CheckedCertificate> verify_symbolic_certificate(const lowering::TIRModule& source,
    const Query& query, const std::filesystem::path& evidence, bool exclude_violation, const MemoryBudget& memory);

} // namespace q3a::liveness
