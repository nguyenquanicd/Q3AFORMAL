//! Geometry and navigation for a bounded view of digital waveform changes.

use crate::session::{DebugSessionState, Radix};
use q3aformal_waveform::{IndexedTrace, VcdTrace};
use std::io::{self, Read, Seek};
use std::sync::Arc;

const MAX_TRACKS: usize = 8;
const DEFAULT_SAMPLES: usize = 32;
const MAX_SAMPLES: usize = 128;
const MAX_SESSION_MARKERS: usize = 128;
const MAX_SESSION_SIGNALS: usize = 16;

pub struct Waveform {
    timeline: Timeline,
    pub timescale: String,
    pub tracks: Vec<Track>,
    pub omitted_tracks: usize,
    start: usize,
    samples: usize,
    session: Option<SessionDisplay>,
}

struct SessionDisplay {
    cursor: u64,
    markers: Vec<u64>,
    signal_ids: Vec<usize>,
    radix: Radix,
}

pub struct Track {
    pub name: String,
    changes: Vec<Change>,
    indexed: bool,
}

trait TraceInput: Read + Seek {}
impl<T: Read + Seek> TraceInput for T {}

enum Timeline {
    Vcd(Vec<u64>),
    Indexed(IndexedTrace<Box<dyn TraceInput>>),
}

struct Change {
    timestamp: u64,
    bits: Arc<str>,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum Level {
    Low,
    High,
    Unknown,
    HighImpedance,
    Bus,
}

pub struct Segment<'a> {
    pub start: i32,
    pub end: i32,
    pub bits: &'a str,
    indexed: bool,
}

impl Segment<'_> {
    pub fn level(&self) -> Level {
        if self.indexed {
            return Level::Bus;
        }
        match self.bits {
            "0" => Level::Low,
            "1" => Level::High,
            "" => Level::Unknown,
            bits if bits.bytes().all(|bit| bit == b'z') => Level::HighImpedance,
            bits if bits.bytes().any(|bit| bit == b'x') => Level::Unknown,
            _ => Level::Bus,
        }
    }
}

#[derive(Clone, Copy)]
pub struct Viewport {
    start: u64,
    end: u64,
}

impl Viewport {
    pub fn ticks(self) -> [u64; 3] {
        [
            self.start,
            self.start + (self.end - self.start) / 2,
            self.end,
        ]
    }

    pub fn x(self, timestamp: u64, width: i32) -> i32 {
        let elapsed = timestamp.clamp(self.start, self.end) - self.start;
        let duration = (self.end - self.start).max(1);
        ((elapsed as u128 * width.max(0) as u128) / duration as u128) as i32
    }

    pub fn contains(self, timestamp: u64) -> bool {
        self.start <= timestamp && timestamp < self.end
    }
}

#[derive(Clone, Copy)]
pub enum Navigation {
    Earlier,
    Later,
    ZoomIn,
    ZoomOut,
}

#[cfg(any(windows, test))]
#[derive(Clone)]
pub(crate) enum SessionAction {
    Cursor(u64),
    Witness,
    ToggleMarker,
    NextMarker,
    CycleRadix,
    SelectSignals(Vec<String>),
}

impl Waveform {
    pub fn from_vcd(trace: &VcdTrace) -> Option<Self> {
        let mut tracks = trace
            .signals
            .iter()
            .take(MAX_TRACKS)
            .map(|signal| Track {
                name: signal
                    .scope
                    .iter()
                    .map(String::as_str)
                    .chain([signal.name.as_str()])
                    .collect::<Vec<_>>()
                    .join("."),
                changes: Vec::new(),
                indexed: false,
            })
            .collect::<Vec<_>>();
        if tracks.is_empty() || trace.samples.is_empty() {
            return None;
        }
        let mut timestamps = Vec::with_capacity(trace.samples.len());
        for sample in &trace.samples {
            if timestamps
                .last()
                .is_some_and(|previous| *previous > sample.timestamp)
            {
                return None;
            }
            if timestamps.last() != Some(&sample.timestamp) {
                timestamps.push(sample.timestamp);
            }
            for change in &sample.changes {
                let Some(track) = tracks.get_mut(change.signal) else {
                    continue;
                };
                if let Some(last) = track.changes.last_mut()
                    && last.timestamp == sample.timestamp
                {
                    last.bits = Arc::clone(&change.bits);
                } else {
                    track.changes.push(Change {
                        timestamp: sample.timestamp,
                        bits: Arc::clone(&change.bits),
                    });
                }
            }
        }
        Some(Self {
            omitted_tracks: trace.signals.len() - tracks.len(),
            timeline: Timeline::Vcd(timestamps),
            timescale: trace.timescale.clone(),
            tracks,
            start: 0,
            samples: DEFAULT_SAMPLES,
            session: None,
        })
    }

