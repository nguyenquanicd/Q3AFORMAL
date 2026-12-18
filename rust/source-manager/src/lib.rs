#![forbid(unsafe_code)]

//! Initial Rust project-input path for manifests that fit the currently ported frontend.
//!
//! Unsupported manifest directives and RTL constructs return `None`; the product
//! front door can then delegate them to the frozen C++ reference without pretending
//! that the Rust parser accepted them.

mod filelist;
mod startup_reset;

use q3aformal_four_state::PackedValue;
use q3aformal_frontend::{
    CaseKindSyntax, ExpressionSpan, Include, MacroExpansion, MacroUse, PackedRangeSyntax,
    PackedTypeSyntax, ParsedModuleSyntax, PortDirection, Preprocessor, ProcessKindSyntax,
    PropertyKindSyntax, ScalarType, SignalStorageSyntax, StatementSyntax, SyntaxProfile, Token,
    TokenKind, TypeAliasSyntax, parse_module_bodies, tokenize,
};
use q3aformal_model::{
    PackedMember, PackedMembers, SourceLocation, TIRConstant, TIREquation, TIRHistoryGuard,
    TIRInitialValue, TIRModule, TIRProperty, TIRSequence, TIRSequenceAutomaton, TIRSequenceTerm,
    TIRSequenceTransition, TIRSignal, TypedExpression, serialize_tir,
};
use q3aformal_sat::sha256_hex;
use std::cell::RefCell;
use std::collections::{BTreeMap, HashMap, HashSet, VecDeque};
use std::fs;
use std::path::{Component, Path, PathBuf};
use std::rc::Rc;
use std::sync::Arc;
use std::sync::atomic::{AtomicU64, Ordering};

const DEFAULT_PROFILE: &str = "Q3A-P0-R0.9.1";
const EXPANDED_PROFILE: &str = "Q3A-P0-R0.10";
const FOUR_STATE_PROFILE: &str = "Q3A-FOUR-STATE-DEVELOPMENT";
const MAX_MANIFEST_BYTES: u64 = 4 * 1024 * 1024;
const MAX_SOURCE_BYTES: u64 = 64 * 1024 * 1024;

