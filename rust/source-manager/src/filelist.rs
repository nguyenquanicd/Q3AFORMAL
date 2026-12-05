use super::SourceRoot;
use q3aformal_sat::sha256_hex;
use std::collections::{HashMap, HashSet};
use std::fs;
use std::path::{Component, Path, PathBuf};
use std::sync::Arc;

const FILELIST_BYTE_LIMIT: u64 = 4 * 1024 * 1024;
const FILELIST_TOKEN_LIMIT: usize = 65_536;
const FILELIST_ROW_LIMIT: usize = 65_536;
const FILELIST_NESTING_LIMIT: usize = 32;

#[derive(Clone, Debug, PartialEq, Eq)]
pub(crate) enum Directive {
    Source { physical: PathBuf, path: String },
    IncludeDir(String),
    Define { name: String, value: String },
    LibraryDir(PathBuf),
    LibraryExtension(String),
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub(crate) struct FilelistSnapshot {
    pub path: String,
    pub contents: Arc<[u8]>,
    pub digest: String,
}

pub(crate) struct ExpansionResult {
    pub directives: Vec<Directive>,
    pub filelists: Vec<FilelistSnapshot>,
}

#[derive(Debug, PartialEq, Eq)]
struct Token {
    value: Vec<u8>,
    unquoted_pluses: Vec<usize>,
}

struct Expansion {
    root: PathBuf,
    source_roots: Vec<SourceRoot>,
    active_lists: HashSet<PathBuf>,
    loaded_lists: HashMap<PathBuf, Arc<[u8]>>,
    recorded_lists: HashMap<String, String>,
    directives: Vec<Directive>,
    filelists: Vec<FilelistSnapshot>,
    total_bytes: u64,
    total_tokens: usize,
    total_rows: usize,
}

pub(crate) fn expand(
    root: &Path,
    source_roots: &[SourceRoot],
    listed: &str,
) -> Option<ExpansionResult> {
    let root = fs::canonicalize(root).ok()?;
    let listed = path_operand(listed)?;
    let mut expansion = Expansion {
        root: root.clone(),
        source_roots: source_roots.to_vec(),
        active_lists: HashSet::new(),
        loaded_lists: HashMap::new(),
        recorded_lists: HashMap::new(),
        directives: Vec::new(),
        filelists: Vec::new(),
        total_bytes: 0,
        total_tokens: 0,
        total_rows: 0,
    };
    expansion.expand_list(&root.join(listed), true)?;
    Some(ExpansionResult {
        directives: expansion.directives,
        filelists: expansion.filelists,
    })
}

impl Expansion {
    fn expand_list(&mut self, requested: &Path, entries_relative_to_list: bool) -> Option<()> {
        let file = fs::canonicalize(requested).ok()?;
        let archived = self.virtual_path(&file)?;
        if !file.is_file() || self.active_lists.contains(&file) {
            return None;
        }
        if self.active_lists.len() >= FILELIST_NESTING_LIMIT {
            return None;
        }
        let metadata = fs::metadata(&file).ok()?;
        let size = metadata.len();
        if size > FILELIST_BYTE_LIMIT.saturating_sub(self.total_bytes) {
            return None;
        }
        let contents: Arc<[u8]> = fs::read(&file).ok()?.into();
        if contents.len() as u64 > FILELIST_BYTE_LIMIT.saturating_sub(self.total_bytes) {
            return None;
        }
        self.total_bytes += contents.len() as u64;
        if let Some(previous) = self.loaded_lists.get(&file) {
            if previous.as_ref() != contents.as_ref() {
                return None;
            }
        } else {
            self.loaded_lists
                .insert(file.clone(), Arc::clone(&contents));
        }
        let tokens = tokenize(
            &contents,
            FILELIST_TOKEN_LIMIT.saturating_sub(self.total_tokens),
        )?;
        self.total_tokens += tokens.len();
        let digest = sha256_hex(&contents).ok()?;
        match self.recorded_lists.get(&archived) {
            Some(previous) if previous != &digest => return None,
            Some(_) => {}
            None => {
                self.recorded_lists.insert(archived.clone(), digest.clone());
                self.filelists.push(FilelistSnapshot {
                    path: archived,
                    contents: Arc::clone(&contents),
                    digest,
                });
            }
        }
        self.active_lists.insert(file.clone());
        let base = if entries_relative_to_list {
            file.parent()?.to_path_buf()
        } else {
            self.root.clone()
        };

        let mut index = 0;
        while index < tokens.len() {
            let token = &tokens[index];
            let value = std::str::from_utf8(&token.value).ok()?;
            match value {
                "-f" | "-F" => {
                    index += 1;
                    let operand = std::str::from_utf8(&tokens.get(index)?.value).ok()?;
                    let relative = path_operand(operand)?;
                    self.expand_list(&base.join(relative), value == "-F")?;
                }
                "-y" => {
                    index += 1;
                    let operand = std::str::from_utf8(&tokens.get(index)?.value).ok()?;
                    let relative = path_operand(operand)?;
                    let (path, _) = self.resolve_allowed(&base.join(relative), false)?;
                    if !path.is_dir() {
                        return None;
                    }
                    if !self
                        .directives
                        .iter()
                        .any(|directive| matches!(directive, Directive::LibraryDir(existing) if existing == &path))
                    {
                        self.push(Directive::LibraryDir(path))?;
                    }
                }
                _ if value.starts_with("+incdir+") => {
                    for part in option_parts(token, 8)? {
                        let operand = std::str::from_utf8(part).ok()?;
                        let relative = path_operand(operand)?;
                        let (path, relative_path) =
                            self.resolve_allowed(&base.join(relative), false)?;
                        if !path.is_dir() {
                            return None;
                        }
                        self.push(Directive::IncludeDir(relative_path))?;
                    }
                }
                _ if value.starts_with("+define+") => {
                    for part in option_parts(token, 8)? {
                        let definition = std::str::from_utf8(part).ok()?;
                        let (name, value) = match definition.split_once('=') {
                            Some((name, value)) => (name, value),
                            None => (definition, "1"),
                        };
                        if !identifier(name) {
                            return None;
                        }
                        self.push(Directive::Define {
                            name: name.to_owned(),
                            value: value.to_owned(),
                        })?;
                    }
                }
                _ if value.starts_with("+libext+") => {
                    for part in option_parts(token, 8)? {
                        let extension = std::str::from_utf8(part).ok()?;
                        if extension.len() < 2
                            || !extension.starts_with('.')
                            || !extension[1..]
                                .bytes()
                                .all(|byte| byte.is_ascii_alphanumeric() || byte == b'_')
                        {
                            return None;
                        }
                        if !self.directives.iter().any(
                            |directive| matches!(directive, Directive::LibraryExtension(existing) if existing == extension),
                        ) {
                            self.push(Directive::LibraryExtension(extension.to_owned()))?;
                        }
                    }
                }
                _ if value.starts_with('-') || value.starts_with('+') => return None,
                _ => {
                    let relative = path_operand(value)?;
                    let (physical, path) = self.resolve_allowed(&base.join(relative), true)?;
                    self.push(Directive::Source { physical, path })?;
                }
            }
            index += 1;
        }

        self.active_lists.remove(&file);
        Some(())
    }