    pub fn from_indexed(input: impl Read + Seek + 'static) -> io::Result<Self> {
        let input: Box<dyn TraceInput> = Box::new(input);
        let mut trace = IndexedTrace::new(input)?;
        let signal_ids = (0..trace.signals().len().min(MAX_TRACKS)).collect::<Vec<_>>();
        let tracks = indexed_tracks(&mut trace, 0, DEFAULT_SAMPLES, &signal_ids, Radix::Hex)?;
        Ok(Self {
            omitted_tracks: trace.signals().len() - tracks.len(),
            timeline: Timeline::Indexed(trace),
            timescale: "Frame".to_owned(),
            tracks,
            start: 0,
            samples: DEFAULT_SAMPLES,
            session: None,
        })
    }

    pub fn indexed_identity(&self) -> Option<(&str, u64, u64)> {
        if let Timeline::Indexed(trace) = &self.timeline {
            Some((
                trace.property(),
                trace.frame_count(),
                trace.candidate_frame(),
            ))
        } else {
            None
        }
    }

    pub fn indexed_signal_names(&self) -> impl Iterator<Item = &str> {
        let signals = match &self.timeline {
            Timeline::Indexed(trace) => trace.signals(),
            Timeline::Vcd(_) => &[],
        };
        signals.iter().map(|signal| signal.name.as_str())
    }

    pub fn session_cursor(&self) -> Option<u64> {
        self.session.as_ref().map(|session| session.cursor)
    }

    pub fn session_markers(&self) -> &[u64] {
        self.session
            .as_ref()
            .map_or(&[], |session| &session.markers)
    }

    #[cfg(any(windows, test))]
    pub(crate) fn session_radix(&self) -> Option<Radix> {
        self.session.as_ref().map(|session| session.radix)
    }

    #[cfg(any(windows, test))]
    pub(crate) fn session_action(&mut self, action: SessionAction) -> io::Result<()> {
        let (Some(session), Timeline::Indexed(trace)) = (&mut self.session, &mut self.timeline)
        else {
            return Ok(());
        };
        let frames = trace.frame_count();
        let mut cursor = session.cursor;
        let mut radix = session.radix;
        let mut start = self.start;
        match action {
            SessionAction::Cursor(frame) => {
                let end = (start + self.samples).min(frames as usize);
                if frame < start as u64 || frame >= end as u64 {
                    return Err(io::Error::new(
                        io::ErrorKind::InvalidInput,
                        "cursor frame is outside the displayed viewport",
                    ));
                }
                session.cursor = frame;
                return Ok(());
            }
            SessionAction::ToggleMarker => {
                if let Some(index) = session.markers.iter().position(|&frame| frame == cursor) {
                    session.markers.remove(index);
                } else if session.markers.len() < MAX_SESSION_MARKERS {
                    session.markers.push(cursor);
                } else {
                    return Err(io::Error::other(
                        "debug session has reached the marker limit",
                    ));
                }
                return Ok(());
            }
            SessionAction::Witness | SessionAction::NextMarker => {
                cursor = if matches!(action, SessionAction::Witness) {
                    trace.candidate_frame()
                } else if let Some(frame) = session
                    .markers
                    .iter()
                    .min_by_key(|&&frame| (frame <= cursor, frame))
                {
                    *frame
                } else {
                    return Ok(());
                };
                start = centered_start(cursor, self.samples, frames);
            }
            SessionAction::CycleRadix => {
                radix = match radix {
                    Radix::Hex => Radix::Binary,
                    Radix::Binary => Radix::Unsigned,
                    Radix::Unsigned => Radix::Hex,
                };
            }
            SessionAction::SelectSignals(names) => {
                let signal_ids = resolve_session_signals(trace, &names)?;
                if signal_ids != session.signal_ids {
                    self.tracks = indexed_tracks(trace, start, self.samples, &signal_ids, radix)?;
                    self.omitted_tracks = trace.signals().len() - self.tracks.len();
                    session.signal_ids = signal_ids;
                }
                return Ok(());
            }
        }
        if start != self.start || radix != session.radix {
            self.tracks = indexed_tracks(trace, start, self.samples, &session.signal_ids, radix)?;
        }
        self.start = start;
        session.cursor = cursor;
        session.radix = radix;
        Ok(())
    }

