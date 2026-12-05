#![forbid(unsafe_code)]

//! Initial Rust project-input path for manifests that fit the currently ported frontend.
//!
//! Unsupported manifest directives and RTL constructs return `None`; the product
//! front door can then delegate them to the frozen C++ reference without pretending
//! that the Rust parser accepted them.

use q3aformal_frontend::{
    ParsedModuleSyntax, Preprocessor, PropertyKindSyntax, SyntaxProfile, Token, TokenKind,
    parse_module_bodies, tokenize,
};
use q3aformal_sat::sha256_hex;
use std::collections::{BTreeMap, HashMap, HashSet};
use std::fs;
use std::path::{Component, Path, PathBuf};

const DEFAULT_PROFILE: &str = "Q3A-P0-R0.9.1";
const MAX_MANIFEST_BYTES: u64 = 4 * 1024 * 1024;
const MAX_SOURCE_BYTES: u64 = 64 * 1024 * 1024;

#[derive(Clone, Debug)]
struct SourceFile {
    path: String,
    contents: Vec<u8>,
    digest: String,
}

struct ParsedSource {
    tokens: Vec<Token>,
    modules: Vec<ParsedModuleSyntax>,
}

#[derive(Default)]
struct Project {
    version: u8,
    profile: String,
    top: String,
    parameters: BTreeMap<String, String>,
    macros: BTreeMap<String, String>,
    initial_resets: BTreeMap<String, bool>,
    initial_values: BTreeMap<String, String>,
    input_domains: BTreeMap<String, String>,
    sources: Vec<SourceFile>,
}

/// Returns the exact successful JSON response for a project the Rust stage can
/// parse. `None` means the caller must use the reference implementation.
pub fn inspect_project_json(manifest_path: &Path) -> Option<String> {
    let project = load_simple_project(manifest_path)?;
    parse_sources(&project)?;
    let digest = canonical_source_digest(&project)?;
    Some(format!(
        "{{\"schema_version\":1,\"exit_code\":0,\"status\":\"PARSED\",\"profile\":{},\"top\":{},\"source_set_sha256\":{},\"source_count\":{}}}\n",
        json_string(&project.profile),
        json_string(&project.top),
        json_string(&digest),
        project.sources.len(),
    ))
}

