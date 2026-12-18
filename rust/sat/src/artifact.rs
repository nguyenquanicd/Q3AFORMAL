//! Schema-2 identity and framing for independently checked DRAT artifacts.

use crate::drat::{
    verify_drat_cnf_with_line_buffer, verify_drat_cnf_with_line_buffer_memory,
    verify_drat_with_line_buffer,
};
use crate::{
    Cnf, DratCheckResult, DratLimits, HashError, read_dimacs_reader,
    read_dimacs_reader_with_memory, sha256_reader,
};
use std::io::{self, BufRead, BufReader, Cursor, Read, Write};

pub const CHECKER_ID: &str = "q3a-drat-checker-0.2";
pub const ARTIFACT_SCHEMA: u32 = 2;

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct ArtifactMetadata {
    pub query_kind: String,
    pub checker_id: String,
    pub model_sha256: String,
    pub query_sha256: String,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct ArtifactResult {
    pub accepted: bool,
    pub proof_records: u64,
    pub message: String,
    pub resource_limited: bool,
}

impl From<DratCheckResult> for ArtifactResult {
    fn from(result: DratCheckResult) -> Self {
        Self {
            accepted: result.accepted,
            proof_records: result.proof_records,
            message: result.message,
            resource_limited: result.resource_limited,
        }
    }
}

fn invalid(message: impl Into<String>) -> ArtifactResult {
    ArtifactResult {
        accepted: false,
        proof_records: 0,
        message: message.into(),
        resource_limited: false,
    }
}

fn resource_limit(message: impl Into<String>) -> ArtifactResult {
    ArtifactResult {
        accepted: false,
        proof_records: 0,
        message: message.into(),
        resource_limited: true,
    }
}

fn valid_digest(text: &str) -> bool {
    text.len() == 64 && text.bytes().all(|byte| byte.is_ascii_hexdigit())
}

fn valid_query_kind(text: &str) -> bool {
    let bytes = text.as_bytes();
    !bytes.is_empty()
        && bytes.len() <= 64
        && bytes[0].is_ascii_lowercase()
        && bytes
            .iter()
            .all(|byte| byte.is_ascii_lowercase() || byte.is_ascii_digit() || *byte == b'-')
}

fn valid_checker_id(text: &str) -> bool {
    let bytes = text.as_bytes();
    !bytes.is_empty()
        && bytes.len() <= 64
        && bytes[0].is_ascii_lowercase()
        && bytes.iter().all(|byte| {
            byte.is_ascii_lowercase() || byte.is_ascii_digit() || *byte == b'-' || *byte == b'.'
        })
}

fn validate_metadata(metadata: &ArtifactMetadata) -> Result<(), &'static str> {
    if !valid_query_kind(&metadata.query_kind) {
        return Err("invalid proof query kind");
    }
    if !valid_checker_id(&metadata.checker_id) {
        return Err("invalid proof checker identity");
    }
    if !valid_digest(&metadata.model_sha256) {
        return Err("model_sha256 must contain 64 hexadecimal digits");
    }
    if !valid_digest(&metadata.query_sha256) {
        return Err("query_sha256 must contain 64 hexadecimal digits");
    }
    Ok(())
}

/// Build schema-2 metadata from the exact serialized T-IR and query CNF byte
/// streams. The caller must supply the same bytes that define the proof query.
pub fn artifact_metadata_for_inputs<M: Read, Q: Read>(
    query_kind: impl Into<String>,
    serialized_tir: M,
    query_cnf: Q,
) -> Result<ArtifactMetadata, HashError> {
    Ok(ArtifactMetadata {
        query_kind: query_kind.into(),
        checker_id: CHECKER_ID.to_owned(),
        model_sha256: sha256_reader(serialized_tir)?,
        query_sha256: sha256_reader(query_cnf)?,
    })
}

