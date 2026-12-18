//! Developer-only Rust PDR candidate search. Its output is not a product proof.

use q3aformal_model::{TIRModule, parse_tir_model_for_replay};
use q3aformal_sat::{
    DratLimits, SatStatus, SolveLimits, artifact_metadata_for_inputs, sha256_hex, sha256_reader,
    verify_drat_artifact_stream_for_inputs, write_drat_artifact_stream,
};
use q3aformal_transition::{
    PdrCertificateEvidence, PdrCertificationConclusion, PdrConclusion, PdrSearchResult,
    certify_direct_pdr_invariant, certify_direct_pdr_invariant_with_evidence,
    check_direct_assertion, search_direct_pdr_candidate,
};
use std::ffi::OsString;
use std::fs::{self, File, OpenOptions};
use std::io::{BufWriter, Cursor, Write};
use std::path::{Path, PathBuf};
use std::process::ExitCode;

const DEFAULT_MAXIMUM_QUERIES: usize = 10_000;
const MAXIMUM_QUERY_LIMIT: usize = 1_000_000;
const MAXIMUM_TRACE_OUTPUT_BYTES: usize = 1024 * 1024;
const PDR_SOLVE_LIMITS: SolveLimits = SolveLimits {
    decisions: 100_000,
    propagations: 2_000_000,
    restart_search: false,
};

#[derive(Debug)]
struct Arguments {
    project: String,
    property: String,
    depth: usize,
    maximum_queries: usize,
    candidate_cnf: Option<String>,
    certificate_dir: Option<String>,
}

