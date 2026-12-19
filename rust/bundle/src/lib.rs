#![forbid(unsafe_code)]

//! Reader and bounded BMC-witness revalidator for Q3AFORMAL result bundles.
//!
//! It verifies the manifest sidecar and artifact inventory, then replays
//! eligible BMC assertion failures or cover witnesses against serialized
//! T-IR. Separate paths also reexecute a narrow Rust-authored PASS bundle.

use q3aformal_json::{JsonValue, parse};
use q3aformal_sat::{sha256_hex, sha256_reader_exact};
use q3aformal_source_manager::{ProjectSourceSnapshot, SnapshotFile};
use std::collections::BTreeMap;
use std::fs::{self, File};
use std::io::Read;
use std::path::{Path, PathBuf};
use std::sync::Arc;

const MANIFEST_LIMIT: u64 = 64 * 1024 * 1024;
const SIDECAR_LIMIT: u64 = 1024;
const ARTIFACT_LIMIT: u64 = 1024 * 1024 * 1024;
const BUNDLE_SCHEMA: &str = "Q3A-RUN-BUNDLE-1";

mod bmc_witness;
mod induction;
mod writer;
pub use bmc_witness::{
    INDUCTION_CONTRADICTION_DETAIL, ReexecutedBmcPass, ReplayedBmcDebugSession, ReplayedBmcWitness,
    ReplayedIndexedTrace, verify_bmc_contradiction_bundle, verify_bmc_cover_bundle,
    verify_bmc_cover_miss_bundle, verify_bmc_failure_bundle, verify_bmc_indexed_debug_witness,
    verify_bmc_pass_bundle, verify_induction_contradiction_bundle,
};
pub use induction::{
    INDUCTION_BUNDLE_LIMITS, InductionWitnessText, VerifiedInductionProof, induction_query_kind,
    serialize_induction_witness, verify_induction_bundle, verify_induction_proven_bundle,
};
pub use writer::{BundleWriteRequest, write_result_bundle};

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ArtifactRecord {
    pub role: String,
    pub size_bytes: u64,
    pub sha256: String,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ArtifactPayload {
    pub path: String,
    pub role: String,
    pub contents: Arc<[u8]>,
    pub sha256: String,
}

#[derive(Debug)]
pub struct VerifiedBundle {
    root: PathBuf,
    manifest: JsonValue,
    manifest_sha256: String,
    artifacts: BTreeMap<String, ArtifactRecord>,
}

impl VerifiedBundle {
    pub fn manifest(&self) -> &JsonValue {
        &self.manifest
    }

    pub fn manifest_sha256(&self) -> &str {
        &self.manifest_sha256
    }

    pub fn artifacts(&self) -> &BTreeMap<String, ArtifactRecord> {
        &self.artifacts
    }

    /// Read a listed artifact and recheck it after the inventory pass.
    /// `maximum_bytes` lets a semantic reader set a smaller materialization cap.
    pub fn read_artifact(&self, path: &str, maximum_bytes: u64) -> Result<Vec<u8>, String> {
        let record = self
            .artifacts
            .get(path)
            .ok_or_else(|| format!("bundle artifact is not listed: {path}"))?;
        if record.size_bytes > maximum_bytes {
            return Err(format!(
                "bundle artifact exceeds the requested read limit: {path}"
            ));
        }
        let native_path = checked_artifact_path(&self.root, path)?;
        let bytes = read_bounded_file(&native_path, maximum_bytes)?;
        if bytes.len() as u64 != record.size_bytes
            || sha256_hex(&bytes).map_err(|error| error.to_string())? != record.sha256
        {
            return Err(format!(
                "bundle artifact changed after integrity verification: {path}"
            ));
        }
        Ok(bytes)
    }

    /// Return a bounded prefix after checking those exact bytes and the rest
    /// of the opened artifact against the digest in the verified inventory.
    pub fn read_artifact_prefix(&self, path: &str, maximum_bytes: u64) -> Result<Vec<u8>, String> {
        let record = self
            .artifacts
            .get(path)
            .ok_or_else(|| format!("bundle artifact is not listed: {path}"))?;
        let native_path = checked_artifact_path(&self.root, path)?;
        let mut input =
            File::open(native_path).map_err(|_| format!("cannot open bundle artifact: {path}"))?;
        let length = usize::try_from(record.size_bytes.min(maximum_bytes))
            .map_err(|_| "bundle artifact prefix size does not fit memory".to_owned())?;
        let mut prefix = Vec::new();
        prefix
            .try_reserve_exact(length)
            .map_err(|_| "cannot allocate memory for bundle artifact prefix".to_owned())?;
        prefix.resize(length, 0);

        let changed = || format!("bundle artifact changed after integrity verification: {path}");
        input.read_exact(&mut prefix).map_err(|_| changed())?;
        let hash = sha256_reader_exact(prefix.as_slice().chain(input), record.size_bytes)
            .map_err(|_| changed())?;
        if hash != record.sha256 {
            return Err(changed());
        }
        Ok(prefix)
    }
}

/// Verify the integrity envelope of a Q3AFORMAL run-bundle directory.
///
/// This is one verification layer only: callers must still validate the
/// manifest's project/model/query relationships and replay or check evidence.
pub fn verify_integrity(bundle_directory: &Path) -> Result<VerifiedBundle, String> {
    let root = fs::canonicalize(bundle_directory)
        .map_err(|_| "bundle path is not an accessible directory".to_owned())?;
    if !fs::metadata(&root)
        .map_err(|_| "bundle path is not an accessible directory".to_owned())?
        .is_dir()
    {
        return Err("bundle path is not an accessible directory".to_owned());
    }

    let manifest_path = checked_artifact_path(&root, "manifest.json")?;
    let sidecar_path = checked_artifact_path(&root, "manifest.sha256")?;
    let manifest_bytes = read_bounded_file(&manifest_path, MANIFEST_LIMIT)?;
    let sidecar = read_bounded_file(&sidecar_path, SIDECAR_LIMIT)?;
    let declared_hash = std::str::from_utf8(&sidecar)
        .map_err(|_| "bundle manifest SHA-256 sidecar is not UTF-8".to_owned())?
        .trim_end_matches(['\n', '\r', ' ', '\t']);
    let actual_hash = sha256_hex(&manifest_bytes).map_err(|error| error.to_string())?;
    if declared_hash != actual_hash {
        return Err("bundle manifest SHA-256 does not match manifest.sha256".to_owned());
    }

    let manifest_text = std::str::from_utf8(&manifest_bytes)
        .map_err(|_| "bundle manifest JSON contains invalid UTF-8".to_owned())?;
    let manifest = parse(manifest_text).map_err(|error| error.to_string())?;
    if manifest.at("schema_version")?.string()? != BUNDLE_SCHEMA {
        return Err("unsupported result bundle schema".to_owned());
    }

    let mut artifacts = BTreeMap::new();
    for value in manifest.at("artifacts")?.array()? {
        let path = normalized_relative_path(value.at("path")?.string()?)?;
        let role = value.at("role")?.string()?.to_owned();
        let expected_size = value.at("size_bytes")?.number()?;
        let expected_hash = value.at("sha256")?.string()?.to_owned();
        if expected_hash.len() != 64 || artifacts.contains_key(&path) {
            return Err("bundle manifest has an invalid or duplicate artifact identity".to_owned());
        }

        let native_path = checked_artifact_path(&root, &path)?;
        let metadata = fs::metadata(&native_path)
            .map_err(|_| format!("bundle artifact is missing or unreadable: {path}"))?;
        let actual_size = metadata.len();
        if actual_size > ARTIFACT_LIMIT {
            return Err(format!("bundle artifact exceeds the read limit: {path}"));
        }
        if actual_size != expected_size {
            return Err(format!("bundle artifact size or SHA-256 mismatch: {path}"));
        }
        let input =
            File::open(&native_path).map_err(|_| format!("cannot open bundle artifact: {path}"))?;
        let actual_hash = sha256_reader_exact(input, actual_size)
            .map_err(|_| format!("bundle artifact changed or failed while reading: {path}"))?;
        if actual_hash != expected_hash {
            return Err(format!("bundle artifact size or SHA-256 mismatch: {path}"));
        }
        artifacts.insert(
            path,
            ArtifactRecord {
                role,
                size_bytes: actual_size,
                sha256: actual_hash,
            },
        );
    }

    Ok(VerifiedBundle {
        root,
        manifest,
        manifest_sha256: actual_hash,
        artifacts,
    })
}

/// Map exact source-manager snapshots into the archive paths used by the C++
/// result-bundle writer. Payload buffers remain shared until the writer emits
/// them, avoiding another in-memory copy of large RTL and header files.
pub fn source_snapshot_artifacts(
    snapshot: &ProjectSourceSnapshot,
) -> Result<Vec<ArtifactPayload>, String> {
    let mut artifacts = Vec::new();
    let mut paths = BTreeMap::<String, ()>::new();
    let mut source_paths = BTreeMap::<String, ()>::new();

    append_snapshot(
        &mut artifacts,
        &mut paths,
        "source-snapshot/project.q3a".to_owned(),
        "project_manifest",
        &snapshot.manifest,
    )?;
    for source in snapshot.sources.iter().chain(&snapshot.headers) {
        let relative = normalized_relative_path(&source.relative_path)?;
        if source_paths.insert(relative.clone(), ()).is_none() {
            append_snapshot(
                &mut artifacts,
                &mut paths,
                format!("source-snapshot/rtl/{relative}"),
                "rtl_source",
                source,
            )?;
        } else {
            validate_snapshot_hash(source)?;
        }
    }
    for filelist in &snapshot.filelists {
        let relative = normalized_relative_path(&filelist.relative_path)?;
        append_snapshot(
            &mut artifacts,
            &mut paths,
            format!("source-snapshot/filelists/{relative}"),
            "rtl_filelist",
            filelist,
        )?;
    }
    Ok(artifacts)
}

/// Serialize the portable summary artifact using the byte layout emitted by
/// the frozen C++ writer. Input is the already validated summary record so the
/// reader and writer share the same bounded JSON representation.
pub fn serialize_run_summary(summary: &JsonValue) -> Result<String, String> {
    let schema = json_string_field(summary, "schema_version")?;
    if schema != "Q3A-RUN-SUMMARY-1" {
        return Err("unsupported run summary schema".to_owned());
    }
    let run_id = json_string_field(summary, "run_id")?;
    let status = json_string_field(summary, "status")?;
    let property = json_string_field(summary, "property")?;
    let algorithm = json_string_field(summary, "algorithm")?;
    let detail = json_string_field(summary, "detail")?;
    let vacuity = json_string_field(summary, "vacuity")?;
    let boundary = json_string_field(summary, "boundary_obligations")?;
    let model_sha256 = json_string_field(summary, "model_sha256")?;
    let queries = summary.at("queries")?.array()?;

    let mut output = String::with_capacity(256 + queries.len() * 160);
    output.push_str("{\"schema_version\":");
    output.push_str(&quote_plain_json_string(schema));
    output.push_str(",\"run_id\":");
    output.push_str(&quote_plain_json_string(run_id));
    output.push_str(",\"status\":");
    output.push_str(&quote_plain_json_string(status));
    output.push_str(",\"property\":");
    output.push_str(&quote_plain_json_string(property));
    output.push_str(",\"algorithm\":");
    output.push_str(&quote_plain_json_string(algorithm));
    output.push_str(",\"detail\":");
    output.push_str(&quote_plain_json_string(detail));
    output.push_str(",\"vacuity\":");
    output.push_str(&quote_plain_json_string(vacuity));
    output.push_str(",\"boundary_obligations\":");
    output.push_str(&quote_plain_json_string(boundary));
    output.push_str(",\"model_sha256\":");
    output.push_str(&quote_plain_json_string(model_sha256));
    output.push_str(",\"queries\":[");
    for (index, query) in queries.iter().enumerate() {
        if index > 0 {
            output.push(',');
        }
        output.push_str("{\"id\":");
        output.push_str(&quote_plain_json_string(json_string_field(query, "id")?));
        output.push_str(",\"kind\":");
        output.push_str(&quote_plain_json_string(json_string_field(query, "kind")?));
        output.push_str(",\"status\":");
        output.push_str(&quote_plain_json_string(json_string_field(
            query, "status",
        )?));
        output.push_str(",\"cnf_sha256\":");
        output.push_str(&quote_plain_json_string(json_string_field(
            query,
            "cnf_sha256",
        )?));
        output.push('}');
    }
    output.push_str("]}\n");
    Ok(output)
}

/// Serialize a property result using the stable field layout of the C++
/// bundle writer. Signal lists and query order are preserved as supplied.
pub fn serialize_property_result(result: &JsonValue) -> Result<String, String> {
    let schema = json_string_field(result, "schema_version")?;
    if schema != "Q3A-PROPERTY-RESULT-2" {
        return Err("unsupported property result schema".to_owned());
    }
    let signals = result.at("signals")?;
    let rtl_signals = signals.at("rtl")?.array()?;
    let model_signals = signals.at("model")?.array()?;
    let assumptions = result.at("assumptions")?.array()?;
    let queries = result.at("queries")?.array()?;

    let mut output = String::with_capacity(256 + (assumptions.len() + queries.len()) * 128);
    output.push_str("{\"schema_version\":");
    output.push_str(&quote_plain_json_string(schema));
    output.push_str(",\"property\":");
    output.push_str(&quote_plain_json_string(json_string_field(
        result, "property",
    )?));
    output.push_str(",\"algorithm\":");
    output.push_str(&quote_plain_json_string(json_string_field(
        result,
        "algorithm",
    )?));
    output.push_str(",\"status\":");
    output.push_str(&quote_plain_json_string(json_string_field(
        result, "status",
    )?));
    output.push_str(",\"assumptions\":[");
    append_json_string_array(&mut output, assumptions)?;
    output.push_str("],\"signals\":{\"rtl\":[");
    append_json_string_array(&mut output, rtl_signals)?;
    output.push_str("],\"model\":[");
    append_json_string_array(&mut output, model_signals)?;
    output.push_str("]},\"queries\":[");
    for (index, query) in queries.iter().enumerate() {
        if index > 0 {
            output.push(',');
        }
        output.push_str("{\"id\":");
        output.push_str(&quote_plain_json_string(json_string_field(query, "id")?));
        output.push_str(",\"kind\":");
        output.push_str(&quote_plain_json_string(json_string_field(query, "kind")?));
        output.push_str(",\"status\":");
        output.push_str(&quote_plain_json_string(json_string_field(
            query, "status",
        )?));
        output.push_str(",\"cnf_path\":");
        output.push_str(&quote_plain_json_string(json_string_field(
            query, "cnf_path",
        )?));
        output.push_str(",\"cnf_sha256\":");
        output.push_str(&quote_plain_json_string(json_string_field(
            query,
            "cnf_sha256",
        )?));
        output.push('}');
    }
    output.push_str("]}\n");
    Ok(output)
}

/// Serialize the complete run-bundle manifest in the C++ writer's canonical
/// field order and layout. This serializes a fully assembled manifest record;
/// artifact construction and staged publication remain separate units.
pub fn serialize_manifest(manifest: &JsonValue) -> Result<String, String> {
    if json_string_field(manifest, "schema_version")? != BUNDLE_SCHEMA {
        return Err("unsupported result bundle schema".to_owned());
    }
    let profile = manifest.at("profile")?;
    let project = manifest.at("project")?;
    let model = manifest.at("model")?;
    let result = manifest.at("result")?;
    let sampling = manifest.at("sampling_context")?;
    let schemas = manifest.at("schemas")?;
    let build = manifest.at("build")?;
    let checker = manifest.at("checker")?;
    let limits = manifest.at("resource_limits")?;
    let parameters = project.at("parameters")?.object()?;
    let macros = project
        .object()?
        .get("macros")
        .map(JsonValue::object)
        .transpose()?;
    let include_dirs = project
        .object()?
        .get("include_dirs")
        .map(JsonValue::array)
        .transpose()?;

    let mut output = String::with_capacity(2048);
    output.push_str("{\n  \"schema_version\": ");
    output.push_str(&quote_plain_json_string(BUNDLE_SCHEMA));
    output.push_str(",\n  \"run_id\": ");
    append_quoted_field(&mut output, manifest, "run_id")?;
    output.push_str(",\n  \"command\": ");
    append_quoted_field(&mut output, manifest, "command")?;
    output.push_str(",\n  \"profile\": {\"id\": ");
    append_quoted_field(&mut output, profile, "id")?;
    output.push_str(", \"source_set_sha256\": ");
    append_quoted_field(&mut output, profile, "source_set_sha256")?;
    output.push_str("},\n  \"project\": {\"top_module\": ");
    append_quoted_field(&mut output, project, "top_module")?;
    output.push_str(", \"manifest_schema\": ");
    append_quoted_field(&mut output, project, "manifest_schema")?;
    output.push_str(", \"manifest_path\": ");
    append_quoted_field(&mut output, project, "manifest_path")?;
    output.push_str(", \"manifest_sha256\": ");
    append_quoted_field(&mut output, project, "manifest_sha256")?;
    output.push_str(", \"parameters\": {");
    append_string_map(&mut output, parameters)?;
    output.push('}');
    if let Some(macros) = macros.filter(|values| !values.is_empty()) {
        output.push_str(", \"macros\": {");
        append_string_map(&mut output, macros)?;
        output.push('}');
    }
    if let Some(include_dirs) = include_dirs.filter(|values| !values.is_empty()) {
        output.push_str(", \"include_dirs\": [");
        append_json_string_array(&mut output, include_dirs)?;
        output.push(']');
    }
    if json_string_field(project, "manifest_schema")?.ends_with("_2") {
        output.push_str(", \"external_source_root_count\": ");
        append_number_field(&mut output, project, "external_source_root_count")?;
    }
    append_roster(&mut output, "sources", project.at("sources")?.array()?)?;
    if let Some(headers) = project.object()?.get("headers")
        && !headers.array()?.is_empty()
    {
        append_roster(&mut output, "headers", headers.array()?)?;
    }
    output.push('}');

    output.push_str(",\n  \"model\": {\"path\": ");
    append_quoted_field(&mut output, model, "path")?;
    output.push_str(", \"schema_version\": ");
    append_quoted_field(&mut output, model, "schema_version")?;
    output.push_str(", \"size_bytes\":");
    append_number_field(&mut output, model, "size_bytes")?;
    output.push_str(", \"sha256\":");
    append_quoted_field(&mut output, model, "sha256")?;
    output.push_str("},\n  \"result\": {\"status\": ");
    append_quoted_field(&mut output, result, "status")?;
    output.push_str(", \"property\": ");
    append_quoted_field(&mut output, result, "property")?;
    output.push_str(", \"algorithm\": ");
    append_quoted_field(&mut output, result, "algorithm")?;
    output.push_str(", \"detail\": ");
    append_quoted_field(&mut output, result, "detail")?;
    output.push_str(", \"bound\":");
    append_number_field(&mut output, result, "bound")?;
    output.push_str(", \"vacuity\":");
    append_quoted_field(&mut output, result, "vacuity")?;
    output.push_str(", \"boundary_obligations\":");
    append_quoted_field(&mut output, result, "boundary_obligations")?;
    output.push_str(", \"duration_ms\":");
    append_number_field(&mut output, result, "duration_ms")?;
    output.push_str("},\n  \"assumptions\": [");
    append_json_string_array(&mut output, manifest.at("assumptions")?.array()?)?;
    output.push_str("],\n  \"sampling_context\": {\"clock\": ");
    append_quoted_field(&mut output, sampling, "clock")?;
    output.push_str(", \"edge\": ");
    append_quoted_field(&mut output, sampling, "edge")?;
    output.push_str("},\n  \"reset_initial_policy\": ");
    append_quoted_field(&mut output, manifest, "reset_initial_policy")?;
    output.push_str(",\n  \"schemas\": {\"bundle\":");
    append_quoted_field(&mut output, schemas, "bundle")?;
    output.push_str(",\"model\":");
    append_quoted_field(&mut output, schemas, "model")?;
    output.push_str(",\"query\":");
    append_quoted_field(&mut output, schemas, "query")?;
    output.push_str(",\"trace\":");
    append_quoted_field(&mut output, schemas, "trace")?;
    output.push_str("},\n  \"build\": {\"id\":");
    append_quoted_field(&mut output, build, "id")?;
    output.push_str(",\"compiler\":");
    append_quoted_field(&mut output, build, "compiler")?;
    output.push_str(",\"executable_sha256\":");
    append_quoted_field(&mut output, build, "executable_sha256")?;
    output.push_str("},\n  \"components\": [");
    append_components(&mut output, manifest.at("components")?.array()?)?;
    output.push_str("],\n  \"checker\": {\"id\":");
    append_quoted_field(&mut output, checker, "id")?;
    output.push_str(",\"fingerprint_sha256\":");
    append_quoted_field(&mut output, checker, "fingerprint_sha256")?;
    output.push_str(",\"proof_artifact_schema\":");
    append_quoted_field(&mut output, checker, "proof_artifact_schema")?;
    output.push_str("},\n  \"resource_limits\": {\"decisions\":");
    append_number_field(&mut output, limits, "decisions")?;
    output.push_str(",\"propagations\":");
    append_number_field(&mut output, limits, "propagations")?;
    output.push_str(",\"zero_means_unlimited\":");
    output.push_str(if limits.at("zero_means_unlimited")?.boolean()? {
        "true"
    } else {
        "false"
    });
    output.push_str("},\n  \"queries\": [");
    append_manifest_queries(&mut output, manifest.at("queries")?.array()?)?;
    output.push_str("],\n  \"artifacts\": [");
    append_artifact_records(&mut output, manifest.at("artifacts")?.array()?)?;
    output.push_str("]\n}\n");
    Ok(output)
}

fn append_quoted_field(output: &mut String, value: &JsonValue, key: &str) -> Result<(), String> {
    output.push_str(&quote_plain_json_string(json_string_field(value, key)?));
    Ok(())
}

fn append_number_field(output: &mut String, value: &JsonValue, key: &str) -> Result<(), String> {
    output.push_str(&value.at(key)?.number()?.to_string());
    Ok(())
}

fn append_string_map(
    output: &mut String,
    values: &BTreeMap<String, JsonValue>,
) -> Result<(), String> {
    for (index, (key, value)) in values.iter().enumerate() {
        if index > 0 {
            output.push(',');
        }
        output.push_str(&quote_plain_json_string(key));
        output.push(':');
        output.push_str(&quote_plain_json_string(value.string()?));
    }
    Ok(())
}

fn append_roster(output: &mut String, field: &str, files: &[JsonValue]) -> Result<(), String> {
    output.push_str(", \"");
    output.push_str(field);
    output.push_str("\": [");
    for (index, file) in files.iter().enumerate() {
        if index > 0 {
            output.push(',');
        }
        output.push_str("{\"path\":");
        append_quoted_field(output, file, "path")?;
        output.push_str(",\"snapshot_path\":");
        append_quoted_field(output, file, "snapshot_path")?;
        output.push_str(",\"size_bytes\":");
        append_number_field(output, file, "size_bytes")?;
        output.push_str(",\"sha256\":");
        append_quoted_field(output, file, "sha256")?;
        output.push('}');
    }
    output.push(']');
    Ok(())
}

fn append_components(output: &mut String, components: &[JsonValue]) -> Result<(), String> {
    for (index, component) in components.iter().enumerate() {
        if index > 0 {
            output.push(',');
        }
        output.push_str("{\"id\":");
        append_quoted_field(output, component, "id")?;
        output.push_str(",\"source_sha256\":");
        append_quoted_field(output, component, "source_sha256")?;
        output.push('}');
    }
    Ok(())
}

fn append_manifest_queries(output: &mut String, queries: &[JsonValue]) -> Result<(), String> {
    for (index, query) in queries.iter().enumerate() {
        if index > 0 {
            output.push(',');
        }
        output.push_str("{\"id\":");
        append_quoted_field(output, query, "id")?;
        output.push_str(",\"kind\":");
        append_quoted_field(output, query, "kind")?;
        output.push_str(",\"algorithm\":");
        append_quoted_field(output, query, "algorithm")?;
        output.push_str(",\"property\":");
        append_quoted_field(output, query, "property")?;
        output.push_str(",\"bound\":");
        append_number_field(output, query, "bound")?;
        output.push_str(",\"status\":");
        append_quoted_field(output, query, "status")?;
        output.push_str(",\"cnf_path\":");
        append_quoted_field(output, query, "cnf_path")?;
        output.push_str(",\"cnf_sha256\":");
        append_quoted_field(output, query, "cnf_sha256")?;
        output.push('}');
    }
    Ok(())
}

fn append_artifact_records(output: &mut String, files: &[JsonValue]) -> Result<(), String> {
    for (index, file) in files.iter().enumerate() {
        if index > 0 {
            output.push(',');
        }
        output.push_str("{\"path\":");
        append_quoted_field(output, file, "path")?;
        output.push_str(",\"role\":");
        append_quoted_field(output, file, "role")?;
        output.push_str(",\"size_bytes\":");
        append_number_field(output, file, "size_bytes")?;
        output.push_str(",\"sha256\":");
        append_quoted_field(output, file, "sha256")?;
        output.push('}');
    }
    Ok(())
}

fn append_json_string_array(output: &mut String, values: &[JsonValue]) -> Result<(), String> {
    for (index, value) in values.iter().enumerate() {
        if index > 0 {
            output.push(',');
        }
        output.push_str(&quote_plain_json_string(value.string()?));
    }
    Ok(())
}

fn json_string_field<'a>(value: &'a JsonValue, key: &str) -> Result<&'a str, String> {
    value.at(key)?.string()
}

