use crate::{ErrorKind, ValueError};
use std::cmp::max;

/// Unsigned packed value with bit zero as the least-significant bit.
///
/// The low limb is inline, matching the C++ representation and avoiding a
/// heap allocation for values up to 64 bits. Higher limbs are little-endian.
#[derive(Clone, Debug)]
pub struct PackedValue {
    width: usize,
    low: u64,
    upper: Vec<u64>,
}

impl Default for PackedValue {
    fn default() -> Self {
        Self {
            width: 64,
            low: 0,
            upper: Vec::new(),
        }
    }
}

impl From<u64> for PackedValue {
    fn from(value: u64) -> Self {
        Self {
            width: 64,
            low: value,
            upper: Vec::new(),
        }
    }
}

impl PackedValue {
    pub const MAX_WIDTH: usize = 8192;

    pub fn new(width: usize, low: u64) -> Result<Self, ValueError> {
        let width = Self::checked_width(width)?;
        let mut result = Self {
            width,
            low,
            upper: vec![0; (width - 1) / 64],
        };
        let last = result.upper.len();
        let mask = result.high_mask();
        *result.word_mut(last).unwrap() &= mask;
        Ok(result)
    }

    pub fn from_signed(width: usize, value: i64) -> Result<Self, ValueError> {
        let mut result = Self::new(width, value as u64)?;
        if value < 0 {
            result.upper.fill(u64::MAX);
            let last = result.upper.len();
            let mask = result.high_mask();
            *result.word_mut(last).unwrap() &= mask;
        }
        Ok(result)
    }

    pub fn all_ones(width: usize) -> Result<Self, ValueError> {
        Self::from_signed(width, -1)
    }

    pub fn parse_unsigned(width: usize, digits: &str, base: u32) -> Result<Self, ValueError> {
        if digits.is_empty() || !matches!(base, 2 | 8 | 10 | 16) {
            return Err(ValueError::invalid(
                "empty numeric literal or unsupported radix",
            ));
        }
        let mut result = Self::new(width, 0)?;
        for digit in digits.chars() {
            let mut carry = digit_value(digit)? as u64;
            if carry >= base as u64 {
                return Err(ValueError::invalid("unsupported numeric literal"));
            }
            for index in 0..=result.upper.len() {
                let limb = result.word_mut(index).unwrap();
                let low = (*limb & 0xffff_ffff) * base as u64 + carry;
                let high = (*limb >> 32) * base as u64 + (low >> 32);
                *limb = (high << 32) | (low & 0xffff_ffff);
                carry = high >> 32;
            }
            let last = result.upper.len();
            if carry != 0 || (result.limb(last) & !result.high_mask()) != 0 {
                return Err(ValueError::invalid("out-of-range numeric literal"));
            }
        }
        Ok(result)
    }

    pub fn bit(&self, position: usize) -> Result<bool, ValueError> {
        if position >= self.width {
            return Err(ValueError::out_of_range("packed bit outside its width"));
        }
        let value = self.limb(position / 64);
        Ok((value & (1_u64 << (position % 64))) != 0)
    }

    pub fn set_bit(&mut self, position: usize) -> Result<(), ValueError> {
        if position >= self.width {
            return Err(ValueError::out_of_range("packed bit outside its width"));
        }
        *self.word_mut(position / 64).unwrap() |= 1_u64 << (position % 64);
        Ok(())
    }

    pub fn width(&self) -> usize {
        self.width
    }

    pub fn limb(&self, index: usize) -> u64 {
        match index {
            0 => self.low,
            n if n <= self.upper.len() => self.upper[n - 1],
            _ => 0,
        }
    }

    pub fn fits(&self, width: usize) -> bool {
        if width >= self.width {
            return true;
        }
        let index = width / 64;
        if (self.limb(index) >> (width % 64)) != 0 {
            return false;
        }
        ((index + 1)..=self.upper.len()).all(|i| self.limb(i) == 0)
    }

    pub fn any(&self) -> bool {
        !self.fits(0)
    }

