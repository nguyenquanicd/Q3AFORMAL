use std::env;
use std::fs;
use std::path::PathBuf;
use std::process::Command;

fn main() {
    println!("cargo:rerun-if-env-changed=Q3AFORMAL_BUILD_REFERENCE_BINARY");
    write_native_build_information();
    let output_directory = PathBuf::from(env::var_os("OUT_DIR").expect("Cargo output directory"));
    let version = if let Some(reference) = env::var_os("Q3AFORMAL_BUILD_REFERENCE_BINARY") {
        let reference = PathBuf::from(reference);
        assert!(
            reference.is_absolute(),
            "build reference path must be absolute"
        );
        println!("cargo:rerun-if-changed={}", reference.display());
        let output = Command::new(&reference)
            .arg("--version")
            .output()
            .expect("read the paired Q3AFORMAL reference version");
        assert!(
            output.status.success() && output.stderr.is_empty(),
            "cannot read paired Q3AFORMAL reference version: {}",
            String::from_utf8_lossy(&output.stderr)
        );
        let version = std::str::from_utf8(&output.stdout).expect("reference version is UTF-8");
        let record = q3aformal_json::parse(version.trim()).expect("reference version is JSON");
        assert_eq!(
            record.at("tool").and_then(|value| value.string()).ok(),
            Some("q3aformal-sourcecheck"),
            "unexpected paired reference tool"
        );
        assert_eq!(
            record
                .at("schema_version")
                .and_then(|value| value.number())
                .ok(),
            Some(1),
            "unsupported paired reference version schema"
        );
        assert!(
            version.lines().count() == 1 && version.ends_with('\n'),
            "expected one complete Q3AFORMAL version line"
        );
        output.stdout
    } else {
        Vec::new()
    };
    fs::write(output_directory.join("product-version.json"), version)
        .expect("write embedded product version");
}

fn write_native_build_information() {
    fn line(program: &mut Command) -> Option<String> {
        let output = program.output().ok()?;
        if !output.status.success() {
            return None;
        }
        let text = String::from_utf8(output.stdout).ok()?;
        let text = text.trim();
        (!text.is_empty() && text.lines().count() == 1).then(|| text.to_owned())
    }

    let rustc = env::var_os("RUSTC").unwrap_or_else(|| "rustc".into());
    let compiler = line(Command::new(rustc).arg("--version"))
        .unwrap_or_else(|| "rustc (version unavailable)".to_owned());
    let profile = env::var("PROFILE").expect("Cargo profile");
    let target = env::var("TARGET").expect("Cargo target");
    let commit = line(Command::new("git").args(["rev-parse", "HEAD"]));
    if commit.is_some() {
        let head_ref = line(Command::new("git").args(["symbolic-ref", "-q", "HEAD"]));
        for name in ["HEAD", "index"].into_iter().chain(head_ref.as_deref()) {
            if let Some(path) = line(Command::new("git").args([
                "rev-parse",
                "--path-format=absolute",
                "--git-path",
                name,
            ])) {
                println!("cargo:rerun-if-changed={path}");
            }
        }
    }
    let dirty = Command::new("git")
        .args(["status", "--porcelain", "--untracked-files=no", "--", ".."])
        .output()
        .is_ok_and(|output| output.status.success() && !output.stdout.is_empty());
    println!("cargo:rustc-env=Q3A_RUST_COMPILER={compiler}");
    println!("cargo:rustc-env=Q3A_RUST_CONFIGURATION=cargo {profile} {target}");
    println!(
        "cargo:rustc-env=Q3A_RUST_SOURCE_COMMIT={}",
        commit.as_deref().unwrap_or("unavailable")
    );
    println!("cargo:rustc-env=Q3A_RUST_SOURCE_DIRTY={dirty}");
}