/// Match the C++ `JsonStringFormat::Plain` byte escaping, including lowercase
/// hex escapes for control characters and unescaped non-ASCII UTF-8 bytes.
fn quote_plain_json_string(value: &str) -> String {
    const HEX: &[u8; 16] = b"0123456789abcdef";
    let mut output = Vec::with_capacity(value.len() + 2);
    output.push(b'\"');
    for byte in value.bytes() {
        match byte {
            b'\"' | b'\\' => {
                output.push(b'\\');
                output.push(byte);
            }
            0..=31 => match byte {
                b'\x08' => output.extend_from_slice(b"\\b"),
                b'\x0c' => output.extend_from_slice(b"\\f"),
                b'\n' => output.extend_from_slice(b"\\n"),
                b'\r' => output.extend_from_slice(b"\\r"),
                b'\t' => output.extend_from_slice(b"\\t"),
                control => {
                    output.extend_from_slice(b"\\u00");
                    output.push(HEX[(control >> 4) as usize]);
                    output.push(HEX[(control & 0x0f) as usize]);
                }
            },
            _ => output.push(byte),
        }
    }
    output.push(b'\"');
    String::from_utf8(output).expect("input UTF-8 remains valid after JSON escaping")
}

fn validate_snapshot_hash(file: &SnapshotFile) -> Result<(), String> {
    let actual = sha256_hex(&file.contents).map_err(|error| error.to_string())?;
    if actual != file.sha256 {
        return Err(format!(
            "project snapshot hash changed before bundle capture: {}",
            file.relative_path
        ));
    }
    Ok(())
}