#[derive(Clone, Debug)]
struct SourceFile {
    path: String,
    contents: Arc<[u8]>,
    digest: String,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct SnapshotFile {
    pub relative_path: String,
    pub contents: Arc<[u8]>,
    pub sha256: String,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ProjectSourceSnapshot {
    pub manifest: SnapshotFile,
    pub profile_id: String,
    pub source_set_sha256: String,
    pub top_module: String,
    pub manifest_version: u8,
    pub proof_defaults: ProjectProofDefaults,
    pub parameters: BTreeMap<String, String>,
    pub macros: BTreeMap<String, String>,
    pub include_dirs: Vec<String>,
    pub external_source_root_count: usize,
    pub sources: Vec<SnapshotFile>,
    pub headers: Vec<SnapshotFile>,
    pub filelists: Vec<SnapshotFile>,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct ProjectProofDefaults {
    pub engine: Option<String>,
    pub property: Option<String>,
    pub depth: Option<u64>,
}

struct ParsedSource {
    tokens: Vec<Token>,
    modules: Vec<ParsedModuleSyntax>,
    expansions: Vec<MacroExpansion>,
}

#[derive(Default)]
struct Project {
    root: PathBuf,
    manifest_contents: Arc<[u8]>,
    manifest_sha256: String,
    source_roots: Vec<SourceRoot>,
    version: u8,
    proof_defaults: ProjectProofDefaults,
    profile: String,
    top: String,
    parameters: BTreeMap<String, String>,
    macros: BTreeMap<String, String>,
    initial_resets: BTreeMap<String, bool>,
    initial_values: BTreeMap<String, String>,
    startup_resets: BTreeMap<String, startup_reset::StartupReset>,
    input_domains: BTreeMap<String, String>,
    include_dirs: Vec<String>,
    sources: Vec<SourceFile>,
    headers: Vec<SourceFile>,
    filelists: Vec<filelist::FilelistSnapshot>,
    library_dirs: Vec<PathBuf>,
    library_extensions: Vec<String>,
}

#[derive(Clone, Debug)]
struct SourceRoot {
    physical: PathBuf,
    virtual_prefix: Option<String>,
}

/// Returns the exact successful JSON response for a project the Rust stage can
/// parse. `None` means the caller must use the reference implementation.
pub fn inspect_project_json(manifest_path: &Path) -> Option<String> {
    let mut project = load_simple_project(manifest_path)?;
    parse_sources(&mut project)?;
    let digest = canonical_source_digest(&project)?;
    Some(format!(
        "{{\"schema_version\":1,\"exit_code\":0,\"status\":\"PARSED\",\"profile\":{},\"top\":{},\"source_set_sha256\":{},\"source_count\":{}}}\n",
        json_string(&project.profile),
        json_string(&project.top),
        json_string(&digest),
        project.sources.len(),
    ))
}

/// Emits the successful human-readable product report for `--parse-project`
/// when all project units fit the Rust frontend subset.
pub fn inspect_project_report(manifest_path: &Path) -> Option<String> {
    let mut project = load_simple_project(manifest_path)?;
    if project.profile != DEFAULT_PROFILE || !project.library_dirs.is_empty() {
        return None;
    }
    let parsed = parse_project_sources_with_profile(&mut project, SyntaxProfile::Released)?;
    if parsed.len() != project.sources.len() {
        return None;
    }
    let source_hash = canonical_source_digest(&project)?;
    let mut output = format!(
        "Q3A_PARSE_PROJECT profile={} input_sha256={} sources={}\n",
        project.profile,
        source_hash,
        project.sources.len()
    );
    for (source, unit) in project.sources.iter().zip(&parsed) {
        append_syntax_report(&mut output, &source.path, &unit.tokens, &unit.modules)?;
    }
    Some(output)
}

/// Render the successful standalone parse report for complete module-only input.
pub fn inspect_source_report(name: &str, tokens: &[Token]) -> Option<String> {
    let modules = parse_module_bodies(tokens, SyntaxProfile::Released).ok()?;
    if modules.is_empty() {
        return None;
    }
    // The module scanner skips other top-level tokens. Verify that every
    // token belongs to a parsed module before claiming whole-file success.
    let mut cursor = 0;
    for module in &modules {
        let token = tokens.get(cursor)?;
        if token.kind != TokenKind::Identifier
            || token.text != b"module"
            || cursor != module.header.first_token
        {
            return None;
        }
        cursor = module.header.body_end?.checked_add(1)?;
    }
    if tokens.get(cursor)?.kind != TokenKind::End || cursor + 1 != tokens.len() {
        return None;
    }
    let mut output = String::new();
    append_syntax_report(&mut output, name, tokens, &modules)?;
    Some(output)
}

fn append_syntax_report(
    output: &mut String,
    name: &str,
    tokens: &[Token],
    modules: &[ParsedModuleSyntax],
) -> Option<()> {
    for (index, token) in tokens.iter().enumerate() {
        if matches!(
            token.text.as_slice(),
            b"generate" | b"endgenerate" | b"sequence" | b"endsequence" | b"endproperty"
        ) {
            return None;
        }
        if token.text == b"property"
            && !index.checked_sub(1).is_some_and(|previous| {
                matches!(
                    tokens[previous].text.as_slice(),
                    b"assert" | b"assume" | b"cover"
                )
            })
        {
            return None;
        }
    }
    output.push_str("Q3A_SYNTAX_OK ");
    output.push_str(&quote_report_name(name));
    output.push_str(" modules=");
    output.push_str(&modules.len().to_string());
    output.push('\n');
    for module in modules {
        output.push_str("module ");
        output.push_str(&module.header.name);
        output.push(' ');
        output.push_str(&module.header.location.line.to_string());
        output.push(':');
        output.push_str(&module.header.location.column.to_string());
        output.push_str(" continuous_assignments=");
        output.push_str(&module.body.continuous_assignments.len().to_string());
        output.push_str(" processes=");
        output.push_str(&module.body.processes.len().to_string());
        output.push_str(" property_declarations=0 property_checks=");
        output.push_str(&module.body.properties.len().to_string());
        output.push_str(" generate_items=0\n");
    }
    Some(())
}

/// Emits the successful product JSON response for `--preprocess-project` when
/// every source unit fits the Rust project parser/preprocessor subset.
/// Unsupported sources return `None` so the front door can preserve the C++
/// reference behavior.
pub fn preprocess_project_json(manifest_path: &Path) -> Option<String> {
    let mut project = load_simple_project(manifest_path)?;
    if !project.library_dirs.is_empty() {
        return None;
    }
    let syntax_profile = match project.profile.as_str() {
        DEFAULT_PROFILE => SyntaxProfile::Released,
        EXPANDED_PROFILE => SyntaxProfile::ExpandedReleased,
        _ => return None,
    };
    let parsed = parse_project_sources_with_profile(&mut project, syntax_profile)?;
    if parsed.len() != project.sources.len() {
        return None;
    }
    let source_hash = canonical_source_digest(&project)?;
    let mut output = format!(
        "{{\"schema_version\":1,\"source_set_sha256\":{},\"units\":[",
        json_string(&source_hash)
    );
    for (index, (source, unit)) in project.sources.iter().zip(&parsed).enumerate() {
        if index != 0 {
            output.push(',');
        }
        output.push_str("{\"path\":");
        output.push_str(&json_string(&source.path));
        output.push_str(",\"tokens\":[");
        for (token_index, token) in unit.tokens.iter().enumerate() {
            if token_index != 0 {
                output.push(',');
            }
            let text = std::str::from_utf8(&token.text).ok()?;
            output.push_str("{\"kind\":");
            output.push_str(&json_string(token.kind.name()));
            output.push_str(",\"text\":");
            output.push_str(&json_string(text));
            output.push_str(",\"leading_space\":");
            output.push_str(&token.leading_space.to_string());
            output.push_str(",\"location\":");
            append_location_json(&mut output, &token.location);
            output.push('}');
        }
        output.push_str("],\"expansions\":[");
        for (expansion_index, expansion) in unit.expansions.iter().enumerate() {
            if expansion_index != 0 {
                output.push(',');
            }
            output.push_str("{\"use\":");
            output.push_str(&json_string(match expansion.use_kind {
                MacroUse::IncludeOperand => "include_operand",
                MacroUse::SourceTokens => "source_tokens",
            }));
            output.push_str(",\"invocation\":");
            append_location_json(&mut output, &expansion.invocation);
            output.push_str(",\"output_begin\":");
            output.push_str(&expansion.output_begin.to_string());
            output.push_str(",\"output_end\":");
            output.push_str(&expansion.output_end.to_string());
            output.push_str(",\"steps\":[");
            for (step_index, step) in expansion.steps.iter().enumerate() {
                if step_index != 0 {
                    output.push(',');
                }
                let name = std::str::from_utf8(&step.name).ok()?;
                output.push_str("{\"name\":");
                output.push_str(&json_string(name));
                output.push_str(",\"definition\":");
                append_location_json(&mut output, &step.definition);
                output.push('}');
            }
            output.push_str("]}");
        }
        output.push_str("]}");
    }
    output.push_str("]}\n");
    Some(output)
}

/// Elaborate a project only when the current Rust lowerer can construct a complete
/// T-IR model for its supported single-module subset. Unsupported projects remain
/// on the reference path rather than being reported as elaborated from parsing alone.
pub fn inspect_elaborated_project_json(manifest_path: &Path) -> Option<String> {
    lower_bmc_project_model(manifest_path)?;
    let output = inspect_project_json(manifest_path)?;
    Some(output.replace("\"status\":\"PARSED\"", "\"status\":\"ELABORATED\""))
}

/// Emits the successful human-readable report for the currently supported
/// simple-module `--elaborate-project` subset. More complex headers retain the
/// reference implementation so the Rust report never omits elaborated data.
pub fn inspect_elaborated_project_report(manifest_path: &Path) -> Option<String> {
    let model = lower_bmc_project_model(manifest_path)?;
    let mut project = load_simple_project(manifest_path)?;
    if project.profile != DEFAULT_PROFILE
        || !project.parameters.is_empty()
        || !project.library_dirs.is_empty()
    {
        return None;
    }
    let parsed = parse_project_sources_with_profile(&mut project, SyntaxProfile::Released)?;
    if parsed.len() != project.sources.len() {
        return None;
    }
    let mut top = None;
    let mut module_count = 0usize;
    for unit in &parsed {
        for module in &unit.modules {
            module_count += 1;
            if module.header.name == project.top && top.replace(module).is_some() {
                return None;
            }
        }
    }
    if module_count != 1 {
        return None;
    }
    let top = top?;
    if !top.header.parameters.is_empty()
        || !top.body.localparams.is_empty()
        || !top.body.instances.is_empty()
    {
        return None;
    }
    let widths: HashMap<_, _> = model
        .signals
        .iter()
        .map(|signal| (signal.name.as_str(), signal.width))
        .collect();
    let type_name = |scalar_type: Option<ScalarType>| match scalar_type? {
        ScalarType::Logic => Some("logic"),
        ScalarType::Bit => Some("bit"),
        ScalarType::Integer => None,
    };
    let mut declarations = String::new();
    for port in &top.header.ports {
        let direction = match port.direction? {
            PortDirection::Input => "input",
            PortDirection::Output => "output",
            PortDirection::Inout => "inout",
        };
        if !port.unpacked_ranges.is_empty()
            || port.type_name.is_some()
            || port.default_value.is_some()
        {
            return None;
        }
        declarations.push_str(&format!(
            "port {direction} {} width={} type={} signed={}\n",
            port.name,
            widths.get(port.name.as_str())?,
            type_name(port.scalar_type)?,
            u8::from(port.is_signed),
        ));
    }
    for signal in &top.body.signals {
        if !signal.unpacked_ranges.is_empty() || signal.type_name.is_some() {
            return None;
        }
        declarations.push_str(&format!(
            "signal {} width={} type={} signed={}\n",
            signal.name,
            widths.get(signal.name.as_str())?,
            type_name(signal.scalar_type)?,
            u8::from(signal.is_signed),
        ));
    }
    let source_hash = canonical_source_digest(&project)?;
    Some(format!(
        "Q3A_ELABORATED 1\nprofile {}\ninput_sha256 {}\ntop {}\n{declarations}",
        project.profile, source_hash, project.top
    ))
}

fn simple_packed_shape(
    packed_ranges: &[PackedRangeSyntax],
    unpacked_ranges: &[PackedRangeSyntax],
    tokens: &[Token],
) -> Option<(u64, Option<i64>, Option<i64>)> {
    simple_packed_shape_with_parameters(packed_ranges, unpacked_ranges, tokens, &HashMap::new())
}

fn simple_packed_shape_with_parameters(
    packed_ranges: &[PackedRangeSyntax],
    unpacked_ranges: &[PackedRangeSyntax],
    tokens: &[Token],
    parameters: &HashMap<String, i64>,
) -> Option<(u64, Option<i64>, Option<i64>)> {
    if !unpacked_ranges.is_empty() {
        return None;
    }
    let Some(range) = packed_ranges.first() else {
        return packed_ranges.is_empty().then_some((1, None, None));
    };
    if packed_ranges.len() != 1 {
        return None;
    }
    let left = simple_decimal_index(range.left, tokens, parameters)?;
    let right = simple_decimal_index(range.right, tokens, parameters)?;
    let width = (i128::from(left) - i128::from(right)).unsigned_abs() + 1;
    if width > 64 {
        return None;
    }
    Some((u64::try_from(width).ok()?, Some(left), Some(right)))
}

#[derive(Clone, Debug)]
struct PackedTypeLayout {
    width: u64,
    left: Option<i64>,
    right: Option<i64>,
    enum_type: Option<String>,
    packed_members: PackedMembers,
}

struct ResolvedPackedAliases {
    layouts: HashMap<String, PackedTypeLayout>,
    enum_values: HashMap<String, i64>,
    product_enum_constants: Vec<TIRConstant>,
}

/// Resolve module-local packed aliases whose layouts fit the bounded RTL subset.
fn resolve_local_packed_aliases(
    aliases: &[TypeAliasSyntax],
    tokens: &[Token],
    parameters: &HashMap<String, i64>,
    allow_experimental_types: bool,
    allow_product_aggregates: bool,
) -> Option<ResolvedPackedAliases> {
    let mut layouts = HashMap::<String, PackedTypeLayout>::with_capacity(aliases.len());
    let mut enum_values = HashMap::<String, i64>::new();
    let mut product_enum_constants = Vec::new();
    for alias in aliases {
        let ty: &PackedTypeSyntax = &alias.packed_type;
        if ty.is_signed || ty.is_union || ty.is_enum && ty.is_struct {
            return None;
        }
        let layout = if ty.is_enum {
            if !(allow_experimental_types || allow_product_aggregates)
                || ty.type_name.is_some()
                || !matches!(ty.scalar_type, Some(ScalarType::Logic | ScalarType::Bit))
                || ty.enum_members.is_empty()
            {
                return None;
            }
            let (width, left, right) =
                simple_packed_shape_with_parameters(&ty.packed_ranges, &[], tokens, parameters)?;
            if !(1..=32).contains(&width) {
                return None;
            }
            if !allow_experimental_types
                && (left != Some(i64::try_from(width).ok()? - 1) || right != Some(0))
            {
                return None;
            }
            let largest_value =
                (1_u64.checked_shl(u32::try_from(width).ok()?)? - 1).min(i32::MAX as u64) as i64;
            let mut next_value = 0_i64;
            for member in &ty.enum_members {
                let value = if let Some(explicit_value) = member.explicit_value {
                    if !allow_experimental_types {
                        return None;
                    }
                    let mut visible_constants = parameters.clone();
                    for (name, value) in &enum_values {
                        if visible_constants.insert(name.clone(), *value).is_some() {
                            return None;
                        }
                    }
                    evaluate_parameter_initializer(explicit_value, tokens, &visible_constants)?
                } else {
                    next_value
                };
                if !(0..=largest_value).contains(&value)
                    || enum_values.insert(member.name.clone(), value).is_some()
                {
                    return None;
                }
                if !allow_experimental_types {
                    product_enum_constants.push(TIRConstant {
                        name: member.name.clone(),
                        kind: "localparam".to_owned(),
                        value,
                        width,
                        location: member.location.clone(),
                        enum_type: Some(alias.name.clone()),
                        ..TIRConstant::default()
                    });
                }
                next_value = value.checked_add(1)?;
            }
            PackedTypeLayout {
                width,
                left,
                right,
                enum_type: Some(alias.name.clone()),
                packed_members: PackedMembers::new(),
            }
        } else if ty.is_struct {
            if !(allow_experimental_types || allow_product_aggregates)
                || ty.type_name.is_some()
                || ty.scalar_type != Some(ScalarType::Logic)
                || !ty.packed_ranges.is_empty()
                || ty.fields.is_empty()
            {
                return None;
            }
            let mut fields = Vec::with_capacity(ty.fields.len());
            let mut total_width = 0_u64;
            let mut field_names = HashSet::with_capacity(ty.fields.len());
            for field in &ty.fields {
                let field_type = &field.packed_type;
                if field_type.is_signed
                    || field_type.is_union
                    || field_type.is_struct
                    || !field_names.insert(field.name.clone())
                {
                    return None;
                }
                let field_layout = if let Some(type_name) = &field_type.type_name {
                    if !allow_experimental_types
                        || field_type.scalar_type.is_some()
                        || !field_type.packed_ranges.is_empty()
                        || field_type.is_enum
                        || field_type.is_struct
                        || field_type.is_union
                        || !field_type.fields.is_empty()
                    {
                        return None;
                    }
                    layouts.get(type_name)?.clone()
                } else if matches!(
                    field_type.scalar_type,
                    Some(ScalarType::Logic | ScalarType::Bit)
                ) && !field_type.is_enum
                    && field_type.fields.is_empty()
                {
                    let (width, left, right) = simple_packed_shape_with_parameters(
                        &field_type.packed_ranges,
                        &[],
                        tokens,
                        parameters,
                    )?;
                    PackedTypeLayout {
                        width,
                        left,
                        right,
                        enum_type: None,
                        packed_members: PackedMembers::new(),
                    }
                } else {
                    return None;
                };
                if !field_layout.packed_members.is_empty()
                    || !(1..=64).contains(&field_layout.width)
                    || (!allow_experimental_types
                        && field_layout.left.is_some_and(|left| {
                            left != field_layout.width as i64 - 1 || field_layout.right != Some(0)
                        }))
                {
                    return None;
                }
                total_width = total_width.checked_add(field_layout.width)?;
                if total_width > 64 {
                    return None;
                }
                fields.push((field.name.clone(), field_layout));
            }
            let mut offset = total_width;
            let mut packed_members = PackedMembers::new();
            for (name, field_layout) in fields {
                offset = offset.checked_sub(field_layout.width)?;
                if packed_members
                    .insert(
                        name,
                        PackedMember {
                            offset,
                            width: field_layout.width,
                            is_signed: false,
                            bounds: None,
                            dimensions: Vec::new(),
                            enum_type: field_layout.enum_type,
                            union_member: false,
                        },
                    )
                    .is_some()
                {
                    return None;
                }
            }
            PackedTypeLayout {
                width: total_width,
                left: Some(i64::try_from(total_width.checked_sub(1)?).ok()?),
                right: Some(0),
                enum_type: None,
                packed_members,
            }
        } else if let Some(type_name) = &ty.type_name {
            if ty.scalar_type.is_some()
                || !ty.packed_ranges.is_empty()
                || ty.is_enum
                || !ty.fields.is_empty()
            {
                return None;
            }
            let layout = layouts.get(type_name)?;
            if !allow_experimental_types && !layout.packed_members.is_empty() {
                return None;
            }
            layout.clone()
        } else if matches!(ty.scalar_type, Some(ScalarType::Logic | ScalarType::Bit))
            && ty.fields.is_empty()
        {
            let (width, left, right) =
                simple_packed_shape_with_parameters(&ty.packed_ranges, &[], tokens, parameters)?;
            PackedTypeLayout {
                width,
                left,
                right,
                enum_type: None,
                packed_members: PackedMembers::new(),
            }
        } else {
            return None;
        };
        if layouts.insert(alias.name.clone(), layout).is_some() {
            return None;
        }
    }
    Some(ResolvedPackedAliases {
        layouts,
        enum_values,
        product_enum_constants,
    })
}

fn simple_decimal_index(
    span: ExpressionSpan,
    tokens: &[Token],
    parameters: &HashMap<String, i64>,
) -> Option<i64> {
    let mut parser = ConstantExpressionParser {
        tokens,
        index: span.first_token,
        end: span.after_last_token,
        parameters,
    };
    let value = parser.parse_binary(0)?;
    (parser.index == parser.end && i32::try_from(value).is_ok()).then_some(value)
}

/// Evaluate only bounded, two-state integer constant expressions. Restricting
/// intermediates to signed 32-bit values avoids silently changing common
/// SystemVerilog `int`/unsized-decimal arithmetic on overflow.
struct ConstantExpressionParser<'a> {
    tokens: &'a [Token],
    index: usize,
    end: usize,
    parameters: &'a HashMap<String, i64>,
}

impl ConstantExpressionParser<'_> {
    fn parse_binary(&mut self, minimum_precedence: u8) -> Option<i64> {
        let mut left = self.parse_unary()?;
        loop {
            let token = self.tokens.get(self.index)?;
            let precedence = match token.text.as_slice() {
                b"||" => 1,
                b"&&" => 2,
                b"|" => 3,
                b"^" => 4,
                b"&" => 5,
                b"==" | b"!=" => 6,
                b"<" | b"<=" | b">" | b">=" => 7,
                b"<<" | b">>" => 8,
                b"+" | b"-" => 9,
                b"*" | b"/" | b"%" => 10,
                _ => break,
            };
            if precedence < minimum_precedence {
                break;
            }
            let operator = token.text.as_slice();
            self.index += 1;
            let right = self.parse_binary(precedence + 1)?;
            left = match operator {
                b"||" => i64::from(left != 0 || right != 0),
                b"&&" => i64::from(left != 0 && right != 0),
                b"|" => left | right,
                b"^" => left ^ right,
                b"&" => left & right,
                b"==" => i64::from(left == right),
                b"!=" => i64::from(left != right),
                b"<" => i64::from(left < right),
                b"<=" => i64::from(left <= right),
                b">" => i64::from(left > right),
                b">=" => i64::from(left >= right),
                b"<<" => left.checked_shl(u32::try_from(right).ok()?)?,
                b">>" => left.checked_shr(u32::try_from(right).ok()?)?,
                b"+" => left.checked_add(right)?,
                b"-" => left.checked_sub(right)?,
                b"*" => left.checked_mul(right)?,
                b"/" => left.checked_div(right)?,
                b"%" => left.checked_rem(right)?,
                _ => return None,
            };
            if i32::try_from(left).is_err() {
                return None;
            }
        }
        Some(left)
    }

    fn parse_unary(&mut self) -> Option<i64> {
        let operator = self.tokens.get(self.index)?.text.as_slice();
        if matches!(operator, b"+" | b"-" | b"!" | b"~") {
            self.index += 1;
            let operand = self.parse_unary()?;
            let value = match operator {
                b"+" => operand,
                b"-" => operand.checked_neg()?,
                b"!" => i64::from(operand == 0),
                b"~" => !operand,
                _ => return None,
            };
            return i32::try_from(value).ok().map(i64::from);
        }
        self.parse_primary()
    }

    fn parse_primary(&mut self) -> Option<i64> {
        let token = self.tokens.get(self.index)?;
        if token.text == b"(" {
            self.index += 1;
            let value = self.parse_binary(0)?;
            if self.tokens.get(self.index)?.text != b")" || self.index >= self.end {
                return None;
            }
            self.index += 1;
            return Some(value);
        }
        if token.text == b"$clog2" {
            self.index += 1;
            if self.tokens.get(self.index)?.text != b"(" {
                return None;
            }
            self.index += 1;
            let argument = self.parse_binary(0)?;
            if self.tokens.get(self.index)?.text != b")" || self.index >= self.end {
                return None;
            }
            self.index += 1;
            if argument <= 1 {
                return Some(0);
            }
            let value = u32::try_from(argument - 1).ok()?.ilog2() + 1;
            return Some(i64::from(value));
        }
        self.index += 1;
        if token.kind == TokenKind::Number {
            let text = std::str::from_utf8(&token.text).ok()?;
            return parse_constant_integer_literal(text);
        }
        if token.kind == TokenKind::Identifier {
            let name = std::str::from_utf8(&token.text).ok()?;
            return self.parameters.get(name).copied();
        }
        None
    }
}

fn parse_constant_integer_literal(text: &str) -> Option<i64> {
    let text = text.replace('_', "");
    let Some(apostrophe) = text.find('\'') else {
        return i32::try_from(text.parse::<i64>().ok()?).ok().map(i64::from);
    };
    let width = text[..apostrophe].parse::<u32>().ok()?;
    if !(1..=32).contains(&width) {
        return None;
    }
    let mut based = text.get(apostrophe + 1..)?;
    let is_signed = based.starts_with(['s', 'S']);
    if is_signed {
        based = based.get(1..)?;
    }
    let radix = match based.as_bytes().first()?.to_ascii_lowercase() {
        b'b' => 2,
        b'o' => 8,
        b'd' => 10,
        b'h' => 16,
        _ => return None,
    };
    let digits = based.get(1..)?;
    if digits.is_empty()
        || digits
            .bytes()
            .any(|digit| matches!(digit, b'x' | b'X' | b'z' | b'Z' | b'?'))
    {
        return None;
    }
    let value = PackedValue::parse_unsigned(width as usize, digits, radix)
        .ok()?
        .to_uint64()
        .ok()?;
    let sign_bit = 1_u64.checked_shl(width - 1)?;
    if is_signed && value & sign_bit != 0 {
        let signed = if width == 32 {
            value as i32
        } else {
            (value | (!0_u64 << width)) as i64 as i32
        };
        Some(i64::from(signed))
    } else {
        i32::try_from(value).ok().map(i64::from)
    }
}

fn resolve_integer_parameters(
    header_parameters: &[q3aformal_frontend::ParameterHeaderSyntax],
    localparams: &[q3aformal_frontend::ParameterHeaderSyntax],
    overrides: &BTreeMap<String, String>,
    tokens: &[Token],
) -> Option<HashMap<String, i64>> {
    let mut values = HashMap::new();
    let mut overridable = HashSet::new();
    for parameter in header_parameters {
        if !parameter.is_localparam {
            overridable.insert(parameter.name.as_str());
        }
        resolve_one_integer_parameter(parameter, overrides, tokens, &mut values)?;
    }
    if overrides
        .keys()
        .any(|name| !overridable.contains(name.as_str()))
    {
        return None;
    }
    for parameter in localparams {
        resolve_one_integer_parameter(parameter, &BTreeMap::new(), tokens, &mut values)?;
    }
    Some(values)
}

fn resolve_one_integer_parameter(
    parameter: &q3aformal_frontend::ParameterHeaderSyntax,
    overrides: &BTreeMap<String, String>,
    tokens: &[Token],
    values: &mut HashMap<String, i64>,
) -> Option<()> {
    if parameter.type_name.is_some()
        || !parameter.unpacked_ranges.is_empty()
        || !parameter.packed_ranges.is_empty()
        || !matches!(parameter.scalar_type, None | Some(ScalarType::Integer))
        || values.contains_key(&parameter.name)
    {
        return None;
    }
    let value = if !parameter.is_localparam {
        if let Some(override_text) = overrides.get(&parameter.name) {
            evaluate_constant_text(override_text, values)?
        } else {
            evaluate_parameter_initializer(parameter.initializer?, tokens, values)?
        }
    } else {
        evaluate_parameter_initializer(parameter.initializer?, tokens, values)?
    };
    values.insert(
        parameter.name.clone(),
        i64::from(i32::try_from(value).ok()?),
    );
    Some(())
}

/// Restrict static expressions to signed decimal arithmetic and known integer parameters.
fn is_static_parameter_expression(tokens: &[Token], values: &HashMap<String, i64>) -> bool {
    tokens.iter().all(|token| {
        matches!(token.text.as_slice(), b"+" | b"-" | b"(" | b")")
            || token.kind == TokenKind::Number && token.text.iter().all(u8::is_ascii_digit)
            || token.kind == TokenKind::Identifier
                && std::str::from_utf8(&token.text).is_ok_and(|name| values.contains_key(name))
    })
}

/// Qualify signed integer dimensions without using them as runtime operands.
fn qualify_static_width_parameters(
    syntax: &ParsedModuleSyntax,
    tokens: &[Token],
    overrides: &BTreeMap<String, String>,
    values: &HashMap<String, i64>,
) -> Option<Vec<TIRConstant>> {
    let supported_expression = |span: ExpressionSpan| {
        is_static_parameter_expression(&tokens[span.first_token..span.after_last_token], values)
    };
    if overrides
        .values()
        .any(|value| value.is_empty() || !value.bytes().all(|byte| byte.is_ascii_digit()))
        || syntax
            .header
            .ports
            .iter()
            .flat_map(|port| &port.packed_ranges)
            .chain(
                syntax
                    .body
                    .signals
                    .iter()
                    .flat_map(|signal| &signal.packed_ranges),
            )
            .any(|range| !supported_expression(range.left) || !supported_expression(range.right))
    {
        return None;
    }
    syntax
        .header
        .parameters
        .iter()
        .chain(&syntax.body.localparams)
        .map(|parameter| {
            if parameter.scalar_type != Some(ScalarType::Integer)
                || !parameter.is_signed
                || !supported_expression(parameter.initializer?)
            {
                return None;
            }
            Some(TIRConstant {
                name: parameter.name.clone(),
                kind: if parameter.is_localparam {
                    "localparam"
                } else {
                    "parameter"
                }
                .to_owned(),
                value: *values.get(&parameter.name)?,
                width: 32,
                is_signed: true,
                location: parameter.location.clone(),
                ..TIRConstant::default()
            })
        })
        .collect()
}

fn evaluate_parameter_initializer(
    span: ExpressionSpan,
    tokens: &[Token],
    values: &HashMap<String, i64>,
) -> Option<i64> {
    let mut parser = ConstantExpressionParser {
        tokens,
        index: span.first_token,
        end: span.after_last_token,
        parameters: values,
    };
    let value = parser.parse_binary(0)?;
    (parser.index == parser.end && i32::try_from(value).is_ok()).then_some(value)
}

fn evaluate_constant_text(text: &str, values: &HashMap<String, i64>) -> Option<i64> {
    let tokens = tokenize(text.as_bytes(), "<manifest-parameter>").ok()?;
    let end = tokens.len().checked_sub(1)?;
    let mut parser = ConstantExpressionParser {
        tokens: &tokens,
        index: 0,
        end,
        parameters: values,
    };
    let value = parser.parse_binary(0)?;
    (parser.index == end && i32::try_from(value).is_ok()).then_some(value)
}

/// Lower the restricted single-module scalar and unsigned packed state/combinational subset and
/// direct clocked assertions to byte-compatible T-IR. Unsupported constructs
/// return `None` for C++ fallback.
pub fn lower_scalar_assignments_json(manifest_path: &Path) -> Option<String> {
    Some(serialize_tir(&lower_bounded_project_model(manifest_path)?))
}

/// Preserve in-memory signal declarations for consumers such as waveform export.
pub fn lower_bounded_project_model(manifest_path: &Path) -> Option<TIRModule> {
    lower_project_model(manifest_path, false, AssumptionScope::None)
}

/// Lower a bounded proof project with finite linear assumptions over data signals.
pub fn lower_bmc_project_model(manifest_path: &Path) -> Option<TIRModule> {
    let model = lower_project_model(manifest_path, false, AssumptionScope::Bounded)?;
    bmc_assumptions_use_data_signals(&model).then_some(model)
}

fn bmc_assumptions_use_data_signals(model: &TIRModule) -> bool {
    let is_data_signal = |name: &str| {
        !model.clocks.iter().any(|clock| clock == name)
            && model.signals.iter().any(|signal| {
                signal.name == name
                    && matches!(
                        signal.role.as_str(),
                        "input" | "state" | "internal" | "output"
                    )
                    && !signal.is_signed
            })
    };
    model
        .properties
        .iter()
        .filter(|property| property.kind == "assume")
        .flat_map(|property| {
            property.antecedent.terms.iter().chain(
                property
                    .consequent
                    .iter()
                    .flat_map(|sequence| &sequence.terms),
            )
        })
        .all(|term| references_only(&term.predicate, &is_data_signal))
}

fn references_only(expression: &TypedExpression, accepts: &impl Fn(&str) -> bool) -> bool {
    (expression.kind != "signal" || accepts(&expression.value))
        && expression
            .operands
            .iter()
            .all(|operand| references_only(operand, accepts))
}

/// Lower the product PDR subset, preserving direct environment assumptions.
pub fn lower_pdr_project_json(manifest_path: &Path) -> Option<String> {
    Some(serialize_tir(&lower_project_model(
        manifest_path,
        false,
        AssumptionScope::Direct,
    )?))
}

/// Developer-only static-width elaboration slice. It is deliberately separate
/// from the product lowerer until parameter semantics have differential evidence.
pub fn lower_static_parameter_widths_json(manifest_path: &Path) -> Option<String> {
    Some(serialize_tir(&lower_project_model(
        manifest_path,
        true,
        AssumptionScope::None,
    )?))
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum AssumptionScope {
    None,
    Direct,
    Bounded,
}

fn lower_project_model(
    manifest_path: &Path,
    developer_lowering: bool,
    assumption_scope: AssumptionScope,
) -> Option<TIRModule> {
    let project = load_simple_project(manifest_path)?;
    if (project.profile != DEFAULT_PROFILE && project.profile != EXPANDED_PROFILE)
        || !project.input_domains.is_empty()
        || !project.initial_resets.is_empty()
    {
        return None;
    }
    let syntax_profile = if project.profile == EXPANDED_PROFILE {
        SyntaxProfile::ExpandedReleased
    } else {
        SyntaxProfile::Released
    };
    lower_loaded_model(
        project,
        syntax_profile,
        developer_lowering,
        assumption_scope,
    )
}

/// Lower the supported combinational four-state profile and retain its manifest digest.
pub fn lower_four_state_project(manifest_path: &Path) -> Option<(TIRModule, String)> {
    let project = load_simple_project(manifest_path)?;
    if project.profile != FOUR_STATE_PROFILE
        || !project.parameters.is_empty()
        || !project.initial_values.is_empty()
        || !project.initial_resets.is_empty()
        || !project.input_domains.is_empty()
        || !project.startup_resets.is_empty()
    {
        return None;
    }
    let manifest_digest = project.manifest_sha256.clone();
    let model = lower_loaded_model(
        project,
        SyntaxProfile::FourStateDevelopment,
        false,
        AssumptionScope::None,
    )?;
    Some((model, manifest_digest))
}

fn lower_loaded_model(
    mut project: Project,
    syntax_profile: SyntaxProfile,
    developer_lowering: bool,
    assumption_scope: AssumptionScope,
) -> Option<TIRModule> {
    let four_state = syntax_profile == SyntaxProfile::FourStateDevelopment;
    let parsed = parse_project_sources_with_profile(&mut project, syntax_profile)?;
    let mut names = HashSet::new();
    let mut selected = None;
    for (source, module) in parsed
        .iter()
        .flat_map(|source| source.modules.iter().map(move |module| (source, module)))
    {
        if !names.insert(module.header.name.as_str()) {
            return None;
        }
        if module.header.name == project.top {
            selected = Some((source, module));
        }
    }
    let (source, syntax) = selected?;
    if !syntax.body.instances.is_empty() {
        if four_state || !project.initial_values.is_empty() || !project.parameters.is_empty() {
            return None;
        }
        let mut model = lower_hierarchical_assignments(&project, &parsed, assumption_scope)?;
        startup_reset::apply(&mut model, &project.startup_resets)?;
        qualify_product_expressions(&mut model, &project.profile)?;
        return Some(model);
    }
    if syntax.body.processes.len() > 1 || (four_state && !syntax.body.processes.is_empty()) {
        return None;
    }
    let parameter_values = resolve_integer_parameters(
        &syntax.header.parameters,
        &syntax.body.localparams,
        &project.parameters,
        &source.tokens,
    )?;
    let has_static_parameters =
        syntax.header.parameter_port_list_present || !syntax.body.localparams.is_empty();
    let product_parameters = if !developer_lowering && has_static_parameters {
        if four_state
            || !syntax.body.typedefs.is_empty()
            || assumption_scope == AssumptionScope::Direct
        {
            return None;
        }
        qualify_static_width_parameters(
            syntax,
            &source.tokens,
            &project.parameters,
            &parameter_values,
        )?
    } else {
        Vec::new()
    };
    let resolved_aliases = resolve_local_packed_aliases(
        &syntax.body.typedefs,
        &source.tokens,
        &parameter_values,
        developer_lowering,
        !four_state && syntax.body.processes.is_empty(),
    )?;
    let mut expression_constants = if developer_lowering {
        parameter_values.clone()
    } else {
        HashMap::new()
    };
    for (name, value) in &resolved_aliases.enum_values {
        if expression_constants.insert(name.clone(), *value).is_some() {
            return None;
        }
    }
    let packed_aliases = resolved_aliases.layouts;
    let parameters = product_parameters
        .into_iter()
        .chain(resolved_aliases.product_enum_constants)
        .collect();

    let mut model = TIRModule {
        semantic_profile: project.profile.clone(),
        input_hash: canonical_source_digest(&project)?,
        name: project.top.clone(),
        parameters,
        ..TIRModule::default()
    };
    let mut names: HashSet<String> = expression_constants
        .keys()
        .chain(parameter_values.keys())
        .cloned()
        .collect();
    for port in &syntax.header.ports {
        if !names.insert(port.name.clone())
            || port.direction.is_none()
            || port.type_name.is_some()
            || port.is_signed
            || !matches!(port.scalar_type, Some(ScalarType::Logic | ScalarType::Bit))
        {
            return None;
        }
        let (width, left, right) = simple_packed_shape_with_parameters(
            &port.packed_ranges,
            &port.unpacked_ranges,
            &source.tokens,
            if developer_lowering {
                &expression_constants
            } else {
                &parameter_values
            },
        )?;
        let role = match port.direction? {
            PortDirection::Input => "input",
            PortDirection::Output => "output",
            PortDirection::Inout => return None,
        };
        model.signals.push(TIRSignal {
            name: port.name.clone(),
            width,
            is_signed: false,
            role: role.to_owned(),
            location: port.location.clone(),
            packed_left_index: left,
            packed_right_index: right,
            ..TIRSignal::default()
        });
    }
    if model.signals.is_empty() {
        return None;
    }

    for declaration in &syntax.body.signals {
        if !names.insert(declaration.name.clone()) || declaration.is_signed {
            return None;
        }
        if !declaration.unpacked_ranges.is_empty() {
            return None;
        }
        let layout = if let Some(type_name) = &declaration.type_name {
            if declaration.scalar_type.is_some() || !declaration.packed_ranges.is_empty() {
                return None;
            }
            packed_aliases.get(type_name)?.clone()
        } else {
            if !matches!(
                declaration.scalar_type,
                Some(ScalarType::Logic | ScalarType::Bit)
            ) {
                return None;
            }
            let (width, left, right) = simple_packed_shape_with_parameters(
                &declaration.packed_ranges,
                &[],
                &source.tokens,
                if developer_lowering {
                    &expression_constants
                } else {
                    &parameter_values
                },
            )?;
            PackedTypeLayout {
                width,
                left,
                right,
                enum_type: None,
                packed_members: PackedMembers::new(),
            }
        };
        model.signals.push(TIRSignal {
            name: declaration.name.clone(),
            width: layout.width,
            is_signed: false,
            role: "internal".to_owned(),
            location: declaration.location.clone(),
            packed_left_index: layout.left,
            packed_right_index: layout.right,
            enum_type: layout.enum_type.clone(),
            packed_members: layout.packed_members.clone(),
            ..TIRSignal::default()
        });
    }

    let mut expression_signals = model.signals.clone();
    // Like the existing type-name entries, enum constants are visible only
    // to the expression parser and are never emitted as model signals.
    for constant in &model.parameters {
        expression_signals.push(TIRSignal {
            name: constant.name.clone(),
            width: constant.width,
            role: "enum_constant".to_owned(),
            enum_type: constant.enum_type.clone(),
            ..TIRSignal::default()
        });
    }
    for (name, layout) in &packed_aliases {
        if names.contains(name) {
            return None;
        }
        expression_signals.push(TIRSignal {
            name: name.clone(),
            width: layout.width,
            is_signed: false,
            role: "type".to_owned(),
            location: syntax
                .body
                .typedefs
                .iter()
                .find(|alias| alias.name == *name)?
                .location
                .clone(),
            packed_left_index: layout.left,
            packed_right_index: layout.right,
            enum_type: layout.enum_type.clone(),
            packed_members: layout.packed_members.clone(),
            ..TIRSignal::default()
        });
    }

    let mut driven_signals = HashSet::new();
    if let Some(process) = syntax.body.processes.first() {
        if process.kind == ProcessKindSyntax::AlwaysComb {
            if !developer_lowering
                || process.clock.is_some()
                || process.falling_edge
                || process.async_reset.is_some()
                || process.wildcard_sensitivity
                || !process.sensitivity.is_empty()
            {
                return None;
            }
            let statements = combinational_process_statements(&process.body)?;
            if statements.is_empty() {
                return None;
            }
            let mut updates = Vec::with_capacity(statements.len());
            let mut process_targets = HashSet::with_capacity(statements.len());
            for statement in statements {
                let (target_name, update) = combinational_scalar_update(statement, &source.tokens)?;
                if !process_targets.insert(target_name.to_owned()) {
                    return None;
                }
                updates.push((target_name.to_owned(), update));
            }
            for (target_name, update) in &updates {
                let target = model
                    .signals
                    .iter()
                    .find(|signal| signal.name == *target_name)?;
                if target.role == "input"
                    || target.role == "state"
                    || !driven_signals.insert(target_name.clone())
                    || combinational_update_reads_targets(update, &process_targets, &source.tokens)
                {
                    return None;
                }
                if syntax.body.signals.iter().any(|declaration| {
                    declaration.name == *target_name
                        && declaration.storage == SignalStorageSyntax::Wire
                }) {
                    return None;
                }
                let expression = lower_clocked_scalar_update_with_constants(
                    update.clone(),
                    target_name,
                    target.width,
                    &process.location,
                    &source.tokens,
                    &expression_signals,
                    &expression_constants,
                )?;
                model.combinational_equations.push(TIREquation {
                    target: target_name.clone(),
                    target_width: target.width,
                    expression,
                    location: process.location.clone(),
                    falling_edge: false,
                    four_state_async_reset: None,
                });
            }
        } else {
            if process.kind != ProcessKindSyntax::AlwaysFf
                || process.falling_edge
                || process.async_reset.is_some()
                || process.wildcard_sensitivity
                || !process.sensitivity.is_empty()
            {
                return None;
            }
            let clock = process.clock.as_ref()?;
            let clock_signal = model.signals.iter().find(|signal| signal.name == *clock)?;
            if clock_signal.role != "input" || clock_signal.width != 1 {
                return None;
            }
            let assignments: Vec<&StatementSyntax> = match &process.body {
                StatementSyntax::Assignment { .. }
                | StatementSyntax::If { .. }
                | StatementSyntax::Case { .. } => {
                    vec![&process.body]
                }
                StatementSyntax::Block {
                    label,
                    local_declarations,
                    statements,
                    ..
                } if label.is_none() && local_declarations.is_empty() => {
                    statements.iter().collect()
                }
                _ => return None,
            };
            if assignments.is_empty() {
                return None;
            }
            let mut state_updates = Vec::with_capacity(assignments.len());
            for statement in assignments {
                let (target_name, update) = clocked_scalar_update(statement, &source.tokens)?;
                let target_index = model
                    .signals
                    .iter()
                    .position(|signal| signal.name == target_name)?;
                if model.signals[target_index].role == "input"
                    || !driven_signals.insert(target_name.to_owned())
                {
                    return None;
                }
                if let Some(declaration) = syntax
                    .body
                    .signals
                    .iter()
                    .find(|declaration| declaration.name == target_name)
                {
                    if declaration.storage == SignalStorageSyntax::Wire {
                        return None;
                    }
                } else if model.signals[target_index].role == "internal" {
                    return None;
                }
                model.signals[target_index].role = "state".to_owned();
                state_updates.push((
                    target_name.to_owned(),
                    model.signals[target_index].width,
                    update,
                ));
            }
            if project.profile == DEFAULT_PROFILE
                && state_updates.len() > 1
                && state_updates
                    .iter()
                    .any(|(_, _, update)| matches!(update, ClockedScalarUpdate::If { .. }))
                && state_updates
                    .iter()
                    .all(|(_, _, update)| is_clocked_assignment_tree(update))
            {
                // The reference builds an update for each target through the
                // full statement sequence, including branches that only write
                // other targets. Keep that tree for canonical T-IR identity.
                const MAX_COMPOSED_UPDATE_NODES: usize = 4096;
                let mut composed = Vec::with_capacity(state_updates.len());
                let mut process_budget = MAX_COMPOSED_UPDATE_NODES;
                for (target, width, _) in &state_updates {
                    let mut previous = ClockedScalarUpdate::Hold;
                    let mut previous_size = 1;
                    for (writer, _, update) in &state_updates {
                        let mut remaining = process_budget;
                        let next = compose_clocked_assignment(
                            update,
                            writer == target,
                            &previous,
                            previous_size,
                            &mut remaining,
                        )?;
                        previous = next;
                        previous_size = process_budget - remaining;
                    }
                    process_budget -= previous_size;
                    composed.push((target.clone(), *width, previous));
                }
                state_updates = composed;
            }
            state_updates.sort_by(|left, right| left.0.cmp(&right.0));
            model.clocks.push(clock.clone());
            for (target_name, target_width, update) in state_updates {
                let expression = lower_clocked_scalar_update_with_constants(
                    update,
                    &target_name,
                    target_width,
                    &process.location,
                    &source.tokens,
                    &expression_signals,
                    &expression_constants,
                )?;
                model.next_state_equations.push(TIREquation {
                    target: target_name,
                    target_width,
                    expression,
                    location: process.location.clone(),
                    falling_edge: false,
                    four_state_async_reset: None,
                });
            }
        }
    }
    for assignment in &syntax.body.continuous_assignments {
        let target_name = single_identifier(assignment.lvalue, &source.tokens)?;
        let target = model
            .signals
            .iter()
            .find(|signal| signal.name == target_name)?;
        if target.role == "input" || !driven_signals.insert(target_name.to_owned()) {
            return None;
        }
        if target.role == "internal"
            && syntax.body.signals.iter().any(|declaration| {
                declaration.name == target_name && declaration.storage == SignalStorageSyntax::Reg
            })
        {
            return None;
        }
        let mut expression = lower_packed_expression_for_profile(
            assignment.expression,
            &source.tokens,
            &expression_signals,
            &expression_constants,
            four_state,
        )
        .or_else(|| {
            if developer_lowering || model.parameters.is_empty() || parameter_values.is_empty() {
                return None;
            }
            lower_static_parameter_select(
                assignment.expression,
                &source.tokens,
                &expression_signals,
                &parameter_values,
            )
            .or_else(|| {
                lower_direct_parameter_value(
                    assignment.expression,
                    &source.tokens,
                    &model.parameters,
                    target.width,
                )
            })
        })?;
        if !developer_lowering && target.enum_type.is_some() {
            if expression.enum_type != target.enum_type
                || expression.width != target.width
                || !matches!(expression.kind.as_str(), "constant" | "signal")
            {
                return None;
            }
            expression.enum_type = None;
        }
        if four_state && !qualified_four_state_expression(&expression) {
            return None;
        }
        let expression = resize_assignment_expression(
            expression,
            target.width,
            developer_lowering && !expression_constants.is_empty(),
        )?;
        model.combinational_equations.push(TIREquation {
            target: target_name.to_owned(),
            target_width: target.width,
            expression,
            location: assignment.location.clone(),
            falling_edge: false,
            four_state_async_reset: None,
        });
    }
    if model
        .signals
        .iter()
        .any(|signal| signal.role != "input" && !driven_signals.contains(&signal.name))
        || !combinational_equations_are_acyclic(&model.signals, &model.combinational_equations)
    {
        return None;
    }
    if four_state {
        lower_four_state_assertions(&mut model, syntax, &source.tokens)?;
    } else {
        lower_direct_assertions(
            &mut model,
            syntax,
            &source.tokens,
            &expression_signals,
            &expression_constants,
            assumption_scope,
        )?;
        finalize_sampled_history(&mut model, &expression_constants)?;
    }
    if !model.parameters.is_empty() && !check_enum_constant_uses(&mut model) {
        return None;
    }
    startup_reset::apply(&mut model, &project.startup_resets)?;
    lower_manifest_initial_values(&mut model, &project)?;
    qualify_product_expressions(&mut model, &project.profile)?;
    Some(model)
}

fn qualify_product_expressions(model: &mut TIRModule, profile: &str) -> Option<()> {
    if profile == EXPANDED_PROFILE {
        let is_power =
            |expression: &TypedExpression| expression.kind == "binary" && expression.value == "**";
        let sized_power_drivers = model
            .combinational_equations
            .iter()
            .chain(&model.next_state_equations)
            .filter(|equation| is_power(&equation.expression))
            .count();
        let mut power_count = 0;
        let mut has_division = false;
        map_model_expression_trees(model, &mut |expression, _| {
            power_count += usize::from(is_power(expression));
            has_division |=
                expression.kind == "binary" && matches!(expression.value.as_str(), "/" | "%");
        });
        if power_count != sized_power_drivers || (power_count != 0 && has_division) {
            // Context-determined resizing and divisor unknown propagation
            // require the reference model outside the direct driver subset.
            return None;
        }
        return lower_product_division_exceptions(model);
    }
    let mut runtime_shift = false;
    map_model_expression_trees(model, &mut |expression, _| {
        runtime_shift |= expression.kind == "binary"
            && matches!(expression.value.as_str(), "<<" | ">>" | "<<<" | ">>>")
            && expression.operands[1].kind == "signal";
    });
    (!runtime_shift).then_some(())
}

/// Resolve supported enum identity checks before bit-vector proof encoding.
fn check_enum_constant_uses(model: &mut TIRModule) -> bool {
    map_model_expression_trees(model, &mut |expression, _| {
        if expression.kind == "binary"
            && matches!(expression.value.as_str(), "==" | "!=")
            && let [left, right] = expression.operands.as_mut_slice()
            && left.width == right.width
            && match (left.kind.as_str(), right.kind.as_str()) {
                ("signal", "constant") => {
                    left.enum_type.is_none() || left.enum_type == right.enum_type
                }
                ("constant", "signal") => {
                    right.enum_type.is_none() || left.enum_type == right.enum_type
                }
                ("signal", "signal") => left.enum_type == right.enum_type,
                _ => false,
            }
        {
            left.enum_type = None;
            right.enum_type = None;
        }
    });
    let mut qualified = true;
    map_model_expression_trees(model, &mut |expression, _| {
        qualified &= expression.enum_type.is_none();
    });
    qualified
}

fn map_model_expression_trees(
    model: &mut TIRModule,
    visitor: &mut impl FnMut(&mut TypedExpression, &str),
) {
    fn visit_tree(
        expression: &mut TypedExpression,
        scope: &str,
        visitor: &mut impl FnMut(&mut TypedExpression, &str),
    ) {
        for operand in &mut expression.operands {
            visit_tree(operand, scope, visitor);
        }
        visitor(expression, scope);
    }

    fn visit_sequence(
        sequence: &mut TIRSequence,
        scope: &str,
        visitor: &mut impl FnMut(&mut TypedExpression, &str),
    ) {
        for term in &mut sequence.terms {
            visit_tree(&mut term.predicate, scope, visitor);
        }
        for transition in &mut sequence.automaton.transitions {
            visit_tree(&mut transition.predicate, scope, visitor);
        }
    }

    for equation in model
        .combinational_equations
        .iter_mut()
        .chain(model.next_state_equations.iter_mut())
    {
        visit_tree(&mut equation.expression, &equation.target, visitor);
    }
    for property in &mut model.properties {
        if let Some(disable_iff) = &mut property.disable_iff {
            visit_tree(disable_iff, &property.name, visitor);
        }
        visit_sequence(&mut property.antecedent, &property.name, visitor);
        if let Some(consequent) = &mut property.consequent {
            visit_sequence(consequent, &property.name, visitor);
        }
    }
}

fn lower_product_division_exceptions(model: &mut TIRModule) -> Option<()> {
    fn contains_signal(expression: &TypedExpression) -> bool {
        expression.kind == "signal" || expression.operands.iter().any(contains_signal)
    }

    let mut unsupported = false;
    map_model_expression_trees(model, &mut |expression, scope| {
        if expression.kind != "binary" || !matches!(expression.value.as_str(), "/" | "%") {
            return;
        }
        if expression.operands.len() != 2
            || expression.is_signed
            || expression.operands.iter().any(|operand| operand.is_signed)
            || expression.operands[0].width != expression.width
            || expression.operands[1].width != expression.width
            || !contains_signal(expression)
        {
            // Static folding, signed sizing, and mixed-width division are not
            // in this native slice. Leave the entire project to the reference.
            unsupported = true;
            return;
        }
        let location = expression.location.clone();
        let operation = expression.clone();
        let rhs = expression.operands[1].clone();
        let site = format!(
            "{}:{}:{}:{}{}:zero-divisor",
            scope, location.file, location.line, location.column, expression.value
        );
        let invalid = TypedExpression {
            kind: "packed_invalid".to_owned(),
            value: site,
            width: expression.width,
            is_signed: false,
            location: location.clone(),
            operands: operation.operands.clone(),
            ..TypedExpression::default()
        };
        *expression = TypedExpression {
            kind: "conditional".to_owned(),
            value: "?:".to_owned(),
            width: operation.width,
            is_signed: false,
            location,
            operands: vec![rhs, operation, invalid],
            ..TypedExpression::default()
        };
    });
    if unsupported {
        return None;
    }

    fn semantic_key(expression: &TypedExpression) -> String {
        let mut key = format!(
            "{}:{}:{}:{}(",
            expression.kind,
            expression.value,
            expression.width,
            if expression.is_signed { "s" } else { "u" }
        );
        for operand in &expression.operands {
            key.push_str(&semantic_key(operand));
            key.push(';');
        }
        key.push(')');
        key
    }

    let mut choices = HashMap::<(String, String), String>::new();
    let mut names: HashSet<String> = model
        .signals
        .iter()
        .map(|signal| signal.name.clone())
        .collect();
    let mut generated = Vec::new();
    let mut conflict = false;
    map_model_expression_trees(model, &mut |expression, _scope| {
        if expression.kind != "packed_invalid" {
            return;
        }
        let key = (expression.value.clone(), semantic_key(expression));
        let signal_name = if let Some(existing) = choices.get(&key) {
            existing.clone()
        } else {
            let candidate = format!("__q3a_packed_invalid_{}", choices.len() + 1);
            if !names.insert(candidate.clone()) {
                conflict = true;
                return;
            }
            choices.insert(key, candidate.clone());
            generated.push(TIRSignal {
                name: candidate.clone(),
                width: expression.width,
                is_signed: expression.is_signed,
                role: "input".to_owned(),
                location: expression.location.clone(),
                ..TIRSignal::default()
            });
            candidate
        };
        expression.kind = "signal".to_owned();
        expression.value = signal_name;
        expression.operands.clear();
    });
    if conflict {
        return None;
    }
    model.signals.extend(generated);
    Some(())
}

fn lower_manifest_initial_values(model: &mut TIRModule, project: &Project) -> Option<()> {
    for (name, text) in &project.initial_values {
        let signal = model.signals.iter().find(|signal| signal.name == *name)?;
        if signal.role != "state"
            || !model
                .next_state_equations
                .iter()
                .any(|equation| equation.target == *name && equation.target_width == signal.width)
        {
            return None;
        }
        let width = usize::try_from(signal.width).ok()?;
        let value = parse_manifest_initial_value(text, width)?;
        model.initial_values.push(TIRInitialValue::new_packed(
            name.clone(),
            value,
            signal.location.clone(),
        ));
    }
    Some(())
}

/// Return the source location of the first token in a direct property
/// expression, ignoring grouping parentheses that surround the whole
/// expression. The C++ lowerer records the first semantic token, while the
/// parser span can include those outer parentheses.
fn direct_property_expression_location(
    span: ExpressionSpan,
    tokens: &[Token],
) -> Option<SourceLocation> {
    let mut first = span.first_token;
    let mut after_last = span.after_last_token;
    loop {
        if after_last <= first + 1 || tokens.get(first)?.text != b"(" {
            break;
        }
        let mut depth = 0_usize;
        let mut closes_span = false;
        for (index, token) in tokens.iter().enumerate().take(after_last).skip(first) {
            match token.text.as_slice() {
                b"(" => depth += 1,
                b")" => {
                    depth = depth.checked_sub(1)?;
                    if depth == 0 {
                        closes_span = index + 1 == after_last;
                        break;
                    }
                }
                _ => {}
            }
        }
        if !closes_span {
            break;
        }
        first += 1;
        after_last -= 1;
    }
    Some(tokens.get(first)?.location.clone())
}

fn parse_manifest_initial_value(text: &str, width: usize) -> Option<PackedValue> {
    let (digits, base) =
        if let Some(value) = text.strip_prefix("0x").or_else(|| text.strip_prefix("0X")) {
            (value, 16)
        } else if let Some(value) = text.strip_prefix("0b").or_else(|| text.strip_prefix("0B")) {
            (value, 2)
        } else if let Some(value) = text.strip_prefix("0o").or_else(|| text.strip_prefix("0O")) {
            (value, 8)
        } else {
            (text, 10)
        };
    PackedValue::parse_unsigned(width, digits, base).ok()
}

fn lower_direct_assertions(
    model: &mut TIRModule,
    syntax: &ParsedModuleSyntax,
    tokens: &[Token],
    expression_signals: &[TIRSignal],
    parameters: &HashMap<String, i64>,
    assumption_scope: AssumptionScope,
) -> Option<()> {
    let mut property_names = HashSet::new();
    for property in &syntax.body.properties {
        let assumption = property.kind == PropertyKindSyntax::Assume;
        if (assumption && assumption_scope == AssumptionScope::None)
            || property.clock_edge != "posedge"
        {
            return None;
        }
        let name = property.name.as_ref()?;
        if !property_names.insert(name.clone()) {
            return None;
        }
        let clock = model
            .signals
            .iter()
            .find(|signal| signal.name == property.clock)?;
        if clock.role != "input" || clock.width != 1 {
            return None;
        }
        if model.clocks.is_empty() {
            model.clocks.push(property.clock.clone());
        } else if model.clocks.len() != 1 || model.clocks[0] != property.clock {
            return None;
        }

        let span = property.expression;
        let expression = tokens.get(span.first_token..span.after_last_token)?;
        let mut relations = expression
            .iter()
            .enumerate()
            .filter(|(_, token)| matches!(token.text.as_slice(), b"|->" | b"|=>"));
        let allow_history = model.semantic_profile == DEFAULT_PROFILE
            && (matches!(
                property.kind,
                PropertyKindSyntax::Assert | PropertyKindSyntax::Cover
            ) || (assumption && assumption_scope == AssumptionScope::Bounded));
        let lower = |part| {
            lower_bounded_sequence(
                part,
                tokens,
                expression_signals,
                parameters,
                property,
                allow_history,
            )
        };
        let (implication, antecedent, consequent) =
            if let Some((index, relation)) = relations.next() {
                if relations.next().is_some()
                    || (assumption && assumption_scope != AssumptionScope::Bounded)
                {
                    return None;
                }
                let boundary = span.first_token + index;
                let left = ExpressionSpan {
                    after_last_token: boundary,
                    ..span
                };
                let right = ExpressionSpan {
                    first_token: boundary + 1,
                    ..span
                };
                let implication = if relation.text == b"|->" {
                    "overlapped"
                } else {
                    "nonoverlapped"
                };
                (implication, lower(left)?, Some(lower(right)?))
            } else if expression
                .iter()
                .any(|token| matches!(token.text.as_slice(), b"##" | b"[*"))
            {
                if assumption && assumption_scope != AssumptionScope::Bounded {
                    return None;
                }
                ("sequence", lower(span)?, None)
            } else {
                let location = direct_property_expression_location(span, tokens)?;
                let (predicate, delay) = if expression.iter().any(|token| token.text == b"$past") {
                    if !allow_history {
                        return None;
                    }
                    lower_sampled_predicate(expression, expression_signals, parameters, property)?
                } else {
                    (
                        lower_scalar_expression_with_constants(
                            span,
                            tokens,
                            expression_signals,
                            parameters,
                        )?,
                        0,
                    )
                };
                (
                    "sequence",
                    LoweredSampledSequence {
                        sequence: single_sample_sequence(predicate, location),
                        depth: delay as u64,
                        warmup: delay as u64,
                    },
                    None,
                )
            };
        let history_delay = antecedent
            .depth
            .max(consequent.as_ref().map_or(0, |side| side.depth));
        model.properties.push(TIRProperty {
            name: name.clone(),
            kind: match property.kind {
                PropertyKindSyntax::Assert => "assert",
                PropertyKindSyntax::Cover => "cover",
                PropertyKindSyntax::Assume => "assume",
            }
            .to_owned(),
            clock: property.clock.clone(),
            implication: implication.to_owned(),
            history_guard_delay: history_delay,
            split_history_guards: true,
            antecedent_history_guard_delay: antecedent.warmup,
            consequent_history_guard_delay: consequent.as_ref().map_or(0, |side| side.warmup),
            antecedent: antecedent.sequence,
            consequent: consequent.map(|side| side.sequence),
            location: property.location.clone(),
            ..TIRProperty::default()
        });
    }
    Some(())
}

fn lower_four_state_assertions(
    model: &mut TIRModule,
    syntax: &ParsedModuleSyntax,
    tokens: &[Token],
) -> Option<()> {
    let no_constants = HashMap::new();
    let mut names = HashSet::new();
    for property in &syntax.body.properties {
        let name = property.name.as_deref()?;
        if property.kind != PropertyKindSyntax::Assert
            || property.clock_edge != "posedge"
            || !names.insert(name)
        {
            return None;
        }
        let clock = &property.clock;
        if !model
            .signals
            .iter()
            .any(|signal| signal.name == *clock && signal.role == "input" && signal.width == 1)
        {
            return None;
        }
        match model.clocks.as_slice() {
            [] => model.clocks.push(clock.clone()),
            [prior] if prior == clock => {}
            _ => return None,
        }
        if model
            .combinational_equations
            .iter()
            .any(|equation| !references_only(&equation.expression, &|signal| signal != clock))
        {
            return None;
        }

        let lower = |span| {
            let expression = lower_packed_expression_for_profile(
                span,
                tokens,
                &model.signals,
                &no_constants,
                true,
            )?;
            (expression.width == 1
                && qualified_four_state_expression(&expression)
                && references_only(&expression, &|signal| signal != clock))
            .then_some(expression)
        };
        let span = property.expression;
        let mut implications = tokens
            .get(span.first_token..span.after_last_token)?
            .iter()
            .enumerate()
            .filter(|(_, token)| matches!(token.text.as_slice(), b"|->" | b"|=>"));
        let (left, consequent) = if let Some((relative, operator)) = implications.next() {
            if operator.text != b"|->" || implications.next().is_some() {
                return None;
            }
            let split = span.first_token + relative;
            let right = ExpressionSpan {
                first_token: split + 1,
                ..span
            };
            (
                ExpressionSpan {
                    after_last_token: split,
                    ..span
                },
                Some(single_sample_sequence(
                    lower(right)?,
                    direct_property_expression_location(right, tokens)?,
                )),
            )
        } else {
            (span, None)
        };
        let mut predicate = lower(left)?;
        if let Some(disable) = property.disable_iff {
            let disable = lower(disable)?;
            if !references_only(&disable, &|name| {
                model
                    .signals
                    .iter()
                    .any(|signal| signal.name == name && signal.role == "input")
            }) {
                return None;
            }
            let location = disable.location.clone();
            let is_disabled = TypedExpression {
                kind: "binary".to_owned(),
                value: "===".to_owned(),
                width: 1,
                location: location.clone(),
                operands: vec![
                    disable,
                    TypedExpression {
                        kind: "literal".to_owned(),
                        value: "1'b1".to_owned(),
                        width: 1,
                        location: location.clone(),
                        ..TypedExpression::default()
                    },
                ],
                ..TypedExpression::default()
            };
            let (operator, guard) = if consequent.is_some() {
                (
                    "&&",
                    TypedExpression {
                        kind: "unary".to_owned(),
                        value: "!".to_owned(),
                        width: 1,
                        location: location.clone(),
                        operands: vec![is_disabled],
                        ..TypedExpression::default()
                    },
                )
            } else {
                ("||", is_disabled)
            };
            predicate = TypedExpression {
                kind: "binary".to_owned(),
                value: operator.to_owned(),
                width: 1,
                location,
                operands: vec![guard, predicate],
                ..TypedExpression::default()
            };
        }
        model.properties.push(TIRProperty {
            name: name.to_owned(),
            clock: clock.clone(),
            kind: "assert".to_owned(),
            implication: if consequent.is_some() {
                "overlapped"
            } else {
                "sequence"
            }
            .to_owned(),
            split_history_guards: true,
            antecedent: single_sample_sequence(
                predicate,
                direct_property_expression_location(left, tokens)?,
            ),
            consequent,
            location: property.location.clone(),
            ..TIRProperty::default()
        });
    }
    Some(())
}

fn qualified_four_state_expression(expression: &TypedExpression) -> bool {
    if expression.is_signed {
        return false;
    }
    let valid_shape = match (expression.kind.as_str(), expression.operands.as_slice()) {
        ("signal" | "literal", []) => true,
        ("unary", [operand]) => match expression.value.as_str() {
            "!" => operand.width == 1,
            "~" => expression.width == operand.width,
            _ => false,
        },
        ("binary", [left, right]) => match expression.value.as_str() {
            "&&" | "||" => left.width == 1 && right.width == 1,
            "&" | "|" | "^" | "~^" | "^~" | "==" | "!=" | "===" | "!==" => {
                left.width == right.width
            }
            _ => false,
        },
        ("conditional", [condition, yes, no]) => {
            condition.width == 1 && yes.width == no.width && yes.width == expression.width
        }
        _ => false,
    };
    valid_shape
        && expression
            .operands
            .iter()
            .all(qualified_four_state_expression)
}

fn single_sample_sequence(predicate: TypedExpression, location: SourceLocation) -> TIRSequence {
    linear_sequence(vec![TIRSequenceTerm {
        delay_from_previous: 0,
        repeat_min: 1,
        repeat_max: 1,
        predicate,
        location,
    }])
}

fn linear_sequence(terms: Vec<TIRSequenceTerm>) -> TIRSequence {
    let term_count = terms.len() as u64;
    let transitions = terms
        .iter()
        .enumerate()
        .map(|(index, term)| TIRSequenceTransition {
            source_state: index as u64,
            target_state: index as u64 + 1,
            delay_cycles: term.delay_from_previous,
            repeat_min: term.repeat_min,
            repeat_max: term.repeat_max,
            predicate: term.predicate.clone(),
            location: term.location.clone(),
        })
        .collect();
    TIRSequence {
        terms,
        automaton: TIRSequenceAutomaton {
            state_count: term_count + 1,
            start_state: 0,
            accepting_state: term_count,
            transitions,
        },
        ..TIRSequence::default()
    }
}

struct LoweredSampledSequence {
    sequence: TIRSequence,
    depth: u64,
    warmup: u64,
}

fn lower_bounded_sequence(
    span: ExpressionSpan,
    tokens: &[Token],
    signals: &[TIRSignal],
    parameters: &HashMap<String, i64>,
    property: &q3aformal_frontend::PropertySyntax,
    allow_history: bool,
) -> Option<LoweredSampledSequence> {
    let (mut depth, mut warmup, mut sample) = (0_u64, 0_u64, 0_u64);
    let terms = q3aformal_frontend::module_body::bounded_sequence_terms(tokens, span)?
        .into_iter()
        .map(|term| {
            let (location, predicate, lookback) = if let Some(part) = term.expression {
                let location = direct_property_expression_location(part, tokens)?;
                let expression = tokens.get(part.first_token..part.after_last_token)?;
                let (predicate, lookback) = if expression.iter().any(|token| token.text == b"$past")
                {
                    if !allow_history {
                        return None;
                    }
                    lower_sampled_predicate(expression, signals, parameters, property)?
                } else {
                    (
                        lower_scalar_expression_with_constants(part, tokens, signals, parameters)?,
                        0,
                    )
                };
                (location, predicate, lookback as u64)
            } else {
                (
                    term.location.clone(),
                    TypedExpression {
                        kind: "literal".to_owned(),
                        value: "1'b1".to_owned(),
                        width: 1,
                        location: term.location,
                        ..TypedExpression::default()
                    },
                    0,
                )
            };
            sample = sample.checked_add(term.delay)?;
            depth = depth.max(lookback);
            warmup = warmup.max(lookback.saturating_sub(sample));
            sample = sample.checked_add(term.repeat_min.checked_sub(1)?)?;
            Some(TIRSequenceTerm {
                delay_from_previous: term.delay,
                repeat_min: term.repeat_min,
                repeat_max: term.repeat_max,
                location,
                predicate,
            })
        })
        .collect::<Option<Vec<_>>>()?;
    if depth != 0 && terms.iter().any(|term| term.repeat_min != term.repeat_max) {
        return None;
    }
    Some(LoweredSampledSequence {
        sequence: linear_sequence(terms),
        depth,
        warmup,
    })
}

fn history_valid_name(stage: usize) -> String {
    format!("__q3a_history_valid_stage_{stage}")
}

fn lower_sampled_predicate(
    tokens: &[Token],
    signals: &[TIRSignal],
    parameters: &HashMap<String, i64>,
    property: &q3aformal_frontend::PropertySyntax,
) -> Option<(TypedExpression, usize)> {
    let mut cursor = 0;
    let mut maximum_depth = 0;
    let mut samples = HashMap::new();
    let mut substituted_tokens = Vec::with_capacity(tokens.len());
    let mut sampled_signals = signals.to_vec();
    while let Some(token) = tokens.get(cursor) {
        if token.text != b"$past" {
            substituted_tokens.push(token.clone());
            cursor += 1;
            continue;
        }
        let [_, open, input, comma, depth, close] = tokens.get(cursor..cursor + 6)? else {
            return None;
        };
        if open.text != b"("
            || input.kind != TokenKind::Identifier
            || comma.text != b","
            || depth.kind != TokenKind::Number
            || close.text != b")"
        {
            return None;
        }
        let depth_text = std::str::from_utf8(&depth.text).ok()?;
        let depth: usize = depth_text.parse().ok()?;
        if !depth_text.bytes().all(|byte| byte.is_ascii_digit()) || !(1..=256).contains(&depth) {
            return None;
        }
        let name = std::str::from_utf8(&input.text).ok()?;
        let signal = signals.iter().find(|signal| {
            signal.name == name && signal.role == "input" && signal.width == 1 && !signal.is_signed
        })?;
        if name == property.clock {
            return None;
        }
        let placeholder = format!("__q3a_pending_sample_{}", samples.len());
        if signals.iter().any(|signal| signal.name == placeholder)
            || parameters.contains_key(&placeholder)
            || tokens
                .iter()
                .any(|token| token.text == placeholder.as_bytes())
        {
            return None;
        }
        samples.insert(
            placeholder.clone(),
            (
                scalar_signal_reference(name, signal, input.location.clone()),
                depth,
            ),
        );
        sampled_signals.push(TIRSignal {
            name: placeholder.clone(),
            ..signal.clone()
        });
        let mut replacement = token.clone();
        replacement.text = placeholder.into_bytes();
        substituted_tokens.push(replacement);
        maximum_depth = maximum_depth.max(depth);
        cursor += 6;
    }
    let span = ExpressionSpan {
        first_token: 0,
        after_last_token: substituted_tokens.len(),
    };
    let mut predicate = lower_scalar_expression_with_constants(
        span,
        &substituted_tokens,
        &sampled_signals,
        parameters,
    )?;
    defer_sampled_references(&mut predicate, &samples);
    Some((predicate, maximum_depth))
}

fn defer_sampled_references(
    expression: &mut TypedExpression,
    samples: &HashMap<String, (TypedExpression, usize)>,
) {
    if expression.kind == "signal"
        && let Some((sample, depth)) = samples.get(&expression.value)
    {
        expression.kind = "pending_history_ref".to_owned();
        expression.value = depth.to_string();
        expression.operands.push(sample.clone());
        return;
    }
    for operand in &mut expression.operands {
        defer_sampled_references(operand, samples);
    }
}

struct SampledHistoryChain {
    number: usize,
    stages: usize,
    source: SourceLocation,
    previous: TypedExpression,
}

fn finalize_sampled_history(
    model: &mut TIRModule,
    parameters: &HashMap<String, i64>,
) -> Option<()> {
    if !model.properties.iter().any(|property| {
        property.history_guard_delay != 0 && property.history_guard_signal.is_empty()
    }) {
        return Some(());
    }
    let [clock] = model.clocks.as_slice() else {
        return None;
    };
    let clock = clock.clone();
    let source = model.properties.first()?.location.clone();
    let inputs: HashSet<_> = model
        .signals
        .iter()
        .filter(|signal| signal.role == "input" && signal.width == 1 && !signal.is_signed)
        .map(|signal| signal.name.clone())
        .collect();
    let mut names: HashSet<_> = model
        .signals
        .iter()
        .map(|signal| signal.name.clone())
        .chain(parameters.keys().cloned())
        .collect();
    let mut chains = HashMap::new();
    let mut properties = std::mem::take(&mut model.properties);
    for property in &mut properties {
        if property.history_guard_delay == 0 || !property.history_guard_signal.is_empty() {
            continue;
        }
        let delay = property.history_guard_delay as usize;
        for sequence in std::iter::once(&mut property.antecedent).chain(&mut property.consequent) {
            if sequence.terms.len() != sequence.automaton.transitions.len() {
                return None;
            }
            for (term, transition) in sequence
                .terms
                .iter_mut()
                .zip(&mut sequence.automaton.transitions)
            {
                let mut pending = vec![&mut term.predicate];
                while let Some(expression) = pending.pop() {
                    if expression.kind != "pending_history_ref" {
                        pending.extend(expression.operands.iter_mut().rev());
                        continue;
                    }
                    let [sample] = expression.operands.as_slice() else {
                        return None;
                    };
                    if sample.kind != "signal"
                        || sample.value == clock
                        || !inputs.contains(&sample.value)
                    {
                        return None;
                    }
                    let requested_depth = expression.value.parse::<usize>().ok()?;
                    if !(1..=delay).contains(&requested_depth) {
                        return None;
                    }
                    let number = chains.len();
                    let chain =
                        chains
                            .entry(sample.value.clone())
                            .or_insert_with(|| SampledHistoryChain {
                                number,
                                stages: 0,
                                source: expression.location.clone(),
                                previous: sample.clone(),
                            });
                    while chain.stages < requested_depth {
                        let name =
                            format!("__q3a_history_data_{}_stage_{}", chain.number, chain.stages);
                        chain.previous = append_history_stage(
                            model,
                            &mut names,
                            name,
                            "history_data",
                            &chain.source,
                            chain.previous.clone(),
                        )?;
                        chain.stages += 1;
                    }
                    expression.kind = "history_ref".to_owned();
                    expression.value = format!(
                        "__q3a_history_data_{}_stage_{}",
                        chain.number,
                        requested_depth - 1
                    );
                    expression.operands.clear();
                }
                transition.predicate = term.predicate.clone();
            }
        }
        reserve_history_guards(&mut model.history_guards, property);
    }
    let maximum_delay = model
        .history_guards
        .iter()
        .filter(|guard| guard.valid_signal.is_empty())
        .map(|guard| guard.delay as usize)
        .max()
        .unwrap_or_default();
    let mut previous = TypedExpression {
        kind: "literal".to_owned(),
        value: "1'b1".to_owned(),
        width: 1,
        location: source.clone(),
        ..TypedExpression::default()
    };
    for stage in 0..maximum_delay {
        previous = append_history_stage(
            model,
            &mut names,
            history_valid_name(stage),
            "history_valid",
            &source,
            previous,
        )?;
    }
    for guard in &mut model.history_guards {
        if guard.valid_signal.is_empty() {
            let delay = guard.delay as usize;
            guard.state_chain = (0..delay).map(history_valid_name).collect();
            guard.valid_signal = guard.state_chain.last()?.clone();
        }
    }
    for property in &mut properties {
        for (delay, signal) in [
            (
                property.history_guard_delay,
                &mut property.history_guard_signal,
            ),
            (
                property.antecedent_history_guard_delay,
                &mut property.antecedent_history_guard_signal,
            ),
            (
                property.consequent_history_guard_delay,
                &mut property.consequent_history_guard_signal,
            ),
        ] {
            if delay != 0 && signal.is_empty() {
                signal.clone_from(
                    &model
                        .history_guards
                        .iter()
                        .find(|guard| guard.clock == property.clock && guard.delay == delay)?
                        .valid_signal,
                );
            }
        }
    }
    model.properties = properties;
    Some(())
}

fn reserve_history_guards(guards: &mut Vec<TIRHistoryGuard>, property: &TIRProperty) {
    for delay in [
        property.history_guard_delay,
        property.antecedent_history_guard_delay,
        property.consequent_history_guard_delay,
    ] {
        if delay != 0
            && !guards
                .iter()
                .any(|guard| guard.clock == property.clock && guard.delay == delay)
        {
            guards.push(TIRHistoryGuard {
                clock: property.clock.clone(),
                delay,
                valid_signal: String::new(),
                state_chain: Vec::new(),
            });
        }
    }
}

fn append_history_stage(
    model: &mut TIRModule,
    names: &mut HashSet<String>,
    name: String,
    role: &str,
    source: &SourceLocation,
    expression: TypedExpression,
) -> Option<TypedExpression> {
    if !names.insert(name.clone()) {
        return None;
    }
    let signal = TIRSignal {
        name: name.clone(),
        role: role.to_owned(),
        width: 1,
        location: source.clone(),
        ..TIRSignal::default()
    };
    model.next_state_equations.push(TIREquation {
        target: name,
        target_width: 1,
        expression,
        location: source.clone(),
        ..TIREquation::default()
    });
    let reference = scalar_signal_reference(&signal.name, &signal, source.clone());
    model.signals.push(signal);
    Some(reference)
}

type ParsedModuleRef<'a> = (&'a ParsedSource, &'a ParsedModuleSyntax);

struct HierarchicalLowering<'a> {
    modules: &'a HashMap<String, ParsedModuleRef<'a>>,
    active_modules: Vec<String>,
    model: TIRModule,
    driven_signals: HashSet<String>,
    assumption_scope: AssumptionScope,
}

fn lower_hierarchical_assignments(
    project: &Project,
    parsed: &[ParsedSource],
    assumption_scope: AssumptionScope,
) -> Option<TIRModule> {
    let mut modules = HashMap::<String, ParsedModuleRef<'_>>::new();
    for source in parsed {
        for syntax in &source.modules {
            if modules
                .insert(syntax.header.name.clone(), (source, syntax))
                .is_some()
            {
                return None;
            }
        }
    }
    let top = *modules.get(&project.top)?;
    let top_signals = hierarchical_module_signals(top.1, &top.0.tokens)?;
    let mut lowering = HierarchicalLowering {
        modules: &modules,
        active_modules: Vec::new(),
        model: TIRModule {
            semantic_profile: project.profile.clone(),
            input_hash: canonical_source_digest(project)?,
            name: project.top.clone(),
            ..TIRModule::default()
        },
        driven_signals: HashSet::new(),
        assumption_scope,
    };
    lower_hierarchy_region(&mut lowering, top, &top_signals)?;
    Some(lowering.model)
}

fn lower_hierarchy_region<'a>(
    lowering: &mut HierarchicalLowering<'a>,
    (source, syntax): ParsedModuleRef<'a>,
    local_signals: &[TIRSignal],
) -> Option<()> {
    let mut aliases = HashMap::new();
    for signal in local_signals {
        let expression = scalar_signal_reference(&signal.name, signal, signal.location.clone());
        aliases.insert(signal.name.clone(), expression);
        lowering.model.signals.push(signal.clone());
    }

    lower_hierarchical_module(lowering, (source, syntax), "", local_signals, &aliases)?;

    if lowering
        .model
        .signals
        .iter()
        .any(|signal| signal.role != "input" && !lowering.driven_signals.contains(&signal.name))
        || !combinational_equations_are_acyclic(
            &lowering.model.signals,
            &lowering.model.combinational_equations,
        )
    {
        return None;
    }
    lower_direct_assertions(
        &mut lowering.model,
        syntax,
        &source.tokens,
        local_signals,
        &HashMap::new(),
        lowering.assumption_scope,
    )?;
    let assumption_scope = lowering.assumption_scope;
    let mut property_names = HashSet::new();
    if lowering.model.properties.iter().any(|property| {
        !property_names.insert(property.name.as_str())
            || !(matches!(property.kind.as_str(), "assert" | "cover")
                || (property.kind == "assume" && assumption_scope == AssumptionScope::Bounded))
            || (assumption_scope == AssumptionScope::Direct
                && (property.history_guard_delay != 0 || !is_direct_hierarchy_property(property)))
            || std::iter::once(&property.antecedent)
                .chain(property.consequent.iter())
                .flat_map(|sequence| &sequence.terms)
                .any(|term| term.repeat_min != term.repeat_max)
    }) {
        return None;
    }
    finalize_sampled_history(&mut lowering.model, &HashMap::new())?;
    Some(())
}

