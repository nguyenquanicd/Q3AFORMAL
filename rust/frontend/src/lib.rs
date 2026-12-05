//! Source-grounded SystemVerilog frontend port.

use q3aformal_model::SourceLocation;
use std::fmt;

pub mod expression;
pub mod module_body;
pub mod module_header;
pub mod preprocessor;
pub mod procedural;

pub use expression::{
    DiagnosticKind as ParseDiagnosticKind, ExpressionContext, ExpressionSpan,
    ParseError as SyntaxParseError, SyntaxProfile, parse_expression,
};
pub use module_body::{
    ContinuousAssignmentSyntax, EnumMemberSyntax, InstanceSyntax, ModuleBodySyntax,
    PackedFieldSyntax, PackedTypeSyntax, ParameterOverrideSyntax, ParsedModuleSyntax,
    PortConnectionSyntax, PropertyKindSyntax, PropertySyntax, SignalStorageSyntax, SignalSyntax,
    TypeAliasSyntax, parse_module_bodies,
};
pub use module_header::{
    ModuleHeaderSyntax, PackedRangeSyntax, ParameterHeaderSyntax, PortDirection, PortHeaderSyntax,
    PortStorageSyntax, ScalarType, parse_module_header, parse_module_headers,
};
pub use preprocessor::{
    DiagnosticKind as PreprocessDiagnosticKind, Include, MacroExpansion, MacroExpansionStep,
    MacroUse, PreprocessError, PreprocessedUnit, Preprocessor,
};
pub use procedural::{
    AsyncResetSyntax, CaseItemSyntax, CaseKindSyntax, LocalSignalSyntax, LoopUpdateSyntax,
    ProcessKindSyntax, ProcessSyntax, StatementSyntax,
};

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum TokenKind {
    Identifier,
    Number,
    String,
    MacroQuoted,
    Symbol,
    End,
}

impl TokenKind {
    pub const fn name(self) -> &'static str {
        match self {
            Self::Identifier => "identifier",
            Self::Number => "number",
            Self::String => "string",
            Self::MacroQuoted => "macro-quoted",
            Self::Symbol => "symbol",
            Self::End => "end",
        }
    }
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct Token {
    pub kind: TokenKind,
    pub text: Vec<u8>,
    pub location: SourceLocation,
    pub leading_space: usize,
    /// Whether implicit-net inference was disabled at this token's source point.
    pub implicit_net_disabled: bool,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct LexError {
    pub location: SourceLocation,
    pub message: String,
}

impl fmt::Display for LexError {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(
            formatter,
            "{}:{}:{}: {}",
            self.location.file, self.location.line, self.location.column, self.message
        )
    }
}

impl std::error::Error for LexError {}

/// Tokenizes a SystemVerilog source using the byte-oriented rules of the C++ lexer.
pub fn tokenize(source: &[u8], source_name: &str) -> Result<Vec<Token>, LexError> {
    Scanner::new(source, source_name, false).run()
}

/// Tokenizes macro replacement text. Comment openers and apostrophe literals are ordinary symbols.
pub fn tokenize_macro_text(source: &[u8], source_name: &str) -> Result<Vec<Token>, LexError> {
    Scanner::new(source, source_name, true).run()
}

/// Formats tokens like the product's `--lex` command, including host text-mode newlines.
pub fn format_cli_tokens(tokens: &[Token]) -> Vec<u8> {
    let newline: &[u8] = if cfg!(windows) { b"\r\n" } else { b"\n" };
    let mut output = Vec::new();
    for token in tokens {
        output.extend_from_slice(token.location.line.to_string().as_bytes());
        output.push(b':');
        output.extend_from_slice(token.location.column.to_string().as_bytes());
        output.push(b' ');
        output.extend_from_slice(token.kind.name().as_bytes());
        output.extend_from_slice(b" \"");
        for byte in &token.text {
            if *byte == b'\\' || *byte == b'"' {
                output.push(b'\\');
            }
            output.push(*byte);
        }
        output.push(b'"');
        output.extend_from_slice(newline);
    }
    output
}

struct Scanner<'a> {
    source: &'a [u8],
    source_name: String,
    macro_text: bool,
    offset: usize,
    line: usize,
    column: usize,
}