    fn resolve_allowed(&self, requested: &Path, file: bool) -> Option<(PathBuf, String)> {
        let resolved = fs::canonicalize(requested).ok()?;
        let metadata = fs::metadata(&resolved).ok()?;
        if (file && !metadata.is_file()) || (!file && !metadata.is_dir()) {
            return None;
        }
        let virtual_path = self.virtual_path(&resolved)?;
        Some((resolved, virtual_path))
    }

    fn virtual_path(&self, physical: &Path) -> Option<String> {
        if physical.starts_with(&self.root) {
            return Some(
                physical
                    .strip_prefix(&self.root)
                    .ok()?
                    .to_str()?
                    .replace('\\', "/"),
            );
        }
        self.source_roots.iter().find_map(|source_root| {
            let prefix = source_root.virtual_prefix.as_ref()?;
            let relative = physical
                .strip_prefix(&source_root.physical)
                .ok()?
                .to_str()?;
            Some(format!("{prefix}/{}", relative.replace('\\', "/")))
        })
    }

    fn push(&mut self, directive: Directive) -> Option<()> {
        if !matches!(
            directive,
            Directive::LibraryDir(_) | Directive::LibraryExtension(_)
        ) {
            if self.total_rows == FILELIST_ROW_LIMIT {
                return None;
            }
            self.total_rows += 1;
        }
        self.directives.push(directive);
        Some(())
    }
}

fn tokenize(input: &[u8], token_limit: usize) -> Option<Vec<Token>> {
    let mut tokens = Vec::new();
    let mut value = Vec::new();
    let mut unquoted_pluses = Vec::new();
    let mut quoted = false;
    let mut index = usize::from(input.starts_with(b"\xef\xbb\xbf")) * 3;

    let flush = |tokens: &mut Vec<Token>, value: &mut Vec<u8>, pluses: &mut Vec<usize>| {
        if value.is_empty() {
            return Some(());
        }
        if tokens.len() == token_limit {
            return None;
        }
        tokens.push(Token {
            value: std::mem::take(value),
            unquoted_pluses: std::mem::take(pluses),
        });
        Some(())
    };

    while index < input.len() {
        let byte = input[index];
        if byte == 0 {
            return None;
        }
        if !quoted && ((byte == b'#' && value.is_empty()) || input[index..].starts_with(b"//")) {
            flush(&mut tokens, &mut value, &mut unquoted_pluses)?;
            while index < input.len() && input[index] != b'\n' {
                index += 1;
            }
            if index < input.len() {
                index += 1;
            }
            continue;
        }
        if !quoted && input[index..].starts_with(b"/*") {
            flush(&mut tokens, &mut value, &mut unquoted_pluses)?;
            let end = input[index + 2..]
                .windows(2)
                .position(|pair| pair == b"*/")?
                + index
                + 2;
            index = end + 2;
            continue;
        }
        if byte == b'\n' && quoted {
            return None;
        }
        if !quoted && is_ascii_space(byte) {
            flush(&mut tokens, &mut value, &mut unquoted_pluses)?;
            index += 1;
            continue;
        }
        if byte == b'\\' && input.get(index + 1) == Some(&b'"') {
            value.push(b'"');
            index += 2;
        } else if byte == b'"' {
            quoted = !quoted;
            index += 1;
        } else {
            if byte == b'+' && !quoted {
                unquoted_pluses.push(value.len());
            }
            value.push(byte);
            index += 1;
        }
    }
    if quoted {
        return None;
    }
    flush(&mut tokens, &mut value, &mut unquoted_pluses)?;
    Some(tokens)
}

fn option_parts(token: &Token, prefix_len: usize) -> Option<Vec<&[u8]>> {
    let separators = token
        .unquoted_pluses
        .iter()
        .copied()
        .filter(|position| *position >= prefix_len)
        .collect::<Vec<_>>();
    let mut parts = Vec::with_capacity(separators.len() + 1);
    let mut begin = prefix_len;
    for end in separators
        .into_iter()
        .chain(std::iter::once(token.value.len()))
    {
        if end < begin {
            return None;
        }
        let part = &token.value[begin..end];
        if part.is_empty() {
            return None;
        }
        parts.push(part);
        begin = end + 1;
    }
    Some(parts)
}

fn path_operand(value: &str) -> Option<PathBuf> {
    let path = Path::new(value);
    if value.is_empty()
        || value.contains(':')
        || value.contains('\0')
        || value.contains('$')
        || path.is_absolute()
        || path
            .components()
            .any(|component| matches!(component, Component::Prefix(_) | Component::RootDir))
    {
        return None;
    }
    Some(path.to_path_buf())
}

fn identifier(name: &str) -> bool {
    let mut bytes = name.bytes();
    matches!(bytes.next(), Some(b'A'..=b'Z' | b'a'..=b'z' | b'_'))
        && bytes.all(|byte| byte.is_ascii_alphanumeric() || matches!(byte, b'_' | b'$'))
}

fn is_ascii_space(byte: u8) -> bool {
    matches!(byte, b' ' | b'\t' | b'\r' | b'\n' | 0x0b | 0x0c)
}

#[cfg(test)]
mod tests {
    use super::{Directive, expand, option_parts, tokenize};
    use std::path::PathBuf;