    /// Jump to a change on any indexed signal without altering the lane selection.
    #[cfg(any(windows, test))]
    pub(crate) fn jump_to_signal_change(
        &mut self,
        signal: &str,
        forward: bool,
    ) -> io::Result<bool> {
        let (Some(session), Timeline::Indexed(trace)) = (&mut self.session, &mut self.timeline)
        else {
            return Ok(false);
        };
        let id = trace
            .signals()
            .iter()
            .position(|candidate| candidate.name == signal)
            .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "unknown session signal"))?;
        let Some(frame) = trace.find_signal_change(id, session.cursor, forward)? else {
            return Ok(false);
        };
        let start = centered_start(frame, self.samples, trace.frame_count());
        if start != self.start {
            self.tracks = indexed_tracks(
                trace,
                start,
                self.samples,
                &session.signal_ids,
                session.radix,
            )?;
        }
        self.start = start;
        session.cursor = frame;
        Ok(true)
    }

    /// Restore the view after validating the session against its trace context.
    /// Commit the viewport only once all requested signal data has been read.
    pub fn apply_session(&mut self, state: &DebugSessionState) -> io::Result<()> {
        let Timeline::Indexed(trace) = &mut self.timeline else {
            return Err(io::Error::new(
                io::ErrorKind::InvalidInput,
                "session requires an indexed trace",
            ));
        };
        let samples = match state.span {
            16 | 32 | 64 => state.span as usize,
            _ => {
                return Err(io::Error::new(
                    io::ErrorKind::InvalidInput,
                    "invalid session span",
                ));
            }
        };
        let count = trace.frame_count().min(state.span);
        let last_start = trace.frame_count() - count;
        let first = state
            .first
            .unwrap_or_else(|| state.frame.saturating_sub(count / 2).min(last_start));
        if first > last_start
            || state.frame >= trace.frame_count()
            || state.markers.len() > MAX_SESSION_MARKERS
            || state
                .markers
                .iter()
                .any(|&marker| marker >= trace.frame_count())
        {
            return Err(io::Error::new(
                io::ErrorKind::InvalidInput,
                "invalid trace session view",
            ));
        }
        let signal_ids = resolve_session_signals(trace, &state.signals)?;
        let tracks = indexed_tracks(trace, first as usize, samples, &signal_ids, state.radix)?;
        self.omitted_tracks = trace.signals().len() - tracks.len();
        self.tracks = tracks;
        self.start = first as usize;
        self.samples = samples;
        self.session = Some(SessionDisplay {
            cursor: state.frame,
            markers: state.markers.clone(),
            signal_ids,
            radix: state.radix,
        });
        Ok(())
    }

    /// Update only the fields owned by the waveform display.
    pub fn update_session(&self, state: &mut DebugSessionState) {
        if let Some(display) = &self.session {
            state.frame = display.cursor;
            state.first = Some(self.start as u64);
            state.span = self.samples as u64;
            state.signals = self.tracks.iter().map(|track| track.name.clone()).collect();
            state.markers.clone_from(&display.markers);
            state.radix = display.radix;
        }
    }

    fn frame_count(&self) -> usize {
        match &self.timeline {
            Timeline::Vcd(timestamps) => timestamps.len(),
            Timeline::Indexed(trace) => trace.frame_count() as usize,
        }
    }

    pub fn viewport(&self) -> Viewport {
        let Timeline::Vcd(timestamps) = &self.timeline else {
            return Viewport {
                start: self.start as u64,
                end: (self.start + self.samples).min(self.frame_count()) as u64,
            };
        };
        let start = timestamps[self.start];
        let after = self.start + self.samples;
        let end = timestamps.get(after).copied().unwrap_or_else(|| {
            let last = *timestamps.last().expect("waveform contains a sample");
            let previous = timestamps
                .get(timestamps.len().saturating_sub(2))
                .copied()
                .unwrap_or(last);
            last.saturating_add((last - previous).max(1))
        });
        Viewport { start, end }
    }

    pub fn can_navigate(&self, direction: Navigation) -> bool {
        let frames = self.frame_count();
        if self.session.is_some() {
            return match direction {
                Navigation::Earlier => self.start > 0,
                Navigation::Later => self.start + self.samples < frames,
                Navigation::ZoomIn => self.samples > 16,
                Navigation::ZoomOut => self.samples < 64,
            };
        }
        match direction {
            Navigation::Earlier => self.start > 0,
            Navigation::Later => self.start + self.samples < frames,
            Navigation::ZoomIn => self.samples.min(frames) > 2,
            Navigation::ZoomOut => self.samples < frames.min(MAX_SAMPLES),
        }
    }

    pub fn navigate(&mut self, direction: Navigation) -> io::Result<()> {
        if !self.can_navigate(direction) {
            return Ok(());
        }
        let mut start = self.start;
        let mut samples = self.samples;
        if let Some(session) = &self.session {
            match direction {
                Navigation::Earlier => start = start.saturating_sub(samples),
                Navigation::Later => start += samples,
                Navigation::ZoomIn | Navigation::ZoomOut => {
                    samples = if matches!(direction, Navigation::ZoomIn) {
                        samples / 2
                    } else {
                        samples * 2
                    };
                    start = (session.cursor as usize).saturating_sub(samples / 2);
                }
            }
            start = start.min(self.frame_count().saturating_sub(samples));
            if let Timeline::Indexed(trace) = &mut self.timeline {
                self.tracks =
                    indexed_tracks(trace, start, samples, &session.signal_ids, session.radix)?;
            }
        } else {
            match direction {
                Navigation::Earlier => start = start.saturating_sub(samples - 1),
                Navigation::Later => start += samples - 1,
                Navigation::ZoomIn => samples = (samples.min(self.frame_count()) / 2).max(2),
                Navigation::ZoomOut => samples = (samples * 2).min(MAX_SAMPLES),
            }
            if let Timeline::Indexed(trace) = &mut self.timeline {
                let signal_ids = (0..trace.signals().len().min(MAX_TRACKS)).collect::<Vec<_>>();
                self.tracks = indexed_tracks(trace, start, samples, &signal_ids, Radix::Hex)?;
            }
        }
        self.start = start;
        self.samples = samples;
        Ok(())
    }
}