fn hierarchical_module_signals(
    syntax: &ParsedModuleSyntax,
    tokens: &[Token],
) -> Option<Vec<TIRSignal>> {
    if syntax.header.parameter_port_list_present
        || !syntax.header.parameters.is_empty()
        || !syntax.body.localparams.is_empty()
        || !syntax.body.processes.is_empty()
        || !syntax.body.typedefs.is_empty()
    {
        return None;
    }
    let mut signals = Vec::new();
    let mut names = HashSet::new();
    for port in &syntax.header.ports {
        if !names.insert(port.name.clone())
            || port.direction.is_none()
            || port.type_name.is_some()
            || port.is_signed
            || port.default_value.is_some()
            || !matches!(port.scalar_type, Some(ScalarType::Logic | ScalarType::Bit))
        {
            return None;
        }
        let (width, left, right) =
            simple_packed_shape(&port.packed_ranges, &port.unpacked_ranges, tokens)?;
        let role = match port.direction? {
            PortDirection::Input => "input",
            PortDirection::Output => "output",
            PortDirection::Inout => return None,
        };
        signals.push(TIRSignal {
            name: port.name.clone(),
            width,
            is_signed: false,
            role: role.to_owned(),
            location: port.location.clone(),
            packed_left_index: left,
            packed_right_index: right,
            ..TIRSignal::default()
        });
    }
    for declaration in &syntax.body.signals {
        if !names.insert(declaration.name.clone())
            || declaration.type_name.is_some()
            || declaration.is_signed
            || !matches!(
                declaration.scalar_type,
                Some(ScalarType::Logic | ScalarType::Bit)
            )
        {
            return None;
        }
        let (width, left, right) = simple_packed_shape(
            &declaration.packed_ranges,
            &declaration.unpacked_ranges,
            tokens,
        )?;
        signals.push(TIRSignal {
            name: declaration.name.clone(),
            width,
            is_signed: false,
            role: "internal".to_owned(),
            location: declaration.location.clone(),
            packed_left_index: left,
            packed_right_index: right,
            ..TIRSignal::default()
        });
    }
    Some(signals)
}

