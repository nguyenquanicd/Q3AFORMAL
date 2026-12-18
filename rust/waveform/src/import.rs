//! Read external digital VCD as a display trace.

use std::collections::{HashMap, HashSet};
use std::fs::File;
use std::io::{self, BufRead, BufReader, Write};
use std::mem::size_of;
use std::path::Path;
use std::sync::Arc;

const MAX_TOKEN: usize = 65_536;
const MAX_SIGNALS: usize = 100_000;
const MAX_SCOPE_DEPTH: usize = 128;
const MAX_METADATA_BYTES: usize = 32 * 1024 * 1024;
const MAX_TRACE_BYTES: usize = 64 * 1024 * 1024;
const MAX_INPUT_BYTES: usize = 256 * 1024 * 1024;

#[derive(Debug, PartialEq, Eq)]
pub struct VcdSignal {
    pub scope: Vec<String>,
    pub name: String,
    pub range: String,
    pub width: usize,
    pub kind: String,
}

#[derive(Debug, PartialEq, Eq)]
pub struct VcdChange {
    /// Zero-based declaration index in the trace's signal table.
    pub signal: usize,
    /// MSB-first, width-normalized lower-case bits. Aliases share storage.
    pub bits: Arc<str>,
}

#[derive(Debug, PartialEq, Eq)]
pub struct VcdSample {
    pub timestamp: u64,
    /// Value changes in source order, including repeated changes at one time.
    pub changes: Vec<VcdChange>,
}

/// Display data derived from a VCD source. It carries no proof or replay status.
#[derive(Debug, PartialEq, Eq)]
pub struct VcdTrace {
    pub timescale: String,
    pub signals: Vec<VcdSignal>,
    pub samples: Vec<VcdSample>,
    pub four_state: bool,
}

/// Stream the ordinary display schema. Imported VCD is external non-formal data.
pub fn write_import_json(output: impl Write, trace: &VcdTrace) -> io::Result<()> {
    write_import(output, trace, false)
}

/// A digital VCD checked against the Q3A exporter rules. The display stream
/// retains its origin label without treating that label as proof of origin.
pub struct Q3aRoundtripVcd(VcdTrace);

impl Q3aRoundtripVcd {
    pub fn load(path: impl AsRef<Path>) -> io::Result<Self> {
        read_file(path.as_ref(), true).map(Self)
    }

    pub fn write_json(&self, output: impl Write) -> io::Result<()> {
        write_import(output, &self.0, true)
    }
}

fn write_import(mut output: impl Write, trace: &VcdTrace, roundtrip: bool) -> io::Result<()> {
    let provenance = if roundtrip {
        "q3a-roundtrip"
    } else {
        "external-non-formal"
    };
    write!(
        output,
        "{{\"schema\":\"Q3A-VCD-IMPORT-1\",\"provenance\":\"{provenance}\",\"formal_evidence\":false,\"timescale\":"
    )?;
    write_metadata_string(&mut output, &trace.timescale)?;
    output.write_all(b",\"signals\":[")?;
    for (index, signal) in trace.signals.iter().enumerate() {
        if index != 0 {
            output.write_all(b",")?;
        }
        write!(output, "{{\"id\":{index},\"scope\":[")?;
        for (depth, scope) in signal.scope.iter().enumerate() {
            if depth != 0 {
                output.write_all(b",")?;
            }
            write_metadata_string(&mut output, scope)?;
        }
        output.write_all(b"],\"name\":")?;
        write_metadata_string(&mut output, &signal.name)?;
        output.write_all(b",\"range\":")?;
        write_metadata_string(&mut output, &signal.range)?;
        write!(output, ",\"width\":{},\"type\":", signal.width)?;
        write_metadata_string(&mut output, &signal.kind)?;
        output.write_all(b"}")?;
    }
    output.write_all(b"],\"samples\":[")?;
    for (index, sample) in trace.samples.iter().enumerate() {
        if index != 0 {
            output.write_all(b",")?;
        }
        write!(
            output,
            "{{\"timestamp\":\"{}\",\"changes\":[",
            sample.timestamp
        )?;
        for (index, change) in sample.changes.iter().enumerate() {
            if index != 0 {
                output.write_all(b",")?;
            }
            write!(output, "[{},", change.signal)?;
            write_metadata_string(&mut output, &change.bits)?;
            output.write_all(b"]")?;
        }
        output.write_all(b"]}")?;
    }
    write!(output, "],\"four_state\":{}}}", trace.four_state)
}