fn resolve_session_signals<R: Read + Seek>(
    trace: &IndexedTrace<R>,
    names: &[String],
) -> io::Result<Vec<usize>> {
    if names.len() > MAX_SESSION_SIGNALS {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "too many selected session signals",
        ));
    }
    let mut ids = Vec::with_capacity(names.len());
    for name in names {
        let id = trace
            .signals()
            .iter()
            .position(|signal| signal.name == *name)
            .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "unknown session signal"))?;
        if ids.contains(&id) {
            return Err(io::Error::new(
                io::ErrorKind::InvalidInput,
                "repeated session signal",
            ));
        }
        ids.push(id);
    }
    Ok(ids)
}

#[cfg(any(windows, test))]
fn centered_start(cursor: u64, samples: usize, frames: u64) -> usize {
    (cursor as usize)
        .saturating_sub(samples / 2)
        .min((frames as usize).saturating_sub(samples))
}

fn indexed_tracks<R: Read + Seek>(
    trace: &mut IndexedTrace<R>,
    start: usize,
    samples: usize,
    signal_ids: &[usize],
    radix: Radix,
) -> io::Result<Vec<Track>> {
    let last = (start + samples).min(trace.frame_count() as usize) - 1;
    let mut tracks = Vec::with_capacity(signal_ids.len());
    for &id in signal_ids {
        let signal = &trace.signals()[id];
        let width = signal.width;
        let mut track = Track {
            name: signal.name.clone(),
            changes: Vec::new(),
            indexed: width != 1,
        };
        trace.visit_signal_window(id, start as u64, last as u64, |timestamp, value| {
            let bits = if width == 1 {
                value.hex()
            } else {
                match radix {
                    Radix::Hex => format!("0x{}", value.hex()),
                    Radix::Binary => {
                        format!("0b{}", value.binary(width).map_err(io::Error::other)?)
                    }
                    Radix::Unsigned => value.decimal(),
                }
            };
            track.changes.push(Change {
                timestamp,
                bits: Arc::from(bits),
            });
            Ok(())
        })?;
        tracks.push(track);
    }
    Ok(tracks)
}