/// Apply the product's larger ceilings for sampled four-state proof queries.
pub fn artifact_checker_limits(query_kind: &str) -> DratLimits {
    let mut limits = DratLimits::default();
    if matches!(
        query_kind,
        "four-state-sampled-exact" | "four-state-sampled-sva" | "four-state-sampled-cover"
    ) {
        limits.maximum_variables = 2_000_000;
        limits.maximum_cnf_clauses = 4_000_000;
        limits.maximum_cnf_literals = 12_000_000;
    }
    limits
}

/// Write the schema-2 envelope around an already staged textual DRAT body.
/// This function frames bytes only; callers must check a proof before use.
pub fn write_drat_artifact<W: Write>(
    records: &[u8],
    record_count: u64,
    metadata: &ArtifactMetadata,
    output: W,
) -> ArtifactResult {
    write_drat_artifact_stream(Cursor::new(records), record_count, metadata, output)
}

/// Stream a previously staged DRAT body into a schema-2 artifact without
/// buffering another copy. Callers must discard the output unless this
/// returns `accepted: true`.
pub fn write_drat_artifact_stream<R: Read, W: Write>(
    mut records: R,
    record_count: u64,
    metadata: &ArtifactMetadata,
    mut output: W,
) -> ArtifactResult {
    if let Err(message) = validate_metadata(metadata) {
        return invalid(message);
    }
    if record_count == 0 {
        return invalid("artifact requires at least one proof record");
    }
    let result = (|| -> io::Result<()> {
        writeln!(output, "Q3A_DRAT_ARTIFACT {ARTIFACT_SCHEMA}")?;
        writeln!(output, "query_kind {}", metadata.query_kind)?;
        writeln!(output, "checker_id {}", metadata.checker_id)?;
        writeln!(output, "model_sha256 {}", metadata.model_sha256)?;
        writeln!(output, "query_sha256 {}", metadata.query_sha256)?;
        writeln!(output, "proof_records {record_count}")?;
        writeln!(output, "proof_begin")?;
        io::copy(&mut records, &mut output)?;
        writeln!(output, "proof_end")?;
        output.flush()
    })();
    match result {
        Ok(()) => ArtifactResult {
            accepted: true,
            proof_records: record_count,
            message: "proof artifact written".to_owned(),
            resource_limited: false,
        },
        Err(error) => invalid(format!("failed while writing proof artifact: {error}")),
    }
}

fn normalized(line: &[u8]) -> &[u8] {
    line.strip_suffix(b"\r").unwrap_or(line)
}

fn read_artifact_line<R: BufRead>(
    reader: &mut R,
    line: &mut Vec<u8>,
    limits: DratLimits,
    memory_check: Option<&dyn Fn(u64) -> Result<(), String>>,
) -> Result<bool, ArtifactResult> {
    line.clear();
    loop {
        let available = reader
            .fill_buf()
            .map_err(|error| invalid(format!("failed to read proof artifact: {error}")))?;
        if available.is_empty() {
            return Ok(!line.is_empty());
        }
        let newline = available.iter().position(|byte| *byte == b'\n');
        let bytes_to_consume = newline.map_or(available.len(), |index| index + 1);
        let content_bytes = bytes_to_consume - usize::from(newline.is_some());
        let line_bytes = line.len().checked_add(content_bytes).ok_or_else(|| {
            resource_limit("DRAT checker line byte limit exceeded in proof artifact")
        })?;
        if line_bytes > limits.maximum_line_bytes {
            return Err(resource_limit(
                "DRAT checker line byte limit exceeded in proof artifact",
            ));
        }
        let line_bytes_u64 = u64::try_from(line_bytes)
            .map_err(|_| resource_limit("DRAT checker memory size overflow"))?;
        if limits.maximum_memory_bytes != 0 && line_bytes_u64 > limits.maximum_memory_bytes {
            return Err(resource_limit(
                "DRAT checker memory limit exceeded in proof artifact line buffer",
            ));
        }
        let requested_capacity = line
            .len()
            .checked_add(bytes_to_consume)
            .ok_or_else(|| resource_limit("DRAT checker memory size overflow"))?;
        let pending_bytes = requested_capacity.saturating_sub(line.capacity()) as u64;
        if pending_bytes != 0
            && let Some(check) = memory_check
        {
            check(pending_bytes).map_err(|message| {
                resource_limit(format!("DRAT checker memory budget: {message}"))
            })?;
        }
        line.try_reserve_exact(bytes_to_consume)
            .map_err(|_| resource_limit("DRAT checker proof artifact line allocation failed"))?;
        line.extend_from_slice(&available[..bytes_to_consume]);
        reader.consume(bytes_to_consume);
        if newline.is_some() {
            line.pop();
            return Ok(true);
        }
    }
}

