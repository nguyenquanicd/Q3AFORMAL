//! Random-access reader for released Q3ATRC1 and Q3ATRC2 traces.

use q3aformal_four_state::PackedValue;
use std::collections::HashSet;
use std::fs::File;
use std::io::{self, BufReader, Read, Seek, SeekFrom, Write};
use std::path::Path;

const BLOCK_FRAMES: u64 = 256;
const MAX_FRAMES: u64 = 10_001;
const MAX_SIGNALS: u64 = 100_000;
const MAX_NAME: usize = 4096;
const MAX_DICTIONARY_BYTES: usize = 16 * 1024 * 1024;

#[derive(Debug, PartialEq, Eq)]
pub struct IndexedSignal {
    pub name: String,
    pub width: usize,
}

/// Trace dictionary and block directory. Signal records are read on demand.
pub struct IndexedTrace<R> {
    input: R,
    frame_count: u64,
    candidate_frame: u64,
    property: String,
    signals: Vec<IndexedSignal>,
    blocks: Vec<u64>,
}

pub fn open_indexed_trace(path: impl AsRef<Path>) -> io::Result<IndexedTrace<BufReader<File>>> {
    let path = path.as_ref();
    let cannot_open = || io::Error::new(io::ErrorKind::InvalidInput, "cannot open trace input");
    if !std::fs::metadata(path)
        .map_err(|_| cannot_open())?
        .is_file()
    {
        return Err(cannot_open());
    }
    IndexedTrace::new(BufReader::new(File::open(path).map_err(|_| cannot_open())?))
}

/// Stream a JSON window from a seekable trace. An empty selection uses dictionary order.
pub fn write_indexed_window(
    input: impl Read + Seek,
    output: impl Write,
    first: u64,
    last: u64,
    names: &[&str],
) -> io::Result<()> {
    IndexedTrace::new(input)?.write_window(output, first, last, names)
}

impl<R: Read + Seek> IndexedTrace<R> {
    pub fn new(mut input: R) -> io::Result<Self> {
        let size = input
            .seek(SeekFrom::End(0))
            .map_err(|_| invalid("cannot determine file length"))?;
        seek(&mut input, 0)?;
        let mut magic = [0; 8];
        input
            .read_exact(&mut magic)
            .map_err(|_| invalid("unsupported format"))?;
        let maximum_width = match &magic {
            b"Q3ATRC1\n" => 64,
            b"Q3ATRC2\n" => PackedValue::MAX_WIDTH,
            _ => return Err(invalid("unsupported format")),
        };
        let frame_count = read_number::<8>(&mut input)?;
        let candidate_frame = read_number::<8>(&mut input)?;
        let signal_count = read_number::<4>(&mut input)?;
        if frame_count == 0
            || frame_count > MAX_FRAMES
            || candidate_frame >= frame_count
            || signal_count == 0
            || signal_count > MAX_SIGNALS
        {
            return Err(invalid("invalid dimensions"));
        }
        let mut dictionary_bytes = 0;
        let property = read_name(&mut input, &mut dictionary_bytes)?;
        let mut signals: Vec<IndexedSignal> = Vec::with_capacity(signal_count as usize);
        let mut minimum_body = 0;
        for _ in 0..signal_count {
            let name = read_name(&mut input, &mut dictionary_bytes)?;
            let width = read_number::<4>(&mut input)? as usize;
            if !(1..=maximum_width).contains(&width)
                || signals.last().is_some_and(|previous| previous.name >= name)
            {
                return Err(invalid("invalid width or unordered signal dictionary"));
            }
            minimum_body += record_bytes(width);
            signals.push(IndexedSignal { name, width });
        }
        let dictionary_end = input
            .stream_position()
            .map_err(|_| invalid("truncated dictionary"))?;
        let block_count = frame_count.div_ceil(BLOCK_FRAMES);
        let index_start = size
            .checked_sub((block_count + 1) * 8)
            .filter(|&start| start >= dictionary_end)
            .ok_or_else(|| invalid("truncated block index"))?;
        seek(&mut input, index_start)?;
        let minimum_block = (signal_count + 1) * 8 + minimum_body;
        let mut blocks = Vec::with_capacity((block_count + 1) as usize);
        for index in 0..=block_count {
            let offset = read_number::<8>(&mut input)?;
            if offset > index_start
                || (index == 0 && offset != dictionary_end)
                || blocks.last().is_some_and(|&previous| {
                    offset
                        .checked_sub(previous)
                        .is_none_or(|length| length < minimum_block)
                })
            {
                return Err(invalid("invalid block offset"));
            }
            blocks.push(offset);
        }
        if blocks.last() != Some(&index_start) {
            return Err(invalid("invalid block index boundary"));
        }
        Ok(Self {
            input,
            frame_count,
            candidate_frame,
            property,
            signals,
            blocks,
        })
    }