impl Track {
    pub fn segments(&self, viewport: Viewport, width: i32) -> Vec<Segment<'_>> {
        let next = self
            .changes
            .partition_point(|change| change.timestamp <= viewport.start);
        let mut bits = next
            .checked_sub(1)
            .map_or("", |index| self.changes[index].bits.as_ref());
        let mut start = 0;
        let mut segments = Vec::new();
        for change in self.changes[next..]
            .iter()
            .take_while(|change| change.timestamp < viewport.end)
        {
            if change.bits.as_ref() == bits {
                continue;
            }
            let end = viewport.x(change.timestamp, width);
            segments.push(Segment {
                start,
                end,
                bits,
                indexed: self.indexed,
            });
            start = end;
            bits = change.bits.as_ref();
        }
        segments.push(Segment {
            start,
            end: width.max(0),
            bits,
            indexed: self.indexed,
        });
        segments
    }
}

#[cfg(test)]
mod tests {
    use super::{Level, Navigation, SessionAction, Viewport, Waveform};
    use crate::session::{DebugSessionState, Radix, SourceLocation};
    use q3aformal_waveform::import_vcd;
    use std::io::Cursor;

    #[test]
    fn scale_uses_timestamps_and_preserves_high_unsigned_values() {
        let viewport = Viewport {
            start: u64::MAX - 40,
            end: u64::MAX,
        };
        assert_eq!(viewport.ticks(), [u64::MAX - 40, u64::MAX - 20, u64::MAX]);
        assert_eq!(viewport.x(u64::MAX - 30, 200), 50);
        assert_eq!(viewport.x(u64::MAX, 200), 200);
    }

    #[test]
    fn same_timestamp_uses_last_value_and_distinct_four_state_levels() {
        let trace = import_vcd(
            concat!(
                "$timescale 1ns $end\n$scope module top $end\n$var wire 1 ! sig $end\n",
                "$upscope $end\n$enddefinitions $end\n#0\n0!\n#4\n1!\n#4\nx!\n#10\nz!\n",
            )
            .as_bytes(),
        )
        .unwrap();
        let waveform = Waveform::from_vcd(&trace).unwrap();
        let segments = waveform.tracks[0].segments(waveform.viewport(), 160);
        let levels = segments
            .iter()
            .map(|segment| (segment.start, segment.end, segment.level()))
            .collect::<Vec<_>>();
        assert_eq!(
            levels,
            [
                (0, 40, Level::Low),
                (40, 100, Level::Unknown),
                (100, 160, Level::HighImpedance)
            ]
        );
    }

    #[test]
    fn paging_restores_the_signal_value_before_each_viewport() {
        let mut source = String::from(concat!(
            "$timescale 1ps $end\n$var wire 1 ! sig $end\n",
            "$enddefinitions $end\n#0\n1!\n",
        ));
        use std::fmt::Write;
        for timestamp in 1..80 {
            let _ = writeln!(source, "#{timestamp}\n1!");
        }
        let trace = import_vcd(source.as_bytes()).unwrap();
        let mut waveform = Waveform::from_vcd(&trace).unwrap();
        assert_eq!(waveform.viewport().ticks(), [0, 16, 32]);
        waveform.navigate(Navigation::Later).unwrap();
        assert_eq!(waveform.viewport().ticks(), [31, 47, 63]);
        waveform.navigate(Navigation::ZoomIn).unwrap();
        assert_eq!(waveform.viewport().ticks(), [31, 39, 47]);
        waveform.navigate(Navigation::Earlier).unwrap();
        assert_eq!(waveform.viewport().ticks(), [16, 24, 32]);
        let segments = waveform.tracks[0].segments(waveform.viewport(), 80);
        assert_eq!(segments.len(), 1);
        assert_eq!(segments[0].level(), Level::High);
    }