fn write_metadata_string(output: &mut impl Write, value: &str) -> io::Result<()> {
    output.write_all(b"\"")?;
    for byte in value.bytes() {
        match byte {
            b'"' => output.write_all(b"\\\"")?,
            b'\\' => output.write_all(b"\\\\")?,
            b'\n' => output.write_all(b"\\n")?,
            b'\r' => output.write_all(b"\\r")?,
            b'\t' => output.write_all(b"\\t")?,
            8 => output.write_all(b"\\b")?,
            12 => output.write_all(b"\\f")?,
            0..=31 | b'<' | b'>' | b'&' => write!(output, "\\u00{byte:02x}")?,
            _ => output.write_all(&[byte])?,
        }
    }
    output.write_all(b"\"")
}

/// Open and parse an ordinary digital VCD from a local file.
pub fn load_vcd(path: impl AsRef<Path>) -> io::Result<VcdTrace> {
    read_file(path.as_ref(), false)
}

fn read_file(path: &Path, roundtrip: bool) -> io::Result<VcdTrace> {
    let metadata = std::fs::metadata(path)?;
    if !metadata.is_file() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "VCD input must be a regular file",
        ));
    }
    if metadata.len() > MAX_INPUT_BYTES as u64 {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            "VCD input budget exceeded",
        ));
    }
    read_vcd(BufReader::new(File::open(path)?), roundtrip)
}

/// Read ordinary digital VCD with bounded token and decoded data sizes.
pub fn import_vcd(input: impl BufRead) -> io::Result<VcdTrace> {
    read_vcd(input, false)
}

fn read_vcd(input: impl BufRead, roundtrip: bool) -> io::Result<VcdTrace> {
    let mut parser = Importer {
        tokens: Tokens {
            input,
            line: 1,
            bytes: 0,
        },
        scope: Vec::new(),
        signals: Vec::new(),
        codes: HashMap::new(),
        names: HashSet::new(),
        timescale: String::new(),
        metadata_bytes: 0,
        samples: Vec::new(),
        trace_bytes: 0,
        four_state: false,
        roundtrip,
        exporter: None,
        event_ids: Vec::new(),
        seen_at_sample: Vec::new(),
    };
    parser.declarations()?;
    parser.read_samples()?;
    Ok(VcdTrace {
        timescale: parser.timescale,
        signals: parser.signals,
        samples: parser.samples,
        four_state: parser.four_state,
    })
}

struct Tokens<R> {
    input: R,
    line: usize,
    bytes: usize,
}

impl<R: BufRead> Tokens<R> {
    fn next(&mut self) -> io::Result<Option<String>> {
        let mut token = Vec::new();
        loop {
            let available = self.input.fill_buf()?;
            if available.is_empty() {
                break;
            }
            if token.is_empty() {
                let skip = available
                    .iter()
                    .take_while(|&&byte| vcd_whitespace(byte))
                    .count();
                if skip != 0 {
                    self.line += available[..skip]
                        .iter()
                        .filter(|&&byte| byte == b'\n')
                        .count();
                    self.consume(skip)?;
                    continue;
                }
            }
            let take = available
                .iter()
                .take_while(|&&byte| !vcd_whitespace(byte))
                .count();
            if take == 0 {
                break;
            }
            if token.len() + take > MAX_TOKEN {
                return Err(self.error("VCD token is too long"));
            }
            if !available[..take].iter().all(|byte| byte.is_ascii_graphic()) {
                return Err(self.error("expected printable ASCII VCD tokens"));
            }
            token.extend_from_slice(&available[..take]);
            self.consume(take)?;
        }
        Ok((!token.is_empty()).then(|| String::from_utf8(token).expect("validated ASCII")))
    }

