#![forbid(unsafe_code)]

//! Transactional portable bundle writer for already-produced proof evidence.

use crate::{
    ArtifactPayload, JsonValue, normalized_relative_path, serialize_manifest,
    serialize_property_result, serialize_run_summary,
};
use q3aformal_sat::sha256_hex;
use std::collections::{BTreeMap, BTreeSet};
use std::fs::{self, OpenOptions};
use std::io::Write;
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::{SystemTime, UNIX_EPOCH};

const MAX_BUNDLE_ARTIFACTS: usize = 100_000;

#[derive(Clone, Debug)]
pub struct BundleWriteRequest {
    /// Final directory. Its last path component must equal manifest `run_id`.
    pub output_directory: PathBuf,
    /// Fully assembled metadata; its `artifacts` inventory is replaced by the
    /// records computed from the exact payload bytes written below.
    pub manifest: JsonValue,
    /// Artifacts in C++ writer order, excluding property-result and summary;
    /// this normally starts with `source_snapshot_artifacts(...)`.
    pub artifacts: Vec<ArtifactPayload>,
    pub property_result: JsonValue,
    pub summary: JsonValue,
}

#[derive(Clone, Debug, PartialEq, Eq)]
struct WrittenRecord {
    path: String,
    role: String,
    size_bytes: u64,
    sha256: String,
}

/// Write a new bundle directory with C++-compatible artifact order and a
/// same-parent staging directory. Existing output directories are refused.
/// Proof semantics are not checked here; callers must supply validated
/// artifacts and use the separate replay/checker layers.
pub fn write_result_bundle(request: BundleWriteRequest) -> Result<(), String> {
    let run_id = string_field(&request.manifest, "run_id")?;
    let property = string_field(request.manifest.at("result")?, "property")?;
    validate_property_component(property)?;
    let output_name = request
        .output_directory
        .file_name()
        .and_then(|name| name.to_str())
        .ok_or_else(|| "bundle output directory must have a UTF-8 run-id name".to_owned())?;
    if output_name.is_empty() || output_name != run_id {
        return Err("bundle output directory name must match the manifest run_id".to_owned());
    }
    if request.artifacts.len() > MAX_BUNDLE_ARTIFACTS.saturating_sub(2) {
        return Err("bundle has too many artifacts".to_owned());
    }

    validate_result_identity(
        &request.manifest,
        &request.property_result,
        &request.summary,
    )?;
    let mut payloads = request.artifacts;
    let property_path = format!("properties/{property}/property.json");
    payloads.push(ArtifactPayload {
        path: property_path,
        role: "property_result".to_owned(),
        contents: Arc::from(serialize_property_result(&request.property_result)?.into_bytes()),
        sha256: String::new(),
    });
    payloads.push(ArtifactPayload {
        path: "summary.json".to_owned(),
        role: "run_summary".to_owned(),
        contents: Arc::from(serialize_run_summary(&request.summary)?.into_bytes()),
        sha256: String::new(),
    });

    let records = payloads
        .iter()
        .map(record_payload)
        .collect::<Result<Vec<_>, _>>()?;
    let by_path: BTreeMap<_, _> = records
        .iter()
        .map(|record| (record.path.as_str(), record))
        .collect();
    if by_path.len() != records.len() {
        return Err("duplicate bundle artifact path".to_owned());
    }
    validate_evidence_links(
        &request.manifest,
        &request.property_result,
        &request.summary,
        &by_path,
    )?;

    let mut manifest = request.manifest;
    set_artifact_inventory(&mut manifest, &records)?;
    let manifest_bytes = serialize_manifest(&manifest)?.into_bytes();
    let manifest_digest = sha256_hex(&manifest_bytes).map_err(|error| error.to_string())?;

    let staging = StagingDirectory::new(&request.output_directory)?;
    for (payload, record) in payloads.iter().zip(&records) {
        write_staged_file(staging.path(), &record.path, &payload.contents)?;
    }
    write_staged_file(staging.path(), "manifest.json", &manifest_bytes)?;
    write_staged_file(
        staging.path(),
        "manifest.sha256",
        format!("{manifest_digest}\n").as_bytes(),
    )?;
    staging.publish()
}

