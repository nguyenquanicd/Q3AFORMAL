use clap::{Arg, ArgAction, ArgGroup, Command, value_parser};
use q3aformal_sat::sha256_reader;
use std::collections::BTreeMap;
use std::fs::{self, File};
use std::path::{Path, PathBuf};
use std::process::ExitCode;

#[cfg(any(windows, target_os = "linux", target_os = "macos"))]
mod install_stage;
#[cfg(any(target_os = "linux", target_os = "macos", test))]
mod install_tar;
#[cfg(windows)]
mod install_windows;

const CHECKSUMS: &str = "INSTALL_SHA256SUMS";
const WINDOWS_CURRENT: &str = "q3aformal-windows-x64.zip";
const WINDOWS_COMPATIBLE: &str = "q3aformal-windows-x64-development-preview-r16.zip";
const MAX_MANIFEST_BYTES: u64 = 1024 * 1024;
const MAX_ARCHIVE_BYTES: u64 = 128 * 1024 * 1024;

fn main() -> ExitCode {
    let matches = Command::new("q3aformal-install")
        .about("Verify or install the Q3AFORMAL release archive for this host")
        .arg(
            Arg::new("verify-only")
                .long("verify-only")
                .action(ArgAction::SetTrue)
                .help("Check the selected archive against INSTALL_SHA256SUMS"),
        )
        .arg(
            Arg::new("assets-dir")
                .long("assets-dir")
                .value_name("DIR")
                .value_parser(value_parser!(PathBuf))
                .help("Directory containing the archive and INSTALL_SHA256SUMS"),
        )
        .arg(
            Arg::new("prefix")
                .long("prefix")
                .value_name("NEW_DIR")
                .value_parser(value_parser!(PathBuf))
                .help("Install the verified package into a new directory"),
        )
        .group(
            ArgGroup::new("mode")
                .required(true)
                .args(["verify-only", "prefix"]),
        )
        .get_matches();

    let result: Result<String, String> = (|| {
        let assets = match matches.get_one::<PathBuf>("assets-dir") {
            Some(path) => path.clone(),
            None => default_assets(&std::env::current_exe().map_err(|error| error.to_string())?)?,
        };
        match matches.get_one::<PathBuf>("prefix") {
            None => {
                let filename =
                    verify_assets(&assets, std::env::consts::OS, std::env::consts::ARCH)?;
                Ok(format!("Verified {filename}"))
            }
            #[cfg(any(windows, target_os = "linux", target_os = "macos"))]
            Some(prefix) => {
                let (filename, archive) =
                    checked_archive(&assets, std::env::consts::OS, std::env::consts::ARCH, true)?;
                #[cfg(windows)]
                let executable = install_stage::install(archive, prefix, install_windows::extract)?;
                #[cfg(any(target_os = "linux", target_os = "macos"))]
                let executable = install_stage::install(archive, prefix, |file, destination| {
                    install_tar::extract(file, destination, cfg!(target_os = "macos"))
                })?;
                Ok(format!(
                    "Installed {filename}\nRun {} --version",
                    executable.display()
                ))
            }
            #[cfg(not(any(windows, target_os = "linux", target_os = "macos")))]
            Some(_) => Err("Native installation is unavailable on this platform".into()),
        }
    })();
    match result {
        Ok(message) => {
            println!("{message}");
            ExitCode::SUCCESS
        }
        Err(error) => {
            let operation = if matches.get_flag("verify-only") {
                "verification"
            } else {
                "installation"
            };
            eprintln!("Q3AFORMAL {operation} failed: {error}");
            ExitCode::FAILURE
        }
    }
}

fn default_assets(executable: &Path) -> Result<PathBuf, String> {
    let directory = executable
        .parent()
        .ok_or_else(|| "Cannot find the installer directory".to_owned())?;
    Ok(if directory.join(CHECKSUMS).is_file() {
        directory.to_path_buf()
    } else {
        directory.join("q3aformal").join("dist")
    })
}

