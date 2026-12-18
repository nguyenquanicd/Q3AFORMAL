//! Read-only browsing for a selected local RTL project.

use crate::preview::{Preview, open_regular_file};
use std::cmp::Ordering;
use std::ffi::{OsStr, OsString};
use std::fmt::Write as _;
use std::fs::{self, Metadata};
use std::io::{self, Read};
use std::path::{Component, Path, PathBuf};

const PROJECT_PREVIEW_BYTES: usize = 2 * 1024 * 1024;
const HEX_PREVIEW_BYTES: usize = 4096;

#[derive(Debug, PartialEq, Eq)]
pub struct ProjectEntry {
    pub name: OsString,
    pub relative_path: PathBuf,
    pub is_dir: bool,
}

pub struct LocalProject {
    root: PathBuf,
}

impl LocalProject {
    pub fn open(path: &Path) -> Result<Self, String> {
        let absolute = std::path::absolute(path).map_err(|error| describe(path, error))?;
        check_directory(&absolute)?;
        let root = fs::canonicalize(&absolute).map_err(|error| describe(path, error))?;
        check_directory(&root)?;
        Ok(Self { root })
    }

    pub fn root(&self) -> &Path {
        &self.root
    }

    /// Read just the requested directory. An empty relative path selects the root.
    pub fn children(&self, relative: &Path) -> Result<Vec<ProjectEntry>, String> {
        let path = self.resolve(relative)?;
        check_directory(&path)?;
        let entries = fs::read_dir(&path).map_err(|error| describe(&path, error))?;
        let mut children = Vec::new();
        for entry in entries {
            let entry = entry.map_err(|error| describe(&path, error))?;
            let Ok(metadata) = fs::symlink_metadata(entry.path()) else {
                continue;
            };
            if is_link(&metadata) || !(metadata.is_dir() || metadata.is_file()) {
                continue;
            }
            let name = entry.file_name();
            children.push(ProjectEntry {
                relative_path: relative.join(&name),
                is_dir: metadata.is_dir(),
                name,
            });
        }
        children.sort_unstable_by(|left, right| {
            right
                .is_dir
                .cmp(&left.is_dir)
                .then_with(|| compare_names(&left.name, &right.name))
        });
        Ok(children)
    }

    /// Read a bounded prefix as text or hex, without interpreting file extensions.
    pub fn preview(&self, relative: &Path) -> Result<Preview, String> {
        let path = self.resolve(relative)?;
        let file = open_regular_file(&path).map_err(|error| describe(&path, error))?;
        // Recheck the directory chain before reading from the opened handle.
        self.resolve(relative)?;
        let mut bytes = Vec::new();
        file.take((PROJECT_PREVIEW_BYTES + 1) as u64)
            .read_to_end(&mut bytes)
            .map_err(|error| describe(&path, error))?;
        let truncated = bytes.len() > PROJECT_PREVIEW_BYTES;
        bytes.truncate(PROJECT_PREVIEW_BYTES);
        let shown = bytes.strip_prefix(b"\xef\xbb\xbf").unwrap_or(&bytes);
        let decoded = if shown.contains(&0) {
            None
        } else {
            match std::str::from_utf8(shown) {
                Ok(text) => Some(text),
                Err(error) if truncated && error.error_len().is_none() => {
                    std::str::from_utf8(&shown[..error.valid_up_to()]).ok()
                }
                Err(_) => None,
            }
        };
        let mut text = decoded.map_or_else(|| hexadecimal_preview(shown), str::to_owned);
        if truncated {
            text.push_str("\n\n[Preview limited to the first 2 MiB.]");
        }
        Ok(Preview {
            label: path.display().to_string(),
            text,
        })
    }

    fn resolve(&self, relative: &Path) -> Result<PathBuf, String> {
        for ancestor in self.root.ancestors().filter(|path| path.has_root()) {
            check_directory(ancestor)?;
        }
        let mut path = self.root.clone();
        let mut components = relative.components().peekable();
        while let Some(component) = components.next() {
            let Component::Normal(name) = component else {
                return Err(format!("Invalid project path: {}", relative.display()));
            };
            path.push(name);
            if components.peek().is_some() {
                check_directory(&path)?;
            }
        }
        Ok(path)
    }
}

fn describe(path: &Path, error: io::Error) -> String {
    format!("Could not open project path {}: {error}", path.display())
}

fn check_directory(path: &Path) -> Result<(), String> {
    let metadata = fs::symlink_metadata(path).map_err(|error| describe(path, error))?;
    if !metadata.is_dir() || is_link(&metadata) {
        return Err(format!(
            "Expected a regular project directory: {}",
            path.display()
        ));
    }
    Ok(())
}

fn is_link(metadata: &Metadata) -> bool {
    #[cfg(windows)]
    {
        use std::os::windows::fs::MetadataExt;
        const REPARSE_POINT: u32 = 0x0400;
        metadata.file_attributes() & REPARSE_POINT != 0
    }
    #[cfg(not(windows))]
    metadata.file_type().is_symlink()
}

fn compare_names(left: &OsStr, right: &OsStr) -> Ordering {
    #[cfg(windows)]
    {
        use std::os::windows::ffi::OsStrExt;
        let left: Vec<_> = left.encode_wide().collect();
        let right: Vec<_> = right.encode_wide().collect();
        // SAFETY: both buffers stay alive and Windows filenames fit in i32 lengths.
        let result = unsafe {
            windows_sys::Win32::Globalization::CompareStringOrdinal(
                left.as_ptr(),
                left.len() as i32,
                right.as_ptr(),
                right.len() as i32,
                1,
            )
        };
        match result {
            1 => Ordering::Less,
            3 => Ordering::Greater,
            _ => left.cmp(&right),
        }
    }
    #[cfg(not(windows))]
    left.to_string_lossy()
        .to_lowercase()
        .cmp(&right.to_string_lossy().to_lowercase())
        .then_with(|| left.cmp(right))
}

pub(crate) fn hexadecimal_preview(bytes: &[u8]) -> String {
    let mut text = String::from("Binary or non-UTF-8 file. Read-only hexadecimal preview.\n\n");
    let shown = &bytes[..bytes.len().min(HEX_PREVIEW_BYTES)];
    for (row, chunk) in shown.chunks(16).enumerate() {
        write!(text, "{:08x}  ", row * 16).unwrap();
        for byte in chunk {
            write!(text, "{byte:02x} ").unwrap();
        }
        text.push('\n');
    }
    text
}
