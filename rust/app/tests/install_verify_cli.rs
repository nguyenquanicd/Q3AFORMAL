use q3aformal_sat::sha256_hex;
use std::fs;
use std::path::PathBuf;
use std::process::{Command, Output};

struct Scratch(PathBuf);

impl Drop for Scratch {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

#[test]
fn requires_an_explicit_verification_or_installation_mode() {
    let output = Command::new(env!("CARGO_BIN_EXE_q3aformal-install"))
        .output()
        .unwrap();
    assert_eq!(output.status.code(), Some(2));
    assert!(String::from_utf8_lossy(&output.stderr).contains("--verify-only"));
    assert!(String::from_utf8_lossy(&output.stderr).contains("--prefix"));
}

#[cfg(windows)]
#[test]
fn installs_only_verified_regular_files_and_publishes_once() {
    use async_zip::{Compression, ZipEntryBuilder, base::write::ZipFileWriter};
    use futures_lite::{future, io::Cursor};

    let scratch = tempfile::tempdir().unwrap();
    let assets = scratch.path();
    let dest = assets.join("Cài đặt mẫu");
    let filename = "q3aformal-windows-x64.zip";
    let tool = env!("CARGO_BIN_EXE_q3aformal-install");
    let install = || {
        Command::new(tool)
            .args(["--assets-dir"])
            .arg(assets)
            .args(["--prefix"])
            .arg(&dest)
            .output()
            .unwrap()
    };
    let sourcecheck = "prototype/bin/q3aformal-sourcecheck.exe";
    let proofcheck = "prototype/bin/q3aformal-proofcheck.exe";
    let executable = b"fixture executable";
    let package = |extras: &[(&str, u32)]| {
        future::block_on(async {
            let mut writer = ZipFileWriter::new(Cursor::new(Vec::new()));
            for (name, mode) in [(sourcecheck, 0), (proofcheck, 0)]
                .into_iter()
                .chain(extras.iter().copied())
            {
                let entry = ZipEntryBuilder::new(name.into(), Compression::Deflate)
                    .external_file_attribute(mode << 16);
                writer.write_entry_whole(entry, executable).await.unwrap();
            }
            writer.close().await.unwrap().into_inner()
        })
    };
    let set_archive = |bytes: &[u8]| {
        fs::write(assets.join(filename), bytes).unwrap();
        let digest = sha256_hex(bytes).unwrap();
        fs::write(
            assets.join("INSTALL_SHA256SUMS"),
            format!("{digest}  {filename}\n"),
        )
        .unwrap();
    };

    for (name, mode, expected) in [
        ("../outside.txt", 0, "Unsafe archive member"),
        ("trailing./unsafe", 0, "Unsafe archive member"),
        ("log/CON.txt", 0, "Unsafe archive member"),
        (
            "Prototype/bin/q3aformal-sourcecheck.exe",
            0,
            "Duplicate archive path",
        ),
        ("log/linked", 0o120_000, "Unsupported archive member type"),
    ] {
        set_archive(&package(&[(name, mode)]));
        let result = install();
        assert_eq!(result.status.code(), Some(1));
        let error = String::from_utf8_lossy(&result.stderr);
        assert!(error.contains(expected), "{error}");
        assert!(!dest.exists());
        assert_eq!(fs::read_dir(assets).unwrap().count(), 2);
    }
    let mut broken = package(&[]);
    let central = broken
        .windows(4)
        .position(|bytes| bytes == b"PK\x01\x02")
        .unwrap();
    broken[central + 16] ^= 1;
    set_archive(&broken);
    let result = install();
    assert_eq!(result.status.code(), Some(1));
    assert!(String::from_utf8_lossy(&result.stderr).contains("CRC mismatch"));
    assert!(!dest.exists());
    assert_eq!(fs::read_dir(assets).unwrap().count(), 2);

    set_archive(&package(&[]));
    let result = install();
    assert!(
        result.status.success(),
        "{}",
        String::from_utf8_lossy(&result.stderr)
    );
    assert_eq!(fs::read(dest.join(sourcecheck)).unwrap(), executable);
    assert_eq!(fs::read(dest.join(proofcheck)).unwrap(), executable);
    let second = install();
    assert_eq!(second.status.code(), Some(1));
    assert_eq!(fs::read(dest.join(sourcecheck)).unwrap(), executable);
    assert_eq!(fs::read_dir(assets).unwrap().count(), 3);
}

#[test]
fn verifies_host_archive_and_rejects_drift_without_writing() {
    let filename = match (std::env::consts::OS, std::env::consts::ARCH) {
        ("windows", "x86_64") => "q3aformal-windows-x64.zip",
        ("linux", "x86_64") => "q3aformal-linux-x64.tar.gz",
        ("macos", "x86_64") => "q3aformal-macos-x64.tar.gz",
        ("macos", "aarch64") => "q3aformal-macos-arm64.tar.gz",
        _ => return,
    };
    let nonce = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_nanos();
    let scratch =
        Scratch(std::env::temp_dir().join(format!("q3a-installer-{}-{nonce}", std::process::id())));
    fs::create_dir(&scratch.0).unwrap();
    let checksum_path = scratch.0.join("INSTALL_SHA256SUMS");
    let archive_path = scratch.0.join(filename);
    let run = || {
        Command::new(env!("CARGO_BIN_EXE_q3aformal-install"))
            .args(["--verify-only", "--assets-dir"])
            .arg(&scratch.0)
            .output()
            .unwrap()
    };
    let verify_error = |output: Output, expected: &str| {
        assert_eq!(output.status.code(), Some(1));
        assert!(output.stdout.is_empty());
        let stderr = String::from_utf8_lossy(&output.stderr);
        assert!(stderr.contains(expected), "{stderr}");
    };

    let bytes = vec![42; 1024 * 1024 + 17];
    let fingerprint = sha256_hex(&bytes).unwrap();
    fs::write(&archive_path, bytes).unwrap();
    fs::write(&checksum_path, format!("{fingerprint}  unrelated.zip\n")).unwrap();
    verify_error(run(), "Missing checksum");

    let record = format!("{}  {filename}\r\n", fingerprint.to_ascii_uppercase());
    fs::write(&checksum_path, record.repeat(2)).unwrap();
    verify_error(run(), "Invalid or duplicate checksum entry");

    fs::write(&checksum_path, &record).unwrap();
    let verified = run();
    assert!(
        verified.status.success(),
        "{}",
        String::from_utf8_lossy(&verified.stderr)
    );
    assert_eq!(
        String::from_utf8_lossy(&verified.stdout).trim(),
        format!("Verified {filename}")
    );
    assert_eq!(fs::read_dir(&scratch.0).unwrap().count(), 2);

    fs::write(&archive_path, b"altered package").unwrap();
    verify_error(run(), "Checksum mismatch");
    assert_eq!(fs::read_dir(&scratch.0).unwrap().count(), 2);

    // Windows compatibility names are accepted when the current package is
    // absent, but a mismatched current package must still fail.
    #[cfg(windows)]
    {
        let legacy = "q3aformal-windows-x64-development-preview-r16.zip";
        let payload = b"previous archived release";
        fs::write(scratch.0.join(legacy), payload).unwrap();
        let legacy_hash = sha256_hex(payload).unwrap();
        fs::write(&checksum_path, format!("{record}{legacy_hash}  {legacy}\n")).unwrap();
        verify_error(run(), "Checksum mismatch");
        fs::remove_file(&archive_path).unwrap();
        let verified = run();
        assert!(verified.status.success());
        assert_eq!(
            String::from_utf8_lossy(&verified.stdout).trim(),
            format!("Verified {legacy}")
        );
    }
}