fn field_value(line: &[u8], expected_name: &str) -> Result<String, ArtifactResult> {
    let mut fields = line
        .split(|byte| byte.is_ascii_whitespace())
        .filter(|field| !field.is_empty());
    let (Some(name), Some(value)) = (fields.next(), fields.next()) else {
        return Err(invalid(format!(
            "expected proof artifact field '{expected_name}'"
        )));
    };
    if fields.next().is_some() || name != expected_name.as_bytes() {
        return Err(invalid(format!(
            "expected proof artifact field '{expected_name}'"
        )));
    }
    let maximum_value_bytes = if expected_name == "proof_records" {
        20
    } else {
        64
    };
    if value.len() > maximum_value_bytes {
        return Err(if expected_name == "proof_records" {
            invalid("malformed proof_records count")
        } else {
            invalid(match expected_name {
                "query_kind" => "invalid proof query kind",
                "checker_id" => "invalid proof checker identity",
                "model_sha256" => "model_sha256 must contain 64 hexadecimal digits",
                "query_sha256" => "query_sha256 must contain 64 hexadecimal digits",
                _ => "invalid proof artifact field value",
            })
        });
    }
    String::from_utf8(value.to_vec()).map_err(|_| {
        invalid(format!(
            "invalid ASCII value for proof artifact field '{expected_name}'"
        ))
    })
}

fn parse_record_count(text: &str) -> Result<u64, ArtifactResult> {
    if text.is_empty() || !text.bytes().all(|byte| byte.is_ascii_digit()) {
        return Err(invalid("malformed proof_records count"));
    }
    text.parse::<u64>()
        .map_err(|_| invalid("malformed proof_records count"))
}

fn parse_stream_metadata_field<R: BufRead>(
    reader: &mut R,
    line: &mut Vec<u8>,
    expected_name: &str,
    limits: DratLimits,
    memory_check: Option<&dyn Fn(u64) -> Result<(), String>>,
) -> Result<String, ArtifactResult> {
    if !read_artifact_line(reader, line, limits, memory_check)? {
        return Err(invalid("truncated proof artifact metadata"));
    }
    field_value(normalized(line), expected_name)
}

fn verify_artifact_with_checker<R: Read, F>(
    artifact: R,
    expected_metadata: &ArtifactMetadata,
    limits: DratLimits,
    checker: F,
) -> ArtifactResult
where
    F: FnOnce(u64, &mut dyn FnMut(&mut Vec<u8>) -> Result<bool, (String, bool)>) -> DratCheckResult,
{
    let memory_check: Option<&dyn Fn(u64) -> Result<(), String>> = None;
    verify_artifact_with_checker_memory(
        artifact,
        expected_metadata,
        limits,
        memory_check,
        |records, next_line, _| checker(records, next_line),
    )
}