/// Returns the exact product JSON for a single-module, one-bit property subset.
/// Unsupported sequence constructs or types fall back to the reference.
pub fn inspect_properties_json(manifest_path: &Path) -> Option<String> {
    let project = load_simple_project(manifest_path)?;
    if project.profile != DEFAULT_PROFILE
        || !project.parameters.is_empty()
        || !project.input_domains.is_empty()
        || !project.initial_resets.is_empty()
        || project.sources.len() != 1
    {
        return None;
    }
    let parsed = parse_project_sources(&project)?;
    let module_count: usize = parsed.iter().map(|source| source.modules.len()).sum();
    if module_count != 1 {
        return None;
    }
    let source = parsed.iter().find(|source| !source.modules.is_empty())?;
    let module = source.modules.first()?;
    if module.header.name != project.top
        || module.header.parameter_port_list_present
        || !module.header.parameters.is_empty()
        || !module.body.localparams.is_empty()
    {
        return None;
    }

    let mut declared = HashSet::new();
    let mut one_bit = HashSet::new();
    for port in &module.header.ports {
        if port.direction.is_none() || port.type_name.is_some() || !port.unpacked_ranges.is_empty()
        {
            return None;
        }
        if !declared.insert(port.name.clone()) {
            return None;
        }
        if port.packed_ranges.is_empty()
            && port.scalar_type != Some(q3aformal_frontend::ScalarType::Integer)
        {
            one_bit.insert(port.name.clone());
        }
    }
    for signal in &module.body.signals {
        if signal.type_name.is_some() || !signal.unpacked_ranges.is_empty() {
            return None;
        }
        if !declared.insert(signal.name.clone()) {
            return None;
        }
        if signal.packed_ranges.is_empty()
            && signal.scalar_type != Some(q3aformal_frontend::ScalarType::Integer)
        {
            one_bit.insert(signal.name.clone());
        }
    }

    struct HistoryChain {
        number: usize,
        stages: Vec<String>,
    }
    struct PropertyInventory {
        name: String,
        kind: &'static str,
        clock: String,
        edge: String,
        source_file: String,
        source_line: usize,
        source_column: usize,
        rtl: std::collections::BTreeSet<String>,
        model: std::collections::BTreeSet<String>,
        guard_delays: std::collections::BTreeSet<usize>,
    }

    let mut inventories = Vec::with_capacity(module.body.properties.len());
    let mut property_names = HashSet::new();
    let mut history_chains: HashMap<String, HistoryChain> = HashMap::new();
    let mut next_chain_number = 0usize;
    let mut used_names = declared.clone();
    let mut maximum_guard_delay = 0usize;
    for property in &module.body.properties {
        let name = property.name.as_deref()?;
        if property.clock_edge != "posedge"
            || !property_names.insert(name.to_owned())
            || !declared.contains(&property.clock)
            || !one_bit.contains(&property.clock)
        {
            return None;
        }
        let expression_tokens = source
            .tokens
            .get(property.expression.first_token..property.expression.after_last_token)?;
        let mut relation_index = None;
        for (index, token) in expression_tokens.iter().enumerate() {
            if matches!(token.text.as_slice(), b"|->" | b"|=>")
                && relation_index.replace(index).is_some()
            {
                return None;
            }
        }
        let mut rtl = std::collections::BTreeSet::new();
        let mut model = std::collections::BTreeSet::new();
        let mut guard_delays = std::collections::BTreeSet::new();
        rtl.insert(property.clock.clone());
        model.insert(property.clock.clone());
        let mut side_guard_delays = [0usize; 2];
        let mut past_count = 0usize;
        let mut cursor = 0usize;
        while cursor < expression_tokens.len() {
            let token = &expression_tokens[cursor];
            if token.text == b"$past" {
                past_count += 1;
                if past_count > 1 || relation_index.is_some() {
                    return None;
                }
                let call = expression_tokens.get(cursor..cursor + 6)?;
                if call[1].text != b"("
                    || call[2].kind != TokenKind::Identifier
                    || call[3].text != b","
                    || call[4].kind != TokenKind::Number
                    || call[5].text != b")"
                {
                    return None;
                }
                let signal = std::str::from_utf8(&call[2].text).ok()?;
                if !declared.contains(signal) || !one_bit.contains(signal) {
                    return None;
                }
                let depth_text = std::str::from_utf8(&call[4].text).ok()?;
                if !depth_text.bytes().all(|byte| byte.is_ascii_digit()) {
                    return None;
                }
                let depth = depth_text.parse::<usize>().ok()?;
                if depth == 0 || depth > 256 {
                    return None;
                }
                let side = usize::from(relation_index.is_some_and(|index| cursor > index));
                side_guard_delays[side] = side_guard_delays[side].max(depth);
                rtl.insert(signal.to_owned());

                let chain = history_chains.entry(signal.to_owned()).or_insert_with(|| {
                    let number = next_chain_number;
                    next_chain_number += 1;
                    HistoryChain {
                        number,
                        stages: Vec::new(),
                    }
                });
                while chain.stages.len() < depth {
                    let stage = chain.stages.len();
                    let base = format!("__q3a_history_data_{}_stage_{stage}", chain.number);
                    let mut candidate = base.clone();
                    let mut suffix = 0usize;
                    while !used_names.insert(candidate.clone()) {
                        suffix += 1;
                        candidate = format!("{base}_{suffix}");
                    }
                    chain.stages.push(candidate);
                }
                model.insert(chain.stages[depth - 1].clone());
                cursor += 6;
                continue;
            }

            if token.kind == TokenKind::Identifier {
                let signal = std::str::from_utf8(&token.text).ok()?;
                if signal.starts_with('$')
                    || !declared.contains(signal)
                    || !one_bit.contains(signal)
                {
                    return None;
                }
                rtl.insert(signal.to_owned());
                model.insert(signal.to_owned());
            } else if token.kind == TokenKind::Number {
                if !matches!(token.text.as_slice(), b"1'b0" | b"1'b1" | b"1'B0" | b"1'B1") {
                    return None;
                }
            } else if !matches!(
                token.text.as_slice(),
                b"(" | b")"
                    | b"!"
                    | b"~"
                    | b"&"
                    | b"|"
                    | b"^"
                    | b"~^"
                    | b"^~"
                    | b"&&"
                    | b"||"
                    | b"=="
                    | b"!="
                    | b"<"
                    | b">"
                    | b"<="
                    | b">="
                    | b"?"
                    | b":"
                    | b"|->"
                    | b"|=>"
            ) {
                return None;
            }
            cursor += 1;
        }

        if relation_index.is_some() {
            for delay in side_guard_delays {
                if delay > 0 {
                    guard_delays.insert(delay);
                }
            }
        } else if side_guard_delays[0] > 0 {
            guard_delays.insert(side_guard_delays[0]);
        }
        maximum_guard_delay =
            maximum_guard_delay.max(guard_delays.iter().copied().max().unwrap_or(0));
        let kind = match property.kind {
            PropertyKindSyntax::Assert => "assert",
            PropertyKindSyntax::Assume => "assume",
            PropertyKindSyntax::Cover => "cover",
        };
        inventories.push(PropertyInventory {
            name: name.to_owned(),
            kind,
            clock: property.clock.clone(),
            edge: property.clock_edge.clone(),
            source_file: property.location.file.clone(),
            source_line: property.location.line,
            source_column: property.location.column,
            rtl,
            model,
            guard_delays,
        });
    }

    let mut validity_stages = Vec::with_capacity(maximum_guard_delay);
    for stage in 0..maximum_guard_delay {
        let base = format!("__q3a_history_valid_stage_{stage}");
        let mut candidate = base.clone();
        let mut suffix = 0usize;
        while !used_names.insert(candidate.clone()) {
            suffix += 1;
            candidate = format!("{base}_{suffix}");
        }
        validity_stages.push(candidate);
    }

    let mut output = format!(
        "{{\"schema_version\":1,\"status\":\"PROPERTIES\",\"exit_code\":0,\"source_set_sha256\":{},\"properties\":[",
        json_string(&canonical_source_digest(&project)?)
    );
    let mut property_separator = "";
    for mut property in inventories {
        for delay in &property.guard_delays {
            property
                .model
                .insert(validity_stages.get(delay - 1)?.clone());
        }
        let rtl_array = format!(
            "[{}]",
            property
                .rtl
                .iter()
                .map(|signal| json_string(signal))
                .collect::<Vec<_>>()
                .join(",")
        );
        let model_array = format!(
            "[{}]",
            property
                .model
                .iter()
                .map(|signal| json_string(signal))
                .collect::<Vec<_>>()
                .join(",")
        );
        output.push_str(&format!(
            "{property_separator}{{\"name\":{},\"kind\":{},\"clock\":{},\"edge\":{},\"source\":{{\"file\":{},\"line\":{},\"column\":{}}},\"signals\":{{\"rtl\":{rtl_array},\"model\":{model_array}}}}}",
            json_string(&property.name),
            json_string(property.kind),
            json_string(&property.clock),
            json_string(&property.edge),
            json_string(&property.source_file),
            property.source_line,
            property.source_column,
        ));
        property_separator = ",";
    }
    output.push_str("]}\n");
    Some(output)
}