    fn consume(&mut self, count: usize) -> io::Result<()> {
        if count > MAX_INPUT_BYTES - self.bytes {
            return Err(self.error("VCD input budget exceeded"));
        }
        self.bytes += count;
        self.input.consume(count);
        Ok(())
    }

    fn required(&mut self) -> io::Result<String> {
        self.next()?
            .ok_or_else(|| self.error("unexpected end of VCD"))
    }

    fn end(&mut self) -> io::Result<()> {
        if self.required()? == "$end" {
            Ok(())
        } else {
            Err(self.error("expected $end"))
        }
    }

    fn skip_directive(&mut self, version: bool) -> io::Result<()> {
        let mut size = 0;
        loop {
            let token = self.required()?;
            if token == "$end" {
                return Ok(());
            }
            if version {
                size += token.len() + usize::from(size != 0);
                if size > MAX_TOKEN {
                    return Err(self.error("VCD version is too long"));
                }
            }
        }
    }

    fn error(&self, message: &str) -> io::Error {
        io::Error::new(
            io::ErrorKind::InvalidData,
            format!("VCD line {}: {message}", self.line),
        )
    }
}

fn vcd_whitespace(byte: u8) -> bool {
    matches!(byte, b' ' | 9..=13)
}

struct Importer<R> {
    tokens: Tokens<R>,
    scope: Vec<String>,
    signals: Vec<VcdSignal>,
    codes: HashMap<String, Vec<usize>>,
    names: HashSet<Vec<String>>,
    timescale: String,
    metadata_bytes: usize,
    samples: Vec<VcdSample>,
    trace_bytes: usize,
    four_state: bool,
    roundtrip: bool,
    exporter: Option<Exporter>,
    event_ids: Vec<usize>,
    seen_at_sample: Vec<bool>,
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum Exporter {
    Legacy,
    SamplingEvents,
}

impl<R: BufRead> Importer<R> {
    fn declarations(&mut self) -> io::Result<()> {
        loop {
            let directive = self.tokens.required()?;
            match directive.as_str() {
                "$enddefinitions" => {
                    self.tokens.end()?;
                    if !self.scope.is_empty()
                        || self.timescale.is_empty()
                        || self.signals.is_empty()
                    {
                        return Err(self.tokens.error(
                            "expected closed scopes, a timescale, and at least one digital signal",
                        ));
                    }
                    if self.roundtrip {
                        if self.exporter.is_none() || self.timescale != "1ns" {
                            return Err(self.tokens.error(
                                "round-trip requires a Q3A exporter signature and 1ns timescale",
                            ));
                        }
                        if self.exporter == Some(Exporter::SamplingEvents)
                            && self.event_ids.is_empty()
                        {
                            return Err(self
                                .tokens
                                .error("Q3A sampling event declaration is missing"));
                        }
                        self.seen_at_sample.resize(self.signals.len(), false);
                    }
                    return Ok(());
                }
                "$scope" => {
                    self.tokens.required()?;
                    let name = identifier(self.tokens.required()?);
                    if name.is_empty() || self.scope.len() == MAX_SCOPE_DEPTH {
                        return Err(self.tokens.error("invalid scope name or depth"));
                    }
                    self.scope.push(name);
                    self.tokens.end()?;
                }
                "$upscope" => {
                    self.tokens.end()?;
                    if self.scope.pop().is_none() {
                        return Err(self.tokens.error("unbalanced $upscope"));
                    }
                }
                "$var" => self.declaration()?,
                "$timescale" => self.read_timescale()?,
                "$version" if self.roundtrip => self.read_exporter_version()?,
                "$version" | "$date" | "$comment" => {
                    self.tokens.skip_directive(directive == "$version")?
                }
                _ => {
                    return Err(self
                        .tokens
                        .error(&format!("unsupported declaration: {directive}")));
                }
            }
        }
    }

