#![forbid(unsafe_code)]

//! Bounded JSON reader compatible with Q3AFORMAL's bundle parser profile.

use std::collections::BTreeMap;
use std::error::Error;
use std::fmt;

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum JsonValue {
    Null,
    Bool(bool),
    Unsigned(u64),
    Signed(i64),
    String(String),
    Array(Vec<JsonValue>),
    Object(BTreeMap<String, JsonValue>),
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct JsonError {
    label: String,
    message: String,
    byte_offset: usize,
}

impl JsonError {
    fn new(label: &str, message: &str, byte_offset: usize) -> Self {
        Self {
            label: label.to_owned(),
            message: message.to_owned(),
            byte_offset,
        }
    }

    pub fn byte_offset(&self) -> usize {
        self.byte_offset
    }
}

impl fmt::Display for JsonError {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(
            formatter,
            "{} {} at byte {}",
            self.label, self.message, self.byte_offset
        )
    }
}

impl Error for JsonError {}

impl JsonValue {
    pub fn at(&self, key: &str) -> Result<&JsonValue, String> {
        let Self::Object(object) = self else {
            return Err("bundle manifest JSON value is not an object".to_owned());
        };
        object
            .get(key)
            .ok_or_else(|| format!("bundle manifest is missing field '{key}'"))
    }

    pub fn string(&self) -> Result<&str, String> {
        match self {
            Self::String(value) => Ok(value),
            _ => Err("bundle manifest field must be a string".to_owned()),
        }
    }

    pub fn number(&self) -> Result<u64, String> {
        match self {
            Self::Unsigned(value) => Ok(*value),
            _ => Err("bundle manifest field must be an unsigned integer".to_owned()),
        }
    }

    pub fn array(&self) -> Result<&[JsonValue], String> {
        match self {
            Self::Array(values) => Ok(values),
            _ => Err("bundle manifest field must be an array".to_owned()),
        }
    }

    pub fn object(&self) -> Result<&BTreeMap<String, JsonValue>, String> {
        match self {
            Self::Object(value) => Ok(value),
            _ => Err("bundle manifest field must be an object".to_owned()),
        }
    }

    pub fn boolean(&self) -> Result<bool, String> {
        match self {
            Self::Bool(value) => Ok(*value),
            _ => Err("bundle manifest field must be a boolean".to_owned()),
        }
    }

    pub fn is_null(&self) -> bool {
        matches!(self, Self::Null)
    }
}

pub fn parse(input: &str) -> Result<JsonValue, JsonError> {
    parse_with_label(input, "bundle manifest JSON")
}

pub fn parse_with_label(input: &str, label: &str) -> Result<JsonValue, JsonError> {
    let mut parser = JsonParser {
        input: input.as_bytes(),
        label,
        position: 0,
    };
    let value = parser.parse_value(0)?;
    parser.skip_space();
    if parser.position != parser.input.len() {
        return parser.fail("trailing data");
    }
    Ok(value)
}

struct JsonParser<'a> {
    input: &'a [u8],
    label: &'a str,
    position: usize,
}

