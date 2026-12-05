#![forbid(unsafe_code)]

//! Initial Rust project-input path for manifests that fit the currently ported frontend.
//!
//! Unsupported manifest directives and RTL constructs return `None`; the product
//! front door can then delegate them to the frozen C++ reference without pretending
//! that the Rust parser accepted them.

mod filelist;

use q3aformal_frontend::{
    CaseKindSyntax, ExpressionSpan, Include, PackedRangeSyntax, ParsedModuleSyntax, PortDirection,
    Preprocessor, ProcessKindSyntax, PropertyKindSyntax, ScalarType, SignalStorageSyntax,
    StatementSyntax, SyntaxProfile, Token, TokenKind, parse_module_bodies, tokenize,
};
use q3aformal_model::{
    SourceLocation, TIREquation, TIRModule, TIRSignal, TypedExpression, serialize_tir,
};
use q3aformal_sat::sha256_hex;
use std::cell::RefCell;
use std::collections::{BTreeMap, HashMap, HashSet, VecDeque};
use std::fs;
use std::path::{Component, Path, PathBuf};
use std::rc::Rc;
use std::sync::Arc;

const DEFAULT_PROFILE: &str = "Q3A-P0-R0.9.1";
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
    pub parameters: BTreeMap<String, String>,
    pub macros: BTreeMap<String, String>,
    pub include_dirs: Vec<String>,
    pub external_source_root_count: usize,
    pub sources: Vec<SnapshotFile>,
    pub headers: Vec<SnapshotFile>,
    pub filelists: Vec<SnapshotFile>,
}

struct ParsedSource {
    tokens: Vec<Token>,
    modules: Vec<ParsedModuleSyntax>,
}