pub fn run_project(arguments: &[OsString]) -> ExitCode {
    let Some(arguments) = parse_arguments(arguments) else {
        return error(
            "Q3A_RUST_PDR_ERROR usage: --rust-pdr-candidate-project <project.q3a> --property <name> --depth <1..128> [--max-queries <count>] [--candidate-cnf <path>] [--certificate-dir <new-directory>]\n",
            2,
        );
    };
    let Some(tir) =
        q3aformal_source_manager::lower_scalar_assignments_json(Path::new(&arguments.project))
    else {
        return error(
            "Q3A_RUST_PDR_UNSUPPORTED project is outside the Rust RTL-to-T-IR subset\n",
            1,
        );
    };
    let model = match parse_tir_model_for_replay(&tir) {
        Ok(model) => model,
        Err(message) => {
            return error(&format!("Q3A_RUST_PDR_INPUT_ERROR {message}\n"), 1);
        }
    };
    if !model
        .properties
        .iter()
        .any(|property| property.name == arguments.property && property.kind == "assert")
    {
        return error(
            "Q3A_RUST_PDR_UNSUPPORTED unknown property or selected property is not an assertion\n",
            1,
        );
    }

    let started = std::time::Instant::now();
    let result = match search_direct_pdr_candidate(
        &model,
        &arguments.property,
        arguments.depth,
        arguments.maximum_queries,
    ) {
        Ok(result) => result,
        Err(message) => {
            return error(&format!("Q3A_RUST_PDR_UNSUPPORTED {message}\n"), 1);
        }
    };
    if arguments.certificate_dir.is_some() && result.conclusion != PdrConclusion::InvariantCandidate
    {
        return error(
            "Q3A_RUST_PDR_ERROR --certificate-dir requires an invariant candidate result\n",
            1,
        );
    }

    let remaining_queries = arguments
        .maximum_queries
        .saturating_sub(result.search_queries);
    let mut evidence_directory = None;
    let certification = if result.conclusion == PdrConclusion::InvariantCandidate {
        if remaining_queries == 0 {
            Some(q3aformal_transition::PdrCertificationResult {
                conclusion: PdrCertificationConclusion::ResourceLimited,
                checked_queries: 0,
                drat_checked_queries: 0,
                failed_obligation: None,
            })
        } else {
            let certification: Result<_, String> = if let Some(path) = &arguments.certificate_dir {
                match CertificatePublisher::create(Path::new(path), &tir) {
                    Ok(mut publisher) => {
                        let certification = certify_direct_pdr_invariant_with_evidence(
                            &model,
                            &arguments.property,
                            &result.invariant_candidate,
                            remaining_queries,
                            pdr_solve_limits(&model),
                            |evidence| publisher.write_obligation(&evidence),
                        );
                        match certification {
                            Ok(certification)
                                if certification.conclusion
                                    == PdrCertificationConclusion::CertifiedForTir =>
                            {
                                publisher
                                    .publish(
                                        &model,
                                        &arguments.property,
                                        &result.invariant_candidate,
                                    )
                                    .map(|path| {
                                        evidence_directory = Some(path.display().to_string());
                                        certification
                                    })
                            }
                            other => other.map_err(|error| error.to_string()),
                        }
                    }
                    Err(message) => Err(message),
                }
            } else {
                certify_direct_pdr_invariant(
                    &model,
                    &arguments.property,
                    &result.invariant_candidate,
                    remaining_queries,
                    pdr_solve_limits(&model),
                )
                .map_err(|error| error.to_string())
            };
            match certification {
                Ok(certification) => Some(certification),
                Err(message) => {
                    return error(&format!("Q3A_RUST_PDR_CERTIFICATION_ERROR {message}\n"), 1);
                }
            }
        }
    } else {
        None
    };
    let mut counterexample_replay_query_limited = false;
    let counterexample_replay = if result.conclusion == PdrConclusion::CounterexampleCandidate {
        if remaining_queries == 0 {
            counterexample_replay_query_limited = true;
            None
        } else {
            match check_direct_assertion(
                &model,
                &arguments.property,
                result.depth as u64,
                pdr_solve_limits(&model),
            ) {
                Ok(replay) => Some(replay),
                Err(message) => {
                    return error(&format!("Q3A_RUST_PDR_TRACE_REPLAY_ERROR {message}\n"), 1);
                }
            }
        }
    } else {
        None
    };

    if let Some(path) = &arguments.candidate_cnf {
        if result.conclusion != PdrConclusion::InvariantCandidate {
            return error(
                "Q3A_RUST_PDR_ERROR --candidate-cnf requires an invariant candidate result\n",
                1,
            );
        }
        if let Err(message) = write_candidate_cnf(Path::new(path), &model, &result) {
            return error(&format!("Q3A_RUST_PDR_ERROR {message}\n"), 1);
        }
    }

    let status = status_name(result.conclusion);
    let invariant_clauses = result.invariant_candidate.len();
    let invariant_literals: usize = result.invariant_candidate.iter().map(Vec::len).sum();
    let mut output = format!(
        "Q3A_RUST_PDR_CANDIDATE_STATUS {status}\nQ3A_RUST_PDR_CANDIDATE_SCOPE property={} depth={} relative_counterexample_depth={}\nQ3A_RUST_PDR_CANDIDATE_STATS queries={} cnf_builds={} invariant_clauses={} invariant_literals={} elapsed_ms={}\n",
        arguments.property,
        result.depth,
        result
            .counterexample_depth
            .map_or_else(|| "none".to_owned(), |depth| depth.to_string()),
        result.search_queries,
        result.cnf_builds,
        invariant_clauses,
        invariant_literals,
        started.elapsed().as_millis().min(u128::from(u64::MAX)),
    );
    if let Some(certification) = &certification {
        output.push_str(&format!(
            "Q3A_RUST_PDR_CERTIFICATION_STATUS {} checked_queries={} drat_checked_queries={} failed_obligation={}\n",
            certification_status_name(certification.conclusion),
            certification.checked_queries,
            certification.drat_checked_queries,
            certification.failed_obligation.as_deref().unwrap_or("none"),
        ));
    } else {
        output.push_str("Q3A_RUST_PDR_CERTIFICATION_STATUS NOT_RUN\n");
    }
    if let Some(path) = &evidence_directory {
        output.push_str(&format!("Q3A_RUST_PDR_CERTIFICATE_DIR {path}\n"));
    }
    let total_queries_used = result
        .search_queries
        .saturating_add(
            certification
                .as_ref()
                .map_or(0, |item| item.checked_queries),
        )
        .saturating_add(usize::from(counterexample_replay.is_some()));
    output.push_str(&format!(
        "Q3A_RUST_PDR_QUERY_BUDGET used={total_queries_used} maximum={}\n",
        arguments.maximum_queries
    ));
    if let Some(replay) = &counterexample_replay {
        let status = match replay.status {
            SatStatus::Satisfiable if replay.counterexample_frame.is_some() => {
                "BMC_TRACE_REPLAY_VALIDATED"
            }
            SatStatus::Unsatisfiable if replay.drat_checked => "NOT_FOUND_WITHIN_SEARCH_DEPTH",
            SatStatus::Unknown => "UNKNOWN",
            _ => "UNVALIDATED",
        };
        output.push_str(&format!(
            "Q3A_RUST_PDR_COUNTEREXAMPLE_CHECK {status} transitions={} drat_checked={}\n",
            replay.transitions, replay.drat_checked,
        ));
        if let Some(frame) = replay.counterexample_frame {
            output.push_str(&format!("Q3A_RUST_PDR_COUNTEREXAMPLE frame={frame}"));
            for (signal, value) in &replay.counterexample_signal_values {
                if output.len().saturating_add(signal.len()).saturating_add(24)
                    > MAXIMUM_TRACE_OUTPUT_BYTES.saturating_sub(80)
                {
                    output.push_str(" ... SIGNAL_LIST_TRUNCATED\n");
                    break;
                }
                output.push_str(&format!(" {signal}=0x{value:x}"));
            }
            if !output.ends_with("SIGNAL_LIST_TRUNCATED\n") {
                output.push('\n');
            }
            for (frame_index, values) in replay.counterexample_trace.iter().enumerate() {
                if !append_trace_frame(&mut output, &model, frame_index, values) {
                    break;
                }
            }
        }
    } else if counterexample_replay_query_limited {
        output.push_str("Q3A_RUST_PDR_COUNTEREXAMPLE_CHECK NOT_RUN_QUERY_BUDGET\n");
    } else {
        output.push_str("Q3A_RUST_PDR_COUNTEREXAMPLE_CHECK NOT_RUN\n");
    }
    if let Some(path) = &arguments.candidate_cnf {
        output.push_str(&format!("Q3A_RUST_PDR_CANDIDATE_CNF {path}\n"));
    }
    output.push_str(
        "Q3A_RUST_PDR_CANDIDATE_NOTE experimental search; never a product PROVEN/FAIL result; DRAT-checked invariant certification and optional certificate directory apply only to this generated T-IR model; a displayed counterexample comes from separate bounded BMC and T-IR replay; no product bundle or RTL-to-query parity claim\n",
    );
    write_stdout(&output);

    match certification.as_ref().map(|item| item.conclusion) {
        Some(PdrCertificationConclusion::CertifiedForTir) => ExitCode::SUCCESS,
        Some(
            PdrCertificationConclusion::InvalidCandidate
            | PdrCertificationConclusion::InconsistentModel,
        ) => ExitCode::from(1),
        Some(PdrCertificationConclusion::Unknown | PdrCertificationConclusion::ResourceLimited) => {
            ExitCode::from(3)
        }
        None => match result.conclusion {
            PdrConclusion::Unknown | PdrConclusion::ResourceLimited => ExitCode::from(3),
            PdrConclusion::InconsistentModel => ExitCode::from(1),
            PdrConclusion::InvariantCandidate => ExitCode::SUCCESS,
            PdrConclusion::CounterexampleCandidate => {
                match counterexample_replay.as_ref().map(|replay| replay.status) {
                    Some(SatStatus::Satisfiable) => ExitCode::SUCCESS,
                    Some(SatStatus::Unsatisfiable) => ExitCode::from(1),
                    Some(SatStatus::Unknown) => ExitCode::from(3),
                    None if counterexample_replay_query_limited => ExitCode::from(3),
                    None => ExitCode::from(1),
                }
            }
        },
    }
}

