#pragma once

#include "fair_cycle.hpp"
#include "../replay/property_replay.hpp"

namespace q3a { class MemoryBudget; }

namespace q3a::liveness {

inline constexpr std::size_t kMaximumVertices = 65536;
inline constexpr std::size_t kMaximumEdges = 1048576;

struct Query {
    std::string property;
    std::string request;
    std::string response;
    std::vector<std::string> justice;
    std::size_t maximum_vertices = kMaximumVertices;
    std::size_t maximum_edges = kMaximumEdges;
};

struct ResolvedQuery {
    lowering::TypedExpression request;
    lowering::TypedExpression response;
    bool nonoverlapped;
    std::vector<std::string> justice;
};

// Add endpoint-monitor state for the selected liveness assertion only.
void prepare_source_model(lowering::TIRModule& model, const Query& query);

ResolvedQuery resolve_query(const lowering::TIRModule& model, const Query& query);

struct Sample {
    std::size_t state_index;
    std::uint64_t packed_input;
    bool waiting;
    bool request;
    bool response;
};

struct SourceGraph {
    Graph graph;
    std::vector<Sample> samples;
    // Interned design states stored in consecutive, least-significant-first words.
    std::size_t state_words = 1;
    std::vector<std::uint64_t> packed_states;
    lowering::PackedValue packed_state(std::size_t index) const;
    // First name occupies the least significant bits.
    std::vector<const lowering::TIRSignal*> state_layout;
    std::vector<const lowering::TIRSignal*> input_layout;
    std::vector<const lowering::TIREquation*> combinational;
};

// References in the returned layout remain valid while the model is alive.
// A named assertion supplies both predicates and its implication alignment.
// Direct signal mode checks the overlapped eventual-response property.
SourceGraph build_source_graph(const lowering::TIRModule& model, const Query& query,
                               const MemoryBudget& budget,
                               std::size_t maximum_candidates = kMaximumEdges);

// The caller initializes the frame dictionary with all model signals.
void reconstruct_sample(const SourceGraph& source, Vertex vertex, replay::Frame& frame);

} // namespace q3a::liveness
