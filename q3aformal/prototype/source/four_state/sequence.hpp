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

    std::size_t size() const { return (frames_.size() + stride_ - 1 - offset_) / stride_; }
    std::size_t frame_index(std::size_t sample) const { return sample * stride_ + offset_; }
    const Frame& operator[](std::size_t sample) const { return frame(frame_index(sample)); }
    const Frame& frame(std::size_t index) const { return frames_.at(index); }

private:
    const std::vector<Frame>& frames_;
    std::size_t stride_;
    std::size_t offset_;
};

// Independently match the original automaton by advancing its per-term frontier.
std::vector<bool> matched_ends(const lowering::TIRSequence& sequence,
                               const SampledTrace& trace, std::size_t start,
                               const MemoryBudget& budget);

} // namespace q3a::four_state