fn append_snapshot(
    artifacts: &mut Vec<ArtifactPayload>,
    paths: &mut BTreeMap<String, ()>,
    path: String,
    role: &str,
    file: &SnapshotFile,
) -> Result<(), String> {
    let path = normalized_relative_path(&path)?;
    validate_snapshot_hash(file)?;
    if paths.insert(path.clone(), ()).is_some() {
        return Err(format!("duplicate bundle artifact path: {path}"));
    }
    artifacts.push(ArtifactPayload {
        path,
        role: role.to_owned(),
        contents: Arc::clone(&file.contents),
        sha256: file.sha256.clone(),
    });
    Ok(())
}

fn normalized_relative_path(path: &str) -> Result<String, String> {
    if path.is_empty()
        || path.contains(['\\', '\0'])
        || path.starts_with('/')
        || path.ends_with('/')
    {
        return Err("bundle manifest contains an invalid artifact path".to_owned());
    }
    let mut components = path.split('/');
    let first = components.next().unwrap_or_default();
    if first.is_empty()
        || path.split('/').any(|component| {
            component.is_empty() || component == "." || component == ".." || component.contains(':')
        })
    {
        return Err(
            "bundle manifest artifact path escapes the bundle root or is not normalized".to_owned(),
        );
    }
    let parsed = Path::new(path);
    if parsed.is_absolute()
        || parsed.components().any(|component| {
            matches!(
                component,
                std::path::Component::Prefix(_)
                    | std::path::Component::RootDir
                    | std::path::Component::CurDir
                    | std::path::Component::ParentDir
            )
        })
    {
        return Err("bundle manifest contains a rooted or unnormalized artifact path".to_owned());
    }
    Ok(path.to_owned())
}

