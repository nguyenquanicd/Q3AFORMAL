
q3a::debug::WaveViewport read_native_wave_viewport(const VerifiedDebugSession& session,
    std::uint64_t first, std::uint64_t last, std::uint64_t cursor,
    const std::vector<std::string>& selected) {
    if (first > last || last >= session.frame_count || cursor >= session.frame_count) {
        throw std::invalid_argument("native waveform time range is invalid");
    }
    std::vector<std::string> requested = selected;
    for (const auto& [name, polarity] : session.view.resets) {
        if (std::find(requested.begin(), requested.end(), name) == requested.end()) requested.push_back(name);
    }
    if (requested.empty()) return {first, last, cursor, session.candidate_frame, {}};
    std::ostringstream text;
    session.write_window(text, first, last, requested);
    const auto document = JsonParser(text.str()).parse();
    if (document.at("schema").string() != "Q3A-TRACE-WINDOW-1" ||
        document.at("first").number() != first || document.at("last").number() != last ||
        document.at("candidate_frame").number() != session.candidate_frame) {
        throw std::runtime_error("the trace window identity differs from the session");
    }
    q3a::debug::WaveViewport view{first, last, cursor, session.candidate_frame, {}};
    const auto& signals = document.at("signals").array();
    if (signals.size() != requested.size()) throw std::runtime_error("trace signal selection changed");
    for (std::size_t index = 0; index < signals.size(); ++index) {
        const auto& signal = signals[index];
        const auto& name = signal.at("name").string();
        if (name != requested[index]) throw std::runtime_error("trace signal order changed");
        if (name.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
            throw std::runtime_error("trace name is too long");
        const auto before = static_cast<int>(name.size());
        const auto length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.data(), before, nullptr, 0);
        if (length <= 0) throw std::runtime_error("cannot decode trace signal name");
        std::wstring title(static_cast<std::size_t>(length), L'\0');
        if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.data(), before, title.data(), length) != length)
            throw std::runtime_error("cannot decode trace signal name");
        const auto width = signal.at("width").number();
        if (width == 0 || width > lowering::PackedValue::max_storage_width) throw std::runtime_error("invalid trace signal width");
        q3a::debug::WaveSignal lane{std::move(title), static_cast<unsigned>(width), {}};
        for (const auto& entry : signal.at("changes").array()) {
            const auto& change = entry.array();
            if (change.size() != 2) throw std::runtime_error("invalid trace change pair");
            const auto& encoded = change[1].string();
            if (encoded.size() < 3 || encoded.compare(0, 2, "0x") != 0)
                throw std::runtime_error("invalid trace value");
            const auto value = lowering::PackedValue::parse_unsigned(width,
                std::string_view(encoded).substr(2), 16);
            lane.changes.push_back({change[0].number(), value});
        }
        const auto sampling = session.view.sampling_lanes.find(name);
        if (sampling != session.view.sampling_lanes.end()) {
            if (lane.width != 1) throw std::runtime_error("invalid clock lane width");
            lane.sampled_clock = sampling->second == SamplingLane::EverySample;
            if (!lane.sampled_clock) {
                lane.events.emplace();
                for (std::size_t i = 0; i < lane.changes.size(); ++i) {
                    const auto& change = lane.changes[i];
                    if (!change.value.any()) continue;
                    const auto end = i + 1 < lane.changes.size() ? lane.changes[i + 1].frame - 1 : last;
                    for (auto frame = change.frame; frame <= end; ++frame)
                        lane.events->push_back(frame);
                }
            }
        }
        const auto reset = session.view.resets.find(name);
        if (reset != session.view.resets.end()) {
            q3a::debug::append_asserted_reset_ranges(view, lane, reset->second == "high");
        }
        if (index < selected.size()) view.signals.push_back(std::move(lane));
    }
    return view;
}

std::optional<std::uint64_t> find_native_wave_change(const VerifiedDebugSession& session,
    const std::string& name, std::uint64_t cursor, bool forward) {
    if (cursor >= session.frame_count)
        throw std::invalid_argument("native waveform cursor is outside the trace");
    const auto sampling = session.view.sampling_lanes.find(name);
    if (sampling == session.view.sampling_lanes.end())
        return session.find_transition(name, cursor, forward);
    if (forward ? cursor == session.frame_count - 1 : cursor == 0)
        return std::nullopt;

    const auto adjacent = forward ? cursor + 1 : cursor - 1;
    if (sampling->second == SamplingLane::EverySample) return adjacent;
    const auto window = read_native_wave_viewport(session, adjacent, adjacent, adjacent, {name});
    if (!window.signals.front().events->empty()) return adjacent;

    // The adjacent sample is idle. The next change enters a high run
    // or, when moving back, leaves one at the previous sample.
    const auto boundary = session.find_transition(name, forward ? adjacent : cursor, forward);
    if (!boundary || (!forward && *boundary == 0)) return std::nullopt;
    return forward ? *boundary : *boundary - 1;
}