fn record_payload(payload: &ArtifactPayload) -> Result<WrittenRecord, String> {
    let path = normalized_relative_path(&payload.path)?;
    if payload.role.is_empty() {
        return Err(format!("bundle artifact has an empty role: {path}"));
    }
    let size_bytes = u64::try_from(payload.contents.len())
        .map_err(|_| format!("bundle artifact size does not fit: {path}"))?;
    let sha256 = sha256_hex(&payload.contents).map_err(|error| error.to_string())?;
    if !payload.sha256.is_empty() && payload.sha256 != sha256 {
        return Err(format!(
            "bundle artifact digest changed before write: {path}"
        ));
    }
    Ok(WrittenRecord {
        path,
        role: payload.role.clone(),
        size_bytes,
        sha256,
    })
}

fn validate_result_identity(
    manifest: &JsonValue,
    property_result: &JsonValue,
    summary: &JsonValue,
) -> Result<(), String> {
    let result = manifest.at("result")?;
    for (left, right, label) in [
        (result, property_result, "property result"),
        (result, summary, "summary"),
    ] {
        for key in ["property", "algorithm", "status"] {
            if string_field(left, key)? != string_field(right, key)? {
                return Err(format!("bundle {label} identity disagrees on {key}"));
            }
        }
    }
    for key in ["detail", "vacuity", "boundary_obligations"] {
        if string_field(result, key)? != string_field(summary, key)? {
            return Err(format!(
                "bundle summary disagrees with manifest result on {key}"
            ));
        }
    }
    if string_field(manifest, "run_id")? != string_field(summary, "run_id")? {
        return Err("bundle summary run_id disagrees with manifest".to_owned());
    }
    Ok(())
}

fn validate_evidence_links(
    manifest: &JsonValue,
    property_result: &JsonValue,
    summary: &JsonValue,
    artifacts: &BTreeMap<&str, &WrittenRecord>,
) -> Result<(), String> {
    let model = manifest.at("model")?;
    let model_path = string_field(model, "path")?;
    let model_record = artifacts
        .get(model_path)
        .ok_or_else(|| format!("bundle model artifact is missing: {model_path}"))?;
    if model_record.role != "canonical_tir"
        || model_record.sha256 != string_field(model, "sha256")?
        || model_record.size_bytes != number_field(model, "size_bytes")?
        || model_record.sha256 != string_field(summary, "model_sha256")?
    {
        return Err("bundle model artifact identity disagrees with its metadata".to_owned());
    }

    let manifest_queries = manifest.at("queries")?.array()?;
    let mut queries_by_id = BTreeMap::new();
    for query in manifest_queries {
        let id = string_field(query, "id")?;
        if queries_by_id.insert(id, query).is_some() {
            return Err(format!("duplicate bundle query ID: {id}"));
        }
        let path = string_field(query, "cnf_path")?;
        let record = artifacts
            .get(path)
            .ok_or_else(|| format!("bundle query CNF artifact is missing: {path}"))?;
        if record.role != "query_cnf" || record.sha256 != string_field(query, "cnf_sha256")? {
            return Err(format!("bundle query CNF identity mismatch: {path}"));
        }
    }
    for (documents, has_path) in [(property_result, true), (summary, false)] {
        let document_queries = documents.at("queries")?.array()?;
        if document_queries.len() != manifest_queries.len() {
            return Err("bundle query count disagrees across result documents".to_owned());
        }
        let mut seen = BTreeSet::new();
        for query in document_queries {
            let id = string_field(query, "id")?;
            if !seen.insert(id) {
                return Err(format!(
                    "duplicate query ID in bundle result document: {id}"
                ));
            }
            let matching = queries_by_id
                .get(id)
                .copied()
                .ok_or_else(|| format!("bundle evidence refers to unknown query: {id}"))?;
            for key in ["kind", "status", "cnf_sha256"] {
                if string_field(query, key)? != string_field(matching, key)? {
                    return Err(format!("bundle evidence {key} disagrees for query: {id}"));
                }
            }
            if has_path && string_field(query, "cnf_path")? != string_field(matching, "cnf_path")? {
                return Err(format!(
                    "bundle property query path disagrees for query: {id}"
                ));
            }
        }
    }
    let project_path = string_field(manifest.at("project")?, "manifest_path")?;
    let project_record = artifacts
        .get(project_path)
        .ok_or_else(|| format!("bundle project manifest artifact is missing: {project_path}"))?;
    if project_record.role != "project_manifest"
        || project_record.sha256 != string_field(manifest.at("project")?, "manifest_sha256")?
    {
        return Err("bundle project manifest artifact identity mismatch".to_owned());
    }
    let project = manifest.at("project")?;
    for field in ["sources", "headers"] {
        let Some(roster) = project.object()?.get(field) else {
            continue;
        };
        for source in roster.array()? {
            let path = string_field(source, "snapshot_path")?;
            let record = artifacts
                .get(path)
                .ok_or_else(|| format!("bundle RTL snapshot artifact is missing: {path}"))?;
            if record.role != "rtl_source"
                || record.sha256 != string_field(source, "sha256")?
                || record.size_bytes != number_field(source, "size_bytes")?
            {
                return Err(format!("bundle RTL snapshot identity mismatch: {path}"));
            }
        }
    }
    Ok(())
}