    #[test]
    fn session_applies_cpp_viewport_and_keeps_the_old_view_on_invalid_records() {
        let mut waveform = Waveform::from_indexed(Cursor::new(session_trace())).unwrap();
        assert_eq!(waveform.indexed_signal_names().count(), 9);
        let mut state = DebugSessionState {
            frame: 50,
            span: 16,
            signals: vec!["b".into(), "a".into()],
            radix: Radix::Unsigned,
            markers: vec![44],
            source: SourceLocation {
                file: "rtl.sv".into(),
                line: 8,
                column: 2,
            },
            ..DebugSessionState::default()
        };
        waveform.apply_session(&state).unwrap();
        assert_eq!(waveform.viewport().ticks(), [42, 50, 58]);
        assert_eq!(waveform.session_cursor(), Some(50));
        assert_eq!(waveform.session_markers(), &[44]);
        let bus = &waveform.tracks[0];
        assert_eq!(bus.name, "b");
        let segments = bus.segments(waveform.viewport(), 100);
        assert_eq!(segments[0].level(), Level::Bus);
        assert_eq!(segments[0].bits, "1");
        assert_eq!(waveform.tracks[1].name, "a");
        waveform.navigate(Navigation::ZoomOut).unwrap();
        waveform.update_session(&mut state);
        assert_eq!((state.first, state.span), (Some(34), 32));
        assert_eq!(state.source.line, 8);
        let mut invalid = state.clone();
        invalid.signals.push("i".into());
        invalid.first = Some(0);
        assert!(waveform.apply_session(&invalid).is_err());
        waveform.update_session(&mut invalid);
        assert_eq!(invalid, state);
    }

    #[test]
    fn session_controls_match_marker_wrap_radix_and_witness_position() {
        let mut waveform = Waveform::from_indexed(Cursor::new(session_trace())).unwrap();
        let mut state = DebugSessionState {
            frame: 50,
            span: 16,
            signals: vec!["b".into(), "a".into()],
            markers: vec![79, 8],
            ..DebugSessionState::default()
        };
        waveform.apply_session(&state).unwrap();
        waveform.session_action(SessionAction::Cursor(57)).unwrap();
        assert!(waveform.session_action(SessionAction::Cursor(58)).is_err());
        assert_eq!(waveform.session_cursor(), Some(57));
        assert_eq!(waveform.viewport().ticks(), [42, 50, 58]);
        waveform
            .session_action(SessionAction::ToggleMarker)
            .unwrap();
        assert_eq!(waveform.session_markers(), &[79, 8, 57]);
        waveform
            .session_action(SessionAction::ToggleMarker)
            .unwrap();
        assert_eq!(waveform.session_markers(), &[79, 8]);
        waveform.session_action(SessionAction::NextMarker).unwrap();
        assert_eq!(waveform.session_cursor(), Some(79));
        assert_eq!(waveform.viewport().ticks(), [64, 72, 80]);
        waveform.session_action(SessionAction::NextMarker).unwrap();
        assert_eq!(waveform.session_cursor(), Some(8));
        assert_eq!(waveform.viewport().ticks(), [0, 8, 16]);
        waveform.session_action(SessionAction::Witness).unwrap();

        for (radix, bits) in [
            (Radix::Binary, "0b0001"),
            (Radix::Unsigned, "1"),
            (Radix::Hex, "0x1"),
        ] {
            waveform.session_action(SessionAction::CycleRadix).unwrap();
            assert_eq!(waveform.session_radix(), Some(radix));
            assert_eq!(
                waveform.tracks[0].segments(waveform.viewport(), 100)[0].bits,
                bits
            );
        }
        waveform.update_session(&mut state);
        assert_eq!((state.frame, state.first, state.span), (50, Some(42), 16));
        assert_eq!(state.markers, vec![79, 8]);
    }