fn verify_artifact_with_checker_memory<R: Read, F>(
    artifact: R,
    expected_metadata: &ArtifactMetadata,
    limits: DratLimits,
    memory_check: Option<&dyn Fn(u64) -> Result<(), String>>,
    checker: F,
) -> ArtifactResult
where
    F: FnOnce(
        u64,
        &mut dyn FnMut(&mut Vec<u8>) -> Result<bool, (String, bool)>,
        Option<&dyn Fn(u64) -> Result<(), String>>,
    ) -> DratCheckResult,
{
    if let Err(message) = validate_metadata(expected_metadata) {
        return invalid(message);
    }
    let mut reader = BufReader::new(artifact);
    let mut line = Vec::new();
    let expected_schema = format!("Q3A_DRAT_ARTIFACT {ARTIFACT_SCHEMA}");
    match read_artifact_line(&mut reader, &mut line, limits, memory_check) {
        Ok(true) if normalized(&line) == expected_schema.as_bytes() => {}
        Err(error) => return error,
        _ => return invalid("unsupported or missing Q3A DRAT artifact schema"),
    }

    let actual = ArtifactMetadata {
        query_kind: match parse_stream_metadata_field(
            &mut reader,
            &mut line,
            "query_kind",
            limits,
            memory_check,
        ) {
            Ok(value) => value,
            Err(error) => return error,
        },
        checker_id: match parse_stream_metadata_field(
            &mut reader,
            &mut line,
            "checker_id",
            limits,
            memory_check,
        ) {
            Ok(value) => value,
            Err(error) => return error,
        },
        model_sha256: match parse_stream_metadata_field(
            &mut reader,
            &mut line,
            "model_sha256",
            limits,
            memory_check,
        ) {
            Ok(value) => value,
            Err(error) => return error,
        },
        query_sha256: match parse_stream_metadata_field(
            &mut reader,
            &mut line,
            "query_sha256",
            limits,
            memory_check,
        ) {
            Ok(value) => value,
            Err(error) => return error,
        },
    };
    let count_text = match parse_stream_metadata_field(
        &mut reader,
        &mut line,
        "proof_records",
        limits,
        memory_check,
    ) {
        Ok(value) => value,
        Err(error) => return error,
    };
    let declared_records = match parse_record_count(&count_text) {
        Ok(value) => value,
        Err(error) => return error,
    };
    if declared_records > limits.maximum_proof_records {
        return resource_limit("DRAT checker proof record limit exceeded");
    }
    if let Err(message) = validate_metadata(&actual) {
        return invalid(message);
    }
    if actual.query_kind != expected_metadata.query_kind {
        return invalid("proof query kind does not match the expected obligation");
    }
    if actual.checker_id != expected_metadata.checker_id {
        return invalid("proof checker identity does not match the expected checker");
    }
    if actual.model_sha256 != expected_metadata.model_sha256 {
        return invalid("proof model hash does not match the expected model");
    }
    if actual.query_sha256 != expected_metadata.query_sha256 {
        return invalid("proof query hash does not match the exact CNF query");
    }

    match read_artifact_line(&mut reader, &mut line, limits, memory_check) {
        Err(error) => return error,
        Ok(false) => return invalid("proof artifact is missing proof_begin"),
        Ok(true) if normalized(&line) == b"proof_begin" => {}
        Ok(true) => return invalid("proof artifact is missing proof_begin"),
    }

    let mut proof_end_seen = false;
    let mut next_line = |proof_line: &mut Vec<u8>| {
        if !read_artifact_line(&mut reader, proof_line, limits, memory_check)
            .map_err(|error| (error.message, error.resource_limited))?
        {
            return Err(("proof artifact is missing proof_end".to_owned(), false));
        }
        if normalized(proof_line) == b"proof_end" {
            proof_end_seen = true;
            while read_artifact_line(&mut reader, proof_line, limits, memory_check)
                .map_err(|error| (error.message, error.resource_limited))?
            {
                if !normalized(proof_line).is_empty() {
                    return Err(("unexpected data after proof_end".to_owned(), false));
                }
            }
            return Ok(false);
        }
        Ok(true)
    };
    let result = checker(declared_records, &mut next_line, memory_check);
    if result.accepted && !proof_end_seen {
        return invalid("DRAT proof rejected: proof artifact is missing proof_end");
    }
    if result.accepted {
        ArtifactResult {
            accepted: true,
            proof_records: result.proof_records,
            message: "proof artifact identity and DRAT proof accepted".to_owned(),
            resource_limited: false,
        }
    } else {
        let prefix = if result.resource_limited {
            "DRAT checker resource limit: "
        } else {
            "DRAT proof rejected: "
        };
        ArtifactResult {
            accepted: false,
            proof_records: result.proof_records,
            message: format!("{prefix}{}", result.message),
            resource_limited: result.resource_limited,
        }
    }
}