fn lower_hierarchical_module<'a>(
    lowering: &mut HierarchicalLowering<'a>,
    module: ParsedModuleRef<'a>,
    instance_path: &str,
    local_signals: &[TIRSignal],
    aliases: &HashMap<String, TypedExpression>,
) -> Option<()> {
    let (source, syntax) = module;
    let module_name = &syntax.header.name;
    if lowering.active_modules.len() >= 128 || lowering.active_modules.contains(module_name) {
        return None;
    }
    lowering.active_modules.push(module_name.clone());

    for assignment in &syntax.body.continuous_assignments {
        let target_name = single_identifier(assignment.lvalue, &source.tokens)?;
        let local_target = local_signals
            .iter()
            .find(|signal| signal.name == target_name)?;
        if local_target.role == "input" {
            return None;
        }
        if local_target.role == "internal"
            && syntax.body.signals.iter().any(|declaration| {
                declaration.name == target_name && declaration.storage == SignalStorageSyntax::Reg
            })
        {
            return None;
        }
        let target = aliases.get(target_name)?;
        if target.kind != "signal"
            || target.width != local_target.width
            || !lowering.driven_signals.insert(target.value.clone())
        {
            return None;
        }
        let expression = if local_target.width == 1 {
            lower_scalar_expression(assignment.expression, &source.tokens, local_signals)?
        } else {
            lower_direct_signal_expression(assignment.expression, &source.tokens, local_signals)?
        };
        let expression = if instance_path.is_empty() {
            expression
        } else {
            substitute_scalar_aliases(expression, aliases, local_signals)?
        };
        if expression.width != local_target.width {
            return None;
        }
        lowering.model.combinational_equations.push(TIREquation {
            target: target.value.clone(),
            target_width: target.width,
            expression,
            location: assignment.location.clone(),
            falling_edge: false,
            four_state_async_reset: None,
        });
    }

    let mut instance_names = HashSet::new();
    for instance in &syntax.body.instances {
        if !instance_names.insert(instance.instance_name.clone())
            || !instance.parameter_overrides.is_empty()
            || instance.wildcard_port_connection
        {
            return None;
        }
        let (child_source, child_syntax) = *lowering.modules.get(&instance.module_type)?;
        let child_signals = hierarchical_module_signals(child_syntax, &child_source.tokens)?;
        let connections_are_named = instance
            .port_connections
            .first()
            .is_some_and(|connection| connection.formal_name.is_some());
        if instance
            .port_connections
            .iter()
            .any(|connection| connection.formal_name.is_some() != connections_are_named)
            || instance.port_connections.len() != child_syntax.header.ports.len()
        {
            return None;
        }
        let child_path = if instance_path.is_empty() {
            instance.instance_name.clone()
        } else {
            format!("{instance_path}.{}", instance.instance_name)
        };
        let mut child_aliases = HashMap::new();
        let mut connected_ports = HashSet::new();
        for (position, port) in child_syntax.header.ports.iter().enumerate() {
            let connection = if connections_are_named {
                let formal = port.name.as_str();
                instance
                    .port_connections
                    .iter()
                    .find(|connection| connection.formal_name.as_deref() == Some(formal))?
            } else {
                instance.port_connections.get(position)?
            };
            if !connected_ports.insert(port.name.clone()) {
                return None;
            }
            let formal_signal = child_signals
                .iter()
                .find(|signal| signal.name == port.name)?;
            let actual = match port.direction? {
                PortDirection::Input => {
                    let expression = if formal_signal.width == 1 {
                        lower_scalar_expression(connection.actual, &source.tokens, local_signals)?
                    } else {
                        lower_direct_signal_expression(
                            connection.actual,
                            &source.tokens,
                            local_signals,
                        )?
                    };
                    if instance_path.is_empty() {
                        expression
                    } else {
                        substitute_scalar_aliases(expression, aliases, local_signals)?
                    }
                }
                PortDirection::Output => {
                    let parent_signal = single_identifier(connection.actual, &source.tokens)?;
                    let parent_local = local_signals
                        .iter()
                        .find(|signal| signal.name == parent_signal)?;
                    if parent_local.role == "input" {
                        return None;
                    }
                    let expression = if formal_signal.width == 1 {
                        lower_scalar_expression(connection.actual, &source.tokens, local_signals)?
                    } else {
                        lower_direct_signal_expression(
                            connection.actual,
                            &source.tokens,
                            local_signals,
                        )?
                    };
                    if instance_path.is_empty() {
                        expression
                    } else {
                        substitute_scalar_aliases(expression, aliases, local_signals)?
                    }
                }
                PortDirection::Inout => return None,
            };
            if actual.width != formal_signal.width
                || (port.direction == Some(PortDirection::Output) && actual.kind != "signal")
            {
                return None;
            }
            child_aliases.insert(port.name.clone(), actual);
        }

        if !child_syntax.body.instances.is_empty() {
            let mut region = HierarchicalLowering {
                modules: lowering.modules,
                active_modules: lowering.active_modules.clone(),
                model: TIRModule {
                    semantic_profile: lowering.model.semantic_profile.clone(),
                    ..TIRModule::default()
                },
                driven_signals: HashSet::new(),
                assumption_scope: lowering.assumption_scope,
            };
            lower_hierarchy_region(&mut region, (child_source, child_syntax), &child_signals)?;
            import_hierarchy_region(lowering, region.model, &child_path, &child_aliases)?;
            continue;
        }

        let port_names: HashSet<&str> = child_syntax
            .header
            .ports
            .iter()
            .map(|port| port.name.as_str())
            .collect();
        for signal in &child_signals {
            if port_names.contains(signal.name.as_str()) {
                continue;
            }
            let flat_name = format!("{child_path}.{}", signal.name);
            if lowering
                .model
                .signals
                .iter()
                .any(|existing| existing.name == flat_name)
            {
                return None;
            }
            let mut flat_signal = signal.clone();
            flat_signal.name.clone_from(&flat_name);
            lowering.model.signals.push(flat_signal.clone());
            child_aliases.insert(
                signal.name.clone(),
                scalar_signal_reference(&flat_name, &flat_signal, signal.location.clone()),
            );
        }
        lower_hierarchical_module(
            lowering,
            (child_source, child_syntax),
            &child_path,
            &child_signals,
            &child_aliases,
        )?;
    }
    if !instance_path.is_empty() && !syntax.body.properties.is_empty() {
        lower_child_hierarchy_properties(lowering, module, instance_path, local_signals, aliases)?;
    }
    lowering.active_modules.pop();
    Some(())
}

fn is_direct_hierarchy_property(property: &TIRProperty) -> bool {
    property.consequent.is_none()
        && matches!(property.antecedent.terms.as_slice(), [term]
            if term.delay_from_previous == 0 && term.repeat_min == 1 && term.repeat_max == 1)
}

fn import_hierarchy_region(
    parent: &mut HierarchicalLowering<'_>,
    mut child: TIRModule,
    path: &str,
    ports: &HashMap<String, TypedExpression>,
) -> Option<()> {
    let inputs: HashSet<_> = child
        .signals
        .iter()
        .filter(|signal| signal.role == "input")
        .map(|signal| signal.name.clone())
        .collect();
    let qualified = |name: &str| format!("{path}.{name}");
    let target = |name: &str| {
        ports
            .get(name)
            .map_or_else(|| qualified(name), |port| port.value.clone())
    };
    let rewrite = |expression: &mut TypedExpression| {
        rewrite_imported_expression(expression, path, ports, &inputs);
        Some(())
    };
    // History data is qualified only when its first stage samples a top-level input.
    for equation in &child.next_state_equations {
        if equation.expression.kind == "signal" && inputs.contains(&equation.expression.value) {
            let actual = ports.get(&equation.expression.value)?;
            if actual.kind != "signal"
                || !parent.model.signals.iter().any(|signal| {
                    signal.name == actual.value && signal.role == "input" && signal.width == 1
                })
                || child.clocks.iter().any(|clock| {
                    ports
                        .get(clock)
                        .is_some_and(|port| port.value == actual.value)
                })
            {
                return None;
            }
        }
    }
    for mut signal in child.signals.drain(..) {
        if ports.contains_key(&signal.name) {
            continue;
        }
        signal.name = qualified(&signal.name);
        if parent
            .model
            .signals
            .iter()
            .any(|other| other.name == signal.name)
        {
            return None;
        }
        parent.model.signals.push(signal);
    }
    for (equations, destination) in [
        (
            child.combinational_equations,
            &mut parent.model.combinational_equations,
        ),
        (
            child.next_state_equations,
            &mut parent.model.next_state_equations,
        ),
    ] {
        for mut equation in equations {
            equation.target = target(&equation.target);
            if !parent.driven_signals.insert(equation.target.clone()) {
                return None;
            }
            rewrite(&mut equation.expression)?;
            destination.push(equation);
        }
    }
    for clock in &child.clocks {
        let actual = ports.get(clock)?;
        register_hierarchy_clock(&mut parent.model, actual)?;
    }
    for mut property in child.properties {
        property.name = qualified(&property.name);
        property
            .clock
            .clone_from(&ports.get(&property.clock)?.value);
        rewrite_hierarchy_property(&mut property, rewrite)?;
        for signal in [
            &mut property.history_guard_signal,
            &mut property.antecedent_history_guard_signal,
            &mut property.consequent_history_guard_signal,
        ] {
            if !signal.is_empty() {
                *signal = qualified(signal);
            }
        }
        parent.model.properties.push(property);
    }
    for mut guard in child.history_guards {
        guard.clock.clone_from(&ports.get(&guard.clock)?.value);
        guard.valid_signal = qualified(&guard.valid_signal);
        for state in &mut guard.state_chain {
            *state = qualified(state);
        }
        parent.model.history_guards.push(guard);
    }
    Some(())
}

fn rewrite_imported_expression(
    expression: &mut TypedExpression,
    path: &str,
    ports: &HashMap<String, TypedExpression>,
    inputs: &HashSet<String>,
) {
    if expression.kind == "signal" {
        if let Some(port) = ports.get(&expression.value) {
            if inputs.contains(&expression.value) {
                *expression = port.clone();
            } else {
                expression.value.clone_from(&port.value);
            }
            return;
        }
    }
    if matches!(expression.kind.as_str(), "signal" | "history_ref") {
        expression.value = format!("{path}.{}", expression.value);
    }
    for operand in &mut expression.operands {
        rewrite_imported_expression(operand, path, ports, inputs);
    }
}

fn rewrite_hierarchy_property(
    property: &mut TIRProperty,
    rewrite: impl Fn(&mut TypedExpression) -> Option<()>,
) -> Option<()> {
    for sequence in std::iter::once(&mut property.antecedent).chain(&mut property.consequent) {
        for predicate in sequence
            .terms
            .iter_mut()
            .map(|term| &mut term.predicate)
            .chain(
                sequence
                    .automaton
                    .transitions
                    .iter_mut()
                    .map(|transition| &mut transition.predicate),
            )
        {
            rewrite(predicate)?;
        }
    }
    Some(())
}

fn register_hierarchy_clock(model: &mut TIRModule, actual: &TypedExpression) -> Option<()> {
    if actual.kind != "signal"
        || !model.signals.iter().any(|signal| {
            signal.name == actual.value && signal.role == "input" && signal.width == 1
        })
    {
        return None;
    }
    match model.clocks.as_slice() {
        [] => model.clocks.push(actual.value.clone()),
        [previous] if previous == &actual.value => {}
        _ => return None,
    }
    Some(())
}

fn lower_child_hierarchy_properties(
    lowering: &mut HierarchicalLowering<'_>,
    (source, syntax): ParsedModuleRef<'_>,
    instance_path: &str,
    local_signals: &[TIRSignal],
    aliases: &HashMap<String, TypedExpression>,
) -> Option<()> {
    let mut local = TIRModule {
        semantic_profile: lowering.model.semantic_profile.clone(),
        signals: local_signals.to_vec(),
        ..TIRModule::default()
    };
    lower_direct_assertions(
        &mut local,
        syntax,
        &source.tokens,
        local_signals,
        &HashMap::new(),
        if lowering.assumption_scope == AssumptionScope::Bounded {
            AssumptionScope::Bounded
        } else {
            AssumptionScope::None
        },
    )?;
    let [clock] = local.clocks.as_slice() else {
        return None;
    };
    let clock = aliases.get(clock)?;
    register_hierarchy_clock(&mut lowering.model, clock)?;
    for mut property in local.properties {
        property.name = format!("{instance_path}.{}", property.name);
        property.clock.clone_from(&clock.value);
        rewrite_hierarchy_property(&mut property, |predicate| {
            *predicate =
                substitute_scalar_aliases(std::mem::take(predicate), aliases, local_signals)?;
            Some(())
        })?;
        reserve_history_guards(&mut lowering.model.history_guards, &property);
        lowering.model.properties.push(property);
    }
    Some(())
}

fn scalar_signal_reference(
    name: &str,
    signal: &TIRSignal,
    location: SourceLocation,
) -> TypedExpression {
    TypedExpression {
        kind: "signal".to_owned(),
        value: name.to_owned(),
        width: signal.width,
        is_signed: signal.is_signed,
        location,
        operands: Vec::new(),
        enum_type: None,
        module_capture: false,
    }
}

fn lower_direct_signal_expression(
    span: ExpressionSpan,
    tokens: &[Token],
    signals: &[TIRSignal],
) -> Option<TypedExpression> {
    let name = single_identifier(span, tokens)?;
    let signal = signals.iter().find(|signal| signal.name == name)?;
    if !matches!(
        signal.role.as_str(),
        "input" | "internal" | "output" | "state"
    ) {
        return None;
    }
    Some(scalar_signal_reference(
        name,
        signal,
        tokens.get(span.first_token)?.location.clone(),
    ))
}

fn substitute_scalar_aliases(
    mut expression: TypedExpression,
    aliases: &HashMap<String, TypedExpression>,
    local_signals: &[TIRSignal],
) -> Option<TypedExpression> {
    if expression.kind == "signal" {
        let mut replacement = aliases.get(&expression.value)?.clone();
        if local_signals
            .iter()
            .any(|signal| signal.name == expression.value && signal.role != "input")
        {
            replacement.location = expression.location;
        }
        return Some(replacement);
    }
    expression.operands = expression
        .operands
        .into_iter()
        .map(|operand| substitute_scalar_aliases(operand, aliases, local_signals))
        .collect::<Option<Vec<_>>>()?;
    Some(expression)
}

fn combinational_equations_are_acyclic(signals: &[TIRSignal], equations: &[TIREquation]) -> bool {
    let driven: HashSet<&str> = equations
        .iter()
        .map(|equation| equation.target.as_str())
        .collect();
    if driven.len() != equations.len() {
        return false;
    }

    let roles: HashMap<&str, &str> = signals
        .iter()
        .map(|signal| (signal.name.as_str(), signal.role.as_str()))
        .collect();
    let mut indegree: HashMap<&str, usize> = driven.iter().map(|target| (*target, 0)).collect();
    let mut dependents: HashMap<&str, Vec<&str>> = HashMap::new();
    for equation in equations {
        let mut dependencies = HashSet::new();
        collect_signal_dependencies(&equation.expression, &mut dependencies);
        for dependency in dependencies {
            let Some(role) = roles.get(dependency) else {
                return false;
            };
            if matches!(*role, "input" | "state") {
                continue;
            }
            if !driven.contains(dependency) {
                return false;
            }
            let Some(count) = indegree.get_mut(equation.target.as_str()) else {
                return false;
            };
            *count += 1;
            dependents
                .entry(dependency)
                .or_default()
                .push(equation.target.as_str());
        }
    }

    let mut ready: VecDeque<&str> = indegree
        .iter()
        .filter_map(|(target, count)| (*count == 0).then_some(*target))
        .collect();
    let mut visited = 0;
    while let Some(signal) = ready.pop_front() {
        visited += 1;
        for dependent in dependents.get(signal).into_iter().flatten() {
            let Some(count) = indegree.get_mut(dependent) else {
                return false;
            };
            *count -= 1;
            if *count == 0 {
                ready.push_back(dependent);
            }
        }
    }
    visited == driven.len()
}

fn collect_signal_dependencies<'a>(
    expression: &'a TypedExpression,
    dependencies: &mut HashSet<&'a str>,
) {
    if expression.kind == "signal" {
        dependencies.insert(expression.value.as_str());
    }
    for operand in &expression.operands {
        collect_signal_dependencies(operand, dependencies);
    }
}

fn single_identifier(span: ExpressionSpan, tokens: &[Token]) -> Option<&str> {
    if span.after_last_token != span.first_token.checked_add(1)? {
        return None;
    }
    let token = tokens.get(span.first_token)?;
    if token.kind != TokenKind::Identifier {
        return None;
    }
    std::str::from_utf8(&token.text).ok()
}

fn scalar_nonblocking_assignment<'a>(
    statement: &StatementSyntax,
    tokens: &'a [Token],
) -> Option<(&'a str, ExpressionSpan)> {
    let StatementSyntax::Assignment {
        lvalue,
        operator,
        expression,
        ..
    } = statement
    else {
        return None;
    };
    if operator != "<=" {
        return None;
    }
    Some((single_identifier(*lvalue, tokens)?, *expression))
}

fn single_statement_body(statement: &StatementSyntax) -> Option<&StatementSyntax> {
    match statement {
        StatementSyntax::Assignment { .. } => Some(statement),
        StatementSyntax::Block {
            label: None,
            local_declarations,
            statements,
            ..
        } if local_declarations.is_empty() && statements.len() == 1 => statements.first(),
        _ => None,
    }
}

fn scalar_blocking_assignment<'a>(
    statement: &StatementSyntax,
    tokens: &'a [Token],
) -> Option<(&'a str, ExpressionSpan)> {
    let StatementSyntax::Assignment {
        lvalue,
        operator,
        expression,
        ..
    } = statement
    else {
        return None;
    };
    if operator != "=" {
        return None;
    }
    Some((single_identifier(*lvalue, tokens)?, *expression))
}

fn combinational_process_statements(statement: &StatementSyntax) -> Option<Vec<&StatementSyntax>> {
    match statement {
        StatementSyntax::Assignment { .. }
        | StatementSyntax::If { .. }
        | StatementSyntax::Case { .. } => Some(vec![statement]),
        StatementSyntax::Block {
            label: None,
            local_declarations,
            statements,
            ..
        } if local_declarations.is_empty() => Some(statements.iter().collect()),
        _ => None,
    }
}

/// Lower a complete combinational assignment tree for one target. Unlike the
/// clocked lowering, a missing `else` or `case` default is rejected because it
/// would infer storage rather than define a combinational value.
fn combinational_scalar_update<'a>(
    statement: &StatementSyntax,
    tokens: &'a [Token],
) -> Option<(&'a str, ClockedScalarUpdate)> {
    let statement = single_statement_body(statement).unwrap_or(statement);
    match statement {
        StatementSyntax::Assignment { .. } => {
            let (target, expression) = scalar_blocking_assignment(statement, tokens)?;
            Some((target, ClockedScalarUpdate::Direct(expression)))
        }
        StatementSyntax::If {
            location,
            qualifier,
            condition,
            then_statement,
            else_statement: Some(else_statement),
        } if qualifier.is_none() => {
            let (target, when_true) = combinational_scalar_update(then_statement, tokens)?;
            let (else_target, when_false) = combinational_scalar_update(else_statement, tokens)?;
            if target != else_target {
                return None;
            }
            Some((
                target,
                ClockedScalarUpdate::If {
                    condition: *condition,
                    when_true: Box::new(when_true),
                    when_false: Box::new(when_false),
                    location: location.clone(),
                },
            ))
        }
        StatementSyntax::Case {
            location,
            kind,
            qualifier,
            selector,
            items,
        } if qualifier.is_none()
            && matches!(kind, CaseKindSyntax::Case | CaseKindSyntax::CaseZ) =>
        {
            let mut target_name = None;
            let mut default = None;
            let mut arms = Vec::with_capacity(items.len().saturating_sub(1));
            for item in items {
                let (target, update) = combinational_scalar_update(&item.statement, tokens)?;
                if target_name.is_some_and(|previous| previous != target) {
                    return None;
                }
                target_name = Some(target);
                if item.is_default {
                    if !item.labels.is_empty() || default.is_some() {
                        return None;
                    }
                    default = Some(Box::new(update));
                } else {
                    if item.labels.is_empty() {
                        return None;
                    }
                    for label in &item.labels {
                        arms.push((*label, update.clone(), item.location.clone()));
                    }
                }
            }
            Some((
                target_name?,
                ClockedScalarUpdate::Case {
                    selector: *selector,
                    arms,
                    default: default?,
                    location: location.clone(),
                    casez: matches!(kind, CaseKindSyntax::CaseZ),
                },
            ))
        }
        _ => None,
    }
}

fn combinational_update_reads_targets(
    update: &ClockedScalarUpdate,
    targets: &HashSet<String>,
    tokens: &[Token],
) -> bool {
    let span_reads_target = |span: ExpressionSpan| {
        tokens
            .get(span.first_token..span.after_last_token)
            .is_some_and(|expression| {
                expression.iter().any(|token| {
                    token.kind == TokenKind::Identifier
                        && std::str::from_utf8(&token.text).is_ok_and(|name| targets.contains(name))
                })
            })
    };
    match update {
        ClockedScalarUpdate::Direct(expression) => span_reads_target(*expression),
        ClockedScalarUpdate::Hold => true,
        ClockedScalarUpdate::If {
            condition,
            when_true,
            when_false,
            ..
        } => {
            span_reads_target(*condition)
                || combinational_update_reads_targets(when_true, targets, tokens)
                || combinational_update_reads_targets(when_false, targets, tokens)
        }
        ClockedScalarUpdate::Case {
            selector,
            arms,
            default,
            ..
        } => {
            span_reads_target(*selector)
                || arms.iter().any(|(label, update, _)| {
                    span_reads_target(*label)
                        || combinational_update_reads_targets(update, targets, tokens)
                })
                || combinational_update_reads_targets(default, targets, tokens)
        }
    }
}

#[derive(Clone)]
enum ClockedScalarUpdate {
    Direct(ExpressionSpan),
    Hold,
    If {
        condition: ExpressionSpan,
        when_true: Box<ClockedScalarUpdate>,
        when_false: Box<ClockedScalarUpdate>,
        location: SourceLocation,
    },
    Case {
        selector: ExpressionSpan,
        arms: Vec<(ExpressionSpan, ClockedScalarUpdate, SourceLocation)>,
        default: Box<ClockedScalarUpdate>,
        location: SourceLocation,
        casez: bool,
    },
}

fn is_clocked_assignment_tree(update: &ClockedScalarUpdate) -> bool {
    match update {
        ClockedScalarUpdate::Direct(_) | ClockedScalarUpdate::Hold => true,
        ClockedScalarUpdate::If {
            when_true,
            when_false,
            ..
        } => is_clocked_assignment_tree(when_true) && is_clocked_assignment_tree(when_false),
        ClockedScalarUpdate::Case { .. } => false,
    }
}

fn compose_clocked_assignment(
    update: &ClockedScalarUpdate,
    writes_target: bool,
    previous: &ClockedScalarUpdate,
    previous_size: usize,
    remaining: &mut usize,
) -> Option<ClockedScalarUpdate> {
    match update {
        ClockedScalarUpdate::Direct(_) if writes_target => {
            *remaining = remaining.checked_sub(1)?;
            Some(update.clone())
        }
        ClockedScalarUpdate::Direct(_) | ClockedScalarUpdate::Hold => {
            *remaining = remaining.checked_sub(previous_size)?;
            Some(previous.clone())
        }
        ClockedScalarUpdate::If {
            condition,
            when_true,
            when_false,
            location,
        } => {
            *remaining = remaining.checked_sub(1)?;
            let when_true = compose_clocked_assignment(
                when_true,
                writes_target,
                previous,
                previous_size,
                remaining,
            )?;
            let when_false = compose_clocked_assignment(
                when_false,
                writes_target,
                previous,
                previous_size,
                remaining,
            )?;
            Some(ClockedScalarUpdate::If {
                condition: *condition,
                when_true: Box::new(when_true),
                when_false: Box::new(when_false),
                location: location.clone(),
            })
        }
        ClockedScalarUpdate::Case { .. } => None,
    }
}

fn clocked_scalar_update<'a>(
    statement: &StatementSyntax,
    tokens: &'a [Token],
) -> Option<(&'a str, ClockedScalarUpdate)> {
    match statement {
        StatementSyntax::Assignment { .. } => {
            let (target, expression) = scalar_nonblocking_assignment(statement, tokens)?;
            Some((target, ClockedScalarUpdate::Direct(expression)))
        }
        StatementSyntax::If {
            location,
            qualifier,
            condition,
            then_statement,
            else_statement,
        } if qualifier.is_none() => {
            let (target, when_true) = clocked_scalar_update(then_statement, tokens)?;
            let when_false = if let Some(else_statement) = else_statement {
                let (else_target, update) = clocked_scalar_update(else_statement, tokens)?;
                if target != else_target {
                    return None;
                }
                update
            } else {
                ClockedScalarUpdate::Hold
            };
            Some((
                target,
                ClockedScalarUpdate::If {
                    condition: *condition,
                    when_true: Box::new(when_true),
                    when_false: Box::new(when_false),
                    location: location.clone(),
                },
            ))
        }
        StatementSyntax::Case {
            location,
            kind,
            qualifier,
            selector,
            items,
        } if qualifier.is_none()
            && matches!(kind, CaseKindSyntax::Case | CaseKindSyntax::CaseZ) =>
        {
            let mut target_name = None;
            let mut default = None;
            let mut arms = Vec::with_capacity(items.len().saturating_sub(1));
            for item in items {
                let (target, expression) = scalar_nonblocking_assignment(&item.statement, tokens)?;
                if target_name.is_some_and(|previous| previous != target) {
                    return None;
                }
                target_name = Some(target);
                let update = ClockedScalarUpdate::Direct(expression);
                if item.is_default {
                    if !item.labels.is_empty() || default.is_some() {
                        return None;
                    }
                    default = Some(Box::new(update));
                } else {
                    if item.labels.is_empty() {
                        return None;
                    }
                    for label in &item.labels {
                        arms.push((*label, update.clone(), item.location.clone()));
                    }
                }
            }
            Some((
                target_name?,
                ClockedScalarUpdate::Case {
                    selector: *selector,
                    arms,
                    default: default?,
                    location: location.clone(),
                    casez: matches!(kind, CaseKindSyntax::CaseZ),
                },
            ))
        }
        _ => None,
    }
}

fn lower_clocked_scalar_update_with_constants(
    update: ClockedScalarUpdate,
    target: &str,
    target_width: u64,
    process_location: &SourceLocation,
    tokens: &[Token],
    signals: &[TIRSignal],
    constants: &HashMap<String, i64>,
) -> Option<TypedExpression> {
    match update {
        ClockedScalarUpdate::Direct(span) => lower_state_assignment_expression_with_constants(
            span,
            target_width,
            tokens,
            signals,
            constants,
        ),
        ClockedScalarUpdate::Hold => {
            let state = signals.iter().find(|signal| signal.name == target)?;
            if state.width != target_width {
                return None;
            }
            Some(TypedExpression {
                kind: "signal".to_owned(),
                value: target.to_owned(),
                width: target_width,
                is_signed: state.is_signed,
                location: process_location.clone(),
                operands: Vec::new(),
                enum_type: None,
                module_capture: false,
            })
        }
        ClockedScalarUpdate::If {
            condition,
            when_true,
            when_false,
            location,
        } => {
            let condition =
                lower_scalar_expression_with_constants(condition, tokens, signals, constants)?;
            let when_true = lower_clocked_scalar_update_with_constants(
                *when_true,
                target,
                target_width,
                process_location,
                tokens,
                signals,
                constants,
            )?;
            let when_false = lower_clocked_scalar_update_with_constants(
                *when_false,
                target,
                target_width,
                process_location,
                tokens,
                signals,
                constants,
            )?;
            if condition.width != 1
                || when_true.width != target_width
                || when_false.width != target_width
            {
                return None;
            }
            Some(TypedExpression {
                kind: "conditional".to_owned(),
                value: "if".to_owned(),
                width: target_width,
                is_signed: false,
                location,
                operands: vec![condition, when_true, when_false],
                enum_type: None,
                module_capture: false,
            })
        }
        ClockedScalarUpdate::Case {
            selector,
            arms,
            default,
            location,
            casez,
        } => {
            let selector =
                lower_packed_expression_with_constants(selector, tokens, signals, constants)?;
            if casez && (selector.is_signed || !(1..=64).contains(&selector.width)) {
                return None;
            }
            let mut fallback = lower_clocked_scalar_update_with_constants(
                *default,
                target,
                target_width,
                process_location,
                tokens,
                signals,
                constants,
            )?;
            for (label, branch, item_location) in arms.into_iter().rev() {
                let branch = lower_clocked_scalar_update_with_constants(
                    branch,
                    target,
                    target_width,
                    process_location,
                    tokens,
                    signals,
                    constants,
                )?;
                if branch.width != target_width {
                    return None;
                }
                let condition = if casez {
                    lower_casez_match(&selector, label, &item_location, tokens)?
                } else {
                    let mut label =
                        lower_packed_expression_with_constants(label, tokens, signals, constants)?;
                    let common_width = selector.width.max(label.width);
                    let mut case_selector = selector.clone();
                    if label.width != selector.width {
                        if constants.is_empty() {
                            return None;
                        }
                        label = resize_expression_width(label, common_width)?;
                        case_selector = resize_expression_width(case_selector, common_width)?;
                    }
                    if case_selector.is_signed || label.is_signed {
                        return None;
                    }
                    TypedExpression {
                        kind: "binary".to_owned(),
                        value: "==".to_owned(),
                        width: 1,
                        is_signed: false,
                        location: item_location,
                        operands: vec![case_selector, label],
                        enum_type: None,
                        module_capture: false,
                    }
                };
                fallback = TypedExpression {
                    kind: "conditional".to_owned(),
                    value: "case".to_owned(),
                    width: target_width,
                    is_signed: false,
                    location: location.clone(),
                    operands: vec![condition, branch, fallback],
                    enum_type: None,
                    module_capture: false,
                };
            }
            Some(fallback)
        }
    }
}

fn lower_state_assignment_expression_with_constants(
    span: ExpressionSpan,
    target_width: u64,
    tokens: &[Token],
    signals: &[TIRSignal],
    constants: &HashMap<String, i64>,
) -> Option<TypedExpression> {
    let expression = lower_packed_expression_with_constants(span, tokens, signals, constants)?;
    resize_assignment_expression(expression, target_width, !constants.is_empty())
}

fn resize_assignment_expression(
    expression: TypedExpression,
    target_width: u64,
    allow_implicit_sizing: bool,
) -> Option<TypedExpression> {
    if expression.width == target_width {
        return Some(expression);
    }
    if !allow_implicit_sizing {
        return None;
    }
    resize_expression_width(expression, target_width)
}