fn load_simple_project(manifest_path: &Path) -> Option<Project> {
    let manifest = fs::canonicalize(manifest_path).ok()?;
    let root = manifest.parent()?.to_path_buf();
    let metadata = fs::metadata(&manifest).ok()?;
    if metadata.len() > MAX_MANIFEST_BYTES {
        return None;
    }
    let bytes = fs::read(&manifest).ok()?;
    let text = std::str::from_utf8(&bytes).ok()?;
    let mut project = Project {
        profile: DEFAULT_PROFILE.to_owned(),
        ..Project::default()
    };
    let mut header_seen = false;
    let mut top_seen = false;
    let mut sources_seen = HashSet::new();
    let mut physical_sources_seen = HashSet::new();
    let mut options_seen = HashSet::new();

    for line in text.lines() {
        let trimmed = line.trim();
        if trimmed.is_empty() || trimmed.starts_with('#') {
            continue;
        }
        let fields = split_manifest_line(trimmed)?;
        if fields.is_empty() {
            continue;
        }
        if fields[0] != "source" && trimmed.contains('"') {
            // The C++ manifest grammar only uses quoted extraction for source
            // paths; don't silently normalize quoted directive operands.
            return None;
        }
        if !header_seen {
            if fields.len() != 2 || fields[0] != "Q3AFORMAL_PROJECT" {
                return None;
            }
            project.version = fields[1].parse().ok()?;
            if !matches!(project.version, 1 | 2) {
                return None;
            }
            header_seen = true;
            continue;
        }
        match fields[0].as_str() {
            "top" => {
                if fields.len() != 2 || top_seen || !identifier(&fields[1]) {
                    return None;
                }
                project.top.clone_from(&fields[1]);
                top_seen = true;
            }
            "source" => {
                let source_path = if project.version == 1 {
                    if fields.len() != 2
                        || Path::new(&fields[1])
                            .components()
                            .any(|component| matches!(component, Component::ParentDir))
                    {
                        return None;
                    }
                    &fields[1]
                } else {
                    if fields.len() != 3
                        || fields[1] != "systemverilog"
                        || !v2_source_path_is_quoted(trimmed)
                    {
                        return None;
                    }
                    &fields[2]
                };
                let source = read_project_source(&root, source_path)?;
                if !sources_seen.insert(source.path.clone())
                    || !physical_sources_seen.insert(source_identity(&root, source_path)?)
                {
                    return None;
                }
                project.sources.push(source);
            }
            "parameter" => {
                if fields.len() != 3 || !identifier(&fields[1]) {
                    return None;
                }
                if project
                    .parameters
                    .insert(fields[1].clone(), fields[2].clone())
                    .is_some()
                {
                    return None;
                }
            }
            "define" => {
                if project.version != 2
                    || trimmed.contains('"')
                    || fields.len() < 2
                    || fields.len() > 3
                    || !identifier(&fields[1])
                {
                    return None;
                }
                let value = fields.get(2).map(String::as_str).unwrap_or("1");
                if project
                    .macros
                    .insert(fields[1].clone(), value.to_owned())
                    .is_some()
                {
                    return None;
                }
            }
            "initial" if project.version == 2 => {
                if fields.len() != 3 || !identifier(&fields[1]) {
                    return None;
                }
                if project
                    .initial_values
                    .insert(fields[1].clone(), fields[2].clone())
                    .is_some()
                {
                    return None;
                }
            }
            "initial_reset" if project.version == 2 => {
                if fields.len() != 3 || !identifier(&fields[1]) {
                    return None;
                }
                let active_high = match fields[2].as_str() {
                    "active_high" => true,
                    "active_low" => false,
                    _ => return None,
                };
                if project
                    .initial_resets
                    .insert(fields[1].clone(), active_high)
                    .is_some()
                {
                    return None;
                }
            }
            "input_domain" if project.version == 2 => {
                if fields.len() != 3 || !identifier(&fields[1]) || !identifier(&fields[2]) {
                    return None;
                }
                if project
                    .input_domains
                    .insert(fields[1].clone(), fields[2].clone())
                    .is_some()
                {
                    return None;
                }
            }
            "option" => {
                if project.version != 2
                    || trimmed.contains('"')
                    || fields.len() != 3
                    || !options_seen.insert(fields[1].clone())
                {
                    return None;
                }
                match fields[1].as_str() {
                    "profile" => project.profile.clone_from(&fields[2]),
                    "engine"
                        if matches!(fields[2].as_str(), "bmc" | "induction" | "pdr" | "auto") => {}
                    "depth" if fields[2].parse::<u64>().is_ok_and(|depth| depth <= 10_000) => {}
                    "property"
                        if !fields[2].is_empty()
                            && fields[2].bytes().all(|byte| (0x21..=0x7e).contains(&byte)) => {}
                    _ => return None,
                }
            }
            // The current slice deliberately falls back for filelists, include
            // directories, external roots, startup-reset directives and all
            // profile names whose syntax/semantics are not yet ported.
            _ => return None,
        }
    }

    if !header_seen || !top_seen || project.sources.is_empty() {
        return None;
    }
    Some(project)
}