/// Validate schema, metadata identity, declared record count and DRAT body
/// from a reader. Only one bounded line of the artifact is buffered at a time.
pub fn verify_drat_artifact_from_reader<R: Read>(
    cnf: &[u8],
    artifact: R,
    expected_metadata: &ArtifactMetadata,
    limits: DratLimits,
) -> ArtifactResult {
    verify_artifact_with_checker(artifact, expected_metadata, limits, |records, next_line| {
        verify_drat_with_line_buffer(cnf, limits, Some(records), next_line)
    })
}

/// Parse DIMACS incrementally and verify a streamed schema-2 artifact against
/// the resulting normalized formula. This avoids retaining the input CNF bytes
/// after parsing, which matters for comment-heavy queries and memory limits.
pub fn verify_drat_artifact_with_cnf_reader<C: BufRead, A: Read>(
    query_cnf: C,
    artifact: A,
    expected_metadata: &ArtifactMetadata,
    limits: DratLimits,
) -> ArtifactResult {
    let cnf: Cnf = match read_dimacs_reader(query_cnf) {
        Ok(cnf) => cnf,
        Err(error) => return dimacs_error(error),
    };
    verify_drat_artifact_with_cnf(expected_metadata, limits, artifact, cnf)
}

/// Parse DIMACS with a host-memory checkpoint at parser and CNF growth points,
/// then validate the streamed schema-2 proof against the normalized formula.
pub fn verify_drat_artifact_with_cnf_reader_memory<C, A, F>(
    query_cnf: C,
    artifact: A,
    expected_metadata: &ArtifactMetadata,
    limits: DratLimits,
    memory_check: F,
) -> ArtifactResult
where
    C: BufRead,
    A: Read,
    F: Fn(u64) -> Result<(), String>,
{
    let cnf = match read_dimacs_reader_with_memory(query_cnf, &memory_check) {
        Ok(cnf) => cnf,
        Err(error) => return dimacs_error(error),
    };
    verify_artifact_with_checker_memory(
        artifact,
        expected_metadata,
        limits,
        Some(&memory_check),
        |records, next_line, memory_check| {
            verify_drat_cnf_with_line_buffer_memory(
                &cnf,
                limits,
                Some(records),
                next_line,
                |pending| memory_check.map_or(Ok(()), |check| check(pending)),
            )
        },
    )
}

fn verify_drat_artifact_with_cnf<A: Read>(
    expected_metadata: &ArtifactMetadata,
    limits: DratLimits,
    artifact: A,
    cnf: Cnf,
) -> ArtifactResult {
    verify_artifact_with_checker(artifact, expected_metadata, limits, |records, next_line| {
        verify_drat_cnf_with_line_buffer(&cnf, limits, Some(records), next_line)
    })
}

fn dimacs_error(error: crate::DimacsError) -> ArtifactResult {
    ArtifactResult {
        accepted: false,
        proof_records: 0,
        message: format!("invalid CNF: {error}"),
        resource_limited: error.resource_limited(),
    }
}

/// Validate an in-memory artifact. This compatibility wrapper uses the same
/// bounded streaming verifier as the reader API.
pub fn verify_drat_artifact(
    cnf: &[u8],
    artifact: &[u8],
    expected_metadata: &ArtifactMetadata,
    limits: DratLimits,
) -> ArtifactResult {
    verify_drat_artifact_from_reader(cnf, Cursor::new(artifact), expected_metadata, limits)
}