fn lower_casez_match(
    selector: &TypedExpression,
    label: ExpressionSpan,
    location: &SourceLocation,
    tokens: &[Token],
) -> Option<TypedExpression> {
    if label.after_last_token != label.first_token + 1 {
        return None;
    }
    let token = tokens.get(label.first_token)?;
    if token.kind != TokenKind::Number {
        return None;
    }
    let spelling = std::str::from_utf8(&token.text).ok()?.to_ascii_lowercase();
    let quote = spelling.find('\'')?;
    if quote == 0 || quote + 2 >= spelling.len() {
        return None;
    }
    let literal_width = spelling[..quote].parse::<u64>().ok()?;
    if literal_width != selector.width || !(1..=64).contains(&literal_width) {
        return None;
    }
    let (base, bits_per_digit) = match spelling.as_bytes().get(quote + 1).copied()? {
        b'b' => (2_u32, 1_usize),
        b'o' => (8, 3),
        b'h' => (16, 4),
        _ => return None,
    };
    let digits = spelling.get(quote + 2..)?.replace('_', "");
    if digits.is_empty() {
        return None;
    }
    let mut pattern = PackedValue::new(literal_width as usize, 0).ok()?;
    let mut mask = PackedValue::new(literal_width as usize, 0).ok()?;
    let mut offset = 0_usize;
    for digit in digits.bytes().rev() {
        if matches!(digit, b'?' | b'z') {
            offset = offset.saturating_add(bits_per_digit);
            continue;
        }
        let value = match digit {
            b'0'..=b'9' => u32::from(digit - b'0'),
            b'a'..=b'f' => u32::from(digit - b'a' + 10),
            _ => return None,
        };
        if value >= base {
            return None;
        }
        for bit in 0..bits_per_digit {
            let position = offset.saturating_add(bit);
            if position < literal_width as usize {
                mask.set_bit(position).ok()?;
                if ((value >> bit) & 1) != 0 {
                    pattern.set_bit(position).ok()?;
                }
            }
        }
        offset = offset.saturating_add(bits_per_digit);
    }
    // A leading wildcard pads with wildcards, while a known digit pads with significant zeros.
    if !matches!(digits.as_bytes().first().copied()?, b'?' | b'z') {
        for bit in offset.min(literal_width as usize)..literal_width as usize {
            mask.set_bit(bit).ok()?;
        }
    }
    let format = |value: &PackedValue| {
        if value.fits(63) {
            value.to_uint64().ok().map(|number| number.to_string())
        } else {
            Some(format!("{}'h{}", literal_width, value.hex()))
        }
    };
    let pattern_value = format(&pattern)?;
    let mask_value = format(&mask)?;
    let literal = |value: String| TypedExpression {
        kind: "literal".to_owned(),
        value,
        width: literal_width,
        is_signed: false,
        location: token.location.clone(),
        operands: Vec::new(),
        enum_type: None,
        module_capture: false,
    };
    Some(TypedExpression {
        kind: "casez_match".to_owned(),
        value: "masked-equality".to_owned(),
        width: 1,
        is_signed: false,
        location: location.clone(),
        operands: vec![
            selector.clone(),
            literal(pattern_value),
            literal(mask_value),
        ],
        enum_type: None,
        module_capture: false,
    })
}

fn lower_scalar_expression(
    span: ExpressionSpan,
    tokens: &[Token],
    signals: &[TIRSignal],
) -> Option<TypedExpression> {
    let expression = lower_packed_expression(span, tokens, signals)?;
    (expression.width == 1).then_some(expression)
}

fn lower_scalar_expression_with_constants(
    span: ExpressionSpan,
    tokens: &[Token],
    signals: &[TIRSignal],
    constants: &HashMap<String, i64>,
) -> Option<TypedExpression> {
    let expression = lower_packed_expression_with_constants(span, tokens, signals, constants)?;
    (expression.width == 1).then_some(expression)
}

fn resize_expression_width(expression: TypedExpression, width: u64) -> Option<TypedExpression> {
    if !(1..=64).contains(&width) || expression.is_signed {
        return None;
    }
    if expression.width == width {
        return Some(expression);
    }
    Some(TypedExpression {
        kind: "assignment_resize".to_owned(),
        value: "assignment".to_owned(),
        width,
        is_signed: false,
        location: expression.location.clone(),
        operands: vec![expression],
        enum_type: None,
        module_capture: false,
    })
}

fn lower_packed_expression(
    span: ExpressionSpan,
    tokens: &[Token],
    signals: &[TIRSignal],
) -> Option<TypedExpression> {
    lower_packed_expression_with_constants(span, tokens, signals, &HashMap::new())
}

fn lower_packed_expression_with_constants(
    span: ExpressionSpan,
    tokens: &[Token],
    signals: &[TIRSignal],
    constants: &HashMap<String, i64>,
) -> Option<TypedExpression> {
    lower_packed_expression_for_profile(span, tokens, signals, constants, false)
}

fn lower_packed_expression_for_profile(
    span: ExpressionSpan,
    tokens: &[Token],
    signals: &[TIRSignal],
    constants: &HashMap<String, i64>,
    four_state: bool,
) -> Option<TypedExpression> {
    let mut parser = PackedExpressionParser {
        tokens,
        signals,
        constants,
        allow_implicit_sizing: !constants.is_empty()
            && constants.len()
                > signals
                    .iter()
                    .filter(|signal| signal.role == "enum_constant")
                    .count(),
        four_state,
        index: span.first_token,
        end: span.after_last_token,
    };
    let expression = parser.parse_binary(0)?;
    (parser.index == parser.end).then_some(expression)
}

struct PackedExpressionParser<'a> {
    tokens: &'a [Token],
    signals: &'a [TIRSignal],
    constants: &'a HashMap<String, i64>,
    allow_implicit_sizing: bool,
    four_state: bool,
    index: usize,
    end: usize,
}

fn packed_binary_precedence(operator: &[u8], four_state: bool) -> Option<u8> {
    Some(match operator {
        b"||" => 1,
        b"&&" => 2,
        b"|" => 3,
        b"^" | b"~^" | b"^~" => 4,
        b"&" => 5,
        b"==" | b"!=" => 6,
        b"===" | b"!==" if four_state => 6,
        b"<" | b"<=" | b">" | b">=" => 7,
        b"<<" | b">>" | b"<<<" | b">>>" if !four_state => 8,
        b"+" | b"-" => 9,
        b"*" | b"/" | b"%" => 10,
        b"**" if !four_state => 11,
        _ => return None,
    })
}

impl PackedExpressionParser<'_> {
    fn parse_binary(&mut self, minimum_precedence: u8) -> Option<TypedExpression> {
        let mut left = self.parse_primary()?;
        while self.index < self.end {
            let operator = self.tokens.get(self.index)?;
            let Some(precedence) = packed_binary_precedence(&operator.text, self.four_state) else {
                break;
            };
            if precedence < minimum_precedence {
                break;
            }
            let operator = operator.clone();
            self.index += 1;
            let operator_text = std::str::from_utf8(&operator.text).ok()?.to_owned();
            let shift = matches!(operator_text.as_str(), "<<" | ">>" | "<<<" | ">>>");
            let mut right = if shift {
                self.parse_shift_distance(precedence)?
            } else {
                self.parse_binary(precedence + 1)?
            };
            let comparison = matches!(
                operator_text.as_str(),
                "==" | "!=" | "===" | "!==" | "<" | "<=" | ">" | ">="
            );
            let logical = matches!(operator_text.as_str(), "&&" | "||");
            let power = operator_text == "**";
            if power
                && (left.kind != "signal"
                    || left.is_signed
                    || left.enum_type.is_some()
                    || !(1..=16).contains(&left.width)
                    || !matches!(right.kind.as_str(), "signal" | "literal")
                    || right.is_signed
                    || right.enum_type.is_some()
                    || !(1..=8).contains(&right.width))
            {
                return None;
            }
            // SystemVerilog equality and relational operands are independently
            // typed; the bit-blaster extends both to the common comparison
            // width. Preserve the original operand widths in T-IR so the
            // product encoder can reproduce that operation exactly. Other
            // mismatched operators still require the developer sizing path.
            if !logical && !comparison && !shift && !power && left.width != right.width {
                if !self.allow_implicit_sizing {
                    return None;
                }
                let common_width = left.width.max(right.width);
                left = resize_expression_width(left, common_width)?;
                right = resize_expression_width(right, common_width)?;
            }
            let result_width = if comparison || logical { 1 } else { left.width };
            left = TypedExpression {
                kind: "binary".to_owned(),
                value: operator_text,
                width: result_width,
                is_signed: false,
                location: operator.location,
                operands: vec![left, right],
                enum_type: None,
                module_capture: false,
            };
        }
        if minimum_precedence == 0
            && self.index < self.end
            && self
                .tokens
                .get(self.index)
                .is_some_and(|token| token.text == b"?")
        {
            self.index += 1;
            let when_true = self.parse_binary(0)?;
            if self.tokens.get(self.index)?.text != b":" {
                return None;
            }
            self.index += 1;
            let when_false = self.parse_binary(0)?;
            let common_width = when_true.width.max(when_false.width);
            let (when_true, when_false) = if when_true.width != when_false.width {
                if !self.allow_implicit_sizing {
                    return None;
                }
                (
                    resize_expression_width(when_true, common_width)?,
                    resize_expression_width(when_false, common_width)?,
                )
            } else {
                (when_true, when_false)
            };
            let location = left.location.clone();
            left = TypedExpression {
                kind: "conditional".to_owned(),
                value: "?:".to_owned(),
                width: when_true.width,
                is_signed: false,
                location,
                operands: vec![left, when_true, when_false],
                enum_type: None,
                module_capture: false,
            };
        }
        Some(left)
    }

    fn parse_shift_distance(&mut self, precedence: u8) -> Option<TypedExpression> {
        let token = self.tokens.get(self.index)?;
        let text = std::str::from_utf8(&token.text).ok()?;
        if token.kind == TokenKind::Number
            && text
                .bytes()
                .all(|byte| byte.is_ascii_digit() || byte == b'_')
        {
            text.replace('_', "").parse::<i32>().ok()?;
            let location = token.location.clone();
            let value = text.to_owned();
            self.index += 1;
            // A tighter following operator belongs to the shift operand. The
            // product slice supports literal distances, so decline that form.
            if self.index < self.end
                && self
                    .tokens
                    .get(self.index)
                    .and_then(|next| packed_binary_precedence(&next.text, self.four_state))
                    .is_some_and(|next| next > precedence)
            {
                return None;
            }
            return Some(TypedExpression {
                kind: "literal".to_owned(),
                value,
                width: 32,
                is_signed: true,
                location,
                operands: Vec::new(),
                enum_type: None,
                module_capture: false,
            });
        }
        let distance = self.parse_binary(precedence + 1)?;
        (distance.enum_type.is_none()
            && (matches!(distance.kind.as_str(), "literal" | "constant")
                || (distance.kind == "signal" && !distance.is_signed)))
            .then_some(distance)
    }

    fn parse_primary(&mut self) -> Option<TypedExpression> {
        if self.index >= self.end {
            return None;
        }
        if let Some(cast) = self.parse_size_cast() {
            return Some(cast);
        }
        let token = self.tokens.get(self.index)?;
        if matches!(token.text.as_slice(), b"!" | b"~" | b"+") {
            let operator = token.clone();
            self.index += 1;
            let operand = self.parse_primary()?;
            let width = if operator.text == b"!" {
                1
            } else {
                operand.width
            };
            return Some(TypedExpression {
                kind: "unary".to_owned(),
                value: std::str::from_utf8(&operator.text).ok()?.to_owned(),
                width,
                is_signed: false,
                location: operator.location,
                operands: vec![operand],
                enum_type: None,
                module_capture: false,
            });
        }
        if token.text == b"{" {
            let location = token.location.clone();
            self.index += 1;
            let mut operands = Vec::new();
            loop {
                let operand = self.parse_binary(0)?;
                operands.push(operand);
                let delimiter = self.tokens.get(self.index)?.text.as_slice();
                if delimiter == b"," {
                    self.index += 1;
                    continue;
                }
                if delimiter == b"}" {
                    self.index += 1;
                    break;
                }
                return None;
            }
            let width = operands
                .iter()
                .try_fold(0_u64, |sum, operand| sum.checked_add(operand.width))?;
            if operands.is_empty() || !(1..=64).contains(&width) {
                return None;
            }
            return Some(TypedExpression {
                kind: "concatenation".to_owned(),
                value: "{}".to_owned(),
                width,
                is_signed: false,
                location,
                operands,
                enum_type: None,
                module_capture: false,
            });
        }
        if token.text == b"(" {
            self.index += 1;
            let expression = self.parse_binary(0)?;
            if self.tokens.get(self.index)?.text != b")" || self.index >= self.end {
                return None;
            }
            self.index += 1;
            return Some(expression);
        }
        if token.kind == TokenKind::Number {
            let literal = std::str::from_utf8(&token.text).ok()?.to_owned();
            let width = packed_literal_width(&literal).or_else(|| {
                if self.four_state {
                    four_state_binary_literal_width(&literal)
                } else {
                    None
                }
            })?;
            let location = token.location.clone();
            self.index += 1;
            return Some(TypedExpression {
                kind: "literal".to_owned(),
                value: literal,
                width,
                is_signed: false,
                location,
                operands: Vec::new(),
                enum_type: None,
                module_capture: false,
            });
        }
        if token.kind == TokenKind::Identifier {
            let name = std::str::from_utf8(&token.text).ok()?;
            if let Some(value) = self.constants.get(name) {
                if let Some(constant) = self
                    .signals
                    .iter()
                    .find(|signal| signal.role == "enum_constant" && signal.name == name)
                {
                    self.index += 1;
                    return Some(TypedExpression {
                        kind: "constant".to_owned(),
                        value: value.to_string(),
                        width: constant.width,
                        is_signed: false,
                        location: token.location.clone(),
                        operands: Vec::new(),
                        enum_type: constant.enum_type.clone(),
                        module_capture: false,
                    });
                }
                let value = u32::try_from(*value).ok()?;
                let literal = format!("32'd{value}");
                let location = token.location.clone();
                self.index += 1;
                return Some(TypedExpression {
                    kind: "literal".to_owned(),
                    value: literal,
                    width: 32,
                    is_signed: false,
                    location,
                    operands: Vec::new(),
                    enum_type: None,
                    module_capture: false,
                });
            }
        }
        let (expression, next_index) =
            packed_signal_expression(self.index, self.end, self.tokens, self.signals)?;
        self.index = next_index;
        Some(expression)
    }

    fn parse_size_cast(&mut self) -> Option<TypedExpression> {
        let start = self.index;
        let token = self.tokens.get(start)?;
        let location = token.location.clone();
        let (width, open_paren) = if token.kind == TokenKind::Number
            && self.tokens.get(start + 1)?.text == b"'"
            && self.tokens.get(start + 2)?.text == b"("
        {
            let text = std::str::from_utf8(&token.text).ok()?.replace('_', "");
            let width = text.parse::<u64>().ok()?;
            (width, start + 2)
        } else if token.text == b"$bits"
            && self.tokens.get(start + 1)?.text == b"("
            && self.tokens.get(start + 2)?.kind == TokenKind::Identifier
            && self.tokens.get(start + 3)?.text == b")"
            && self.tokens.get(start + 4)?.text == b"'"
            && self.tokens.get(start + 5)?.text == b"("
        {
            let signal_name = std::str::from_utf8(&self.tokens[start + 2].text).ok()?;
            if self
                .signals
                .iter()
                .any(|signal| signal.name == signal_name && signal.role == "enum_constant")
            {
                return None;
            }
            let width = self
                .signals
                .iter()
                .find(|signal| signal.name == signal_name)
                .map(|signal| signal.width)
                .or_else(|| self.constants.contains_key(signal_name).then_some(32))?;
            (width, start + 5)
        } else {
            return None;
        };
        if !(1..=64).contains(&width) {
            return None;
        }

        self.index = open_paren + 1;
        let operand = self.parse_binary(0)?;
        if self.index >= self.end || self.tokens.get(self.index)?.text != b")" {
            return None;
        }
        if operand.is_signed {
            return None;
        }
        self.index += 1;
        Some(TypedExpression {
            kind: "assignment_resize".to_owned(),
            value: "assignment".to_owned(),
            width,
            is_signed: false,
            location,
            operands: vec![operand],
            enum_type: None,
            module_capture: false,
        })
    }
}

fn packed_literal_width(text: &str) -> Option<u64> {
    match text {
        "1'b0" | "1'b1" => return Some(1),
        _ => {}
    }
    let apostrophe = text.find('\'')?;
    let width = text[..apostrophe].parse::<u64>().ok()?;
    if !(1..=64).contains(&width) {
        return None;
    }
    let based = &text[apostrophe + 1..];
    if based.starts_with('s') || based.starts_with('S') {
        return None;
    }
    let base = *based.as_bytes().first()?;
    let digits = based.get(1..)?;
    let radix = match base.to_ascii_lowercase() {
        b'b' => 2,
        b'o' => 8,
        b'd' => 10,
        b'h' => 16,
        _ => return None,
    };
    if digits.is_empty()
        || digits
            .bytes()
            .any(|digit| matches!(digit, b'x' | b'X' | b'z' | b'Z' | b'?'))
    {
        return None;
    }
    let cleaned = digits.replace('_', "");
    PackedValue::parse_unsigned(width as usize, &cleaned, radix).ok()?;
    Some(width)
}

fn four_state_binary_literal_width(text: &str) -> Option<u64> {
    let (width, based) = text.split_once('\'')?;
    let width = width.parse::<u64>().ok()?;
    let digits = based
        .strip_prefix('b')
        .or_else(|| based.strip_prefix('B'))?;
    let count = digits.bytes().filter(|byte| *byte != b'_').count() as u64;
    (count > 0
        && count <= width
        && width <= 64
        && digits
            .bytes()
            .all(|byte| matches!(byte, b'0' | b'1' | b'x' | b'X' | b'z' | b'Z' | b'_')))
    .then_some(width)
}

/// A direct integer parameter read carries its own signed width in T-IR.
fn lower_direct_parameter_value(
    span: ExpressionSpan,
    tokens: &[Token],
    parameters: &[TIRConstant],
    target_width: u64,
) -> Option<TypedExpression> {
    let name = single_identifier(span, tokens)?;
    let parameter = parameters.iter().find(|item| item.name == name)?;
    let location = tokens.get(span.first_token)?.location.clone();
    let value = TypedExpression {
        kind: "constant".to_owned(),
        value: parameter.value.to_string(),
        width: parameter.width,
        is_signed: parameter.is_signed,
        location: location.clone(),
        ..TypedExpression::default()
    };
    if target_width == parameter.width {
        return Some(value);
    }
    Some(TypedExpression {
        kind: "assignment_resize".to_owned(),
        value: "assignment".to_owned(),
        width: target_width,
        location,
        operands: vec![value],
        ..TypedExpression::default()
    })
}

/// Lower a complete packed RHS select using only elaboration-time bounds.
fn lower_static_parameter_select(
    span: ExpressionSpan,
    tokens: &[Token],
    signals: &[TIRSignal],
    parameters: &HashMap<String, i64>,
) -> Option<TypedExpression> {
    let end = span.after_last_token;
    let (base, bracket) = packed_signal_expression(span.first_token, end, tokens, signals)?;
    if base.kind != "signal"
        || base.enum_type.is_some()
        || tokens.get(bracket)?.text != b"["
        || tokens.get(end.checked_sub(1)?)?.text != b"]"
    {
        return None;
    }
    let signal = signals.iter().find(|signal| signal.name == base.value)?;
    if signal.packed_right_index != Some(0)
        || signal.packed_left_index != i64::try_from(base.width.checked_sub(1)?).ok()
    {
        return None;
    }
    let start = bracket + 1;
    let stop = end - 1;
    let parts = tokens.get(start..stop)?;
    if !parts
        .iter()
        .any(|token| token.kind == TokenKind::Identifier)
    {
        return None;
    }
    let evaluate = |first, last| {
        if !is_static_parameter_expression(tokens.get(first..last)?, parameters) {
            return None;
        }
        let span = ExpressionSpan {
            first_token: first,
            after_last_token: last,
        };
        u64::try_from(simple_decimal_index(span, tokens, parameters)?).ok()
    };
    let (kind, low, width) = if let Some(split) = parts.iter().position(|token| token.text == b":")
    {
        let split = start + split;
        let high = evaluate(start, split)?;
        let low = evaluate(split + 1, stop)?;
        ("part", low, high.checked_sub(low)?.checked_add(1)?)
    } else {
        ("bit", evaluate(start, stop)?, 1)
    };
    if width == 0 || low.checked_add(width)? > base.width {
        return None;
    }
    let location = tokens[bracket].location.clone();
    let offset = TypedExpression {
        kind: "constant".to_owned(),
        value: low.to_string(),
        width: 32,
        location: location.clone(),
        ..TypedExpression::default()
    };
    Some(TypedExpression {
        kind: "select".to_owned(),
        value: kind.to_owned(),
        width,
        location,
        operands: vec![base, offset],
        ..TypedExpression::default()
    })
}

fn packed_signal_expression(
    token_index: usize,
    end: usize,
    tokens: &[Token],
    signals: &[TIRSignal],
) -> Option<(TypedExpression, usize)> {
    let token = tokens.get(token_index)?;
    if token.kind != TokenKind::Identifier {
        return None;
    }
    let name = std::str::from_utf8(&token.text).ok()?;
    let signal = signals.iter().find(|signal| signal.name == name)?;
    if !matches!(
        signal.role.as_str(),
        "input" | "internal" | "output" | "state"
    ) || !(1..=64).contains(&signal.width)
        || signal.is_signed
    {
        return None;
    }
    let base = TypedExpression {
        kind: "signal".to_owned(),
        value: name.to_owned(),
        width: signal.width,
        is_signed: signal.is_signed,
        location: token.location.clone(),
        operands: Vec::new(),
        enum_type: signal.enum_type.clone(),
        module_capture: false,
    };
    let member_token_index = token_index.checked_add(1)?;
    let member_token = (member_token_index < end)
        .then(|| tokens.get(member_token_index))
        .flatten();
    if member_token.is_some_and(|member_token| member_token.text == b".") {
        let member_index = token_index.checked_add(2)?;
        if member_index >= end {
            return None;
        }
        let member_token = tokens.get(member_index)?;
        if member_token.kind != TokenKind::Identifier {
            return None;
        }
        let selection_location = member_token.location.clone();
        let member_name = std::str::from_utf8(&member_token.text).ok()?;
        let member = signal.packed_members.get(member_name)?;
        if member.union_member
            || member.width == 0
            || member.offset.checked_add(member.width)? > signal.width
        {
            return None;
        }
        let offset = TypedExpression {
            kind: "constant".to_owned(),
            value: member.offset.to_string(),
            width: 32,
            is_signed: false,
            location: selection_location.clone(),
            operands: Vec::new(),
            enum_type: None,
            module_capture: false,
        };
        return Some((
            TypedExpression {
                kind: "select".to_owned(),
                value: if member.width == 1 {
                    "bit".to_owned()
                } else {
                    "part".to_owned()
                },
                width: member.width,
                is_signed: member.is_signed,
                location: selection_location,
                operands: vec![base, offset],
                enum_type: member.enum_type.clone(),
                module_capture: false,
            },
            member_index.checked_add(1)?,
        ));
    }
    Some((base, token_index.checked_add(1)?))
}

/// Load the currently supported project subset and retain exact source bytes
/// for a future result-bundle writer. Unsupported syntax returns `None` so the
/// product front door can keep using the reference implementation.
pub fn capture_project_source_snapshot(manifest_path: &Path) -> Option<ProjectSourceSnapshot> {
    let mut project = load_simple_project(manifest_path)?;
    let syntax_profile = match project.profile.as_str() {
        DEFAULT_PROFILE => SyntaxProfile::Released,
        EXPANDED_PROFILE => SyntaxProfile::ExpandedReleased,
        _ => return None,
    };
    parse_project_sources_with_profile(&mut project, syntax_profile)?;
    let source_set_sha256 = canonical_source_digest(&project)?;
    if sha256_hex(&project.manifest_contents).ok()? != project.manifest_sha256 {
        return None;
    }
    let snapshot = |file: &SourceFile| SnapshotFile {
        relative_path: file.path.clone(),
        contents: Arc::clone(&file.contents),
        sha256: file.digest.clone(),
    };
    Some(ProjectSourceSnapshot {
        manifest: SnapshotFile {
            relative_path: "project.q3a".to_owned(),
            contents: Arc::clone(&project.manifest_contents),
            sha256: project.manifest_sha256,
        },
        profile_id: project.profile.clone(),
        source_set_sha256,
        top_module: project.top.clone(),
        manifest_version: project.version,
        proof_defaults: project.proof_defaults,
        parameters: project.parameters.clone(),
        macros: project.macros.clone(),
        include_dirs: project.include_dirs.clone(),
        external_source_root_count: project.source_roots.len(),
        sources: project.sources.iter().map(snapshot).collect(),
        headers: project.headers.iter().map(snapshot).collect(),
        filelists: project
            .filelists
            .iter()
            .map(|file| SnapshotFile {
                relative_path: file.path.clone(),
                contents: Arc::clone(&file.contents),
                sha256: file.digest.clone(),
            })
            .collect(),
    })
}

/// Rebuild the bounded native T-IR from an immutable, bundle-carried source
/// snapshot. This confirms that the current Rust frontend/lowerer reproduces
/// the saved T-IR; it is not an independent proof of RTL semantics.
pub fn lower_source_snapshot_tir(
    manifest_contents: &[u8],
    files: &[SnapshotFile],
) -> Result<String, String> {
    lower_source_snapshot_with(manifest_contents, files, lower_scalar_assignments_json)
}

/// Rebuild the bounded source model, retaining source-level waveform metadata.
pub fn lower_bounded_source_snapshot_model(
    manifest_contents: &[u8],
    files: &[SnapshotFile],
) -> Result<TIRModule, String> {
    lower_source_snapshot_with(manifest_contents, files, lower_bounded_project_model)
}

/// Rebuild a bounded proof model from its immutable snapshot, retaining assumptions.
pub fn lower_bmc_source_snapshot_model(
    manifest_contents: &[u8],
    files: &[SnapshotFile],
) -> Result<TIRModule, String> {
    lower_source_snapshot_with(manifest_contents, files, lower_bmc_project_model)
}

/// Rebuild the PDR source model, including assumptions retained in its T-IR.
pub fn lower_pdr_source_snapshot_tir(
    manifest_contents: &[u8],
    files: &[SnapshotFile],
) -> Result<String, String> {
    lower_source_snapshot_with(manifest_contents, files, lower_pdr_project_json)
}

fn lower_source_snapshot_with<T>(
    manifest_contents: &[u8],
    files: &[SnapshotFile],
    lower: fn(&Path) -> Option<T>,
) -> Result<T, String> {
    const MAX_SNAPSHOT_BYTES: u64 = 128 * 1024 * 1024;
    static NEXT_TEMP_ID: AtomicU64 = AtomicU64::new(0);

    if manifest_contents.is_empty() || manifest_contents.len() as u64 > MAX_MANIFEST_BYTES {
        return Err("source snapshot manifest is empty or exceeds its size limit".to_owned());
    }
    let mut total_bytes = manifest_contents.len() as u64;
    let mut normalized_files = BTreeMap::<PathBuf, &SnapshotFile>::new();
    for file in files {
        if file.contents.len() as u64 > MAX_SOURCE_BYTES
            || sha256_hex(&file.contents).map_err(|error| error.to_string())? != file.sha256
        {
            return Err(format!(
                "source snapshot file is oversized or has a digest mismatch: {}",
                file.relative_path
            ));
        }
        let relative = safe_snapshot_relative_path(&file.relative_path)?;
        if let Some(previous) = normalized_files.insert(relative.clone(), file)
            && (previous.sha256 != file.sha256 || previous.contents != file.contents)
        {
            return Err(format!(
                "source snapshot contains conflicting paths: {}",
                file.relative_path
            ));
        }
        total_bytes = total_bytes
            .checked_add(file.contents.len() as u64)
            .filter(|bytes| *bytes <= MAX_SNAPSHOT_BYTES)
            .ok_or_else(|| "source snapshot exceeds the aggregate size limit".to_owned())?;
    }

    let root = create_snapshot_temp_root(&NEXT_TEMP_ID)?;
    let result = (|| {
        fs::write(root.join("project.q3a"), manifest_contents)
            .map_err(|_| "cannot materialize bundled project manifest".to_owned())?;
        for (relative, file) in normalized_files {
            let destination = root.join(relative);
            let parent = destination
                .parent()
                .ok_or_else(|| "source snapshot path has no parent directory".to_owned())?;
            fs::create_dir_all(parent)
                .map_err(|_| "cannot create source snapshot directory".to_owned())?;
            fs::write(&destination, &file.contents).map_err(|_| {
                format!(
                    "cannot materialize source snapshot file: {}",
                    file.relative_path
                )
            })?;
        }
        let regenerated = lower(&root.join("project.q3a")).ok_or_else(|| {
            "bundled source is outside the Rust frontend/lowering subset".to_owned()
        })?;
        Ok(regenerated)
    })();
    let cleanup = fs::remove_dir_all(&root);
    match (result, cleanup) {
        (Ok(model), Ok(())) => Ok(model),
        (Ok(_), Err(_)) => Err("cannot clean temporary source snapshot directory".to_owned()),
        (Err(error), _) => Err(error),
    }
}

fn safe_snapshot_relative_path(value: &str) -> Result<PathBuf, String> {
    let path = Path::new(value);
    if value.is_empty()
        || value.contains(['\\', '\0', ':'])
        || path.is_absolute()
        || path.components().any(|component| {
            matches!(
                component,
                Component::CurDir
                    | Component::ParentDir
                    | Component::Prefix(_)
                    | Component::RootDir
            )
        })
    {
        return Err(format!("unsafe source snapshot path: {value}"));
    }
    Ok(path.to_path_buf())
}

