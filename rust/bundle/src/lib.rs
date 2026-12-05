#![forbid(unsafe_code)]

//! Integrity-only reader for the portable Q3AFORMAL result-bundle envelope.
//!
//! This crate verifies the manifest sidecar and every artifact's path, type,
//! length, and SHA-256. It deliberately does not claim semantic proof or trace
//! verification; those checks are separate migration units.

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
    artifacts: BTreeMap<String, ArtifactRecord>,
}

impl VerifiedBundle {
    pub fn manifest(&self) -> &JsonValue {
        &self.manifest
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
}
