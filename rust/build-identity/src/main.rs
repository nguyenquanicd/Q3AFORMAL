use q3aformal_sat::sha256_hex;
use std::collections::BTreeMap;
use std::env;
use std::fs;
use std::io;
use std::path::{Component, Path, PathBuf};
use std::process::{Command, ExitCode};

const COMPONENTS: &[(&str, &str)] = &[
    ("source_manager", "prototype/source/source_manager"),
    ("frontend", "prototype/source/frontend"),
    ("elaborator", "prototype/source/elaborator"),
    ("lowering_sva", "prototype/source/lowering"),
    ("sat_bit_blaster", "prototype/source/sat"),
    ("witness_replay", "prototype/source/replay"),
    ("proof_checker", "prototype/checker"),
    ("result_bundle", "prototype/source/bundle"),
    ("proof_cache", "prototype/source/cache"),
    ("explicit_liveness", "prototype/source/liveness"),
    ("four_state", "prototype/source/four_state"),
];

fn main() -> ExitCode {
    match run() {
        Ok(()) => ExitCode::SUCCESS,
        Err(error) => {
            eprintln!("q3a-build-identity: {error}");
            ExitCode::FAILURE
        }
    }
}

fn run() -> Result<(), String> {
    let args: Vec<_> = env::args_os().skip(1).collect();
    if args.len() != 4 {
        return Err(
            "usage: q3aformal-build-identity OUTPUT COMPILER CONFIGURATION SOURCE_ROOT".into(),
        );
    }
    let output = PathBuf::from(&args[0]);
    let compiler = args[1]
        .to_str()
        .ok_or_else(|| "compiler identity is not valid UTF-8".to_owned())?;
    let configuration_path = PathBuf::from(&args[2]);
    let source_root = fs::canonicalize(PathBuf::from(&args[3]))
        .map_err(|error| format!("cannot resolve source root: {error}"))?;
    let repository_root = source_root
        .parent()
        .ok_or_else(|| "source root has no repository parent".to_owned())?;

    let configuration = fs::read_to_string(&configuration_path)
        .map_err(|error| format!("cannot read build configuration: {error}"))?;
    let mut ordered_values = vec![
        ("kCompiler".to_owned(), compiler.to_owned()),
        ("kBuildConfiguration".to_owned(), configuration),
    ];
    let (version, commit, dirty) = git_metadata(repository_root, configuration_path.parent());
    ordered_values.push(("kVersion".to_owned(), version));
    ordered_values.push(("kSourceCommit".to_owned(), commit));
    ordered_values.push(("kSourceDirty".to_owned(), dirty));

    for (name, relative_directory) in COMPONENTS {
        let directory = source_root.join(relative_directory);
        let fingerprint = fingerprint(&source_root, &directory)?;
        ordered_values.push((format!("kComponentHash_{name}"), fingerprint));
    }

    let mut provenance = fs::read(source_root.join("CMakeLists.txt"))
        .map_err(|error| format!("cannot read CMakeLists.txt: {error}"))?;
    provenance.extend(
        fs::read(repository_root.join("rust/build-identity/src/main.rs"))
            .map_err(|error| format!("cannot read Rust identity generator: {error}"))?,
    );
    let provenance_hash = sha256(&provenance)?;
    let stable_values: BTreeMap<_, _> = ordered_values.iter().cloned().collect();
    let build_id_input = python_json_array_and_map(&provenance_hash, &stable_values);
    ordered_values.push(("kBuildId".to_owned(), sha256(build_id_input.as_bytes())?));

    let mut header = String::from("#pragma once\nnamespace q3a::build_info {\n");
    for (name, value) in ordered_values {
        header.push_str("inline constexpr char ");
        header.push_str(&name);
        header.push_str("[] = ");
        header.push_str(&python_json_string(&value));
        header.push_str(";\n");
    }
    header.push_str("}\n");

    if fs::read_to_string(&output).map_or(true, |previous| previous != header) {
        fs::write(&output, header)
            .map_err(|error| format!("cannot write identity header: {error}"))?;
    }
    Ok(())
}

fn fingerprint(root: &Path, directory: &Path) -> Result<String, String> {
    let mut files = Vec::new();
    collect_component_files(directory, &mut files)
        .map_err(|error| format!("cannot enumerate {}: {error}", directory.display()))?;
    files.sort_by(|left, right| compare_path_parts(left, right));

    let mut records = String::new();
    for path in files {
        let extension = path
            .extension()
            .and_then(|value| value.to_str())
            .unwrap_or("");
        if !matches!(extension, "cpp" | "hpp" | "inc") {
            continue;
        }
        let relative = path.strip_prefix(root).map_err(|_| {
            format!(
                "component file is outside the source root: {}",
                path.display()
            )
        })?;
        let relative = slash_path(relative);
        let digest = sha256(&fs::read(&path).map_err(|error| {
            format!("cannot read component source {}: {error}", path.display())
        })?)?;
        records.push_str(&relative);
        records.push('\t');
        records.push_str(&digest);
        records.push('\n');
    }
    sha256(records.as_bytes())
}

fn collect_component_files(directory: &Path, output: &mut Vec<PathBuf>) -> io::Result<()> {
    let mut entries = fs::read_dir(directory)?.collect::<Result<Vec<_>, _>>()?;
    entries.sort_by_key(|entry| entry.file_name());
    for entry in entries {
        let file_type = entry.file_type()?;
        let path = entry.path();
        if file_type.is_dir() {
            collect_component_files(&path, output)?;
        } else if file_type.is_file() {
            output.push(path);
        }
    }
    Ok(())
}