fn set_artifact_inventory(
    manifest: &mut JsonValue,
    records: &[WrittenRecord],
) -> Result<(), String> {
    let JsonValue::Object(fields) = manifest else {
        return Err("bundle manifest JSON value is not an object".to_owned());
    };
    fields.insert(
        "artifacts".to_owned(),
        JsonValue::Array(
            records
                .iter()
                .map(|record| {
                    JsonValue::Object(BTreeMap::from([
                        ("path".to_owned(), JsonValue::String(record.path.clone())),
                        ("role".to_owned(), JsonValue::String(record.role.clone())),
                        (
                            "size_bytes".to_owned(),
                            JsonValue::Unsigned(record.size_bytes),
                        ),
                        (
                            "sha256".to_owned(),
                            JsonValue::String(record.sha256.clone()),
                        ),
                    ]))
                })
                .collect(),
        ),
    );
    Ok(())
}

fn string_field<'a>(value: &'a JsonValue, key: &str) -> Result<&'a str, String> {
    value.at(key)?.string()
}

fn number_field(value: &JsonValue, key: &str) -> Result<u64, String> {
    value.at(key)?.number()
}

fn write_staged_file(root: &Path, relative_path: &str, bytes: &[u8]) -> Result<(), String> {
    let normalized = normalized_relative_path(relative_path)?;
    let mut destination = root.to_path_buf();
    for component in normalized.split('/') {
        destination.push(component);
    }
    let parent = destination
        .parent()
        .ok_or_else(|| "bundle artifact has no parent directory".to_owned())?;
    fs::create_dir_all(parent)
        .map_err(|_| format!("cannot create bundle artifact directory: {relative_path}"))?;
    let mut file = OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(&destination)
        .map_err(|_| format!("cannot create bundle artifact: {relative_path}"))?;
    file.write_all(bytes)
        .map_err(|_| format!("failed while writing bundle artifact: {relative_path}"))?;
    file.flush()
        .map_err(|_| format!("failed while writing bundle artifact: {relative_path}"))
}

struct StagingDirectory {
    temporary: PathBuf,
    destination: PathBuf,
    parent: PathBuf,
    published: bool,
}