/// Compute model identity from a stream and validate a streamed artifact
/// against the exact query CNF bytes.
pub fn verify_drat_artifact_stream_for_inputs<M: Read, A: Read>(
    query_kind: impl Into<String>,
    serialized_tir: M,
    query_cnf: &[u8],
    artifact: A,
    limits: DratLimits,
) -> Result<ArtifactResult, HashError> {
    let metadata =
        artifact_metadata_for_inputs(query_kind, serialized_tir, Cursor::new(query_cnf))?;
    Ok(verify_drat_artifact_from_reader(
        query_cnf, artifact, &metadata, limits,
    ))
}

/// Compute model/query identities from the supplied inputs and validate an
/// artifact against those exact bytes before checking its DRAT body.
pub fn verify_drat_artifact_for_inputs<M: Read>(
    query_kind: impl Into<String>,
    serialized_tir: M,
    query_cnf: &[u8],
    artifact: &[u8],
    limits: DratLimits,
) -> Result<ArtifactResult, HashError> {
    verify_drat_artifact_stream_for_inputs(
        query_kind,
        serialized_tir,
        query_cnf,
        Cursor::new(artifact),
        limits,
    )
}

#[cfg(test)]
mod tests {
    use super::{
        ARTIFACT_SCHEMA, ArtifactMetadata, artifact_checker_limits, verify_drat_artifact,
        verify_drat_artifact_from_reader, verify_drat_artifact_stream_for_inputs,
        write_drat_artifact,
    };
    use crate::DratLimits;
    use std::io::{self, Read};

    struct ChunkedReader {
        bytes: Vec<u8>,
        offset: usize,
        chunk_limit: usize,
        fail_at: Option<usize>,
    }

    impl ChunkedReader {
        fn new(bytes: Vec<u8>, chunk_limit: usize) -> Self {
            Self {
                bytes,
                offset: 0,
                chunk_limit,
                fail_at: None,
            }
        }

        fn failing(bytes: Vec<u8>, chunk_limit: usize, fail_at: usize) -> Self {
            Self {
                bytes,
                offset: 0,
                chunk_limit,
                fail_at: Some(fail_at),
            }
        }
    }

    impl Read for ChunkedReader {
        fn read(&mut self, output: &mut [u8]) -> io::Result<usize> {
            if self.fail_at.is_some_and(|position| self.offset >= position) {
                return Err(io::Error::other("injected reader failure"));
            }
            if self.offset == self.bytes.len() || output.is_empty() {
                return Ok(0);
            }
            let mut end = self
                .offset
                .saturating_add(output.len().min(self.chunk_limit))
                .min(self.bytes.len());
            if let Some(fail_at) = self.fail_at {
                end = end.min(fail_at);
            }
            let count = end - self.offset;
            output[..count].copy_from_slice(&self.bytes[self.offset..end]);
            self.offset = end;
            Ok(count)
        }
    }

    fn metadata() -> ArtifactMetadata {
        ArtifactMetadata {
            query_kind: "bounded-query".to_owned(),
            checker_id: super::CHECKER_ID.to_owned(),
            model_sha256: "a".repeat(64),
            query_sha256: "b".repeat(64),
        }
    }

    fn artifact(records: u64, body: &str) -> Vec<u8> {
        format!(
            "Q3A_DRAT_ARTIFACT {ARTIFACT_SCHEMA}\nquery_kind bounded-query\nchecker_id {}\nmodel_sha256 {}\nquery_sha256 {}\nproof_records {records}\nproof_begin\n{body}proof_end\n",
            super::CHECKER_ID,
            "a".repeat(64),
            "b".repeat(64),
        )
        .into_bytes()
    }

