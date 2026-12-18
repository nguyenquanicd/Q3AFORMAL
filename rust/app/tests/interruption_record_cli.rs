use std::ffi::OsStr;
use std::fs;
use std::process::Command;

#[test]
fn interruption_records_render_native_metadata_and_delegate_invalid_data() {
    let scratch = tempfile::tempdir().unwrap();
    let record = scratch.path().join("record.json");
    let journal = scratch.path().join("fallback.log");
    let native = OsStr::new(env!("CARGO_BIN_EXE_q3aformal-sourcecheck"));
    let reference = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY");
    let run = |tool: &OsStr| {
        let mut command = Command::new(tool);
        command
            .arg("--verify-bundle")
            .arg(&record)
            .env_remove("RUST_ANYTHING_MODE")
            .env("RUST_ANYTHING_FALLBACK_LOG", &journal);
        if let Some(reference) = &reference {
            command.env("Q3AFORMAL_REFERENCE_BINARY", reference);
        }
        command.output().unwrap()
    };
    let hash = "a".repeat(64);
    let timeout = format!(
        r#"{{"schema_version":1,"exit_code":1,"status":"TIMEOUT","elapsed_ms":20,"timeout_ms":20,"timeout_stage":"source_loading","build_id":"{hash}","completed_work":[],"properties":[]}}"#
    );
    let cancelled = format!(
        r#"{{"schema_version":1,"exit_code":1,"status":"CANCELLED","elapsed_ms":2,"cancellation_cause":"sigint","cancellation_stage":"pdr_certificate","engine":"pdr","build_id":"{hash}","source_set_sha256":"{hash}","completed_work":["project_loaded","model_elaborated","pdr_search_resolved"],"properties":[{{"name":"top.u.p","status":"CANCELLED"}}],"resolved_configuration":{{"project_manifest_sha256":"{hash}","configuration_sha256":"{hash}","manifest_version":2,"goal":"safety","search_private_limit_bytes":123,"search_physical_reserve_bytes":4,"maximum_depth":128,"maximum_search_queries":1,"minimum_feasibility_bound":0}}}}"#
    );
    for valid in [&timeout, &cancelled] {
        fs::write(&record, valid).unwrap();
        fs::write(&journal, "").unwrap();
        let actual = run(native);
        assert!(actual.status.success(), "{:?}", actual.stderr);
        assert!(actual.stderr.is_empty());
        assert!(
            String::from_utf8_lossy(&actual.stdout)
                .contains("Q3A_RUN_EVIDENCE INTERRUPTION_METADATA_ONLY")
        );
        assert!(fs::read(&journal).unwrap().is_empty());
        if let Some(reference) = &reference {
            let expected = run(reference);
            assert_eq!(actual.status, expected.status);
            assert_eq!(actual.stdout, expected.stdout);
            assert_eq!(actual.stderr, expected.stderr);
        }
    }
    if let Some(reference) = &reference {
        for invalid in [
            timeout.replace("elapsed_ms\":20", "elapsed_ms\":19"),
            cancelled.replace("maximum_depth\":128", "maximum_depth\":129"),
            cancelled.replace("\"pdr_search_resolved\"", "\"bounded_query_decided\""),
        ] {
            fs::write(&record, invalid).unwrap();
            fs::write(&journal, "").unwrap();
            let actual = run(native);
            assert!(!actual.status.success());
            assert!(!fs::read(&journal).unwrap().is_empty());
            let expected = run(reference);
            assert_eq!(actual.status, expected.status);
            assert_eq!(actual.stdout, expected.stdout);
            assert_eq!(actual.stderr, expected.stderr);
        }
    }
}