    #[test]
    fn signal_selection_reloads_in_order_and_keeps_previous_view_on_error() {
        let mut waveform = Waveform::from_indexed(Cursor::new(session_trace())).unwrap();
        let mut state = DebugSessionState {
            frame: 50,
            signals: vec!["b".into()],
            ..DebugSessionState::default()
        };
        waveform.apply_session(&state).unwrap();
        waveform
            .session_action(SessionAction::SelectSignals(vec!["a".into(), "b".into()]))
            .unwrap();
        waveform.update_session(&mut state);
        assert_eq!(state.signals, ["a", "b"]);
        assert_eq!(state.frame, 50);
        assert_eq!(waveform.omitted_tracks, 7);

        for invalid in [
            vec!["i".into()],
            vec!["a".into(), "a".into()],
            vec!["unknown".into()],
        ] {
            assert!(
                waveform
                    .session_action(SessionAction::SelectSignals(invalid))
                    .is_err()
            );
            let mut actual = DebugSessionState::default();
            waveform.update_session(&mut actual);
            assert_eq!(actual, state);
        }
    }

    #[test]
    fn signal_change_search_recenters_without_changing_visible_lanes() {
        let mut waveform = Waveform::from_indexed(Cursor::new(session_trace())).unwrap();
        let mut state = DebugSessionState {
            frame: 50,
            span: 16,
            signals: vec!["b".into()],
            markers: vec![12],
            ..DebugSessionState::default()
        };
        assert!(!waveform.jump_to_signal_change("a", true).unwrap());
        waveform.apply_session(&state).unwrap();
        assert!(waveform.jump_to_signal_change("a", true).unwrap());
        assert_eq!(waveform.viewport().ticks(), [62, 70, 78]);
        assert_eq!(waveform.session_cursor(), Some(70));
        waveform.update_session(&mut state);
        assert!(!waveform.jump_to_signal_change("a", true).unwrap());
        assert!(!waveform.jump_to_signal_change("b", false).unwrap());
        assert!(waveform.jump_to_signal_change("unknown", true).is_err());
        assert!(waveform.jump_to_signal_change("i", false).is_err());
        let mut actual = DebugSessionState::default();
        waveform.update_session(&mut actual);
        assert_eq!(actual, state);
        assert!(waveform.jump_to_signal_change("a", false).unwrap());
        assert_eq!(waveform.viewport().ticks(), [2, 10, 18]);
        assert_eq!(waveform.session_cursor(), Some(10));
        assert_eq!(waveform.session_markers(), &[12]);
        assert_eq!(waveform.tracks[0].name, "b");
    }

    fn session_trace() -> Vec<u8> {
        let mut bytes = b"Q3ATRC1\n".to_vec();
        bytes.extend_from_slice(&80_u64.to_le_bytes());
        bytes.extend_from_slice(&50_u64.to_le_bytes());
        bytes.extend_from_slice(&9_u32.to_le_bytes());
        bytes.extend_from_slice(&1_u32.to_le_bytes());
        bytes.push(b'p');
        for name in b'a'..=b'i' {
            bytes.extend_from_slice(&1_u32.to_le_bytes());
            bytes.push(name);
            let width = if name == b'b' { 4_u32 } else { 1 };
            bytes.extend_from_slice(&width.to_le_bytes());
        }
        let first = bytes.len() as u64;
        let mut offsets = Vec::new();
        for name in b'a'..=b'i' {
            offsets.push(bytes.len() as u64 - first);
            // The ninth signal is not read until it is explicitly selected.
            bytes.extend_from_slice(&u32::from(name == b'i').to_le_bytes());
            bytes.extend_from_slice(&1_u64.to_le_bytes());
            if name == b'a' {
                for (frame, value) in [(10_u32, 0_u64), (70, 1)] {
                    bytes.extend_from_slice(&frame.to_le_bytes());
                    bytes.extend_from_slice(&value.to_le_bytes());
                }
            }
        }
        offsets.push(bytes.len() as u64 - first);
        for offset in offsets {
            bytes.extend_from_slice(&offset.to_le_bytes());
        }
        let end = bytes.len() as u64;
        bytes.extend_from_slice(&first.to_le_bytes());
        bytes.extend_from_slice(&end.to_le_bytes());
        bytes
    }
}