fn append_trace_frame(
    output: &mut String,
    model: &TIRModule,
    frame: usize,
    values: &[u64],
) -> bool {
    if output.len().saturating_add(64) > MAXIMUM_TRACE_OUTPUT_BYTES.saturating_sub(80) {
        output.push_str("Q3A_RUST_PDR_TRACE_OUTPUT_TRUNCATED\n");
        return false;
    }
    output.push_str(&format!("Q3A_RUST_PDR_TRACE_FRAME frame={frame}"));
    for (signal, value) in model.signals.iter().zip(values) {
        if output
            .len()
            .saturating_add(signal.name.len())
            .saturating_add(24)
            > MAXIMUM_TRACE_OUTPUT_BYTES.saturating_sub(80)
        {
            output.push_str(" ... FRAME_TRUNCATED\nQ3A_RUST_PDR_TRACE_OUTPUT_TRUNCATED\n");
            return false;
        }
        output.push_str(&format!(" {}=0x{value:x}", signal.name));
    }
    output.push('\n');
    true
}

fn parse_arguments(arguments: &[OsString]) -> Option<Arguments> {
    if arguments.len() < 5 {
        return None;
    }
    let project = arguments[0].to_str()?.to_owned();
    if project.is_empty() {
        return None;
    }
    let mut property = None;
    let mut depth = None;
    let mut maximum_queries = DEFAULT_MAXIMUM_QUERIES;
    let mut maximum_queries_set = false;
    let mut candidate_cnf = None;
    let mut certificate_dir = None;
    let mut index = 1;
    while index < arguments.len() {
        let value = arguments.get(index + 1)?.to_str()?;
        match arguments[index].to_str()? {
            "--property" if !value.is_empty() && property.is_none() => {
                property = Some(value.to_owned());
            }
            "--depth" if depth.is_none() => {
                depth = Some(parse_positive(value, 128)?);
            }
            "--max-queries" if !maximum_queries_set => {
                maximum_queries = parse_positive(value, MAXIMUM_QUERY_LIMIT)?;
                maximum_queries_set = true;
            }
            "--candidate-cnf" if !value.is_empty() && candidate_cnf.is_none() => {
                candidate_cnf = Some(value.to_owned());
            }
            "--certificate-dir" if !value.is_empty() && certificate_dir.is_none() => {
                certificate_dir = Some(value.to_owned());
            }
            _ => return None,
        }
        index += 2;
    }
    Some(Arguments {
        project,
        property: property?,
        depth: depth?,
        maximum_queries,
        candidate_cnf,
        certificate_dir,
    })
}