fn read_project_source(root: &Path, listed: &str) -> Option<SourceFile> {
    let physical = source_identity(root, listed)?;
    let size = fs::metadata(&physical).ok()?.len();
    if size > MAX_SOURCE_BYTES {
        return None;
    }
    let contents = fs::read(&physical).ok()?;
    let relative = physical.strip_prefix(root).ok()?.to_str()?;
    let path = relative.replace('\\', "/");
    let digest = sha256_hex(&contents).ok()?;
    Some(SourceFile {
        path,
        contents,
        digest,
    })
}

fn source_identity(root: &Path, listed: &str) -> Option<PathBuf> {
    let requested = Path::new(listed);
    if requested.is_absolute()
        || requested
            .components()
            .any(|component| matches!(component, Component::Prefix(_)))
    {
        return None;
    }
    let physical = fs::canonicalize(root.join(requested)).ok()?;
    physical.starts_with(root).then_some(physical)
}

fn parse_sources(project: &Project) -> Option<()> {
    if project.profile != DEFAULT_PROFILE || !project.input_domains.is_empty() {
        return None;
    }
    let mut preprocessor = if project.version == 2 {
        Some(Preprocessor::new(&project.macros).ok()?)
    } else {
        None
    };
    for source in &project.sources {
        let tokens = match preprocessor.as_mut() {
            Some(processor) => processor
                .tokenize_unit(&source.contents, &source.path)
                .ok()?,
            None => tokenize(&source.contents, &source.path).ok()?,
        };
        if tokens.iter().any(|token| {
            matches!(
                token.text.as_slice(),
                b"package" | b"interface" | b"program" | b"checker" | b"bind"
            )
        }) {
            return None;
        }
        let modules = parse_module_bodies(&tokens, SyntaxProfile::Released).ok()?;
        if modules.is_empty() {
            return None;
        }
    }
    Some(())
}