    fn read_exporter_version(&mut self) -> io::Result<()> {
        let mut version = String::new();
        loop {
            let token = self.tokens.required()?;
            if token == "$end" {
                break;
            }
            if version.len() + token.len() > MAX_TOKEN {
                return Err(self.tokens.error("VCD version is too long"));
            }
            if !version.is_empty() {
                version.push(' ');
            }
            version.push_str(&token);
        }
        self.exporter = match version.as_str() {
            "Q3AFormal bounded T-IR trace exporter" | "Q3AFormal liveness T-IR trace exporter" => {
                Some(Exporter::Legacy)
            }
            "Q3AFormal bounded T-IR trace exporter with sampling events"
            | "Q3AFormal liveness T-IR trace exporter with sampling events"
            | "Q3AFormal event witness T-IR trace exporter with sampling events" => {
                Some(Exporter::SamplingEvents)
            }
            _ => None,
        };
        Ok(())
    }

    fn read_timescale(&mut self) -> io::Result<()> {
        if !self.timescale.is_empty() {
            return Err(self.tokens.error("duplicate timescale"));
        }
        let mut value = self.tokens.required()?;
        if value.bytes().all(|byte| byte.is_ascii_digit()) {
            value.push_str(&self.tokens.required()?);
        }
        self.tokens.end()?;
        let unit = value.bytes().take_while(u8::is_ascii_digit).count();
        if !matches!(&value[..unit], "1" | "10" | "100")
            || !matches!(&value[unit..], "s" | "ms" | "us" | "ns" | "ps" | "fs")
        {
            return Err(self.tokens.error("invalid timescale"));
        }
        self.timescale = value;
        Ok(())
    }

    fn declaration(&mut self) -> io::Result<()> {
        let kind = self.tokens.required()?;
        if !matches!(
            kind.as_str(),
            "event"
                | "integer"
                | "parameter"
                | "reg"
                | "supply0"
                | "supply1"
                | "time"
                | "tri"
                | "triand"
                | "trior"
                | "trireg"
                | "tri0"
                | "tri1"
                | "wand"
                | "wire"
                | "wor"
        ) {
            return Err(self
                .tokens
                .error(&format!("unsupported signal type: {kind}")));
        }
        let width = self.tokens.required()?;
        let width = decimal(&width)
            .and_then(|width| usize::try_from(width).ok())
            .filter(|width| (1..MAX_TOKEN).contains(width))
            .ok_or_else(|| self.tokens.error("invalid signal width"))?;
        let code = self.tokens.required()?;
        let name = identifier(self.tokens.required()?);
        let mut range = self.tokens.required()?;
        if range == "$end" {
            range.clear();
        } else {
            if !valid_range(&range, width) {
                return Err(self.tokens.error("invalid signal range"));
            }
            self.tokens.end()?;
        }
        if name.is_empty() || name == "$end" || self.signals.len() == MAX_SIGNALS {
            return Err(self.tokens.error("invalid signal name or count"));
        }
        if kind == "event" && width != 1 {
            return Err(self.tokens.error("an event declaration requires width 1"));
        }
        let size = size_of::<VcdSignal>()
            + name.len()
            + code.len()
            + range.len()
            + kind.len()
            + self
                .scope
                .iter()
                .map(|name| name.len() + size_of::<String>())
                .sum::<usize>();
        charge(
            &self.tokens,
            &mut self.metadata_bytes,
            size,
            MAX_METADATA_BYTES,
            "VCD metadata budget exceeded",
        )?;

        let aliases = self.codes.entry(code.clone()).or_default();
        if let Some(&index) = aliases.first() {
            if self.roundtrip {
                return Err(self.tokens.error(&format!(
                    "duplicate identifier or alias in Q3A round-trip: {code}"
                )));
            }
            let original = &self.signals[index];
            if original.width != width || (original.kind == "event") != (kind == "event") {
                return Err(self.tokens.error("incompatible alias width or event type"));
            }
        }
        let mut path = self.scope.clone();
        path.extend([name.clone(), range.clone()]);
        if !self.names.insert(path) {
            return Err(self.tokens.error("duplicate signal declaration"));
        }
        let index = self.signals.len();
        if self.roundtrip && kind == "event" {
            self.event_ids.push(index);
        }
        aliases.push(index);
        self.signals.push(VcdSignal {
            scope: self.scope.clone(),
            name,
            range,
            width,
            kind,
        });
        Ok(())
    }