fn parse_positive(value: &str, maximum: usize) -> Option<usize> {
    let parsed = value.parse::<usize>().ok()?;
    (parsed > 0 && parsed <= maximum).then_some(parsed)
}

struct CertificateRecord {
    query_kind: String,
    query_file: String,
    proof_file: String,
    query_sha256: String,
    proof_sha256: String,
    proof_records: u64,
}

struct CertificatePublisher<'a> {
    target: PathBuf,
    staging: PathBuf,
    serialized_tir: &'a [u8],
    model_sha256: String,
    obligations: Vec<CertificateRecord>,
    published: bool,
}

impl<'a> CertificatePublisher<'a> {
    fn create(target: &Path, serialized_tir: &'a str) -> Result<Self, String> {
        let absolute_target = if target.is_absolute() {
            target.to_owned()
        } else {
            std::env::current_dir()
                .map_err(|error| format!("cannot resolve current directory: {error}"))?
                .join(target)
        };
        let file_name = absolute_target
            .file_name()
            .ok_or_else(|| "certificate directory needs a final path component".to_owned())?;
        let parent = absolute_target
            .parent()
            .ok_or_else(|| "certificate directory needs a parent directory".to_owned())?;
        let parent = fs::canonicalize(parent)
            .map_err(|error| format!("cannot resolve certificate parent: {error}"))?;
        let target = parent.join(file_name);
        if target.exists() {
            return Err("certificate output directory already exists".to_owned());
        }
        let nonce = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map_err(|error| format!("system clock is before Unix epoch: {error}"))?
            .as_nanos();
        let mut staging = None;
        for attempt in 0..32_u8 {
            let candidate = parent.join(format!(
                ".q3apdr-rust-{}-{nonce}-{attempt}",
                std::process::id()
            ));
            match fs::create_dir(&candidate) {
                Ok(()) => {
                    staging = Some(candidate);
                    break;
                }
                Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => {}
                Err(error) => {
                    return Err(format!(
                        "cannot create certificate staging directory: {error}"
                    ));
                }
            }
        }
        let staging = staging
            .ok_or_else(|| "could not reserve a unique certificate staging directory".to_owned())?;
        let model_sha256 = sha256_hex(serialized_tir.as_bytes())
            .map_err(|error| format!("cannot hash serialized T-IR: {error}"))?;
        Ok(Self {
            target,
            staging,
            serialized_tir: serialized_tir.as_bytes(),
            model_sha256,
            obligations: Vec::new(),
            published: false,
        })
    }

