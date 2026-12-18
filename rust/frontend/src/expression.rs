//! Expression grammar port for the synthesizable RTL subset.
//!
//! The parser returns token spans because later Rust frontend stages will attach
//! type and source-model information without copying token text.

use crate::{Token, TokenKind};
use q3aformal_model::SourceLocation;
use std::fmt;

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum DiagnosticKind {
    InvalidInput,
    Unsupported,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum SyntaxProfile {
    Released,
    ExpandedReleased,
    SampledValueDevelopment,
    FourStateDevelopment,
    EventMaskDevelopment,
    EventMaskSynthesisDevelopment,
}

#[derive(Clone, Copy, Debug, Default, Eq, PartialEq)]
pub struct ExpressionContext {
    pub in_sva: bool,
    pub constant_expression: bool,
    pub allow_case_equality: bool,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct ExpressionSpan {
    pub first_token: usize,
    pub after_last_token: usize,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct ParseError {
    pub location: SourceLocation,
    pub message: String,
    pub kind: DiagnosticKind,
}

impl fmt::Display for ParseError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(
            f,
            "{}:{}:{}: {}",
            self.location.file, self.location.line, self.location.column, self.message
        )
    }
}

impl std::error::Error for ParseError {}

/// Parses one RTL expression and advances `index` only when parsing succeeds.
/// `end` is exclusive and normally points at the enclosing delimiter.
pub fn parse_expression(
    tokens: &[Token],
    index: &mut usize,
    end: usize,
    profile: SyntaxProfile,
    context: ExpressionContext,
) -> Result<ExpressionSpan, ParseError> {
    if tokens.is_empty() || end > tokens.len() || *index > end {
        return Err(ParseError {
            location: tokens
                .get(tokens.len().saturating_sub(1))
                .map(|token| token.location.clone())
                .unwrap_or_default(),
            message: "invalid expression token range".to_owned(),
            kind: DiagnosticKind::InvalidInput,
        });
    }
    let first = *index;
    let mut parser = Parser {
        tokens,
        index: first,
        end,
        profile,
        context,
    };
    parser.parse_expr(0)?;
    let span = ExpressionSpan {
        first_token: first,
        after_last_token: parser.index,
    };
    *index = parser.index;
    Ok(span)
}

struct Parser<'a> {
    tokens: &'a [Token],
    index: usize,
    end: usize,
    profile: SyntaxProfile,
    context: ExpressionContext,
}