impl<'a> Scanner<'a> {
    fn new(source: &'a [u8], source_name: &str, macro_text: bool) -> Self {
        Self {
            source,
            source_name: source_name.to_owned(),
            macro_text,
            offset: 0,
            line: 1,
            column: 1,
        }
    }

    fn run(mut self) -> Result<Vec<Token>, LexError> {
        let mut tokens = Vec::new();
        let mut trailing_space = 0;
        while !self.at_end() {
            let previous_end = self.offset;
            self.skip_trivia()?;
            if self.at_end() {
                trailing_space = self.offset - previous_end;
                break;
            }
            let leading_space = self.offset - previous_end;
            let mut token = self.next_token()?;
            token.leading_space = leading_space;
            tokens.push(token);
        }
        tokens.push(Token {
            kind: TokenKind::End,
            text: Vec::new(),
            location: self.location(),
            leading_space: trailing_space,
            implicit_net_disabled: false,
        });
        Ok(tokens)
    }

    fn at_end(&self) -> bool {
        self.offset >= self.source.len()
    }

    fn peek(&self, lookahead: usize) -> u8 {
        self.source
            .get(self.offset.saturating_add(lookahead))
            .copied()
            .unwrap_or(0)
    }

    fn location(&self) -> SourceLocation {
        SourceLocation {
            file: self.source_name.clone(),
            line: self.line,
            column: self.column,
            byte_offset: self.offset,
        }
    }

    fn advance(&mut self) -> u8 {
        if self.at_end() {
            return 0;
        }
        let current = self.source[self.offset];
        self.offset += 1;
        if current == b'\n' {
            self.line += 1;
            self.column = 1;
        } else {
            self.column += 1;
        }
        current
    }

    fn fail<T>(&self, at: SourceLocation, message: &str) -> Result<T, LexError> {
        Err(LexError {
            location: at,
            message: message.to_owned(),
        })
    }

    fn skip_trivia(&mut self) -> Result<(), LexError> {
        loop {
            while is_space(self.peek(0)) {
                self.advance();
            }
            if self.macro_text {
                return Ok(());
            }
            if self.peek(0) == b'/' && self.peek(1) == b'/' {
                while !self.at_end() && self.peek(0) != b'\n' {
                    self.advance();
                }
                continue;
            }
            if self.peek(0) == b'/' && self.peek(1) == b'*' {
                let start = self.location();
                self.advance();
                self.advance();
                while !self.at_end() && !(self.peek(0) == b'*' && self.peek(1) == b'/') {
                    self.advance();
                }
                if self.at_end() {
                    return self.fail(start, "unterminated block comment");
                }
                self.advance();
                self.advance();
                continue;
            }
            return Ok(());
        }
    }

    fn make(&self, kind: TokenKind, start: SourceLocation) -> Token {
        Token {
            kind,
            text: self.source[start.byte_offset..self.offset].to_vec(),
            location: start,
            leading_space: 0,
            implicit_net_disabled: false,
        }
    }

    fn scan_identifier(&mut self) -> Token {
        let start = self.location();
        self.advance();
        while is_identifier_continue(self.peek(0)) {
            self.advance();
        }
        self.make(TokenKind::Identifier, start)
    }

    fn scan_based_digits(&mut self, start: SourceLocation) -> Result<Token, LexError> {
        let base = self.peek(0);
        if !matches!(base, b'b' | b'B' | b'o' | b'O' | b'd' | b'D' | b'h' | b'H') {
            return self.fail(start, "malformed based integer literal");
        }
        self.advance();
        let digits_start = self.offset;
        while self.peek(0).is_ascii_alphanumeric() || matches!(self.peek(0), b'_' | b'?') {
            self.advance();
        }
        if self.offset == digits_start {
            return self.fail(start, "based integer literal has no digits");
        }
        Ok(self.make(TokenKind::Number, start))
    }