    #[test]
    fn writes_and_checks_a_schema_two_artifact() {
        let metadata = metadata();
        let mut encoded = Vec::new();
        let written = write_drat_artifact(b"0\n", 1, &metadata, &mut encoded);
        assert!(written.accepted, "{}", written.message);
        assert_eq!(written.proof_records, 1);
        assert!(
            String::from_utf8_lossy(&encoded)
                .starts_with("Q3A_DRAT_ARTIFACT 2\nquery_kind bounded-query\n")
        );

        let checked = verify_drat_artifact(
            b"p cnf 1 2\n1 0\n-1 0\n",
            &encoded,
            &metadata,
            DratLimits::default(),
        );
        assert!(checked.accepted, "{}", checked.message);
        assert_eq!(
            checked.message,
            "proof artifact identity and DRAT proof accepted"
        );
    }

    #[test]
    fn checks_schema_metadata_identity_and_record_count() {
        let metadata = metadata();
        let cnf = b"p cnf 1 2\n1 0\n-1 0\n";
        let mut bad_schema = artifact(1, "0\n");
        bad_schema = String::from_utf8(bad_schema)
            .unwrap()
            .replace("Q3A_DRAT_ARTIFACT 2", "Q3A_DRAT_ARTIFACT 3")
            .into_bytes();
        assert_eq!(
            verify_drat_artifact(cnf, &bad_schema, &metadata, DratLimits::default()).message,
            "unsupported or missing Q3A DRAT artifact schema"
        );

        let mut wrong_model = metadata.clone();
        wrong_model.model_sha256 = "c".repeat(64);
        assert_eq!(
            verify_drat_artifact(
                cnf,
                &artifact(1, "0\n"),
                &wrong_model,
                DratLimits::default()
            )
            .message,
            "proof model hash does not match the expected model"
        );
        assert!(
            verify_drat_artifact(cnf, &artifact(2, "0\n"), &metadata, DratLimits::default())
                .message
                .contains("proof_records does not match")
        );
        assert!(
            verify_drat_artifact(
                cnf,
                &artifact(1, "1 0\n-1 0\n0\n"),
                &metadata,
                DratLimits::default()
            )
            .message
            .contains("proof_records does not match")
        );
    }

    #[test]
    fn checks_crlf_comments_trailer_and_missing_sentinels() {
        let metadata = metadata();
        let cnf = b"p cnf 1 2\n1 0\n-1 0\n";
        let with_comments = artifact(1, "c proof note\n0\n\n");
        assert!(
            verify_drat_artifact(cnf, &with_comments, &metadata, DratLimits::default()).accepted
        );
        let crlf = String::from_utf8(artifact(1, "0\n"))
            .unwrap()
            .replace('\n', "\r\n")
            .into_bytes();
        assert!(verify_drat_artifact(cnf, &crlf, &metadata, DratLimits::default()).accepted);

        let no_end = artifact(1, "0\n");
        let no_end = String::from_utf8(no_end)
            .unwrap()
            .replace("proof_end\n", "")
            .into_bytes();
        assert_eq!(
            verify_drat_artifact(cnf, &no_end, &metadata, DratLimits::default()).message,
            "DRAT proof rejected: proof artifact is missing proof_end"
        );
        let trailing = artifact(1, "0\n");
        let trailing = [trailing.as_slice(), b"not-a-trailer\n"].concat();
        assert_eq!(
            verify_drat_artifact(cnf, &trailing, &metadata, DratLimits::default()).message,
            "DRAT proof rejected: unexpected data after proof_end"
        );
    }