    fn read_samples(&mut self) -> io::Result<()> {
        let mut dump_block = false;
        while let Some(token) = self.tokens.next()? {
            if let Some(time) = token.strip_prefix('#') {
                if dump_block {
                    return Err(self.tokens.error("timestamp inside dump block"));
                }
                let timestamp =
                    decimal(time).ok_or_else(|| self.tokens.error("invalid unsigned number"))?;
                self.start_sample(timestamp)?;
                continue;
            }
            match token.as_str() {
                "$dumpvars" | "$dumpall" | "$dumpon" | "$dumpoff" => {
                    if dump_block {
                        return Err(self.tokens.error("nested dump block"));
                    }
                    self.ensure_sample()?;
                    dump_block = true;
                }
                "$comment" => self.tokens.skip_directive(false)?,
                "$end" if dump_block => dump_block = false,
                _ => self.change(&token)?,
            }
        }
        if dump_block {
            return Err(self.tokens.error("unterminated dump block"));
        }
        if self.samples.is_empty() {
            return Err(self.tokens.error("missing waveform samples"));
        }
        self.finish_sample()?;
        Ok(())
    }

    fn start_sample(&mut self, timestamp: u64) -> io::Result<()> {
        if let Some(last) = self.samples.last() {
            if self.roundtrip {
                if timestamp <= last.timestamp {
                    return Err(self.tokens.error(
                        "timestamps must increase in Q3A round-trip and cannot go backwards",
                    ));
                }
                self.finish_sample()?;
                if timestamp - last.timestamp != 1 {
                    return Err(self
                        .tokens
                        .error("Q3A round-trip requires contiguous sample indices from zero"));
                }
            }
            if timestamp < last.timestamp {
                return Err(self.tokens.error("timestamps cannot go backwards"));
            }
            if timestamp == last.timestamp {
                return Ok(());
            }
        } else if self.roundtrip && timestamp != 0 {
            return Err(self
                .tokens
                .error("Q3A round-trip requires contiguous sample indices from zero"));
        }
        charge(
            &self.tokens,
            &mut self.trace_bytes,
            size_of::<VcdSample>(),
            MAX_TRACE_BYTES,
            "VCD trace budget exceeded",
        )?;
        self.samples.push(VcdSample {
            timestamp,
            changes: Vec::new(),
        });
        self.seen_at_sample.fill(false);
        Ok(())
    }

    fn finish_sample(&self) -> io::Result<()> {
        if self.exporter == Some(Exporter::SamplingEvents)
            && self.event_ids.iter().any(|&id| !self.seen_at_sample[id])
        {
            return Err(self
                .tokens
                .error("Q3A sampling event is missing at this timestamp"));
        }
        if self.roundtrip
            && self
                .samples
                .last()
                .is_some_and(|sample| sample.timestamp == 0)
            && self.seen_at_sample.contains(&false)
        {
            return Err(self
                .tokens
                .error("Q3A round-trip requires initial values for every signal"));
        }
        Ok(())
    }

    fn ensure_sample(&mut self) -> io::Result<()> {
        if self.samples.is_empty() {
            if self.roundtrip {
                return Err(self
                    .tokens
                    .error("Q3A round-trip requires an explicit timestamp"));
            }
            self.start_sample(0)?;
        }
        Ok(())
    }

