//! Structural SystemVerilog module-body parser for the Rust frontend.
//!
//! This stage handles parameters, scalar declarations, continuous assignments,
//! instances, and selected procedural processes. Generate constructs, aggregate
//! declarations, and properties remain explicit profile gaps rather than being
//! skipped.

use crate::module_header::{
    ModuleHeaderSyntax, PackedRangeSyntax, ParameterHeaderSyntax, PortDirection, PortStorageSyntax,
    ScalarType, parse_module_headers,
};
use crate::procedural::{ProcessKindSyntax, ProcessSyntax, StatementSyntax, parse_process};
use crate::{
    ExpressionContext, ExpressionSpan, ParseDiagnosticKind, SyntaxParseError, SyntaxProfile, Token,
    TokenKind, parse_expression,
};
use q3aformal_model::SourceLocation;
use std::collections::{HashMap, HashSet};

const MAX_BODY_ITEMS: usize = 1_000_000;
const MAX_DECLARATORS: usize = 65_536;
const MAX_DIMENSIONS: usize = 32;

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum SignalStorageSyntax {
    Implicit,
    Wire,
    Reg,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct SignalSyntax {
    pub name: String,
    pub location: SourceLocation,
    pub scalar_type: Option<ScalarType>,
    pub type_name: Option<String>,
    pub is_signed: bool,
    pub packed_ranges: Vec<PackedRangeSyntax>,
    pub unpacked_ranges: Vec<PackedRangeSyntax>,
    pub storage: SignalStorageSyntax,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct ContinuousAssignmentSyntax {
    pub lvalue: ExpressionSpan,
    pub expression: ExpressionSpan,
    pub location: SourceLocation,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct ParameterOverrideSyntax {
    pub name: Option<String>,
    pub value: ExpressionSpan,
    pub location: SourceLocation,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct PortConnectionSyntax {
    pub formal_name: Option<String>,
    pub actual: ExpressionSpan,
    pub location: SourceLocation,
    pub implicit_named: bool,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct InstanceSyntax {
    pub module_type: String,
    pub instance_name: String,
    pub location: SourceLocation,
    pub parameter_overrides: Vec<ParameterOverrideSyntax>,
    pub port_connections: Vec<PortConnectionSyntax>,
    pub wildcard_port_connection: bool,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct TypeAliasSyntax {
    pub name: String,
    pub location: SourceLocation,
    pub packed_type: PackedTypeSyntax,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct PackedTypeSyntax {
    pub scalar_type: Option<ScalarType>,
    pub type_name: Option<String>,
    pub is_signed: bool,
    pub packed_ranges: Vec<PackedRangeSyntax>,
    pub is_enum: bool,
    pub enum_members: Vec<EnumMemberSyntax>,
    pub is_struct: bool,
    pub is_union: bool,
    pub fields: Vec<PackedFieldSyntax>,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct EnumMemberSyntax {
    pub name: String,
    pub location: SourceLocation,
    pub explicit_value: Option<ExpressionSpan>,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum PropertyKindSyntax {
    Assert,
    Assume,
    Cover,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct PropertySyntax {
    pub name: Option<String>,
    pub location: SourceLocation,
    pub kind: PropertyKindSyntax,
    pub clock_edge: String,
    pub clock: String,
    pub disable_iff: Option<ExpressionSpan>,
    pub expression: ExpressionSpan,
}

pub struct BoundedSequenceTermSyntax {
    pub delay: u64,
    pub repeat_min: u64,
    pub repeat_max: u64,
    pub expression: Option<ExpressionSpan>,
    pub location: SourceLocation,
}

/// Split a linear property sequence with bounded delays and repetitions.
/// A delay range becomes an implicit true term with multiple legal endpoints.
pub fn bounded_sequence_terms(
    tokens: &[Token],
    span: ExpressionSpan,
) -> Option<Vec<BoundedSequenceTermSyntax>> {
    let end = span.after_last_token;
    let mut first = span.first_token;
    let mut terms = Vec::new();
    let mut delay = 0;
    let mut horizon = 0_u64;
    let read_decimal = |index| {
        let token: &Token = tokens.get(index)?;
        if index >= end || token.kind != TokenKind::Number {
            return None;
        }
        let spelling = std::str::from_utf8(&token.text).ok()?;
        if spelling.bytes().all(|byte| byte.is_ascii_digit()) {
            spelling.parse::<u64>().ok()
        } else {
            None
        }
    };
    let read_delay =
        |operator: usize, terms: &mut Vec<BoundedSequenceTermSyntax>, horizon: &mut u64| {
            if tokens.get(operator + 1)?.text != b"[" {
                return Some((read_decimal(operator + 1)?, operator + 2));
            }
            if operator + 5 >= end
                || tokens[operator + 3].text != b":"
                || tokens[operator + 5].text != b"]"
            {
                return None;
            }
            let minimum = read_decimal(operator + 2)?;
            let maximum = read_decimal(operator + 4)?;
            let span = maximum.checked_sub(minimum)?;
            if span == 0 {
                return Some((minimum, operator + 6));
            }
            *horizon = horizon
                .checked_add(maximum)
                .filter(|total| *total <= 10_000)?;
            terms.push(BoundedSequenceTermSyntax {
                delay: minimum,
                repeat_min: 1,
                repeat_max: span + 1,
                expression: None,
                location: tokens[operator].location.clone(),
            });
            Some((0, operator + 6))
        };
    if tokens.get(first)?.text == b"##" {
        terms.push(BoundedSequenceTermSyntax {
            delay: 0,
            repeat_min: 1,
            repeat_max: 1,
            expression: None,
            location: tokens[first].location.clone(),
        });
        (delay, first) = read_delay(first, &mut terms, &mut horizon)?;
    }
    loop {
        if first >= end || terms.len() >= 256 {
            return None;
        }
        let next = tokens
            .get(first..end)?
            .iter()
            .position(|token| token.text == b"##")
            .map_or(end, |index| first + index);
        if first == next {
            return None;
        }
        let (predicate_end, repeat_min, repeat_max) = if next - first >= 6
            && tokens[next - 5].text == b"[*"
            && tokens[next - 3].text == b":"
            && tokens[next - 1].text == b"]"
        {
            let min = read_decimal(next - 4).filter(|count| *count > 0)?;
            let max = read_decimal(next - 2).filter(|count| *count >= min)?;
            (next - 5, min, max)
        } else if next - first >= 4
            && tokens[next - 3].text == b"[*"
            && tokens[next - 1].text == b"]"
        {
            let repeat = read_decimal(next - 2).filter(|count| *count > 0)?;
            (next - 3, repeat, repeat)
        } else {
            (next, 1, 1)
        };
        horizon = horizon
            .checked_add(delay)
            .and_then(|end| end.checked_add(repeat_max - 1))
            .filter(|total| *total <= 10_000)?;
        terms.push(BoundedSequenceTermSyntax {
            delay,
            repeat_min,
            repeat_max,
            expression: Some(ExpressionSpan {
                first_token: first,
                after_last_token: predicate_end,
            }),
            location: tokens[first].location.clone(),
        });
        if next == end {
            return Some(terms);
        }
        (delay, first) = read_delay(next, &mut terms, &mut horizon)?;
    }
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct PackedFieldSyntax {
    pub name: String,
    pub location: SourceLocation,
    pub packed_type: PackedTypeSyntax,
}

#[derive(Clone, Debug, Default, Eq, PartialEq)]
pub struct ModuleBodySyntax {
    pub localparams: Vec<ParameterHeaderSyntax>,
    pub signals: Vec<SignalSyntax>,
    pub continuous_assignments: Vec<ContinuousAssignmentSyntax>,
    pub instances: Vec<InstanceSyntax>,
    pub processes: Vec<ProcessSyntax>,
    pub typedefs: Vec<TypeAliasSyntax>,
    pub properties: Vec<PropertySyntax>,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct ParsedModuleSyntax {
    pub header: ModuleHeaderSyntax,
    pub body: ModuleBodySyntax,
}

#[derive(Clone, Debug, Eq, PartialEq)]
struct BodyTypeSyntax {
    scalar_type: Option<ScalarType>,
    type_name: Option<String>,
    is_signed: bool,
    packed_ranges: Vec<PackedRangeSyntax>,
}

/// Parse module headers and the currently ported structural body items.
pub fn parse_module_bodies(
    tokens: &[Token],
    profile: SyntaxProfile,
) -> Result<Vec<ParsedModuleSyntax>, SyntaxParseError> {
    let headers = parse_module_headers(tokens, profile)?;
    let mut modules = Vec::with_capacity(headers.len());
    for mut header in headers {
        let body_end = header.body_end.unwrap_or(header.body_start);
        let mut parser = ModuleBodyParser {
            tokens,
            index: header.body_start,
            end: body_end,
            profile,
            item_count: 0,
        };
        let legacy = header.ports.iter().any(|port| port.direction.is_none());
        if legacy {
            parser.resolve_legacy_ports(&mut header)?;
        }
        let mut body = parser.parse()?;
        if legacy {
            reconcile_legacy_register_ports(&mut header, &mut body.signals, tokens).ok_or_else(
                || SyntaxParseError {
                    location: header.location.clone(),
                    message: "unqualified legacy port redeclaration requires the reference parser"
                        .into(),
                    kind: ParseDiagnosticKind::Unsupported,
                },
            )?;
            let mut unwritten_register_ports: HashSet<_> = header
                .ports
                .iter()
                .filter(|port| port.storage == Some(PortStorageSyntax::Reg))
                .map(|port| port.name.as_bytes())
                .collect();
            let qualified_processes = body.processes.iter().all(|process| {
                let Some(target) = legacy_clocked_assignment_target(process, tokens) else {
                    return false;
                };
                unwritten_register_ports.remove(target)
                    || legacy_local_register(target, &body.signals)
            });
            if !qualified_processes || !unwritten_register_ports.is_empty() {
                return Err(SyntaxParseError {
                    location: header.location.clone(),
                    message: "unqualified legacy process requires the reference parser".into(),
                    kind: ParseDiagnosticKind::Unsupported,
                });
            }
        }
        modules.push(ParsedModuleSyntax { header, body });
    }
    Ok(modules)
}

fn reconcile_legacy_register_ports(
    header: &mut ModuleHeaderSyntax,
    signals: &mut Vec<SignalSyntax>,
    tokens: &[Token],
) -> Option<()> {
    let ports: HashMap<_, _> = header
        .ports
        .iter()
        .enumerate()
        .map(|(index, port)| (port.name.clone(), index))
        .collect();
    let same_span = |left: ExpressionSpan, right: ExpressionSpan| {
        let left = &tokens[left.first_token..left.after_last_token];
        let right = &tokens[right.first_token..right.after_last_token];
        left.len() == right.len()
            && left
                .iter()
                .zip(right)
                .all(|(l, r)| l.kind == r.kind && l.text == r.text)
    };
    let mut qualified = true;
    signals.retain_mut(|signal| {
        let Some(&index) = ports.get(&signal.name) else {
            return true;
        };
        let port = &mut header.ports[index];
        let matching_bounds = match (&port.packed_ranges[..], &signal.packed_ranges[..]) {
            ([], _) | (_, []) => true,
            ([left], [right]) => {
                same_span(left.left, right.left) && same_span(left.right, right.right)
            }
            _ => false,
        };
        if port.direction != Some(PortDirection::Output)
            || port.storage != Some(PortStorageSyntax::Implicit)
            || signal.storage != SignalStorageSyntax::Reg
            || signal.scalar_type != Some(ScalarType::Logic)
            || !legacy_register_shape(signal)
            || !matching_bounds
        {
            qualified = false;
            return true;
        }
        if port.packed_ranges.is_empty() {
            port.packed_ranges = std::mem::take(&mut signal.packed_ranges);
        }
        port.storage = Some(PortStorageSyntax::Reg);
        port.is_net = Some(false);
        false
    });
    qualified.then_some(())
}

fn legacy_clocked_assignment_target<'a>(
    process: &ProcessSyntax,
    tokens: &'a [Token],
) -> Option<&'a [u8]> {
    if process.kind != ProcessKindSyntax::AlwaysFf
        || process.clock.is_none()
        || process.async_reset.is_some()
        || process.falling_edge
    {
        return None;
    }
    let statement = match &process.body {
        StatementSyntax::Block {
            label: None,
            local_declarations,
            statements,
            ..
        } if local_declarations.is_empty() && statements.len() == 1 => &statements[0],
        statement => statement,
    };
    legacy_statement_target(statement, tokens)
}

fn legacy_statement_target<'a>(
    statement: &StatementSyntax,
    tokens: &'a [Token],
) -> Option<&'a [u8]> {
    match statement {
        StatementSyntax::Assignment {
            lvalue, operator, ..
        } if operator == "<=" => {
            let [target] = tokens.get(lvalue.first_token..lvalue.after_last_token)? else {
                return None;
            };
            (target.kind == TokenKind::Identifier).then_some(target.text.as_slice())
        }
        StatementSyntax::If {
            qualifier: None,
            then_statement,
            else_statement,
            ..
        } => {
            let target = legacy_statement_target(then_statement, tokens)?;
            if let Some(else_statement) = else_statement {
                (legacy_statement_target(else_statement, tokens)? == target).then_some(target)
            } else {
                Some(target)
            }
        }
        _ => None,
    }
}

fn legacy_local_register(target: &[u8], signals: &[SignalSyntax]) -> bool {
    let mut declarations = signals
        .iter()
        .filter(|signal| signal.name.as_bytes() == target);
    declarations.next().is_some_and(|signal| {
        signal.storage != SignalStorageSyntax::Wire && legacy_register_shape(signal)
    }) && declarations.next().is_none()
}

fn legacy_register_shape(signal: &SignalSyntax) -> bool {
    matches!(
        signal.scalar_type,
        Some(ScalarType::Logic | ScalarType::Bit)
    ) && signal.type_name.is_none()
        && !signal.is_signed
        && signal.unpacked_ranges.is_empty()
        && signal.packed_ranges.len() <= 1
}

struct ModuleBodyParser<'a> {
    tokens: &'a [Token],
    index: usize,
    end: usize,
    profile: SyntaxProfile,
    item_count: usize,
}

impl ModuleBodyParser<'_> {
    fn resolve_legacy_ports(
        &mut self,
        header: &mut ModuleHeaderSyntax,
    ) -> Result<(), SyntaxParseError> {
        let slots: HashMap<_, _> = header
            .ports
            .iter()
            .enumerate()
            .map(|(index, port)| (port.name.clone(), index))
            .collect();
        if slots.len() != header.ports.len() {
            return self.fail(ParseDiagnosticKind::InvalidInput, "duplicate non-ANSI port");
        }
        while self.at(b"input") || self.at(b"output") {
            let direction = if self.advance().text == b"input" {
                PortDirection::Input
            } else {
                PortDirection::Output
            };
            let storage = if self.accept(b"wire") {
                PortStorageSyntax::Wire
            } else if direction == PortDirection::Output && self.accept(b"reg") {
                PortStorageSyntax::Reg
            } else {
                PortStorageSyntax::Implicit
            };
            if self.at(b"reg") || self.at(b"signed") || self.at(b"unsigned") {
                return self.fail(
                    ParseDiagnosticKind::Unsupported,
                    "legacy port storage or signing requires the reference parser",
                );
            }
            let ranges = self.parse_ranges()?;
            if ranges.len() > 1 {
                return self.fail(
                    ParseDiagnosticKind::Unsupported,
                    "multidimensional legacy ports require the reference parser",
                );
            }
            loop {
                let token = self.expect_identifier("non-ANSI port declaration name")?;
                let name = display(&token.text);
                let Some(&index) = slots.get(&name) else {
                    return self.fail(
                        ParseDiagnosticKind::InvalidInput,
                        "non-ANSI port declaration is absent from the header",
                    );
                };
                let port = &mut header.ports[index];
                if port.direction.is_some() {
                    return self.fail(
                        ParseDiagnosticKind::InvalidInput,
                        "duplicate non-ANSI port direction declaration",
                    );
                }
                port.location = token.location;
                port.direction = Some(direction);
                port.storage = Some(storage);
                port.is_net = Some(storage != PortStorageSyntax::Reg);
                port.scalar_type = Some(ScalarType::Logic);
                port.packed_ranges.clone_from(&ranges);
                if !self.accept(b",") {
                    break;
                }
            }
            self.expect(b";")?;
        }
        if header.ports.iter().any(|port| port.direction.is_none()) {
            return self.fail(
                ParseDiagnosticKind::Unsupported,
                "non-ANSI ports require leading direction declarations",
            );
        }
        Ok(())
    }

    fn current(&self) -> &Token {
        self.tokens
            .get(self.index)
            .or_else(|| self.tokens.get(self.end))
            .or_else(|| self.tokens.last())
            .expect("non-empty token buffer")
    }

    fn at(&self, expected: &[u8]) -> bool {
        self.index < self.end && self.current().text == expected
    }

    fn advance(&mut self) -> Token {
        let token = self.current().clone();
        if self.index < self.end {
            self.index += 1;
        }
        token
    }

    fn accept(&mut self, expected: &[u8]) -> bool {
        if self.at(expected) {
            self.index += 1;
            true
        } else {
            false
        }
    }

    fn expect(&mut self, expected: &[u8]) -> Result<(), SyntaxParseError> {
        if self.accept(expected) {
            Ok(())
        } else {
            self.fail(
                ParseDiagnosticKind::InvalidInput,
                format!(
                    "expected '{}', found {}",
                    display(expected),
                    self.describe()
                ),
            )
        }
    }

    fn expect_identifier(&mut self, label: &str) -> Result<Token, SyntaxParseError> {
        if self.index < self.end && self.current().kind == TokenKind::Identifier {
            Ok(self.advance())
        } else {
            self.fail(
                ParseDiagnosticKind::InvalidInput,
                format!("expected {label}, found {}", self.describe()),
            )
        }
    }

    fn fail<T>(
        &self,
        kind: ParseDiagnosticKind,
        message: impl Into<String>,
    ) -> Result<T, SyntaxParseError> {
        Err(SyntaxParseError {
            location: self.current().location.clone(),
            message: message.into(),
            kind,
        })
    }

    fn describe(&self) -> String {
        if self.index >= self.end || self.current().kind == TokenKind::End {
            "end of module body".to_owned()
        } else {
            format!("'{}'", display(&self.current().text))
        }
    }

    fn parse(mut self) -> Result<ModuleBodySyntax, SyntaxParseError> {
        let mut body = ModuleBodySyntax::default();
        while self.index < self.end {
            self.item_count += 1;
            if self.item_count > MAX_BODY_ITEMS {
                return self.fail(
                    ParseDiagnosticKind::Unsupported,
                    "module body exceeds the structural parser item limit",
                );
            }
            if self.at(b"input") || self.at(b"output") || self.at(b"inout") {
                return self.fail(
                    ParseDiagnosticKind::Unsupported,
                    "body port directions outside the leading non-ANSI declarations require the reference parser",
                );
            } else if self.at(b"assign") {
                body.continuous_assignments
                    .push(self.parse_continuous_assignment()?);
            } else if self.at(b"initial") {
                return self.fail(
                    ParseDiagnosticKind::Unsupported,
                    "initial procedural blocks are outside the current RTL parser stage",
                );
            } else if self.at(b"always_ff")
                || self.at(b"always_comb")
                || self.at(b"always_latch")
                || self.at(b"always")
            {
                let (process, after_process) =
                    parse_process(self.tokens, self.index, self.end, self.profile)?;
                body.processes.push(process);
                self.index = after_process;
            } else if self.at(b"parameter") || self.at(b"localparam") {
                self.parse_parameter_declaration(&mut body.localparams)?;
            } else if self.at(b"typedef") {
                self.parse_type_alias(&mut body.typedefs)?;
            } else if self.looks_like_property() {
                body.properties.push(self.parse_property()?);
            } else if self.at(b"wire") || self.at(b"reg") || self.starts_builtin_scalar_signal() {
                self.parse_signal_declaration(&mut body)?;
            } else if self.current().kind == TokenKind::Identifier && self.looks_like_instance() {
                body.instances.push(self.parse_instance()?);
            } else if self.current().kind == TokenKind::Identifier && self.looks_like_user_type() {
                self.parse_signal_declaration(&mut body)?;
            } else if self.at(b"import") {
                self.skip_import_declaration()?;
            } else {
                return self.fail(
                    ParseDiagnosticKind::Unsupported,
                    format!(
                        "module item {} is not yet parsed by the Rust frontend",
                        self.describe()
                    ),
                );
            }
        }
        Ok(body)
    }

    fn parse_type_alias(
        &mut self,
        output: &mut Vec<TypeAliasSyntax>,
    ) -> Result<(), SyntaxParseError> {
        let location = self.current().location.clone();
        self.expect(b"typedef")?;
        let packed_type = self.parse_packed_type(0)?;
        let name = self.expect_identifier("typedef name")?;
        if output.iter().any(|alias| alias.name == display(&name.text)) {
            return self.fail(
                ParseDiagnosticKind::InvalidInput,
                format!("duplicate typedef name '{}'", display(&name.text)),
            );
        }
        self.expect(b";")?;
        output.push(TypeAliasSyntax {
            name: display(&name.text),
            location,
            packed_type,
        });
        if output.len() > MAX_DECLARATORS {
            return self.fail(
                ParseDiagnosticKind::Unsupported,
                "module typedef declarations exceed the parser item limit",
            );
        }
        Ok(())
    }

    fn parse_packed_type(&mut self, depth: usize) -> Result<PackedTypeSyntax, SyntaxParseError> {
        if depth > 32 {
            return self.fail(
                ParseDiagnosticKind::Unsupported,
                "packed type nesting exceeds the parser limit of 32",
            );
        }
        if self.at(b"enum") {
            return self.parse_enum_type(depth);
        }
        if self.at(b"struct") || self.at(b"union") {
            return self.parse_packed_aggregate_type(depth);
        }

        let mut scalar_type = None;
        let mut type_name = None;
        let mut is_signed = false;
        if self.accept(b"logic") {
            scalar_type = Some(ScalarType::Logic);
        } else if self.accept(b"bit") {
            scalar_type = Some(ScalarType::Bit);
        } else if self.accept(b"int") || self.accept(b"integer") {
            if !matches!(
                self.profile,
                SyntaxProfile::FourStateDevelopment
                    | SyntaxProfile::EventMaskDevelopment
                    | SyntaxProfile::EventMaskSynthesisDevelopment
            ) {
                return self.fail(
                    ParseDiagnosticKind::Unsupported,
                    "integer typedefs require a development syntax profile",
                );
            }
            scalar_type = Some(ScalarType::Integer);
            is_signed = !self.accept(b"unsigned");
            if is_signed {
                self.accept(b"signed");
            }
        } else if self.current().kind == TokenKind::Identifier && self.looks_like_user_type() {
            type_name = Some(self.parse_scoped_name()?);
        } else {
            return self.fail(
                ParseDiagnosticKind::Unsupported,
                format!("expected a packed typedef type, found {}", self.describe()),
            );
        }
        if self.accept(b"signed") {
            is_signed = true;
        } else if self.accept(b"unsigned") {
            is_signed = false;
        }
        let packed_ranges = self.parse_ranges()?;
        Ok(PackedTypeSyntax {
            scalar_type,
            type_name,
            is_signed,
            packed_ranges,
            is_enum: false,
            enum_members: Vec::new(),
            is_struct: false,
            is_union: false,
            fields: Vec::new(),
        })
    }

    fn parse_enum_type(&mut self, depth: usize) -> Result<PackedTypeSyntax, SyntaxParseError> {
        self.expect(b"enum")?;
        let mut base = if self.accept(b"int") || self.accept(b"integer") {
            let is_signed = if self.accept(b"unsigned") {
                false
            } else {
                self.accept(b"signed");
                true
            };
            PackedTypeSyntax {
                scalar_type: Some(ScalarType::Integer),
                type_name: None,
                is_signed,
                packed_ranges: Vec::new(),
                is_enum: false,
                enum_members: Vec::new(),
                is_struct: false,
                is_union: false,
                fields: Vec::new(),
            }
        } else if self.at(b"logic") || self.at(b"bit") {
            self.parse_packed_type(depth + 1)?
        } else {
            PackedTypeSyntax {
                scalar_type: Some(ScalarType::Integer),
                type_name: None,
                is_signed: true,
                packed_ranges: Vec::new(),
                is_enum: false,
                enum_members: Vec::new(),
                is_struct: false,
                is_union: false,
                fields: Vec::new(),
            }
        };
        if base.is_enum || base.is_struct || base.is_union || base.packed_ranges.len() > 1 {
            return self.fail(
                ParseDiagnosticKind::Unsupported,
                "enum base must be an integral type with at most one packed dimension",
            );
        }
        self.expect(b"{")?;
        let mut enum_members = Vec::new();
        loop {
            let member = self.expect_identifier("enum member")?;
            if enum_members
                .iter()
                .any(|existing: &EnumMemberSyntax| existing.name == display(&member.text))
            {
                return self.fail(
                    ParseDiagnosticKind::InvalidInput,
                    format!("duplicate enum member '{}'", display(&member.text)),
                );
            }
            let explicit_value = if self.accept(b"=") {
                Some(self.parse_expression(true)?)
            } else {
                None
            };
            enum_members.push(EnumMemberSyntax {
                name: display(&member.text),
                location: member.location,
                explicit_value,
            });
            if enum_members.len() > MAX_DECLARATORS {
                return self.fail(
                    ParseDiagnosticKind::Unsupported,
                    "enum exceeds the parser member limit",
                );
            }
            if !self.accept(b",") {
                break;
            }
        }
        self.expect(b"}")?;
        if enum_members.is_empty() {
            return self.fail(
                ParseDiagnosticKind::InvalidInput,
                "enum must contain at least one member",
            );
        }
        base.is_enum = true;
        base.enum_members = enum_members;
        Ok(base)
    }

    fn parse_packed_aggregate_type(
        &mut self,
        depth: usize,
    ) -> Result<PackedTypeSyntax, SyntaxParseError> {
        let keyword = self.advance();
        let is_union = keyword.text == b"union";
        if is_union
            && !matches!(
                self.profile,
                SyntaxProfile::ExpandedReleased
                    | SyntaxProfile::EventMaskSynthesisDevelopment
                    | SyntaxProfile::FourStateDevelopment
            )
        {
            return self.fail(
                ParseDiagnosticKind::Unsupported,
                "packed union requires an expanded or development syntax profile",
            );
        }
        if !self.accept(b"packed") {
            return self.fail(
                ParseDiagnosticKind::Unsupported,
                "aggregate typedefs must use packed struct or a profile-supported packed union",
            );
        }
        if is_union && self.at(b"tagged") {
            return self.fail(
                ParseDiagnosticKind::Unsupported,
                "tagged packed unions are outside the supported RTL profile",
            );
        }
        let is_signed = if self.accept(b"signed") {
            true
        } else {
            self.accept(b"unsigned");
            false
        };
        self.expect(b"{")?;
        let mut fields = Vec::new();
        while !self.at(b"}") && self.index < self.end {
            let field_type = self.parse_packed_type(depth + 1)?;
            loop {
                let name = self.expect_identifier("packed aggregate field")?;
                if fields
                    .iter()
                    .any(|field: &PackedFieldSyntax| field.name == display(&name.text))
                {
                    return self.fail(
                        ParseDiagnosticKind::InvalidInput,
                        format!("duplicate packed aggregate field '{}'", display(&name.text)),
                    );
                }
                if self.at(b"[") {
                    return self.fail(
                        ParseDiagnosticKind::Unsupported,
                        "unpacked dimensions are not allowed on packed aggregate fields",
                    );
                }
                fields.push(PackedFieldSyntax {
                    name: display(&name.text),
                    location: name.location,
                    packed_type: field_type.clone(),
                });
                if fields.len() > 1024 {
                    return self.fail(
                        ParseDiagnosticKind::Unsupported,
                        "packed aggregate exceeds the 1024-field parser limit",
                    );
                }
                if !self.accept(b",") {
                    break;
                }
            }
            self.expect(b";")?;
        }
        if fields.is_empty() {
            return self.fail(
                ParseDiagnosticKind::InvalidInput,
                "packed aggregate must contain at least one field",
            );
        }
        self.expect(b"}")?;
        Ok(PackedTypeSyntax {
            scalar_type: Some(ScalarType::Logic),
            type_name: None,
            is_signed,
            packed_ranges: Vec::new(),
            is_enum: false,
            enum_members: Vec::new(),
            is_struct: !is_union,
            is_union,
            fields,
        })
    }

    fn starts_builtin_scalar_signal(&self) -> bool {
        matches!(
            self.current().text.as_slice(),
            b"logic" | b"bit" | b"enum" | b"struct" | b"union" | b"int" | b"integer"
        )
    }

    fn parse_parameter_declaration(
        &mut self,
        output: &mut Vec<ParameterHeaderSyntax>,
    ) -> Result<(), SyntaxParseError> {
        self.index += 1; // parameter or localparam
        let ty = self.parse_type(false, false)?;
        loop {
            let name = self.expect_identifier("parameter name")?;
            let unpacked_ranges = self.parse_ranges()?;
            self.expect(b"=")?;
            let initializer = self.parse_expression(true)?;
            output.push(ParameterHeaderSyntax {
                name: display(&name.text),
                location: name.location,
                scalar_type: ty.scalar_type,
                type_name: ty.type_name.clone(),
                is_signed: ty.is_signed,
                packed_ranges: ty.packed_ranges.clone(),
                unpacked_ranges,
                initializer: Some(initializer),
                is_localparam: true,
            });
            if output.len() > MAX_DECLARATORS {
                return self.fail(
                    ParseDiagnosticKind::Unsupported,
                    "module parameter declaration exceeds the parser item limit",
                );
            }
            if !self.accept(b",") {
                break;
            }
        }
        self.expect(b";")
    }

    fn parse_signal_declaration(
        &mut self,
        body: &mut ModuleBodySyntax,
    ) -> Result<(), SyntaxParseError> {
        let storage = if self.accept(b"wire") {
            SignalStorageSyntax::Wire
        } else if self.accept(b"reg") {
            SignalStorageSyntax::Reg
        } else {
            SignalStorageSyntax::Implicit
        };
        let default_logic = storage != SignalStorageSyntax::Implicit;
        let ty = self.parse_type(default_logic, true)?;
        loop {
            let lvalue_first = self.index;
            let name = self.expect_identifier("signal name")?;
            let unpacked_ranges = self.parse_ranges()?;
            let signal = SignalSyntax {
                name: display(&name.text),
                location: name.location.clone(),
                scalar_type: ty.scalar_type,
                type_name: ty.type_name.clone(),
                is_signed: ty.is_signed,
                packed_ranges: ty.packed_ranges.clone(),
                unpacked_ranges,
                storage,
            };
            body.signals.push(signal);
            if body.signals.len() > MAX_DECLARATORS {
                return self.fail(
                    ParseDiagnosticKind::Unsupported,
                    "module signal declarations exceed the parser item limit",
                );
            }
            if self.accept(b"=") {
                if storage != SignalStorageSyntax::Wire {
                    return self.fail(
                        ParseDiagnosticKind::Unsupported,
                        "module-scope initializers are currently supported only for wire declarations",
                    );
                }
                let expression = self.parse_expression(false)?;
                body.continuous_assignments
                    .push(ContinuousAssignmentSyntax {
                        lvalue: ExpressionSpan {
                            first_token: lvalue_first,
                            after_last_token: lvalue_first + 1,
                        },
                        expression,
                        location: name.location.clone(),
                    });
            }
            if !self.accept(b",") {
                break;
            }
        }
        self.expect(b";")
    }

    fn parse_type(
        &mut self,
        default_logic: bool,
        signal_context: bool,
    ) -> Result<BodyTypeSyntax, SyntaxParseError> {
        let mut scalar_type = None;
        let mut type_name = None;
        let mut is_signed = false;
        if self.accept(b"logic") {
            scalar_type = Some(ScalarType::Logic);
        } else if self.accept(b"bit") {
            scalar_type = Some(ScalarType::Bit);
        } else if self.at(b"int") || self.at(b"integer") {
            if signal_context
                && !matches!(
                    self.profile,
                    SyntaxProfile::FourStateDevelopment
                        | SyntaxProfile::EventMaskDevelopment
                        | SyntaxProfile::EventMaskSynthesisDevelopment
                )
            {
                return self.fail(
                    ParseDiagnosticKind::Unsupported,
                    "integer signals require a development syntax profile",
                );
            }
            self.index += 1;
            scalar_type = Some(ScalarType::Integer);
            is_signed = !self.accept(b"unsigned");
            if is_signed {
                self.accept(b"signed");
            }
        } else if self.at(b"enum") || self.at(b"struct") || self.at(b"union") {
            return self.fail(
                ParseDiagnosticKind::Unsupported,
                format!(
                    "{} declaration is not yet parsed by the Rust frontend",
                    self.describe()
                ),
            );
        } else if self.current().kind == TokenKind::Identifier && self.looks_like_user_type() {
            type_name = Some(self.parse_scoped_name()?);
        } else if default_logic {
            scalar_type = Some(ScalarType::Logic);
        } else {
            return self.fail(
                ParseDiagnosticKind::InvalidInput,
                format!("expected a signal type, found {}", self.describe()),
            );
        }
        if self.accept(b"signed") {
            is_signed = true;
        } else if self.accept(b"unsigned") {
            is_signed = false;
        }
        let packed_ranges = self.parse_ranges()?;
        Ok(BodyTypeSyntax {
            scalar_type,
            type_name,
            is_signed,
            packed_ranges,
        })
    }

    fn looks_like_user_type(&self) -> bool {
        let mut next = self.index + 1;
        while next + 1 < self.end && self.tokens[next].text == b"::" {
            next += 2;
        }
        self.tokens.get(next).is_some_and(|token| {
            token.kind == TokenKind::Identifier
                && !matches!(token.text.as_slice(), b"signed" | b"unsigned")
        })
    }

    fn parse_scoped_name(&mut self) -> Result<String, SyntaxParseError> {
        let mut name = display(&self.expect_identifier("scoped name")?.text);
        while self.accept(b"::") {
            name.push_str("::");
            name.push_str(&display(
                &self.expect_identifier("scoped name member")?.text,
            ));
        }
        Ok(name)
    }

    fn parse_ranges(&mut self) -> Result<Vec<PackedRangeSyntax>, SyntaxParseError> {
        let mut ranges = Vec::new();
        while self.accept(b"[") {
            let left = self.parse_expression(true)?;
            self.expect(b":")?;
            let right = self.parse_expression(true)?;
            self.expect(b"]")?;
            ranges.push(PackedRangeSyntax { left, right });
            if ranges.len() > MAX_DIMENSIONS {
                return self.fail(
                    ParseDiagnosticKind::Unsupported,
                    "more than 32 packed or unpacked dimensions are outside parser limits",
                );
            }
        }
        Ok(ranges)
    }

    fn parse_expression(&mut self, constant: bool) -> Result<ExpressionSpan, SyntaxParseError> {
        let mut cursor = self.index;
        let expression = parse_expression(
            self.tokens,
            &mut cursor,
            self.end,
            self.profile,
            ExpressionContext {
                constant_expression: constant,
                ..ExpressionContext::default()
            },
        )?;
        self.index = cursor;
        Ok(expression)
    }

    fn looks_like_property(&self) -> bool {
        let start = if self.current().kind == TokenKind::Identifier
            && self
                .tokens
                .get(self.index + 1)
                .is_some_and(|token| token.text == b":")
        {
            self.index + 2
        } else {
            self.index
        };
        self.tokens
            .get(start)
            .is_some_and(|token| matches!(token.text.as_slice(), b"assert" | b"assume" | b"cover"))
    }

    fn parse_property(&mut self) -> Result<PropertySyntax, SyntaxParseError> {
        let (name, location) = if self.current().kind == TokenKind::Identifier
            && self
                .tokens
                .get(self.index + 1)
                .is_some_and(|token| token.text == b":")
        {
            let label_token = self.advance();
            let label = display(&label_token.text);
            self.expect(b":")?;
            (Some(label), label_token.location)
        } else {
            (None, self.current().location.clone())
        };
        let kind_token = self.advance();
        let kind = match kind_token.text.as_slice() {
            b"assert" => PropertyKindSyntax::Assert,
            b"assume" => PropertyKindSyntax::Assume,
            b"cover" => PropertyKindSyntax::Cover,
            _ => {
                return self.fail(
                    ParseDiagnosticKind::InvalidInput,
                    "expected assertion, assumption, or cover",
                );
            }
        };
        self.expect(b"property")?;
        self.expect(b"(")?;
        self.expect(b"@")?;
        self.expect(b"(")?;
        let edge = self.advance();
        if !matches!(edge.text.as_slice(), b"posedge" | b"negedge") {
            return self.fail(
                ParseDiagnosticKind::Unsupported,
                "property clocking must use one explicit posedge or negedge event",
            );
        }
        let clock = self.expect_identifier("property clock")?;
        self.expect(b")")?;
        let disable_iff = if self.accept(b"disable") {
            if self.profile != SyntaxProfile::FourStateDevelopment {
                return self.fail(
                    ParseDiagnosticKind::Unsupported,
                    "disable iff requires four-state lowering",
                );
            }
            self.expect(b"iff")?;
            self.expect(b"(")?;
            let guard = self.parse_expression(false)?;
            self.expect(b")")?;
            Some(guard)
        } else {
            None
        };
        let expression_start = self.index;
        let expression_end = self.find_property_expression_end()?;
        if expression_start == expression_end {
            return self.fail(
                ParseDiagnosticKind::InvalidInput,
                "property expression is empty",
            );
        }
        self.validate_property_expression(expression_start, expression_end)?;
        self.index = expression_end;
        self.expect(b")")?;
        self.expect(b";")?;
        Ok(PropertySyntax {
            name,
            location,
            kind,
            clock_edge: display(&edge.text),
            clock: display(&clock.text),
            disable_iff,
            expression: ExpressionSpan {
                first_token: expression_start,
                after_last_token: expression_end,
            },
        })
    }

    fn find_property_expression_end(&self) -> Result<usize, SyntaxParseError> {
        let mut parentheses = 0usize;
        let mut brackets = 0usize;
        let mut braces = 0usize;
        for (index, token) in self
            .tokens
            .iter()
            .enumerate()
            .take(self.end)
            .skip(self.index)
        {
            match token.text.as_slice() {
                b"(" => parentheses += 1,
                b")" if parentheses == 0 && brackets == 0 && braces == 0 => return Ok(index),
                b")" => parentheses -= 1,
                b"[" => brackets += 1,
                b"]" => brackets = brackets.saturating_sub(1),
                b"{" => braces += 1,
                b"}" => braces = braces.saturating_sub(1),
                _ => {}
            }
        }
        self.fail(
            ParseDiagnosticKind::InvalidInput,
            "unterminated property expression",
        )
    }

    fn validate_property_expression(
        &self,
        start: usize,
        end: usize,
    ) -> Result<(), SyntaxParseError> {
        let mut parentheses = 0usize;
        let mut brackets = 0usize;
        let mut braces = 0usize;
        let mut implication = None;
        for (index, token) in self.tokens.iter().enumerate().take(end).skip(start) {
            match token.text.as_slice() {
                b"(" => parentheses += 1,
                b")" => parentheses = parentheses.saturating_sub(1),
                b"[" => brackets += 1,
                b"]" => brackets = brackets.saturating_sub(1),
                b"{" => braces += 1,
                b"}" => braces = braces.saturating_sub(1),
                b"|->" | b"|=>" if parentheses == 0 && brackets == 0 && braces == 0 => {
                    if implication.replace(index).is_some() {
                        return self.fail(
                            ParseDiagnosticKind::Unsupported,
                            "multiple top-level implications in one property are outside this parser stage",
                        );
                    }
                }
                b"[->" | b"[=" if parentheses == 0 && brackets == 0 && braces == 0 => {
                    return self.fail(
                        ParseDiagnosticKind::Unsupported,
                        "nonconsecutive repetition is outside this property parser stage",
                    );
                }
                _ => {}
            }
        }
        let mut spans = Vec::with_capacity(2);
        if let Some(operator) = implication {
            if operator == start || operator + 1 == end {
                return self.fail(
                    ParseDiagnosticKind::InvalidInput,
                    "implication requires antecedent and consequent",
                );
            }
            spans.push((start, operator));
            spans.push((operator + 1, end));
        } else {
            spans.push((start, end));
        }
        for (first, last) in spans {
            let Some(terms) = bounded_sequence_terms(
                self.tokens,
                ExpressionSpan {
                    first_token: first,
                    after_last_token: last,
                },
            ) else {
                return self.fail(
                    ParseDiagnosticKind::Unsupported,
                    "property sequence requires finite decimal cycle delays and positive bounded repetition counts",
                );
            };
            for span in terms.into_iter().filter_map(|term| term.expression) {
                let mut cursor = span.first_token;
                parse_expression(
                    self.tokens,
                    &mut cursor,
                    span.after_last_token,
                    self.profile,
                    ExpressionContext {
                        in_sva: true,
                        ..ExpressionContext::default()
                    },
                )?;
                if cursor != span.after_last_token {
                    return self.fail(
                        ParseDiagnosticKind::Unsupported,
                        "property sequence syntax is outside this parser stage",
                    );
                }
            }
        }
        Ok(())
    }

    fn parse_continuous_assignment(
        &mut self,
    ) -> Result<ContinuousAssignmentSyntax, SyntaxParseError> {
        let location = self.current().location.clone();
        self.expect(b"assign")?;
        let lvalue = self.parse_expression(false)?;
        self.expect(b"=")?;
        let expression = self.parse_expression(false)?;
        self.expect(b";")?;
        Ok(ContinuousAssignmentSyntax {
            lvalue,
            expression,
            location,
        })
    }

    fn looks_like_instance(&self) -> bool {
        let mut cursor = self.index + 1;
        while cursor + 1 < self.end && self.tokens[cursor].text == b"::" {
            cursor += 2;
        }
        if self
            .tokens
            .get(cursor)
            .is_some_and(|token| token.text == b"#")
        {
            cursor += 1;
            if !self
                .tokens
                .get(cursor)
                .is_some_and(|token| token.text == b"(")
            {
                return false;
            }
            let mut depth = 0usize;
            while cursor < self.end {
                match self.tokens[cursor].text.as_slice() {
                    b"(" => depth += 1,
                    b")" => {
                        depth -= 1;
                        if depth == 0 {
                            cursor += 1;
                            break;
                        }
                    }
                    _ => {}
                }
                cursor += 1;
            }
        }
        self.tokens
            .get(cursor)
            .is_some_and(|token| token.kind == TokenKind::Identifier)
            && self
                .tokens
                .get(cursor + 1)
                .is_some_and(|token| token.text == b"(")
    }

    fn parse_instance(&mut self) -> Result<InstanceSyntax, SyntaxParseError> {
        let module_type_token = self.current().clone();
        let module_type = self.parse_scoped_name()?;
        let mut parameter_overrides = Vec::new();
        if self.accept(b"#") {
            self.expect(b"(")?;
            if !self.at(b")") {
                loop {
                    let location = self.current().location.clone();
                    let (name, value) = if self.accept(b".") {
                        let name =
                            display(&self.expect_identifier("named parameter override")?.text);
                        self.expect(b"(")?;
                        let value = self.parse_expression(false)?;
                        self.expect(b")")?;
                        (Some(name), value)
                    } else {
                        (None, self.parse_expression(false)?)
                    };
                    parameter_overrides.push(ParameterOverrideSyntax {
                        name,
                        value,
                        location,
                    });
                    if !self.accept(b",") {
                        break;
                    }
                }
            }
            self.expect(b")")?;
        }
        let instance_name = self.expect_identifier("instance name")?;
        self.expect(b"(")?;
        let mut port_connections = Vec::new();
        let mut wildcard_port_connection = false;
        if !self.at(b")") {
            loop {
                if self.accept(b".") {
                    if self.accept(b"*") {
                        if wildcard_port_connection {
                            return self.fail(
                                ParseDiagnosticKind::InvalidInput,
                                "duplicate wildcard port connection",
                            );
                        }
                        wildcard_port_connection = true;
                    } else {
                        let name_index = self.index;
                        let name = self.expect_identifier("named port connection")?;
                        let location = name.location.clone();
                        if self.at(b",") || self.at(b")") {
                            port_connections.push(PortConnectionSyntax {
                                formal_name: Some(display(&name.text)),
                                actual: ExpressionSpan {
                                    first_token: name_index,
                                    after_last_token: name_index + 1,
                                },
                                location,
                                implicit_named: true,
                            });
                        } else {
                            self.expect(b"(")?;
                            let actual = if self.at(b")") {
                                ExpressionSpan {
                                    first_token: self.index,
                                    after_last_token: self.index,
                                }
                            } else {
                                self.parse_expression(false)?
                            };
                            self.expect(b")")?;
                            port_connections.push(PortConnectionSyntax {
                                formal_name: Some(display(&name.text)),
                                actual,
                                location,
                                implicit_named: false,
                            });
                        }
                    }
                } else {
                    let location = self.current().location.clone();
                    let actual = if self.at(b",") || self.at(b")") {
                        ExpressionSpan {
                            first_token: self.index,
                            after_last_token: self.index,
                        }
                    } else {
                        self.parse_expression(false)?
                    };
                    port_connections.push(PortConnectionSyntax {
                        formal_name: None,
                        actual,
                        location,
                        implicit_named: false,
                    });
                }
                if !self.accept(b",") {
                    break;
                }
            }
        }
        self.expect(b")")?;
        self.expect(b";")?;
        Ok(InstanceSyntax {
            module_type,
            instance_name: display(&instance_name.text),
            location: module_type_token.location,
            parameter_overrides,
            port_connections,
            wildcard_port_connection,
        })
    }

    fn skip_import_declaration(&mut self) -> Result<(), SyntaxParseError> {
        self.expect(b"import")?;
        loop {
            self.expect_identifier("package name")?;
            self.expect(b"::")?;
            if !self.accept(b"*") {
                self.expect_identifier("imported type name")?;
            }
            if !self.accept(b",") {
                break;
            }
        }
        self.expect(b";")
    }
}

fn display(bytes: &[u8]) -> String {
    String::from_utf8_lossy(bytes).into_owned()
}

#[cfg(test)]
mod tests {
    use super::{SignalStorageSyntax, parse_module_bodies};
    use crate::module_header::ScalarType;
    use crate::{ParseDiagnosticKind, SyntaxProfile, tokenize};

    #[test]
    fn parses_hierarchy_fixture_assignments_and_named_and_positional_instances() {
        let source = include_str!(
            "../../../q3aformal/prototype/corpus/source-model-vectors/hierarchy_vectors.sv"
        );
        let tokens = tokenize(source.as_bytes(), "hierarchy_vectors.sv").unwrap();
        let modules = parse_module_bodies(&tokens, SyntaxProfile::Released).unwrap();
        assert_eq!(modules.len(), 3);
        assert_eq!(modules[0].body.continuous_assignments.len(), 1);
        assert_eq!(modules[0].body.instances.len(), 0);
        assert_eq!(modules[1].body.instances.len(), 1);
        assert_eq!(modules[1].body.instances[0].module_type, "hierarchy_leaf");
        assert_eq!(modules[1].body.instances[0].instance_name, "u_compare");
        assert_eq!(modules[1].body.instances[0].port_connections.len(), 3);
        assert_eq!(
            modules[1].body.instances[0].port_connections[0]
                .formal_name
                .as_deref(),
            Some("a")
        );
        assert_eq!(
            modules[2].body.instances[0].port_connections[0].formal_name,
            None
        );
    }

    #[test]
    fn parses_parameterized_hierarchy_with_localparam_signal_and_overrides() {
        let source = include_str!(
            "../../../q3aformal/prototype/corpus/source-model-vectors/parameterized_hierarchy_vectors.sv"
        );
        let tokens = tokenize(source.as_bytes(), "parameterized_hierarchy_vectors.sv").unwrap();
        let modules = parse_module_bodies(&tokens, SyntaxProfile::Released).unwrap();
        assert_eq!(modules.len(), 5);
        let leaf = &modules[0].body;
        assert_eq!(leaf.localparams[0].name, "DATA_WIDTH");
        assert_eq!(leaf.signals[0].name, "data_mid");
        assert_eq!(leaf.signals[0].scalar_type, Some(ScalarType::Logic));
        assert_eq!(leaf.instances.len(), 1);
        assert_eq!(leaf.instances[0].module_type, "width_passthrough");
        assert_eq!(
            leaf.instances[0].parameter_overrides[0].name.as_deref(),
            Some("WIDTH")
        );
        assert_eq!(leaf.continuous_assignments.len(), 1);
        assert_eq!(modules[1].body.continuous_assignments.len(), 1);
    }

    #[test]
    fn preserves_net_storage_and_wire_initializer_semantics() {
        let source = "module signals(input logic clk); wire logic ready = clk; reg logic state; logic [3:0] count; endmodule";
        let tokens = tokenize(source.as_bytes(), "signals.sv").unwrap();
        let modules = parse_module_bodies(&tokens, SyntaxProfile::Released).unwrap();
        let body = &modules[0].body;
        assert_eq!(body.signals.len(), 3);
        assert_eq!(body.signals[0].storage, SignalStorageSyntax::Wire);
        assert_eq!(body.signals[1].storage, SignalStorageSyntax::Reg);
        assert_eq!(body.signals[2].storage, SignalStorageSyntax::Implicit);
        assert_eq!(body.continuous_assignments.len(), 1);
        let assignment = &body.continuous_assignments[0];
        assert_eq!(tokens[assignment.lvalue.first_token].text, b"ready");
        assert_eq!(tokens[assignment.expression.first_token].text, b"clk");
    }

    #[test]
    fn parses_implicit_named_and_wildcard_port_connections() {
        let source =
            "module parent(input logic a, input logic b); child u_child(.a, .*); endmodule";
        let tokens = tokenize(source.as_bytes(), "ports.sv").unwrap();
        let modules = parse_module_bodies(&tokens, SyntaxProfile::Released).unwrap();
        let instance = &modules[0].body.instances[0];
        assert_eq!(instance.port_connections.len(), 1);
        assert_eq!(
            instance.port_connections[0].formal_name.as_deref(),
            Some("a")
        );
        assert!(instance.port_connections[0].implicit_named);
        assert!(instance.wildcard_port_connection);
    }

    #[test]
    fn body_construct_outside_this_stage_is_reported_as_unsupported() {
        let source = "module m(input logic clk); initial begin end endmodule";
        let tokens = tokenize(source.as_bytes(), "initial.sv").unwrap();
        let error = parse_module_bodies(&tokens, SyntaxProfile::Released).unwrap_err();
        assert_eq!(error.kind, ParseDiagnosticKind::Unsupported);
        assert!(error.message.contains("initial"));
    }

    #[test]
    fn parses_always_ff_if_else_and_nonblocking_assignments() {
        let source = "module counter(input logic clk, input logic rst_n, input logic en, output logic [3:0] q); always_ff @(posedge clk) begin if (!rst_n) q <= 0; else if (en) q <= q + 1; end endmodule";
        let tokens = tokenize(source.as_bytes(), "counter.sv").unwrap();
        let modules = parse_module_bodies(&tokens, SyntaxProfile::Released).unwrap();
        let process = &modules[0].body.processes[0];
        assert_eq!(process.kind, crate::procedural::ProcessKindSyntax::AlwaysFf);
        assert_eq!(process.clock.as_deref(), Some("clk"));
        assert!(process.async_reset.is_none());
        assert!(!process.falling_edge);
        assert!(matches!(
            process.body,
            crate::procedural::StatementSyntax::Block { .. }
        ));
    }

    #[test]
    fn parses_checked_in_sequential_counter_rtl() {
        let source = include_str!(
            "../../../q3aformal/prototype/corpus/source-model-vectors/counter4_sequential.sv"
        );
        let tokens = tokenize(source.as_bytes(), "counter4_sequential.sv").unwrap();
        let modules = parse_module_bodies(&tokens, SyntaxProfile::Released).unwrap();
        assert_eq!(modules.len(), 1);
        assert_eq!(modules[0].header.name, "counter4_sequential");
        assert_eq!(modules[0].body.processes.len(), 1);
        let process = &modules[0].body.processes[0];
        assert_eq!(process.clock.as_deref(), Some("clk"));
        let crate::procedural::StatementSyntax::Block { statements, .. } = &process.body else {
            panic!("expected sequential process block");
        };
        assert_eq!(statements.len(), 1);
        assert!(matches!(
            statements[0],
            crate::procedural::StatementSyntax::If { .. }
        ));
    }

    #[test]
    fn parses_always_comb_casez_and_default_branch() {
        let source = "module decoder(input logic [1:0] sel, output logic hit); always_comb begin hit = 0; casez (sel) 2'b00: hit = 0; 2'b1?: hit = 1; default hit = 0; endcase end endmodule";
        let tokens = tokenize(source.as_bytes(), "decoder.sv").unwrap();
        let modules = parse_module_bodies(&tokens, SyntaxProfile::Released).unwrap();
        let process = &modules[0].body.processes[0];
        assert_eq!(
            process.kind,
            crate::procedural::ProcessKindSyntax::AlwaysComb
        );
        let crate::procedural::StatementSyntax::Block { statements, .. } = &process.body else {
            panic!("expected process block");
        };
        let crate::procedural::StatementSyntax::Case {
            kind,
            items,
            selector,
            ..
        } = &statements[1]
        else {
            panic!("expected case statement");
        };
        assert_eq!(*kind, crate::procedural::CaseKindSyntax::CaseZ);
        assert_eq!(tokens[selector.first_token].text, b"sel");
        assert_eq!(items.len(), 3);
        assert!(items[2].is_default);
    }

    #[test]
    fn parses_async_reset_with_comma_or_event_separator() {
        for separator in [",", "or"] {
            let source = format!(
                "module m(input logic clk, input logic rst_n, output logic q); always_ff @(posedge clk {separator} negedge rst_n) if (!rst_n) q <= 0; else q <= 1; endmodule"
            );
            let tokens = tokenize(source.as_bytes(), "async_reset.sv").unwrap();
            let modules =
                parse_module_bodies(&tokens, SyntaxProfile::FourStateDevelopment).unwrap();
            let process = &modules[0].body.processes[0];
            assert_eq!(process.clock.as_deref(), Some("clk"));
            assert_eq!(
                process.async_reset,
                Some(crate::procedural::AsyncResetSyntax {
                    signal: "rst_n".to_owned(),
                    active_high: false,
                })
            );
        }
    }

    #[test]
    fn parses_generic_always_sensitivity_list_in_development_profile() {
        let source = "module m(input logic a, input logic b, input logic c, output logic q); always @(a or b or c) q = a; endmodule";
        let tokens = tokenize(source.as_bytes(), "sensitivity.sv").unwrap();
        let modules =
            parse_module_bodies(&tokens, SyntaxProfile::EventMaskSynthesisDevelopment).unwrap();
        let process = &modules[0].body.processes[0];
        assert_eq!(
            process.kind,
            crate::procedural::ProcessKindSyntax::AlwaysComb
        );
        assert_eq!(process.sensitivity.len(), 3);
        assert!(!process.wildcard_sensitivity);
    }

    #[test]
    fn parses_block_local_scalar_and_scoped_alias_declarations() {
        let source = "module m(input logic a, output logic q); always_comb begin logic [7:0] data; reg logic valid; types_pkg::word_t typed; q = a; end endmodule";
        let tokens = tokenize(source.as_bytes(), "local_declarations.sv").unwrap();
        let modules = parse_module_bodies(&tokens, SyntaxProfile::Released).unwrap();
        let crate::procedural::StatementSyntax::Block {
            local_declarations,
            statements,
            ..
        } = &modules[0].body.processes[0].body
        else {
            panic!("expected process block");
        };
        assert_eq!(local_declarations.len(), 3);
        assert_eq!(local_declarations[0].name, "data");
        assert_eq!(local_declarations[0].scalar_type, Some(ScalarType::Logic));
        assert_eq!(local_declarations[0].packed_ranges.len(), 1);
        assert!(local_declarations[1].is_reg);
        assert_eq!(
            local_declarations[2].type_name.as_deref(),
            Some("types_pkg::word_t")
        );
        assert_eq!(statements.len(), 1);
    }

    #[test]
    fn rejects_unmodeled_block_local_initializers_explicitly() {
        let source = "module m(input logic a, output logic q); always_comb begin logic tmp = a; q = tmp; end endmodule";
        let tokens = tokenize(source.as_bytes(), "local_initializer.sv").unwrap();
        let error = parse_module_bodies(&tokens, SyntaxProfile::Released).unwrap_err();
        assert_eq!(error.kind, ParseDiagnosticKind::Unsupported);
        assert!(error.message.contains("initializers"));
    }

    #[test]
    fn parses_scalar_enum_and_packed_struct_typedefs() {
        let source = "module m(input logic clk, output logic q); typedef logic [7:0] byte_t; typedef enum logic [1:0] {IDLE = 0, BUSY = 2, DONE} state_t; typedef struct packed {logic valid; byte_t data; logic [3:0] tag;} packet_t; state_t state; packet_t packet; endmodule";
        let tokens = tokenize(source.as_bytes(), "typedefs.sv").unwrap();
        let modules = parse_module_bodies(&tokens, SyntaxProfile::Released).unwrap();
        let body = &modules[0].body;
        assert_eq!(body.typedefs.len(), 3);
        assert_eq!(body.typedefs[0].name, "byte_t");
        assert_eq!(body.typedefs[0].packed_type.packed_ranges.len(), 1);
        let enumeration = &body.typedefs[1].packed_type;
        assert!(enumeration.is_enum);
        assert_eq!(enumeration.enum_members.len(), 3);
        assert!(enumeration.enum_members[2].explicit_value.is_none());
        let packet = &body.typedefs[2].packed_type;
        assert!(packet.is_struct);
        assert_eq!(packet.fields.len(), 3);
        assert_eq!(
            packet.fields[1].packed_type.type_name.as_deref(),
            Some("byte_t")
        );
        assert_eq!(body.signals[0].type_name.as_deref(), Some("state_t"));
        assert_eq!(body.signals[1].type_name.as_deref(), Some("packet_t"));
    }

    #[test]
    fn rejects_unpacked_aggregate_typedef_with_profile_diagnostic() {
        let source = "module m; typedef struct {logic value;} item_t; endmodule";
        let tokens = tokenize(source.as_bytes(), "unpacked_struct.sv").unwrap();
        let error = parse_module_bodies(&tokens, SyntaxProfile::Released).unwrap_err();
        assert_eq!(error.kind, ParseDiagnosticKind::Unsupported);
        assert!(error.message.contains("packed struct"));
    }

    #[test]
    fn parses_procedural_for_loop_and_reports_unsupported_profile_events() {
        let source = "module m(input logic clk, output logic [3:0] q); always_ff @(posedge clk) begin for (int i = 0; i < 4; i++) q[i] <= 1'b1; end endmodule";
        let tokens = tokenize(source.as_bytes(), "loop.sv").unwrap();
        let modules = parse_module_bodies(&tokens, SyntaxProfile::Released).unwrap();
        let process = &modules[0].body.processes[0];
        let crate::procedural::StatementSyntax::Block { statements, .. } = &process.body else {
            panic!("expected process block");
        };
        assert!(matches!(
            statements[0],
            crate::procedural::StatementSyntax::For {
                declares_variable: true,
                ..
            }
        ));

        let bad = "module m(input logic clk, input logic rst_n); always_ff @(posedge clk, posedge rst_n) begin end endmodule";
        let tokens = tokenize(bad.as_bytes(), "async_profile.sv").unwrap();
        let error = parse_module_bodies(&tokens, SyntaxProfile::Released).unwrap_err();
        assert_eq!(error.kind, ParseDiagnosticKind::Unsupported);
        assert!(error.message.contains("asynchronous reset"));
    }

    #[test]
    fn parses_clocked_assertions_with_past_and_nonoverlapped_implication() {
        let source = "module m(input logic clk, input logic a, output logic q); p_past: assert property (@(posedge clk) q == $past(a, 2)); p_next: assert property (@(posedge clk) a |=> q); endmodule";
        let tokens = tokenize(source.as_bytes(), "properties.sv").unwrap();
        let modules = parse_module_bodies(&tokens, SyntaxProfile::Released).unwrap();
        let properties = &modules[0].body.properties;
        assert_eq!(properties.len(), 2);
        assert_eq!(properties[0].name.as_deref(), Some("p_past"));
        assert_eq!(properties[0].kind, super::PropertyKindSyntax::Assert);
        assert_eq!(properties[0].clock_edge, "posedge");
        assert_eq!(properties[0].clock, "clk");
        assert_eq!(properties[1].name.as_deref(), Some("p_next"));
        assert!(properties[1].expression.after_last_token > properties[1].expression.first_token);
    }

    #[test]
    fn rejects_unsupported_property_delay_as_explicit_gap() {
        let source = "module m(input logic clk, input logic a); p_delay: assert property (@(posedge clk) a |-> ##[1:$] a); endmodule";
        let tokens = tokenize(source.as_bytes(), "property_delay.sv").unwrap();
        let error = parse_module_bodies(&tokens, SyntaxProfile::Released).unwrap_err();
        assert_eq!(error.kind, ParseDiagnosticKind::Unsupported);
        assert!(error.message.contains("decimal cycle delays"));
    }
}
