use q3aformal_sat::{ArtifactMetadata, CHECKER_ID, sha256_reader, write_drat_artifact};
use std::fs::{self, File};
use std::io::{BufReader, Write};
use std::path::{Path, PathBuf};
use std::process::{Command, Output};
use std::sync::atomic::{AtomicU64, Ordering};

static NEXT_TEMP: AtomicU64 = AtomicU64::new(0);
const MODEL_HASH: &str = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
const SMALL_UNSAT: &str = "p cnf 2 4\n1 2 0\n1 -2 0\n-1 2 0\n-1 -2 0\n";

struct TempDir(PathBuf);

impl TempDir {
    fn new() -> Self {
        let nonce = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap_or_default()
            .as_nanos();
        let id = NEXT_TEMP.fetch_add(1, Ordering::Relaxed);
        let path = std::env::temp_dir().join(format!(
            "q3aformal-rust-proofcheck-{}-{nonce}-{id}",
            std::process::id()
        ));
        fs::create_dir(&path).expect("create isolated proofcheck test directory");
        Self(path)
    }

    fn path(&self, name: &str) -> PathBuf {
        self.0.join(name)
    }
}

impl Drop for TempDir {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

fn binary() -> &'static str {
    env!("CARGO_BIN_EXE_q3aformal-proofcheck")
}

fn invoke(arguments: &[&Path], environment: &[(&str, &str)]) -> Output {
    let mut command = Command::new(binary());
    for argument in arguments {
        command.arg(argument);
    }
    command.args([
        "--model-sha256",
        MODEL_HASH,
        "--query-kind",
        "bounded-query",
    ]);
    for (name, value) in environment {
        command.env(name, value);
    }
    command.output().expect("run Rust proofcheck binary")
}

fn invoke_raw(arguments: &[&std::ffi::OsStr], environment: &[(&str, &str)]) -> Output {
    let mut command = Command::new(binary());
    command.args(arguments);
    for (name, value) in environment {
        command.env(name, value);
    }
    command.output().expect("run Rust proofcheck binary")
}

fn text(output: &Output) -> String {
    format!(
        "{}{}",
        String::from_utf8_lossy(&output.stdout),
        String::from_utf8_lossy(&output.stderr)
    )
}

fn write_small_unsat(path: &Path) {
    fs::write(path, SMALL_UNSAT).expect("write small unsatisfiable CNF");
}

fn write_artifact_for_query(cnf_path: &Path, artifact_path: &Path, body: &[u8]) {
    let query_hash = sha256_reader(BufReader::new(File::open(cnf_path).expect("open CNF")))
        .expect("hash exact CNF bytes");
    let metadata = ArtifactMetadata {
        query_kind: "bounded-query".to_owned(),
        checker_id: CHECKER_ID.to_owned(),
        model_sha256: MODEL_HASH.to_owned(),
        query_sha256: query_hash,
    };
    let result = write_drat_artifact(body, 1, &metadata, File::create(artifact_path).unwrap());
    assert!(result.accepted, "{}", result.message);
}

#[test]
fn version_and_create_check_round_trip_match_product_identity() {
    let version = Command::new(binary())
        .arg("--version")
        .output()
        .expect("run --version");
    assert!(version.status.success());
    assert_eq!(
        text(&version),
        "Q3A_PROOF_CHECKER_ID q3a-drat-checker-0.2\nQ3A_PROOF_ARTIFACT_SCHEMA 2\n"
    );

    let directory = TempDir::new();
    let cnf = directory.path("unsat.cnf");
    let artifact = directory.path("unsat.q3adrat");
    write_small_unsat(&cnf);
    let create = invoke(&[Path::new("--create-drat"), &cnf, &artifact], &[]);
    assert_eq!(create.status.code(), Some(0), "{}", text(&create));
    assert!(text(&create).contains("Q3A_PROOF_STATUS DRAT_WRITTEN_AND_CHECKED"));
    assert!(artifact.is_file());
    let check = invoke(&[Path::new("--check-drat"), &cnf, &artifact], &[]);
    assert_eq!(check.status.code(), Some(0), "{}", text(&check));
    assert!(text(&check).contains("Q3A_PROOF_CHECK ACCEPTED"));

    let expected = fs::read(&artifact).expect("read first published certificate");
    fs::write(&artifact, b"original artifact").expect("replace certificate with sentinel");
    let replace = invoke(&[Path::new("--create-drat"), &cnf, &artifact], &[]);
    assert_eq!(replace.status.code(), Some(0), "{}", text(&replace));
    assert_eq!(
        fs::read(&artifact).expect("read replaced certificate"),
        expected
    );
    let stage_prefix = "unsat.q3adrat.stage-";
    let leftover_stages = fs::read_dir(&directory.0)
        .expect("list proof staging parent")
        .filter_map(Result::ok)
        .filter(|entry| {
            entry
                .file_name()
                .to_string_lossy()
                .starts_with(stage_prefix)
        })
        .count();
    assert_eq!(leftover_stages, 0);
}