    pub fn frame_count(&self) -> u64 {
        self.frame_count
    }
    pub fn candidate_frame(&self) -> u64 {
        self.candidate_frame
    }
    pub fn property(&self) -> &str {
        &self.property
    }
    pub fn signals(&self) -> &[IndexedSignal] {
        &self.signals
    }

    /// Stream Q3A-TRACE-WINDOW-1. A read error may leave partial JSON in the writer.
    pub fn write_window(
        &mut self,
        mut output: impl Write,
        first: u64,
        last: u64,
        names: &[&str],
    ) -> io::Result<()> {
        self.write_window_json(&mut output, first, last, names)?;
        output.write_all(b"\n")
    }

    /// Stream the same JSON window without a trailing line ending.
    pub fn write_window_json(
        &mut self,
        mut output: impl Write,
        first: u64,
        last: u64,
        names: &[&str],
    ) -> io::Result<()> {
        if first > last || last >= self.frame_count {
            return Err(invalid("window exceeds the trace frame range"));
        }
        let mut selected = Vec::new();
        let mut seen = HashSet::new();
        for &name in names {
            let id = self
                .signals
                .binary_search_by(|signal| signal.name.as_str().cmp(name))
                .map_err(|_| invalid("unknown signal selection"))?;
            if !seen.insert(id) {
                return Err(invalid("duplicate signal selection"));
            }
            selected.push(id);
        }
        if selected.is_empty() {
            selected.extend(0..self.signals.len());
        }
        write!(output, "{{\"schema\":\"Q3A-TRACE-WINDOW-1\",\"property\":")?;
        write_quoted(&mut output, &self.property)?;
        write!(
            output,
            ",\"candidate_frame\":{},\"frame_count\":{},\"first\":{first},\"last\":{last},\"signals\":[",
            self.candidate_frame, self.frame_count
        )?;
        for (index, id) in selected.into_iter().enumerate() {
            if index != 0 {
                output.write_all(b",")?;
            }
            let signal = &self.signals[id];
            write!(output, "{{\"id\":{id},\"name\":")?;
            write_quoted(&mut output, &signal.name)?;
            write!(output, ",\"width\":{},\"changes\":[", signal.width)?;
            self.write_changes(&mut output, id, first, last)?;
            output.write_all(b"]}")?;
        }
        output.write_all(b"]}")
    }

    fn write_changes(
        &mut self,
        output: &mut impl Write,
        id: usize,
        first: u64,
        last: u64,
    ) -> io::Result<()> {
        let mut first_change = true;
        self.visit_signal_window(id, first, last, |frame, value| {
            if !first_change {
                output.write_all(b",")?;
            }
            first_change = false;
            write!(output, "[{frame},\"0x{}\"]", value.hex())
        })
    }

    /// Visit the value at the start of a window and subsequent distinct values.
    pub fn visit_signal_window(
        &mut self,
        id: usize,
        first: u64,
        last: u64,
        mut visit: impl FnMut(u64, &PackedValue) -> io::Result<()>,
    ) -> io::Result<()> {
        if id >= self.signals.len() {
            return Err(invalid("unknown signal selection"));
        }
        if first > last || last >= self.frame_count {
            return Err(invalid("window exceeds the trace frame range"));
        }
        let mut last_emitted = None;
        let mut emit = |frame, value: &PackedValue| {
            if last_emitted.as_ref() != Some(value) {
                visit(frame, value)?;
                last_emitted = Some(value.clone());
            }
            Ok::<(), io::Error>(())
        };
        for block in first / BLOCK_FRAMES..=last / BLOCK_FRAMES {
            let base = block * BLOCK_FRAMES;
            let window_first = first.max(base);
            let mut value = PackedValue::default();
            let mut emitted_start = false;
            self.visit_series(block as usize, id, |offset, next| {
                let frame = base + offset;
                if frame > window_first && !emitted_start {
                    emit(window_first, &value)?;
                    emitted_start = true;
                }
                if frame > window_first && frame <= last {
                    emit(frame, &next)?;
                }
                value = next;
                Ok(())
            })?;
            if !emitted_start {
                emit(window_first, &value)?;
            }
        }
        Ok(())
    }