impl Parser<'_> {
    fn current(&self) -> &Token {
        self.tokens
            .get(self.index)
            .or_else(|| self.tokens.get(self.end))
            .or_else(|| self.tokens.last())
            .expect("tokenizer always emits an end token")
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

    fn expect(&mut self, text: &[u8]) -> Result<(), ParseError> {
        if self.accept(text) {
            Ok(())
        } else {
            self.fail(
                DiagnosticKind::InvalidInput,
                format!(
                    "expected '{}', found {}",
                    display(text),
                    self.describe_current()
                ),
            )
        }
    }

    fn expect_identifier(&mut self, description: &str) -> Result<(), ParseError> {
        if self.index < self.end && self.current().kind == TokenKind::Identifier {
            self.index += 1;
            Ok(())
        } else {
            self.fail(
                DiagnosticKind::InvalidInput,
                format!("expected {description}, found {}", self.describe_current()),
            )
        }
    }

    fn fail<T>(&self, kind: DiagnosticKind, message: impl Into<String>) -> Result<T, ParseError> {
        Err(ParseError {
            location: self.current().location.clone(),
            message: message.into(),
            kind,
        })
    }

    fn describe_current(&self) -> String {
        let token = self.current();
        if token.kind == TokenKind::End || self.index >= self.end {
            "end of expression".to_owned()
        } else {
            format!("'{}'", display(&token.text))
        }
    }

    fn parse_expr(&mut self, minimum: i32) -> Result<(), ParseError> {
        self.parse_unary()?;
        loop {
            // `end` is exclusive. The fallback token returned by `current`
            // exists only to produce useful diagnostics at a boundary and
            // must never be interpreted as an operator in this expression.
            if self.index >= self.end {
                break;
            }
            let op = self.current().text.as_slice();
            if self.unsupported_binary(op) {
                return self.fail(
                    DiagnosticKind::Unsupported,
                    format!(
                        "operator '{}' is outside the selected RTL expression profile",
                        display(op)
                    ),
                );
            }
            let precedence = precedence(op);
            if precedence < minimum {
                break;
            }
            if op == b"inside" {
                self.index += 1;
                self.parse_membership()?;
                continue;
            }
            self.index += 1;
            self.parse_expr(precedence + 1)?;
        }
        if minimum == 0 && self.accept(b"?") {
            self.parse_expr(0)?;
            self.expect(b":")?;
            self.parse_expr(0)?;
        }
        Ok(())
    }

    fn unsupported_binary(&self, op: &[u8]) -> bool {
        if !matches!(
            op,
            b"*" | b"/" | b"%" | b"**" | b"<<<" | b">>>" | b"===" | b"!==" | b"==?" | b"!=?"
        ) {
            return false;
        }
        if self.context.constant_expression && matches!(op, b"*" | b"/" | b"%") {
            return false;
        }
        if self.context.constant_expression
            && op == b"**"
            && matches!(
                self.profile,
                SyntaxProfile::FourStateDevelopment | SyntaxProfile::EventMaskSynthesisDevelopment
            )
        {
            return false;
        }
        if self.context.allow_case_equality && matches!(op, b"===" | b"!==") {
            return false;
        }
        match self.profile {
            SyntaxProfile::ExpandedReleased => matches!(op, b"==?" | b"!=?"),
            SyntaxProfile::FourStateDevelopment => false,
            SyntaxProfile::EventMaskSynthesisDevelopment => {
                !matches!(op, b"*" | b"/" | b"%" | b"<<<" | b">>>")
            }
            SyntaxProfile::SampledValueDevelopment | SyntaxProfile::EventMaskDevelopment => true,
            SyntaxProfile::Released => true,
        }
    }

    fn parse_unary(&mut self) -> Result<(), ParseError> {
        let op = self.current().text.as_slice();
        if matches!(op, b"+" | b"-" | b"!" | b"~") {
            self.index += 1;
            return self.parse_unary();
        }
        if matches!(op, b"&" | b"|" | b"^" | b"~&" | b"~|" | b"~^" | b"^~") {
            let enabled = matches!(
                self.profile,
                SyntaxProfile::ExpandedReleased
                    | SyntaxProfile::FourStateDevelopment
                    | SyntaxProfile::EventMaskDevelopment
                    | SyntaxProfile::EventMaskSynthesisDevelopment
            );
            if !enabled || matches!(op, b"~^" | b"^~") {
                return self.fail(
                    DiagnosticKind::Unsupported,
                    if matches!(op, b"~^" | b"^~") {
                        "reduction XNOR is outside the supported unary operator subset".to_owned()
                    } else {
                        format!(
                            "reduction operator '{}' is outside the selected RTL profile",
                            display(op)
                        )
                    },
                );
            }
            self.index += 1;
            return self.parse_unary();
        }
        self.parse_primary()
    }

    fn parse_primary(&mut self) -> Result<(), ParseError> {
        if self.index >= self.end {
            return self.fail(
                DiagnosticKind::InvalidInput,
                "expected an expression operand",
            );
        }
        let token = self.current().clone();
        if token.kind == TokenKind::Number {
            self.index += 1;
            if self.at(b"'")
                && self
                    .tokens
                    .get(self.index + 1)
                    .is_some_and(|next| next.text == b"(")
            {
                if self.profile != SyntaxProfile::ExpandedReleased {
                    return self.fail(
                        DiagnosticKind::Unsupported,
                        "sized casts require the expanded RTL profile",
                    );
                }
                self.index += 1;
                self.expect(b"(")?;
                self.parse_expr(0)?;
                self.expect(b")")?;
            }
            return Ok(());
        }
        if token.kind == TokenKind::String {
            if !matches!(
                self.profile,
                SyntaxProfile::FourStateDevelopment | SyntaxProfile::EventMaskSynthesisDevelopment
            ) {
                return self.fail(
                    DiagnosticKind::Unsupported,
                    "string literals are outside this RTL profile",
                );
            }
            self.index += 1;
            return Ok(());
        }
        if token.kind == TokenKind::Identifier {
            if token.text.first() == Some(&b'$') {
                self.parse_system_function()?;
                if self.at(b"'")
                    && self
                        .tokens
                        .get(self.index + 1)
                        .is_some_and(|next| next.text == b"(")
                {
                    if self.profile != SyntaxProfile::ExpandedReleased {
                        return self.fail(
                            DiagnosticKind::Unsupported,
                            "sized casts require the expanded RTL profile",
                        );
                    }
                    self.index += 1;
                    self.expect(b"(")?;
                    self.parse_expr(0)?;
                    self.expect(b")")?;
                }
                return Ok(());
            }
            self.index += 1;
            if self.accept(b"::") {
                self.expect_identifier("package member")?;
            }
            if self.at(b"'")
                && self
                    .tokens
                    .get(self.index + 1)
                    .is_some_and(|next| next.text == b"(")
            {
                return self.fail(
                    DiagnosticKind::Unsupported,
                    "type casts are outside the selected RTL expression profile",
                );
            }
            if self.at(b"(") {
                return self.fail(
                    DiagnosticKind::Unsupported,
                    format!(
                        "function call '{}' is outside the selected RTL expression profile",
                        display(&token.text)
                    ),
                );
            }
            return self.parse_selectors();
        }
        if self.accept(b"(") {
            self.parse_expr(0)?;
            self.expect(b")")?;
            return Ok(());
        }
        if self.accept(b"{") {
            self.parse_concatenation()?;
            return Ok(());
        }
        self.fail(
            DiagnosticKind::InvalidInput,
            format!(
                "expected an expression operand, found {}",
                self.describe_current()
            ),
        )
    }

    fn parse_system_function(&mut self) -> Result<(), ParseError> {
        let function = self.advance();
        let name = function.text.as_slice();
        let fixed = matches!(name, b"$clog2" | b"$bits" | b"$signed" | b"$unsigned");
        let past = name == b"$past" && self.context.in_sva;
        let sampled = self.context.in_sva
            && matches!(
                self.profile,
                SyntaxProfile::SampledValueDevelopment
                    | SyntaxProfile::FourStateDevelopment
                    | SyntaxProfile::EventMaskSynthesisDevelopment
            )
            && matches!(
                name,
                b"$rose" | b"$fell" | b"$stable" | b"$changed" | b"$onehot" | b"$onehot0"
            );
        if !fixed && !past && !sampled {
            return self.fail(
                DiagnosticKind::Unsupported,
                format!("unsupported system function {}", display(name)),
            );
        }
        self.expect(b"(")?;
        self.parse_expr(0)?;
        if self.accept(b",") {
            if past {
                let previous = self.context.constant_expression;
                self.context.constant_expression = true;
                self.parse_expr(0)?;
                self.context.constant_expression = previous;
                if self.at(b",") {
                    return self.fail(
                        DiagnosticKind::Unsupported,
                        "$past gating and alternate clocks are outside the finite SVA profile",
                    );
                }
            } else {
                return self.fail(
                    DiagnosticKind::Unsupported,
                    format!("{} requires exactly one argument", display(name)),
                );
            }
        }
        self.expect(b")")
    }

    fn parse_selectors(&mut self) -> Result<(), ParseError> {
        loop {
            if self.accept(b".") {
                self.expect_identifier("packed struct field")?;
            } else if self.accept(b"[") {
                self.parse_expr(0)?;
                if self.accept(b":") {
                    self.parse_expr(0)?;
                }
                self.expect(b"]")?;
            } else {
                break;
            }
        }
        Ok(())
    }

    fn parse_concatenation(&mut self) -> Result<(), ParseError> {
        if self.at(b"}") {
            return self.fail(
                DiagnosticKind::InvalidInput,
                "empty concatenation is not valid",
            );
        }
        self.parse_expr(0)?;
        if self.accept(b"{") {
            self.parse_expr(0)?;
            while self.accept(b",") {
                self.parse_expr(0)?;
            }
            self.expect(b"}")?;
            return self.expect(b"}");
        }
        while self.accept(b",") {
            self.parse_expr(0)?;
        }
        self.expect(b"}")
    }

    fn parse_membership(&mut self) -> Result<(), ParseError> {
        if !matches!(
            self.profile,
            SyntaxProfile::FourStateDevelopment | SyntaxProfile::EventMaskSynthesisDevelopment
        ) {
            return self.fail(
                DiagnosticKind::Unsupported,
                "inside requires a development syntax profile",
            );
        }
        self.expect(b"{")?;
        loop {
            if self.accept(b"[") {
                self.parse_expr(0)?;
                self.expect(b":")?;
                self.parse_expr(0)?;
                self.expect(b"]")?;
            } else {
                self.parse_expr(0)?;
            }
            if !self.accept(b",") {
                break;
            }
        }
        self.expect(b"}")
    }
}

