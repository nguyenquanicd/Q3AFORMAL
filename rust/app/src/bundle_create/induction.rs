use super::*;
use q3aformal_bundle::induction_query_kind;
use q3aformal_model::TIRProperty;
use q3aformal_sat::SolveLimits;
use q3aformal_transition::InductionConclusion;

pub(crate) struct InductionObligation<'a> {
    pub query: &'a [u8],
    pub evidence: InductionEvidence<'a>,
}

pub(crate) enum InductionEvidence<'a> {
    CheckedProof(&'a [u8]),
    ReplayedWitness {
        text: &'a [u8],
        frames: &'a [Vec<u64>],
        candidate: u64,
    },
}

pub(crate) struct InductionBundle<'a> {
    pub output_directory: &'a Path,
    pub snapshot: &'a ProjectSourceSnapshot,
    pub serialized_model: &'a str,
    pub model: &'a TIRModule,
    pub property: &'a TIRProperty,
    pub run_configuration: &'a str,
    pub depth: u64,
    pub duration_ms: u64,
    pub incomplete_boundary: bool,
    pub limits: SolveLimits,
    pub trace_all: bool,
    pub trace_signals: &'a [&'a str],
    pub conclusion: InductionConclusion,
    pub obligations: [InductionObligation<'a>; 2],
}