    fn write_obligation(&mut self, evidence: &PdrCertificateEvidence) -> Result<(), String> {
        if evidence.drat_records == 0 || evidence.drat_proof.is_empty() {
            return Err("PDR returned an empty DRAT proof".to_owned());
        }
        let metadata = artifact_metadata_for_inputs(
            evidence.query_kind.clone(),
            Cursor::new(self.serialized_tir),
            Cursor::new(&evidence.query_cnf),
        )
        .map_err(|error| format!("cannot form PDR artifact identity: {error}"))?;
        let index = self.obligations.len();
        let query_file = format!("query-{index:04}.cnf");
        let proof_file = format!("proof-{index:04}.q3adrat");
        let query_path = self.staging.join(&query_file);
        let proof_path = self.staging.join(&proof_file);

        let mut query_out = OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(&query_path)
            .map_err(|error| format!("cannot create PDR query file: {error}"))?;
        query_out
            .write_all(&evidence.query_cnf)
            .and_then(|()| query_out.flush())
            .map_err(|error| format!("cannot write PDR query file: {error}"))?;
        drop(query_out);

        let proof_out = OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(&proof_path)
            .map_err(|error| format!("cannot create PDR proof artifact: {error}"))?;
        let mut proof_out = BufWriter::new(proof_out);
        let framed = write_drat_artifact_stream(
            Cursor::new(&evidence.drat_proof),
            evidence.drat_records,
            &metadata,
            &mut proof_out,
        );
        if !framed.accepted || framed.proof_records != evidence.drat_records {
            return Err(format!(
                "cannot frame PDR DRAT artifact: {}",
                framed.message
            ));
        }
        proof_out
            .flush()
            .map_err(|error| format!("cannot flush PDR DRAT artifact: {error}"))?;
        drop(proof_out);

        let checked = verify_drat_artifact_stream_for_inputs(
            evidence.query_kind.clone(),
            Cursor::new(self.serialized_tir),
            &evidence.query_cnf,
            File::open(&proof_path)
                .map_err(|error| format!("cannot reopen PDR proof artifact: {error}"))?,
            DratLimits {
                maximum_memory_bytes: 256 * 1024 * 1024,
                ..DratLimits::default()
            },
        )
        .map_err(|error| format!("cannot recheck PDR DRAT artifact: {error}"))?;
        if !checked.accepted || checked.proof_records != evidence.drat_records {
            return Err(format!(
                "PDR artifact verification failed: {}",
                checked.message
            ));
        }
        let proof_sha256 = sha256_reader(
            File::open(&proof_path)
                .map_err(|error| format!("cannot hash PDR proof artifact: {error}"))?,
        )
        .map_err(|error| format!("cannot hash PDR proof artifact: {error}"))?;
        self.obligations.push(CertificateRecord {
            query_kind: evidence.query_kind.clone(),
            query_file,
            proof_file,
            query_sha256: metadata.query_sha256,
            proof_sha256,
            proof_records: evidence.drat_records,
        });
        Ok(())
    }