fn precedence(op: &[u8]) -> i32 {
    match op {
        b"||" => 1,
        b"&&" => 2,
        b"|" => 3,
        b"^" | b"~^" | b"^~" => 4,
        b"&" => 5,
        b"==" | b"!=" | b"===" | b"!==" | b"==?" | b"!=?" => 6,
        b"<" | b"<=" | b">" | b">=" | b"inside" => 7,
        b"<<" | b">>" | b"<<<" | b">>>" => 8,
        b"+" | b"-" => 9,
        b"*" | b"/" | b"%" => 10,
        b"**" => 11,
        _ => -1,
    }
}

fn display(bytes: &[u8]) -> String {
    String::from_utf8_lossy(bytes).into_owned()
}

#[cfg(test)]
mod tests {
    use super::{DiagnosticKind, SyntaxProfile, parse_expression};
    use crate::{TokenKind, tokenize};

    fn parse(text: &str, profile: SyntaxProfile) -> Result<(usize, usize), super::ParseError> {
        let tokens = tokenize(text.as_bytes(), "expr.sv").unwrap();
        let end = tokens.len() - 1;
        let mut index = 0;
        let span = parse_expression(
            &tokens,
            &mut index,
            end,
            profile,
            super::ExpressionContext::default(),
        )?;
        Ok((span.after_last_token, index))
    }