impl StagingDirectory {
    fn new(destination: &Path) -> Result<Self, String> {
        let absolute = if destination.is_absolute() {
            destination.to_path_buf()
        } else {
            std::env::current_dir()
                .map_err(|_| "cannot resolve current directory".to_owned())?
                .join(destination)
        };
        let name = absolute
            .file_name()
            .ok_or_else(|| "bundle output directory must have a run-id name".to_owned())?;
        let requested_parent = absolute
            .parent()
            .ok_or_else(|| "cannot resolve bundle output parent directory".to_owned())?;
        fs::create_dir_all(requested_parent)
            .map_err(|_| "cannot create bundle output parent directory".to_owned())?;
        let parent = fs::canonicalize(requested_parent)
            .map_err(|_| "cannot resolve bundle output parent directory".to_owned())?;
        let destination = parent.join(name);
        if path_exists(&destination)? {
            return Err(format!(
                "bundle output already exists: {}",
                destination.display()
            ));
        }

        static NEXT_DIRECTORY: AtomicU64 = AtomicU64::new(0);
        let mut temporary = None;
        for _ in 0..16 {
            let nonce = SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .map_err(|_| "system clock is before Unix epoch".to_owned())?
                .as_nanos();
            let sequence = NEXT_DIRECTORY.fetch_add(1, Ordering::Relaxed);
            let candidate = parent.join(format!(".q3ab-{nonce}-{sequence}"));
            match fs::create_dir(&candidate) {
                Ok(()) => {
                    temporary = Some(candidate);
                    break;
                }
                Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => continue,
                Err(_) => return Err("cannot create temporary bundle directory".to_owned()),
            }
        }
        let temporary = temporary
            .ok_or_else(|| "cannot allocate a unique temporary bundle directory".to_owned())?;
        let temporary = match fs::canonicalize(&temporary) {
            Ok(path) => path,
            Err(_) => {
                // The candidate was created in the canonical parent above.
                // Remove only that exact newly-created empty directory.
                // Any cleanup failure is harmless; the write still fails.
                let _ = fs::remove_dir(&temporary);
                return Err("cannot resolve temporary bundle directory".to_owned());
            }
        };
        Ok(Self {
            temporary,
            destination,
            parent,
            published: false,
        })
    }

    fn path(&self) -> &Path {
        &self.temporary
    }

    fn publish(mut self) -> Result<(), String> {
        if path_exists(&self.destination)? {
            return Err(format!(
                "bundle output already exists: {}",
                self.destination.display()
            ));
        }
        fs::rename(&self.temporary, &self.destination)
            .map_err(|_| "cannot publish completed result bundle".to_owned())?;
        self.published = true;
        Ok(())
    }
}

impl Drop for StagingDirectory {
    fn drop(&mut self) {
        if self.published || self.temporary.parent() != Some(self.parent.as_path()) {
            return;
        }
        let Ok(metadata) = fs::symlink_metadata(&self.temporary) else {
            return;
        };
        if metadata.file_type().is_symlink() || !metadata.is_dir() {
            return;
        }
        if fs::canonicalize(&self.temporary).ok().as_deref() == Some(self.temporary.as_path()) {
            let _ = fs::remove_dir_all(&self.temporary);
        }
    }
}

fn path_exists(path: &Path) -> Result<bool, String> {
    match fs::symlink_metadata(path) {
        Ok(_) => Ok(true),
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => Ok(false),
        Err(_) => Err("cannot inspect bundle output path".to_owned()),
    }
}

fn validate_property_component(property: &str) -> Result<(), String> {
    if property.is_empty()
        || property == "."
        || property == ".."
        || !property.bytes().all(|byte| {
            byte.is_ascii_alphanumeric() || matches!(byte, b'_' | b'-' | b'.' | b'$' | b'[' | b']')
        })
    {
        return Err("property name is not safe as a bundle path component".to_owned());
    }
    Ok(())
}
