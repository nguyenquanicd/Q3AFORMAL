use q3aformal_native_debug::project_tree::LocalProject;
use std::fs;
use std::path::{Path, PathBuf};

struct ProjectDirectory(PathBuf);

impl ProjectDirectory {
    fn new() -> Self {
        let mut path = std::env::temp_dir();
        let nonce = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        path.push(format!("q3a-project-{}-{nonce}", std::process::id()));
        fs::create_dir(&path).unwrap();
        Self(path)
    }
}

impl Drop for ProjectDirectory {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

#[test]
fn lists_directories_before_files_and_only_lists_the_selected_level() {
    let dir = ProjectDirectory::new();
    fs::create_dir_all(dir.0.join("zDir/deep")).unwrap();
    fs::create_dir(dir.0.join("ADir")).unwrap();
    fs::write(dir.0.join("0file.v"), "module m; endmodule\n").unwrap();
    fs::write(dir.0.join("zDir/deep/child.sv"), "child").unwrap();
    let project = LocalProject::open(&dir.0).unwrap();
    let entries = project.children(Path::new("")).unwrap();
    assert_eq!(
        entries
            .iter()
            .map(|entry| entry.name.to_str().unwrap())
            .collect::<Vec<_>>(),
        ["ADir", "zDir", "0file.v"]
    );
    assert!(entries[0].is_dir);
    assert!(!entries[2].is_dir);
    let children = project.children(&entries[1].relative_path).unwrap();
    assert_eq!(children.len(), 1);
    assert_eq!(children[0].relative_path, Path::new("zDir/deep"));
    assert_eq!(
        project
            .preview(Path::new("zDir/deep/child.sv"))
            .unwrap()
            .text,
        "child"
    );
    assert!(project.preview(Path::new("zDir")).is_err());
}

#[test]
fn keeps_manifest_json_read_only_and_bounds_text_and_binary_previews() {
    let dir = ProjectDirectory::new();
    fs::write(dir.0.join("manifest.json"), "\u{feff}{\"source\":true}\n").unwrap();
    let limit = 2 * 1024 * 1024;
    let mut text = vec![b'x'; limit - 1];
    text.extend_from_slice("é".as_bytes());
    fs::write(dir.0.join("text.txt"), &text).unwrap();
    let mut binary = vec![0xff; 6000];
    binary[4096] = 0x7b;
    fs::write(dir.0.join("binary.dat"), binary).unwrap();
    let project = LocalProject::open(&dir.0).unwrap();
    assert_eq!(
        project.preview(Path::new("manifest.json")).unwrap().text,
        "{\"source\":true}\n"
    );
    let preview = project.preview(Path::new("text.txt")).unwrap();
    assert!(preview.text.starts_with(&"x".repeat(limit - 1)));
    assert!(
        preview
            .text
            .ends_with("[Preview limited to the first 2 MiB.]")
    );
    let hex = project.preview(Path::new("binary.dat")).unwrap();
    assert!(hex.text.contains("00000ff0  ff ff"));
    assert!(!hex.text.contains("00001000"));
    assert_eq!(fs::read(dir.0.join("text.txt")).unwrap(), text);
}

#[test]
fn rejects_path_escapes() {
    let dir = ProjectDirectory::new();
    let project = LocalProject::open(&dir.0).unwrap();
    assert!(project.children(Path::new("../")).is_err());
    assert!(project.preview(Path::new("../secret.txt")).is_err());
    assert!(project.preview(&dir.0.join("absolute.txt")).is_err());
}

#[cfg(unix)]
#[test]
fn skips_and_rejects_symlinks_to_files_and_directories() {
    use std::os::unix::fs::symlink;

    let dir = ProjectDirectory::new();
    let outside = ProjectDirectory::new();
    fs::write(outside.0.join("elsewhere"), "outside").unwrap();
    symlink(&outside.0, dir.0.join("link")).unwrap();
    symlink(outside.0.join("elsewhere"), dir.0.join("symlink.txt")).unwrap();
    let project = LocalProject::open(&dir.0).unwrap();
    assert!(project.children(Path::new("")).unwrap().is_empty());
    assert!(project.children(Path::new("link")).is_err());
    assert!(project.preview(Path::new("link/elsewhere")).is_err());
    assert!(project.preview(Path::new("symlink.txt")).is_err());
    assert!(LocalProject::open(&dir.0.join("link")).is_err());
}