    pub fn to_uint64(&self) -> Result<u64, ValueError> {
        if !self.fits(64) {
            return Err(ValueError::overflow(
                "packed value exceeds an unsigned 64-bit word",
            ));
        }
        Ok(self.low)
    }

    pub fn binary(&self, width: usize) -> Result<String, ValueError> {
        if !self.fits(width) {
            return Err(ValueError::overflow(
                "packed value exceeds its binary field width",
            ));
        }
        Self::checked_width(width)?;
        let mut bits = vec![b'0'; width];
        for i in 0..width.min(self.width) {
            if self.bit(i)? {
                bits[width - i - 1] = b'1';
            }
        }
        Ok(String::from_utf8(bits).expect("binary output is ASCII"))
    }

    pub fn hex(&self) -> String {
        const DIGITS: &[u8; 16] = b"0123456789abcdef";
        let nibbles = self.width.div_ceil(4);
        let mut result = String::with_capacity(nibbles);
        for nibble in (1..=nibbles).rev() {
            let position = (nibble - 1) * 4;
            let value = ((self.limb(position / 64) >> (position % 64)) & 0xf) as usize;
            if value != 0 || !result.is_empty() {
                result.push(DIGITS[value] as char);
            }
        }
        if result.is_empty() {
            result.push('0');
        }
        result
    }

    pub fn decimal(&self) -> String {
        if self.fits(64) {
            return self.low.to_string();
        }
        const BASE: u64 = 1_000_000_000;
        let mut digits = vec![0_u32];
        for position in (0..self.width).rev() {
            let mut carry = u64::from(self.bit(position).expect("position is in range"));
            for digit in &mut digits {
                let next = u64::from(*digit) * 2 + carry;
                *digit = (next % BASE) as u32;
                carry = next / BASE;
            }
            if carry != 0 {
                digits.push(carry as u32);
            }
        }
        let mut result = digits.last().copied().unwrap_or(0).to_string();
        for digit in digits.iter().rev().skip(1) {
            let group = digit.to_string();
            result.push_str(&"0".repeat(9 - group.len()));
            result.push_str(&group);
        }
        result
    }

    pub fn from_limbs<F>(width: usize, mut read: F) -> Result<Self, ValueError>
    where
        F: FnMut(usize) -> u64,
    {
        let mut result = Self::new(width, 0)?;
        for i in 0..=result.upper.len() {
            *result.word_mut(i).unwrap() = read(i);
        }
        let last = result.upper.len();
        if (result.limb(last) & !result.high_mask()) != 0 {
            return Err(ValueError::invalid("packed limb padding exceeds its width"));
        }
        Ok(result)
    }

    pub fn resized(&self, width: usize, sign_extend: bool) -> Result<Self, ValueError> {
        if width == self.width {
            return Ok(self.clone());
        }
        let fill = sign_extend && self.bit(self.width - 1)?;
        let mut result = Self::new(width, 0)?;
        for i in 0..=result.upper.len() {
            let value = if i <= self.upper.len() {
                self.limb(i)
            } else if fill {
                u64::MAX
            } else {
                0
            };
            *result.word_mut(i).unwrap() = value;
        }
        if fill && width > self.width {
            let source_top = self.upper.len();
            *result.word_mut(source_top).unwrap() |= !self.high_mask();
        }
        result.trim();
        Ok(result)
    }

    pub fn slice(&self, offset: usize, width: usize) -> Result<Self, ValueError> {
        if offset > self.width || width > self.width - offset {
            return Err(ValueError::out_of_range("packed slice outside its width"));
        }
        let mut result = Self::new(width, 0)?;
        let shift = offset % 64;
        for i in 0..=result.upper.len() {
            let from = i + offset / 64;
            let mut value = self.limb(from) >> shift;
            if shift != 0 {
                value |= self.limb(from + 1) << (64 - shift);
            }
            *result.word_mut(i).unwrap() = value;
        }
        result.trim();
        Ok(result)
    }

