//! Read-only navigation of the source snapshot in an integrity-checked bundle.

use crate::preview::Preview;
use crate::project_tree::{ProjectEntry, hexadecimal_preview};
use q3aformal_bundle::VerifiedBundle;
use std::collections::BTreeSet;
use std::ffi::OsString;
use std::path::{Component, Path};
use std::rc::Rc;

const SNAPSHOT: &str = "source-snapshot/";
const PREVIEW_BYTES: usize = 2 * 1024 * 1024;

/// A logical source tree backed by the verified bundle inventory.
pub struct ArchivedProject {
    bundle: Rc<VerifiedBundle>,
}

impl ArchivedProject {
    pub fn new(bundle: Rc<VerifiedBundle>) -> Option<Self> {
        bundle
            .artifacts()
            .range(SNAPSHOT.to_owned()..)
            .next()
            .is_some_and(|(key, _)| key.starts_with(SNAPSHOT))
            .then_some(Self { bundle })
    }

    pub fn contains_file(&self, relative: &Path) -> bool {
        artifact_path(relative).is_ok_and(|path| self.bundle.artifacts().contains_key(&path))
    }

    /// List one directory in the C++ archive tree's lexical path order.
    pub fn children(&self, relative: &Path) -> Result<Vec<ProjectEntry>, String> {
        let mut prefix = artifact_path(relative)?;
        if !relative.as_os_str().is_empty() {
            if self.bundle.artifacts().contains_key(&prefix) {
                return Err(format!(
                    "Archived project path is a file: {}",
                    relative.display()
                ));
            }
            prefix.push('/');
        }
        let mut children = Vec::new();
        let mut seen = BTreeSet::new();
        for path in self
            .bundle
            .artifacts()
            .range(prefix.clone()..)
            .map(|(key, _)| key)
        {
            let Some(remainder) = path.strip_prefix(&prefix) else {
                break;
            };
            let (name, directory) = remainder
                .split_once('/')
                .map_or((remainder, false), |(name, _)| (name, true));
            if seen.insert(name) {
                children.push(ProjectEntry {
                    name: OsString::from(name),
                    relative_path: relative.join(name),
                    is_dir: directory,
                });
            }
        }
        if children.is_empty() && !relative.as_os_str().is_empty() {
            return Err(format!(
                "Archived project directory was not found: {}",
                relative.display()
            ));
        }
        Ok(children)
    }

    /// Read the same bounded text prefix as the C++ archived source viewer.
    pub fn preview(&self, relative: &Path) -> Result<Preview, String> {
        let path = artifact_path(relative)?;
        let bytes = self
            .bundle
            .read_artifact_prefix(&path, PREVIEW_BYTES as u64)?;
        let capped = bytes.len() == PREVIEW_BYTES;
        let bytes = bytes.strip_prefix(b"\xef\xbb\xbf").unwrap_or(&bytes);
        let text = if bytes.contains(&0) {
            hexadecimal_preview(bytes)
        } else {
            match std::str::from_utf8(bytes) {
                Ok(text) => text.to_owned(),
                Err(error) if capped && error.error_len().is_none() => {
                    let valid = &bytes[..error.valid_up_to()];
                    std::str::from_utf8(valid)
                        .expect("valid UTF-8 prefix")
                        .to_owned()
                }
                Err(_) => hexadecimal_preview(bytes),
            }
        };
        Ok(Preview { label: path, text })
    }
}

fn artifact_path(relative: &Path) -> Result<String, String> {
    let invalid = || format!("Invalid archived project path: {}", relative.display());
    let mut result = String::from(SNAPSHOT);
    for component in relative.components() {
        let Component::Normal(name) = component else {
            return Err(invalid());
        };
        let name = name.to_str().ok_or_else(invalid)?;
        if name.contains(['\\', ':', '\0']) {
            return Err(invalid());
        }
        if result.len() > SNAPSHOT.len() {
            result.push('/');
        }
        result.push_str(name);
    }
    Ok(result)
}

#[cfg(test)]
mod tests {
    use super::*;
    use q3aformal_bundle::verify_integrity;
    use q3aformal_sat::sha256_hex;
    use std::fs;
    use std::path::PathBuf;
    use std::time::{SystemTime, UNIX_EPOCH};