    #[test]
    fn zero_records_and_invalid_metadata_are_rejected_before_proof_checking() {
        let metadata = metadata();
        let mut zero = artifact(1, "0\n");
        zero = String::from_utf8(zero)
            .unwrap()
            .replace("proof_records 1", "proof_records 0")
            .into_bytes();
        assert_eq!(
            verify_drat_artifact(b"not a cnf", &zero, &metadata, DratLimits::default()).message,
            "DRAT proof rejected: artifact requires at least one proof record"
        );

        let mut invalid_expected = metadata.clone();
        invalid_expected.query_kind = "Uppercase".to_owned();
        assert_eq!(
            verify_drat_artifact(b"", b"", &invalid_expected, DratLimits::default()).message,
            "invalid proof query kind"
        );

        let mut invalid_actual = artifact(1, "0\n");
        invalid_actual = String::from_utf8(invalid_actual)
            .unwrap()
            .replace(&"a".repeat(64), "not-a-digest")
            .into_bytes();
        assert_eq!(
            verify_drat_artifact(
                b"p cnf 1 2\n1 0\n-1 0\n",
                &invalid_actual,
                &metadata,
                DratLimits::default()
            )
            .message,
            "model_sha256 must contain 64 hexadecimal digits"
        );
    }

    #[test]
    fn applies_artifact_line_and_query_kind_limits() {
        let metadata = metadata();
        let artifact_bytes = artifact(1, "0\n");
        let limits = DratLimits {
            maximum_line_bytes: 4,
            ..DratLimits::default()
        };
        let result = verify_drat_artifact(
            b"p cnf 1 2\n1 0\n-1 0\n",
            &artifact_bytes,
            &metadata,
            limits,
        );
        assert!(result.resource_limited);
        assert_eq!(
            result.message,
            "DRAT checker line byte limit exceeded in proof artifact"
        );

        let memory_limited = verify_drat_artifact(
            b"p cnf 1 2\n1 0\n-1 0\n",
            &artifact(1, "0\n"),
            &metadata,
            DratLimits {
                maximum_memory_bytes: 4,
                ..DratLimits::default()
            },
        );
        assert!(memory_limited.resource_limited);
        assert_eq!(
            memory_limited.message,
            "DRAT checker memory limit exceeded in proof artifact line buffer"
        );

        let sampled = artifact_checker_limits("four-state-sampled-sva");
        assert_eq!(sampled.maximum_variables, 2_000_000);
        assert_eq!(sampled.maximum_cnf_clauses, 4_000_000);
        assert_eq!(sampled.maximum_cnf_literals, 12_000_000);
        assert_eq!(
            artifact_checker_limits("bounded-query").maximum_variables,
            1_000_000
        );
    }

    #[test]
    fn verifies_artifact_from_short_read_stream() {
        let metadata = metadata();
        let cnf = b"p cnf 1 2\n1 0\n-1 0\n";
        let reader = ChunkedReader::new(artifact(1, "0\n"), 3);
        let result =
            verify_drat_artifact_from_reader(cnf, reader, &metadata, DratLimits::default());
        assert!(result.accepted, "{}", result.message);
    }

    #[test]
    fn reports_artifact_reader_io_failure() {
        let metadata = metadata();
        let reader = ChunkedReader::failing(artifact(1, "0\n"), 2, 12);
        let result = verify_drat_artifact_from_reader(
            b"p cnf 1 2\n1 0\n-1 0\n",
            reader,
            &metadata,
            DratLimits::default(),
        );
        assert!(!result.accepted);
        assert!(result.message.starts_with("failed to read proof artifact:"));
    }

    #[test]
    fn streamed_input_identity_verifies_streamed_artifact() {
        let cnf = b"p cnf 1 2\n1 0\n-1 0\n";
        let model = b"Q3A_TIR model bytes";
        let metadata =
            super::artifact_metadata_for_inputs("bounded-query", &model[..], &cnf[..]).unwrap();
        let mut encoded = Vec::new();
        assert!(write_drat_artifact(b"0\n", 1, &metadata, &mut encoded).accepted);

        let result = verify_drat_artifact_stream_for_inputs(
            "bounded-query",
            &model[..],
            cnf,
            ChunkedReader::new(encoded, 5),
            DratLimits::default(),
        )
        .unwrap();
        assert!(result.accepted, "{}", result.message);
    }
}
