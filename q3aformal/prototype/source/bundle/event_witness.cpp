#include "event_witness.hpp"
#include "indexed_trace.hpp"
#include "run_bundle.hpp"
#include "../source_manager/platform_support.hpp"

#include <algorithm>
#include <array>
#include <istream>
#include <iomanip>
#include <ostream>
#include <sstream>
#include <stdexcept>

namespace q3a::trace {
namespace {

class ScheduleMatch final : public std::streambuf {
public:
    explicit ScheduleMatch(std::istream& input) : input_(input) {}

private:
    std::streamsize xsputn(const char* bytes, std::streamsize count) override {
        std::array<char, 256> buffer{};
        for (std::streamsize offset = 0; offset < count;) {
            const auto length = std::min<std::streamsize>(count - offset, buffer.size());
            if (!input_.read(buffer.data(), length) ||
                traits_type::compare(bytes + offset, buffer.data(), static_cast<std::size_t>(length)) != 0) {
                throw std::invalid_argument("event schedule differs from source replay");
            }
            offset += length;
        }
        return count;
    }

    int_type overflow(int_type byte) override {
        if (traits_type::eq_int_type(byte, traits_type::eof())) return traits_type::not_eof(byte);
        const auto value = traits_type::to_char_type(byte);
        xsputn(&value, 1);
        return byte;
    }