    #[test]
    fn tokenizer_handles_bom_quotes_and_all_filelist_comment_forms() {
        let tokens = tokenize(
            b"\xef\xbb\xbf# heading\n+incdir+include /* block\ncomment */ +define+NAME=\"a+b\" // tail\n\"rtl/top file.sv\"",
            8,
        )
        .unwrap();
        assert_eq!(tokens.len(), 3);
        assert_eq!(tokens[0].value, b"+incdir+include");
        assert_eq!(tokens[1].value, b"+define+NAME=a+b");
        assert_eq!(tokens[2].value, b"rtl/top file.sv");
        assert_eq!(
            option_parts(&tokens[1], 8),
            Some(vec![b"NAME=a+b".as_slice()])
        );
    }

    #[test]
    fn tokenizer_tracks_only_unquoted_plus_separators() {
        let tokens = tokenize(b"+define+A=one +define+B=\"two+parts\"", 8).unwrap();
        assert_eq!(tokens[0].unquoted_pluses, vec![0, 7]);
        assert_eq!(tokens[1].unquoted_pluses, vec![0, 7]);
        assert_eq!(
            option_parts(&tokens[1], 8),
            Some(vec![b"B=two+parts".as_slice()])
        );
    }

    #[test]
    fn tokenizer_rejects_malformed_bounded_input() {
        assert!(tokenize(b"\"unterminated\n", 8).is_none());
        assert!(tokenize(b"/* unterminated", 8).is_none());
        assert!(tokenize(b"x\0y", 8).is_none());
        assert!(tokenize(b"a b c", 2).is_none());
    }