    /// Visit validated raw records for one signal, including every block's initial value.
    pub fn visit_signal_changes(
        &mut self,
        id: usize,
        mut visit: impl FnMut(u64, PackedValue) -> io::Result<()>,
    ) -> io::Result<()> {
        if id >= self.signals.len() {
            return Err(invalid("unknown signal selection"));
        }
        for block in 0..self.blocks.len() - 1 {
            self.visit_series(block, id, |offset, value| {
                visit(block as u64 * BLOCK_FRAMES + offset, value)
            })?;
        }
        Ok(())
    }

    /// Find the next or previous transition strictly after or before a cursor.
    /// A block's initial record only counts when it differs from the preceding
    /// block's final value. The search reads only the selected signal series.
    pub fn find_signal_change(
        &mut self,
        id: usize,
        cursor: u64,
        forward: bool,
    ) -> io::Result<Option<u64>> {
        if cursor >= self.frame_count {
            return Err(invalid("cursor exceeds the trace frame range"));
        }
        if id >= self.signals.len() {
            return Err(invalid("unknown signal selection"));
        }
        let mut block = (cursor / BLOCK_FRAMES) as usize;
        if forward {
            let mut value = None;
            for current in block..self.blocks.len() - 1 {
                let base = current as u64 * BLOCK_FRAMES;
                let mut next = None;
                self.visit_series(current, id, |offset, sample| {
                    let frame = base + offset;
                    if next.is_none()
                        && frame > cursor
                        && value.as_ref().is_some_and(|v| v != &sample)
                    {
                        next = Some(frame);
                    }
                    value = Some(sample);
                    Ok(())
                })?;
                if next.is_some() {
                    return Ok(next);
                }
            }
            return Ok(None);
        }

        let summarize = |trace: &mut Self, block: usize| {
            let base = block as u64 * BLOCK_FRAMES;
            let mut first = PackedValue::default();
            let mut last = PackedValue::default();
            let mut interior = None;
            trace.visit_series(block, id, |offset, sample| {
                if offset == 0 {
                    first = sample.clone();
                } else if base + offset < cursor {
                    interior = Some(base + offset);
                }
                last = sample;
                Ok(())
            })?;
            Ok::<_, io::Error>((first, last, interior))
        };
        let (mut anchor, _, mut previous) = summarize(self, block)?;
        while previous.is_none() && block > 0 {
            let base = block as u64 * BLOCK_FRAMES;
            let (first, last, interior) = summarize(self, block - 1)?;
            if base < cursor && anchor != last {
                return Ok(Some(base));
            }
            block -= 1;
            anchor = first;
            previous = interior;
        }
        Ok(previous)
    }

    fn visit_series(
        &mut self,
        block: usize,
        id: usize,
        mut visit: impl FnMut(u64, PackedValue) -> io::Result<()>,
    ) -> io::Result<()> {
        let start = self.blocks[block];
        let table = self.blocks[block + 1] - (self.signals.len() as u64 + 1) * 8;
        seek(&mut self.input, table + id as u64 * 8)?;
        let begin = read_number::<8>(&mut self.input)?;
        let end = read_number::<8>(&mut self.input)?;
        let end_limit = table - start;
        let length = end.saturating_sub(begin);
        let width = self.signals[id].width;
        let bytes_per_record = record_bytes(width);
        let samples = BLOCK_FRAMES.min(self.frame_count - block as u64 * BLOCK_FRAMES);
        if end > end_limit
            || length == 0
            || length % bytes_per_record != 0
            || length / bytes_per_record > samples
            || (id == 0 && begin != 0)
            || (id + 1 == self.signals.len() && end != end_limit)
        {
            return Err(invalid("invalid signal record offsets"));
        }
        seek(&mut self.input, start + begin)?;
        let mut previous = None;
        let mut limbs = [0; PackedValue::MAX_WIDTH / 64];
        for _ in 0..length / bytes_per_record {
            let frame = read_number::<4>(&mut self.input)?;
            for word in &mut limbs[..width.div_ceil(64)] {
                *word = read_number::<8>(&mut self.input)?;
            }
            let value = PackedValue::from_limbs(width, |index| limbs[index])
                .map_err(|error| io::Error::new(io::ErrorKind::InvalidData, error.to_string()))?;
            if frame >= samples || previous.map_or(frame != 0, |prior| frame <= prior) {
                return Err(invalid("invalid signal change record"));
            }
            previous = Some(frame);
            visit(frame, value)?;
        }
        Ok(())
    }
}

fn record_bytes(width: usize) -> u64 {
    4 + 8 * width.div_ceil(64) as u64
}

fn seek(input: &mut impl Seek, offset: u64) -> io::Result<()> {
    input
        .seek(SeekFrom::Start(offset))
        .map_err(|_| invalid("cannot seek to record"))?;
    Ok(())
}