#[test]
fn sat_and_overwrite_input_never_publish_a_proof() {
    let directory = TempDir::new();
    let sat_cnf = directory.path("sat.cnf");
    let sat_proof = directory.path("sat.q3adrat");
    fs::write(&sat_cnf, "p cnf 1 1\n1 0\n").expect("write SAT CNF");
    let sat = invoke(&[Path::new("--create-drat"), &sat_cnf, &sat_proof], &[]);
    assert_eq!(sat.status.code(), Some(0), "{}", text(&sat));
    assert!(text(&sat).contains("Q3A_PROOF_STATUS SAT_NO_REFUTATION"));
    assert!(!sat_proof.exists());

    let same = invoke(&[Path::new("--create-drat"), &sat_cnf, &sat_cnf], &[]);
    assert_eq!(same.status.code(), Some(1));
    assert!(text(&same).contains("must not overwrite the CNF input"));
    assert!(sat_cnf.is_file());
}

#[test]
fn checker_rejects_wrong_identity_and_unknown_schema() {
    let directory = TempDir::new();
    let cnf = directory.path("unsat.cnf");
    let artifact = directory.path("unsat.q3adrat");
    write_small_unsat(&cnf);
    let create = invoke(&[Path::new("--create-drat"), &cnf, &artifact], &[]);
    assert_eq!(create.status.code(), Some(0), "{}", text(&create));

    let wrong_model = Command::new(binary())
        .args(["--check-drat"])
        .arg(&cnf)
        .arg(&artifact)
        .args([
            "--model-sha256",
            "cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc",
            "--query-kind",
            "bounded-query",
        ])
        .output()
        .expect("run model mismatch check");
    assert_eq!(wrong_model.status.code(), Some(1));
    assert!(text(&wrong_model).contains("model hash does not match"));

    let artifact_text = fs::read_to_string(&artifact).expect("read generated artifact");
    fs::write(
        &artifact,
        artifact_text.replace("Q3A_DRAT_ARTIFACT 2", "Q3A_DRAT_ARTIFACT 3"),
    )
    .expect("corrupt schema marker");
    let wrong_schema = invoke(&[Path::new("--check-drat"), &cnf, &artifact], &[]);
    assert_eq!(wrong_schema.status.code(), Some(1));
    assert!(text(&wrong_schema).contains("unsupported or missing"));
}

#[test]
fn checker_streams_comment_heavy_cnf_within_configured_working_limit() {
    let directory = TempDir::new();
    let cnf = directory.path("large-comments.cnf");
    let artifact = directory.path("large-comments.q3adrat");
    let mut file = File::create(&cnf).expect("create large comment CNF");
    let comment = format!("c {}\n", "x".repeat(1021));
    let block = comment.repeat(1024);
    for _ in 0..24 {
        file.write_all(block.as_bytes())
            .expect("write comment block");
    }
    file.write_all(SMALL_UNSAT.as_bytes())
        .expect("append valid CNF");
    drop(file);
    let created = invoke(
        &[Path::new("--create-drat"), &cnf, &artifact],
        &[("Q3A_MEMORY_LIMIT_MIB", "16")],
    );
    assert_eq!(created.status.code(), Some(0), "{}", text(&created));
    assert!(text(&created).contains("Q3A_PROOF_STATUS DRAT_WRITTEN_AND_CHECKED"));
    let checked = invoke(&[Path::new("--check-drat"), &cnf, &artifact], &[]);
    assert_eq!(checked.status.code(), Some(0), "{}", text(&checked));
    assert!(text(&checked).contains("Q3A_PROOF_CHECK ACCEPTED"));
}