    #[test]
    fn expansion_preserves_nested_order_and_option_values() {
        let root =
            std::fs::canonicalize(PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures"))
                .unwrap();
        let expansion = expand(&root, &[], "filelist-project/lists/top.f").unwrap();
        assert_eq!(
            expansion.directives,
            vec![
                Directive::IncludeDir("filelist-project/include".to_owned()),
                Directive::Define {
                    name: "FEATURE_ON".to_owned(),
                    value: "1'b1".to_owned(),
                },
                Directive::Source {
                    physical: root.join("filelist-project/lists/nested/relative.sv"),
                    path: "filelist-project/lists/nested/relative.sv".to_owned(),
                },
                Directive::Source {
                    physical: root.join("filelist-project/rtl/root.sv"),
                    path: "filelist-project/rtl/root.sv".to_owned(),
                },
                Directive::Source {
                    physical: root.join("filelist-project/rtl/top.sv"),
                    path: "filelist-project/rtl/top.sv".to_owned(),
                },
            ]
        );
        assert_eq!(
            expansion
                .filelists
                .iter()
                .map(|filelist| filelist.path.as_str())
                .collect::<Vec<_>>(),
            [
                "filelist-project/lists/top.f",
                "filelist-project/lists/nested/list-relative.f",
                "filelist-project/lists/list-root.f",
            ]
        );
        for filelist in &expansion.filelists {
            let physical = root.join(&filelist.path);
            assert_eq!(filelist.contents.as_ref(), std::fs::read(physical).unwrap());
            assert_eq!(
                filelist.digest,
                q3aformal_sat::sha256_hex(&filelist.contents).unwrap()
            );
        }
    }
}