fn parse_project_sources(project: &Project) -> Option<Vec<ParsedSource>> {
    if project.profile != DEFAULT_PROFILE || !project.input_domains.is_empty() {
        return None;
    }
    let mut preprocessor = if project.version == 2 {
        Some(Preprocessor::new(&project.macros).ok()?)
    } else {
        None
    };
    let mut parsed_sources = Vec::with_capacity(project.sources.len());
    for source in &project.sources {
        let tokens = match preprocessor.as_mut() {
            Some(processor) => processor
                .tokenize_unit(&source.contents, &source.path)
                .ok()?,
            None => tokenize(&source.contents, &source.path).ok()?,
        };
        if tokens.iter().any(|token| {
            matches!(
                token.text.as_slice(),
                b"package" | b"interface" | b"program" | b"checker" | b"bind"
            )
        }) {
            return None;
        }
        let modules = parse_module_bodies(&tokens, SyntaxProfile::Released).ok()?;
        if modules.is_empty() {
            return None;
        }
        parsed_sources.push(ParsedSource { tokens, modules });
    }
    Some(parsed_sources)
}

fn v2_source_path_is_quoted(line: &str) -> bool {
    let Some((directive, rest)) = line.trim_start().split_once(char::is_whitespace) else {
        return false;
    };
    if directive != "source" {
        return false;
    }
    let Some((language, path)) = rest.trim_start().split_once(char::is_whitespace) else {
        return false;
    };
    language == "systemverilog" && path.trim_start().starts_with('"')
}