    #[test]
    fn precedence_and_nested_selectors_consume_only_the_expression() {
        let tokens = tokenize(b"a + b * c[3:0] == (d | e);", "expr.sv").unwrap();
        let mut index = 0;
        let span = parse_expression(
            &tokens,
            &mut index,
            tokens.len() - 1,
            SyntaxProfile::ExpandedReleased,
            super::ExpressionContext::default(),
        )
        .unwrap();
        assert_eq!(span.first_token, 0);
        assert_eq!(span.after_last_token, index);
        assert_eq!(tokens[index].text, b";");
    }

    #[test]
    fn bounded_expression_does_not_consume_the_operator_at_its_end() {
        let tokens = tokenize(b"q <= d;", "bounded.sv").unwrap();
        let mut index = 0;
        let expression = parse_expression(
            &tokens,
            &mut index,
            1,
            SyntaxProfile::Released,
            super::ExpressionContext::default(),
        )
        .unwrap();
        assert_eq!(expression.first_token, 0);
        assert_eq!(expression.after_last_token, 1);
        assert_eq!(index, 1);
        assert_eq!(tokens[index].text, b"<=");
    }

    #[test]
    fn profile_rejection_is_distinct_from_malformed_syntax() {
        let error = parse("a * b", SyntaxProfile::Released).unwrap_err();
        assert_eq!(error.kind, DiagnosticKind::Unsupported);
        assert!(parse("a * b", SyntaxProfile::ExpandedReleased).is_ok());
        let tokens = tokenize(b"A * 2", "expr.sv").unwrap();
        let mut index = 0;
        assert!(
            parse_expression(
                &tokens,
                &mut index,
                tokens.len() - 1,
                SyntaxProfile::Released,
                super::ExpressionContext {
                    in_sva: false,
                    constant_expression: true,
                    allow_case_equality: false,
                },
            )
            .is_ok()
        );
        let error = parse("(a + b", SyntaxProfile::Released).unwrap_err();
        assert_eq!(error.kind, DiagnosticKind::InvalidInput);
    }

