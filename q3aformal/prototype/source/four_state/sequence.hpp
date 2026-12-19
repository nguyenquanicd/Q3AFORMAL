#pragma once

#include "source.hpp"

namespace q3a { class MemoryBudget; }

namespace q3a::four_state {

struct TermSample {
    std::size_t term;
    std::size_t offset;
};

struct SequenceExpansion {
    std::vector<std::vector<TermSample>> paths;
    std::size_t horizon;
};

SequenceExpansion expand_sequence(const lowering::TIRSequence& sequence,
                                  std::size_t last_sample, const MemoryBudget& budget);

class SampledTrace {
public:
    SampledTrace(const std::vector<Frame>& frames, bool mixed = false, bool falling = false)
        : frames_(frames), stride_(mixed ? 2 : 1), offset_(mixed && falling ? 1 : 0) {}

    SampledTrace(const std::vector<Frame>& pre_edge_frames, const std::vector<Frame>& post_edge_frames,
                 const std::string& clock, bool falling);

    std::size_t size() const {
        if (edge_indices_) return edge_indices_->size();
        return (frames_.size() + stride_ - 1 - offset_) / stride_;
    }
    std::size_t frame_index(std::size_t sample) const {
        return edge_indices_ ? edge_indices_->at(sample) : sample * stride_ + offset_;
    }
    const Frame& operator[](std::size_t sample) const { return frame(frame_index(sample)); }
    const Frame& frame(std::size_t index) const { return frames_.at(index); }
    const Frame* post_edge_frame(std::size_t index) const {
        return post_edge_frames_ ? &post_edge_frames_->at(index) : nullptr;
    }

private:
    const std::vector<Frame>& frames_;
    std::size_t stride_ = 1;
    std::size_t offset_ = 0;
    std::optional<std::vector<std::size_t>> edge_indices_;
    const std::vector<Frame>* post_edge_frames_ = nullptr;
};

// Independently match the original automaton by advancing its per-term frontier.
std::vector<bool> matched_ends(const lowering::TIRSequence& sequence,
                               const SampledTrace& trace, std::size_t start,
                               const MemoryBudget& budget);

} // namespace q3a::four_state
