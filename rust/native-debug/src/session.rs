//! The native and HTML debuggers share the versioned Q3AFORMAL session format.

use q3aformal_json::{JsonValue, parse_with_label};
use std::collections::{BTreeMap, BTreeSet};
use std::fmt::{self, Write};
use std::fs::{self, File, OpenOptions};
use std::io::{self, ErrorKind, Read, Write as _};
use std::path::Path;
use std::sync::atomic::{AtomicU64, Ordering};

const MAX_SESSION_BYTES: usize = 4 * 1024 * 1024;
const MAX_SELECTED_SIGNALS: usize = 16;
const MAX_MARKERS: usize = 128;
const SIZE_ERROR: &str = "debug session file exceeds its size limit";

/// Identity and allowed values supplied by the already verified debug session.
pub struct SessionContext<'a> {
    pub bundle: &'a str,
    pub obligation: &'a str,
    pub trace: &'a str,
    pub frame_count: u64,
    pub known_signals: &'a BTreeSet<String>,
    pub default_groups: &'a BTreeMap<String, Vec<String>>,
    pub known_sources: &'a BTreeSet<String>,
    pub default_source: &'a SourceLocation,
}

impl SessionContext<'_> {
    fn identity(&self) -> String {
        format!("q3a-debug:{}:{}", self.bundle, self.obligation)
    }
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct SourceLocation {
    pub file: String,
    pub line: usize,
    pub column: usize,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Radix {
    #[default]
    Hex,
    Binary,
    Unsigned,
}

impl Radix {
    pub fn as_str(self) -> &'static str {
        match self {
            Self::Hex => "Hex",
            Self::Binary => "Binary",
            Self::Unsigned => "Unsigned",
        }
    }

    fn parse(value: &str) -> Result<Self, String> {
        match value {
            "Hex" => Ok(Self::Hex),
            "Binary" => Ok(Self::Binary),
            "Unsigned" => Ok(Self::Unsigned),
            _ => Err("invalid debug cursor, viewport, radix, or selection size".into()),
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct DebugSessionState {
    pub frame: u64,
    pub first: Option<u64>,
    pub span: u64,
    pub signals: Vec<String>,
    pub radix: Radix,
    pub group: String,
    pub groups: BTreeMap<String, Vec<String>>,
    pub markers: Vec<u64>,
    pub source: SourceLocation,
}

impl Default for DebugSessionState {
    fn default() -> Self {
        Self {
            frame: 0,
            first: None,
            span: 32,
            signals: Vec::new(),
            radix: Radix::default(),
            group: String::new(),
            groups: BTreeMap::new(),
            markers: Vec::new(),
            source: SourceLocation::default(),
        }
    }
}

fn validate(context: &SessionContext<'_>, state: &DebugSessionState) -> Result<(), String> {
    let last_start = context.frame_count - context.frame_count.min(state.span);
    if state.frame >= context.frame_count
        || !matches!(state.span, 16 | 32 | 64)
        || state
            .first
            .is_some_and(|start| start >= context.frame_count || start > last_start)
        || state.signals.len() > MAX_SELECTED_SIGNALS
        || state.markers.len() > MAX_MARKERS
    {
        return Err("invalid debug cursor, viewport, radix, or selection size".into());
    }
    let check_members = |names: &[String]| {
        let mut seen = BTreeSet::new();
        if names
            .iter()
            .any(|name| !context.known_signals.contains(name) || !seen.insert(name))
        {
            return Err("unknown or repeated debug signal".to_owned());
        }
        Ok(())
    };
    check_members(&state.signals)?;
    for (label, members) in &state.groups {
        if label.is_empty() || label.len() > 80 {
            return Err("invalid debug group name".into());
        }
        check_members(members)?;
    }
    let mut markers = BTreeSet::new();
    if state
        .markers
        .iter()
        .any(|frame| *frame >= context.frame_count || !markers.insert(*frame))
    {
        return Err("invalid or repeated debug marker".into());
    }
    Ok(())
}

/// Read a regular session file, stopping at the codec's size limit.
pub fn read(context: &SessionContext<'_>, path: &Path) -> Result<DebugSessionState, String> {
    let io_error = |error| format!("cannot read debug session: {error}");
    if !fs::metadata(path).map_err(io_error)?.is_file() {
        return Err("debug session must be a regular file".into());
    }
    let file = File::open(path).map_err(io_error)?;
    if !file.metadata().map_err(io_error)?.is_file() {
        return Err("debug session must be a regular file".into());
    }
    let mut bytes = Vec::new();
    file.take(MAX_SESSION_BYTES as u64 + 1)
        .read_to_end(&mut bytes)
        .map_err(io_error)?;
    if bytes.len() > MAX_SESSION_BYTES {
        return Err(SIZE_ERROR.into());
    }
    let json = std::str::from_utf8(&bytes).map_err(|error| error.to_string())?;
    decode(context, json)
}

/// Decode schema 1 or 2 and validate the viewport, trace, groups, and signals.
pub fn decode(context: &SessionContext<'_>, json: &str) -> Result<DebugSessionState, String> {
    if json.len() > MAX_SESSION_BYTES {
        return Err(SIZE_ERROR.into());
    }
    let parsed = parse_with_label(json, "debug session").map_err(|error| error.to_string())?;
    let schema = parsed.at("schema")?.number()?;
    if !matches!(schema, 1 | 2) || parsed.at("key")?.string()? != context.identity() {
        return Err("debug session is incompatible with this result bundle".into());
    }
    let span = match parsed.at("span")?.string()? {
        "16" => 16,
        "32" => 32,
        "64" => 64,
        _ => return Err("invalid debug zoom span".into()),
    };
    let strings = |field: &JsonValue| -> Result<Vec<String>, String> {
        field
            .array()?
            .iter()
            .map(|value| value.string().map(str::to_owned))
            .collect()
    };
    let mut state = DebugSessionState {
        frame: parsed.at("frame")?.number()?,
        span,
        radix: Radix::parse(parsed.at("radix")?.string()?)?,
        signals: strings(parsed.at("signals")?)?,
        source: context.default_source.clone(),
        ..DebugSessionState::default()
    };
    if schema == 1 {
        state.groups.clone_from(context.default_groups);
    } else {
        if parsed.at("trace")?.string()? != context.trace {
            return Err("debug session is for another trace".into());
        }
        let first = parsed.at("viewportStart")?;
        state.first = (!first.is_null()).then(|| first.number()).transpose()?;
        state.markers = parsed
            .at("markers")?
            .array()?
            .iter()
            .map(JsonValue::number)
            .collect::<Result<_, _>>()?;
        for group in parsed.at("groups")?.array()? {
            let [label, members] = group.array()? else {
                return Err("invalid debug session group".into());
            };
            if state
                .groups
                .insert(label.string()?.to_owned(), strings(members)?)
                .is_some()
            {
                return Err("duplicate debug session group".into());
            }
        }
    }
    let fields = parsed.object()?;
    if let Some(group) = fields.get("group") {
        let name = group.string()?;
        if state.groups.contains_key(name) {
            state.group = name.to_owned();
        }
    }
    if let Some(location) = fields.get("source").filter(|location| !location.is_null()) {
        let file = location.at("file")?.string()?;
        let line = usize::try_from(location.at("line")?.number()?);
        let column = usize::try_from(location.at("column")?.number()?);
        if let (Ok(line), Ok(column)) = (line, column)
            && line > 0
            && column > 0
            && context.known_sources.contains(file)
        {
            state.source = SourceLocation {
                file: file.to_owned(),
                line,
                column,
            };
        }
    }
    validate(context, &state)?;
    Ok(state)
}

/// Serialize the canonical C++ schema-2 representation without writing a file.
pub fn encode(context: &SessionContext<'_>, state: &DebugSessionState) -> Result<String, String> {
    validate(context, state)?;
    let mut out = SessionJson(String::new());
    encode_state(&mut out, context, state).map_err(|_| SIZE_ERROR.to_owned())?;
    Ok(out.0)
}

/// Publish a complete session, replacing an existing file only if it decodes
/// against the same session context.
pub fn write(
    context: &SessionContext<'_>,
    path: &Path,
    state: &DebugSessionState,
) -> Result<(), String> {
    static NEXT_STAGE: AtomicU64 = AtomicU64::new(0);

    let data = encode(context, state)?;
    let io_error = |error| format!("cannot save debug session: {error}");
    let name = path
        .file_name()
        .ok_or("debug session path must name a file")?;
    let parent = path
        .parent()
        .filter(|parent| !parent.as_os_str().is_empty())
        .unwrap_or_else(|| Path::new("."));
    // Canonicalizing the directory keeps staging and publication beside the
    // destination and supplies an extended-length path on Windows.
    let destination = fs::canonicalize(parent).map_err(io_error)?.join(name);
    let replacing = match fs::symlink_metadata(&destination) {
        Ok(_) => {
            read(context, &destination)?;
            true
        }
        Err(error) if error.kind() == ErrorKind::NotFound => false,
        Err(error) => return Err(io_error(error)),
    };

    for _ in 0..16 {
        let mut stage = destination.as_os_str().to_os_string();
        stage.push(format!(
            ".q3a-{}-{}-tmp",
            std::process::id(),
            NEXT_STAGE.fetch_add(1, Ordering::Relaxed)
        ));
        let stage = Path::new(&stage);
        let mut file = match OpenOptions::new().write(true).create_new(true).open(stage) {
            Ok(file) => file,
            Err(error) if error.kind() == ErrorKind::AlreadyExists => continue,
            Err(error) => return Err(io_error(error)),
        };
        let ready = file
            .write_all(data.as_bytes())
            .and_then(|()| file.sync_all());
        drop(file);
        let result = ready.and_then(|()| publish(stage, &destination, replacing));
        // The stage name is already gone after a successful rename. For
        // no-replace publication on Unix it is a second link to the result.
        if result.is_err() || (cfg!(not(windows)) && !replacing) {
            let _ = fs::remove_file(stage);
        }
        return result.map_err(io_error);
    }
    Err("cannot reserve a staged debug session file".into())
}

#[cfg(windows)]
#[allow(unsafe_code)]
fn publish(stage: &Path, destination: &Path, replacing: bool) -> io::Result<()> {
    use std::os::windows::ffi::OsStrExt;
    use windows_sys::Win32::Storage::FileSystem::{
        MOVEFILE_REPLACE_EXISTING, MOVEFILE_WRITE_THROUGH, MoveFileExW,
    };

    let wide = |path: &Path| {
        path.as_os_str()
            .encode_wide()
            .chain(std::iter::once(0))
            .collect::<Vec<_>>()
    };
    let stage = wide(stage);
    let destination = wide(destination);
    let flags = MOVEFILE_WRITE_THROUGH
        | if replacing {
            MOVEFILE_REPLACE_EXISTING
        } else {
            0
        };
    // Both buffers are NUL-terminated and live through the call.
    if unsafe { MoveFileExW(stage.as_ptr(), destination.as_ptr(), flags) } == 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(())
}

#[cfg(not(windows))]
fn publish(stage: &Path, destination: &Path, replacing: bool) -> io::Result<()> {
    if replacing {
        fs::rename(stage, destination)
    } else {
        fs::hard_link(stage, destination)
    }
}

struct SessionJson(String);

impl Write for SessionJson {
    fn write_str(&mut self, value: &str) -> fmt::Result {
        if value.len() > MAX_SESSION_BYTES - self.0.len() {
            return Err(fmt::Error);
        }
        self.0.push_str(value);
        Ok(())
    }
}

impl SessionJson {
    fn quote(&mut self, value: &str) -> fmt::Result {
        self.write_char('"')?;
        for c in value.chars() {
            match c {
                '"' => self.write_str("\\\"")?,
                '\\' => self.write_str("\\\\")?,
                '\u{8}' => self.write_str("\\b")?,
                '\u{c}' => self.write_str("\\f")?,
                '\n' => self.write_str("\\n")?,
                '\r' => self.write_str("\\r")?,
                '\t' => self.write_str("\\t")?,
                '\0'..='\u{1f}' => write!(self, "\\u{:04x}", u32::from(c))?,
                _ => self.write_char(c)?,
            }
        }
        self.write_char('"')
    }

    fn strings(&mut self, items: &[String]) -> fmt::Result {
        self.write_char('[')?;
        for (index, item) in items.iter().enumerate() {
            if index != 0 {
                self.write_char(',')?;
            }
            self.quote(item)?;
        }
        self.write_char(']')
    }
}

fn encode_state(
    out: &mut SessionJson,
    context: &SessionContext<'_>,
    state: &DebugSessionState,
) -> fmt::Result {
    out.write_str("{\"schema\":2,\"key\":")?;
    out.quote(&context.identity())?;
    out.write_str(",\"trace\":")?;
    out.quote(context.trace)?;
    write!(out, ",\"frame\":{},\"signals\":", state.frame)?;
    out.strings(&state.signals)?;
    write!(out, ",\"span\":\"{}\",\"viewportStart\":", state.span)?;
    match state.first {
        Some(start) => write!(out, "{start}")?,
        None => out.write_str("null")?,
    }
    out.write_str(",\"radix\":")?;
    out.quote(state.radix.as_str())?;
    out.write_str(",\"group\":")?;
    out.quote(&state.group)?;
    out.write_str(",\"groups\":[")?;
    for (index, (label, items)) in state.groups.iter().enumerate() {
        if index != 0 {
            out.write_char(',')?;
        }
        out.write_char('[')?;
        out.quote(label)?;
        out.write_char(',')?;
        out.strings(items)?;
        out.write_char(']')?;
    }
    out.write_str("],\"markers\":[")?;
    for (index, marker) in state.markers.iter().enumerate() {
        if index != 0 {
            out.write_char(',')?;
        }
        write!(out, "{marker}")?;
    }
    out.write_str("],\"source\":{\"file\":")?;
    out.quote(&state.source.file)?;
    writeln!(
        out,
        ",\"line\":{},\"column\":{}}}}}",
        state.source.line, state.source.column
    )
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::path::PathBuf;

    // Field order, escaping, and the newline follow encode_debug_session in
    // q3aformal/prototype/source/bundle/debug_session_state.inc.
    const SCHEMA_2: &str = concat!(
        r#"{"schema":2,"key":"q3a-debug:digest:property","trace":"trace.q3atrace","frame":29,"signals":["q","u.sig"],"span":"16","viewportStart":16,"radix":"Binary","group":"bundle\tgroup","groups":[["bundle\tgroup",["u.sig"]],["trace",["q"]]],"markers":[15,30],"source":{"file":"rtl/é.sv","line":13,"column":7}}"#,
        "\n",
    );
    const SCHEMA_1: &str = r#"{"schema":1,"key":"q3a-debug:digest:property","frame":29,"signals":["q"],"span":"64","radix":"Unsigned","group":"default","source":{"file":"../unknown.sv","line":13,"column":7}}"#;

    fn with_context(test: impl FnOnce(SessionContext<'_>)) {
        let known_signals = ["q".to_owned(), "u.sig".to_owned()].into();
        let defaults = [("default".to_owned(), vec!["q".to_owned()])].into();
        let known_sources = ["rtl/é.sv".to_owned()].into();
        let source = SourceLocation {
            file: "rtl/é.sv".into(),
            line: 1,
            column: 1,
        };
        test(SessionContext {
            bundle: "digest",
            obligation: "property",
            trace: "trace.q3atrace",
            frame_count: 40,
            known_signals: &known_signals,
            default_groups: &defaults,
            known_sources: &known_sources,
            default_source: &source,
        });
    }

    struct SessionDirectory(PathBuf);

    impl SessionDirectory {
        fn new() -> Self {
            let nonce = std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos();
            let path =
                std::env::temp_dir().join(format!("q3a-session-{}-{nonce}", std::process::id()));
            fs::create_dir(&path).unwrap();
            Self(path)
        }
    }

    impl Drop for SessionDirectory {
        fn drop(&mut self) {
            let _ = fs::remove_file(self.0.join("phiên.json"));
            let _ = fs::remove_dir(&self.0);
        }
    }

    #[test]
    fn publishes_and_replaces_only_compatible_sessions() {
        with_context(|context| {
            let directory = SessionDirectory::new();
            let path = directory.0.join("phiên.json");
            let mut state = decode(&context, SCHEMA_2).unwrap();
            write(&context, &path, &state).unwrap();
            assert_eq!(fs::read_to_string(&path).unwrap(), SCHEMA_2);

            fs::write(&path, SCHEMA_1).unwrap();
            state.frame = 30;
            write(&context, &path, &state).unwrap();
            assert_eq!(read(&context, &path).unwrap(), state);
            assert_eq!(fs::read_dir(&directory.0).unwrap().count(), 1);
        });
    }

    #[test]
    fn preserves_destination_after_session_validation_failure() {
        with_context(|context| {
            let directory = SessionDirectory::new();
            let path = directory.0.join("phiên.json");
            let mut state = decode(&context, SCHEMA_2).unwrap();
            fs::write(&path, SCHEMA_2).unwrap();
            state.frame = context.frame_count;
            assert!(write(&context, &path, &state).is_err());
            assert_eq!(fs::read_to_string(&path).unwrap(), SCHEMA_2);
            state.frame = 30;

            let other_bundle = SCHEMA_2.replace("q3a-debug:digest:", "q3a-debug:other:");
            for existing in ["// unrelated source", &other_bundle] {
                fs::write(&path, existing).unwrap();
                assert!(write(&context, &path, &state).is_err());
                assert_eq!(fs::read_to_string(&path).unwrap(), existing);
                assert_eq!(fs::read_dir(&directory.0).unwrap().count(), 1);
            }
        });
    }

    #[test]
    fn schema_two_matches_canonical_cpp_field_order() {
        with_context(|context| {
            let state = decode(&context, SCHEMA_2).unwrap();
            assert_eq!(state.radix, Radix::Binary);
            assert_eq!(state.source.line, 13);
            assert_eq!(state.first, Some(16));
            assert_eq!(state.markers, [15, 30]);
            assert_eq!(encode(&context, &state).unwrap(), SCHEMA_2);
        });
    }

    #[test]
    fn schema_one_retains_verified_source_and_groups() {
        with_context(|context| {
            let state = decode(&context, SCHEMA_1).unwrap();
            assert_eq!(&state.source, context.default_source);
            assert_eq!(&state.groups, context.default_groups);
            assert_eq!(state.group, "default");
            assert_eq!(state.first, None);
            assert!(state.markers.is_empty());
            assert_eq!(
                state,
                decode(&context, &encode(&context, &state).unwrap()).unwrap()
            );
        });
    }

    #[test]
    fn rejects_incompatible_and_invalid_session_data() {
        with_context(|context| {
            for (from, to) in [
                ("q3a-debug:digest:", "q3a-debug:other:"),
                ("trace.q3atrace", "other.q3atrace"),
                ("\"schema\":2", "\"schema\":3"),
                ("\"frame\":29", "\"frame\":40"),
                ("\"viewportStart\":16", "\"viewportStart\":25"),
                ("\"span\":\"16\"", "\"span\":\"17\""),
                ("\"markers\":[15,30]", "\"markers\":[15,15]"),
                ("\"signals\":[\"q\",\"u.sig\"]", "\"signals\":[\"q\",\"q\"]"),
                (
                    "\"signals\":[\"q\",\"u.sig\"]",
                    "\"signals\":[\"q\",\"unknown\"]",
                ),
                ("[\"trace\",[\"q\"]]", "[\"bundle\\tgroup\",[\"q\"]]"),
            ] {
                let modified = SCHEMA_2.replace(from, to);
                assert_ne!(modified, SCHEMA_2, "{from}");
                assert!(decode(&context, &modified).is_err(), "{from}");
            }
            assert_eq!(
                decode(&context, &" ".repeat(MAX_SESSION_BYTES + 1)).unwrap_err(),
                SIZE_ERROR
            );
            let mut state = decode(&context, SCHEMA_2).unwrap();
            state.source.file = "a".repeat(MAX_SESSION_BYTES);
            assert_eq!(encode(&context, &state).unwrap_err(), SIZE_ERROR);
        });
    }
}