    #[test]
    fn concatenation_replication_functions_and_inside_sets_parse() {
        for expr in [
            "{a,b,c}",
            "{2{a,b}}",
            "$clog2(WIDTH)",
            "addr inside {0, [4:7]}",
        ] {
            let profile = if expr.contains("inside") {
                SyntaxProfile::FourStateDevelopment
            } else {
                SyntaxProfile::Released
            };
            assert!(parse(expr, profile).is_ok(), "{expr}");
        }
        let string = tokenize(b"\"x\"", "expr.sv").unwrap();
        assert_eq!(string[0].kind, TokenKind::String);
        let error = parse("a inside {0,1}", SyntaxProfile::Released).unwrap_err();
        assert_eq!(error.kind, DiagnosticKind::Unsupported);
    }

    #[test]
    fn sampled_history_requires_sva_context_and_rejects_gated_past() {
        let tokens = tokenize(b"$past(q)", "expr.sv").unwrap();
        let mut index = 0;
        let error = parse_expression(
            &tokens,
            &mut index,
            tokens.len() - 1,
            SyntaxProfile::SampledValueDevelopment,
            super::ExpressionContext::default(),
        )
        .unwrap_err();
        assert_eq!(error.kind, DiagnosticKind::Unsupported);
        let tokens = tokenize(b"$past(q, 1, enable)", "expr.sv").unwrap();
        let mut index = 0;
        let error = parse_expression(
            &tokens,
            &mut index,
            tokens.len() - 1,
            SyntaxProfile::SampledValueDevelopment,
            super::ExpressionContext {
                in_sva: true,
                constant_expression: false,
                allow_case_equality: false,
            },
        )
        .unwrap_err();
        assert!(error.message.contains("gating and alternate clocks"));
    }

    #[test]
    fn profiles_keep_arithmetic_case_equality_and_sampled_function_boundaries() {
        assert!(parse("a * b", SyntaxProfile::EventMaskSynthesisDevelopment).is_ok());
        assert!(parse("a * b", SyntaxProfile::EventMaskDevelopment).is_err());
        assert!(parse("a ==? b", SyntaxProfile::ExpandedReleased).is_err());
        assert!(parse("a ==? b", SyntaxProfile::FourStateDevelopment).is_ok());
        assert!(parse("$rose(req)", SyntaxProfile::EventMaskDevelopment).is_err());

        for expr in ["user_function(a)", "4'(a)", "logic'(a)"] {
            let error = parse(expr, SyntaxProfile::Released).unwrap_err();
            assert_eq!(error.kind, DiagnosticKind::Unsupported, "{expr}");
        }

        let tokens = tokenize(b"a === b", "expr.sv").unwrap();
        let mut index = 0;
        let context = super::ExpressionContext {
            allow_case_equality: true,
            ..Default::default()
        };
        assert!(
            parse_expression(
                &tokens,
                &mut index,
                tokens.len() - 1,
                SyntaxProfile::Released,
                context,
            )
            .is_ok()
        );

        let tokens = tokenize(b"$rose(req)", "expr.sv").unwrap();
        let mut index = 0;
        assert!(
            parse_expression(
                &tokens,
                &mut index,
                tokens.len() - 1,
                SyntaxProfile::SampledValueDevelopment,
                super::ExpressionContext {
                    in_sva: true,
                    ..Default::default()
                },
            )
            .is_ok()
        );
    }
}