fn checked_artifact_path(root: &Path, relative_path: &str) -> Result<PathBuf, String> {
    let normalized = normalized_relative_path(relative_path)?;
    let mut current = root.to_path_buf();
    let components: Vec<_> = normalized.split('/').collect();
    for (index, component) in components.iter().enumerate() {
        current.push(component);
        let metadata = fs::symlink_metadata(&current).map_err(|_| {
            format!("bundle artifact is missing or traverses a symbolic link: {relative_path}")
        })?;
        if metadata.file_type().is_symlink() {
            return Err(format!(
                "bundle artifact is missing or traverses a symbolic link: {relative_path}"
            ));
        }
        let last = index + 1 == components.len();
        if (!last && !metadata.is_dir()) || (last && !metadata.is_file()) {
            return Err(format!(
                "bundle artifact path has an invalid filesystem type: {relative_path}"
            ));
        }
    }
    Ok(current)
}

fn read_bounded_file(path: &Path, maximum_bytes: u64) -> Result<Vec<u8>, String> {
    let metadata = fs::metadata(path)
        .map_err(|_| format!("bundle file is missing or unreadable: {}", path.display()))?;
    let size = metadata.len();
    if !metadata.is_file() || size > maximum_bytes {
        return Err(format!(
            "bundle file is missing, unreadable, or exceeds the read limit: {}",
            path.display()
        ));
    }
    let length =
        usize::try_from(size).map_err(|_| "bundle file size does not fit memory".to_owned())?;
    let mut input =
        File::open(path).map_err(|_| format!("cannot open bundle file: {}", path.display()))?;
    let mut content = Vec::new();
    content
        .try_reserve_exact(length)
        .map_err(|_| "cannot allocate memory for bundle file".to_owned())?;
    content.resize(length, 0);
    if !content.is_empty() {
        input.read_exact(&mut content).map_err(|_| {
            format!(
                "bundle file changed or failed while reading: {}",
                path.display()
            )
        })?;
    }
    let mut extra = [0_u8; 1];
    if input.read(&mut extra).map_err(|_| {
        format!(
            "bundle file changed or failed while reading: {}",
            path.display()
        )
    })? != 0
    {
        return Err(format!(
            "bundle file changed or failed while reading: {}",
            path.display()
        ));
    }
    Ok(content)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::atomic::{AtomicU64, Ordering};
    use std::time::{SystemTime, UNIX_EPOCH};

    static NEXT_DIRECTORY: AtomicU64 = AtomicU64::new(0);

    struct TestDirectory(PathBuf);

    impl TestDirectory {
        fn new() -> Self {
            let nonce = SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .expect("system time follows Unix epoch")
                .as_nanos();
            let sequence = NEXT_DIRECTORY.fetch_add(1, Ordering::Relaxed);
            let path = std::env::temp_dir().join(format!(
                "q3aformal-bundle-{}-{nonce}-{sequence}",
                std::process::id()
            ));
            fs::create_dir_all(&path).expect("create isolated test directory");
            Self(path)
        }

        fn path(&self) -> &Path {
            &self.0
        }
    }

    impl Drop for TestDirectory {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    fn write_bundle(directory: &Path, artifacts: &[(&str, &str, &[u8])]) {
        let mut rows = Vec::new();
        for (path, role, bytes) in artifacts {
            let destination = directory.join(path.replace('/', std::path::MAIN_SEPARATOR_STR));
            fs::create_dir_all(destination.parent().expect("artifact has parent"))
                .expect("create artifact parent");
            fs::write(&destination, bytes).expect("write artifact");
            let hash = sha256_hex(bytes).expect("hash test artifact");
            rows.push(format!(
                "{{\"path\":\"{path}\",\"role\":\"{role}\",\"size_bytes\":{},\"sha256\":\"{hash}\"}}",
                bytes.len()
            ));
        }
        let manifest = format!(
            "{{\"schema_version\":\"{BUNDLE_SCHEMA}\",\"artifacts\":[{}]}}",
            rows.join(",")
        );
        let manifest_hash = sha256_hex(manifest.as_bytes()).expect("hash test manifest");
        fs::write(directory.join("manifest.json"), manifest).expect("write test manifest");
        fs::write(
            directory.join("manifest.sha256"),
            format!("{manifest_hash}\r\n"),
        )
        .expect("write test sidecar");
    }

    #[test]
    fn verifies_manifest_and_streamed_artifacts_then_reads_with_recheck() {
        let directory = TestDirectory::new();
        write_bundle(
            directory.path(),
            &[("rtl/top.sv", "rtl_source", b"module top; endmodule\n")],
        );

        let verified = verify_integrity(directory.path()).expect("valid bundle integrity");
        assert_eq!(verified.artifacts().len(), 1);
        assert_eq!(
            verified
                .read_artifact("rtl/top.sv", 1024)
                .expect("read verified file"),
            b"module top; endmodule\n"
        );
    }

    #[test]
    fn rejects_a_manifest_sidecar_mismatch() {
        let directory = TestDirectory::new();
        write_bundle(directory.path(), &[("artifact.bin", "test", b"data")]);
        fs::write(directory.path().join("manifest.sha256"), "0".repeat(64))
            .expect("change sidecar");
        assert!(
            verify_integrity(directory.path())
                .expect_err("bad sidecar rejected")
                .contains("does not match")
        );
    }

    #[test]
    fn rejects_artifact_mutation_after_inventory() {
        let directory = TestDirectory::new();
        write_bundle(directory.path(), &[("artifact.bin", "test", b"data")]);
        let verified = verify_integrity(directory.path()).expect("valid bundle integrity");
        fs::write(directory.path().join("artifact.bin"), b"changed").expect("mutate artifact");
        assert!(
            verified
                .read_artifact("artifact.bin", 1024)
                .expect_err("mutated artifact rejected")
                .contains("changed after integrity verification")
        );
    }

    #[test]
    fn rejects_duplicate_artifact_paths() {
        let directory = TestDirectory::new();
        let bytes = b"data";
        write_bundle(
            directory.path(),
            &[
                ("artifact.bin", "test", bytes),
                ("artifact.bin", "test", bytes),
            ],
        );
        assert!(
            verify_integrity(directory.path())
                .expect_err("duplicate paths rejected")
                .contains("duplicate artifact identity")
        );
    }

    #[test]
    fn rejects_paths_that_escape_or_are_not_portable() {
        for invalid in [
            "",
            "/outside",
            "C:/outside",
            "../outside",
            "a/../outside",
            "a/./file",
            "a//file",
            "a/",
            "a\\file",
        ] {
            assert!(
                normalized_relative_path(invalid).is_err(),
                "accepted {invalid:?}"
            );
        }
        assert_eq!(
            normalized_relative_path("source-snapshot/rtl/top.sv").unwrap(),
            "source-snapshot/rtl/top.sv"
        );
    }

    #[test]
    fn maps_retained_project_inputs_to_cpp_snapshot_paths_without_copying() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("../source-manager/fixtures/library-project/project.q3a");
        let snapshot = q3aformal_source_manager::capture_project_source_snapshot(&manifest)
            .expect("source manager captures the supported fixture");
        let artifacts =
            source_snapshot_artifacts(&snapshot).expect("valid snapshot maps to bundle paths");
        let paths: Vec<_> = artifacts
            .iter()
            .map(|artifact| artifact.path.as_str())
            .collect();

        assert_eq!(paths.first(), Some(&"source-snapshot/project.q3a"));
        assert!(paths.iter().any(|path| path.ends_with("rtl/top.sv")));
        assert!(paths.iter().any(|path| path.ends_with("library_leaf.sv")));
        assert!(paths.iter().any(|path| path.ends_with("library_defs.svh")));
        assert!(paths.iter().any(|path| path.ends_with("lists/sources.f")));
        for artifact in &artifacts {
            assert_eq!(sha256_hex(&artifact.contents).unwrap(), artifact.sha256);
        }

        let top = snapshot
            .sources
            .iter()
            .find(|file| file.relative_path.ends_with("rtl/top.sv"))
            .expect("top RTL snapshot exists");
        let top_artifact = artifacts
            .iter()
            .find(|artifact| artifact.path.ends_with("rtl/top.sv"))
            .expect("top RTL bundle artifact exists");
        assert!(Arc::ptr_eq(&top.contents, &top_artifact.contents));
    }

    #[test]
    fn serializes_summary_with_cpp_field_order_and_string_escaping() {
        let summary = parse(
            r#"{"schema_version":"Q3A-RUN-SUMMARY-1","run_id":"r\"1","status":"PASS","property":"μ\u0001p","algorithm":"bmc","detail":"line\nnext","vacuity":"NONVACUOUS","boundary_obligations":"COMPLETE","model_sha256":"abc","queries":[{"id":"q1","kind":"assertion","status":"UNSAT","cnf_sha256":"def"}]}"#,
        )
        .expect("summary JSON parses");
        assert_eq!(
            serialize_run_summary(&summary).expect("summary serializes"),
            "{\"schema_version\":\"Q3A-RUN-SUMMARY-1\",\"run_id\":\"r\\\"1\",\"status\":\"PASS\",\"property\":\"μ\\u0001p\",\"algorithm\":\"bmc\",\"detail\":\"line\\nnext\",\"vacuity\":\"NONVACUOUS\",\"boundary_obligations\":\"COMPLETE\",\"model_sha256\":\"abc\",\"queries\":[{\"id\":\"q1\",\"kind\":\"assertion\",\"status\":\"UNSAT\",\"cnf_sha256\":\"def\"}]}\n"
        );
    }

    #[test]
    fn rejects_unknown_summary_schema() {
        let summary = parse(
            r#"{"schema_version":"future","run_id":"r","status":"PASS","property":"p","algorithm":"bmc","detail":"","vacuity":"NONE","boundary_obligations":"COMPLETE","model_sha256":"abc","queries":[]}"#,
        )
        .expect("summary JSON parses");
        assert_eq!(
            serialize_run_summary(&summary).expect_err("unknown schema rejected"),
            "unsupported run summary schema"
        );
    }

    #[test]
    fn serializes_property_result_and_preserves_signal_and_query_order() {
        let result = parse(
            r#"{"schema_version":"Q3A-PROPERTY-RESULT-2","property":"p","algorithm":"bmc","status":"FAIL","assumptions":["a","b"],"signals":{"rtl":["z","a"],"model":["m"]},"queries":[{"id":"q","kind":"assertion","status":"SAT","cnf_path":"queries/p.cnf","cnf_sha256":"abc"}]}"#,
        )
        .expect("property result JSON parses");
        assert_eq!(
            serialize_property_result(&result).expect("property result serializes"),
            "{\"schema_version\":\"Q3A-PROPERTY-RESULT-2\",\"property\":\"p\",\"algorithm\":\"bmc\",\"status\":\"FAIL\",\"assumptions\":[\"a\",\"b\"],\"signals\":{\"rtl\":[\"z\",\"a\"],\"model\":[\"m\"]},\"queries\":[{\"id\":\"q\",\"kind\":\"assertion\",\"status\":\"SAT\",\"cnf_path\":\"queries/p.cnf\",\"cnf_sha256\":\"abc\"}]}\n"
        );
    }
}
