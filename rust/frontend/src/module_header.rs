//! SystemVerilog module-header parser for the Rust frontend.
//!
//! The result deliberately keeps token-index spans into the caller-owned token
//! buffer. It does not parse module items; `body_start` is the boundary for the
//! next parser stage.

use crate::{
    ExpressionContext, ExpressionSpan, ParseDiagnosticKind, SyntaxParseError, SyntaxProfile, Token,
    TokenKind, parse_expression,
};
use q3aformal_model::SourceLocation;

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct PackedRangeSyntax {
    pub left: ExpressionSpan,
    pub right: ExpressionSpan,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum PortDirection {
    Input,
    Output,
    Inout,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum ScalarType {
    Integer,
    Logic,
    Bit,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum PortStorageSyntax {
    Implicit,
    Wire,
    Reg,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct ParameterHeaderSyntax {
    pub name: String,
    pub location: SourceLocation,
    pub scalar_type: Option<ScalarType>,
    pub type_name: Option<String>,
    pub is_signed: bool,
    pub packed_ranges: Vec<PackedRangeSyntax>,
    pub unpacked_ranges: Vec<PackedRangeSyntax>,
    pub initializer: Option<ExpressionSpan>,
    pub is_localparam: bool,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct PortHeaderSyntax {
    pub name: String,
    pub location: SourceLocation,
    /// `None` is used for a non-ANSI header until body declarations are parsed.
    pub direction: Option<PortDirection>,
    pub storage: Option<PortStorageSyntax>,
    /// Mirrors the C++ frontend's implicit-net classification for ANSI ports.
    pub is_net: Option<bool>,
    pub scalar_type: Option<ScalarType>,
    pub type_name: Option<String>,
    pub is_signed: bool,
    pub packed_ranges: Vec<PackedRangeSyntax>,
    pub unpacked_ranges: Vec<PackedRangeSyntax>,
    pub default_value: Option<ExpressionSpan>,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct ModuleHeaderSyntax {
    pub name: String,
    pub location: SourceLocation,
    pub first_token: usize,
    /// First token after the module header semicolon; the body begins here.
    pub body_start: usize,
    /// Token index of `endmodule`; module contents are not parsed in this stage.
    pub body_end: Option<usize>,
    /// First token after `endmodule` and its optional matching label.
    pub after_last_token: Option<usize>,
    pub parameter_port_list_present: bool,
    pub port_list_present: bool,
    pub parameters: Vec<ParameterHeaderSyntax>,
    pub ports: Vec<PortHeaderSyntax>,
}

/// Parse one `module` declaration through its header semicolon.
///
/// `start` points to the `module` keyword; `end` is exclusive and normally
/// omits the tokenizer's End token. Module items after the semicolon are left
/// untouched for the body-parser stage.
pub fn parse_module_header(
    tokens: &[Token],
    start: usize,
    end: usize,
    profile: SyntaxProfile,
) -> Result<ModuleHeaderSyntax, SyntaxParseError> {
    if tokens.is_empty() || start >= end || end > tokens.len() {
        return Err(SyntaxParseError {
            location: tokens
                .get(start.min(tokens.len().saturating_sub(1)))
                .map(|token| token.location.clone())
                .unwrap_or_default(),
            message: "invalid module-header token range".to_owned(),
            kind: ParseDiagnosticKind::InvalidInput,
        });
    }
    ModuleHeaderParser {
        tokens,
        index: start,
        end,
        profile,
    }
    .parse()
}

/// Parse every module boundary and header in a tokenized source unit.
///
/// Module bodies are skipped by their `endmodule` boundary and remain in the
/// original token buffer. This stage intentionally does not claim that body
/// statements, declarations, instances, or properties have been parsed.
pub fn parse_module_headers(
    tokens: &[Token],
    profile: SyntaxProfile,
) -> Result<Vec<ModuleHeaderSyntax>, SyntaxParseError> {
    let end = tokens
        .iter()
        .position(|token| token.kind == TokenKind::End)
        .unwrap_or(tokens.len());
    let mut cursor = 0;
    let mut modules = Vec::new();
    while cursor < end {
        if tokens[cursor].text != b"module" {
            if tokens[cursor].text == b"endmodule" {
                return Err(SyntaxParseError {
                    location: tokens[cursor].location.clone(),
                    message: "endmodule has no matching module declaration".to_owned(),
                    kind: ParseDiagnosticKind::InvalidInput,
                });
            }
            cursor += 1;
            continue;
        }
        let mut module = parse_module_header(tokens, cursor, end, profile)?;
        let Some(endmodule) = (module.body_start..end).find(|index| {
            tokens[*index].kind == TokenKind::Identifier && tokens[*index].text == b"endmodule"
        }) else {
            return Err(SyntaxParseError {
                location: module.location.clone(),
                message: format!("module '{}' has no endmodule", module.name),
                kind: ParseDiagnosticKind::InvalidInput,
            });
        };
        module.body_end = Some(endmodule);
        cursor = endmodule + 1;
        if cursor < end && tokens[cursor].text == b":" {
            cursor += 1;
            if cursor >= end || tokens[cursor].kind != TokenKind::Identifier {
                let location = tokens
                    .get(cursor)
                    .map(|token| token.location.clone())
                    .unwrap_or_else(|| module.location.clone());
                return Err(SyntaxParseError {
                    location,
                    message: "expected endmodule label".to_owned(),
                    kind: ParseDiagnosticKind::InvalidInput,
                });
            }
            if tokens[cursor].text != module.name.as_bytes() {
                return Err(SyntaxParseError {
                    location: tokens[cursor].location.clone(),
                    message: format!("endmodule label does not match module '{}'", module.name),
                    kind: ParseDiagnosticKind::InvalidInput,
                });
            }
            cursor += 1;
        }
        module.after_last_token = Some(cursor);
        modules.push(module);
    }
    Ok(modules)
}

struct ModuleHeaderParser<'a> {
    tokens: &'a [Token],
    index: usize,
    end: usize,
    profile: SyntaxProfile,
}

#[derive(Clone, Debug, Eq, PartialEq)]
struct TypeSyntax {
    scalar_type: Option<ScalarType>,
    type_name: Option<String>,
    is_signed: bool,
    packed_ranges: Vec<PackedRangeSyntax>,
    has_explicit_type: bool,
}

impl ModuleHeaderParser<'_> {
    fn current(&self) -> &Token {
        self.tokens
            .get(self.index)
            .or_else(|| self.tokens.get(self.end))
            .or_else(|| self.tokens.last())
            .expect("non-empty token buffer")
    }

    fn text(&self) -> &[u8] {
        &self.current().text
    }

    fn at(&self, expected: &[u8]) -> bool {
        self.index < self.end && self.text() == expected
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
        let token = self.current();
        if self.index >= self.end || token.kind == TokenKind::End {
            "end of module header".to_owned()
        } else {
            format!("'{}'", display(&token.text))
        }
    }

    fn parse(mut self) -> Result<ModuleHeaderSyntax, SyntaxParseError> {
        let first_token = self.index;
        let module_location = self.current().location.clone();
        self.expect(b"module")?;
        if self.accept(b"automatic") || self.accept(b"static") {
            // Module lifetime does not alter the header's structural model.
        }
        let name = self.expect_identifier("module name")?;
        let mut result = ModuleHeaderSyntax {
            name: display(&name.text),
            location: module_location,
            first_token,
            body_start: 0,
            body_end: None,
            after_last_token: None,
            parameter_port_list_present: false,
            port_list_present: false,
            parameters: Vec::new(),
            ports: Vec::new(),
        };

        while self.at(b"import") {
            self.skip_import_declaration()?;
        }
        if self.accept(b"#") {
            result.parameter_port_list_present = true;
            self.expect(b"(")?;
            self.parse_parameter_port_list(&mut result.parameters)?;
            self.expect(b")")?;
        }
        if self.accept(b"(") {
            result.port_list_present = true;
            if self.at(b"input") || self.at(b"output") || self.at(b"inout") {
                self.parse_ansi_port_list(&mut result.ports)?;
            } else if !self.at(b")") {
                self.parse_non_ansi_port_list(&mut result.ports)?;
            }
            self.expect(b")")?;
        }
        self.expect(b";")?;
        result.body_start = self.index;
        Ok(result)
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

    fn parse_parameter_port_list(
        &mut self,
        output: &mut Vec<ParameterHeaderSyntax>,
    ) -> Result<(), SyntaxParseError> {
        while !self.at(b")") {
            let is_localparam = if self.accept(b"localparam") {
                true
            } else {
                self.expect(b"parameter")?;
                false
            };
            let ty = self.parse_type(false)?;
            loop {
                let name = self.expect_identifier("parameter name")?;
                let unpacked_ranges = self.parse_ranges()?;
                let initializer = if self.accept(b"=") {
                    Some(self.parse_constant_expression()?)
                } else {
                    None
                };
                output.push(ParameterHeaderSyntax {
                    name: display(&name.text),
                    location: name.location,
                    scalar_type: ty.scalar_type,
                    type_name: ty.type_name.clone(),
                    is_signed: ty.is_signed,
                    packed_ranges: ty.packed_ranges.clone(),
                    unpacked_ranges,
                    initializer,
                    is_localparam,
                });
                if !self.accept(b",") {
                    break;
                }
                if self.at(b"parameter") || self.at(b"localparam") {
                    break;
                }
            }
            if !self.at(b")") && !self.at(b"parameter") && !self.at(b"localparam") {
                return self.fail(
                    ParseDiagnosticKind::InvalidInput,
                    format!(
                        "expected another parameter declaration, found {}",
                        self.describe()
                    ),
                );
            }
            if self.at(b"parameter") || self.at(b"localparam") {
                continue;
            }
            if !self.at(b")") {
                self.expect(b",")?;
            }
        }
        Ok(())
    }

    fn parse_type(&mut self, port: bool) -> Result<TypeSyntax, SyntaxParseError> {
        let mut scalar_type = None;
        let mut type_name = None;
        let mut is_signed = false;
        let mut has_explicit_type = false;

        if self.accept(b"logic") {
            scalar_type = Some(ScalarType::Logic);
            has_explicit_type = true;
        } else if self.accept(b"bit") {
            scalar_type = Some(ScalarType::Bit);
            has_explicit_type = true;
        } else if self.at(b"int") || self.at(b"integer") {
            if port {
                return self.fail(
                    ParseDiagnosticKind::Unsupported,
                    "integer port types are outside the selected Q3AFORMAL profile",
                );
            }
            self.index += 1;
            scalar_type = Some(ScalarType::Integer);
            is_signed = true;
            has_explicit_type = true;
        } else if self.at(b"type") {
            return self.fail(
                ParseDiagnosticKind::Unsupported,
                "type parameters are outside the selected Q3AFORMAL profile",
            );
        } else if self.at(b"enum") || self.at(b"struct") || self.at(b"union") || self.at(b"typedef")
        {
            return self.fail(
                ParseDiagnosticKind::Unsupported,
                format!(
                    "{} type syntax is not yet parsed in Rust module headers",
                    self.describe()
                ),
            );
        } else if self.current().kind == TokenKind::Identifier && self.looks_like_user_type() {
            type_name = Some(self.parse_scoped_type_name()?);
            has_explicit_type = true;
        } else if port {
            scalar_type = Some(ScalarType::Logic);
        }

        if self.accept(b"signed") {
            is_signed = true;
        } else if self.accept(b"unsigned") {
            is_signed = false;
        }
        let packed_ranges = self.parse_ranges()?;
        Ok(TypeSyntax {
            scalar_type,
            type_name,
            is_signed,
            packed_ranges,
            has_explicit_type,
        })
    }

    fn looks_like_user_type(&self) -> bool {
        let next = self
            .tokens
            .get(self.index + 1)
            .map(|token| token.text.as_slice());
        matches!(next, Some(b"::"))
            || next.is_some_and(|text| {
                self.tokens
                    .get(self.index + 1)
                    .is_some_and(|token| token.kind == TokenKind::Identifier)
                    && text != b"signed"
                    && text != b"unsigned"
            })
    }

    fn parse_scoped_type_name(&mut self) -> Result<String, SyntaxParseError> {
        let mut name = display(&self.expect_identifier("type name")?.text);
        while self.accept(b"::") {
            let member = self.expect_identifier("scoped type name")?;
            name.push_str("::");
            name.push_str(&display(&member.text));
        }
        Ok(name)
    }

    fn parse_ansi_port_list(
        &mut self,
        output: &mut Vec<PortHeaderSyntax>,
    ) -> Result<(), SyntaxParseError> {
        while !self.at(b")") {
            let direction_token = self.advance();
            let direction = match direction_token.text.as_slice() {
                b"input" => PortDirection::Input,
                b"output" => PortDirection::Output,
                b"inout" if self.profile == SyntaxProfile::EventMaskSynthesisDevelopment => {
                    PortDirection::Inout
                }
                b"inout" => {
                    return self.fail(
                        ParseDiagnosticKind::Unsupported,
                        "inout ports are outside the selected syntax profile",
                    );
                }
                _ => {
                    return self.fail(
                        ParseDiagnosticKind::InvalidInput,
                        "expected input, output, or inout port direction",
                    );
                }
            };
            let is_wire = self.accept(b"wire");
            let is_reg = !is_wire && self.accept(b"reg");
            let ty = self.parse_type(true)?;
            loop {
                let port = self.expect_identifier("port name")?;
                let unpacked_ranges = self.parse_ranges()?;
                if direction == PortDirection::Inout
                    && (is_reg
                        || ty.scalar_type != Some(ScalarType::Logic)
                        || ty.type_name.is_some()
                        || ty.packed_ranges.len() > 1
                        || !unpacked_ranges.is_empty())
                {
                    return self.fail(
                        ParseDiagnosticKind::Unsupported,
                        "inout ports require a one-dimensional packed logic type",
                    );
                }
                let default_value = if self.accept(b"=") {
                    if direction != PortDirection::Input {
                        return self.fail(
                            ParseDiagnosticKind::Unsupported,
                            "port defaults are supported only on input ports",
                        );
                    }
                    Some(self.parse_constant_expression()?)
                } else {
                    None
                };
                output.push(PortHeaderSyntax {
                    name: display(&port.text),
                    location: port.location,
                    direction: Some(direction),
                    storage: Some(if is_wire {
                        PortStorageSyntax::Wire
                    } else if is_reg {
                        PortStorageSyntax::Reg
                    } else {
                        PortStorageSyntax::Implicit
                    }),
                    is_net: Some(
                        is_wire
                            || direction == PortDirection::Inout
                            || (!is_reg && !ty.has_explicit_type),
                    ),
                    scalar_type: ty.scalar_type,
                    type_name: ty.type_name.clone(),
                    is_signed: ty.is_signed,
                    packed_ranges: ty.packed_ranges.clone(),
                    unpacked_ranges,
                    default_value,
                });
                if !self.accept(b",") {
                    break;
                }
                if self.at(b"input") || self.at(b"output") || self.at(b"inout") {
                    break;
                }
            }
        }
        Ok(())
    }

    fn parse_non_ansi_port_list(
        &mut self,
        output: &mut Vec<PortHeaderSyntax>,
    ) -> Result<(), SyntaxParseError> {
        loop {
            let port = self.expect_identifier("non-ANSI port name")?;
            if matches!(port.text.as_slice(), b"input" | b"output" | b"inout") {
                return self.fail(
                    ParseDiagnosticKind::InvalidInput,
                    "non-ANSI header must list unqualified port names",
                );
            }
            output.push(PortHeaderSyntax {
                name: display(&port.text),
                location: port.location,
                direction: None,
                storage: None,
                is_net: None,
                scalar_type: None,
                type_name: None,
                is_signed: false,
                packed_ranges: Vec::new(),
                unpacked_ranges: Vec::new(),
                default_value: None,
            });
            if !self.accept(b",") {
                break;
            }
        }
        Ok(())
    }

    fn parse_ranges(&mut self) -> Result<Vec<PackedRangeSyntax>, SyntaxParseError> {
        let mut ranges = Vec::new();
        while self.accept(b"[") {
            let left = self.parse_constant_expression()?;
            self.expect(b":")?;
            let right = self.parse_constant_expression()?;
            self.expect(b"]")?;
            ranges.push(PackedRangeSyntax { left, right });
            if ranges.len() > 32 {
                return self.fail(
                    ParseDiagnosticKind::Unsupported,
                    "more than 32 packed or unpacked dimensions are outside the parser limits",
                );
            }
        }
        Ok(ranges)
    }

    fn parse_constant_expression(&mut self) -> Result<ExpressionSpan, SyntaxParseError> {
        let mut index = self.index;
        let expression = parse_expression(
            self.tokens,
            &mut index,
            self.end,
            self.profile,
            ExpressionContext {
                constant_expression: true,
                ..ExpressionContext::default()
            },
        )?;
        self.index = index;
        Ok(expression)
    }
}

fn display(text: &[u8]) -> String {
    String::from_utf8_lossy(text).into_owned()
}

#[cfg(test)]
mod tests {
    use super::{ModuleHeaderSyntax, PortDirection, ScalarType, parse_module_header};
    use crate::{ParseDiagnosticKind, SyntaxProfile, TokenKind, parse_module_headers, tokenize};

    fn header(source: &str, profile: SyntaxProfile) -> (Vec<crate::Token>, ModuleHeaderSyntax) {
        let tokens = tokenize(source.as_bytes(), "header.sv").unwrap();
        let end = tokens.len() - 1;
        let start = tokens
            .iter()
            .position(|token| token.text == b"module")
            .unwrap();
        let parsed = parse_module_header(&tokens, start, end, profile).unwrap();
        (tokens, parsed)
    }

    #[test]
    fn parses_parameter_groups_ansi_ports_and_body_boundary() {
        let (tokens, parsed) = header(
            "module fifo #(parameter int WIDTH = 8, DEPTH = 4, localparam logic [1:0] MODE = 2) (input logic clk, rst_n, input logic [WIDTH-1:0] wdata, output logic [WIDTH-1:0] rdata, output logic valid); logic body; endmodule",
            SyntaxProfile::Released,
        );
        assert_eq!(parsed.name, "fifo");
        assert!(parsed.parameter_port_list_present);
        assert!(parsed.port_list_present);
        assert_eq!(parsed.parameters.len(), 3);
        assert_eq!(parsed.parameters[0].scalar_type, Some(ScalarType::Integer));
        let depth_default = parsed.parameters[1].initializer.unwrap();
        assert_eq!(tokens[depth_default.first_token].text, b"4");
        assert!(parsed.parameters[2].is_localparam);
        assert_eq!(parsed.parameters[2].packed_ranges.len(), 1);
        assert_eq!(parsed.ports.len(), 5);
        assert_eq!(parsed.ports[2].direction, Some(PortDirection::Input));
        assert_eq!(parsed.ports[2].packed_ranges.len(), 1);
        assert_eq!(tokens[parsed.body_start].text, b"logic");
    }

    #[test]
    fn retains_non_ansi_port_names_for_later_body_resolution() {
        let (_, parsed) = header(
            "module legacy(clk, data); input clk; output [7:0] data; endmodule",
            SyntaxProfile::Released,
        );
        assert_eq!(parsed.ports.len(), 2);
        assert_eq!(parsed.ports[0].name, "clk");
        assert_eq!(parsed.ports[0].direction, None);
        assert_eq!(parsed.ports[1].name, "data");
    }

    #[test]
    fn parses_scoped_alias_types_and_default_input_expressions() {
        let (_, parsed) = header(
            "module typed #(parameter cfg_pkg::mode_t DEFAULT_MODE = cfg_pkg::IDLE) (input cfg_pkg::word_t data = 4, output logic ready);",
            SyntaxProfile::Released,
        );
        assert_eq!(
            parsed.parameters[0].type_name.as_deref(),
            Some("cfg_pkg::mode_t")
        );
        assert_eq!(
            parsed.ports[0].type_name.as_deref(),
            Some("cfg_pkg::word_t")
        );
        assert!(parsed.ports[0].default_value.is_some());
    }

    #[test]
    fn parses_package_imports_and_profile_approved_inout_ports() {
        let (_, imported) = header(
            "module imported import cfg_pkg::mode_t, cfg_pkg::*; #(parameter int W=8) (input logic clk);",
            SyntaxProfile::Released,
        );
        assert_eq!(imported.name, "imported");
        let (_, pins) = header(
            "module pins (inout logic pad);",
            SyntaxProfile::EventMaskSynthesisDevelopment,
        );
        assert_eq!(pins.ports[0].direction, Some(PortDirection::Inout));

        let tokens = tokenize(b"module pins (inout reg logic pad);", "header.sv").unwrap();
        let error = parse_module_header(
            &tokens,
            0,
            tokens.len() - 1,
            SyntaxProfile::EventMaskSynthesisDevelopment,
        )
        .unwrap_err();
        assert_eq!(error.kind, ParseDiagnosticKind::Unsupported);
    }

    #[test]
    fn preserves_ansi_port_storage_and_implicit_net_rules() {
        let (_, parsed) = header(
            "module storage (input clk, input logic ready, output reg logic q, output wire logic done);",
            SyntaxProfile::Released,
        );
        assert_eq!(parsed.ports[0].is_net, Some(true));
        assert_eq!(parsed.ports[1].is_net, Some(false));
        assert_eq!(parsed.ports[2].storage, Some(super::PortStorageSyntax::Reg));
        assert_eq!(parsed.ports[2].is_net, Some(false));
        assert_eq!(
            parsed.ports[3].storage,
            Some(super::PortStorageSyntax::Wire)
        );
        assert_eq!(parsed.ports[3].is_net, Some(true));
    }

    #[test]
    fn profile_gates_inout_and_unsupported_aggregate_types() {
        let tokens = tokenize(b"module pins (inout logic pad);", "header.sv").unwrap();
        let err =
            parse_module_header(&tokens, 0, tokens.len() - 1, SyntaxProfile::Released).unwrap_err();
        assert_eq!(err.kind, ParseDiagnosticKind::Unsupported);

        let tokens = tokenize(b"module typed #(parameter type T=logic) ();", "header.sv").unwrap();
        let err =
            parse_module_header(&tokens, 0, tokens.len() - 1, SyntaxProfile::Released).unwrap_err();
        assert_eq!(err.kind, ParseDiagnosticKind::Unsupported);

        let tokens = tokenize(b"module int_port (input int data);", "header.sv").unwrap();
        let err =
            parse_module_header(&tokens, 0, tokens.len() - 1, SyntaxProfile::Released).unwrap_err();
        assert_eq!(err.kind, ParseDiagnosticKind::Unsupported);

        let tokens = tokenize(
            b"module packed_t (input struct packed {logic a;} data);",
            "header.sv",
        )
        .unwrap();
        let err =
            parse_module_header(&tokens, 0, tokens.len() - 1, SyntaxProfile::Released).unwrap_err();
        assert_eq!(err.kind, ParseDiagnosticKind::Unsupported);
    }

    #[test]
    fn malformed_header_is_invalid_and_expression_span_keeps_global_indices() {
        let source =
            "module calc #(parameter int W = 2+3) (input logic [W-1:0] a, output logic y);";
        let tokens = tokenize(source.as_bytes(), "header.sv").unwrap();
        let parsed =
            parse_module_header(&tokens, 0, tokens.len() - 1, SyntaxProfile::Released).unwrap();
        let range = &parsed.ports[0].packed_ranges[0];
        assert_eq!(tokens[range.left.first_token].text, b"W");
        assert_eq!(tokens[range.right.first_token].text, b"0");

        let bad = tokenize(
            b"module broken #(parameter int W=8 (input logic a);",
            "header.sv",
        )
        .unwrap();
        let err = parse_module_header(&bad, 0, bad.len() - 1, SyntaxProfile::Released).unwrap_err();
        assert_eq!(err.kind, ParseDiagnosticKind::InvalidInput);
    }

    #[test]
    fn default_values_are_only_allowed_for_input_ports() {
        let tokens = tokenize(b"module bad (output logic y = 1'b0);", "header.sv").unwrap();
        let err =
            parse_module_header(&tokens, 0, tokens.len() - 1, SyntaxProfile::Released).unwrap_err();
        assert_eq!(err.kind, ParseDiagnosticKind::Unsupported);
        assert_ne!(tokens[0].kind, TokenKind::End);
    }

    #[test]
    fn parses_module_headers_and_boundaries_from_hierarchy_corpus_rtl() {
        let source = include_str!(
            "../../../q3aformal/prototype/corpus/source-model-vectors/hierarchy_vectors.sv"
        );
        let tokens = tokenize(source.as_bytes(), "hierarchy_vectors.sv").unwrap();
        let modules = parse_module_headers(&tokens, SyntaxProfile::Released).unwrap();
        assert_eq!(
            modules
                .iter()
                .map(|module| module.name.as_str())
                .collect::<Vec<_>>(),
            [
                "hierarchy_leaf",
                "hierarchy_top",
                "hierarchy_positional_top"
            ]
        );
        assert_eq!(modules[0].ports.len(), 3);
        assert_eq!(modules[0].ports[0].name, "a");
        assert_eq!(modules[0].ports[0].direction, Some(PortDirection::Input));
        assert_eq!(modules[0].ports[0].packed_ranges.len(), 1);
        let body_end = modules[0].body_end.unwrap();
        assert!(modules[0].body_start < body_end);
        assert!(modules[0].after_last_token.unwrap() > body_end);
        assert_eq!(tokens[modules[1].body_start].text, b"hierarchy_leaf");
    }

    #[test]
    fn parses_parameterized_hierarchy_corpus_headers_like_cpp_frontend() {
        let source = include_str!(
            "../../../q3aformal/prototype/corpus/source-model-vectors/parameterized_hierarchy_vectors.sv"
        );
        let tokens = tokenize(source.as_bytes(), "parameterized_hierarchy_vectors.sv").unwrap();
        let modules = parse_module_headers(&tokens, SyntaxProfile::Released).unwrap();
        assert_eq!(modules.len(), 5);
        assert_eq!(modules[0].name, "parameterized_hierarchy_leaf");
        assert_eq!(modules[0].parameters[0].name, "WIDTH");
        assert_eq!(
            modules[0].parameters[0].scalar_type,
            Some(ScalarType::Integer)
        );
        assert_eq!(modules[0].ports[0].name, "data_in");
        assert_eq!(modules[0].ports[0].packed_ranges.len(), 1);
        assert_eq!(modules[2].name, "parameterized_hierarchy_top");
        assert_eq!(modules[4].name, "parameterized_hierarchy_default_top");
        assert!(!modules[4].parameter_port_list_present);
    }

    #[test]
    fn module_scan_rejects_unmatched_and_mismatched_end_labels() {
        let unmatched = tokenize(b"endmodule", "header.sv").unwrap();
        assert_eq!(
            parse_module_headers(&unmatched, SyntaxProfile::Released)
                .unwrap_err()
                .kind,
            ParseDiagnosticKind::InvalidInput
        );

        let mismatched = tokenize(b"module a(); endmodule: b", "header.sv").unwrap();
        let error = parse_module_headers(&mismatched, SyntaxProfile::Released).unwrap_err();
        assert_eq!(error.kind, ParseDiagnosticKind::InvalidInput);
        assert!(error.message.contains("does not match"));
    }
}