    fn publish(
        mut self,
        model: &TIRModule,
        property: &str,
        invariant: &q3aformal_transition::PdrInvariant,
    ) -> Result<PathBuf, String> {
        if self.obligations.is_empty() {
            return Err("certified PDR result produced no persisted UNSAT obligations".to_owned());
        }
        write_invariant_cnf(&self.staging.join("invariant.cnf"), model, invariant)?;
        let manifest = self.render_manifest(property);
        let manifest_path = self.staging.join("manifest.json");
        let mut output = OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(&manifest_path)
            .map_err(|error| format!("cannot create PDR certificate manifest: {error}"))?;
        output
            .write_all(manifest.as_bytes())
            .and_then(|()| output.flush())
            .map_err(|error| format!("cannot write PDR certificate manifest: {error}"))?;
        drop(output);
        fs::rename(&self.staging, &self.target)
            .map_err(|error| format!("cannot publish PDR certificate directory: {error}"))?;
        self.published = true;
        Ok(self.target.clone())
    }

    fn render_manifest(&self, property: &str) -> String {
        let obligations = self
            .obligations
            .iter()
            .map(|item| {
                format!(
                    "{{\"kind\":\"{}\",\"query_file\":\"{}\",\"query_sha256\":\"{}\",\"proof_file\":\"{}\",\"proof_sha256\":\"{}\",\"proof_records\":{}}}",
                    item.query_kind,
                    item.query_file,
                    item.query_sha256,
                    item.proof_file,
                    item.proof_sha256,
                    item.proof_records
                )
            })
            .collect::<Vec<_>>()
            .join(",");
        format!(
            "{{\"schema_version\":1,\"evidence_scope\":\"generated-tir-only\",\"model_sha256\":\"{}\",\"property\":\"{}\",\"obligations\":[{}]}}\n",
            self.model_sha256,
            json_escape(property),
            obligations
        )
    }
}

impl Drop for CertificatePublisher<'_> {
    fn drop(&mut self) {
        if !self.published {
            let _ = fs::remove_dir_all(&self.staging);
        }
    }
}

fn json_escape(text: &str) -> String {
    let mut output = String::with_capacity(text.len());
    for character in text.chars() {
        match character {
            '"' => output.push_str("\\\""),
            '\\' => output.push_str("\\\\"),
            '\n' => output.push_str("\\n"),
            '\r' => output.push_str("\\r"),
            '\t' => output.push_str("\\t"),
            value if value.is_control() => output.push(' '),
            value => output.push(value),
        }
    }
    output
}

fn write_invariant_cnf(
    path: &Path,
    model: &TIRModule,
    invariant: &q3aformal_transition::PdrInvariant,
) -> Result<(), String> {
    let mut state_bits = Vec::new();
    for equation in &model.next_state_equations {
        let signal = model
            .signals
            .iter()
            .find(|signal| signal.name == equation.target)
            .ok_or_else(|| "PDR state signal is absent from the T-IR model".to_owned())?;
        for bit in 0..signal.width {
            state_bits.push(format!("{}[{bit}]", signal.name));
        }
    }
    let file = OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(path)
        .map_err(|error| format!("cannot create invariant CNF: {error}"))?;
    let mut output = BufWriter::new(file);
    writeln!(output, "c Q3AFORMAL experimental Rust PDR invariant")
        .and_then(|()| writeln!(output, "c certified over generated T-IR only"))
        .map_err(|error| format!("cannot write invariant header: {error}"))?;
    for (index, name) in state_bits.iter().enumerate() {
        writeln!(output, "c var {} {name}", index + 1)
            .map_err(|error| format!("cannot write invariant variable map: {error}"))?;
    }
    writeln!(output, "p cnf {} {}", state_bits.len(), invariant.len())
        .map_err(|error| format!("cannot write invariant CNF header: {error}"))?;
    for clause in invariant {
        for literal in clause {
            write!(output, "{literal} ")
                .map_err(|error| format!("cannot write invariant clause: {error}"))?;
        }
        writeln!(output, "0")
            .map_err(|error| format!("cannot finish invariant clause: {error}"))?;
    }
    output
        .flush()
        .map_err(|error| format!("cannot flush invariant CNF: {error}"))
}