fn compare_path_parts(left: &Path, right: &Path) -> std::cmp::Ordering {
    let left: Vec<_> = left.components().map(component_text).collect();
    let right: Vec<_> = right.components().map(component_text).collect();
    left.cmp(&right)
}

fn component_text(component: Component<'_>) -> String {
    component.as_os_str().to_string_lossy().into_owned()
}

fn slash_path(path: &Path) -> String {
    path.components()
        .map(component_text)
        .collect::<Vec<_>>()
        .join("/")
}

fn git_metadata(
    repository_root: &Path,
    build_directory: Option<&Path>,
) -> (String, String, String) {
    if !repository_root.join(".git").exists() {
        return ("development".into(), String::new(), "null".into());
    }
    let Some(commit) = git(repository_root, &["rev-parse", "--verify", "HEAD"]) else {
        return ("development".into(), String::new(), "null".into());
    };
    let Some(worktree) = git(repository_root, &["rev-parse", "--show-toplevel"]) else {
        return ("development".into(), String::new(), "null".into());
    };
    if !(matches!(commit.len(), 40 | 64) && commit.bytes().all(|byte| byte.is_ascii_hexdigit())) {
        return ("development".into(), String::new(), "null".into());
    }

    let tracked = git(
        repository_root,
        &["status", "--porcelain", "--untracked-files=no"],
    );
    let worktree_root = fs::canonicalize(&worktree).unwrap_or_else(|_| PathBuf::from(&worktree));
    let relative_build = build_directory
        .and_then(|directory| fs::canonicalize(directory).ok())
        .and_then(|directory| {
            directory
                .strip_prefix(&worktree_root)
                .ok()
                .map(Path::to_path_buf)
        });
    let mut untracked_args = vec!["ls-files", "--others", "--exclude-standard", "--", "."];
    let exclude_filter;
    if let Some(relative) = relative_build
        .as_deref()
        .filter(|path| !path.as_os_str().is_empty())
    {
        let name = slash_path(relative);
        let tracked_build = git(
            &worktree_root,
            &["ls-files", "--", &format!(":(top,literal){name}")],
        );
        if tracked_build.as_deref() == Some("") {
            exclude_filter = format!(":(top,exclude,literal){name}");
            untracked_args.push(&exclude_filter);
        }
    }
    let untracked = git(&worktree_root, &untracked_args);
    let dirty = if tracked.as_ref().is_some_and(|value| !value.is_empty())
        || untracked.as_ref().is_some_and(|value| !value.is_empty())
    {
        "true"
    } else if tracked.is_none() || untracked.is_none() {
        "null"
    } else {
        "false"
    };
    let tag = git(
        repository_root,
        &["describe", "--exact-match", "--tags", "HEAD"],
    );
    let version = tag
        .as_deref()
        .filter(|tag| valid_tag(tag))
        .unwrap_or("development")
        .to_owned();
    (version, commit, dirty.to_owned())
}

fn git(directory: &Path, arguments: &[&str]) -> Option<String> {
    let output = Command::new("git")
        .arg("-C")
        .arg(directory)
        .args(arguments)
        .stderr(std::process::Stdio::null())
        .output()
        .ok()?;
    if !output.status.success() {
        return None;
    }
    Some(String::from_utf8_lossy(&output.stdout).trim().to_owned())
}

fn valid_tag(tag: &str) -> bool {
    !tag.is_empty()
        && tag
            .bytes()
            .all(|byte| byte.is_ascii_alphanumeric() || b"._+/-".contains(&byte))
}

fn sha256(bytes: &[u8]) -> Result<String, String> {
    sha256_hex(bytes).map_err(|error| format!("SHA-256 failed: {error}"))
}

fn python_json_array_and_map(provenance: &str, values: &BTreeMap<String, String>) -> String {
    let mut output = String::from("[");
    output.push_str(&python_json_string(provenance));
    output.push_str(", {");
    for (index, (key, value)) in values.iter().enumerate() {
        if index != 0 {
            output.push_str(", ");
        }
        output.push_str(&python_json_string(key));
        output.push_str(": ");
        output.push_str(&python_json_string(value));
    }
    output.push_str("}]");
    output
}

/// Matches Python's default `json.dumps(str)` escaping used by the reference
/// generator, including ASCII-only output and lowercase surrogate escapes.
fn python_json_string(value: &str) -> String {
    let mut output = String::with_capacity(value.len() + 2);
    output.push('"');
    for character in value.chars() {
        match character {
            '"' => output.push_str("\\\""),
            '\\' => output.push_str("\\\\"),
            '\u{0008}' => output.push_str("\\b"),
            '\u{000c}' => output.push_str("\\f"),
            '\n' => output.push_str("\\n"),
            '\r' => output.push_str("\\r"),
            '\t' => output.push_str("\\t"),
            character if character <= '\u{001f}' => {
                output.push_str(&format!("\\u{:04x}", character as u32));
            }
            character if (' '..='~').contains(&character) => output.push(character),
            character if (character as u32) <= 0xffff => {
                output.push_str(&format!("\\u{:04x}", character as u32));
            }
            character => {
                let scalar = character as u32 - 0x1_0000;
                let high = 0xd800 + (scalar >> 10);
                let low = 0xdc00 + (scalar & 0x3ff);
                output.push_str(&format!("\\u{high:04x}\\u{low:04x}"));
            }
        }
    }
    output.push('"');
    output
}