fn canonical_source_digest(project: &Project) -> Option<String> {
    let mut input = String::from("Q3A_INPUT_ID 1\n");
    append_field(&mut input, 'P', &project.profile);
    append_field(&mut input, 'T', &project.top);
    for (signal, active_high) in &project.initial_resets {
        append_binding(
            &mut input,
            'R',
            signal,
            if *active_high {
                "active_high"
            } else {
                "active_low"
            },
        );
    }
    for (signal, value) in &project.initial_values {
        append_binding(&mut input, 'J', signal, value);
    }
    for (signal, clock) in &project.input_domains {
        append_binding(&mut input, 'C', signal, clock);
    }
    for (name, value) in &project.parameters {
        append_binding(&mut input, 'A', name, value);
    }
    for (name, value) in &project.macros {
        append_binding(&mut input, 'D', name, value);
    }
    for source in &project.sources {
        input.push_str("S\n");
        append_field(&mut input, 'F', &source.path);
        append_field(&mut input, 'H', &source.digest);
    }
    sha256_hex(input.as_bytes()).ok()
}

fn append_field(input: &mut String, tag: char, value: &str) {
    input.push(tag);
    input.push_str(&value.len().to_string());
    input.push(':');
    input.push_str(value);
    input.push('\n');
}

fn append_binding(input: &mut String, tag: char, name: &str, value: &str) {
    input.push(tag);
    input.push('\n');
    append_field(input, 'N', name);
    append_field(input, 'V', value);
}

fn split_manifest_line(line: &str) -> Option<Vec<String>> {
    let mut result = Vec::new();
    let mut token = String::new();
    let mut quoted = false;
    let mut escaped = false;
    for character in line.chars() {
        if escaped {
            if character != '"' && character != '\\' {
                token.push('\\');
            }
            token.push(character);
            escaped = false;
        } else if quoted && character == '\\' {
            escaped = true;
        } else if character == '"' {
            quoted = !quoted;
        } else if character.is_whitespace() && !quoted {
            if !token.is_empty() {
                result.push(std::mem::take(&mut token));
            }
        } else {
            token.push(character);
        }
    }
    if quoted || escaped {
        return None;
    }
    if !token.is_empty() {
        result.push(token);
    }
    Some(result)
}

fn identifier(value: &str) -> bool {
    let mut bytes = value.bytes();
    bytes
        .next()
        .is_some_and(|byte| byte.is_ascii_alphabetic() || byte == b'_')
        && bytes.all(|byte| byte.is_ascii_alphanumeric() || byte == b'_' || byte == b'$')
}

fn json_string(value: &str) -> String {
    let mut output = String::with_capacity(value.len() + 2);
    output.push('"');
    for character in value.chars() {
        match character {
            '"' => output.push_str("\\\""),
            '\\' => output.push_str("\\\\"),
            '\n' => output.push_str("\\n"),
            '\r' => output.push_str("\\r"),
            '\t' => output.push_str("\\t"),
            character if character < ' ' => {
                output.push_str(&format!("\\u{:04x}", character as u32));
            }
            character => output.push(character),
        }
    }
    output.push('"');
    output
}

#[cfg(test)]
mod tests {
    use super::{inspect_project_json, inspect_properties_json, split_manifest_line};
    use std::path::PathBuf;