fn select_archive(os: &str, machine: &str, assets: &Path) -> Result<&'static str, String> {
    let machine = machine.to_ascii_lowercase();
    let x64 = matches!(machine.as_str(), "amd64" | "x86_64");
    let arm64 = matches!(machine.as_str(), "aarch64" | "arm64");
    match os {
        "windows" if x64 => {
            if assets.join(WINDOWS_CURRENT).exists() {
                Ok(WINDOWS_CURRENT)
            } else {
                Ok(WINDOWS_COMPATIBLE)
            }
        }
        "linux" if x64 => Ok("q3aformal-linux-x64.tar.gz"),
        "macos" if x64 => Ok("q3aformal-macos-x64.tar.gz"),
        "macos" if arm64 => Ok("q3aformal-macos-arm64.tar.gz"),
        _ => {
            let system = match os {
                "windows" => "Windows",
                "linux" => "Linux",
                "macos" => "Darwin",
                other => other,
            };
            Err(format!(
                "No qualified package is available for {system} {machine}"
            ))
        }
    }
}

fn verify_assets(assets: &Path, os: &str, machine: &str) -> Result<&'static str, String> {
    checked_archive(assets, os, machine, false).map(|(filename, _)| filename)
}

fn checked_archive(
    assets: &Path,
    os: &str,
    machine: &str,
    installing: bool,
) -> Result<(&'static str, File), String> {
    use std::io::{Read, Seek};

    let filename = select_archive(os, machine, assets)?;
    let mut manifest = Vec::new();
    open_file(&assets.join(CHECKSUMS))?
        .take(MAX_MANIFEST_BYTES + 1)
        .read_to_end(&mut manifest)
        .map_err(|error| format!("Cannot read {CHECKSUMS}: {error}"))?;
    if manifest.len() as u64 > MAX_MANIFEST_BYTES {
        return Err(format!("{CHECKSUMS} exceeds the verification limit"));
    }
    let checksums = parse_checksums(&manifest)?;
    let expected = checksums
        .get(filename)
        .ok_or_else(|| format!("Missing checksum for {filename}"))?;
    let original = open_file(&assets.join(filename))?;
    if installing
        && original
            .metadata()
            .map_err(|error| error.to_string())?
            .len()
            > MAX_ARCHIVE_BYTES
    {
        return Err("Archive exceeds the installation limit".into());
    }
    let archive = if installing && !cfg!(windows) {
        // Snapshot the exact bytes to an anonymous file before authenticating
        // them. The source path may be concurrently writable on Unix.
        let mut copy = tempfile::tempfile().map_err(|error| error.to_string())?;
        let length = std::io::copy(&mut original.take(MAX_ARCHIVE_BYTES + 1), &mut copy)
            .map_err(|error| error.to_string())?;
        if length > MAX_ARCHIVE_BYTES {
            return Err("Archive exceeds the installation limit".into());
        }
        copy.rewind().map_err(|error| error.to_string())?;
        copy
    } else {
        original
    };
    let actual = sha256_reader(&archive).map_err(|error| error.to_string())?;
    if !actual.eq_ignore_ascii_case(expected) {
        return Err(format!("Checksum mismatch for {filename}"));
    }
    Ok((filename, archive))
}

fn open_file(path: &Path) -> Result<File, String> {
    let diagnostic = |error: std::io::Error| format!("Cannot read {}: {error}", path.display());
    if !fs::metadata(path).map_err(diagnostic)?.is_file() {
        return Err(format!("Not a regular file: {}", path.display()));
    }
    let mut options = fs::OpenOptions::new();
    options.read(true);
    #[cfg(windows)]
    {
        use std::os::windows::fs::OpenOptionsExt;
        // Keep the checked file protected against writes and replacement until
        // extraction completes.
        options.share_mode(1);
    }
    let file = options.open(path).map_err(diagnostic)?;
    if !file.metadata().map_err(diagnostic)?.is_file() {
        return Err(format!("Not a regular file: {}", path.display()));
    }
    Ok(file)
}