fn write_candidate_cnf(
    path: &Path,
    module: &TIRModule,
    result: &PdrSearchResult,
) -> Result<(), String> {
    let mut state_bits = Vec::new();
    for equation in &module.next_state_equations {
        let signal = module
            .signals
            .iter()
            .find(|signal| signal.name == equation.target)
            .ok_or_else(|| "PDR state signal is absent from the T-IR model".to_owned())?;
        for bit in 0..signal.width {
            state_bits.push(format!("{}[{bit}]", signal.name));
        }
    }

    let mut file = OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(path)
        .map_err(|error| format!("cannot create candidate CNF: {error}"))?;
    let write_result = (|| -> std::io::Result<()> {
        let mut output = BufWriter::new(&mut file);
        writeln!(output, "c Q3AFORMAL experimental PDR invariant candidate")?;
        writeln!(output, "c not certified; do not interpret as PROVEN")?;
        for (index, name) in state_bits.iter().enumerate() {
            writeln!(output, "c var {} {name}", index + 1)?;
        }
        writeln!(
            output,
            "p cnf {} {}",
            state_bits.len(),
            result.invariant_candidate.len()
        )?;
        for clause in &result.invariant_candidate {
            for literal in clause {
                write!(output, "{literal} ")?;
            }
            writeln!(output, "0")?;
        }
        output.flush()
    })();
    if let Err(error) = write_result {
        drop(file);
        let _ = fs::remove_file(path);
        return Err(format!("cannot write candidate CNF: {error}"));
    }
    Ok(())
}

fn status_name(conclusion: PdrConclusion) -> &'static str {
    match conclusion {
        PdrConclusion::InvariantCandidate => "INVARIANT_CANDIDATE",
        PdrConclusion::CounterexampleCandidate => "COUNTEREXAMPLE_CANDIDATE",
        PdrConclusion::InconsistentModel => "INCONSISTENT_MODEL",
        PdrConclusion::Unknown => "UNKNOWN",
        PdrConclusion::ResourceLimited => "RESOURCE_LIMITED",
    }
}

fn pdr_solve_limits(model: &TIRModule) -> SolveLimits {
    SolveLimits {
        restart_search: matches!(
            model.cnf_encoding.as_str(),
            "compact-v2" | "compact-v3" | "compact-v4" | "compact-v5" | "compact-v6"
        ),
        ..PDR_SOLVE_LIMITS
    }
}

fn certification_status_name(conclusion: PdrCertificationConclusion) -> &'static str {
    match conclusion {
        PdrCertificationConclusion::CertifiedForTir => "CERTIFIED_FOR_TIR",
        PdrCertificationConclusion::InvalidCandidate => "INVALID_CANDIDATE",
        PdrCertificationConclusion::InconsistentModel => "INCONSISTENT_MODEL",
        PdrCertificationConclusion::Unknown => "UNKNOWN",
        PdrCertificationConclusion::ResourceLimited => "RESOURCE_LIMITED",
    }
}

fn error(message: &str, code: u8) -> ExitCode {
    #[cfg(windows)]
    let output = message.replace('\n', "\r\n");
    #[cfg(not(windows))]
    let output = message.to_owned();
    let _ = std::io::stderr().lock().write_all(output.as_bytes());
    ExitCode::from(code)
}

fn write_stdout(message: &str) {
    #[cfg(windows)]
    let output = message.replace('\n', "\r\n");
    #[cfg(not(windows))]
    let output = message.to_owned();
    let _ = std::io::stdout().lock().write_all(output.as_bytes());
}