#[test]
fn checker_reports_variable_and_memory_limits_as_inconclusive() {
    let directory = TempDir::new();
    let cnf = directory.path("large-vars.cnf");
    let artifact = directory.path("large-vars.q3adrat");
    fs::write(&cnf, "p cnf 1000000 2\n1 0\n-1 0\n").expect("write large-variable CNF");
    write_artifact_for_query(&cnf, &artifact, b"0\n");
    let memory_limited = invoke(
        &[Path::new("--check-drat"), &cnf, &artifact],
        &[("Q3A_MEMORY_LIMIT_MIB", "8")],
    );
    assert_eq!(
        memory_limited.status.code(),
        Some(3),
        "{}",
        text(&memory_limited)
    );
    let diagnostic = text(&memory_limited);
    assert!(diagnostic.contains("Q3A_PROOF_CHECK RESOURCE_LIMIT"));
    assert!(diagnostic.contains("DRAT checker memory budget: pending="));
    assert!(diagnostic.contains("limit=8388608"), "{diagnostic}");

    let over_limit_cnf = directory.path("over-limit.cnf");
    fs::write(&over_limit_cnf, "p cnf 1000001 0\n").expect("write over-limit CNF");
    let over_limit_artifact = directory.path("over-limit.q3adrat");
    write_artifact_for_query(&over_limit_cnf, &over_limit_artifact, b"0\n");
    let variable_limited = invoke(
        &[
            Path::new("--check-drat"),
            &over_limit_cnf,
            &over_limit_artifact,
        ],
        &[],
    );
    assert_eq!(variable_limited.status.code(), Some(3));
    assert!(text(&variable_limited).contains("DRAT checker variable limit exceeded"));

    let create_cnf = directory.path("create-memory.cnf");
    fs::write(&create_cnf, "p cnf 1000000 0\n").expect("write solver memory-bound CNF");
    let create_path = directory.path("large-vars-created.q3adrat");
    let create_limited = invoke(
        &[Path::new("--create-drat"), &create_cnf, &create_path],
        &[("Q3A_MEMORY_LIMIT_MIB", "16")],
    );
    assert_eq!(
        create_limited.status.code(),
        Some(3),
        "{}",
        text(&create_limited)
    );
    assert!(text(&create_limited).contains("Q3A_PROOF_STATUS UNKNOWN"));
    assert!(text(&create_limited).contains("process private memory budget reached"));
    assert!(!create_path.exists());
}

#[cfg(windows)]
#[test]
fn input_open_with_write_access_blocks_checking() {
    use std::fs::OpenOptions;
    use std::os::windows::fs::OpenOptionsExt;
    const FILE_SHARE_READ: u32 = 0x0000_0001;
    const FILE_SHARE_WRITE: u32 = 0x0000_0002;
    const FILE_SHARE_DELETE: u32 = 0x0000_0004;

    let directory = TempDir::new();
    let cnf = directory.path("unsat.cnf");
    let artifact = directory.path("unsat.q3adrat");
    write_small_unsat(&cnf);
    let create = invoke(&[Path::new("--create-drat"), &cnf, &artifact], &[]);
    assert_eq!(create.status.code(), Some(0), "{}", text(&create));
    let mut writer = OpenOptions::new();
    writer
        .write(true)
        .share_mode(FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE);
    let _held = writer.open(&artifact).expect("open artifact for writing");
    let checked = invoke(&[Path::new("--check-drat"), &cnf, &artifact], &[]);
    assert_eq!(checked.status.code(), Some(1));
    assert!(text(&checked).contains("with writes denied"));
}

#[test]
fn malformed_command_keeps_usage_exit_code() {
    let output = invoke_raw(&[std::ffi::OsStr::new("--check-drat")], &[]);
    assert_eq!(output.status.code(), Some(2));
    assert!(text(&output).contains("usage:"));
}

#[test]
fn unicode_file_names_round_trip() {
    let directory = TempDir::new();
    let cnf = directory.path("RTL-证明-café.cnf");
    let artifact = directory.path("proof-验证-✓.q3adrat");
    write_small_unsat(&cnf);
    let create = invoke(&[Path::new("--create-drat"), &cnf, &artifact], &[]);
    assert_eq!(create.status.code(), Some(0), "{}", text(&create));
    let check = invoke(&[Path::new("--check-drat"), &cnf, &artifact], &[]);
    assert_eq!(check.status.code(), Some(0), "{}", text(&check));
}

#[cfg(windows)]
#[test]
fn locked_existing_output_is_preserved_when_publication_fails() {
    use std::fs::OpenOptions;
    use std::os::windows::fs::OpenOptionsExt;
    const FILE_SHARE_READ: u32 = 0x0000_0001;

    let directory = TempDir::new();
    let cnf = directory.path("unsat.cnf");
    let artifact = directory.path("existing.q3adrat");
    write_small_unsat(&cnf);
    let first = invoke(&[Path::new("--create-drat"), &cnf, &artifact], &[]);
    assert_eq!(first.status.code(), Some(0), "{}", text(&first));
    let original = fs::read(&artifact).expect("read existing proof artifact");
    let mut options = OpenOptions::new();
    options.read(true).share_mode(FILE_SHARE_READ);
    let _held = options
        .open(&artifact)
        .expect("hold existing artifact without delete sharing");

    let attempted = invoke(&[Path::new("--create-drat"), &cnf, &artifact], &[]);
    assert_eq!(attempted.status.code(), Some(1), "{}", text(&attempted));
    assert!(!text(&attempted).contains("DRAT_WRITTEN_AND_CHECKED"));
    assert_eq!(
        fs::read(&artifact).expect("preserved proof artifact"),
        original
    );
}
