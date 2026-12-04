//! Procedural-process and statement parser for synthesizable RTL constructs.
//!
//! The parser preserves token spans rather than building typed expressions. It
//! covers event controls, always blocks, assignments, conditionals, case
//! statements, bounded-loop syntax, and block structure. Elaboration and
//! assignment scheduling are later stages and are not implied by this AST.

use crate::module_header::{PackedRangeSyntax, ScalarType};
use crate::{
    ExpressionContext, ExpressionSpan, ParseDiagnosticKind, SyntaxParseError, SyntaxProfile, Token,
    TokenKind, parse_expression,
};
use q3aformal_model::SourceLocation;

const MAX_STATEMENT_DEPTH: usize = 256;
const MAX_STATEMENT_ITEMS: usize = 1_000_000;
const MAX_CASE_ITEMS: usize = 65_536;
const MAX_EVENT_ITEMS: usize = 2;
const MAX_SENSITIVITY_ITEMS: usize = 65_536;

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum ProcessKindSyntax {
    AlwaysComb,
    AlwaysFf,
    AlwaysLatch,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct AsyncResetSyntax {
    pub signal: String,
    pub active_high: bool,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct ProcessSyntax {
    pub kind: ProcessKindSyntax,
    pub location: SourceLocation,
    pub clock: Option<String>,
    pub body: StatementSyntax,
    pub wildcard_sensitivity: bool,
    pub async_reset: Option<AsyncResetSyntax>,
    pub sensitivity: Vec<ExpressionSpan>,
    pub falling_edge: bool,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum CaseKindSyntax {
    Case,
    CaseZ,
    CaseX,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct CaseItemSyntax {
    pub is_default: bool,
    pub location: SourceLocation,
    pub labels: Vec<ExpressionSpan>,
    pub statement: Box<StatementSyntax>,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct LocalSignalSyntax {
    pub name: String,
    pub location: SourceLocation,
    pub scalar_type: Option<ScalarType>,
    pub type_name: Option<String>,
    pub is_signed: bool,
    pub packed_ranges: Vec<PackedRangeSyntax>,
    pub is_reg: bool,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub enum LoopUpdateSyntax {
    Increment {
        delta: i8,
    },
    Assignment {
        operator: String,
        expression: Option<ExpressionSpan>,
    },
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub enum StatementSyntax {
    Empty {
        location: SourceLocation,
    },
    Block {
        location: SourceLocation,
        label: Option<String>,
        local_declarations: Vec<LocalSignalSyntax>,
        statements: Vec<StatementSyntax>,
    },
    If {
        location: SourceLocation,
        qualifier: Option<String>,
        condition: ExpressionSpan,
        then_statement: Box<StatementSyntax>,
        else_statement: Option<Box<StatementSyntax>>,
    },
    Case {
        location: SourceLocation,
        kind: CaseKindSyntax,
        qualifier: Option<String>,
        selector: ExpressionSpan,
        items: Vec<CaseItemSyntax>,
    },
    Assignment {
        location: SourceLocation,
        lvalue: ExpressionSpan,
        operator: String,
        expression: ExpressionSpan,
    },
    For {
        location: SourceLocation,
        variable: String,
        declares_variable: bool,
        declared_signed: bool,
        initial: ExpressionSpan,
        condition: ExpressionSpan,
        update: LoopUpdateSyntax,
        statement: Box<StatementSyntax>,
    },
    TaskCall {
        location: SourceLocation,
        name: String,
        arguments: Vec<ExpressionSpan>,
    },
}

/// Parse one procedural process beginning at `start`; the returned index is
/// the first token following the complete process body.
pub fn parse_process(
    tokens: &[Token],
    start: usize,
    end: usize,
    profile: SyntaxProfile,
) -> Result<(ProcessSyntax, usize), SyntaxParseError> {
    if tokens.is_empty() || start >= end || end > tokens.len() {
        return Err(SyntaxParseError {
            location: tokens
                .get(start.min(tokens.len().saturating_sub(1)))
                .map(|token| token.location.clone())
                .unwrap_or_default(),
            message: "invalid process token range".to_owned(),
            kind: ParseDiagnosticKind::InvalidInput,
        });
    }
    ProcessParser {
        tokens,
        index: start,
        end,
        profile,
        statement_items: 0,
    }
    .parse()
}

struct ProcessParser<'a> {
    tokens: &'a [Token],
    index: usize,
    end: usize,
    profile: SyntaxProfile,
    statement_items: usize,
}

#[derive(Clone, Debug)]
struct EventSyntax {
    edge: Option<bool>, // Some(true) is posedge; Some(false) is negedge.
    signal: Option<String>,
    expression: Option<ExpressionSpan>,
}

struct ProcessHeader {
    kind: ProcessKindSyntax,
    location: SourceLocation,
    clock: Option<String>,
    async_reset: Option<AsyncResetSyntax>,
    wildcard_sensitivity: bool,
    sensitivity: Vec<ExpressionSpan>,
    falling_edge: bool,
}

impl ProcessParser<'_> {
    fn current(&self) -> &Token {
        self.tokens
            .get(self.index)
            .or_else(|| self.tokens.get(self.end))
            .or_else(|| self.tokens.last())
            .expect("tokenizer always emits an End token")
    }

    fn at(&self, text: &[u8]) -> bool {
        self.index < self.end && self.current().text == text
    }

    fn advance(&mut self) -> Token {
        let token = self.current().clone();
        if self.index < self.end {
            self.index += 1;
        }
        token
    }

    fn accept(&mut self, text: &[u8]) -> bool {
        if self.at(text) {
            self.index += 1;
            true
        } else {
            false
        }
    }

    fn expect(&mut self, text: &[u8]) -> Result<Token, SyntaxParseError> {
        if self.at(text) {
            Ok(self.advance())
        } else {
            self.fail(
                ParseDiagnosticKind::InvalidInput,
                format!("expected '{}', found {}", display(text), self.describe()),
            )
        }
    }

    fn expect_identifier(&mut self, purpose: &str) -> Result<Token, SyntaxParseError> {
        if self.index < self.end && self.current().kind == TokenKind::Identifier {
            Ok(self.advance())
        } else {
            self.fail(
                ParseDiagnosticKind::InvalidInput,
                format!("expected {purpose}, found {}", self.describe()),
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
            "end of process".to_owned()
        } else {
            format!("'{}'", display(&self.current().text))
        }
    }

    fn parse(mut self) -> Result<(ProcessSyntax, usize), SyntaxParseError> {
        let keyword = self.advance();
        let location = keyword.location.clone();
        let (kind, clock, async_reset, wildcard_sensitivity, sensitivity, falling_edge) =
            match keyword.text.as_slice() {
                b"always_comb" => {
                    if self.at(b"@") {
                        return self.fail(
                            ParseDiagnosticKind::InvalidInput,
                            "always_comb must not have an explicit event control",
                        );
                    }
                    (
                        ProcessKindSyntax::AlwaysComb,
                        None,
                        None,
                        false,
                        Vec::new(),
                        false,
                    )
                }
                b"always_ff" => {
                    let events = self.parse_event_control(true)?;
                    let details = self.reduce_edge_events(&events)?;
                    (
                        ProcessKindSyntax::AlwaysFf,
                        details.0,
                        details.1,
                        false,
                        Vec::new(),
                        details.2,
                    )
                }
                b"always_latch" => {
                    if self.profile != SyntaxProfile::EventMaskSynthesisDevelopment {
                        return self.fail(
                            ParseDiagnosticKind::Unsupported,
                            "always_latch requires the event-mask synthesis development profile",
                        );
                    }
                    if self.at(b"@") {
                        return self.fail(
                            ParseDiagnosticKind::InvalidInput,
                            "always_latch must not have an explicit event control",
                        );
                    }
                    (
                        ProcessKindSyntax::AlwaysLatch,
                        None,
                        None,
                        false,
                        Vec::new(),
                        false,
                    )
                }
                b"always" => {
                    self.expect(b"@")?;
                    let wildcard = if self.accept(b"*") {
                        true
                    } else if self.accept(b"(") {
                        if self.accept(b"*") {
                            self.expect(b")")?;
                            true
                        } else {
                            let events = self.parse_event_items(false)?;
                            self.expect(b")")?;
                            let has_edge = events.iter().any(|event| event.edge.is_some());
                            if has_edge {
                                let details = self.reduce_edge_events(&events)?;
                                return self.finish(ProcessHeader {
                                    kind: ProcessKindSyntax::AlwaysFf,
                                    location,
                                    clock: details.0,
                                    async_reset: details.1,
                                    wildcard_sensitivity: false,
                                    sensitivity: Vec::new(),
                                    falling_edge: details.2,
                                });
                            }
                            let sensitivity: Vec<ExpressionSpan> = events
                                .into_iter()
                                .filter_map(|event| event.expression)
                                .collect();
                            if sensitivity.is_empty() {
                                return self.fail(
                                    ParseDiagnosticKind::InvalidInput,
                                    "always sensitivity list must not be empty",
                                );
                            }
                            if self.profile != SyntaxProfile::EventMaskSynthesisDevelopment {
                                return self.fail(
                                    ParseDiagnosticKind::Unsupported,
                                    "explicit non-edge always sensitivity lists require the event-mask synthesis profile",
                                );
                            }
                            return self.finish(ProcessHeader {
                                kind: ProcessKindSyntax::AlwaysComb,
                                location,
                                clock: None,
                                async_reset: None,
                                wildcard_sensitivity: false,
                                sensitivity,
                                falling_edge: false,
                            });
                        }
                    } else {
                        return self.fail(
                            ParseDiagnosticKind::Unsupported,
                            "always requires wildcard sensitivity or an edge event",
                        );
                    };
                    (
                        ProcessKindSyntax::AlwaysComb,
                        None,
                        None,
                        wildcard,
                        Vec::new(),
                        false,
                    )
                }
                _ => {
                    return self.fail(
                        ParseDiagnosticKind::InvalidInput,
                        "expected always_comb, always_ff, always_latch, or always",
                    );
                }
            };
        self.finish(ProcessHeader {
            kind,
            location,
            clock,
            async_reset,
            wildcard_sensitivity,
            sensitivity,
            falling_edge,
        })
    }

    fn finish(mut self, header: ProcessHeader) -> Result<(ProcessSyntax, usize), SyntaxParseError> {
        let body = self.parse_statement(0)?;
        Ok((
            ProcessSyntax {
                kind: header.kind,
                location: header.location,
                clock: header.clock,
                body,
                wildcard_sensitivity: header.wildcard_sensitivity,
                async_reset: header.async_reset,
                sensitivity: header.sensitivity,
                falling_edge: header.falling_edge,
            },
            self.index,
        ))
    }

    fn parse_event_control(
        &mut self,
        require_edge: bool,
    ) -> Result<Vec<EventSyntax>, SyntaxParseError> {
        self.expect(b"@")?;
        self.expect(b"(")?;
        let events = self.parse_event_items(require_edge)?;
        self.expect(b")")?;
        if events.is_empty() {
            return self.fail(
                ParseDiagnosticKind::InvalidInput,
                "event control must not be empty",
            );
        }
        Ok(events)
    }

    fn parse_event_items(
        &mut self,
        require_edge: bool,
    ) -> Result<Vec<EventSyntax>, SyntaxParseError> {
        let mut events = Vec::new();
        loop {
            let edge = if self.accept(b"posedge") {
                Some(true)
            } else if self.accept(b"negedge") {
                Some(false)
            } else {
                None
            };
            if require_edge && edge.is_none() {
                return self.fail(
                    ParseDiagnosticKind::Unsupported,
                    "always_ff event controls require posedge or negedge",
                );
            }
            if let Some(edge) = edge {
                let signal = self.parse_hierarchical_name("edge signal")?;
                if !edge && !self.profile_allows_falling_edge() {
                    return self.fail(
                        ParseDiagnosticKind::Unsupported,
                        "negedge processes require a development syntax profile",
                    );
                }
                events.push(EventSyntax {
                    edge: Some(edge),
                    signal: Some(signal),
                    expression: None,
                });
            } else {
                if self.profile != SyntaxProfile::EventMaskSynthesisDevelopment {
                    return self.fail(
                        ParseDiagnosticKind::Unsupported,
                        "non-edge sensitivity items require the event-mask synthesis profile",
                    );
                }
                let expression = self.parse_expression(false)?;
                events.push(EventSyntax {
                    edge: None,
                    signal: None,
                    expression: Some(expression),
                });
            }
            if edge.is_some() && events.len() > MAX_EVENT_ITEMS {
                return self.fail(
                    ParseDiagnosticKind::Unsupported,
                    "edge-controlled process supports one clock and at most one asynchronous reset",
                );
            }
            if edge.is_none() && events.len() > MAX_SENSITIVITY_ITEMS {
                return self.fail(
                    ParseDiagnosticKind::Unsupported,
                    "process sensitivity list exceeds the parser item limit",
                );
            }
            if !self.accept(b"or") && !self.accept(b",") {
                break;
            }
        }
        Ok(events)
    }

    fn reduce_edge_events(
        &self,
        events: &[EventSyntax],
    ) -> Result<(Option<String>, Option<AsyncResetSyntax>, bool), SyntaxParseError> {
        if events.is_empty() || events.iter().any(|event| event.edge.is_none()) {
            return self.fail(
                ParseDiagnosticKind::Unsupported,
                "an edge-controlled process requires edge events throughout its event list",
            );
        }
        let clock_event = &events[0];
        let clock = clock_event.signal.clone();
        let falling_edge = clock_event.edge == Some(false);
        let async_reset = if events.len() == 2 {
            let reset = &events[1];
            let signal = reset.signal.clone().expect("edge event has a signal");
            if Some(&signal) == clock.as_ref() {
                return self.fail(
                    ParseDiagnosticKind::InvalidInput,
                    "clock and asynchronous reset must be distinct signals",
                );
            }
            if !self.profile_allows_async_reset() {
                return self.fail(
                    ParseDiagnosticKind::Unsupported,
                    "asynchronous reset event lists require a development syntax profile",
                );
            }
            Some(AsyncResetSyntax {
                signal,
                active_high: reset.edge == Some(true),
            })
        } else {
            None
        };
        Ok((clock, async_reset, falling_edge))
    }

    fn parse_hierarchical_name(&mut self, purpose: &str) -> Result<String, SyntaxParseError> {
        let first = self.expect_identifier(purpose)?;
        let mut name = display(&first.text);
        while self.accept(b".") {
            name.push('.');
            name.push_str(&display(&self.expect_identifier(purpose)?.text));
        }
        Ok(name)
    }

    fn profile_allows_falling_edge(&self) -> bool {
        matches!(
            self.profile,
            SyntaxProfile::EventMaskDevelopment
                | SyntaxProfile::EventMaskSynthesisDevelopment
                | SyntaxProfile::FourStateDevelopment
        )
    }

    fn profile_allows_async_reset(&self) -> bool {
        matches!(
            self.profile,
            SyntaxProfile::EventMaskDevelopment
                | SyntaxProfile::EventMaskSynthesisDevelopment
                | SyntaxProfile::FourStateDevelopment
        )
    }

    fn parse_statement(&mut self, depth: usize) -> Result<StatementSyntax, SyntaxParseError> {
        if depth > MAX_STATEMENT_DEPTH {
            return self.fail(
                ParseDiagnosticKind::Unsupported,
                "procedural statement nesting exceeds the parser depth limit",
            );
        }
        self.statement_items += 1;
        if self.statement_items > MAX_STATEMENT_ITEMS {
            return self.fail(
                ParseDiagnosticKind::Unsupported,
                "procedural process exceeds the parser statement limit",
            );
        }
        if self.accept(b";") {
            return Ok(StatementSyntax::Empty {
                location: self.tokens[self.index - 1].location.clone(),
            });
        }
        if self.at(b"begin") {
            return self.parse_block(depth);
        }
        let qualifier = if self.at(b"unique") || self.at(b"unique0") || self.at(b"priority") {
            Some(display(&self.advance().text))
        } else {
            None
        };
        if self.at(b"if") {
            return self.parse_if(depth, qualifier);
        }
        if self.at(b"case") || self.at(b"casez") || self.at(b"casex") {
            return self.parse_case(depth, qualifier);
        }
        if let Some(qualifier) = qualifier {
            return self.fail(
                ParseDiagnosticKind::InvalidInput,
                format!("'{qualifier}' must qualify an if or case statement"),
            );
        }
        if self.at(b"for") {
            return self.parse_for(depth);
        }
        if self.at(b"assert") || self.at(b"assume") || self.at(b"cover") {
            return self.fail(
                ParseDiagnosticKind::Unsupported,
                "immediate procedural assertions are outside the current RTL parser stage",
            );
        }
        if self.starts_block_declaration() {
            return self.fail(
                ParseDiagnosticKind::Unsupported,
                "block-local declarations are only allowed at the start of a begin/end block",
            );
        }
        if self.current().kind == TokenKind::Identifier
            && self
                .tokens
                .get(self.index + 1)
                .is_some_and(|token| token.text == b"(")
        {
            return self.parse_task_call();
        }
        self.parse_assignment()
    }

    fn parse_block(&mut self, depth: usize) -> Result<StatementSyntax, SyntaxParseError> {
        let begin = self.expect(b"begin")?;
        let label = if self.accept(b":") {
            Some(display(
                &self.expect_identifier("procedural block label")?.text,
            ))
        } else {
            None
        };
        let mut local_declarations = Vec::new();
        while self.starts_block_declaration() {
            local_declarations.extend(self.parse_local_declaration()?);
        }
        let mut statements = Vec::new();
        while self.index < self.end && !self.at(b"end") {
            statements.push(self.parse_statement(depth + 1)?);
        }
        self.expect(b"end")?;
        if self.accept(b":") {
            let end_label = display(&self.expect_identifier("end block label")?.text);
            if label.as_deref() != Some(end_label.as_str()) {
                return self.fail(
                    ParseDiagnosticKind::InvalidInput,
                    "end block label differs from the begin label",
                );
            }
        }
        Ok(StatementSyntax::Block {
            location: begin.location,
            label,
            local_declarations,
            statements,
        })
    }

    fn starts_block_declaration(&self) -> bool {
        if matches!(
            self.current().text.as_slice(),
            b"logic"
                | b"bit"
                | b"reg"
                | b"int"
                | b"integer"
                | b"enum"
                | b"struct"
                | b"union"
                | b"typedef"
        ) {
            return true;
        }
        if self.current().kind != TokenKind::Identifier {
            return false;
        }
        let mut next = self.index + 1;
        while next + 1 < self.end && self.tokens[next].text == b"::" {
            next += 2;
        }
        self.tokens.get(next).is_some_and(|token| {
            token.kind == TokenKind::Identifier
                && !matches!(token.text.as_slice(), b"signed" | b"unsigned")
        })
    }

    fn parse_local_declaration(&mut self) -> Result<Vec<LocalSignalSyntax>, SyntaxParseError> {
        if self.accept(b"typedef") {
            return self.fail(
                ParseDiagnosticKind::Unsupported,
                "block-local typedef declarations are not yet modeled by the Rust frontend",
            );
        }
        if self.at(b"enum") || self.at(b"struct") || self.at(b"union") {
            return self.fail(
                ParseDiagnosticKind::Unsupported,
                "aggregate block-local types are not yet modeled by the Rust frontend",
            );
        }
        let is_reg = self.accept(b"reg");
        let mut scalar_type = None;
        let mut type_name = None;
        let mut is_signed = false;
        if self.accept(b"logic") {
            scalar_type = Some(ScalarType::Logic);
        } else if self.accept(b"bit") {
            scalar_type = Some(ScalarType::Bit);
        } else if self.accept(b"int") || self.accept(b"integer") {
            scalar_type = Some(ScalarType::Integer);
            is_signed = !self.accept(b"unsigned");
            if is_signed {
                self.accept(b"signed");
            }
        } else if is_reg && self.at(b"[") {
            scalar_type = Some(ScalarType::Logic);
        } else if self.current().kind == TokenKind::Identifier {
            type_name = Some(self.parse_scoped_type_name()?);
        } else {
            return self.fail(
                ParseDiagnosticKind::InvalidInput,
                format!(
                    "expected a block-local data type, found {}",
                    self.describe()
                ),
            );
        }
        if self.accept(b"signed") {
            is_signed = true;
        } else if self.accept(b"unsigned") {
            is_signed = false;
        }
        let mut packed_ranges = Vec::new();
        while self.accept(b"[") {
            if self.at(b"]") {
                return self.fail(
                    ParseDiagnosticKind::Unsupported,
                    "unsized packed dimensions are not supported in block-local declarations",
                );
            }
            let left = self.parse_expression(true)?;
            self.expect(b":")?;
            let right = self.parse_expression(true)?;
            self.expect(b"]")?;
            packed_ranges.push(PackedRangeSyntax { left, right });
            if packed_ranges.len() > 32 {
                return self.fail(
                    ParseDiagnosticKind::Unsupported,
                    "more than 32 packed dimensions exceed the parser limit",
                );
            }
        }

        let mut declarations = Vec::new();
        loop {
            let name = self.expect_identifier("block-local signal name")?;
            if self.at(b"[") {
                return self.fail(
                    ParseDiagnosticKind::Unsupported,
                    "unpacked block-local arrays are not yet modeled by the Rust frontend",
                );
            }
            let declaration = LocalSignalSyntax {
                name: display(&name.text),
                location: name.location,
                scalar_type,
                type_name: type_name.clone(),
                is_signed,
                packed_ranges: packed_ranges.clone(),
                is_reg,
            };
            if self.accept(b"=") {
                return self.fail(
                    ParseDiagnosticKind::Unsupported,
                    "block-local declaration initializers are not yet modeled by the Rust frontend",
                );
            }
            declarations.push(declaration);
            if !self.accept(b",") {
                break;
            }
        }
        self.expect(b";")?;
        Ok(declarations)
    }

    fn parse_scoped_type_name(&mut self) -> Result<String, SyntaxParseError> {
        let mut name = display(&self.expect_identifier("block-local type name")?.text);
        while self.accept(b"::") {
            name.push_str("::");
            name.push_str(&display(
                &self.expect_identifier("scoped block-local type name")?.text,
            ));
        }
        Ok(name)
    }

    fn parse_if(
        &mut self,
        depth: usize,
        qualifier: Option<String>,
    ) -> Result<StatementSyntax, SyntaxParseError> {
        let keyword = self.expect(b"if")?;
        self.expect(b"(")?;
        let condition = self.parse_expression(false)?;
        self.expect(b")")?;
        let then_statement = Box::new(self.parse_statement(depth + 1)?);
        let else_statement = if self.accept(b"else") {
            Some(Box::new(self.parse_statement(depth + 1)?))
        } else {
            None
        };
        Ok(StatementSyntax::If {
            location: keyword.location,
            qualifier,
            condition,
            then_statement,
            else_statement,
        })
    }

    fn parse_case(
        &mut self,
        depth: usize,
        qualifier: Option<String>,
    ) -> Result<StatementSyntax, SyntaxParseError> {
        let keyword = self.advance();
        let kind = match keyword.text.as_slice() {
            b"case" => CaseKindSyntax::Case,
            b"casez" => CaseKindSyntax::CaseZ,
            b"casex" => {
                if !matches!(
                    self.profile,
                    SyntaxProfile::EventMaskSynthesisDevelopment
                        | SyntaxProfile::EventMaskDevelopment
                        | SyntaxProfile::FourStateDevelopment
                ) {
                    return self.fail(
                        ParseDiagnosticKind::Unsupported,
                        "casex requires a four-state or event-mask development profile",
                    );
                }
                CaseKindSyntax::CaseX
            }
            _ => unreachable!("caller checked case keyword"),
        };
        self.expect(b"(")?;
        let selector = self.parse_expression(false)?;
        self.expect(b")")?;
        if self.accept(b"inside") {
            return self.fail(
                ParseDiagnosticKind::Unsupported,
                "case inside item matching is outside the current Rust RTL parser stage",
            );
        }
        let mut items = Vec::new();
        while self.index < self.end && !self.at(b"endcase") {
            if items.len() == MAX_CASE_ITEMS {
                return self.fail(
                    ParseDiagnosticKind::Unsupported,
                    "case statement exceeds the parser item limit",
                );
            }
            let item_location = self.current().location.clone();
            let is_default = self.accept(b"default");
            let mut labels = Vec::new();
            if is_default {
                self.accept(b":");
            } else {
                labels.push(self.parse_expression(false)?);
                while self.accept(b",") {
                    labels.push(self.parse_expression(false)?);
                }
                self.expect(b":")?;
            }
            let statement = Box::new(self.parse_statement(depth + 1)?);
            items.push(CaseItemSyntax {
                is_default,
                location: item_location,
                labels,
                statement,
            });
        }
        if items.is_empty() {
            return self.fail(
                ParseDiagnosticKind::InvalidInput,
                "case statement must contain an item",
            );
        }
        self.expect(b"endcase")?;
        Ok(StatementSyntax::Case {
            location: keyword.location,
            kind,
            qualifier,
            selector,
            items,
        })
    }

    fn parse_for(&mut self, depth: usize) -> Result<StatementSyntax, SyntaxParseError> {
        let keyword = self.expect(b"for")?;
        self.expect(b"(")?;
        let declares_variable = self.accept(b"int") || self.accept(b"integer");
        let declared_signed = if self.accept(b"unsigned") {
            if !matches!(
                self.profile,
                SyntaxProfile::EventMaskSynthesisDevelopment | SyntaxProfile::FourStateDevelopment
            ) {
                return self.fail(
                    ParseDiagnosticKind::Unsupported,
                    "unsigned procedural for counters require a development syntax profile",
                );
            }
            false
        } else {
            self.accept(b"signed");
            true
        };
        let variable = display(&self.expect_identifier("for-loop variable")?.text);
        self.expect(b"=")?;
        let initial = self.parse_expression(false)?;
        self.expect(b";")?;
        let condition = self.parse_expression(true)?;
        self.expect(b";")?;
        let update = self.parse_loop_update(&variable)?;
        self.expect(b")")?;
        let statement = Box::new(self.parse_statement(depth + 1)?);
        Ok(StatementSyntax::For {
            location: keyword.location,
            variable,
            declares_variable,
            declared_signed,
            initial,
            condition,
            update,
            statement,
        })
    }

    fn parse_loop_update(&mut self, variable: &str) -> Result<LoopUpdateSyntax, SyntaxParseError> {
        let prefix = if self.accept(b"++") {
            Some(1)
        } else if self.accept(b"--") {
            Some(-1)
        } else {
            None
        };
        let target = display(&self.expect_identifier("for-loop update variable")?.text);
        if target != variable {
            return self.fail(
                ParseDiagnosticKind::Unsupported,
                "procedural for must update its own loop variable",
            );
        }
        if let Some(delta) = prefix {
            return Ok(LoopUpdateSyntax::Increment { delta });
        }
        if self.accept(b"++") {
            return Ok(LoopUpdateSyntax::Increment { delta: 1 });
        }
        if self.accept(b"--") {
            return Ok(LoopUpdateSyntax::Increment { delta: -1 });
        }
        let operator = if self.accept(b"+=") {
            "+="
        } else if self.accept(b"-=") {
            "-="
        } else if self.accept(b"=") {
            "="
        } else {
            return self.fail(
                ParseDiagnosticKind::Unsupported,
                "for-loop update must assign or increment its declared loop variable",
            );
        };
        let expression = self.parse_expression(false)?;
        Ok(LoopUpdateSyntax::Assignment {
            operator: operator.to_owned(),
            expression: Some(expression),
        })
    }

    fn parse_task_call(&mut self) -> Result<StatementSyntax, SyntaxParseError> {
        let name = self.expect_identifier("task name")?;
        let location = name.location.clone();
        let name = display(&name.text);
        self.expect(b"(")?;
        let mut arguments = Vec::new();
        if !self.at(b")") {
            loop {
                arguments.push(self.parse_expression(false)?);
                if !self.accept(b",") {
                    break;
                }
            }
        }
        self.expect(b")")?;
        self.expect(b";")?;
        Ok(StatementSyntax::TaskCall {
            location,
            name,
            arguments,
        })
    }

    fn parse_assignment(&mut self) -> Result<StatementSyntax, SyntaxParseError> {
        let location = self.current().location.clone();
        let assignment = self.find_assignment_operator()?;
        let Some((operator_index, operator)) = assignment else {
            return self.fail(
                ParseDiagnosticKind::Unsupported,
                format!(
                    "unsupported procedural statement beginning with {}",
                    self.describe()
                ),
            );
        };
        if operator_index == self.index {
            return self.fail(
                ParseDiagnosticKind::InvalidInput,
                "assignment lvalue is empty",
            );
        }
        let mut cursor = self.index;
        let lvalue = parse_expression(
            self.tokens,
            &mut cursor,
            operator_index,
            self.profile,
            ExpressionContext::default(),
        )?;
        if cursor != operator_index {
            return self.fail(
                ParseDiagnosticKind::InvalidInput,
                "could not parse the complete procedural assignment lvalue",
            );
        }
        self.index = operator_index + 1;
        let expression = self.parse_expression(false)?;
        self.expect(b";")?;
        Ok(StatementSyntax::Assignment {
            location,
            lvalue,
            operator,
            expression,
        })
    }

    fn find_assignment_operator(&self) -> Result<Option<(usize, String)>, SyntaxParseError> {
        let mut paren = 0usize;
        let mut bracket = 0usize;
        let mut brace = 0usize;
        for index in self.index..self.end {
            match self.tokens[index].text.as_slice() {
                b"(" => paren += 1,
                b")" => paren = paren.saturating_sub(1),
                b"[" => bracket += 1,
                b"]" => bracket = bracket.saturating_sub(1),
                b"{" => brace += 1,
                b"}" => brace = brace.saturating_sub(1),
                b";" if paren == 0 && bracket == 0 && brace == 0 => break,
                b"=" | b"<=" | b"+=" | b"-=" | b"&=" | b"|=" | b"^="
                    if paren == 0 && bracket == 0 && brace == 0 =>
                {
                    let operator = display(&self.tokens[index].text);
                    if operator != "="
                        && operator != "<="
                        && !matches!(
                            self.profile,
                            SyntaxProfile::EventMaskSynthesisDevelopment
                                | SyntaxProfile::FourStateDevelopment
                        )
                    {
                        return self.fail(
                            ParseDiagnosticKind::Unsupported,
                            "procedural compound assignment requires a development syntax profile",
                        );
                    }
                    return Ok(Some((index, operator)));
                }
                _ => {}
            }
        }
        Ok(None)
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
}

fn display(bytes: &[u8]) -> String {
    String::from_utf8_lossy(bytes).into_owned()
}
