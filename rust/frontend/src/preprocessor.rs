//! Initial Rust preprocessor component for Q3AFORMAL.
//! Small first slice.

use crate::{LexError, Token, TokenKind, tokenize, tokenize_macro_text};
use q3aformal_model::SourceLocation;
use std::cell::Cell;
use std::collections::{BTreeMap, BTreeSet};
use std::fmt;

const BACKTICK: &[u8] = b"\x60";
const TOKEN_PASTE: &[u8] = b"\x60\x60";
const MAX_MACRO_DEPTH: usize = 32;
const MAX_INCLUDE_DEPTH: usize = 32;
const MAX_EXPANDED_TOKENS: usize = 1_000_000;
type IncludeResolver = Box<dyn FnMut(&SourceLocation, &str) -> Option<Include>>;

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum DiagnosticKind {
    InvalidInput,
    Unsupported,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct PreprocessError {
    pub location: SourceLocation,
    pub message: String,
    pub kind: DiagnosticKind,
}

impl PreprocessError {
    fn invalid(location: &SourceLocation, message: impl Into<String>) -> Self {
        Self {
            location: location.clone(),
            message: message.into(),
            kind: DiagnosticKind::InvalidInput,
        }
    }
    fn unsupported(location: &SourceLocation, message: impl Into<String>) -> Self {
        Self {
            location: location.clone(),
            message: message.into(),
            kind: DiagnosticKind::Unsupported,
        }
    }
}

impl fmt::Display for PreprocessError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(
            f,
            "{}:{}:{}: {}",
            self.location.file, self.location.line, self.location.column, self.message
        )
    }
}

