use std::env;
use std::fs;
use std::path::PathBuf;
use std::process::Command;

fn main() {
    println!("cargo:rerun-if-env-changed=Q3AFORMAL_BUILD_REFERENCE_BINARY");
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