    pub fn shifted(
        &self,
        distance: usize,
        left: bool,
        sign_fill: bool,
    ) -> Result<Self, ValueError> {
        if distance == 0 {
            return Ok(self.clone());
        }
        if distance >= self.width {
            return if sign_fill {
                Self::all_ones(self.width)
            } else {
                Self::new(self.width, 0)
            };
        }
        let mut result = Self::new(self.width, 0)?;
        let displacement = distance / 64;
        let shift = distance % 64;
        let extended = |i: usize| {
            if !sign_fill || i < self.upper.len() {
                self.limb(i)
            } else if i == self.upper.len() {
                self.limb(i) | !self.high_mask()
            } else {
                u64::MAX
            }
        };
        for i in 0..=self.upper.len() {
            let value = if left {
                if i < displacement {
                    0
                } else {
                    let from = i - displacement;
                    let mut value = self.limb(from) << shift;
                    if shift != 0 && from != 0 {
                        value |= self.limb(from - 1) >> (64 - shift);
                    }
                    value
                }
            } else {
                let from = i + displacement;
                let mut value = extended(from) >> shift;
                if shift != 0 {
                    value |= extended(from + 1) << (64 - shift);
                }
                value
            };
            *result.word_mut(i).unwrap() = value;
        }
        result.trim();
        Ok(result)
    }

    pub fn count_ones(&self) -> usize {
        (0..=self.upper.len())
            .map(|i| self.limb(i).count_ones() as usize)
            .sum()
    }

    /// Evaluate a supported unary reduction (`&`, `~&`, `|`, `~|`, `^`,
    /// `~^`, or `^~`). The operator must be one of these non-empty strings.
    pub fn reduce(&self, op: &str) -> bool {
        assert!(!op.is_empty(), "reduction operator must not be empty");
        let bytes = op.as_bytes();
        let inverted = bytes[0] == b'~' || op == "^~";
        let kind = if bytes[0] == b'~' { bytes[1] } else { bytes[0] };
        let result = match kind {
            b'|' => self.any(),
            b'&' => self.count_ones() == self.width,
            b'^' => self.count_ones() & 1 != 0,
            _ => self.count_ones() & 1 != 0,
        };
        result != inverted
    }

    pub fn compare(&self, other: &Self, signed_values: bool) -> i32 {
        if signed_values && self.width == other.width {
            let negative = self.bit(self.width - 1).expect("nonzero packed width");
            let other_negative = other.bit(other.width - 1).expect("nonzero packed width");
            if negative != other_negative {
                return if negative { -1 } else { 1 };
            }
        }
        let limbs = max(self.upper.len(), other.upper.len()) + 1;
        for i in (0..limbs).rev() {
            let a = self.limb(i);
            let b = other.limb(i);
            if a != b {
                return if a < b { -1 } else { 1 };
            }
        }
        0
    }

    pub fn bit_not(&self) -> Result<Self, ValueError> {
        let mut result = Self::new(self.width, 0)?;
        for i in 0..=self.upper.len() {
            *result.word_mut(i).unwrap() = !self.limb(i);
        }
        result.trim();
        Ok(result)
    }

    pub fn bit_and(&self, other: &Self) -> Result<Self, ValueError> {
        self.bitwise(other, |a, b| a & b)
    }

    pub fn bit_or(&self, other: &Self) -> Result<Self, ValueError> {
        self.bitwise(other, |a, b| a | b)
    }

    pub fn bit_xor(&self, other: &Self) -> Result<Self, ValueError> {
        self.bitwise(other, |a, b| a ^ b)
    }

    pub fn add(&self, other: &Self, subtract: bool) -> Result<Self, ValueError> {
        let width = max(self.width, other.width);
        let mut result = Self::new(width, 0)?;
        let mut carry = subtract;
        for i in 0..=result.upper.len() {
            let a = self.limb(i);
            let b = if subtract {
                !other.limb(i)
            } else {
                other.limb(i)
            };
            let sum = a.wrapping_add(b);
            let next = sum.wrapping_add(u64::from(carry));
            carry = sum < a || next < sum;
            *result.word_mut(i).unwrap() = next;
        }
        result.trim();
        Ok(result)
    }