    struct Scratch(PathBuf);

    impl Scratch {
        fn new() -> Self {
            let nonce = SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .unwrap()
                .as_nanos();
            let dir = std::env::temp_dir()
                .join(format!("q3a-archive-tree-{}-{nonce}", std::process::id()));
            fs::create_dir(&dir).unwrap();
            Self(dir)
        }

        fn bundle(&self, files: &[(&str, &[u8])]) -> Rc<VerifiedBundle> {
            let mut records = Vec::new();
            for (path, data) in files {
                let target = self.0.join(path);
                fs::create_dir_all(target.parent().unwrap()).unwrap();
                fs::write(target, data).unwrap();
                let hash = sha256_hex(data).unwrap();
                records.push(format!(
                    "{{\"path\":\"{path}\",\"role\":\"fixture\",\"size_bytes\":{},\"sha256\":\"{hash}\"}}",
                    data.len()
                ));
            }
            let manifest = format!(
                "{{\"schema_version\":\"Q3A-RUN-BUNDLE-1\",\"artifacts\":[{}]}}",
                records.join(",")
            );
            fs::write(self.0.join("manifest.json"), &manifest).unwrap();
            fs::write(
                self.0.join("manifest.sha256"),
                sha256_hex(manifest.as_bytes()).unwrap(),
            )
            .unwrap();
            Rc::new(verify_integrity(&self.0).unwrap())
        }
    }

    impl Drop for Scratch {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    #[test]
    fn displays_only_snapshot_paths_in_cpp_archive_order() {
        let scratch = Scratch::new();
        let bundle = scratch.bundle(&[
            ("source-snapshot/rtl/子/top.sv", b"module top; endmodule\n"),
            ("source-snapshot/filelists/list.f", b"rtl/top.sv\n"),
            ("source-snapshot/rtl.sv", b""),
            ("source-snapshot/project.q3a", b"Q3AFORMAL_PROJECT 1\n"),
            ("properties/p/trace.json", b"{}"),
        ]);
        let project = ArchivedProject::new(bundle).unwrap();
        let child_names: Vec<_> = project
            .children(Path::new(""))
            .unwrap()
            .into_iter()
            .map(|entry| (entry.name.into_string().unwrap(), entry.is_dir))
            .collect();
        assert_eq!(
            child_names,
            [
                ("filelists".to_owned(), true),
                ("project.q3a".to_owned(), false),
                ("rtl.sv".to_owned(), false),
                ("rtl".to_owned(), true),
            ]
        );
        let source = Path::new("rtl/子/top.sv");
        assert!(project.contains_file(source));
        assert_eq!(
            project.preview(source).unwrap().text,
            "module top; endmodule\n"
        );
        assert!(project.children(source).is_err());
        assert!(project.children(Path::new("rtl/absent")).is_err());
        assert!(
            project
                .preview(Path::new("../properties/p/trace.json"))
                .is_err()
        );
        assert!(
            project
                .preview(Path::new("properties/p/trace.json"))
                .is_err()
        );
        let empty = Scratch::new();
        assert!(ArchivedProject::new(empty.bundle(&[("summary.json", b"{}")])).is_none());
    }

    #[test]
    fn caps_preview_and_detects_changes_beyond_the_preview() {
        let scratch = Scratch::new();
        let mut large = vec![b'a'; PREVIEW_BYTES - 1];
        large.extend_from_slice("é".as_bytes());
        let bundle = scratch.bundle(&[
            ("source-snapshot/rtl/large.sv", &large),
            ("source-snapshot/rtl/binary", &[0, 0xff]),
        ]);
        let project = ArchivedProject::new(bundle).unwrap();
        let relative = Path::new("rtl/large.sv");
        let preview = project.preview(relative).unwrap();
        assert_eq!(preview.text.len(), PREVIEW_BYTES - 1);
        assert!(preview.text.bytes().all(|byte| byte == b'a'));
        let binary = project.preview(Path::new("rtl/binary")).unwrap();
        assert!(binary.text.contains("00 ff"));
        *large.last_mut().unwrap() = 0xa8;
        fs::write(scratch.0.join("source-snapshot").join(relative), large).unwrap();
        assert!(
            project
                .preview(relative)
                .unwrap_err()
                .contains("changed after integrity verification")
        );
    }
}