fn read_number<const N: usize>(input: &mut impl Read) -> io::Result<u64> {
    let mut bytes = [0; 8];
    input
        .read_exact(&mut bytes[..N])
        .map_err(|_| invalid("truncated integer"))?;
    Ok(u64::from_le_bytes(bytes))
}

fn read_name(input: &mut impl Read, dictionary_bytes: &mut usize) -> io::Result<String> {
    let length = read_number::<4>(input)? as usize;
    if length > MAX_NAME || length > MAX_DICTIONARY_BYTES - *dictionary_bytes {
        return Err(invalid("dictionary size limit exceeded"));
    }
    let mut bytes = vec![0; length];
    if input.read_exact(&mut bytes).is_err()
        || bytes.is_empty()
        || !bytes.iter().all(u8::is_ascii_graphic)
    {
        return Err(invalid("invalid signal or property name"));
    }
    *dictionary_bytes += length;
    Ok(String::from_utf8(bytes).expect("validated ASCII"))
}

fn write_quoted(output: &mut impl Write, text: &str) -> io::Result<()> {
    let mut escaped = Vec::with_capacity(text.len() + 2);
    escaped.push(b'"');
    for byte in text.bytes() {
        if matches!(byte, b'\\' | b'"') {
            escaped.push(b'\\');
        }
        escaped.push(byte);
    }
    escaped.push(b'"');
    output.write_all(&escaped)
}

fn invalid(message: &str) -> io::Error {
    io::Error::new(
        io::ErrorKind::InvalidData,
        format!("indexed trace: {message}"),
    )
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::Cursor;

    fn trace_fixture() -> Vec<u8> {
        let mut bytes = b"Q3ATRC1\n".to_vec();
        bytes.extend(770_u64.to_le_bytes());
        bytes.extend(520_u64.to_le_bytes());
        bytes.extend(1_u32.to_le_bytes());
        for name in *b"pq" {
            bytes.extend(1_u32.to_le_bytes());
            bytes.push(name);
        }
        bytes.extend(1_u32.to_le_bytes());
        let mut blocks = Vec::new();
        let series: &[&[(u32, u64)]] =
            &[&[(0, 0), (10, 1)], &[(0, 1)], &[(0, 0), (8, 1)], &[(0, 1)]];
        for records in series {
            let start = bytes.len() as u64;
            blocks.push(start);
            for &(offset, value) in *records {
                bytes.extend(offset.to_le_bytes());
                bytes.extend(value.to_le_bytes());
            }
            let length = bytes.len() as u64 - start;
            bytes.extend(0_u64.to_le_bytes());
            bytes.extend(length.to_le_bytes());
        }
        blocks.push(bytes.len() as u64);
        for offset in blocks {
            bytes.extend(offset.to_le_bytes());
        }
        bytes
    }

    #[test]
    fn searches_strictly_and_skips_repeated_block_anchors() {
        let mut trace = IndexedTrace::new(Cursor::new(trace_fixture())).unwrap();
        for (cursor, forward, expected) in [
            (0, false, None),
            (0, true, Some(10)),
            (10, false, None),
            (10, true, Some(512)),
            (256, false, Some(10)),
            (256, true, Some(512)),
            (512, false, Some(10)),
            (512, true, Some(520)),
            (520, false, Some(512)),
            (520, true, None),
            (769, false, Some(520)),
            (769, true, None),
        ] {
            assert_eq!(
                trace.find_signal_change(0, cursor, forward).unwrap(),
                expected
            );
        }
        assert!(trace.find_signal_change(0, 770, true).is_err());
        assert!(trace.find_signal_change(1, 0, true).is_err());
    }

    #[test]
    fn validates_searched_blocks_before_returning_a_transition() {
        let mut trace = IndexedTrace::new(Cursor::new(trace_fixture())).unwrap();
        let final_block = trace.blocks[3] as usize;
        trace.input.get_mut()[final_block] = 1;
        assert_eq!(trace.find_signal_change(0, 512, true).unwrap(), Some(520));
        assert!(trace.find_signal_change(0, 520, true).is_err());
        assert!(trace.find_signal_change(0, 769, false).is_err());

        let mut trace = IndexedTrace::new(Cursor::new(trace_fixture())).unwrap();
        let search_block = trace.blocks[2] as usize;
        trace.input.get_mut()[search_block + 12] = 0; // Out-of-order record after the anchor.
        assert!(trace.find_signal_change(0, 256, true).is_err());
        assert!(trace.find_signal_change(0, 768, false).is_err());
    }
}