impl JsonParser<'_> {
    fn fail<T>(&self, message: &str) -> Result<T, JsonError> {
        Err(JsonError::new(self.label, message, self.position))
    }

    fn skip_space(&mut self) {
        while self.position < self.input.len()
            && matches!(self.input[self.position], b' ' | b'\t' | b'\r' | b'\n')
        {
            self.position += 1;
        }
    }

    fn consume(&mut self, expected: u8) -> bool {
        self.skip_space();
        if self.input.get(self.position) == Some(&expected) {
            self.position += 1;
            true
        } else {
            false
        }
    }

    fn parse_string(&mut self) -> Result<String, JsonError> {
        self.skip_space();
        if self.input.get(self.position) != Some(&b'"') {
            return self.fail("expected a string");
        }
        self.position += 1;
        let mut output = Vec::new();
        while self.position < self.input.len() {
            let character = self.input[self.position];
            self.position += 1;
            if character == b'"' {
                return String::from_utf8(output).map_err(|_| {
                    JsonError::new(self.label, "contains invalid UTF-8", self.position)
                });
            }
            if character < 0x20 {
                return self.fail("contains an unescaped control character");
            }
            if character != b'\\' {
                output.push(character);
                continue;
            }
            if self.position >= self.input.len() {
                return self.fail("has a truncated escape");
            }
            let escape = self.input[self.position];
            self.position += 1;
            match escape {
                b'"' => output.push(b'"'),
                b'\\' => output.push(b'\\'),
                b'/' => output.push(b'/'),
                b'b' => output.push(0x08),
                b'f' => output.push(0x0c),
                b'n' => output.push(b'\n'),
                b'r' => output.push(b'\r'),
                b't' => output.push(b'\t'),
                b'u' => {
                    let mut codepoint = self.parse_hex_quad()?;
                    if (0xd800..=0xdbff).contains(&codepoint) {
                        if self.input.len().saturating_sub(self.position) < 6
                            || self.input[self.position] != b'\\'
                            || self.input[self.position + 1] != b'u'
                        {
                            return self.fail("has an unpaired high surrogate");
                        }
                        self.position += 2;
                        let low = self.parse_hex_quad()?;
                        if !(0xdc00..=0xdfff).contains(&low) {
                            return self.fail("has an invalid low surrogate");
                        }
                        codepoint = 0x10000 + ((codepoint - 0xd800) << 10) + (low - 0xdc00);
                    } else if (0xdc00..=0xdfff).contains(&codepoint) {
                        return self.fail("has an unpaired low surrogate");
                    }
                    append_utf8(&mut output, codepoint);
                }
                _ => return self.fail("has an invalid string escape"),
            }
        }
        self.fail("has an unterminated string")
    }

    fn parse_hex_quad(&mut self) -> Result<u32, JsonError> {
        if self.input.len().saturating_sub(self.position) < 4 {
            return self.fail("has a truncated unicode escape");
        }
        let mut value = 0_u32;
        for _ in 0..4 {
            let character = self.input[self.position];
            self.position += 1;
            let digit = match character {
                b'0'..=b'9' => (character - b'0') as u32,
                b'a'..=b'f' => (character - b'a' + 10) as u32,
                b'A'..=b'F' => (character - b'A' + 10) as u32,
                _ => return self.fail("has an invalid unicode escape"),
            };
            value = (value << 4) | digit;
        }
        Ok(value)
    }

    fn parse_number(&mut self) -> Result<JsonValue, JsonError> {
        self.skip_space();
        let start = self.position;
        let negative = self.input[self.position] == b'-';
        if negative {
            self.position += 1;
        }
        let digits = self.position;
        while self.position < self.input.len() && self.input[self.position].is_ascii_digit() {
            self.position += 1;
        }
        if digits == self.position || (self.position - digits > 1 && self.input[digits] == b'0') {
            return self.fail("has an invalid integer");
        }
        let text = std::str::from_utf8(&self.input[start..self.position])
            .expect("JSON number bytes are ASCII");
        if negative {
            text.parse::<i64>().map(JsonValue::Signed).map_err(|_| {
                JsonError::new(
                    self.label,
                    "has an out-of-range signed integer",
                    self.position,
                )
            })
        } else {
            text.parse::<u64>().map(JsonValue::Unsigned).map_err(|_| {
                JsonError::new(
                    self.label,
                    "has an out-of-range unsigned integer",
                    self.position,
                )
            })
        }
    }

    fn parse_value(&mut self, depth: usize) -> Result<JsonValue, JsonError> {
        if depth > 128 {
            return self.fail("exceeds the nesting limit");
        }
        self.skip_space();
        let Some(&character) = self.input.get(self.position) else {
            return self.fail("ends before a value");
        };
        if character == b'"' {
            return self.parse_string().map(JsonValue::String);
        }
        if character == b'-' || character.is_ascii_digit() {
            return self.parse_number();
        }
        if self.input[self.position..].starts_with(b"true") {
            self.position += 4;
            return Ok(JsonValue::Bool(true));
        }
        if self.input[self.position..].starts_with(b"false") {
            self.position += 5;
            return Ok(JsonValue::Bool(false));
        }
        if self.input[self.position..].starts_with(b"null") {
            self.position += 4;
            return Ok(JsonValue::Null);
        }
        if self.consume(b'[') {
            let mut values = Vec::new();
            if self.consume(b']') {
                return Ok(JsonValue::Array(values));
            }
            loop {
                values.push(self.parse_value(depth + 1)?);
                if !self.consume(b',') {
                    break;
                }
            }
            if !self.consume(b']') {
                return self.fail("array is missing ']' ");
            }
            return Ok(JsonValue::Array(values));
        }
        if self.consume(b'{') {
            let mut values = BTreeMap::new();
            if self.consume(b'}') {
                return Ok(JsonValue::Object(values));
            }
            loop {
                let key = self.parse_string()?;
                if !self.consume(b':') {
                    return self.fail("object field is missing ':'");
                }
                let value = self.parse_value(depth + 1)?;
                if values.insert(key, value).is_some() {
                    return self.fail("contains a duplicate object key");
                }
                if !self.consume(b',') {
                    break;
                }
            }
            if !self.consume(b'}') {
                return self.fail("object is missing '}' ");
            }
            return Ok(JsonValue::Object(values));
        }
        self.fail("contains an invalid value")
    }
}