    pub fn multiply(&self, other: &Self) -> Result<Self, ValueError> {
        if self.width <= 64 {
            return Self::new(self.width, self.low.wrapping_mul(other.low));
        }
        let mut result = Self::new(self.width, 0)?;
        for i in 0..self.width.min(other.width) {
            if other.bit(i)? {
                result = result.add(&self.shifted(i, true, false)?, false)?;
            }
        }
        Ok(result)
    }

    pub fn quotient_or_remainder(
        &self,
        divisor: &Self,
        remainder: bool,
        signed_values: bool,
    ) -> Result<Self, ValueError> {
        if !divisor.any() {
            return Err(ValueError::domain("division by zero"));
        }
        let zero = Self::new(self.width, 0)?;
        let negative_a = signed_values && self.bit(self.width - 1)?;
        let negative_b = signed_values && divisor.bit(divisor.width - 1)?;
        let mut a = if negative_a {
            zero.add(self, true)?
        } else {
            self.clone()
        };
        let b = if negative_b {
            zero.add(divisor, true)?
        } else {
            divisor.clone()
        };
        let mut quotient = Self::new(self.width, 0)?;
        if a.fits(64) && b.fits(64) {
            quotient = Self::new(self.width, a.low / b.low)?;
            a = Self::new(self.width, a.low % b.low)?;
        } else {
            for i in (0..self.width).rev() {
                if a.shifted(i, false, false)?.compare(&b, false) >= 0 {
                    let shifted_b = b.shifted(i, true, false)?;
                    a = a.add(&shifted_b, true)?;
                    quotient.set_bit(i)?;
                }
            }
        }
        if remainder {
            if negative_a {
                zero.add(&a, true)
            } else {
                Ok(a)
            }
        } else if negative_a != negative_b {
            zero.add(&quotient, true)
        } else {
            Ok(quotient)
        }
    }

    fn bitwise<F>(&self, other: &Self, operation: F) -> Result<Self, ValueError>
    where
        F: Fn(u64, u64) -> u64,
    {
        let width = max(self.width, other.width);
        let mut result = Self::new(width, 0)?;
        for i in 0..=result.upper.len() {
            *result.word_mut(i).unwrap() = operation(self.limb(i), other.limb(i));
        }
        Ok(result)
    }

    fn checked_width(width: usize) -> Result<usize, ValueError> {
        if width == 0 || width > Self::MAX_WIDTH {
            return Err(ValueError::invalid(
                "packed value width outside profile limit",
            ));
        }
        Ok(width)
    }

    fn high_mask(&self) -> u64 {
        u64::MAX >> ((64 - (self.width % 64)) % 64)
    }

    fn trim(&mut self) {
        let last = self.upper.len();
        let mask = self.high_mask();
        *self.word_mut(last).unwrap() &= mask;
    }

    fn word_mut(&mut self, index: usize) -> Option<&mut u64> {
        match index {
            0 => Some(&mut self.low),
            n if n <= self.upper.len() => Some(&mut self.upper[n - 1]),
            _ => None,
        }
    }
}

impl PartialEq for PackedValue {
    fn eq(&self, other: &Self) -> bool {
        self.compare(other, false) == 0
    }
}

impl Eq for PackedValue {}

fn digit_value(digit: char) -> Result<u32, ValueError> {
    match digit {
        '0'..='9' => Ok(digit as u32 - '0' as u32),
        'a'..='f' => Ok(digit as u32 - 'a' as u32 + 10),
        'A'..='F' => Ok(digit as u32 - 'A' as u32 + 10),
        _ => Err(ValueError::new(
            ErrorKind::InvalidArgument,
            "unsupported numeric literal digit",
        )),
    }
}

/// The bit count needed to represent every value from zero through `value`.
pub fn ceiling_log2(value: &PackedValue) -> Result<usize, ValueError> {
    if !value.any() {
        return Ok(0);
    }
    let one = PackedValue::new(value.width(), 1)?;
    let preceding = value.add(&one, true)?;
    let mut bit = preceding.width();
    while bit != 0 && !preceding.bit(bit - 1)? {
        bit -= 1;
    }
    Ok(bit)
}