fn parse_checksums(bytes: &[u8]) -> Result<BTreeMap<String, String>, String> {
    let invalid = || "Invalid or duplicate checksum entry".to_owned();
    if !bytes.is_ascii() {
        return Err(invalid());
    }
    let text = std::str::from_utf8(bytes).map_err(|_| invalid())?;
    let text = text.replace("\r\n", "\n");
    let mut entries = BTreeMap::new();
    // These are the ASCII separators recognized by Python's splitlines().
    for line in text.split_terminator(['\n', '\r', '\u{b}', '\u{c}', '\u{1c}', '\u{1d}', '\u{1e}'])
    {
        let (hash, filename) = line.split_once("  ").ok_or_else(invalid)?;
        if hash.len() != 64
            || !hash.bytes().all(|byte| byte.is_ascii_hexdigit())
            || filename.is_empty()
            || !filename
                .bytes()
                .all(|byte| byte.is_ascii_alphanumeric() || matches!(byte, b'_' | b'.' | b'-'))
        {
            return Err(invalid());
        }
        if entries
            .insert(filename.to_owned(), hash.to_owned())
            .is_some()
        {
            return Err(invalid());
        }
    }
    Ok(entries)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[cfg(windows)]
    #[test]
    fn unix_release_archives_match_the_python_payload_inventory() {
        let (Some(assets), Some(oracle)) = (
            std::env::var_os("Q3AFORMAL_UNIX_ARCHIVE_ASSETS"),
            std::env::var_os("Q3AFORMAL_UNIX_ARCHIVE_ORACLE"),
        ) else {
            return;
        };
        let assets = PathBuf::from(assets);
        let oracle = PathBuf::from(oracle);
        fn inventory(root: &Path, relative: &Path, result: &mut BTreeMap<PathBuf, String>) {
            for entry in fs::read_dir(root.join(relative)).unwrap() {
                let entry = entry.unwrap();
                let name = relative.join(entry.file_name());
                if entry.file_type().unwrap().is_dir() {
                    inventory(root, &name, result);
                } else {
                    result.insert(
                        name,
                        sha256_reader(File::open(entry.path()).unwrap()).unwrap(),
                    );
                }
            }
        }
        for (os, arch, subdirectory) in [
            ("linux", "x86_64", ""),
            ("macos", "x86_64", "macos"),
            ("macos", "aarch64", "macos"),
        ] {
            let (filename, archive) =
                checked_archive(&assets.join(subdirectory), os, arch, true).unwrap();
            let output = tempfile::tempdir().unwrap();
            install_tar::extract(archive, output.path(), os == "macos").unwrap();
            let mut found = BTreeMap::new();
            inventory(output.path(), Path::new(""), &mut found);
            let mut expected = BTreeMap::new();
            inventory(&oracle.join(filename), Path::new(""), &mut expected);
            assert!(!expected.is_empty());
            assert_eq!(found, expected, "{filename}");
        }
    }

    #[test]
    fn selects_qualified_platforms() {
        let missing = Path::new("nonexistent-test-assets");
        for (os, machine, filename) in [
            ("windows", "AMD64", WINDOWS_COMPATIBLE),
            ("linux", "x86_64", "q3aformal-linux-x64.tar.gz"),
            ("macos", "x86_64", "q3aformal-macos-x64.tar.gz"),
            ("macos", "arm64", "q3aformal-macos-arm64.tar.gz"),
            ("macos", "aarch64", "q3aformal-macos-arm64.tar.gz"),
        ] {
            assert_eq!(select_archive(os, machine, missing).unwrap(), filename);
        }
        assert!(select_archive("linux", "aarch64", missing).is_err());
        assert!(select_archive("freebsd", "amd64", missing).is_err());
    }

    #[test]
    fn checksum_manifest_requires_safe_names_and_unique_exact_records() {
        let fingerprint = "A".repeat(64);
        let valid = format!("{fingerprint}  package.zip\r\n{fingerprint}  package.tar.gz\n");
        assert_eq!(parse_checksums(valid.as_bytes()).unwrap().len(), 2);
        for invalid in [
            format!("{fingerprint} package.zip"),
            format!("{fingerprint}  ../package.zip"),
            format!("{fingerprint}  package.zip\n{fingerprint}  package.zip\n"),
            format!("{fingerprint}  package.zip\n\n"),
            format!("{fingerprint}  packagé.zip"),
        ] {
            assert!(parse_checksums(invalid.as_bytes()).is_err(), "{invalid}");
        }
    }
}
