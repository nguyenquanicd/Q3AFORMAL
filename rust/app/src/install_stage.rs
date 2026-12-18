//! Shared staging and atomic publication of verified release payloads.

use std::fs::{self, File};
use std::io;
use std::path::{Path, PathBuf};

pub(super) const MAX_PAYLOAD_BYTES: u64 = 512 * 1024 * 1024;
pub(super) const MAX_FILES: usize = 4_096;
const SOURCECHECK: &str = "q3aformal-sourcecheck";
const PROOFCHECK: &str = "q3aformal-proofcheck";

pub(super) fn install(
    archive: File,
    prefix: &Path,
    extract: impl FnOnce(File, &Path) -> Result<(), String>,
) -> Result<PathBuf, String> {
    let destination = std::path::absolute(prefix).map_err(|error| error.to_string())?;
    let parent = destination
        .parent()
        .filter(|_| destination.file_name().is_some())
        .ok_or("Install destination must name a new directory")?;
    match destination.symlink_metadata() {
        Err(error) if error.kind() == io::ErrorKind::NotFound => {}
        Err(error) => return Err(error.to_string()),
        Ok(_) => {
            return Err(format!(
                "Install destination already exists: {}",
                destination.display()
            ));
        }
    }
    fs::create_dir_all(parent).map_err(|error| error.to_string())?;
    let mut builder = tempfile::Builder::new();
    builder.prefix(".q3a-install-");
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        builder.permissions(fs::Permissions::from_mode(0o700));
    }
    let stage = builder
        .tempdir_in(parent)
        .map_err(|error| error.to_string())?;
    let payload = stage.path().join("payload");
    fs::create_dir(&payload).map_err(|error| error.to_string())?;
    extract(archive, &payload)?;
    let executable = validate_programs(&payload)?;
    publish(&payload, &destination)
        .map_err(|error| format!("Cannot publish {}: {error}", destination.display()))?;
    Ok(destination.join(executable))
}

fn validate_programs(payload: &Path) -> Result<PathBuf, String> {
    let suffix = std::env::consts::EXE_SUFFIX;
    let directory = Path::new("prototype/bin");
    for name in [SOURCECHECK, PROOFCHECK] {
        let file = payload.join(directory).join(format!("{name}{suffix}"));
        if !file.is_file() {
            return Err(format!("Missing executable {name}{suffix}"));
        }
        #[cfg(unix)]
        set_executable(&file)?;
    }
    #[cfg(unix)]
    for name in ["q3aformal-sourcecheck-reference", "q3aformal-install"] {
        let file = payload.join(directory).join(name);
        if file.is_file() {
            set_executable(&file)?;
        }
    }
    Ok(directory.join(format!("{SOURCECHECK}{suffix}")))
}

#[cfg(unix)]
fn set_executable(file: &Path) -> Result<(), String> {
    use std::os::unix::fs::PermissionsExt;
    fs::set_permissions(file, fs::Permissions::from_mode(0o755)).map_err(|error| {
        format!(
            "Cannot set execute permission for {}: {error}",
            file.display()
        )
    })
}

pub(super) fn safe_member(name: &str) -> bool {
    name.len() <= 4096
        && name.split('/').all(|part| {
            let stem = part
                .split('.')
                .next()
                .unwrap_or_default()
                .trim_end_matches(' ')
                .to_ascii_uppercase();
            let device = matches!(stem.as_str(), "CON" | "PRN" | "AUX" | "NUL")
                || (stem.len() == 4
                    && (stem.starts_with("COM") || stem.starts_with("LPT"))
                    && stem.as_bytes()[3].is_ascii_digit());
            !part.is_empty()
                && part.len() <= 255
                && !part.ends_with(['.', ' '])
                && !device
                && part
                    .bytes()
                    .all(|byte| byte.is_ascii_alphanumeric() || b"_.+ -".contains(&byte))
        })
}

#[cfg(windows)]
fn publish(stage: &Path, destination: &Path) -> io::Result<()> {
    use std::os::windows::ffi::OsStrExt;
    use windows_sys::Win32::Storage::FileSystem::{MOVEFILE_WRITE_THROUGH, MoveFileExW};

    let wide = |path: &Path| {
        path.as_os_str()
            .encode_wide()
            .chain([0])
            .collect::<Vec<_>>()
    };
    let stage = wide(stage);
    let destination = wide(destination);
    // SAFETY: Each path is NUL-terminated and lives through this call.
    let result =
        unsafe { MoveFileExW(stage.as_ptr(), destination.as_ptr(), MOVEFILE_WRITE_THROUGH) };
    if result == 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(())
}

#[cfg(any(target_os = "linux", target_os = "macos"))]
fn publish(stage: &Path, destination: &Path) -> io::Result<()> {
    use std::ffi::CString;
    use std::os::unix::ffi::OsStrExt;

    let stage = CString::new(stage.as_os_str().as_bytes())?;
    let destination = CString::new(destination.as_os_str().as_bytes())?;
    // SAFETY: The CString paths remain owned and NUL-terminated through the rename.
    // Each primitive publishes atomically and refuses to replace an existing target.
    #[cfg(target_os = "linux")]
    let result = unsafe {
        libc::renameat2(
            libc::AT_FDCWD,
            stage.as_ptr(),
            libc::AT_FDCWD,
            destination.as_ptr(),
            libc::RENAME_NOREPLACE as u32,
        )
    };
    #[cfg(target_os = "macos")]
    let result =
        unsafe { libc::renamex_np(stage.as_ptr(), destination.as_ptr(), libc::RENAME_EXCL) };
    if result != 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(())
}