fn append_utf8(output: &mut Vec<u8>, value: u32) {
    if value <= 0x7f {
        output.push(value as u8);
    } else if value <= 0x7ff {
        output.push((0xc0 | (value >> 6)) as u8);
        output.push((0x80 | (value & 0x3f)) as u8);
    } else if value <= 0xffff {
        output.push((0xe0 | (value >> 12)) as u8);
        output.push((0x80 | ((value >> 6) & 0x3f)) as u8);
        output.push((0x80 | (value & 0x3f)) as u8);
    } else {
        output.push((0xf0 | (value >> 18)) as u8);
        output.push((0x80 | ((value >> 12) & 0x3f)) as u8);
        output.push((0x80 | ((value >> 6) & 0x3f)) as u8);
        output.push((0x80 | (value & 0x3f)) as u8);
    }
}

#[cfg(test)]
mod tests {
    use super::{parse, parse_with_label, JsonValue};

    #[test]
    fn parses_integer_domain_and_keeps_signedness() {
        assert_eq!(
            parse("18446744073709551615").unwrap(),
            JsonValue::Unsigned(u64::MAX)
        );
        assert_eq!(
            parse("-9223372036854775808").unwrap(),
            JsonValue::Signed(i64::MIN)
        );
        assert_eq!(parse("-0").unwrap(), JsonValue::Signed(0));
    }

    #[test]
    fn decodes_json_escapes_and_unicode_surrogate_pairs() {
        assert_eq!(
            parse(r#"["slash\/quote\"\\","\uD83D\uDE00","café"]"#).unwrap(),
            JsonValue::Array(vec![
                JsonValue::String("slash/quote\"\\".to_owned()),
                JsonValue::String("😀".to_owned()),
                JsonValue::String("café".to_owned()),
            ])
        );
    }

    #[test]
    fn rejects_duplicate_keys_non_integer_numbers_and_bad_surrogates() {
        assert!(parse(r#"{"x":1,"x":2}"#)
            .unwrap_err()
            .to_string()
            .contains("duplicate object key"));
        assert!(parse("1.0")
            .unwrap_err()
            .to_string()
            .contains("trailing data"));
        assert!(parse("01")
            .unwrap_err()
            .to_string()
            .contains("invalid integer"));
        assert!(parse(r#""\uD800x""#)
            .unwrap_err()
            .to_string()
            .contains("unpaired high surrogate"));
        assert!(parse(r#""\uDC00""#)
            .unwrap_err()
            .to_string()
            .contains("unpaired low surrogate"));
    }

    #[test]
    fn enforces_nesting_limit_and_reports_input_byte_offset() {
        let accepted = format!("{}0{}", "[".repeat(128), "]".repeat(128));
        assert!(parse(&accepted).is_ok());
        let rejected = format!("{}0{}", "[".repeat(129), "]".repeat(129));
        assert!(parse(&rejected)
            .unwrap_err()
            .to_string()
            .contains("exceeds the nesting limit"));
        assert_eq!(
            parse_with_label("false x", "test JSON")
                .unwrap_err()
                .to_string(),
            "test JSON trailing data at byte 6"
        );
    }

    #[test]
    fn object_and_typed_accessors_keep_bundle_diagnostics() {
        let value = parse(r#"{"answer":42}"#).unwrap();
        assert_eq!(value.at("answer").unwrap().number().unwrap(), 42);
        assert!(value
            .at("missing")
            .unwrap_err()
            .to_string()
            .contains("missing field 'missing'"));
        assert!(value
            .at("answer")
            .unwrap()
            .string()
            .unwrap_err()
            .to_string()
            .contains("must be a string"));
    }
}