fn create_snapshot_temp_root(counter: &AtomicU64) -> Result<PathBuf, String> {
    for _ in 0..16 {
        let id = counter.fetch_add(1, Ordering::Relaxed);
        let root = std::env::temp_dir().join(format!(
            "q3aformal-rust-source-snapshot-{}-{id}",
            std::process::id()
        ));
        match fs::create_dir(&root) {
            Ok(()) => return Ok(root),
            Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(_) => return Err("cannot create temporary source snapshot directory".to_owned()),
        }
    }
    Err("cannot allocate a unique source snapshot directory".to_owned())
}

pub fn inspect_properties_json(manifest_path: &Path) -> Option<String> {
    inspect_bounded_property_inventory(manifest_path)
        .or_else(|| inspect_property_syntax(manifest_path))
}

fn inspect_bounded_property_inventory(manifest_path: &Path) -> Option<String> {
    let model = lower_bmc_project_model(manifest_path)?;
    let signals = q3aformal_model::PropertySignalIndex::new(&model);
    let mut output = format!(
        "{{\"schema_version\":1,\"status\":\"PROPERTIES\",\"exit_code\":0,\"source_set_sha256\":{},\"properties\":[",
        json_string(&model.input_hash),
    );
    let names = |signals: Vec<String>| {
        signals
            .iter()
            .map(|name| json_string(name))
            .collect::<Vec<_>>()
            .join(",")
    };
    for (index, property) in model.properties.iter().enumerate() {
        let (rtl, modeled) = signals.for_property(property)?;
        if index != 0 {
            output.push(',');
        }
        let edge = if property.falling_edge {
            "negedge"
        } else {
            "posedge"
        };
        output.push_str(&format!(
            "{{\"name\":{},\"kind\":{},\"clock\":{},\"edge\":\"{edge}\",\"source\":{{\"file\":{},\"line\":{},\"column\":{}}}",
            json_string(&property.name),
            json_string(&property.kind),
            json_string(&property.clock),
            json_string(&property.location.file),
            property.location.line,
            property.location.column,
        ));
        output.push_str(&format!(
            ",\"signals\":{{\"rtl\":[{}],\"model\":[{}]}}}}",
            names(rtl),
            names(modeled),
        ));
    }
    output.push_str("]}\n");
    Some(output)
}