#[derive(Default)]
struct Project {
    root: PathBuf,
    manifest_contents: Arc<[u8]>,
    manifest_sha256: String,
    source_roots: Vec<SourceRoot>,
    version: u8,
    profile: String,
    top: String,
    parameters: BTreeMap<String, String>,
    macros: BTreeMap<String, String>,
    initial_resets: BTreeMap<String, bool>,
    initial_values: BTreeMap<String, String>,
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

/// Elaborate a project only when the current Rust lowerer can construct a complete
/// T-IR model for its supported single-module subset. Unsupported projects remain
/// on the reference path rather than being reported as elaborated from parsing alone.
pub fn inspect_elaborated_project_json(manifest_path: &Path) -> Option<String> {
    lower_scalar_assignments_json(manifest_path)?;
    let output = inspect_project_json(manifest_path)?;
    Some(output.replace("\"status\":\"PARSED\"", "\"status\":\"ELABORATED\""))
}

fn simple_packed_shape(
    packed_ranges: &[PackedRangeSyntax],
    unpacked_ranges: &[PackedRangeSyntax],
    tokens: &[Token],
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
    let left = simple_decimal_index(range.left, tokens)?;
    let right = simple_decimal_index(range.right, tokens)?;
    let width = (i128::from(left) - i128::from(right)).unsigned_abs() + 1;
    if width > 64 {
        return None;
    }
    Some((u64::try_from(width).ok()?, Some(left), Some(right)))
}

fn simple_decimal_index(span: ExpressionSpan, tokens: &[Token]) -> Option<i64> {
    if span.after_last_token != span.first_token + 1 {
        return None;
    }
    let token = tokens.get(span.first_token)?;
    if token.kind != TokenKind::Number {
        return None;
    }
    let text = std::str::from_utf8(&token.text).ok()?.replace('_', "");
    if text.is_empty() || !text.bytes().all(|byte| byte.is_ascii_digit()) {
        return None;
    }
    text.parse().ok()
}

/// Lower the restricted single-module state/combinational subset to byte-compatible T-IR.
/// Unsupported constructs return `None` for C++ fallback.
pub fn lower_scalar_assignments_json(manifest_path: &Path) -> Option<String> {
    let mut project = load_simple_project(manifest_path)?;
    if project.profile != DEFAULT_PROFILE
        || !project.parameters.is_empty()
        || !project.input_domains.is_empty()
    {
        return None;
    }
    let parsed = parse_project_sources(&mut project)?;
    if parsed
        .iter()
        .flat_map(|source| &source.modules)
        .any(|module| !module.body.instances.is_empty())
    {
        let model = lower_hierarchical_assignments(&project, &parsed)?;
        return Some(serialize_tir(&model));
    }
    let mut modules = parsed
        .iter()
        .flat_map(|source| source.modules.iter().map(move |module| (source, module)));
    let (source, syntax) = modules.next()?;
    if modules.next().is_some()
        || syntax.header.name != project.top
        || syntax.header.parameter_port_list_present
        || !syntax.header.parameters.is_empty()
        || !syntax.body.localparams.is_empty()
        || !syntax.body.instances.is_empty()
        || syntax.body.processes.len() > 1
        || !syntax.body.typedefs.is_empty()
        || !syntax.body.properties.is_empty()
    {
        return None;
    }

    let mut model = TIRModule {
        semantic_profile: project.profile.clone(),
        input_hash: canonical_source_digest(&project)?,
        name: project.top.clone(),
        ..TIRModule::default()
    };
    let mut names = HashSet::new();
    for port in &syntax.header.ports {
        if !names.insert(port.name.clone())
            || port.direction.is_none()
            || port.type_name.is_some()
            || port.is_signed
            || !matches!(port.scalar_type, Some(ScalarType::Logic | ScalarType::Bit))
        {
            return None;
        }
        let (width, left, right) =
            simple_packed_shape(&port.packed_ranges, &port.unpacked_ranges, &source.tokens)?;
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
        if !names.insert(declaration.name.clone())
            || declaration.type_name.is_some()
            || !matches!(
                declaration.scalar_type,
                Some(ScalarType::Logic | ScalarType::Bit)
            )
            || declaration.is_signed
        {
            return None;
        }
        let (width, left, right) = simple_packed_shape(
            &declaration.packed_ranges,
            &declaration.unpacked_ranges,
            &source.tokens,
        )?;
        model.signals.push(TIRSignal {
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

    let mut driven_signals = HashSet::new();
    if let Some(process) = syntax.body.processes.first() {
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
            } if label.is_none() && local_declarations.is_empty() => statements.iter().collect(),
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
        state_updates.sort_by(|left, right| left.0.cmp(&right.0));
        model.clocks.push(clock.clone());
        for (target_name, target_width, update) in state_updates {
            let expression = lower_clocked_scalar_update(
                update,
                &target_name,
                target_width,
                &process.location,
                &source.tokens,
                &model.signals,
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
    for assignment in &syntax.body.continuous_assignments {
        let target_name = single_identifier(assignment.lvalue, &source.tokens)?;
        let target = model
            .signals
            .iter()
            .find(|signal| signal.name == target_name)?;
        if target.role == "input"
            || target.width != 1
            || !driven_signals.insert(target_name.to_owned())
        {
            return None;
        }
        if target.role == "internal"
            && syntax.body.signals.iter().any(|declaration| {
                declaration.name == target_name && declaration.storage == SignalStorageSyntax::Reg
            })
        {
            return None;
        }
        let expression =
            lower_scalar_expression(assignment.expression, &source.tokens, &model.signals)?;
        model.combinational_equations.push(TIREquation {
            target: target_name.to_owned(),
            target_width: 1,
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
    Some(serialize_tir(&model))
}

type ParsedModuleRef<'a> = (&'a ParsedSource, &'a ParsedModuleSyntax);

struct HierarchicalLowering<'a> {
    modules: HashMap<String, ParsedModuleRef<'a>>,
    active_modules: Vec<String>,
    model: TIRModule,
    driven_signals: HashSet<String>,
}

fn lower_hierarchical_assignments(project: &Project, parsed: &[ParsedSource]) -> Option<TIRModule> {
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
    let (top_source, top_syntax) = *modules.get(&project.top)?;
    let top_signals = hierarchical_module_signals(top_syntax, &top_source.tokens)?;
    let mut lowering = HierarchicalLowering {
        modules,
        active_modules: Vec::new(),
        model: TIRModule {
            semantic_profile: project.profile.clone(),
            input_hash: canonical_source_digest(project)?,
            name: project.top.clone(),
            ..TIRModule::default()
        },
        driven_signals: HashSet::new(),
    };
    let mut aliases = HashMap::new();
    for signal in &top_signals {
        let expression = scalar_signal_reference(&signal.name, signal, signal.location.clone());
        aliases.insert(signal.name.clone(), expression);
        lowering.model.signals.push(signal.clone());
    }

    lower_hierarchical_module(
        &mut lowering,
        (top_source, top_syntax),
        "",
        &top_signals,
        &aliases,
    )?;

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
    Some(lowering.model)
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
        || !syntax.body.properties.is_empty()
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
    lowering.active_modules.pop();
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
            .any(|signal| signal.name == expression.value && signal.role == "internal")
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
                    if item.labels.len() != 1 {
                        return None;
                    }
                    arms.push((item.labels[0], update, item.location.clone()));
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

fn lower_clocked_scalar_update(
    update: ClockedScalarUpdate,
    target: &str,
    target_width: u64,
    process_location: &SourceLocation,
    tokens: &[Token],
    signals: &[TIRSignal],
) -> Option<TypedExpression> {
    match update {
        ClockedScalarUpdate::Direct(span) => {
            lower_state_assignment_expression(span, target_width, tokens, signals)
        }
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
            let condition = lower_scalar_expression(condition, tokens, signals)?;
            let when_true = lower_clocked_scalar_update(
                *when_true,
                target,
                target_width,
                process_location,
                tokens,
                signals,
            )?;
            let when_false = lower_clocked_scalar_update(
                *when_false,
                target,
                target_width,
                process_location,
                tokens,
                signals,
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
            let selector = lower_scalar_expression(selector, tokens, signals)?;
            if selector.width != 1 {
                return None;
            }
            let mut fallback = lower_clocked_scalar_update(
                *default,
                target,
                target_width,
                process_location,
                tokens,
                signals,
            )?;
            for (label, branch, item_location) in arms.into_iter().rev() {
                let branch = lower_clocked_scalar_update(
                    branch,
                    target,
                    target_width,
                    process_location,
                    tokens,
                    signals,
                )?;
                if branch.width != target_width {
                    return None;
                }
                let condition = if casez {
                    lower_one_bit_casez_match(&selector, label, &item_location, tokens)?
                } else {
                    let label = lower_scalar_expression(label, tokens, signals)?;
                    if label.width != 1 {
                        return None;
                    }
                    TypedExpression {
                        kind: "binary".to_owned(),
                        value: "==".to_owned(),
                        width: 1,
                        is_signed: false,
                        location: item_location,
                        operands: vec![selector.clone(), label],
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

fn lower_state_assignment_expression(
    span: ExpressionSpan,
    target_width: u64,
    tokens: &[Token],
    signals: &[TIRSignal],
) -> Option<TypedExpression> {
    if target_width == 1 {
        return lower_scalar_expression(span, tokens, signals);
    }
    if span.after_last_token != span.first_token + 1 {
        return None;
    }
    let token = tokens.get(span.first_token)?;
    if token.kind != TokenKind::Identifier {
        return None;
    }
    let name = std::str::from_utf8(&token.text).ok()?;
    let signal = signals.iter().find(|signal| signal.name == name)?;
    if signal.width != target_width
        || !matches!(
            signal.role.as_str(),
            "input" | "internal" | "output" | "state"
        )
    {
        return None;
    }
    Some(TypedExpression {
        kind: "signal".to_owned(),
        value: name.to_owned(),
        width: target_width,
        is_signed: signal.is_signed,
        location: token.location.clone(),
        operands: Vec::new(),
        enum_type: None,
        module_capture: false,
    })
}

fn lower_one_bit_casez_match(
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
    let pattern = token.text.to_ascii_lowercase();
    let (pattern_value, mask_value) = match pattern.as_slice() {
        b"1'b0" => ("0", "1"),
        b"1'b1" => ("1", "1"),
        b"1'b?" | b"1'bz" => ("0", "0"),
        _ => return None,
    };
    let literal = |value: &str| TypedExpression {
        kind: "literal".to_owned(),
        value: value.to_owned(),
        width: 1,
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
    let mut parser = ScalarExpressionParser {
        tokens,
        signals,
        index: span.first_token,
        end: span.after_last_token,
    };
    let expression = parser.parse_binary(0)?;
    (parser.index == parser.end).then_some(expression)
}

struct ScalarExpressionParser<'a> {
    tokens: &'a [Token],
    signals: &'a [TIRSignal],
    index: usize,
    end: usize,
}

impl ScalarExpressionParser<'_> {
    fn parse_binary(&mut self, minimum_precedence: u8) -> Option<TypedExpression> {
        let mut left = self.parse_primary()?;
        loop {
            let operator = self.tokens.get(self.index)?;
            let precedence = match operator.text.as_slice() {
                b"||" => 1,
                b"&&" => 2,
                b"|" => 3,
                b"^" => 4,
                b"&" => 5,
                b"==" | b"!=" => 6,
                b"<" | b"<=" | b">" | b">=" => 7,
                _ => break,
            };
            if precedence < minimum_precedence {
                break;
            }
            let operator = operator.clone();
            self.index += 1;
            let right = self.parse_binary(precedence + 1)?;
            left = TypedExpression {
                kind: "binary".to_owned(),
                value: std::str::from_utf8(&operator.text).ok()?.to_owned(),
                width: 1,
                is_signed: false,
                location: operator.location,
                operands: vec![left, right],
                enum_type: None,
                module_capture: false,
            };
        }
        if minimum_precedence == 0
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
            let location = left.location.clone();
            left = TypedExpression {
                kind: "conditional".to_owned(),
                value: "?:".to_owned(),
                width: 1,
                is_signed: false,
                location,
                operands: vec![left, when_true, when_false],
                enum_type: None,
                module_capture: false,
            };
        }
        Some(left)
    }

    fn parse_primary(&mut self) -> Option<TypedExpression> {
        let token = self.tokens.get(self.index)?;
        if matches!(token.text.as_slice(), b"!" | b"~") {
            let operator = token.clone();
            self.index += 1;
            let operand = self.parse_primary()?;
            return Some(TypedExpression {
                kind: "unary".to_owned(),
                value: std::str::from_utf8(&operator.text).ok()?.to_owned(),
                width: 1,
                is_signed: false,
                location: operator.location,
                operands: vec![operand],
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
            if !matches!(token.text.as_slice(), b"1'b0" | b"1'b1") {
                return None;
            }
            let literal = std::str::from_utf8(&token.text).ok()?.to_owned();
            let location = token.location.clone();
            self.index += 1;
            return Some(TypedExpression {
                kind: "literal".to_owned(),
                value: literal,
                width: 1,
                is_signed: false,
                location,
                operands: Vec::new(),
                enum_type: None,
                module_capture: false,
            });
        }
        let expression = scalar_signal_expression(self.index, self.tokens, self.signals)?;
        self.index += 1;
        Some(expression)
    }
}

fn scalar_signal_expression(
    token_index: usize,
    tokens: &[Token],
    signals: &[TIRSignal],
) -> Option<TypedExpression> {
    let token = tokens.get(token_index)?;
    if token.kind != TokenKind::Identifier {
        return None;
    }
    let name = std::str::from_utf8(&token.text).ok()?;
    if !matches!(
        signals
            .iter()
            .find(|signal| signal.name == name)?
            .role
            .as_str(),
        "input" | "internal" | "output" | "state"
    ) || signals.iter().find(|signal| signal.name == name)?.width != 1
    {
        return None;
    }
    Some(TypedExpression {
        kind: "signal".to_owned(),
        value: name.to_owned(),
        width: 1,
        is_signed: false,
        location: token.location.clone(),
        operands: Vec::new(),
        enum_type: None,
        module_capture: false,
    })
}

/// Load the currently supported project subset and retain exact source bytes
/// for a future result-bundle writer. Unsupported syntax returns `None` so the
/// product front door can keep using the reference implementation.
pub fn capture_project_source_snapshot(manifest_path: &Path) -> Option<ProjectSourceSnapshot> {
    let mut project = load_simple_project(manifest_path)?;
    parse_sources(&mut project)?;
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

/// Returns the exact product JSON for a single-module, one-bit property subset.
/// Unsupported sequence constructs or types fall back to the reference.
pub fn inspect_properties_json(manifest_path: &Path) -> Option<String> {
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
            // Unported manifest directives and development-profile options stay
            // on the reference path; filelist source roots and library options
            // are handled by the bounded loader above.
            _ => return None,
        }
    }

    if !header_seen || !top_seen || project.sources.is_empty() {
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
    if project.profile != DEFAULT_PROFILE || !project.input_domains.is_empty() {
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
            parsed_sources.push(ParsedSource { tokens, modules });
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

#[cfg(test)]
mod tests {
    use super::{
        DEFAULT_PROFILE, capture_project_source_snapshot, inspect_elaborated_project_json,
        inspect_project_json, inspect_properties_json, load_simple_project,
        lower_scalar_assignments_json, sha256_hex, split_manifest_line,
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
    fn elaboration_declines_projects_outside_the_native_lowering_subset() {
        let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("../../q3aformal/prototype/pdr-pipeline.q3a");
        assert!(inspect_elaborated_project_json(&manifest).is_none());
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
    fn recursive_hierarchy_and_wide_hierarchy_stay_on_reference_path() {
        let root = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
        let recursive = root.join("../../q3aformal/prototype/recursive-instance.q3a");
        let wide = root.join("../../q3aformal/prototype/hierarchy-named.q3a");
        assert!(lower_scalar_assignments_json(&recursive).is_none());
        assert!(inspect_elaborated_project_json(&recursive).is_none());
        assert!(lower_scalar_assignments_json(&wide).is_none());
        assert!(inspect_elaborated_project_json(&wide).is_none());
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
}