    fn change(&mut self, token: &str) -> io::Result<()> {
        self.ensure_sample()?;
        let value_type = token.as_bytes()[0].to_ascii_lowercase();
        let vector = value_type == b'b';
        let code;
        let raw = if vector {
            code = self.tokens.required()?;
            &token.as_bytes()[1..]
        } else {
            code = token[1..].to_owned();
            std::slice::from_ref(&value_type)
        };
        let aliases = self.codes.get(&code).ok_or_else(|| {
            self.tokens
                .error("unknown signal identifier or unsupported value")
        })?;
        let width = self.signals[aliases[0]].width;
        if raw.is_empty() || raw.len() > width || (!vector && width != 1) {
            return Err(self.tokens.error("value does not match signal width"));
        }
        let first = raw[0].to_ascii_lowercase();
        let pad = if matches!(first, b'x' | b'z') {
            first
        } else {
            b'0'
        };
        if raw
            .iter()
            .any(|value| !matches!(value.to_ascii_lowercase(), b'0' | b'1' | b'x' | b'z'))
        {
            return Err(self.tokens.error("unsupported digital value"));
        }
        if self.roundtrip {
            if raw
                .iter()
                .any(|value| matches!(value.to_ascii_lowercase(), b'x' | b'z'))
            {
                return Err(self.tokens.error("X/Z is invalid in a Q3A round-trip"));
            }
            let index = aliases[0];
            if self.seen_at_sample[index] {
                return Err(self.tokens.error("duplicate value change in a Q3A sample"));
            }
            if self.exporter == Some(Exporter::SamplingEvents)
                && self.signals[index].kind == "event"
                && raw != b"1"
            {
                return Err(self
                    .tokens
                    .error("Q3A sampling event requires an occurrence value of 1"));
            }
            self.seen_at_sample[index] = true;
        }
        charge(
            &self.tokens,
            &mut self.trace_bytes,
            width + aliases.len() * size_of::<VcdChange>() + 2 * size_of::<usize>(),
            MAX_TRACE_BYTES,
            "VCD trace budget exceeded",
        )?;
        let mut bits = String::with_capacity(width);
        bits.extend(std::iter::repeat_n(char::from(pad), width - raw.len()));
        for bit in raw.iter().map(u8::to_ascii_lowercase) {
            self.four_state |= matches!(bit, b'x' | b'z');
            bits.push(char::from(bit));
        }
        let bits: Arc<str> = bits.into();
        let sample = self.samples.last_mut().expect("ensured sample");
        sample
            .changes
            .extend(aliases.iter().map(|&signal| VcdChange {
                signal,
                bits: bits.clone(),
            }));
        Ok(())
    }
}

fn charge<R: BufRead>(
    tokens: &Tokens<R>,
    used: &mut usize,
    bytes: usize,
    limit: usize,
    message: &str,
) -> io::Result<()> {
    if bytes > limit - *used {
        return Err(tokens.error(message));
    }
    *used += bytes;
    Ok(())
}

fn identifier(mut token: String) -> String {
    if token.starts_with('\\') {
        token.remove(0);
    }
    token
}

fn decimal(text: &str) -> Option<u64> {
    (!text.is_empty() && text.bytes().all(|byte| byte.is_ascii_digit()))
        .then(|| text.parse().ok())
        .flatten()
}

fn valid_range(text: &str, width: usize) -> bool {
    let Some(range) = text
        .strip_prefix('[')
        .and_then(|range| range.strip_suffix(']'))
    else {
        return false;
    };
    let parse = |value: &str| {
        let digits = value.strip_prefix('-').unwrap_or(value);
        if !digits.is_empty() && digits.bytes().all(|byte| byte.is_ascii_digit()) {
            value.parse::<i64>().ok()
        } else {
            None
        }
    };
    if let Some((left, right)) = range.split_once(':') {
        parse(left)
            .zip(parse(right))
            .is_some_and(|(left, right)| left.abs_diff(right) == (width - 1) as u64)
    } else {
        width == 1 && parse(range).is_some()
    }
}