/// Preserve syntax-derived inventory for properties outside the bounded model.
fn inspect_property_syntax(manifest_path: &Path) -> Option<String> {
    let mut project = load_simple_project(manifest_path)?;
    if project.profile != DEFAULT_PROFILE
        || !project.parameters.is_empty()
        || !project.input_domains.is_empty()
        || !project.initial_resets.is_empty()
        || project.sources.len() != 1
    {
        return None;
    }
    let parsed = parse_project_sources(&mut project)?;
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

/// Emits the legacy `properties MANIFEST` JSON shape for the same narrow
/// inventory subset. The command predates the explicit status/exit-code fields
/// used by `properties MANIFEST --json`.
pub fn inspect_properties_legacy_json(manifest_path: &Path) -> Option<String> {
    const PREFIX: &str =
        "{\"schema_version\":1,\"status\":\"PROPERTIES\",\"exit_code\":0,\"source_set_sha256\":";
    let output = inspect_properties_json(manifest_path)?;
    let body = output.strip_prefix(PREFIX)?;
    Some(format!(
        "{{\"schema_version\":1,\"source_set_sha256\":{body}"
    ))
}

fn load_simple_project(manifest_path: &Path) -> Option<Project> {
    let manifest = fs::canonicalize(manifest_path).ok()?;
    let root = manifest.parent()?.to_path_buf();
    let metadata = fs::metadata(&manifest).ok()?;
    if metadata.len() > MAX_MANIFEST_BYTES {
        return None;
    }
    let bytes: Arc<[u8]> = fs::read(&manifest).ok()?.into();
    let text = std::str::from_utf8(&bytes).ok()?;
    let mut project = Project {
        root: root.clone(),
        manifest_contents: Arc::clone(&bytes),
        manifest_sha256: sha256_hex(&bytes).ok()?,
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
        if !matches!(
            fields[0].as_str(),
            "source" | "source_root" | "filelist" | "include_dir" | "define"
        ) && trimmed.contains('"')
        {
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
                let source = read_project_source(&project, source_path)?;
                if !sources_seen.insert(source.path.clone())
                    || !physical_sources_seen.insert(source_identity(&project, source_path)?)
                {
                    return None;
                }
                project.sources.push(source);
            }
            "source_root" => {
                if project.version != 2
                    || !project.sources.is_empty()
                    || fields.len() != 2
                    || !v2_quoted_operand_is(trimmed, "source_root")
                {
                    return None;
                }
                let requested = Path::new(&fields[1]);
                if fields[1].is_empty()
                    || fields[1].contains(':')
                    || fields[1].contains('\0')
                    || requested.is_absolute()
                    || requested.components().any(|component| {
                        matches!(component, Component::Prefix(_) | Component::RootDir)
                    })
                {
                    return None;
                }
                let physical = fs::canonicalize(root.join(requested)).ok()?;
                if !physical.is_dir()
                    || project
                        .source_roots
                        .iter()
                        .any(|source_root| source_root.physical == physical)
                {
                    return None;
                }
                let virtual_prefix = if physical.starts_with(&root) {
                    None
                } else {
                    let index = project
                        .source_roots
                        .iter()
                        .filter(|source_root| source_root.virtual_prefix.is_some())
                        .count();
                    let prefix = format!("q3a_external/{index}");
                    match fs::symlink_metadata(root.join(&prefix)) {
                        Ok(_) => return None,
                        Err(error)
                            if !matches!(
                                error.kind(),
                                std::io::ErrorKind::NotFound | std::io::ErrorKind::NotADirectory
                            ) =>
                        {
                            return None;
                        }
                        Err(_) => {}
                    }
                    Some(prefix)
                };
                project.source_roots.push(SourceRoot {
                    physical,
                    virtual_prefix,
                });
            }
            "filelist" => {
                if project.version != 2
                    || fields.len() != 2
                    || !v2_quoted_operand_is(trimmed, "filelist")
                {
                    return None;
                }
                let expansion = filelist::expand(&root, &project.source_roots, &fields[1])?;
                project.filelists.extend(expansion.filelists);
                for directive in expansion.directives {
                    match directive {
                        filelist::Directive::Source { physical, path } => {
                            let source = read_project_source_resolved(&project, &physical, &path)?;
                            if !sources_seen.insert(source.path.clone())
                                || !physical_sources_seen.insert(physical)
                            {
                                return None;
                            }
                            project.sources.push(source);
                        }
                        filelist::Directive::IncludeDir(path) => {
                            if project.include_dirs.contains(&path) {
                                return None;
                            }
                            project.include_dirs.push(path);
                        }
                        filelist::Directive::Define { name, value } => {
                            match project.macros.get(&name) {
                                Some(existing) if existing != &value => return None,
                                Some(_) => {}
                                None => {
                                    project.macros.insert(name, value);
                                }
                            }
                        }
                        filelist::Directive::LibraryDir(path) => {
                            if !project.library_dirs.contains(&path) {
                                project.library_dirs.push(path);
                            }
                        }
                        filelist::Directive::LibraryExtension(extension) => {
                            if !project.library_extensions.contains(&extension) {
                                project.library_extensions.push(extension);
                            }
                        }
                    }
                }
            }
            "include_dir" => {
                if project.version != 2
                    || fields.len() != 2
                    || !v2_quoted_operand_is(trimmed, "include_dir")
                {
                    return None;
                }
                let path = normalize_include_dir(&fields[1])?;
                if project.include_dirs.contains(&path) {
                    return None;
                }
                project.include_dirs.push(path);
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
                if project.version != 2 {
                    return None;
                }
                let (name, value) = parse_define_line(trimmed)?;
                match project.macros.get(&name) {
                    Some(existing) if existing != &value => return None,
                    Some(_) => {}
                    None => {
                        project.macros.insert(name, value);
                    }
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
            "reset" if project.version == 2 => {
                if fields.len() != 5
                    || !identifier(&fields[1])
                    || fields[3] != "cycles"
                    || trimmed.contains('"')
                    || !fields[4].bytes().all(|byte| byte.is_ascii_digit())
                {
                    return None;
                }
                let active_high = match fields[2].as_str() {
                    "active_high" => true,
                    "active_low" => false,
                    _ => return None,
                };
                let cycles = fields[4]
                    .parse::<usize>()
                    .ok()
                    .filter(|cycles| (1..=32).contains(cycles))?;
                if project
                    .startup_resets
                    .insert(
                        fields[1].clone(),
                        startup_reset::StartupReset {
                            active_high,
                            cycles,
                        },
                    )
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
                        if matches!(fields[2].as_str(), "bmc" | "induction" | "pdr" | "auto") =>
                    {
                        project.proof_defaults.engine = Some(fields[2].clone());
                    }
                    "depth" if fields[2].bytes().all(|byte| byte.is_ascii_digit()) => {
                        project.proof_defaults.depth = Some(
                            fields[2]
                                .parse::<u64>()
                                .ok()
                                .filter(|depth| *depth <= 10_000)?,
                        );
                    }
                    "property"
                        if !fields[2].is_empty()
                            && fields[2].bytes().all(|byte| (0x21..=0x7e).contains(&byte)) =>
                    {
                        project.proof_defaults.property = Some(fields[2].clone());
                    }
                    _ => return None,
                }
            }
            // Unported manifest directives and development-profile options stay
            // on the reference path; filelist source roots and library options
            // are handled by the bounded loader above.
            _ => return None,
        }
    }

    if !header_seen
        || !top_seen
        || project.sources.is_empty()
        || (!project.startup_resets.is_empty()
            && (!matches!(project.profile.as_str(), DEFAULT_PROFILE | EXPANDED_PROFILE)
                || !project.initial_resets.is_empty()))
    {
        return None;
    }
    Some(project)
}

fn read_project_source(project: &Project, listed: &str) -> Option<SourceFile> {
    let physical = source_identity(project, listed)?;
    let path = virtual_source_path(project, &physical)?;
    read_project_source_resolved(project, &physical, &path)
}

fn read_project_source_resolved(
    project: &Project,
    physical: &Path,
    path: &str,
) -> Option<SourceFile> {
    if virtual_source_path(project, physical)? != path {
        return None;
    }
    let size = fs::metadata(physical).ok()?.len();
    if size > MAX_SOURCE_BYTES {
        return None;
    }
    let contents: Arc<[u8]> = fs::read(physical).ok()?.into();
    let digest = sha256_hex(&contents).ok()?;
    Some(SourceFile {
        path: path.to_owned(),
        contents,
        digest,
    })
}

fn read_library_source(project: &Project, module: &str) -> Result<Option<SourceFile>, ()> {
    if !identifier(module) || project.library_dirs.is_empty() {
        return Ok(None);
    }
    let default_extensions = [".v", ".sv"];
    let extensions: &[String] = if project.library_extensions.is_empty() {
        // The C++ source manager searches Verilog before SystemVerilog by default.
        return read_library_source_with_extensions(project, module, &default_extensions);
    } else {
        &project.library_extensions
    };
    read_library_source_with_extensions(project, module, extensions)
}

fn read_library_source_with_extensions(
    project: &Project,
    module: &str,
    extensions: &[impl AsRef<str>],
) -> Result<Option<SourceFile>, ()> {
    for directory in &project.library_dirs {
        for extension in extensions {
            let candidate = directory.join(format!("{module}{}", extension.as_ref()));
            let physical = match fs::canonicalize(&candidate) {
                Ok(path) => path,
                Err(error)
                    if matches!(
                        error.kind(),
                        std::io::ErrorKind::NotFound | std::io::ErrorKind::NotADirectory
                    ) =>
                {
                    continue;
                }
                Err(_) => return Err(()),
            };
            if !fs::metadata(&physical).map_err(|_| ())?.is_file() {
                return Err(());
            }
            let path = virtual_source_path(project, &physical).ok_or(())?;
            let source = read_project_source_resolved(project, &physical, &path).ok_or(())?;
            return Ok(Some(source));
        }
    }
    Ok(None)
}

fn source_identity(project: &Project, listed: &str) -> Option<PathBuf> {
    let requested = Path::new(listed);
    if requested.is_absolute()
        || requested
            .components()
            .any(|component| matches!(component, Component::Prefix(_)))
    {
        return None;
    }
    let physical = fs::canonicalize(project.root.join(requested)).ok()?;
    (physical.starts_with(&project.root)
        || project
            .source_roots
            .iter()
            .any(|source_root| physical.starts_with(&source_root.physical)))
    .then_some(physical)
}

fn virtual_source_path(project: &Project, physical: &Path) -> Option<String> {
    if physical.starts_with(&project.root) {
        return Some(
            physical
                .strip_prefix(&project.root)
                .ok()?
                .to_str()?
                .replace('\\', "/"),
        );
    }
    project.source_roots.iter().find_map(|source_root| {
        let prefix = source_root.virtual_prefix.as_ref()?;
        let relative = physical
            .strip_prefix(&source_root.physical)
            .ok()?
            .to_str()?;
        Some(format!("{prefix}/{}", relative.replace('\\', "/")))
    })
}

fn parse_sources(project: &mut Project) -> Option<()> {
    parse_project_sources(project).map(|_| ())
}

#[derive(Default)]
struct IncludeCache {
    indexes: HashMap<String, usize>,
    files: Vec<SourceFile>,
}

fn parse_project_sources(project: &mut Project) -> Option<Vec<ParsedSource>> {
    parse_project_sources_with_profile(project, SyntaxProfile::Released)
}

fn parse_project_sources_with_profile(
    project: &mut Project,
    syntax_profile: SyntaxProfile,
) -> Option<Vec<ParsedSource>> {
    let expected_profile = match syntax_profile {
        SyntaxProfile::Released => DEFAULT_PROFILE,
        SyntaxProfile::ExpandedReleased => EXPANDED_PROFILE,
        SyntaxProfile::FourStateDevelopment => FOUR_STATE_PROFILE,
        _ => return None,
    };
    if project.profile != expected_profile || !project.input_domains.is_empty() {
        return None;
    }
    let mut preprocessor = if project.version == 2 {
        Some(Preprocessor::new(&project.macros).ok()?)
    } else {
        None
    };
    let include_cache = Rc::new(RefCell::new(IncludeCache::default()));
    if let Some(processor) = preprocessor.as_mut() {
        let root = project.root.clone();
        let source_roots = project.source_roots.clone();
        let include_dirs = project.include_dirs.clone();
        let sources = project
            .sources
            .iter()
            .map(|source| (source.path.clone(), Arc::clone(&source.contents)))
            .collect::<HashMap<_, _>>();
        let resolver_cache = Rc::clone(&include_cache);
        processor.set_include_resolver(move |location, requested| {
            let file = resolve_project_include(
                &root,
                &source_roots,
                &include_dirs,
                &sources,
                &resolver_cache,
                &location.file,
                requested,
            )?;
            Some(Include {
                path: file.path,
                contents: file.contents.to_vec(),
            })
        });
    }

    let mut parsed_sources = Vec::with_capacity(project.sources.len());
    for source in &project.sources {
        let (tokens, expansions) = match preprocessor.as_mut() {
            Some(processor) => {
                let unit = processor
                    .tokenize_unit_with_expansions(&source.contents, &source.path)
                    .ok()?;
                (unit.tokens, unit.expansions)
            }
            None => (tokenize(&source.contents, &source.path).ok()?, Vec::new()),
        };
        if tokens.iter().any(|token| {
            matches!(
                token.text.as_slice(),
                b"package" | b"interface" | b"program" | b"checker" | b"bind"
            )
        }) {
            return None;
        }
        let modules = parse_module_bodies(&tokens, syntax_profile).ok()?;
        if modules.is_empty() {
            return None;
        }
        parsed_sources.push(ParsedSource {
            tokens,
            modules,
            expansions,
        });
    }
    if !project.library_dirs.is_empty() {
        let mut defined_modules = HashSet::new();
        let mut requested_modules = HashSet::new();
        let mut references = Vec::new();
        if requested_modules.insert(project.top.clone()) {
            references.push(project.top.clone());
        }
        for parsed in &parsed_sources {
            for module in &parsed.modules {
                defined_modules.insert(module.header.name.clone());
                for instance in &module.body.instances {
                    if requested_modules.insert(instance.module_type.clone()) {
                        references.push(instance.module_type.clone());
                    }
                }
            }
        }

        let mut next_reference = 0;
        while let Some(module_name) = references.get(next_reference).cloned() {
            next_reference += 1;
            if defined_modules.contains(&module_name) {
                continue;
            }
            let Some(source) = read_library_source(project, &module_name).ok()? else {
                continue;
            };
            if project
                .sources
                .iter()
                .any(|existing| existing.path == source.path)
            {
                return None;
            }
            project.sources.push(source);
            let source = project.sources.last()?;
            let (tokens, expansions) = match preprocessor.as_mut() {
                Some(processor) => {
                    let unit = processor
                        .tokenize_unit_with_expansions(&source.contents, &source.path)
                        .ok()?;
                    (unit.tokens, unit.expansions)
                }
                None => (tokenize(&source.contents, &source.path).ok()?, Vec::new()),
            };
            if tokens.iter().any(|token| {
                matches!(
                    token.text.as_slice(),
                    b"package" | b"interface" | b"program" | b"checker" | b"bind"
                )
            }) {
                return None;
            }
            let modules = parse_module_bodies(&tokens, syntax_profile).ok()?;
            if modules.is_empty()
                || !modules
                    .iter()
                    .any(|module| module.header.name == module_name)
            {
                return None;
            }
            for module in &modules {
                defined_modules.insert(module.header.name.clone());
                for instance in &module.body.instances {
                    if requested_modules.insert(instance.module_type.clone()) {
                        references.push(instance.module_type.clone());
                    }
                }
            }
            parsed_sources.push(ParsedSource {
                tokens,
                modules,
                expansions,
            });
        }
    }
    drop(preprocessor);
    project.headers = include_cache.borrow().files.clone();
    Some(parsed_sources)
}

fn resolve_project_include(
    root: &Path,
    source_roots: &[SourceRoot],
    include_dirs: &[String],
    sources: &HashMap<String, Arc<[u8]>>,
    cache: &Rc<RefCell<IncludeCache>>,
    including_file: &str,
    requested: &str,
) -> Option<SourceFile> {
    let requested = include_request_path(requested)?;
    let including_external = source_roots.iter().find_map(|source_root| {
        let prefix = source_root.virtual_prefix.as_ref()?;
        let remainder = including_file.strip_prefix(prefix)?.strip_prefix('/')?;
        Some((source_root, Path::new(remainder)))
    });
    let including_parent = including_external
        .map(|(_, relative)| relative.parent().unwrap_or_else(|| Path::new("")))
        .or_else(|| Path::new(including_file).parent())
        .unwrap_or_else(|| Path::new(""));
    let mut search_roots = vec![match including_external {
        Some((source_root, _)) => (
            source_root.physical.as_path(),
            including_parent,
            source_root.virtual_prefix.as_deref(),
        ),
        None => (root, including_parent, None),
    }];
    for directory in include_dirs {
        let external = source_roots.iter().find_map(|source_root| {
            let prefix = source_root.virtual_prefix.as_ref()?;
            let relative = if directory == prefix {
                ""
            } else {
                directory.strip_prefix(prefix)?.strip_prefix('/')?
            };
            Some((source_root, Path::new(relative)))
        });
        search_roots.push(match external {
            Some((source_root, relative)) => (
                source_root.physical.as_path(),
                relative,
                source_root.virtual_prefix.as_deref(),
            ),
            None => (root, Path::new(directory), None),
        });
    }

    for (physical_root, base, virtual_prefix) in search_roots {
        let Some(relative) = normalize_include_candidate(base, &requested) else {
            continue;
        };
        let relative_text = relative.to_str()?.replace('\\', "/");
        let key = match virtual_prefix {
            Some(prefix) => format!("{prefix}/{relative_text}"),
            None => relative_text,
        };
        if let Some(index) = cache.borrow().indexes.get(&key).copied() {
            return cache.borrow().files.get(index).cloned();
        }
        if let Some(contents) = sources.get(&key) {
            let file = SourceFile {
                path: key.clone(),
                contents: Arc::clone(contents),
                digest: sha256_hex(contents).ok()?,
            };
            let mut cache = cache.borrow_mut();
            let index = cache.files.len();
            cache.indexes.insert(key, index);
            cache.files.push(file.clone());
            return Some(file);
        }
        let candidate = physical_root.join(&relative);
        let physical = match fs::canonicalize(&candidate) {
            Ok(path) => path,
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => continue,
            Err(_) => return None,
        };
        if !physical.starts_with(physical_root) {
            return None;
        }
        let metadata = fs::metadata(&physical).ok()?;
        if !metadata.is_file() || metadata.len() > MAX_SOURCE_BYTES {
            return None;
        }
        let contents: Arc<[u8]> = fs::read(&physical).ok()?.into();
        let digest = sha256_hex(&contents).ok()?;
        let file = SourceFile {
            path: key.clone(),
            contents,
            digest,
        };
        let mut cache = cache.borrow_mut();
        let index = cache.files.len();
        cache.indexes.insert(key, index);
        cache.files.push(file.clone());
        return Some(file);
    }
    None
}

fn include_request_path(value: &str) -> Option<PathBuf> {
    let path = Path::new(value);
    if value.is_empty()
        || value.contains(':')
        || value.contains('\0')
        || path.is_absolute()
        || path
            .components()
            .any(|component| matches!(component, Component::Prefix(_) | Component::RootDir))
    {
        return None;
    }
    Some(path.to_path_buf())
}

fn normalize_include_candidate(base: &Path, requested: &Path) -> Option<PathBuf> {
    let joined = base.join(requested);
    let mut normalized = PathBuf::new();
    for component in joined.components() {
        match component {
            Component::CurDir => {}
            Component::ParentDir => {
                if !normalized.pop() {
                    return None;
                }
            }
            Component::Normal(part) => normalized.push(part),
            Component::Prefix(_) | Component::RootDir => return None,
        }
    }
    Some(normalized)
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
    language == "systemverilog" && is_single_quoted_token(path.trim())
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
    for (signal, reset) in &project.startup_resets {
        append_binding(
            &mut input,
            'K',
            signal,
            if reset.active_high {
                "active_high"
            } else {
                "active_low"
            },
        );
        append_field(&mut input, 'L', &reset.cycles.to_string());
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
    for path in &project.include_dirs {
        append_field(&mut input, 'I', path);
    }
    for source in &project.sources {
        input.push_str("S\n");
        append_field(&mut input, 'F', &source.path);
        append_field(&mut input, 'H', &source.digest);
    }
    for header in &project.headers {
        input.push_str("H\n");
        append_field(&mut input, 'F', &header.path);
        append_field(&mut input, 'H', &header.digest);
    }
    sha256_hex(input.as_bytes()).ok()
}

fn v2_quoted_operand_is(line: &str, directive: &str) -> bool {
    let Some((actual, operand)) = line.trim_start().split_once(char::is_whitespace) else {
        return false;
    };
    actual == directive && is_single_quoted_token(operand.trim())
}

fn is_single_quoted_token(value: &str) -> bool {
    let Some(rest) = value.strip_prefix('"') else {
        return false;
    };
    let mut escaped = false;
    for (index, character) in rest.char_indices() {
        if escaped {
            escaped = false;
        } else if character == '\\' {
            escaped = true;
        } else if character == '"' {
            return rest[index + character.len_utf8()..].trim().is_empty();
        }
    }
    false
}

fn normalize_include_dir(value: &str) -> Option<String> {
    let path = Path::new(value);
    if value.is_empty()
        || value.contains(':')
        || value.contains('\0')
        || path.is_absolute()
        || path.components().any(|component| {
            matches!(
                component,
                Component::ParentDir | Component::Prefix(_) | Component::RootDir
            )
        })
    {
        return None;
    }
    let mut normalized = PathBuf::new();
    for component in path.components() {
        if let Component::Normal(part) = component {
            normalized.push(part);
        }
    }
    if normalized.as_os_str().is_empty() {
        normalized.push(".");
    }
    Some(normalized.to_str()?.replace('\\', "/"))
}

fn parse_define_line(line: &str) -> Option<(String, String)> {
    let rest = line.strip_prefix("define")?;
    if !rest.chars().next().is_some_and(char::is_whitespace) {
        return None;
    }
    let rest = rest.trim_start();
    let split = rest.find(char::is_whitespace).unwrap_or(rest.len());
    let name = &rest[..split];
    if !identifier(name) {
        return None;
    }
    let value = rest[split..].trim().to_owned();
    Some((name.to_owned(), value))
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

fn quote_report_name(value: &str) -> String {
    let mut output = String::with_capacity(value.len() + 2);
    output.push('"');
    for character in value.chars() {
        if character == '"' || character == '\\' {
            output.push('\\');
        }
        output.push(character);
    }
    output.push('"');
    output
}

fn append_location_json(output: &mut String, location: &SourceLocation) {
    output.push_str("{\"file\":");
    output.push_str(&json_string(&location.file));
    output.push_str(",\"line\":");
    output.push_str(&location.line.to_string());
    output.push_str(",\"column\":");
    output.push_str(&location.column.to_string());
    output.push_str(",\"byte_offset\":");
    output.push_str(&location.byte_offset.to_string());
    output.push('}');
}

#[cfg(test)]
mod tests {
    use super::{
        DEFAULT_PROFILE, EXPANDED_PROFILE, capture_project_source_snapshot,
        inspect_elaborated_project_json, inspect_project_json, inspect_properties_json,
        load_simple_project, lower_scalar_assignments_json, lower_source_snapshot_tir, sha256_hex,
        split_manifest_line,
    };
    use std::path::{Path, PathBuf};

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
    fn elaborated_project_json_matches_the_frozen_cpp_vector_fixture() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-vector-copy/project.q3a");
        let report = inspect_elaborated_project_json(&manifest)
            .expect("the bounded Rust T-IR lowerer fully elaborates this vector fixture");
        assert_eq!(
            report,
            "{\"schema_version\":1,\"exit_code\":0,\"status\":\"ELABORATED\",\"profile\":\"Q3A-P0-R0.9.1\",\"top\":\"lower_vector_copy\",\"source_set_sha256\":\"33d3a4120c4b27adc2515f9296f085e4c1ef6e40ad6ff0957721fc63fdbe4fde\",\"source_count\":1}\n"
        );
    }

    #[test]
    fn shared_sampled_history_matches_the_frozen_cpp_model() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("../../q3aformal/prototype/pdr-pipeline.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("the pipeline has one shared input history and a single-step implication");
        let reference = include_str!("../fixtures/pdr-pipeline-tir.json").trim_end();
        let mismatch = model
            .bytes()
            .zip(reference.bytes())
            .position(|(actual, expected)| actual != expected);
        if let Some(index) = mismatch {
            let nearby = |value: &str| {
                String::from_utf8_lossy(
                    &value.as_bytes()[index.saturating_sub(50)..(index + 130).min(value.len())],
                )
                .into_owned()
            };
            panic!(
                "T-IR differs at byte {index}\nRust: {}\nC++: {}",
                nearby(&model),
                nearby(reference)
            );
        }
        assert_eq!(model.len(), reference.len());
        let report = inspect_elaborated_project_json(&manifest).unwrap();
        assert_eq!(
            report.trim_end(),
            include_str!("../../app-cases/elaborate-pdr-pipeline.stdout").trim_end(),
        );
    }

    #[test]
    fn sampled_history_rejects_unqualified_calls_and_implications() {
        let counter = std::sync::atomic::AtomicU64::new(0);
        let root = super::create_snapshot_temp_root(&counter).unwrap();
        let manifest = root.join("project.q3a");
        std::fs::write(
            &manifest,
            "Q3AFORMAL_PROJECT 2\ntop example\nsource systemverilog \"source.sv\"\noption profile Q3A-P0-R0.9.1\n",
        )
        .unwrap();
        let write_source = |expression: &str| {
            std::fs::write(
                root.join("source.sv"),
                format!("module example(input logic clk, a, b);\np: assert property (@(posedge clk) {expression});\nendmodule\n"),
            )
            .unwrap();
        };
        write_source("(a && b) |-> (a != b)");
        let native = lower_scalar_assignments_json(&manifest).expect("single-sample implication");
        if let Some(reference) = std::env::var_os("Q3AFORMAL_REFERENCE_BINARY") {
            let output = std::process::Command::new(reference)
                .arg("--lower-project")
                .arg(&manifest)
                .output()
                .unwrap();
            assert!(
                output.status.success(),
                "{}",
                String::from_utf8_lossy(&output.stderr)
            );
            assert_eq!(
                native,
                std::str::from_utf8(&output.stdout).unwrap().trim_end()
            );
        }
        for expression in [
            "a == $past(b, 0)",
            "a == $past(b, 257)",
            "a == $past(b, 2, a)",
            "$past(b, 2) == $past(a, 0)",
            "a |=> $past(b, 2, a)",
            "a |-> ##[1:$] b",
            "a ##[2:1] b",
            "a[*0]",
            "a[*0:2]",
            "a[*2:1]",
            "a[*1:$]",
            "a[->2]",
            "$past(b, 2) == __q3a_history_data_0_stage_1",
        ] {
            write_source(expression);
            assert!(
                inspect_elaborated_project_json(&manifest).is_none(),
                "{expression}"
            );
        }
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn sampled_history_implications_match_frozen_side_warmups() {
        let path = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-history-implication/project.q3a");
        let actual = super::lower_bmc_project_model(&path).expect("bounded implication history");
        assert_eq!(
            super::serialize_tir(&actual),
            include_str!("../fixtures/lower-history-implication/reference.json").trim_end()
        );
        let guards: Vec<_> = actual
            .properties
            .iter()
            .map(|property| {
                (
                    property.history_guard_delay,
                    property.antecedent_history_guard_delay,
                    property.consequent_history_guard_delay,
                )
            })
            .collect();
        assert_eq!(
            guards,
            [
                (2, 2, 0),
                (1, 0, 1),
                (2, 1, 2),
                (2, 1, 0),
                (2, 1, 2),
                (2, 0, 0)
            ]
        );
    }

    #[test]
    fn lower_nested_and_parallel_scalar_hierarchy_matches_frozen_cpp_tir() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-hierarchy-scalar/project.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("nested and parallel scalar child instances fit the hierarchy subset");
        assert_eq!(
            model,
            include_str!("../fixtures/lower-hierarchy-scalar/reference.json")
                .trim_end_matches(['\r', '\n'])
        );
        assert_eq!(
            inspect_elaborated_project_json(&manifest).as_deref(),
            Some(
                "{\"schema_version\":1,\"exit_code\":0,\"status\":\"ELABORATED\",\"profile\":\"Q3A-P0-R0.9.1\",\"top\":\"lower_hierarchy_top\",\"source_set_sha256\":\"369b3fe79f86096f0fd2565a898dd164843fd628383253a4e28d9f397225f360\",\"source_count\":1}\n"
            )
        );
    }

    #[test]
    fn lower_direct_assertion_project_matches_frozen_cpp_tir() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("../transition/fixtures/cpp-direct-assert/project.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("one-bit direct assertions fit the restricted T-IR lowering subset");
        assert_eq!(
            model,
            include_str!("../../transition/fixtures/cpp-direct-assert/scalar_direct.tir.json")
                .trim_end_matches(['\r', '\n'])
        );
    }

    #[test]
    fn lower_initial_state_assertion_matches_frozen_cpp_tir() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("../transition/fixtures/cpp-state-assert/project.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("one-bit state, manifest initialization, and direct assertion are supported");
        assert_eq!(
            model,
            include_str!("../../transition/fixtures/cpp-state-assert/scalar_step.tir.json")
                .trim_end_matches(['\r', '\n'])
        );
    }

    #[test]
    fn invalid_initial_values_and_initial_reset_are_not_dropped() {
        use std::time::{SystemTime, UNIX_EPOCH};

        let root = std::env::temp_dir().join(format!(
            "q3a-initial-directives-{}-{}",
            std::process::id(),
            SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        std::fs::create_dir(&root).unwrap();
        std::fs::write(
            root.join("scalar_step.sv"),
            include_str!("../../transition/fixtures/cpp-state-assert/scalar_step.sv"),
        )
        .unwrap();

        let manifest = |directive: &str| {
            format!(
                "Q3AFORMAL_PROJECT 2\ntop scalar_step\nsource systemverilog \"scalar_step.sv\"\n{directive}\noption profile Q3A-P0-R0.9.1\n"
            )
        };
        for (name, directive) in [
            ("input.q3a", "initial clk 1"),
            ("overflow.q3a", "initial q 2"),
            ("reset.q3a", "initial_reset rst_n active_low"),
        ] {
            let path = root.join(name);
            std::fs::write(&path, manifest(directive)).unwrap();
            assert!(lower_scalar_assignments_json(&path).is_none(), "{name}");
        }
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn assumption_lowering_is_explicitly_enabled_for_pdr() {
        let manifest =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/direct-properties.q3a");
        assert!(lower_scalar_assignments_json(&manifest).is_none());
        let model = super::lower_pdr_project_json(&manifest).expect("direct PDR assumption lowers");
        assert!(model.contains("\"kind\":\"assume\""));
    }

    #[test]
    fn bmc_input_assumptions_match_frozen_cpp_and_recompile_from_snapshot() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/bmc-input-assumptions/project.q3a");
        let model = super::lower_bmc_project_model(&manifest).expect("qualified assumptions lower");
        let expected = include_str!("../fixtures/bmc-input-assumptions/reference.tir.json")
            .trim_end_matches(['\r', '\n']);
        assert_eq!(q3aformal_model::serialize_tir(&model), expected);
        assert!(lower_scalar_assignments_json(&manifest).is_none());

        let snapshot = super::capture_project_source_snapshot(&manifest).unwrap();
        let rebuilt =
            super::lower_bmc_source_snapshot_model(&snapshot.manifest.contents, &snapshot.sources)
                .unwrap();
        assert_eq!(q3aformal_model::serialize_tir(&rebuilt), expected);

        for expression in ["req |=> ack", "req ##1 ack"] {
            let mut project = super::load_simple_project(&manifest).unwrap();
            let source = include_str!("../fixtures/bmc-input-assumptions/source.sv").replace(
                "posedge clk) req);",
                &format!("posedge clk) {expression});"),
            );
            project.sources[0].contents = source.into_bytes().into();
            let model = super::lower_loaded_model(
                project,
                super::SyntaxProfile::Released,
                false,
                super::AssumptionScope::Direct,
            );
            assert!(model.is_none(), "{expression}");
        }
    }

    #[test]
    fn bmc_temporal_assumptions_match_frozen_cpp_and_recompile_from_snapshot() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/bmc-temporal-assumptions/project.q3a");
        let expected = include_str!("../fixtures/bmc-temporal-assumptions/reference.tir.json")
            .trim_end_matches(['\r', '\n']);
        let model = super::lower_bmc_project_model(&manifest).expect("bounded assumptions lower");
        assert_eq!(q3aformal_model::serialize_tir(&model), expected);
        assert!(super::lower_pdr_project_json(&manifest).is_none());
        assert!(lower_scalar_assignments_json(&manifest).is_none());

        let snapshot = super::capture_project_source_snapshot(&manifest).unwrap();
        let rebuilt =
            super::lower_bmc_source_snapshot_model(&snapshot.manifest.contents, &snapshot.sources)
                .unwrap();
        assert_eq!(q3aformal_model::serialize_tir(&rebuilt), expected);

        for expression in ["req |=> clk", "req |-> ##[1:$] ack"] {
            let mut project = super::load_simple_project(&manifest).unwrap();
            let source = include_str!("../fixtures/bmc-temporal-assumptions/source.sv")
                .replace("req ##1 ack", expression);
            project.sources[0].contents = source.into_bytes().into();
            let model = super::lower_loaded_model(
                project,
                super::SyntaxProfile::Released,
                false,
                super::AssumptionScope::Bounded,
            );
            assert!(
                !model
                    .as_ref()
                    .is_some_and(super::bmc_assumptions_use_data_signals),
                "{expression}"
            );
        }
    }

    #[test]
    fn bmc_state_and_wire_assumptions_match_frozen_cpp_and_recompile_from_snapshot() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/bmc-state-assumptions/project.q3a");
        let expected = include_str!("../fixtures/bmc-state-assumptions/reference.tir.json")
            .trim_end_matches(['\r', '\n']);
        let model = super::lower_bmc_project_model(&manifest).expect("bounded assumptions lower");
        assert_eq!(q3aformal_model::serialize_tir(&model), expected);
        assert!(super::lower_pdr_project_json(&manifest).is_none());
        assert!(lower_scalar_assignments_json(&manifest).is_none());

        let snapshot = super::capture_project_source_snapshot(&manifest).unwrap();
        let rebuilt =
            super::lower_bmc_source_snapshot_model(&snapshot.manifest.contents, &snapshot.sources)
                .unwrap();
        assert_eq!(q3aformal_model::serialize_tir(&rebuilt), expected);
    }

    #[test]
    fn bmc_sampled_assumptions_match_frozen_cpp_and_recompile_from_snapshot() {
        let fixtures =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/lower-history-assumptions");
        for (name, expected) in [
            (
                "direct",
                include_str!("../fixtures/lower-history-assumptions/direct.tir.json"),
            ),
            (
                "implication",
                include_str!("../fixtures/lower-history-assumptions/implication.tir.json"),
            ),
            (
                "feasible",
                include_str!("../fixtures/lower-history-assumptions/feasible.tir.json"),
            ),
            (
                "hierarchy",
                include_str!("../fixtures/lower-history-assumptions/hierarchy.tir.json"),
            ),
        ] {
            let manifest = fixtures.join(format!("{name}.q3a"));
            let model =
                super::lower_bmc_project_model(&manifest).expect("sampled assumptions lower");
            assert_eq!(
                q3aformal_model::serialize_tir(&model),
                expected.trim_end(),
                "{name}"
            );
            assert!(super::lower_pdr_project_json(&manifest).is_none());
            assert!(lower_scalar_assignments_json(&manifest).is_none());

            let snapshot = super::capture_project_source_snapshot(&manifest).unwrap();
            let rebuilt = super::lower_bmc_source_snapshot_model(
                &snapshot.manifest.contents,
                &snapshot.sources,
            )
            .unwrap();
            assert_eq!(
                q3aformal_model::serialize_tir(&rebuilt),
                expected.trim_end(),
                "{name}"
            );
        }
    }

    #[test]
    fn direct_cover_property_lowers_without_claiming_cover_reachability() {
        let manifest =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/direct-cover/project.q3a");
        let tir = lower_scalar_assignments_json(&manifest)
            .expect("a direct single-sample cover fits the native lowering subset");
        assert!(tir.contains("\"kind\":\"cover\""));
        assert!(tir.contains("\"name\":\"p_req\""));
    }

    #[test]
    fn temporal_cover_projects_match_frozen_cpp_tir() {
        let manifest =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/temporal-cover/project.q3a");
        let tir = lower_scalar_assignments_json(&manifest)
            .expect("finite standalone temporal covers fit the native lowering subset");
        assert_eq!(
            tir,
            include_str!("../fixtures/temporal-cover/reference.tir.json")
                .trim_end_matches(['\r', '\n'])
        );

        let module = "module temporal_cover(input logic clk, req, ack);\n";
        for expression in ["req |-> ##[1:$] ack", "req ##[1:$] ack"] {
            let mut project =
                super::load_simple_project(&manifest).expect("valid temporal cover manifest");
            let source =
                format!("{module}c: cover property (@(posedge clk) {expression});\nendmodule\n");
            project.sources[0].contents = source.into_bytes().into();
            assert!(
                super::lower_loaded_model(
                    project,
                    super::SyntaxProfile::Released,
                    false,
                    super::AssumptionScope::None,
                )
                .is_none(),
                "{expression}"
            );
        }
    }

    #[test]
    fn linear_cover_implication_matches_frozen_cpp_tir() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/cover-implication/project.q3a");
        let tir = lower_scalar_assignments_json(&manifest)
            .expect("finite linear cover implications fit the native lowering subset");
        assert_eq!(
            tir,
            include_str!("../fixtures/cover-implication/reference.tir.json")
                .trim_end_matches(['\r', '\n'])
        );
    }

    #[test]
    fn lower_positional_hierarchy_matches_frozen_cpp_tir() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-hierarchy-scalar/positional.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("positional child port connections follow the declared port order");
        assert_eq!(
            model,
            include_str!("../fixtures/lower-hierarchy-scalar/positional-reference.json")
                .trim_end_matches(['\r', '\n'])
        );
        assert_eq!(
            inspect_elaborated_project_json(&manifest).as_deref(),
            Some(
                "{\"schema_version\":1,\"exit_code\":0,\"status\":\"ELABORATED\",\"profile\":\"Q3A-P0-R0.9.1\",\"top\":\"lower_hierarchy_positional_top\",\"source_set_sha256\":\"d4cf00dd3bd9a04034220f120c66114ec7cea796091ea4a8b4cc73c4e22845cd\",\"source_count\":1}\n"
            )
        );
    }

    #[test]
    fn lower_vector_hierarchy_matches_frozen_cpp_tir_and_elaboration_json() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-hierarchy-vector/project.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("exact-width vector pass-through hierarchy fits the bounded alias subset");
        assert_eq!(
            model,
            include_str!("../fixtures/lower-hierarchy-vector/reference.json")
                .trim_end_matches(['\r', '\n'])
        );
        let expected_metadata = format!(
            "{}\n",
            include_str!("../fixtures/lower-hierarchy-vector/elaborate.json")
                .trim_end_matches(['\r', '\n'])
        );
        assert_eq!(
            inspect_elaborated_project_json(&manifest).as_deref(),
            Some(expected_metadata.as_str())
        );
    }

    #[test]
    fn lower_top_assertion_over_hierarchy_matches_frozen_cpp_tir() {
        let fixture = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-hierarchy-direct-property");
        let manifest = fixture.join("project.q3a");
        let expected = include_str!("../fixtures/lower-hierarchy-direct-property/reference.json")
            .trim_end_matches(['\r', '\n']);
        assert_eq!(
            super::lower_pdr_project_json(&manifest).as_deref(),
            Some(expected)
        );

        let root = std::env::temp_dir().join(format!(
            "q3a-hierarchy-direct-property-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        std::fs::create_dir(&root).unwrap();
        std::fs::copy(manifest, root.join("project.q3a")).unwrap();
        let top = std::fs::read_to_string(fixture.join("top.sv")).unwrap();
        let leaf = std::fs::read_to_string(fixture.join("leaf.sv")).unwrap();
        std::fs::write(root.join("top.sv"), &top).unwrap();
        std::fs::write(
            root.join("leaf.sv"),
            leaf.replace(
                "endmodule",
                "p_child: assert property (@(posedge i) i == o); endmodule",
            ),
        )
        .unwrap();
        assert!(super::lower_pdr_project_json(&root.join("project.q3a")).is_none());
        std::fs::write(root.join("leaf.sv"), leaf).unwrap();
        std::fs::write(root.join("top.sv"), top.replace("y == a", "a |=> y")).unwrap();
        assert!(super::lower_pdr_project_json(&root.join("project.q3a")).is_none());
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn lower_properties_of_repeated_child_instances_matches_frozen_cpp() {
        let fixture = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-hierarchy-child-property/project.q3a");
        let expected =
            include_str!("../fixtures/lower-hierarchy-child-property/reference.json").trim_end();
        let model = super::lower_bmc_project_model(&fixture).expect("child property aliases lower");
        assert_eq!(super::serialize_tir(&model), expected);
        assert_eq!(
            super::lower_pdr_project_json(&fixture).as_deref(),
            Some(expected)
        );
    }

    #[test]
    fn lower_fixed_child_temporal_properties_matches_frozen_cpp_for_bmc_only() {
        let fixture = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-hierarchy-child-temporal/project.q3a");
        let expected =
            include_str!("../fixtures/lower-hierarchy-child-temporal/reference.json").trim_end();
        let model =
            super::lower_bmc_project_model(&fixture).expect("child temporal properties lower");
        assert_eq!(super::serialize_tir(&model), expected);
        assert!(super::lower_pdr_project_json(&fixture).is_none());
    }

    #[test]
    fn sibling_history_and_top_share_frozen_sample_chains() {
        let fixture = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-hierarchy-child-history/project.q3a");
        let expected =
            include_str!("../fixtures/lower-hierarchy-child-history/reference.json").trim_end();
        let model = super::lower_bmc_project_model(&fixture).expect("child sampled history lowers");
        assert_eq!(super::serialize_tir(&model), expected);
        assert_eq!(model.history_guards.len(), 2);
        assert_eq!(model.next_state_equations.len(), 6);
        assert!(super::lower_pdr_project_json(&fixture).is_none());
    }

    #[test]
    fn nested_history_guards_match_frozen_cpp_and_snapshot_recompilation() {
        let fixture = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-history-hierarchy-nested");
        for project in ["deep", "parallel"] {
            let manifest = fixture.join(format!("{project}.q3a"));
            let expected =
                std::fs::read_to_string(fixture.join(format!("{project}-tir.json"))).unwrap();
            let model =
                super::lower_bmc_project_model(&manifest).expect("nested sampled history lowers");
            assert_eq!(super::serialize_tir(&model), expected.trim_end());
            let snapshot = capture_project_source_snapshot(&manifest).unwrap();
            let rebuilt = super::lower_bmc_source_snapshot_model(
                &snapshot.manifest.contents,
                &snapshot.sources,
            )
            .unwrap();
            assert_eq!(super::serialize_tir(&rebuilt), expected.trim_end());
            assert!(super::lower_pdr_project_json(&manifest).is_none());
        }

        let root = super::create_snapshot_temp_root(&std::sync::atomic::AtomicU64::new(0)).unwrap();
        let manifest = root.join("deep.q3a");
        std::fs::copy(fixture.join("deep.q3a"), &manifest).unwrap();
        std::fs::copy(fixture.join("child.sv"), root.join("child.sv")).unwrap();
        let source = std::fs::read_to_string(fixture.join("deep.sv")).unwrap();
        for actual in ["~a", "clk"] {
            std::fs::write(
                root.join("deep.sv"),
                source.replacen(".d(a)", &format!(".d({actual})"), 1),
            )
            .unwrap();
            assert!(
                super::lower_bmc_project_model(&manifest).is_none(),
                "{actual}"
            );
        }
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn lower_explicit_top_among_unrelated_modules_matches_frozen_cpp() {
        let fixture = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/lower-selected-top");
        let manifest = fixture.join("project.q3a");
        let expected = include_str!("../fixtures/lower-selected-top/reference.json").trim_end();
        let model = super::lower_bmc_project_model(&manifest).expect("selected top model");
        assert_eq!(super::serialize_tir(&model), expected);
        assert_eq!(
            super::lower_pdr_project_json(&manifest).as_deref(),
            Some(expected)
        );

        let root = std::env::temp_dir().join(format!(
            "q3a-explicit-top-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        std::fs::create_dir(&root).unwrap();
        let copied = root.join("project.q3a");
        std::fs::copy(&manifest, &copied).unwrap();
        std::fs::copy(fixture.join("main.sv"), root.join("main.sv")).unwrap();
        let spare = root.join("standalone.sv");
        for source in [
            "module dut(input logic x); endmodule\n",
            "module unrelated(input logic x); endmodule\nmodule unrelated(input logic x); endmodule\n",
        ] {
            std::fs::write(&spare, source).unwrap();
            assert!(super::lower_pdr_project_json(&copied).is_none());
        }
        std::fs::copy(fixture.join("standalone.sv"), spare).unwrap();
        let missing = std::fs::read_to_string(&copied)
            .unwrap()
            .replace("top dut", "top absent");
        std::fs::write(&copied, missing).unwrap();
        assert!(super::lower_pdr_project_json(&copied).is_none());
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn vector_hierarchy_operator_stays_on_reference_path() {
        use std::time::{SystemTime, UNIX_EPOCH};

        let fixture = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-hierarchy-vector/lower_hierarchy_vector.sv");
        let source = std::fs::read_to_string(fixture).unwrap();
        let source = source.replace(
            "assign leaf_out = leaf_in;",
            "assign leaf_out = leaf_in ^ 4'b0001;",
        );
        let root = std::env::temp_dir().join(format!(
            "q3a-vector-hierarchy-fallback-{}-{}",
            std::process::id(),
            SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        std::fs::create_dir(&root).unwrap();
        std::fs::write(
            root.join("project.q3a"),
            r#"Q3AFORMAL_PROJECT 2
top vector_pass_top
source systemverilog "lower_hierarchy_vector.sv"
option profile Q3A-P0-R0.9.1
option engine pdr
option depth 4
"#,
        )
        .unwrap();
        std::fs::write(root.join("lower_hierarchy_vector.sv"), source).unwrap();

        let result = lower_scalar_assignments_json(&root.join("project.q3a"));
        std::fs::remove_dir_all(root).unwrap();
        assert!(result.is_none());
    }

    #[test]
    fn recursive_hierarchy_falls_back_and_vector_compare_hierarchy_matches_frozen_cpp() {
        let root = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
        let recursive = root.join("../../q3aformal/prototype/recursive-instance.q3a");
        let wide = root.join("../../q3aformal/prototype/hierarchy-named.q3a");
        assert!(lower_scalar_assignments_json(&recursive).is_none());
        assert!(inspect_elaborated_project_json(&recursive).is_none());
        assert_eq!(
            lower_scalar_assignments_json(&wide).as_deref(),
            Some(
                include_str!("../fixtures/lower-hierarchy-vector-compare/reference.json")
                    .trim_end_matches(['\r', '\n'])
            )
        );
        assert_eq!(
            inspect_elaborated_project_json(&wide).as_deref(),
            Some(
                format!(
                    "{}\n",
                    include_str!("../fixtures/lower-hierarchy-vector-compare/elaborate.json")
                        .trim_end_matches(['\r', '\n'])
                )
                .as_str()
            )
        );
    }

    #[test]
    fn lower_scalar_continuous_assignment_matches_frozen_cpp_tir() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("../model/tests/fixtures/serializer_simple.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("simple one-bit continuous assignment is in the Rust lowerer subset");
        assert_eq!(
            model,
            include_str!("../../model/tests/fixtures/serializer_simple.reference.json")
                .trim_end_matches(['\r', '\n'])
        );
    }

    #[test]
    fn lower_scalar_binary_assignment_matches_frozen_cpp_tir() {
        let manifest =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/lower-binary/project.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("single binary scalar assignments are in the Rust lowerer subset");
        assert_eq!(
            model,
            include_str!("../fixtures/lower-binary/reference.json").trim_end_matches(['\r', '\n'])
        );
    }

    #[test]
    fn lower_scalar_precedence_tree_matches_frozen_cpp_tir() {
        let manifest =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/lower-precedence/project.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("precedence-aware scalar bitwise expression is in the Rust subset");
        assert_eq!(
            model,
            include_str!("../fixtures/lower-precedence/reference.json")
                .trim_end_matches(['\r', '\n'])
        );
    }

    #[test]
    fn lower_scalar_bit_literals_match_frozen_cpp_tir() {
        let manifest =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/lower-constant/project.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("one-bit binary literals are in the Rust lowerer subset");
        assert_eq!(
            model,
            include_str!("../fixtures/lower-constant/reference.json")
                .trim_end_matches(['\r', '\n'])
        );
    }

    #[test]
    fn lower_scalar_conditional_assignments_match_frozen_cpp_tir() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-conditional/project.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("scalar conditional expressions are in the Rust lowerer subset");
        assert_eq!(
            model,
            include_str!("../fixtures/lower-conditional/reference.json")
                .trim_end_matches(['\r', '\n'])
        );
    }

    #[test]
    fn lower_scalar_internal_wire_chain_matches_frozen_cpp_tir() {
        let manifest =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/lower-internal/project.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("acyclic scalar internal wire assignments are in the Rust subset");
        assert_eq!(
            model,
            include_str!("../fixtures/lower-internal/reference.json")
                .trim_end_matches(['\r', '\n'])
        );
    }

    #[test]
    fn lower_scalar_internal_wire_cycle_stays_on_reference_path() {
        use std::time::{SystemTime, UNIX_EPOCH};

        let fixture = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-internal/lower_internal.sv");
        let source = std::fs::read_to_string(fixture)
            .unwrap()
            .replace("assign n0 = sel & a;", "assign n0 = n1 & a;");
        let root = std::env::temp_dir().join(format!(
            "q3a-lower-scalar-cycle-{}-{}",
            std::process::id(),
            SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        std::fs::create_dir(&root).unwrap();
        std::fs::write(
            root.join("project.q3a"),
            "Q3AFORMAL_PROJECT 2\ntop lower_internal\nsource lower_internal.sv\noption profile Q3A-P0-R0.9.1\noption engine pdr\noption depth 4\n",
        )
        .unwrap();
        std::fs::write(root.join("lower_internal.sv"), source).unwrap();

        let result = lower_scalar_assignments_json(&root.join("project.q3a"));
        std::fs::remove_dir_all(root).unwrap();
        assert!(result.is_none());
    }

    #[test]
    fn lower_scalar_undriven_internal_wire_stays_on_reference_path() {
        use std::time::{SystemTime, UNIX_EPOCH};

        let fixture = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-internal/lower_internal.sv");
        let source = std::fs::read_to_string(fixture)
            .unwrap()
            .replace("logic n1;", "logic n1;\n  logic unused_wire;");
        let root = std::env::temp_dir().join(format!(
            "q3a-lower-scalar-undriven-{}-{}",
            std::process::id(),
            SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        std::fs::create_dir(&root).unwrap();
        std::fs::write(
            root.join("project.q3a"),
            "Q3AFORMAL_PROJECT 2\ntop lower_internal\nsource lower_internal.sv\noption profile Q3A-P0-R0.9.1\noption engine pdr\noption depth 4\n",
        )
        .unwrap();
        std::fs::write(root.join("lower_internal.sv"), source).unwrap();

        let result = lower_scalar_assignments_json(&root.join("project.q3a"));
        std::fs::remove_dir_all(root).unwrap();
        assert!(result.is_none());
    }

    #[test]
    fn lower_single_clocked_block_matches_frozen_cpp_tir() {
        let manifest =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/lower-state/project.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("single-clock scalar nonblocking assignments are in the Rust subset");
        assert_eq!(
            model,
            include_str!("../fixtures/lower-state/reference.json").trim_end_matches(['\r', '\n'])
        );
    }

    #[test]
    fn lower_always_ff_single_statement_without_begin_matches_frozen_cpp_tir() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-single-statement/project.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("an always_ff body may be a single statement without begin/end");
        assert_eq!(
            model,
            include_str!("../fixtures/lower-single-statement/reference.json")
                .trim_end_matches(['\r', '\n'])
        );
    }

    #[test]
    fn lower_synchronous_reset_if_else_matches_frozen_cpp_tir() {
        let manifest =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/lower-sync-reset/project.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("single-target scalar if/else state update is in the Rust subset");
        assert_eq!(
            model,
            include_str!("../fixtures/lower-sync-reset/reference.json")
                .trim_end_matches(['\r', '\n'])
        );
    }

    #[test]
    fn lower_enable_without_else_holds_pre_edge_state_and_matches_frozen_cpp_tir() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-enable-hold/project.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("single-target scalar if-without-else is in the Rust subset");
        assert_eq!(
            model,
            include_str!("../fixtures/lower-enable-hold/reference.json")
                .trim_end_matches(['\r', '\n'])
        );
    }

    #[test]
    fn lower_scalar_else_if_chain_matches_frozen_cpp_tir() {
        let manifest =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/lower-else-if/project.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("same-target scalar else-if chain is in the Rust subset");
        assert_eq!(
            model,
            include_str!("../fixtures/lower-else-if/reference.json").trim_end_matches(['\r', '\n'])
        );
    }

    #[test]
    fn lower_scalar_case_matches_frozen_cpp_tir() {
        let manifest =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/lower-case/project.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("same-target one-bit case with default is in the Rust subset");
        assert_eq!(
            model,
            include_str!("../fixtures/lower-case/reference.json").trim_end_matches(['\r', '\n'])
        );
    }

    #[test]
    fn lower_one_bit_casez_wildcards_match_frozen_cpp_tir() {
        let manifest =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/lower-casez/project.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("one-bit casez labels 0, 1, ?, and Z fit the restricted lowerer");
        assert_eq!(
            model,
            include_str!("../fixtures/lower-casez/reference.json").trim_end_matches(['\r', '\n'])
        );
    }

    #[test]
    fn lower_multi_bit_casez_patterns_match_frozen_cpp_tir() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-vector-casez/project.q3a");
        let model = lower_scalar_assignments_json(&manifest).expect(
            "unsigned multi-bit binary, octal, and hexadecimal casez labels fit the Rust subset",
        );
        assert_eq!(
            model,
            include_str!("../fixtures/lower-vector-casez/reference.json")
                .trim_end_matches(['\r', '\n'])
        );
    }

    #[test]
    fn non_ansi_net_ports_match_frozen_cpp_and_reject_unqualified_declarations() {
        let fixture =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/lower-legacy-net-ports");
        let project = fixture.join("project.q3a");
        let model = super::lower_bmc_project_model(&project).expect("legacy net ports lower");
        let expected = include_str!("../fixtures/lower-legacy-net-ports/reference.json").trim_end();
        assert_eq!(q3aformal_model::serialize_tir(&model), expected);
        assert_eq!(
            super::inspect_project_report(&project).unwrap(),
            include_str!("../fixtures/lower-legacy-net-ports/parse.txt")
        );
        for source in [
            "module m(y, a); input a; assign y = a; endmodule",
            "module m(y, a); input b; output y; assign y = a; endmodule",
            "module m(y, a); input a; input a; output y; assign y = a; endmodule",
            "module m(y, y); output y; endmodule",
            "module m(y, a); input a; output y; reg y; endmodule",
            "module m(y, a); input a; output y; always @* y = a; endmodule",
        ] {
            let tokens = q3aformal_frontend::tokenize(source.as_bytes(), "m.sv").unwrap();
            assert!(
                super::inspect_source_report("m.sv", &tokens).is_none(),
                "{source}"
            );
        }
    }

    #[test]
    fn non_ansi_net_ports_with_clocked_local_state_match_frozen_cpp() {
        let fixture =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/lower-legacy-net-clocked");
        let project = fixture.join("project.q3a");
        let model = super::lower_bmc_project_model(&project).expect("legacy net ports lower");
        assert_eq!(
            q3aformal_model::serialize_tir(&model),
            include_str!("../fixtures/lower-legacy-net-clocked/reference.json").trim_end()
        );
        assert_eq!(
            super::inspect_project_report(&project).unwrap(),
            include_str!("../fixtures/lower-legacy-net-clocked/parse.txt")
        );
        for source in [
            "module m(y,clk,d); input clk,d; output y; always_ff @(posedge clk) y <= d; endmodule",
            "module m(y,clk,d); input clk,d; output y; wire q; always_ff @(posedge clk) q <= d; assign y=q; endmodule",
            "module m(y,clk,d); input clk,d; output y; logic q; wire q; always_ff @(posedge clk) q <= d; assign y=q; endmodule",
            "module m(y,clk,d); input clk,d; output y; logic q; always_ff @(negedge clk) q <= d; assign y=q; endmodule",
        ] {
            let tokens = q3aformal_frontend::tokenize(source.as_bytes(), "m.sv").unwrap();
            assert!(
                super::inspect_source_report("m.sv", &tokens).is_none(),
                "{source}"
            );
        }
    }

    #[test]
    fn non_ansi_clocked_output_reg_matches_frozen_cpp() {
        let project = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-legacy-output-reg/project.q3a");
        let model =
            super::lower_bmc_project_model(&project).expect("legacy output register lowers");
        assert_eq!(
            super::serialize_tir(&model),
            include_str!("../fixtures/lower-legacy-output-reg/reference.json").trim_end()
        );
        assert_eq!(
            super::inspect_project_report(&project).unwrap(),
            include_str!("../fixtures/lower-legacy-output-reg/parse.txt")
        );
        for source in [
            "module m(y,clk,d); input clk; input reg d; output reg y; always_ff @(posedge clk) y <= d; endmodule",
            "module m(y,clk,d); input clk,d; output reg signed y; always_ff @(posedge clk) y <= d; endmodule",
            "module m(y,clk,d); input clk,d; output reg y; reg y; always_ff @(posedge clk) y <= d; endmodule",
            "module m(y,clk,d); input clk,d; output reg y; always_ff @(posedge clk) y = d; endmodule",
            "module m(y,clk,d); input clk,d; output reg y; always_ff @(posedge clk) y <= d; always_ff @(posedge clk) y <= d; endmodule",
            "module m(y,clk,d); input clk,d; output reg y; assign y = d; endmodule",
        ] {
            let tokens = q3aformal_frontend::tokenize(source.as_bytes(), "m.sv").unwrap();
            assert!(
                super::inspect_source_report("m.sv", &tokens).is_none(),
                "{source}"
            );
        }
    }

    #[test]
    fn non_ansi_separate_output_register_declarations_match_frozen_cpp() {
        let fixtures =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/lower-legacy-redeclared-reg");
        for name in ["legacy_scalar", "legacy_inherited", "legacy_reset"] {
            let project = fixtures.join(format!("{name}.q3a"));
            let model = super::lower_bmc_project_model(&project).expect(name);
            assert_eq!(
                super::serialize_tir(&model),
                std::fs::read_to_string(fixtures.join(format!("{name}.json")))
                    .unwrap()
                    .trim_end(),
                "{name}"
            );
            assert_eq!(
                super::inspect_project_report(&project).unwrap(),
                std::fs::read_to_string(fixtures.join(format!("{name}.txt"))).unwrap(),
                "{name}"
            );
        }
        for source in [
            "module m(y,c,d); input c,d; output [1:0] y; reg [2:0] y; always_ff @(posedge c) y <= d; endmodule",
            "module m(y,c,d); input c,d; output y; reg signed y; always_ff @(posedge c) y <= d; endmodule",
            "module m(y,c,d); input c,d; output reg y; reg y; always_ff @(posedge c) y <= d; endmodule",
            "module m(y,c,d); input c,d; output y; reg y; reg y; always_ff @(posedge c) y <= d; endmodule",
            "module m(y,c,d); input c,d; output y; reg y; always_ff @(posedge c) if (d) y <= 1'b0; else d <= y; endmodule",
            "module m(y,c,d); input c,d; output y; reg y; always_ff @(posedge c or negedge d) if (!d) y <= 1'b0; else y <= d; endmodule",
        ] {
            let tokens = q3aformal_frontend::tokenize(source.as_bytes(), "m.sv").unwrap();
            assert!(
                super::inspect_source_report("m.sv", &tokens).is_none(),
                "{source}"
            );
        }
    }

    #[test]
    fn product_bmc_lowers_flat_packed_member_reads_like_frozen_cpp() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-flat-packed-struct/project.q3a");
        let model = super::lower_bmc_project_model(&manifest)
            .expect("module-local unsigned flat struct with whole-field reads");
        let expected = include_str!("../fixtures/lower-flat-packed-struct/reference.json")
            .trim_end_matches(['\r', '\n']);
        assert_eq!(super::serialize_tir(&model), expected);
        assert_eq!(
            super::lower_pdr_project_json(&manifest).as_deref(),
            Some(expected)
        );
    }

    #[test]
    fn enum_constants_in_packed_comparisons_match_frozen_cpp_tir() {
        let fixture =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/lower-packed-enum-constant");
        let expected =
            include_str!("../fixtures/lower-packed-enum-constant/reference.json").trim_end();
        let project = fixture.join("project.q3a");
        let model = super::lower_bmc_project_model(&project)
            .expect("same-width comparisons may use local unsigned enum constants");
        assert_eq!(super::serialize_tir(&model), expected);
        assert_eq!(
            super::lower_pdr_project_json(&project).as_deref(),
            Some(expected)
        );
        assert!(super::lower_bmc_project_model(&fixture.join("implicit-cast.q3a")).is_none());
    }

    #[test]
    fn unsigned_packed_power_matches_frozen_cpp_tir() {
        let fixture = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/lower-packed-power");
        let actual = super::lower_scalar_assignments_json(&fixture.join("project.q3a"))
            .expect("bounded unsigned packed power works in R0.10");
        let expected = include_str!("../fixtures/lower-packed-power/reference.json").trim_end();
        assert_eq!(actual, expected);
        for name in ["legacy.q3a", "signed.q3a", "context.q3a"] {
            assert!(super::lower_bmc_project_model(&fixture.join(name)).is_none());
        }
    }

    #[test]
    fn signed_int_width_defaults_and_overrides_match_frozen_cpp_tir() {
        let fixture = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-static-width-parameters");
        for (project, reference) in [
            (
                "defaults.q3a",
                include_str!("../fixtures/lower-static-width-parameters/defaults.json"),
            ),
            (
                "override.q3a",
                include_str!("../fixtures/lower-static-width-parameters/override.json"),
            ),
        ] {
            let model = super::lower_bmc_project_model(&fixture.join(project))
                .expect("signed width parameters should lower in the product subset");
            assert_eq!(q3aformal_model::serialize_tir(&model), reference.trim_end());
        }
        assert!(super::lower_bmc_project_model(&fixture.join("expression-override.q3a")).is_none());
    }

    #[test]
    fn direct_signed_parameter_values_match_frozen_cpp_tir() {
        let fixture =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/lower-direct-parameter-value");
        for (manifest, reference) in [
            (
                "defaults.q3a",
                include_str!("../fixtures/lower-direct-parameter-value/defaults.json"),
            ),
            (
                "override.q3a",
                include_str!("../fixtures/lower-direct-parameter-value/override.json"),
            ),
        ] {
            let model = super::lower_bounded_project_model(&fixture.join(manifest))
                .expect("whole-signal parameter assignments lower");
            assert_eq!(q3aformal_model::serialize_tir(&model), reference.trim_end());
        }
        assert!(super::lower_bounded_project_model(&fixture.join("expression.q3a")).is_none());
    }

    #[test]
    fn parameterized_packed_selects_match_frozen_cpp_tir() {
        let fixture = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-static-parameter-select");
        for (file, reference) in [
            (
                "defaults.q3a",
                include_str!("../fixtures/lower-static-parameter-select/defaults.json"),
            ),
            (
                "override.q3a",
                include_str!("../fixtures/lower-static-parameter-select/override.json"),
            ),
        ] {
            let model = super::lower_bmc_project_model(&fixture.join(file))
                .expect("static packed select lowers");
            assert_eq!(q3aformal_model::serialize_tir(&model), reference.trim_end());
        }
        assert!(super::lower_bmc_project_model(&fixture.join("out-of-range.q3a")).is_none());
    }

    #[test]
    fn fixed_packed_shifts_match_frozen_cpp_tir() {
        let project = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-packed-fixed-shift/project.q3a");
        let reference =
            include_str!("../fixtures/lower-packed-fixed-shift/reference.json").trim_end();
        let model = super::lower_bmc_project_model(&project).expect("fixed shifts should lower");
        let actual = q3aformal_model::serialize_tir(&model);
        assert_eq!(actual, reference);
    }

    #[test]
    fn runtime_packed_shifts_match_frozen_cpp_tir_in_expanded_profile() {
        let fixtures =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/lower-packed-runtime-shift");
        let expected =
            include_str!("../fixtures/lower-packed-runtime-shift/reference.json").trim_end();
        let actual = super::lower_scalar_assignments_json(&fixtures.join("project.q3a"))
            .expect("direct unsigned runtime shifts fit the expanded profile");
        assert_eq!(actual, expected);
        assert!(super::lower_bmc_project_model(&fixtures.join("legacy.q3a")).is_none());
    }

    #[test]
    fn enum_storage_with_same_type_continuous_drivers_matches_frozen_cpp_tir() {
        let fixture =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/lower-packed-enum-storage");
        let expected =
            include_str!("../fixtures/lower-packed-enum-storage/reference.json").trim_end();
        let project = fixture.join("project.q3a");
        let model = super::lower_bmc_project_model(&project)
            .expect("local enum signals can be driven by a same-type signal or constant");
        assert_eq!(super::serialize_tir(&model), expected);
        assert_eq!(
            super::lower_pdr_project_json(&project).as_deref(),
            Some(expected)
        );
        assert!(super::lower_bmc_project_model(&fixture.join("wrong-enum-type.q3a")).is_none());
    }

    #[test]
    fn lower_expanded_profile_packed_multiply_matches_frozen_cpp_tir() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-vector-multiply/project.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("same-width unsigned multiplication is supported in profile R0.10");
        assert_eq!(
            model,
            include_str!("../fixtures/lower-vector-multiply/reference.json")
                .trim_end_matches(['\r', '\n'])
        );
    }

    #[test]
    fn lower_expanded_profile_unsigned_division_and_modulo_match_frozen_cpp_tir() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-vector-divmod/project.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("same-width unsigned division and modulo fit the guarded R0.10 subset");
        assert_eq!(
            model,
            include_str!("../fixtures/lower-vector-divmod/reference.json")
                .trim_end_matches(['\r', '\n'])
        );
    }

    #[test]
    fn packed_multiply_stays_outside_released_profile() {
        let root = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/lower-vector-multiply");
        let manifest = std::fs::read_to_string(root.join("project.q3a")).unwrap();
        let released = manifest.replace(EXPANDED_PROFILE, DEFAULT_PROFILE);
        let temp = std::env::temp_dir().join(format!(
            "q3a-multiply-profile-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        std::fs::create_dir(&temp).unwrap();
        std::fs::write(temp.join("project.q3a"), released).unwrap();
        std::fs::copy(
            root.join("lower_vector_multiply.sv"),
            temp.join("lower_vector_multiply.sv"),
        )
        .unwrap();
        assert!(lower_scalar_assignments_json(&temp.join("project.q3a")).is_none());
        std::fs::remove_dir_all(temp).unwrap();
    }

    #[test]
    fn lower_multi_bit_casez_width_mismatch_signed_selector_and_x_pattern_stay_on_reference_path() {
        use std::time::{SystemTime, UNIX_EPOCH};

        let fixture = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-vector-casez/lower_vector_casez.sv");
        let source = std::fs::read_to_string(fixture).unwrap();
        let variants = [
            source.replace("4'b10??: q <= a;", "3'b1??: q <= a;"),
            source.replace("input logic [3:0] sel", "input logic signed [3:0] sel"),
            source.replace("4'b10??: q <= a;", "4'b10x?: q <= a;"),
        ];
        for (index, variant) in variants.into_iter().enumerate() {
            assert_ne!(source, variant);
            let root = std::env::temp_dir().join(format!(
                "q3a-lower-vector-casez-reject-{}-{}-{}",
                std::process::id(),
                index,
                SystemTime::now()
                    .duration_since(UNIX_EPOCH)
                    .unwrap()
                    .as_nanos()
            ));
            std::fs::create_dir(&root).unwrap();
            std::fs::write(
                root.join("project.q3a"),
                "Q3AFORMAL_PROJECT 2\ntop lower_vector_casez\nsource systemverilog \"lower_vector_casez.sv\"\noption profile Q3A-P0-R0.9.1\noption engine pdr\noption depth 4\n",
            )
            .unwrap();
            std::fs::write(root.join("lower_vector_casez.sv"), variant).unwrap();
            let lowered = lower_scalar_assignments_json(&root.join("project.q3a"));
            std::fs::remove_dir_all(root).unwrap();
            assert!(lowered.is_none(), "unsupported casez variant {index}");
        }
    }

    #[test]
    fn lower_multi_bit_case_with_vector_state_matches_frozen_cpp_tir() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-vector-case/project.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("exact-width unsigned multi-bit case labels fit the Rust subset");
        assert_eq!(
            model,
            include_str!("../fixtures/lower-vector-case/reference.json")
                .trim_end_matches(['\r', '\n'])
        );
    }

    #[test]
    fn lower_mixed_width_comparison_with_outer_parentheses_matches_frozen_cpp_tir() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-mixed-width-comparison/project.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("a concatenation comparison with different operand widths fits the subset");
        assert_eq!(
            model,
            include_str!("../fixtures/lower-mixed-width-comparison/reference.json")
                .trim_end_matches(['\r', '\n'])
        );
    }

    #[test]
    fn lower_multi_bit_case_with_mismatched_label_width_stays_on_reference_path() {
        use std::time::{SystemTime, UNIX_EPOCH};

        let fixture = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-vector-case/lower_vector_case.sv");
        let source = std::fs::read_to_string(fixture).unwrap();
        let mismatched = source.replace("2'b01: q <= b;", "3'b001: q <= b;");
        assert_ne!(source, mismatched);
        let root = std::env::temp_dir().join(format!(
            "q3a-lower-vector-case-width-{}-{}",
            std::process::id(),
            SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        std::fs::create_dir(&root).unwrap();
        std::fs::write(
            root.join("project.q3a"),
            "Q3AFORMAL_PROJECT 2\\ntop lower_vector_case\\nsource systemverilog \\\"lower_vector_case.sv\\\"\\noption profile Q3A-P0-R0.9.1\\noption engine pdr\\noption depth 4\\n",
        )
        .unwrap();
        std::fs::write(root.join("lower_vector_case.sv"), mismatched).unwrap();
        let lowered = lower_scalar_assignments_json(&root.join("project.q3a"));
        std::fs::remove_dir_all(root).unwrap();
        assert!(lowered.is_none());
    }

    #[test]
    fn lower_vector_case_with_guard_and_hold_matches_frozen_cpp_tir() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-vector-state/project.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("a one-bit guarded case can select exact-width vector state values");
        assert_eq!(
            model,
            include_str!("../fixtures/lower-vector-state/reference.json")
                .trim_end_matches(['\r', '\n'])
        );
    }

    #[test]
    fn lower_vector_direct_state_copy_matches_frozen_cpp_tir() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-vector-copy/project.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("an exact-width whole-vector state copy fits the subset");
        assert_eq!(
            model,
            include_str!("../fixtures/lower-vector-copy/reference.json")
                .trim_end_matches(['\r', '\n'])
        );
    }

    #[test]
    fn lower_vector_width_mismatch_and_vector_operator_stay_on_reference_path() {
        use std::time::{SystemTime, UNIX_EPOCH};

        let fixture = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-vector-state/lower_vector_state.sv");
        let source = std::fs::read_to_string(fixture).unwrap();
        let signed_vector = source.replace("input logic [7:0] a", "input logic signed [7:0] a");
        let variants = [
            source.replace("input logic [7:0] a", "input logic [6:0] a"),
            source.replace("q <= a;", "q <= a ^ b;"),
            signed_vector,
        ];
        for (index, source) in variants.into_iter().enumerate() {
            let root = std::env::temp_dir().join(format!(
                "q3a-lower-vector-fallback-{}-{}-{}",
                std::process::id(),
                index,
                SystemTime::now()
                    .duration_since(UNIX_EPOCH)
                    .unwrap()
                    .as_nanos()
            ));
            std::fs::create_dir(&root).unwrap();
            std::fs::write(
                root.join("project.q3a"),
                "Q3AFORMAL_PROJECT 2\ntop lower_vector_state\nsource lower_vector_state.sv\noption profile Q3A-P0-R0.9.1\noption engine pdr\noption depth 4\n",
            )
            .unwrap();
            std::fs::write(root.join("lower_vector_state.sv"), source).unwrap();

            let result = lower_scalar_assignments_json(&root.join("project.q3a"));
            std::fs::remove_dir_all(root).unwrap();
            assert!(result.is_none());
        }
    }

    #[test]
    fn lower_case_without_default_and_unsupported_casez_pattern_stay_on_reference_path() {
        use std::time::{SystemTime, UNIX_EPOCH};

        let case_fixture =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/lower-case/lower_case.sv");
        let case_source = std::fs::read_to_string(case_fixture).unwrap();
        let casez_fixture =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/lower-casez/lower_casez.sv");
        let casez_source = std::fs::read_to_string(casez_fixture).unwrap();
        let variants = [
            case_source.replace("default: q <= c;\n", ""),
            casez_source.replace("1'bz", "1'bx"),
        ];
        for (index, source) in variants.into_iter().enumerate() {
            let root = std::env::temp_dir().join(format!(
                "q3a-lower-case-fallback-{}-{}-{}",
                std::process::id(),
                index,
                SystemTime::now()
                    .duration_since(UNIX_EPOCH)
                    .unwrap()
                    .as_nanos()
            ));
            std::fs::create_dir(&root).unwrap();
            std::fs::write(
                root.join("project.q3a"),
                "Q3AFORMAL_PROJECT 2\ntop lower_case\nsource lower_case.sv\noption profile Q3A-P0-R0.9.1\noption engine pdr\noption depth 4\n",
            )
            .unwrap();
            std::fs::write(root.join("lower_case.sv"), source).unwrap();

            let result = lower_scalar_assignments_json(&root.join("project.q3a"));
            std::fs::remove_dir_all(root).unwrap();
            assert!(result.is_none());
        }
    }

    #[test]
    fn lower_clocked_if_with_block_branch_stays_on_reference_path() {
        use std::time::{SystemTime, UNIX_EPOCH};

        let fixture = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/lower-sync-reset/lower_sync_reset.sv");
        let source = std::fs::read_to_string(fixture)
            .unwrap()
            .replace("if (!rst_n) q <= 1'b0;", "if (!rst_n) begin q <= 1'b0; end");
        assert!(source.contains("if (!rst_n) begin"));
        let root = std::env::temp_dir().join(format!(
            "q3a-lower-scalar-no-else-{}-{}",
            std::process::id(),
            SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        std::fs::create_dir(&root).unwrap();
        std::fs::write(
            root.join("project.q3a"),
            "Q3AFORMAL_PROJECT 2\ntop lower_sync_reset\nsource lower_sync_reset.sv\noption profile Q3A-P0-R0.9.1\noption engine pdr\noption depth 4\n",
        )
        .unwrap();
        std::fs::write(root.join("lower_sync_reset.sv"), source).unwrap();

        let result = lower_scalar_assignments_json(&root.join("project.q3a"));
        std::fs::remove_dir_all(root).unwrap();
        assert!(result.is_none());
    }

    #[test]
    fn lower_async_reset_process_stays_on_reference_path() {
        use std::time::{SystemTime, UNIX_EPOCH};

        let fixture =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/lower-state/lower_state.sv");
        let source = std::fs::read_to_string(fixture)
            .unwrap()
            .replace(
                "input logic e, output logic y",
                "input logic e, input logic rst_n, output logic y",
            )
            .replace("@(posedge clk)", "@(posedge clk or negedge rst_n)");
        let root = std::env::temp_dir().join(format!(
            "q3a-lower-scalar-async-reset-{}-{}",
            std::process::id(),
            SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        std::fs::create_dir(&root).unwrap();
        std::fs::write(
            root.join("project.q3a"),
            "Q3AFORMAL_PROJECT 2\ntop lower_state\nsource lower_state.sv\noption profile Q3A-P0-R0.9.1\noption engine pdr\noption depth 4\n",
        )
        .unwrap();
        std::fs::write(root.join("lower_state.sv"), source).unwrap();

        let result = lower_scalar_assignments_json(&root.join("project.q3a"));
        std::fs::remove_dir_all(root).unwrap();
        assert!(result.is_none());
    }

    #[test]
    fn lower_scalar_comparison_and_logical_precedence_matches_frozen_cpp_tir() {
        let manifest =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/lower-compare/project.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("scalar comparison and logical operators are in the Rust lowerer subset");
        assert_eq!(
            model,
            include_str!("../fixtures/lower-compare/reference.json").trim_end_matches(['\r', '\n'])
        );
    }

    #[test]
    fn lower_scalar_unary_assignments_match_frozen_cpp_tir() {
        let manifest =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/lower-unary/project.q3a");
        let model = lower_scalar_assignments_json(&manifest)
            .expect("scalar ! and ~ expressions are in the Rust lowerer subset");
        assert_eq!(
            model,
            include_str!("../fixtures/lower-unary/reference.json").trim_end_matches(['\r', '\n'])
        );
    }

    #[test]
    fn unsupported_scalar_unary_expression_stays_on_reference_path() {
        use std::time::{SystemTime, UNIX_EPOCH};

        let fixture =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/lower-binary/lower_binary.sv");
        let source = std::fs::read_to_string(fixture)
            .unwrap()
            .replace("assign y = a & b;", "assign y = ^a;");
        let root = std::env::temp_dir().join(format!(
            "q3a-lower-scalar-fallback-{}-{}",
            std::process::id(),
            SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        std::fs::create_dir(&root).unwrap();
        std::fs::write(
            root.join("project.q3a"),
            "Q3AFORMAL_PROJECT 1\ntop lower_binary\nsource lower_binary.sv\n",
        )
        .unwrap();
        std::fs::write(root.join("lower_binary.sv"), source).unwrap();

        let result = lower_scalar_assignments_json(&root.join("project.q3a"));
        std::fs::remove_dir_all(root).unwrap();
        assert!(result.is_none());
    }

    #[test]
    fn nested_filelist_and_include_project_matches_frozen_cpp_output() {
        let manifest =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/filelist-project.q3a");
        let report = inspect_project_json(&manifest)
            .expect("project-local nested filelists and includes are in the Rust subset");
        assert_eq!(report, include_str!("../fixtures/filelist-project.stdout"));
    }

    #[test]
    fn library_sources_follow_directory_and_extension_order() {
        let manifest =
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("fixtures/library-project/project.q3a");
        let report = inspect_project_json(&manifest)
            .expect("bounded filelist library lookup is within the Rust source-manager subset");
        assert_eq!(report, include_str!("../fixtures/library-project.stdout"));

        let mut project = load_simple_project(&manifest).unwrap();
        let parsed = super::parse_project_sources(&mut project).unwrap();
        assert_eq!(
            project
                .sources
                .iter()
                .map(|source| source.path.as_str())
                .collect::<Vec<_>>(),
            ["rtl/top.sv", "lib/library_leaf.sv"]
        );
        assert_eq!(
            parsed
                .iter()
                .flat_map(|source| source.modules.iter())
                .map(|module| module.header.name.as_str())
                .collect::<Vec<_>>(),
            ["library_top", "library_leaf"]
        );

        let mut default_order = load_simple_project(&manifest).unwrap();
        default_order.library_extensions.clear();
        let library = super::read_library_source(&default_order, "library_leaf")
            .unwrap()
            .unwrap();
        assert_eq!(library.path, "lib/library_leaf.v");
    }

    #[test]
    fn declared_external_source_root_matches_frozen_cpp_output() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/source-root-project/project.q3a");
        let report = inspect_project_json(&manifest)
            .expect("explicit project sources under a declared root are in the Rust subset");
        assert_eq!(
            report,
            include_str!("../fixtures/source-root-project.stdout")
        );
    }

    #[test]
    fn project_keeps_external_filelist_snapshots_in_cpp_order() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/source-root-project/project.q3a");
        let project = load_simple_project(&manifest).unwrap();
        assert_eq!(
            project
                .filelists
                .iter()
                .map(|filelist| filelist.path.as_str())
                .collect::<Vec<_>>(),
            [
                "q3a_external/0/lists/top.f",
                "q3a_external/0/lists/nested/source_files.f",
            ]
        );
        for filelist in &project.filelists {
            let relative = filelist
                .path
                .strip_prefix("q3a_external/0/")
                .expect("external filelists use the declared virtual path prefix");
            let physical = project.source_roots[0].physical.join(relative);
            assert_eq!(filelist.contents.as_ref(), std::fs::read(physical).unwrap());
            assert_eq!(
                filelist.digest,
                q3aformal_sat::sha256_hex(&filelist.contents).unwrap()
            );
        }
    }

    #[test]
    fn external_library_source_uses_the_declared_virtual_root() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("fixtures/source-root-project/project.q3a");
        let mut project = load_simple_project(&manifest).unwrap();
        let parsed = super::parse_project_sources(&mut project).unwrap();
        assert_eq!(
            project
                .sources
                .iter()
                .map(|source| source.path.as_str())
                .collect::<Vec<_>>(),
            [
                "q3a_external/0/rtl/leaf.sv",
                "rtl/top.sv",
                "q3a_external/0/lib/library_leaf.sv",
            ]
        );
        assert_eq!(
            parsed
                .iter()
                .flat_map(|source| source.modules.iter())
                .map(|module| module.header.name.as_str())
                .collect::<Vec<_>>(),
            ["shared_leaf", "source_root_top", "library_leaf"]
        );
    }

    #[test]
    fn external_source_root_include_path_cannot_escape_its_root() {
        assert!(
            super::normalize_include_candidate(Path::new("rtl"), Path::new("../../outside.svh"))
                .is_none()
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

    #[test]
    fn project_snapshot_retains_exact_manifest_source_header_and_filelist_bytes() {
        let root = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
        let manifest = root.join("fixtures/library-project/project.q3a");
        let snapshot = capture_project_source_snapshot(&manifest)
            .expect("supported library project creates a complete source snapshot");

        assert_eq!(snapshot.manifest.relative_path, "project.q3a");
        assert_eq!(snapshot.profile_id, DEFAULT_PROFILE);
        assert_eq!(snapshot.top_module, "library_top");
        assert_eq!(snapshot.manifest_version, 2);
        assert_eq!(snapshot.external_source_root_count, 0);
        assert_eq!(snapshot.include_dirs, ["include"]);
        assert_eq!(
            snapshot.manifest.contents.as_ref(),
            std::fs::read(&manifest).unwrap()
        );
        assert_eq!(
            snapshot.manifest.sha256,
            sha256_hex(&snapshot.manifest.contents).unwrap()
        );
        assert!(
            snapshot
                .sources
                .iter()
                .any(|file| file.relative_path.ends_with("rtl/top.sv"))
        );
        assert!(
            snapshot
                .sources
                .iter()
                .any(|file| file.relative_path.ends_with("library_leaf.sv"))
        );
        assert!(
            snapshot
                .headers
                .iter()
                .any(|file| file.relative_path.ends_with("library_defs.svh"))
        );
        assert!(
            snapshot
                .filelists
                .iter()
                .any(|file| file.relative_path.ends_with("lists/sources.f"))
        );
        for file in snapshot
            .sources
            .iter()
            .chain(&snapshot.headers)
            .chain(&snapshot.filelists)
        {
            assert_eq!(file.sha256, sha256_hex(&file.contents).unwrap());
        }
    }

    #[test]
    fn bounded_source_snapshot_reelaboration_reproduces_lowered_tir() {
        let manifest = b"Q3AFORMAL_PROJECT 2\ntop snapshot_top\nsource systemverilog \"rtl/snapshot_top.sv\"\noption profile Q3A-P0-R0.9.1\noption engine bmc\noption depth 0\n";
        let source = b"module snapshot_top(input logic clk, input logic req);\n  p_req: assert property (@(posedge clk) req);\nendmodule\n";
        let file = super::SnapshotFile {
            relative_path: "rtl/snapshot_top.sv".to_owned(),
            contents: std::sync::Arc::from(source.as_slice()),
            sha256: sha256_hex(source).unwrap(),
        };

        let regenerated = lower_source_snapshot_tir(manifest, std::slice::from_ref(&file))
            .expect("supported source snapshot re-elaborates");
        let parsed = q3aformal_model::parse_tir_model_for_replay(&regenerated)
            .expect("snapshot emits valid T-IR");
        assert_eq!(parsed.name, "snapshot_top");
        assert_eq!(parsed.properties[0].name, "p_req");
        assert_eq!(
            super::lower_source_snapshot_tir(manifest, &[file]).unwrap(),
            regenerated
        );

        let unsafe_file = super::SnapshotFile {
            relative_path: "../outside.sv".to_owned(),
            contents: std::sync::Arc::from(source.as_slice()),
            sha256: sha256_hex(source).unwrap(),
        };
        assert!(lower_source_snapshot_tir(manifest, &[unsafe_file]).is_err());
    }
}