    std::istream& input_;
};

const lowering::TIRProperty& find_property(const lowering::EventMaskModel& model, const std::string& name) {
    const auto& properties = model.transition.properties;
    const auto found = std::find_if(properties.begin(), properties.end(),
        [&](const auto& property) { return property.name == name; });
    if (!lowering::is_event_mask_profile(model.transition.semantic_profile) ||
        found == properties.end() || model.property_domains.count(name) != 1 ||
        (found->kind != "assert" && found->kind != "cover")) {
        throw std::invalid_argument("event witness requires a source-bound assertion or cover");
    }
    return *found;
}

void check_replay(const lowering::EventMaskModel& model, const lowering::TIRProperty& property,
                  const replay::FrameView& frames, std::size_t candidate) {
    const auto checked = property.kind == "cover"
        ? replay::validate_bounded_cover_view(model.transition, frames, property.name, candidate)
        : replay::validate_bounded_counterexample_view(model.transition, frames, property.name, candidate);
    if (!checked.validated) throw std::invalid_argument("event witness replay rejected: " + checked.message);
}

void write_bindings(std::ostream& output, const lowering::EventMaskModel& model) {
    if (frontend::is_event_mask_synthesis_profile(model.transition.semantic_profile)) {
        output << "profile " << model.transition.semantic_profile << '\n';
    }
    for (const auto& [input, value] : model.fixed_inputs)
        output << "constant " << std::quoted(input) << ' ' << (value ? '1' : '0') << '\n';
    for (const auto& memory : model.abstract_memories)
        output << "abstract_memory " << std::quoted(memory) << " unconstrained_per_read\n";
    for (const auto& [clock, signal] : model.edge_signals) {
        output << "domain " << std::quoted(clock) << ' ' << std::quoted(signal) << '\n';
    }
    for (const auto& [clock, history] : model.clock_history) {
        output << "clock_level " << std::quoted(clock) << ' ' << std::quoted(history) << '\n';
    }
    for (const auto& range : model.undriven_packed) {
        output << "undriven_packed " << std::quoted(range.signal) << ' ' << range.offset
               << ' ' << range.width << ' ' << std::quoted(range.input) << '\n';
    }
    for (const auto& [signal, clock] : model.state_domains) {
        output << "state " << std::quoted(signal) << ' ' << std::quoted(clock) << '\n';
    }
    for (const auto& [signal, controls] : model.async_resets) {
        for (const auto& reset : controls) {
            output << "reset " << std::quoted(signal) << ' ' << std::quoted(reset.signal)
                   << (reset.active_high ? " posedge\n" : " negedge\n");
        }
    }
    for (const auto& initial : model.transition.initial_values) {
        output << "initial " << std::quoted(initial.signal) << ' '
               << "0x" << initial.value.hex() << '\n';
    }
    for (const auto& [property, clock] : model.property_domains) {
        output << "check " << std::quoted(property) << ' ' << std::quoted(clock) << '\n';
    }
}

EventWitnessLocation write_schedule(std::ostream& output, const lowering::EventMaskModel& model,
    const lowering::TIRProperty& property, std::size_t frame_count, const TraceValueReader& read,
    std::size_t candidate, const replay::Frame& candidate_values,
    const MemoryBudget& memory, EventCursorSamples* samples = nullptr,
    std::istream* verification_input = nullptr) {
    const auto identity_for = [&](std::string_view encoding) {
        return sha256_generated([&](auto& identity) {
            lowering::write_tir(identity, model.transition, encoding);
            identity.put('\n');
            write_bindings(identity, model);
        });
    };
    const auto model_identity = identity_for(model.transition.cnf_encoding);
    const auto& target_domain = model.property_domains.at(property.name);
    EventWitnessLocation result{candidate, target_domain, 0, frame_count, false, {}};
    if (const auto* cross = bundle::find_coverage_cross(model.transition, property.name)) {
        std::ostringstream attribution;
        attribution.exceptions(std::ios::badbit | std::ios::failbit);
        bundle::write_cross_witness(attribution, model.transition, *cross, candidate_values, property.name, candidate);
        result.cross_attribution = attribution.str();
        result.cross_attribution.pop_back();  // The shared writer ends the JSON with a newline.
    }
    for (const auto& check : model.transition.properties) {
        if (check.kind != "assume") continue;
        const auto pending = model.pending_at_boundary.find(check.name);
        if (pending != model.pending_at_boundary.end() && read(frame_count - 1, pending->second) != 0) {
            result.open_assumption = true;
            break;
        }
    }
    const auto legacy_version = model.transition.initial_values.empty() ? 1 : 2;
    const auto version = result.cross_attribution.empty() ? legacy_version : 3;
    bool write_attribution = version == 3;
    if (verification_input) {
        constexpr std::string_view prefix = "Q3AFORMAL_EVENT_SCHEDULE ";
        std::array<char, prefix.size() + 2> header{};
        if (!verification_input->read(header.data(), header.size()) ||
            std::string_view(header.data(), prefix.size()) != prefix || header.back() != '\n' ||
            (header[prefix.size()] != '0' + version && header[prefix.size()] != '0' + legacy_version)) {
            throw std::invalid_argument("unsupported event schedule schema for this source property");
        }
        write_attribution = header[prefix.size()] == '3';
    } else {
        output << "Q3AFORMAL_EVENT_SCHEDULE " << version << '\n';
    }
    output << "model_sha256 ";
    if (verification_input) {
        std::array<char, 64> digest{};
        if (!verification_input->read(digest.data(), digest.size())) {
            throw std::invalid_argument("event schedule is missing its model identity");
        }
        const std::string supplied(digest.data(), digest.size());
        bool matches = supplied == model_identity;
        if (!matches && model.transition.cnf_encoding.empty()) {
            // The development commands can select these encodings after
            // lowering. Recreate only those identities; all frames and the
            // remainder of the schedule still require exact source replay.
            for (const auto* encoding : {"compact-v1", "compact-v6", "compact-v7", "compact-v8"}) {
                if (matches) break;
                matches = supplied == identity_for(encoding);
            }
        }
        if (!matches) throw std::invalid_argument("event schedule model identity differs from source replay");
    } else {
        output << model_identity;
    }
    output << "\nproperty " << std::quoted(property.name) << "\nkind " << property.kind
           << "\nframes " << std::to_string(frame_count) << "\ncandidate " << std::to_string(candidate) << '\n';
    write_bindings(output, model);
    if (samples) for (const auto& domain : model.edge_signals) samples->try_emplace(domain.first);
    std::vector<std::uint64_t> next_sample(model.edge_signals.size());
    // A multi-stage or asynchronously rejected assertion can fail outside
    // its source clock. Its witness time is the global step.
    const bool global_verdict = target_domain == lowering::kGlobalEventStep;
    bool sampled_candidate = global_verdict;
    if (global_verdict) result.domain_sample = candidate;
    for (std::size_t step = 0; step < frame_count; ++step) {
        memory.check();
        output << "step " << std::to_string(step);
        std::size_t i = 0;
        for (const auto& [domain, signal] : model.edge_signals) {
            const auto edge = read(step, signal);
            if (!edge.fits(1)) throw std::invalid_argument("event mask value is outside the Boolean model");
            if (edge == 1) {
                const auto sample = next_sample[i]++;
                if (samples) samples->at(domain).push_back(step);
                output << ' ' << std::to_string(sample);
                if (step == candidate && domain == target_domain) {
                    result.domain_sample = sample;
                    sampled_candidate = true;
                }
            } else {
                output << " -";
            }
            ++i;
        }
        output << '\n';
    }
    if (!sampled_candidate) throw std::invalid_argument("candidate step has no edge in its source domain");
    if (write_attribution) output << "cross_attribution " << result.cross_attribution << '\n';
    if (!output) throw std::runtime_error("failed to write event schedule");
    return result;
}

} // namespace

EventWitnessLocation write_event_witness(std::ostream& indexed, std::ostream& schedule,
    const lowering::EventMaskModel& model, const std::string& name,
    const std::vector<replay::Frame>& frames, std::size_t candidate, const MemoryBudget& memory) {
    const replay::FrameView view(frames.size(), [&](std::size_t frame) -> const replay::Frame& {
        memory.check();
        return frames.at(frame);
    });
    return write_event_witness(indexed, schedule, model, name, view,
        [&](std::size_t frame, const std::string& signal) { return frames.at(frame).at(signal); },
        candidate, memory);
}

EventWitnessLocation write_event_witness(std::ostream& indexed, std::ostream& schedule,
    const lowering::EventMaskModel& model, const std::string& name,
    const replay::FrameView& frames, const TraceValueReader& read,
    std::size_t candidate, const MemoryBudget& memory) {
    const auto& property = find_property(model, name);
    memory.check();
    check_replay(model, property, frames, candidate);
    write_indexed_trace(indexed, model.transition, frames.size(), read, name, candidate);
    return write_schedule(schedule, model, property, frames.size(), read, candidate, frames[candidate], memory);
}

EventWitnessLocation verify_event_witness(std::istream& indexed, std::istream& schedule,
    const lowering::EventMaskModel& model, const std::string& name, const MemoryBudget& memory,
    EventCursorSamples* samples,
    const std::function<void(const replay::FrameView&, std::size_t)>& on_verified) {
    const auto& property = find_property(model, name);
    EventWitnessLocation result;
    EventCursorSamples validated;
    visit_indexed_witness(indexed, model.transition, name, std::nullopt,
        [&](std::uint64_t bytes) { memory.check(bytes); },
        [&](const replay::FrameView& frames, std::size_t candidate) {
            check_replay(model, property, frames, candidate);
            ScheduleMatch match(schedule);
            std::ostream expected(&match);
            expected.exceptions(std::ios::badbit | std::ios::failbit);
            result = write_schedule(expected, model, property, frames.size(),
                [&](std::size_t frame, const std::string& signal) { return frames[frame].at(signal); },
                candidate, frames[candidate], memory, samples ? &validated : nullptr, &schedule);
            if (schedule.peek() != std::istream::traits_type::eof() || schedule.bad()) {
                throw std::invalid_argument("event schedule has unexpected trailing data");
            }
            if (on_verified) on_verified(frames, candidate);
        });
    if (samples) *samples = std::move(validated);
    return result;
}

} // namespace q3a::trace