impl std::error::Error for PreprocessError {}
impl From<LexError> for PreprocessError {
    fn from(error: LexError) -> Self {
        Self {
            location: error.location,
            message: error.message,
            kind: DiagnosticKind::InvalidInput,
        }
    }
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum MacroUse {
    SourceTokens,
    IncludeOperand,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct MacroExpansionStep {
    pub name: Vec<u8>,
    pub definition: SourceLocation,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct MacroExpansion {
    pub use_kind: MacroUse,
    pub invocation: SourceLocation,
    pub output_begin: usize,
    pub output_end: usize,
    pub steps: Vec<MacroExpansionStep>,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct PreprocessedUnit {
    pub tokens: Vec<Token>,
    pub expansions: Vec<MacroExpansion>,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct Include {
    pub path: String,
    pub contents: Vec<u8>,
}

#[derive(Clone, Debug)]
struct MacroDefinition {
    location: SourceLocation,
    parameters: Option<Vec<Parameter>>,
    replacement: Vec<Token>,
}

#[derive(Clone, Debug)]
struct Parameter {
    name: Vec<u8>,
    fallback: Vec<Token>,
}

#[derive(Clone, Debug)]
struct Conditional {
    location: SourceLocation,
    parent_active: bool,
    chosen: bool,
    active: bool,
    seen_else: bool,
}

#[derive(Default)]
struct ExpansionState {
    stack: Vec<Vec<u8>>,
    depth: usize,
}

pub struct Preprocessor {
    macros: BTreeMap<Vec<u8>, MacroDefinition>,
    include_resolver: Option<IncludeResolver>,
    include_depth: usize,
    implicit_net_disabled: bool,
    expansion_steps: Cell<usize>,
}

impl Preprocessor {
    pub fn new(definitions: &BTreeMap<String, String>) -> Result<Self, PreprocessError> {
        let mut result = Self {
            macros: BTreeMap::new(),
            include_resolver: None,
            include_depth: 0,
            implicit_net_disabled: false,
            expansion_steps: Cell::new(0),
        };
        for (name, value) in definitions {
            let parsed = tokenize(name.as_bytes(), "<manifest macro>")?;
            if parsed.len() != 2
                || !macro_name(&parsed[0])
                || parsed[0].text.as_slice() != name.as_bytes()
                || is_location_macro(&parsed[0].text)
            {
                return Err(PreprocessError::invalid(
                    &parsed[0].location,
                    "invalid manifest macro name",
                ));
            }
            let mut replacement = tokenize(value.as_bytes(), "<manifest macro value>")?;
            replacement.pop();
            result.macros.insert(
                name.as_bytes().to_vec(),
                MacroDefinition {
                    location: parsed[0].location.clone(),
                    parameters: None,
                    replacement,
                },
            );
        }
        Ok(result)
    }

    pub fn set_include_resolver<F>(&mut self, resolver: F)
    where
        F: FnMut(&SourceLocation, &str) -> Option<Include> + 'static,
    {
        self.include_resolver = Some(Box::new(resolver));
    }

    pub fn tokenize_unit(
        &mut self,
        source: &[u8],
        path: &str,
    ) -> Result<Vec<Token>, PreprocessError> {
        Ok(self.tokenize_unit_with_expansions(source, path)?.tokens)
    }

    pub fn tokenize_unit_with_expansions(
        &mut self,
        source: &[u8],
        path: &str,
    ) -> Result<PreprocessedUnit, PreprocessError> {
        if self.include_depth == 0 {
            self.expansion_steps.set(0);
        }
        let input = tokenize(source, path)?;
        let end = input.last().cloned().ok_or_else(|| {
            PreprocessError::invalid(&SourceLocation::default(), "missing end token")
        })?;
        let mut output = Vec::new();
        let mut expansions = Vec::new();
        let mut conditions = Vec::new();
        let mut expansion_state = ExpansionState::default();
        let mut index = 0;
        while index + 1 < input.len() {
            let token = input[index].clone();
            index += 1;
            if active(&conditions)
                && (token.text == TOKEN_PASTE || token.kind == TokenKind::MacroQuoted)
            {
                return Err(PreprocessError::unsupported(
                    &token.location,
                    "token paste and macro quotation are not ported yet",
                ));
            }
            if token.text != BACKTICK {
                if active(&conditions) {
                    let mut emitted = token;
                    emitted.implicit_net_disabled = self.implicit_net_disabled;
                    append(&mut output, emitted)?;
                }
                continue;
            }
            if index >= input.len()
                || !macro_name(&input[index])
                || !adjacent(&token, &input[index])
            {
                if active(&conditions) {
                    return Err(PreprocessError::invalid(
                        &token.location,
                        "expected a directive or macro after backtick",
                    ));
                }
                continue;
            }
            let mut invocation = input[index].clone();
            index += 1;
            let name = invocation.text.clone();
            if name == b"timescale" {
                let start = index;
                index = line_end(&input, index, token.location.line);
                if active(&conditions) && !valid_timescale(&input[start..index]) {
                    return Err(PreprocessError::invalid(
                        &token.location,
                        "invalid timescale unit or precision",
                    ));
                }
                continue;
            }
            if name == b"default_nettype" {
                let start = index;
                index = line_end(&input, index, token.location.line);
                if !active(&conditions) {
                    continue;
                }
                if index - start != 1 || !macro_name(&input[start]) {
                    return Err(PreprocessError::invalid(
                        &token.location,
                        "default_nettype requires one net type",
                    ));
                }
                match input[start].text.as_slice() {
                    b"none" => self.implicit_net_disabled = true,
                    b"wire" => self.implicit_net_disabled = false,
                    _ => {
                        return Err(PreprocessError::unsupported(
                            &input[start].location,
                            "default_nettype supports only none and wire",
                        ));
                    }
                }
                continue;
            }
            if name == b"define" {
                let enabled = active(&conditions);
                let definition =
                    read_definition(source, &input, &mut index, &token.location, enabled)?;
                if !enabled {
                    continue;
                }
                if definition.is_empty() || !macro_name(&definition[0]) {
                    return Err(PreprocessError::invalid(
                        &token.location,
                        "expected a macro name",
                    ));
                }
                if is_location_macro(&definition[0].text) {
                    return Err(PreprocessError::invalid(
                        &definition[0].location,
                        "cannot redefine source-location directive",
                    ));
                }
                let mut replacement_start = 1;
                let mut parameters = None;
                if definition
                    .get(1)
                    .is_some_and(|next| next.text == b"(" && adjacent(&definition[0], next))
                {
                    let raw_parameters = read_arguments(
                        &definition,
                        &mut replacement_start,
                        definition.len(),
                        &token.location,
                    )?;
                    let mut names = BTreeMap::new();
                    let mut parsed_parameters = Vec::new();
                    for parameter in raw_parameters {
                        if parameter.is_empty()
                            || !macro_name(&parameter[0])
                            || (parameter.len() != 1
                                && (parameter.len() < 3 || parameter[1].text != b"="))
                        {
                            return Err(PreprocessError::invalid(
                                &token.location,
                                "invalid macro formal parameter",
                            ));
                        }
                        if names.insert(parameter[0].text.clone(), ()).is_some() {
                            return Err(PreprocessError::invalid(
                                &token.location,
                                format!("duplicate macro formal: {}", shown(&parameter[0].text)),
                            ));
                        }
                        let fallback = if parameter.len() > 1 {
                            parameter[2..].to_vec()
                        } else {
                            Vec::new()
                        };
                        parsed_parameters.push(Parameter {
                            name: parameter[0].text.clone(),
                            fallback,
                        });
                    }
                    parameters = Some(parsed_parameters);
                }
                let replacement = definition[replacement_start..].to_vec();
                self.macros.insert(
                    definition[0].text.clone(),
                    MacroDefinition {
                        location: definition[0].location.clone(),
                        parameters,
                        replacement,
                    },
                );
                continue;
            }
            if name == b"undef" || is_conditional(&name) {
                let start = index;
                index = line_end(&input, index, token.location.line);
                let expected = usize::from(name != b"else" && name != b"endif");
                if index - start != expected {
                    return Err(PreprocessError::invalid(
                        &token.location,
                        format!("unexpected directive arguments: {}", shown(&name)),
                    ));
                }
                if expected == 1 && !macro_name(&input[start]) {
                    return Err(PreprocessError::invalid(
                        &token.location,
                        "expected a macro name",
                    ));
                }
                if name == b"undef" {
                    if active(&conditions) {
                        self.macros.remove(&input[start].text);
                    }
                } else {
                    let defined = expected == 1 && self.macros.contains_key(&input[start].text);
                    invocation.location = token.location.clone();
                    apply_conditional(&mut conditions, &invocation, defined)?;
                }
                continue;
            }
            if name == b"include" {
                let start = index;
                index = line_end(&input, index, token.location.line);
                if !active(&conditions) {
                    continue;
                }
                let mut expanded = Vec::new();
                let mut steps = Vec::new();
                self.expand_tokens(
                    &input[start..index],
                    &token.location,
                    &mut expansion_state,
                    &mut expanded,
                    &mut steps,
                    &BTreeMap::new(),
                )?;
                if expanded.len() != 1
                    || expanded[0].kind != TokenKind::String
                    || expanded[0].text.len() <= 2
                {
                    return Err(PreprocessError::invalid(
                        &token.location,
                        "include requires one quoted relative path after macro expansion",
                    ));
                }
                if self.include_depth >= MAX_INCLUDE_DEPTH {
                    return Err(PreprocessError::invalid(
                        &token.location,
                        "include nesting exceeds 32 levels",
                    ));
                }
                let include_name = std::str::from_utf8(
                    &expanded[0].text[1..expanded[0].text.len() - 1],
                )
                .map_err(|_| PreprocessError::invalid(&token.location, "invalid include path"))?;
                let include_file = {
                    let Some(resolver) = self.include_resolver.as_mut() else {
                        return Err(PreprocessError::unsupported(
                            &token.location,
                            "include is unavailable outside a resolved project",
                        ));
                    };
                    resolver(&token.location, include_name)
                }
                .ok_or_else(|| {
                    PreprocessError::invalid(
                        &token.location,
                        format!("include file not found: {include_name}"),
                    )
                })?;
                if !steps.is_empty() {
                    expansions.push(MacroExpansion {
                        use_kind: MacroUse::IncludeOperand,
                        invocation: token.location.clone(),
                        output_begin: output.len(),
                        output_end: output.len(),
                        steps,
                    });
                }
                self.include_depth += 1;
                let included_result =
                    self.tokenize_unit_with_expansions(&include_file.contents, &include_file.path);
                self.include_depth -= 1;
                let included = included_result?;
                let base = output.len();
                for included_token in included.tokens {
                    if included_token.kind != TokenKind::End {
                        append(&mut output, included_token)?;
                    }
                }
                for mut expansion in included.expansions {
                    expansion.output_begin += base;
                    expansion.output_end += base;
                    expansions.push(expansion);
                }
                continue;
            }
            if active(&conditions) {
                if matches!(
                    name.as_slice(),
                    b"line" | b"resetall" | b"undefineall" | b"pragma"
                ) {
                    return Err(PreprocessError::unsupported(
                        &token.location,
                        format!("unsupported preprocessor directive: {}", shown(&name)),
                    ));
                }
                invocation.location = token.location.clone();
                let begin = output.len();
                let mut steps = Vec::new();
                self.expand(
                    &invocation,
                    &input,
                    &mut index,
                    &mut expansion_state,
                    &mut output,
                    &mut steps,
                )?;
                if self.implicit_net_disabled {
                    for emitted in &mut output[begin..] {
                        emitted.implicit_net_disabled = true;
                    }
                }
                expansions.push(MacroExpansion {
                    use_kind: MacroUse::SourceTokens,
                    invocation: token.location,
                    output_begin: begin,
                    output_end: output.len(),
                    steps,
                });
            } else {
                index = line_end(&input, index, token.location.line);
            }
        }
        if let Some(condition) = conditions.last() {
            return Err(PreprocessError::invalid(
                &condition.location,
                "unterminated conditional directive",
            ));
        }
        append(&mut output, end)?;
        Ok(PreprocessedUnit {
            tokens: output,
            expansions,
        })
    }

    fn expand(
        &self,
        invocation: &Token,
        tokens: &[Token],
        index: &mut usize,
        state: &mut ExpansionState,
        output: &mut Vec<Token>,
        steps: &mut Vec<MacroExpansionStep>,
    ) -> Result<(), PreprocessError> {
        let begin = output.len();
        if invocation.text == b"__LINE__" {
            append(
                output,
                make_token(
                    TokenKind::Number,
                    invocation.location.line.to_string().into_bytes(),
                    invocation,
                ),
            )?;
            return Ok(());
        }
        if invocation.text == b"__FILE__" {
            let mut text = vec![b'"'];
            for byte in invocation.location.file.bytes() {
                if matches!(byte, b'"' | b'\\') {
                    text.push(b'\\');
                }
                text.push(byte);
            }
            text.push(b'"');
            append(output, make_token(TokenKind::String, text, invocation))?;
            return Ok(());
        }
        let Some(definition) = self.macros.get(&invocation.text) else {
            return Err(PreprocessError::invalid(
                &invocation.location,
                format!("undefined macro: {}", shown(&invocation.text)),
            ));
        };
        if state.depth >= MAX_MACRO_DEPTH || state.stack.contains(&invocation.text) {
            return Err(PreprocessError::invalid(
                &invocation.location,
                format!(
                    "recursive or excessively nested macro: {}",
                    shown(&invocation.text)
                ),
            ));
        }
        let expanded_steps = self.expansion_steps.get();
        if expanded_steps >= MAX_EXPANDED_TOKENS {
            return Err(PreprocessError::invalid(
                &invocation.location,
                "macro expansion map exceeds the preprocessing limit",
            ));
        }
        self.expansion_steps.set(expanded_steps + 1);
        let mut raw_bindings = BTreeMap::new();
        let mut bindings = BTreeMap::new();
        if let Some(parameters) = &definition.parameters {
            let arguments = read_arguments(tokens, index, tokens.len(), &invocation.location)?;
            if arguments.len() > parameters.len() {
                return Err(PreprocessError::invalid(
                    &invocation.location,
                    format!("too many macro arguments: {}", shown(&invocation.text)),
                ));
            }
            for (parameter_index, formal) in parameters.iter().enumerate() {
                let raw = arguments
                    .get(parameter_index)
                    .filter(|actual| !actual.is_empty())
                    .unwrap_or(&formal.fallback);
                if raw.is_empty() {
                    return Err(PreprocessError::invalid(
                        &invocation.location,
                        format!(
                            "missing macro argument '{}': {}",
                            shown(&formal.name),
                            shown(&invocation.text)
                        ),
                    ));
                }
                raw_bindings.insert(formal.name.clone(), raw.clone());
            }
        }
        let body = select_macro_body(&definition.replacement, &raw_bindings, &self.macros)?
            .unwrap_or_else(|| definition.replacement.clone());
        if let Some(parameters) = &definition.parameters {
            let mut referenced = BTreeSet::new();
            for token in &body {
                if token.kind == TokenKind::Identifier {
                    referenced.insert(token.text.clone());
                } else if token.kind == TokenKind::MacroQuoted {
                    for item in quote_body(token, &invocation.location)? {
                        if item.kind == TokenKind::Identifier {
                            referenced.insert(item.text);
                        }
                    }
                }
            }
            for formal in parameters {
                if referenced.contains(&formal.name) {
                    let raw = raw_bindings.get(&formal.name).ok_or_else(|| {
                        PreprocessError::invalid(
                            &invocation.location,
                            format!("missing macro argument '{}'", shown(&formal.name)),
                        )
                    })?;
                    let mut expanded = Vec::new();
                    state.depth += 1;
                    self.expand_tokens(
                        raw,
                        &invocation.location,
                        state,
                        &mut expanded,
                        steps,
                        &BTreeMap::new(),
                    )?;
                    state.depth -= 1;
                    bindings.insert(formal.name.clone(), expanded);
                }
            }
        }
        steps.push(MacroExpansionStep {
            name: invocation.text.clone(),
            definition: definition.location.clone(),
        });
        state.stack.push(invocation.text.clone());
        let result = if definition.parameters.is_some() {
            let mut substituted = Vec::new();
            for token in &body {
                if token.kind == TokenKind::MacroQuoted {
                    append(
                        &mut substituted,
                        self.render_quoted(token, &invocation.location, state, steps, &bindings)?,
                    )?;
                    continue;
                }
                let binding = if token.kind == TokenKind::Identifier {
                    bindings.get(&token.text)
                } else {
                    None
                };
                if let Some(actual) = binding {
                    append_substitution(&mut substituted, token, actual)?;
                } else {
                    append(&mut substituted, token.clone())?;
                }
            }
            state.depth += 1;
            let result = self.expand_tokens(
                &substituted,
                &invocation.location,
                state,
                output,
                steps,
                &BTreeMap::new(),
            );
            state.depth -= 1;
            result
        } else {
            state.depth += 1;
            let result = self.expand_tokens(
                &body,
                &invocation.location,
                state,
                output,
                steps,
                &BTreeMap::new(),
            );
            state.depth -= 1;
            result
        };
        state.stack.pop();
        result?;
        if output.len() > begin {
            output[begin].leading_space = invocation.leading_space;
        }
        Ok(())
    }

    fn expand_tokens(
        &self,
        tokens: &[Token],
        location: &SourceLocation,
        state: &mut ExpansionState,
        output: &mut Vec<Token>,
        steps: &mut Vec<MacroExpansionStep>,
        bindings: &BTreeMap<Vec<u8>, Vec<Token>>,
    ) -> Result<(), PreprocessError> {
        let pasted = if tokens.iter().any(|token| token.text == TOKEN_PASTE) {
            Some(paste_tokens(tokens, location)?)
        } else {
            None
        };
        let input = pasted.as_deref().unwrap_or(tokens);
        let mut index = 0;
        while index < input.len() {
            let mut token = input[index].clone();
            index += 1;
            if token.text == BACKTICK {
                if index >= input.len()
                    || !macro_name(&input[index])
                    || !adjacent(&token, &input[index])
                {
                    return Err(PreprocessError::unsupported(
                        location,
                        "macro quotation or invalid macro name is not supported yet",
                    ));
                }
                let mut nested = input[index].clone();
                index += 1;
                nested.location = location.clone();
                let begin = output.len();
                self.expand(&nested, input, &mut index, state, output, steps)?;
                if output.len() > begin {
                    output[begin].leading_space = token.leading_space;
                }
            } else if token.kind == TokenKind::MacroQuoted {
                let mut rendered = self.render_quoted(&token, location, state, steps, bindings)?;
                rendered.location = location.clone();
                append(output, rendered)?;
            } else {
                token.location = location.clone();
                append(output, token)?;
            }
        }
        Ok(())
    }

    fn render_quoted(
        &self,
        quoted: &Token,
        location: &SourceLocation,
        state: &mut ExpansionState,
        steps: &mut Vec<MacroExpansionStep>,
        bindings: &BTreeMap<Vec<u8>, Vec<Token>>,
    ) -> Result<Token, PreprocessError> {
        let body = quote_body(quoted, location)?;
        let mut substituted = Vec::new();
        for token in body.iter().take(body.len().saturating_sub(1)) {
            if token.text == TOKEN_PASTE {
                continue;
            }
            let binding = if token.kind == TokenKind::Identifier {
                bindings.get(&token.text)
            } else {
                None
            };
            if let Some(actual) = binding {
                append_substitution(&mut substituted, token, actual)?;
            } else {
                append(&mut substituted, token.clone())?;
            }
        }
        let mut expanded = Vec::new();
        self.expand_tokens(
            &substituted,
            location,
            state,
            &mut expanded,
            steps,
            bindings,
        )?;
        let mut text = vec![b'"'];
        for token in &expanded {
            text.resize(text.len().saturating_add(token.leading_space), b' ');
            for byte in &token.text {
                if matches!(*byte, b'"' | b'\\') {
                    text.push(b'\\');
                }
                text.push(*byte);
            }
        }
        if let Some(last) = body.last() {
            text.resize(text.len().saturating_add(last.leading_space), b' ');
        }
        text.push(b'"');
        Ok(Token {
            kind: TokenKind::String,
            text,
            location: quoted.location.clone(),
            leading_space: quoted.leading_space,
            implicit_net_disabled: false,
        })
    }
}

fn make_token(kind: TokenKind, text: Vec<u8>, from: &Token) -> Token {
    Token {
        kind,
        text,
        location: from.location.clone(),
        leading_space: from.leading_space,
        implicit_net_disabled: false,
    }
}

fn append(output: &mut Vec<Token>, token: Token) -> Result<(), PreprocessError> {
    if output.len() >= MAX_EXPANDED_TOKENS {
        return Err(PreprocessError::invalid(
            &token.location,
            "preprocessed unit exceeds the expanded token limit",
        ));
    }
    output.push(token);
    Ok(())
}

fn macro_name(token: &Token) -> bool {
    token.kind == TokenKind::Identifier && token.text.first() != Some(&b'$')
}

fn is_location_macro(name: &[u8]) -> bool {
    matches!(name, b"__FILE__" | b"__LINE__")
}

fn is_conditional(name: &[u8]) -> bool {
    matches!(name, b"ifdef" | b"ifndef" | b"elsif" | b"else" | b"endif")
}

fn select_macro_body(
    body: &[Token],
    bindings: &BTreeMap<Vec<u8>, Vec<Token>>,
    macros: &BTreeMap<Vec<u8>, MacroDefinition>,
) -> Result<Option<Vec<Token>>, PreprocessError> {
    let has_conditionals = body.windows(2).any(|pair| {
        pair[0].text == BACKTICK && adjacent(&pair[0], &pair[1]) && is_conditional(&pair[1].text)
    });
    if !has_conditionals {
        return Ok(None);
    }

    let mut conditions = Vec::new();
    let mut selected = Vec::new();
    let mut index = 0;
    while index < body.len() {
        let token = &body[index];
        index += 1;
        if token.text != BACKTICK
            || index >= body.len()
            || !adjacent(token, &body[index])
            || !is_conditional(&body[index].text)
        {
            if active(&conditions) {
                append(&mut selected, token.clone())?;
            }
            continue;
        }

        let directive = &body[index];
        index += 1;
        let start = index;
        while index < body.len() && body[index].location.line == directive.location.line {
            index += 1;
        }
        let needs_name = directive.text != b"else" && directive.text != b"endif";
        if index - start != usize::from(needs_name) {
            return Err(PreprocessError::invalid(
                &directive.location,
                format!("unexpected directive arguments: {}", shown(&directive.text)),
            ));
        }

        let mut defined = false;
        if needs_name {
            let name = &body[start];
            if !macro_name(name) {
                return Err(PreprocessError::invalid(
                    &directive.location,
                    "expected a macro name",
                ));
            }
            let should_check = if directive.text == b"elsif" {
                conditions.last().is_some_and(|condition: &Conditional| {
                    condition.parent_active && !condition.chosen && !condition.seen_else
                })
            } else {
                active(&conditions)
            };
            if should_check {
                if let Some(binding) = bindings.get(&name.text) {
                    if binding.len() != 1 || !macro_name(&binding[0]) {
                        return Err(PreprocessError::invalid(
                            &directive.location,
                            "macro conditional argument must be a single macro name",
                        ));
                    }
                    defined = macros.contains_key(&binding[0].text);
                } else {
                    defined = macros.contains_key(&name.text);
                }
            }
        }
        apply_conditional(&mut conditions, directive, defined)?;
    }
    if let Some(condition) = conditions.last() {
        return Err(PreprocessError::invalid(
            &condition.location,
            "unterminated conditional directive",
        ));
    }
    Ok(Some(selected))
}

fn adjacent(first: &Token, second: &Token) -> bool {
    first.location.byte_offset + first.text.len() == second.location.byte_offset
}

fn active(conditions: &[Conditional]) -> bool {
    conditions.last().is_none_or(|condition| condition.active)
}

fn line_end(tokens: &[Token], mut index: usize, line: usize) -> usize {
    while index + 1 < tokens.len() && tokens[index].location.line == line {
        index += 1;
    }
    index
}

fn continues_definition(source: &[u8], token: &Token) -> bool {
    if token.kind != TokenKind::Symbol || token.text != b"\\" {
        return false;
    }
    let after_slash = source
        .get(token.location.byte_offset.saturating_add(1)..)
        .unwrap_or_default();
    after_slash.starts_with(b"\n") || after_slash.starts_with(b"\r\n")
}

fn read_definition(
    source: &[u8],
    tokens: &[Token],
    index: &mut usize,
    directive: &SourceLocation,
    enabled: bool,
) -> Result<Vec<Token>, PreprocessError> {
    let mut last_line = directive.line;
    let mut search = directive.byte_offset;
    while search < source.len() {
        let Some(delta) = source[search..].iter().position(|byte| *byte == b'\n') else {
            break;
        };
        let newline = search + delta;
        let boundary = if newline > 0 && source[newline - 1] == b'\r' {
            newline - 1
        } else {
            newline
        };
        if boundary == 0 || source[boundary - 1] != b'\\' {
            break;
        }
        last_line += 1;
        search = newline + 1;
    }
    let mut definition = Vec::new();
    while *index + 1 < tokens.len() && tokens[*index].location.line <= last_line {
        let token = tokens[*index].clone();
        *index += 1;
        if enabled && !continues_definition(source, &token) {
            if token.kind == TokenKind::Symbol && token.text == b"\\" {
                return Err(PreprocessError::invalid(
                    &token.location,
                    "macro continuation requires a backslash immediately before the newline",
                ));
            }
            append(&mut definition, token)?;
        }
    }
    Ok(definition)
}

fn read_arguments(
    tokens: &[Token],
    index: &mut usize,
    end: usize,
    location: &SourceLocation,
) -> Result<Vec<Vec<Token>>, PreprocessError> {
    if *index >= end || tokens[*index].text != b"(" {
        return Err(PreprocessError::invalid(
            location,
            "function-like macro requires a parenthesized argument list",
        ));
    }
    *index += 1;
    let first = *index;
    let mut start = *index;
    let mut closing: Vec<&[u8]> = Vec::new();
    let mut arguments = Vec::new();
    while *index < end && tokens[*index].kind != TokenKind::End {
        let text = tokens[*index].text.as_slice();
        if closing.is_empty() && (text == b"," || text == b")") {
            if text == b"," || *index != first {
                arguments.push(tokens[start..*index].to_vec());
            }
            if text == b")" {
                *index += 1;
                return Ok(arguments);
            }
            start = *index + 1;
        } else if matches!(text, b"(" | b"[" | b"[*" | b"{" | b"'{") {
            closing.push(if text == b"(" {
                b")"
            } else if text == b"{" || text == b"'{" {
                b"}"
            } else {
                b"]"
            });
        } else if matches!(text, b")" | b"]" | b"}") && closing.pop() != Some(text) {
            return Err(PreprocessError::invalid(
                location,
                "mismatched delimiter in macro argument list",
            ));
        }
        *index += 1;
    }
    Err(PreprocessError::invalid(
        location,
        "unterminated macro argument list",
    ))
}

fn append_substitution(
    output: &mut Vec<Token>,
    formal: &Token,
    actuals: &[Token],
) -> Result<(), PreprocessError> {
    for (index, actual) in actuals.iter().enumerate() {
        let mut token = actual.clone();
        if index == 0 {
            token.location = formal.location.clone();
            token.leading_space = formal.leading_space;
        }
        append(output, token)?;
    }
    Ok(())
}

fn quote_body(quoted: &Token, location: &SourceLocation) -> Result<Vec<Token>, PreprocessError> {
    let Some(body) = quoted
        .text
        .strip_prefix(b"\x60\"")
        .and_then(|text| text.strip_suffix(b"\x60\""))
    else {
        return Err(PreprocessError::invalid(
            location,
            "invalid macro quotation body",
        ));
    };
    tokenize_macro_text(body, &location.file)
        .map_err(|_| PreprocessError::invalid(location, "invalid macro quotation body"))
}

fn paste_tokens(input: &[Token], location: &SourceLocation) -> Result<Vec<Token>, PreprocessError> {
    let mut result: Vec<Token> = Vec::new();
    let mut index = 0;
    while index < input.len() {
        if input[index].text != TOKEN_PASTE {
            append(&mut result, input[index].clone())?;
            index += 1;
            continue;
        }
        let Some(left) = result.last() else {
            return Err(PreprocessError::invalid(
                location,
                "macro token paste requires operands on both sides",
            ));
        };
        if left.kind == TokenKind::String {
            return Err(PreprocessError::invalid(
                location,
                "macro token paste cannot join string literals",
            ));
        }
        let mut joined = left.text.clone();
        loop {
            index += 1;
            if index >= input.len() || input[index].text == TOKEN_PASTE {
                return Err(PreprocessError::invalid(
                    location,
                    "macro token paste requires operands on both sides",
                ));
            }
            let right = &input[index];
            if right.kind == TokenKind::String {
                return Err(PreprocessError::invalid(
                    location,
                    "macro token paste cannot join string literals",
                ));
            }
            joined.extend_from_slice(&right.text);
            index += 1;
            if index >= input.len() || input[index].text != TOKEN_PASTE {
                break;
            }
        }
        let lexed = tokenize(&joined, &location.file).map_err(|_| {
            PreprocessError::invalid(
                location,
                format!(
                    "macro token paste did not form a single token: {}",
                    shown(&joined)
                ),
            )
        })?;
        if lexed.len() != 2
            || lexed[0].text != joined
            || lexed[0].text == BACKTICK
            || lexed[0].text == TOKEN_PASTE
        {
            return Err(PreprocessError::invalid(
                location,
                format!(
                    "macro token paste did not form a single token: {}",
                    shown(&joined)
                ),
            ));
        }
        let Some(previous) = result.last_mut() else {
            return Err(PreprocessError::invalid(
                location,
                "macro token paste has no left operand",
            ));
        };
        let mut replacement = lexed[0].clone();
        replacement.location = previous.location.clone();
        replacement.leading_space = previous.leading_space;
        *previous = replacement;
    }
    Ok(result)
}

fn apply_conditional(
    conditions: &mut Vec<Conditional>,
    directive: &Token,
    defined: bool,
) -> Result<(), PreprocessError> {
    match directive.text.as_slice() {
        b"ifdef" | b"ifndef" => {
            let chosen = defined == (directive.text == b"ifdef");
            let parent_active = active(conditions);
            conditions.push(Conditional {
                location: directive.location.clone(),
                parent_active,
                chosen,
                active: parent_active && chosen,
                seen_else: false,
            });
        }
        b"endif" => {
            if conditions.pop().is_none() {
                return Err(PreprocessError::invalid(
                    &directive.location,
                    "unmatched preprocessor directive: endif",
                ));
            }
        }
        b"elsif" | b"else" => {
            let Some(condition) = conditions.last_mut() else {
                return Err(PreprocessError::invalid(
                    &directive.location,
                    format!(
                        "unmatched preprocessor directive: {}",
                        shown(&directive.text)
                    ),
                ));
            };
            if condition.seen_else {
                return Err(PreprocessError::invalid(
                    &directive.location,
                    format!("directive follows else: {}", shown(&directive.text)),
                ));
            }
            condition.seen_else = directive.text == b"else";
            let matches = condition.seen_else || defined;
            condition.active = condition.parent_active && !condition.chosen && matches;
            condition.chosen |= matches;
        }
        _ => {
            return Err(PreprocessError::invalid(
                &directive.location,
                "invalid conditional directive",
            ));
        }
    }
    Ok(())
}

fn valid_timescale(tokens: &[Token]) -> bool {
    fn exponent(magnitude: &[u8], unit: &[u8]) -> Option<i32> {
        let units: [&[u8]; 6] = [b"s", b"ms", b"us", b"ns", b"ps", b"fs"];
        let scale = match magnitude {
            b"1" => 0,
            b"10" => 1,
            b"100" => 2,
            _ => return None,
        };
        Some(scale - 3 * units.iter().position(|item| *item == unit)? as i32)
    }
    if tokens.len() != 5 || tokens[2].text != b"/" {
        return false;
    }
    let unit = exponent(&tokens[0].text, &tokens[1].text);
    let precision = exponent(&tokens[3].text, &tokens[4].text);
    unit.zip(precision)
        .is_some_and(|(unit, precision)| precision <= unit)
}

fn shown(bytes: &[u8]) -> String {
    String::from_utf8_lossy(bytes).into_owned()
}

#[cfg(test)]
mod tests {
    use super::{DiagnosticKind, Include, Preprocessor};
    use std::collections::BTreeMap;

    fn spellings(tokens: &[crate::Token]) -> Vec<Vec<u8>> {
        tokens.iter().map(|token| token.text.clone()).collect()
    }

    #[test]
    fn object_macros_and_conditionals_choose_the_matching_branch() {
        let definitions = BTreeMap::from([("WIDTH".to_owned(), "8".to_owned())]);
        let mut pp = Preprocessor::new(&definitions).unwrap();
        let tokens = pp
            .tokenize_unit(
                b"\x60ifdef WIDTH\nlogic [\x60WIDTH-1:0] data;\n\x60else\nbad\n\x60endif\n",
                "top.sv",
            )
            .unwrap();
        assert_eq!(
            spellings(&tokens),
            [
                b"logic".to_vec(),
                b"[".to_vec(),
                b"8".to_vec(),
                b"-".to_vec(),
                b"1".to_vec(),
                b":".to_vec(),
                b"0".to_vec(),
                b"]".to_vec(),
                b"data".to_vec(),
                b";".to_vec(),
                Vec::new(),
            ]
        );
    }

    #[test]
    fn default_nettype_state_persists_between_units() {
        let mut pp = Preprocessor::new(&BTreeMap::new()).unwrap();
        let none = pp
            .tokenize_unit(b"\x60default_nettype none\nwire a;\n", "a.sv")
            .unwrap();
        assert!(none[0].implicit_net_disabled && none[1].implicit_net_disabled);
        let next = pp.tokenize_unit(b"wire b;\n", "b.sv").unwrap();
        assert!(next[0].implicit_net_disabled);
        let wire = pp
            .tokenize_unit(b"\x60default_nettype wire\nwire c;\n", "c.sv")
            .unwrap();
        assert!(!wire[0].implicit_net_disabled);
    }

    #[test]
    fn location_macros_and_expansion_provenance_are_preserved() {
        let mut pp = Preprocessor::new(&BTreeMap::new()).unwrap();
        let unit = pp
            .tokenize_unit_with_expansions(
                b"\x60define VALUE 7\n\x60VALUE + \x60__LINE__ + \x60__FILE__\n",
                "src.sv",
            )
            .unwrap();
        assert_eq!(
            spellings(&unit.tokens),
            [
                b"7".to_vec(),
                b"+".to_vec(),
                b"2".to_vec(),
                b"+".to_vec(),
                b"\"src.sv\"".to_vec(),
                Vec::new(),
            ]
        );
        assert_eq!(unit.expansions.len(), 3);
        assert_eq!(unit.expansions[0].steps[0].name, b"VALUE");
    }

    #[test]
    fn include_expands_a_macro_path_and_shares_definitions_with_parent() {
        let mut pp = Preprocessor::new(&BTreeMap::new()).unwrap();
        pp.set_include_resolver(|_, name| {
            (name == "defs.svh").then(|| Include {
                path: "defs.svh".to_owned(),
                contents: b"\x60define WORD 32\n".to_vec(),
            })
        });
        let unit = pp.tokenize_unit_with_expansions(
            b"\x60define HEADER \"defs.svh\"\n\x60include \x60HEADER\nlogic [\x60WORD-1:0] q;\n",
            "top.sv",
        ).unwrap();
        assert!(spellings(&unit.tokens).contains(&b"32".to_vec()));
        assert!(
            unit.expansions
                .iter()
                .any(|entry| entry.use_kind == super::MacroUse::IncludeOperand)
        );
    }

    #[test]
    fn validates_timescale_and_supports_conditional_macro_bodies() {
        let mut pp = Preprocessor::new(&BTreeMap::new()).unwrap();
        assert!(
            pp.tokenize_unit(b"\x60timescale 1ns/1ps\nmodule m; endmodule\n", "time.sv",)
                .is_ok()
        );
        let error = pp
            .tokenize_unit(b"\x60timescale 1ps/1ns\n", "bad.sv")
            .unwrap_err();
        assert_eq!(error.message, "invalid timescale unit or precision");
        let definitions = BTreeMap::from([("ON".to_owned(), String::new())]);
        let mut pp = Preprocessor::new(&definitions).unwrap();
        let tokens = pp
            .tokenize_unit(
                b"\x60define PICK(flag) \\\n\x60ifdef flag \\\n1 \\\n\x60else \\\n0 \\\n\x60endif\n\x60PICK(ON) \x60PICK(OFF)\n",
                "conditional.sv",
            )
            .unwrap();
        assert_eq!(
            spellings(&tokens),
            [b"1".to_vec(), b"0".to_vec(), Vec::new()]
        );
    }

    #[test]
    fn continued_definitions_support_lf_crlf_and_skip_inactive_bodies() {
        for newline in ["\n", "\r\n"] {
            let source = "\x60define SUM(a, \\\n b=2) \\\n (a + \\\n b)\n\x60SUM(3)\n"
                .replace('\n', newline);
            let mut pp = Preprocessor::new(&BTreeMap::new()).unwrap();
            let tokens = pp.tokenize_unit(source.as_bytes(), "continued.sv").unwrap();
            assert_eq!(
                spellings(&tokens),
                [
                    b"(".to_vec(),
                    b"3".to_vec(),
                    b"+".to_vec(),
                    b"2".to_vec(),
                    b")".to_vec(),
                    Vec::new(),
                ]
            );

            let inactive =
                "\x60ifdef SKIP\n\x60define GHOST \\\n\x60endif\ninactive\n\x60endif\nkept\n"
                    .replace('\n', newline);
            let tokens = pp
                .tokenize_unit(inactive.as_bytes(), "inactive.sv")
                .unwrap();
            assert_eq!(spellings(&tokens), [b"kept".to_vec(), Vec::new()]);
        }
    }

    #[test]
    fn malformed_definition_continuation_reports_its_source_location() {
        let mut pp = Preprocessor::new(&BTreeMap::new()).unwrap();
        let error = pp
            .tokenize_unit(b"\x60define BAD 1 \\ \n", "bad.sv")
            .unwrap_err();
        assert!(error.message.contains("immediately before the newline"));
        assert_eq!(error.location.line, 1);
    }

    #[test]
    fn malformed_macro_calls_keep_invocation_locations_and_error_classes() {
        let cases: [(&[u8], &str, usize); 7] = [
            (b"\x60MISSING\n", "undefined macro", 1),
            (
                b"\x60define LOOP \x60LOOP\n\x60LOOP\n",
                "recursive or excessively nested macro",
                2,
            ),
            (
                b"\x60define FUN(x) x\n\x60FUN\n",
                "parenthesized argument list",
                2,
            ),
            (
                b"\x60define FUN(x) x\n\x60FUN()\n",
                "missing macro argument",
                2,
            ),
            (
                b"\x60define FUN(x) x\n\x60FUN(1,2)\n",
                "too many macro arguments",
                2,
            ),
            (
                b"\x60define FUN(x) x\n\x60FUN({1,2])\n",
                "mismatched delimiter",
                2,
            ),
            (
                b"\x60define FUN(x) x\n\x60FUN(1\n",
                "unterminated macro argument list",
                2,
            ),
        ];
        for (source, expected, expected_line) in cases {
            let mut pp = Preprocessor::new(&BTreeMap::new()).unwrap();
            let error = pp.tokenize_unit(source, "invalid.sv").unwrap_err();
            assert_eq!(error.kind, DiagnosticKind::InvalidInput);
            assert!(error.message.contains(expected), "{}", error.message);
            assert_eq!(error.location.file, "invalid.sv");
            assert_eq!(error.location.line, expected_line);
        }
    }

    #[test]
    fn unsupported_directives_are_distinguished_from_invalid_input() {
        let mut pp = Preprocessor::new(&BTreeMap::new()).unwrap();
        let error = pp
            .tokenize_unit(b"\x60line 1 \"file.sv\" 0\n", "unsupported.sv")
            .unwrap_err();
        assert_eq!(error.kind, DiagnosticKind::Unsupported);
        assert!(error.message.contains("unsupported preprocessor directive"));

        let error = pp
            .tokenize_unit(b"\x60default_nettype tri\n", "unsupported.sv")
            .unwrap_err();
        assert_eq!(error.kind, DiagnosticKind::Unsupported);
        assert!(error.message.contains("supports only none and wire"));
    }

    #[test]
    fn expansion_step_budget_is_bounded_and_resets_per_top_level_unit() {
        let mut pp = Preprocessor::new(&BTreeMap::new()).unwrap();
        pp.expansion_steps.set(super::MAX_EXPANDED_TOKENS);
        pp.include_depth = 1;
        let error = pp
            .tokenize_unit(b"\x60define EMPTY\n\x60EMPTY\n", "nested.sv")
            .unwrap_err();
        assert!(
            error
                .message
                .contains("macro expansion map exceeds the preprocessing limit")
        );

        pp.include_depth = 0;
        let tokens = pp
            .tokenize_unit(b"\x60define EMPTY\n\x60EMPTY\n", "top.sv")
            .unwrap();
        assert_eq!(spellings(&tokens), [Vec::<u8>::new()]);
    }

    #[test]
    fn function_macros_support_defaults_nested_arguments_token_paste_and_quoting() {
        let mut pp = Preprocessor::new(&BTreeMap::new()).unwrap();
        let tokens = pp
            .tokenize_unit(
                b"\x60define ADD(a,b=2) a+b\n\
                  \x60define CAT(a,b) a\x60\x60b\n\
                  \x60define STR(x) \x60\"x\x60\"\n\
                  \x60ADD((3+1)) \x60CAT(foo,bar) \x60STR(hello)\n",
                "macros.sv",
            )
            .unwrap();
        let words = spellings(&tokens);
        assert!(words.windows(5).any(|part| part
            == [
                b"(".to_vec(),
                b"3".to_vec(),
                b"+".to_vec(),
                b"1".to_vec(),
                b")".to_vec(),
            ]));
        assert!(words.contains(&b"2".to_vec()));
        assert!(words.contains(&b"foobar".to_vec()));
        assert!(words.contains(&b"\"hello\"".to_vec()));
    }
}