    fn scan_number(&mut self) -> Result<Token, LexError> {
        let start = self.location();
        while self.peek(0).is_ascii_digit() || self.peek(0) == b'_' {
            self.advance();
        }
        if self.peek(0) == b'\''
            && self.peek(1) != b'('
            && self.peek(1) != b'/'
            && !is_space(self.peek(1))
        {
            self.advance();
            if matches!(self.peek(0), b's' | b'S') {
                self.advance();
            }
            return self.scan_based_digits(start);
        }
        Ok(self.make(TokenKind::Number, start))
    }

    fn scan_unbased_literal(&mut self) -> Result<Token, LexError> {
        let start = self.location();
        self.advance();
        if matches!(self.peek(0), b'(' | b'/') || is_space(self.peek(0)) {
            return Ok(self.make(TokenKind::Symbol, start));
        }
        if self.peek(0) == b'{' {
            self.advance();
            return Ok(self.make(TokenKind::Symbol, start));
        }
        if matches!(self.peek(0), b'0' | b'1' | b'x' | b'X' | b'z' | b'Z') {
            self.advance();
            return Ok(self.make(TokenKind::Number, start));
        }
        if matches!(self.peek(0), b's' | b'S') {
            self.advance();
        }
        if matches!(
            self.peek(0),
            b'b' | b'B' | b'o' | b'O' | b'd' | b'D' | b'h' | b'H'
        ) {
            return self.scan_based_digits(start);
        }
        self.fail(start, "unsupported or malformed apostrophe literal")
    }

    fn scan_string(&mut self) -> Result<Token, LexError> {
        let start = self.location();
        self.advance();
        while !self.at_end() {
            if self.peek(0) == b'"' {
                self.advance();
                return Ok(self.make(TokenKind::String, start));
            }
            if matches!(self.peek(0), b'\n' | b'\r') {
                return self.fail(start, "newline in string literal");
            }
            if self.peek(0) == b'\\' {
                self.advance();
                if self.peek(0) == b'\r' && self.peek(1) == b'\n' {
                    self.advance();
                }
                if !self.at_end() {
                    self.advance();
                }
            } else {
                self.advance();
            }
        }
        self.fail(start, "unterminated string literal")
    }

    fn scan_macro_quote(&mut self) -> Result<Token, LexError> {
        let start = self.location();
        self.advance();
        self.advance();
        while !self.at_end() && !matches!(self.peek(0), b'\n' | b'\r') {
            if self.peek(0) == b'`' && self.peek(1) == b'"' {
                self.advance();
                self.advance();
                return Ok(self.make(TokenKind::MacroQuoted, start));
            }
            self.advance();
        }
        self.fail(start, "unterminated macro quotation")
    }

    fn scan_symbol(&mut self) -> Token {
        const OPERATORS: [&[u8]; 36] = [
            b"|->", b"|=>", b"<<<", b">>>", b"===", b"!==", b"==?", b"!=?", b"~^", b"^~", b"~&",
            b"~|", b"&&", b"||", b"==", b"!=", b"<=", b">=", b"<<", b">>", b"##", b"[*", b"->",
            b"+:", b"-:", b"::", b"**", b"++", b"--", b"+=", b"-=", b"&=", b"|=", b"^=", b"``",
            b"",
        ];
        let start = self.location();
        for candidate in OPERATORS {
            if !candidate.is_empty() && self.source[self.offset..].starts_with(candidate) {
                for _ in candidate {
                    self.advance();
                }
                return self.make(TokenKind::Symbol, start);
            }
        }
        self.advance();
        self.make(TokenKind::Symbol, start)
    }

    fn next_token(&mut self) -> Result<Token, LexError> {
        let current = self.peek(0);
        if is_identifier_start(current) {
            return Ok(self.scan_identifier());
        }
        if current.is_ascii_digit() {
            return self.scan_number();
        }
        if current == b'\'' && !self.macro_text {
            return self.scan_unbased_literal();
        }
        if current == b'`' && self.peek(1) == b'"' {
            return self.scan_macro_quote();
        }
        if current == b'"' {
            return self.scan_string();
        }
        if current >= 0x80 {
            return self.fail(
                self.location(),
                "unexpected non-ASCII character outside a comment or string",
            );
        }
        Ok(self.scan_symbol())
    }
}

fn is_space(byte: u8) -> bool {
    matches!(byte, b' ' | b'\t' | b'\n' | b'\x0b' | b'\x0c' | b'\r')
}