pub(crate) fn write_induction_bundle(request: InductionBundle<'_>) -> Result<(), String> {
    let InductionBundle {
        output_directory,
        snapshot,
        serialized_model,
        model,
        property,
        run_configuration,
        depth,
        duration_ms,
        incomplete_boundary,
        limits,
        trace_all,
        trace_signals,
        conclusion,
        obligations,
    } = request;
    if snapshot.source_set_sha256 != model.input_hash
        || snapshot.profile_id != model.semantic_profile
        || snapshot.top_module != model.name
        || property.kind != "assert"
    {
        return Err("induction bundle source and model identity disagree".to_owned());
    }
    let run_id = output_directory
        .file_name()
        .and_then(|name| name.to_str())
        .ok_or_else(|| "induction bundle requires a UTF-8 run ID".to_owned())?;
    let name = &property.name;
    let algorithm = "k-induction";
    let (status, detail) = match (
        conclusion,
        &obligations[0].evidence,
        &obligations[1].evidence,
    ) {
        (
            InductionConclusion::Proven,
            InductionEvidence::CheckedProof(_),
            InductionEvidence::CheckedProof(_),
        ) => (
            "PROVEN".to_owned(),
            "base and induction step are UNSAT and checked",
        ),
        (InductionConclusion::Counterexample, InductionEvidence::ReplayedWitness { .. }, _) => (
            "FAIL".to_owned(),
            "base counterexample passed independent replay",
        ),
        (
            InductionConclusion::NotKInductive,
            InductionEvidence::CheckedProof(_),
            InductionEvidence::ReplayedWitness { .. },
        ) => (
            format!("NOT_{depth}_INDUCTIVE"),
            "induction step is satisfiable; model may be unreachable",
        ),
        _ => return Err("induction conclusion and bundle evidence disagree".to_owned()),
    };
    let vacuity = "NOT_APPLICABLE";
    let boundary = if incomplete_boundary {
        "INCOMPLETE"
    } else {
        "COMPLETE"
    };
    let model_path = "model/model.json";
    let model_sha256 =
        sha256_hex(serialized_model.as_bytes()).map_err(|error| error.to_string())?;
    let mut artifacts = source_snapshot_artifacts(snapshot)?;
    artifacts.push(payload(
        model_path,
        "canonical_tir",
        serialized_model.as_bytes(),
    ));
    artifacts.push(payload(
        "reports/run-configuration.json",
        "run_configuration",
        run_configuration.as_bytes(),
    ));
    let mut queries = Vec::with_capacity(obligations.len());
    let mut property_queries = Vec::with_capacity(obligations.len());
    let mut summary_queries = Vec::with_capacity(obligations.len());
    let mut evidence = Vec::new();
    let mut has_witness = false;
    for (phase, obligation) in ["base", "step"].into_iter().zip(obligations) {
        let kind = induction_query_kind(depth, phase);
        let path = format!("queries/{name}.{phase}.cnf");
        let hash = sha256_hex(obligation.query).map_err(|error| error.to_string())?;
        let query_status = match obligation.evidence {
            InductionEvidence::CheckedProof(proof) => {
                evidence.push(payload(
                    &format!("properties/{name}/{phase}.q3adrat"),
                    "checked_drat_proof",
                    proof,
                ));
                "UNSAT_CHECKED"
            }
            InductionEvidence::ReplayedWitness {
                text,
                frames,
                candidate,
            } => {
                let indexed =
                    bmc_indexed_witness::encode_indexed_witness(model, name, frames, candidate)?;
                evidence.push(payload(
                    &format!("properties/{name}/{phase}.witness.txt"),
                    "replay_validated_witness",
                    text,
                ));
                evidence.push(payload(
                    &format!("properties/{name}/{phase}.trace.q3atrace"),
                    "indexed_induction_witness",
                    &indexed,
                ));
                has_witness = true;
                "SAT_REPLAY_VALIDATED"
            }
        };
        let fields = [
            ("id", text(phase)),
            ("kind", text(&kind)),
            ("status", text(query_status)),
            ("cnf_sha256", text(&hash)),
        ];
        let JsonValue::Object(mut record) = object(fields) else {
            unreachable!()
        };
        summary_queries.push(JsonValue::Object(record.clone()));
        record.insert("cnf_path".to_owned(), text(&path));
        property_queries.push(JsonValue::Object(record.clone()));
        record.insert("algorithm".to_owned(), text(algorithm));
        record.insert("property".to_owned(), text(name));
        record.insert("bound".to_owned(), number(depth));
        queries.push(JsonValue::Object(record));
        artifacts.push(payload(&path, "query_cnf", obligation.query));
    }
    artifacts.extend(evidence);
    if has_witness {
        artifacts.push(bmc_indexed_witness::capture_artifact(
            model,
            property,
            trace_all,
            trace_signals,
        )?);
    }
    let assumptions = strings(
        model
            .properties
            .iter()
            .filter(|item| item.kind == "assume")
            .map(|item| item.name.clone())
            .collect(),
    );
    let (rtl, signals) = PropertySignalIndex::new(model)
        .for_property(property)
        .ok_or_else(|| "induction property references an unknown model signal".to_owned())?;
    let property_result = object([
        ("schema_version", text(PROPERTY_SCHEMA)),
        ("property", text(name)),
        ("algorithm", text(algorithm)),
        ("status", text(&status)),
        ("assumptions", assumptions.clone()),
        (
            "signals",
            object([("rtl", strings(rtl)), ("model", strings(signals))]),
        ),
        ("queries", JsonValue::Array(property_queries)),
    ]);
    let summary = object([
        ("schema_version", text(SUMMARY_SCHEMA)),
        ("run_id", text(run_id)),
        ("status", text(&status)),
        ("property", text(name)),
        ("algorithm", text(algorithm)),
        ("detail", text(detail)),
        ("vacuity", text(vacuity)),
        ("boundary_obligations", text(boundary)),
        ("model_sha256", text(&model_sha256)),
        ("queries", JsonValue::Array(summary_queries)),
    ]);
    let manifest = object([
        ("schema_version", text(BUNDLE_SCHEMA)),
        ("run_id", text(run_id)),
        ("command", text(algorithm)),
        (
            "profile",
            object([
                ("id", text(&snapshot.profile_id)),
                ("source_set_sha256", text(&snapshot.source_set_sha256)),
            ]),
        ),
        ("project", project_record(snapshot)?),
        (
            "model",
            object([
                ("path", text(model_path)),
                ("schema_version", text(&model.schema_version)),
                ("size_bytes", number(model_bytes_len(serialized_model))),
                ("sha256", text(&model_sha256)),
            ]),
        ),
        (
            "result",
            object([
                ("status", text(&status)),
                ("property", text(name)),
                ("algorithm", text(algorithm)),
                ("detail", text(detail)),
                ("bound", number(depth)),
                ("vacuity", text(vacuity)),
                ("boundary_obligations", text(boundary)),
                ("duration_ms", number(duration_ms)),
            ]),
        ),
        ("assumptions", assumptions),
        (
            "sampling_context",
            object([("clock", text(&property.clock)), ("edge", text("posedge"))]),
        ),
        ("reset_initial_policy", text(RESET_POLICY)),
        (
            "schemas",
            object([
                ("bundle", text(BUNDLE_SCHEMA)),
                ("model", text(&model.schema_version)),
                ("query", text("DIMACS-CNF-1")),
                ("trace", text(TRACE_SCHEMA)),
            ]),
        ),
        (
            "build",
            object([
                (
                    "id",
                    text(concat!("q3aformal-rust-", env!("CARGO_PKG_VERSION"))),
                ),
                ("compiler", text("rustc; edition 2024")),
                ("executable_sha256", text(&executable_sha256()?)),
            ]),
        ),
        ("components", component_fingerprints()?),
        (
            "checker",
            object([
                ("id", text(CHECKER_ID)),
                ("fingerprint_sha256", text(&component_hash("drat_checker")?)),
                ("proof_artifact_schema", text(&ARTIFACT_SCHEMA.to_string())),
            ]),
        ),
        (
            "resource_limits",
            object([
                ("decisions", number(limits.decisions)),
                ("propagations", number(limits.propagations)),
                ("zero_means_unlimited", JsonValue::Bool(true)),
            ]),
        ),
        ("queries", JsonValue::Array(queries)),
        ("artifacts", JsonValue::Array(Vec::new())),
    ]);
    write_result_bundle(BundleWriteRequest {
        output_directory: output_directory.to_path_buf(),
        manifest,
        artifacts,
        property_result,
        summary,
    })
}

fn payload(path: &str, role: &str, bytes: &[u8]) -> ArtifactPayload {
    ArtifactPayload {
        path: path.to_owned(),
        role: role.to_owned(),
        contents: Arc::from(bytes),
        sha256: String::new(),
    }
}