    #[test]
    fn project_json_matches_the_frozen_cpp_parse_fixture() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("../../q3aformal/prototype/pdr-pipeline.q3a");
        let report = inspect_project_json(&manifest).expect("fixture is in the supported subset");
        assert_eq!(
            report,
            "{\"schema_version\":1,\"exit_code\":0,\"status\":\"PARSED\",\"profile\":\"Q3A-P0-R0.9.1\",\"top\":\"pdr_example\",\"source_set_sha256\":\"19c48dfd4ca83d006317d0b72e90971921ae345bf7c9f13344710a66a7059142\",\"source_count\":1}\n"
        );
    }

    #[test]
    fn manifest_tokenizer_preserves_quoted_space_and_escaped_quote() {
        assert_eq!(
            split_manifest_line("source systemverilog \"rtl/a b\\\"c.sv\"").unwrap(),
            ["source", "systemverilog", "rtl/a b\"c.sv"]
        );
        assert!(split_manifest_line("source systemverilog \"rtl/a.sv").is_none());
    }

    #[test]
    fn direct_signal_property_inventory_has_stable_json_and_source_locations() {
        let manifest =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/direct-properties.q3a");
        let report = inspect_properties_json(&manifest)
            .expect("direct scalar properties are in the native inventory subset");
        assert!(report.starts_with(
            "{\"schema_version\":1,\"status\":\"PROPERTIES\",\"exit_code\":0,\"source_set_sha256\":\""
        ));
        assert!(report.contains(
            "{\"name\":\"p_req\",\"kind\":\"assert\",\"clock\":\"clk\",\"edge\":\"posedge\",\"source\":{\"file\":\"direct-properties.sv\",\"line\":2,\"column\":1},\"signals\":{\"rtl\":[\"clk\",\"req\"],\"model\":[\"clk\",\"req\"]}}"
        ));
        assert!(report.contains(
            "{\"name\":\"p_ack\",\"kind\":\"assume\",\"clock\":\"clk\",\"edge\":\"posedge\",\"source\":{\"file\":\"direct-properties.sv\",\"line\":3,\"column\":1},\"signals\":{\"rtl\":[\"ack\",\"clk\"],\"model\":[\"ack\",\"clk\"]}}"
        ));
        assert!(report.contains(
            "{\"name\":\"p_valid\",\"kind\":\"cover\",\"clock\":\"clk\",\"edge\":\"posedge\",\"source\":{\"file\":\"direct-properties.sv\",\"line\":4,\"column\":1},\"signals\":{\"rtl\":[\"ack\",\"clk\",\"req\"],\"model\":[\"ack\",\"clk\",\"req\"]}}"
        ));
        assert!(report.ends_with("]}\n"));
    }

    #[test]
    fn simple_past_property_inventory_matches_the_frozen_cpp_fixture() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("../../q3aformal/prototype/pdr-pipeline.q3a");
        let report = inspect_properties_json(&manifest)
            .expect("single-signal bounded $past properties are in the native subset");
        let expected =
            include_str!("../../app-cases/properties-pdr-pipeline.stdout").replace("\r\n", "\n");
        assert_eq!(report, expected);
    }

    #[test]
    fn reference_rejected_falling_edge_properties_stay_on_fallback_path() {
        use std::time::{SystemTime, UNIX_EPOCH};

        let fixture =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/direct-properties.sv");
        let source = std::fs::read_to_string(fixture)
            .unwrap()
            .replace("posedge", "negedge");
        let root = std::env::temp_dir().join(format!(
            "q3a-properties-fallback-{}-{}",
            std::process::id(),
            SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        std::fs::create_dir(&root).unwrap();
        std::fs::write(
            root.join("project.q3a"),
            "Q3AFORMAL_PROJECT 1\ntop direct_properties\nsource direct-properties.sv\n",
        )
        .unwrap();
        std::fs::write(root.join("direct-properties.sv"), source).unwrap();

        assert!(inspect_properties_json(&root.join("project.q3a")).is_none());
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn vector_valued_property_expressions_stay_on_fallback_path() {
        use std::time::{SystemTime, UNIX_EPOCH};

        let fixture =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/direct-properties.sv");
        let source = std::fs::read_to_string(fixture)
            .unwrap()
            .replace("input logic req", "input logic [1:0] req");
        let root = std::env::temp_dir().join(format!(
            "q3a-properties-width-fallback-{}-{}",
            std::process::id(),
            SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        std::fs::create_dir(&root).unwrap();
        std::fs::write(
            root.join("project.q3a"),
            "Q3AFORMAL_PROJECT 1\ntop direct_properties\nsource direct-properties.sv\n",
        )
        .unwrap();
        std::fs::write(root.join("direct-properties.sv"), source).unwrap();

        assert!(inspect_properties_json(&root.join("project.q3a")).is_none());
        std::fs::remove_dir_all(root).unwrap();
    }
}