fn is_identifier_start(byte: u8) -> bool {
    byte.is_ascii_alphabetic() || matches!(byte, b'_' | b'$')
}

fn is_identifier_continue(byte: u8) -> bool {
    byte.is_ascii_alphanumeric() || matches!(byte, b'_' | b'$')
}

#[cfg(test)]
mod tests {
    use super::{TokenKind, format_cli_tokens, tokenize, tokenize_macro_text};

    fn normalize_newlines(bytes: &[u8]) -> Vec<u8> {
        bytes
            .iter()
            .copied()
            .filter(|byte| *byte != b'\r')
            .collect()
    }

    #[test]
    fn lexer_cli_output_matches_cpp_oracle_for_systemverilog_fixture() {
        let source = include_bytes!("../../app-cases/lex-valid.in/fixtures/lexer.sv");
        let tokens = tokenize(source, "lexer.sv").unwrap();
        let actual = format_cli_tokens(&tokens);
        let expected = include_bytes!("../../app-cases/lex-valid.stdout");
        assert_eq!(normalize_newlines(&actual), normalize_newlines(expected));
    }

    #[test]
    fn records_byte_offsets_comment_space_and_end_token() {
        let source = b"/* banner */\r\nmodule\tleaf;  ";
        let tokens = tokenize(source, "leaf.sv").unwrap();
        assert_eq!(tokens[0].text, b"module");
        assert_eq!(tokens[0].location.line, 2);
        assert_eq!(tokens[0].location.column, 1);
        assert_eq!(tokens[0].location.byte_offset, 14);
        assert_eq!(tokens[1].leading_space, 1);
        let end = tokens.last().unwrap();
        assert_eq!(end.kind, TokenKind::End);
        assert_eq!(end.location.byte_offset, source.len());
        assert_eq!(end.leading_space, 2);
    }

    #[test]
    fn maximal_munch_literals_strings_and_macro_quote_match_source_rules() {
        let tokens = tokenize(
            b"1'b0 16'shFF '0 'hA 4'(x) |-> |=> <<< >>> ## `\"x`\"",
            "lit.sv",
        )
        .unwrap();
        let spellings: Vec<&[u8]> = tokens.iter().map(|token| token.text.as_slice()).collect();
        assert_eq!(
            spellings,
            vec![
                b"1'b0".as_slice(),
                b"16'shFF",
                b"'0",
                b"'hA",
                b"4",
                b"'",
                b"(",
                b"x",
                b")",
                b"|->",
                b"|=>",
                b"<<<",
                b">>>",
                b"##",
                b"`\"x`\"",
                b""
            ]
        );
        assert_eq!(tokens[14].kind, TokenKind::MacroQuoted);
    }

    #[test]
    fn macro_text_keeps_comments_and_apostrophes_as_tokens() {
        let tokens = tokenize_macro_text(b"a/*b*/ '0", "macro.sv").unwrap();
        let spellings: Vec<&[u8]> = tokens.iter().map(|token| token.text.as_slice()).collect();
        assert_eq!(
            spellings,
            vec![
                b"a".as_slice(),
                b"/",
                b"*",
                b"b",
                b"*",
                b"/",
                b"'",
                b"0",
                b""
            ]
        );
    }

    #[test]
    fn reports_source_location_for_lexical_errors_and_accepts_utf8_only_in_text() {
        let error = tokenize(b"module\n /* unfinished", "broken.sv").unwrap_err();
        assert_eq!(error.location.line, 2);
        assert_eq!(error.location.column, 2);
        assert_eq!(
            error.to_string(),
            "broken.sv:2:2: unterminated block comment"
        );

        let error = tokenize(b"\xc3\xa9", "unicode.sv").unwrap_err();
        assert_eq!(error.location.column, 1);
        assert_eq!(
            error.message,
            "unexpected non-ASCII character outside a comment or string"
        );
        let tokens = tokenize(b"// caf\xc3\xa9\n\"caf\xc3\xa9\"", "unicode.sv").unwrap();
        assert_eq!(tokens[0].text, b"\"caf\xc3\xa9\"");
    }
}
