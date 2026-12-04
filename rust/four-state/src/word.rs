use crate::{PackedValue, ValueError};

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
#[repr(u8)]
pub enum Logic {
    Zero = 0,
    One = 1,
    X = 2,
    Z = 3,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum Shift {
    Left,
    Right,
    ArithmeticRight,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum CaseMode {
    Exact,
    ZWildcard,
    XZWildcard,
}

/// Four-state packed word.
///
/// Each bit is encoded by the `meta` and `data` rails: `00=0`, `01=1`,
/// `10=X`, and `11=Z`.
#[derive(Clone, Debug)]
pub struct Word {
    width: u32,
    meta: PackedValue,
    data: PackedValue,
}

impl Word {
    pub const MAX_WIDTH: u32 = PackedValue::MAX_WIDTH as u32;

    pub fn new(width: u32, meta: PackedValue, data: PackedValue) -> Result<Self, ValueError> {
        let meta = if meta.width() == width as usize {
            meta
        } else {
            meta.resized(width as usize, false)?
        };
        let data = if data.width() == width as usize {
            data
        } else {
            data.resized(width as usize, false)?
        };
        Ok(Self { width, meta, data })
    }

    pub fn parse(bits: &str) -> Result<Self, ValueError> {
        let width = u32::try_from(bits.len())
            .map_err(|_| ValueError::invalid("packed value width outside profile limit"))?;
        let mut meta = PackedValue::new(width as usize, 0)?;
        let mut data = PackedValue::new(width as usize, 0)?;
        for (bit, digit) in bits.bytes().rev().enumerate() {
            match digit {
                b'0' => {}
                b'1' => data.set_bit(bit)?,
                b'X' | b'x' => meta.set_bit(bit)?,
                b'Z' | b'z' => {
                    meta.set_bit(bit)?;
                    data.set_bit(bit)?;
                }
                _ => return Err(ValueError::invalid("invalid four-state digit")),
            }
        }
        Self::new(width, meta, data)
    }

    pub fn width(&self) -> u32 {
        self.width
    }

    pub fn meta(&self) -> &PackedValue {
        &self.meta
    }

    pub fn data(&self) -> &PackedValue {
        &self.data
    }

    pub fn mask(&self) -> Result<PackedValue, ValueError> {
        PackedValue::all_ones(self.width as usize)
    }

    pub fn bits(&self) -> String {
        let mut result = vec![b'0'; self.width as usize];
        const DIGITS: &[u8; 4] = b"01xz";
        for bit in 0..self.width as usize {
            let code = ((self.meta.bit(bit).expect("word width is valid") as usize) << 1)
                | self.data.bit(bit).expect("word width is valid") as usize;
            result[self.width as usize - 1 - bit] = DIGITS[code];
        }
        String::from_utf8(result).expect("four-state output is ASCII")
    }

    pub fn resized(&self, width: u32, sign_extend: bool) -> Result<Self, ValueError> {
        Self::new(
            width,
            self.meta.resized(width as usize, sign_extend)?,
            self.data.resized(width as usize, sign_extend)?,
        )
    }

    pub fn slice(&self, least_bit: u32, width: u32) -> Result<Self, ValueError> {
        if width == 0 || least_bit >= self.width || width > self.width - least_bit {
            return Err(ValueError::invalid("four-state select is outside the word"));
        }
        Self::new(
            width,
            self.meta.slice(least_bit as usize, width as usize)?,
            self.data.slice(least_bit as usize, width as usize)?,
        )
    }
}

pub fn concatenate(high: Word, low: Word) -> Result<Word, ValueError> {
    let width = high.width + low.width;
    let meta = high
        .meta
        .resized(width as usize, false)?
        .shifted(low.width as usize, true, false)?
        .bit_or(&low.meta)?;
    let data = high
        .data
        .resized(width as usize, false)?
        .shifted(low.width as usize, true, false)?
        .bit_or(&low.data)?;
    Word::new(width, meta, data)
}

pub fn bit_not(value: Word) -> Result<Word, ValueError> {
    Word::new(value.width, value.meta.clone(), known_zero(&value))
}

pub fn bit_and(left: Word, right: Word) -> Result<Word, ValueError> {
    let width = common_width(&left, &right)?;
    let ones = known_one(&left).bit_and(&known_one(&right))?;
    let zeros = known_zero(&left).bit_or(&known_zero(&right))?;
    let meta = ones.bit_or(&zeros)?.bit_not()?;
    Word::new(width, meta, ones)
}

pub fn bit_or(left: Word, right: Word) -> Result<Word, ValueError> {
    let width = common_width(&left, &right)?;
    let ones = known_one(&left).bit_or(&known_one(&right))?;
    let zeros = known_zero(&left).bit_and(&known_zero(&right))?;
    let meta = ones.bit_or(&zeros)?.bit_not()?;
    Word::new(width, meta, ones)
}

pub fn bit_xor(left: Word, right: Word) -> Result<Word, ValueError> {
    let width = common_width(&left, &right)?;
    let meta = left.meta.bit_or(&right.meta)?;
    let data = left.data.bit_xor(&right.data)?.bit_and(&meta.bit_not()?)?;
    Word::new(width, meta, data)
}

pub fn truth(value: Word) -> Logic {
    if known_one(&value).any() {
        Logic::One
    } else if value.meta.any() {
        Logic::X
    } else {
        Logic::Zero
    }
}

pub fn logical_not(value: Word) -> Logic {
    invert(truth(value))
}

pub fn logical_and(left: Word, right: Word) -> Logic {
    let a = truth(left);
    let b = truth(right);
    if a == Logic::Zero || b == Logic::Zero {
        Logic::Zero
    } else if a == Logic::One && b == Logic::One {
        Logic::One
    } else {
        Logic::X
    }
}

pub fn logical_or(left: Word, right: Word) -> Logic {
    let a = truth(left);
    let b = truth(right);
    if a == Logic::One || b == Logic::One {
        Logic::One
    } else if a == Logic::Zero && b == Logic::Zero {
        Logic::Zero
    } else {
        Logic::X
    }
}

pub fn reduce_and(value: Word) -> Logic {
    if known_zero(&value).any() {
        Logic::Zero
    } else if value.meta.any() {
        Logic::X
    } else {
        Logic::One
    }
}

pub fn reduce_or(value: Word) -> Logic {
    truth(value)
}

pub fn reduce_xor(value: Word) -> Logic {
    if value.meta.any() {
        Logic::X
    } else if value.data.count_ones() & 1 != 0 {
        Logic::One
    } else {
        Logic::Zero
    }
}

pub fn packed_index(value: Word, signed_index: bool) -> Option<i64> {
    if value.meta.any() {
        return None;
    }
    let raw = &value.data;
    if signed_index && raw.bit(value.width as usize - 1).ok()? {
        let inverted = raw.bit_not().ok()?;
        if !inverted.fits(63) {
            return None;
        }
        return Some(-1_i64 - inverted.to_uint64().ok()? as i64);
    }
    if !raw.fits(63) {
        return None;
    }
    Some(raw.to_uint64().ok()? as i64)
}

pub fn offset_packed_index(base: i64, delta: i32) -> Option<i64> {
    if (delta > 0 && base > i64::MAX - i64::from(delta))
        || (delta < 0 && base < i64::MIN - i64::from(delta))
    {
        None
    } else {
        Some(base + i64::from(delta))
    }
}

pub fn offset_word_index(base: Word, signed_index: bool, delta: i32) -> Option<i64> {
    if let Some(signed_base) = packed_index(base.clone(), signed_index) {
        return offset_packed_index(signed_base, delta);
    }
    if base.meta.any() || (!signed_index && delta >= 0) {
        return None;
    }
    const WORK_WIDTH: usize = 66;
    let raw = base.data.resized(WORK_WIDTH, signed_index).ok()?;
    if base.width as usize > WORK_WIDTH
        && raw.resized(base.width as usize, signed_index).ok()? != base.data
    {
        return None;
    }
    let delta_value = PackedValue::from_signed(WORK_WIDTH, i64::from(delta)).ok()?;
    let sum = raw.add(&delta_value, false).ok()?;
    packed_index(
        Word::new(
            WORK_WIDTH as u32,
            PackedValue::new(WORK_WIDTH, 0).ok()?,
            sum,
        )
        .ok()?,
        signed_index,
    )
}

/// Resolve a selected result bit to its packed index delta.
///
/// Valid inputs have `width > 0` and `bit < width`, as in the C++ call sites.
pub fn indexed_result_delta(descending: bool, upward: bool, width: u32, bit: u32) -> i32 {
    let position = bit as i32;
    let span = width.wrapping_sub(1) as i32;
    if descending {
        if upward {
            position
        } else {
            position - span
        }
    } else if upward {
        span - position
    } else {
        -position
    }
}

pub fn shift(value: Word, distance: Word, direction: Shift) -> Result<Word, ValueError> {
    let width = value.width;
    if distance.meta.any() {
        return Word::new(width, value.mask()?, PackedValue::new(width as usize, 0)?);
    }
    let count = if distance.data.fits(64) {
        distance.data.to_uint64()?
    } else {
        u64::from(width)
    };
    let extend = direction == Shift::ArithmeticRight;
    if count >= u64::from(width) {
        return if extend {
            value.slice(width - 1, 1)?.resized(width, true)
        } else {
            Word::new(
                width,
                PackedValue::new(width as usize, 0)?,
                PackedValue::new(width as usize, 0)?,
            )
        };
    }
    let count = count as u32;
    if direction == Shift::Left {
        Word::new(
            width,
            value.meta.shifted(count as usize, true, false)?,
            value.data.shifted(count as usize, true, false)?,
        )
    } else {
        value.slice(count, width - count)?.resized(width, extend)
    }
}

pub fn add_subtract(left: Word, right: Word, subtract: bool) -> Result<Word, ValueError> {
    let width = common_width(&left, &right)?;
    if left.meta.any() || right.meta.any() {
        return Word::new(width, left.mask()?, PackedValue::new(width as usize, 0)?);
    }
    Word::new(
        width,
        PackedValue::new(width as usize, 0)?,
        left.data.add(&right.data, subtract)?,
    )
}

pub fn multiply(left: Word, right: Word) -> Result<Word, ValueError> {
    let width = common_width(&left, &right)?;
    if left.meta.any() || right.meta.any() {
        return Word::new(width, left.mask()?, PackedValue::new(width as usize, 0)?);
    }
    let data = if width <= 64 {
        PackedValue::new(
            width as usize,
            left.data.to_uint64()?.wrapping_mul(right.data.to_uint64()?),
        )?
    } else {
        let mut product = PackedValue::new(width as usize, 0)?;
        for bit in 0..width {
            if right.data.bit(bit as usize)? {
                product = product.add(&left.data.shifted(bit as usize, true, false)?, false)?;
            }
        }
        product
    };
    Word::new(width, PackedValue::new(width as usize, 0)?, data)
}

pub fn divide(
    left: Word,
    right: Word,
    signed_operands: bool,
    take_remainder: bool,
) -> Result<Word, ValueError> {
    let width = common_width(&left, &right)?;
    if left.meta.any() || right.meta.any() || !right.data.any() {
        return Word::new(width, left.mask()?, PackedValue::new(width as usize, 0)?);
    }
    let left_negative = signed_operands && left.data.bit(width as usize - 1)?;
    let right_negative = signed_operands && right.data.bit(width as usize - 1)?;
    let zero = PackedValue::new(width as usize, 0)?;
    let dividend = if left_negative {
        zero.add(&left.data, true)?
    } else {
        left.data
    };
    let divisor = if right_negative {
        zero.add(&right.data, true)?
    } else {
        right.data
    };
    let negate = if take_remainder {
        left_negative
    } else {
        left_negative != right_negative
    };
    let mut result;
    if width <= 64 {
        let a = dividend.to_uint64()?;
        let b = divisor.to_uint64()?;
        let raw = if take_remainder { a % b } else { a / b };
        result = PackedValue::new(width as usize, raw)?;
    } else {
        let mut quotient = PackedValue::new(width as usize, 0)?;
        let mut remainder = PackedValue::new(width as usize, 0)?;
        for bit in (0..width).rev() {
            remainder = remainder.shifted(1, true, false)?;
            if dividend.bit(bit as usize)? {
                remainder.set_bit(0)?;
            }
            if remainder.compare(&divisor, false) >= 0 {
                remainder = remainder.add(&divisor, true)?;
                quotient.set_bit(bit as usize)?;
            }
        }
        result = if take_remainder { remainder } else { quotient };
    }
    if negate {
        result = zero.add(&result, true)?;
    }
    Word::new(width, PackedValue::new(width as usize, 0)?, result)
}

pub fn less_than(left: Word, right: Word, signed_operands: bool) -> Result<Logic, ValueError> {
    common_width(&left, &right)?;
    if left.meta.any() || right.meta.any() {
        return Ok(Logic::X);
    }
    Ok(if left.data.compare(&right.data, signed_operands) == -1 {
        Logic::One
    } else {
        Logic::Zero
    })
}

pub fn equal(left: Word, right: Word) -> Result<Logic, ValueError> {
    common_width(&left, &right)?;
    let uncertain = left.meta.bit_or(&right.meta)?;
    let differing = left
        .data
        .bit_xor(&right.data)?
        .bit_and(&uncertain.bit_not()?)?;
    if differing.any() {
        Ok(Logic::Zero)
    } else if uncertain.any() {
        Ok(Logic::X)
    } else {
        Ok(Logic::One)
    }
}

pub fn wildcard_equal(left: Word, right: Word) -> Result<Logic, ValueError> {
    common_width(&left, &right)?;
    let required = right.mask()?.bit_and(&right.meta.bit_not()?)?;
    let differing = left.data.bit_xor(&right.data)?;
    if required
        .bit_and(&left.meta.bit_not()?)?
        .bit_and(&differing)?
        .any()
    {
        return Ok(Logic::Zero);
    }
    if required.bit_and(&left.meta)?.any() {
        Ok(Logic::X)
    } else {
        Ok(Logic::One)
    }
}

pub fn case_match(left: Word, right: Word, mode: CaseMode) -> Result<bool, ValueError> {
    common_width(&left, &right)?;
    let diff = left
        .meta
        .bit_xor(&right.meta)?
        .bit_or(&left.data.bit_xor(&right.data)?)?;
    let ignored = match mode {
        CaseMode::Exact => PackedValue::new(left.width as usize, 0)?,
        CaseMode::ZWildcard => left
            .meta
            .bit_and(&left.data)?
            .bit_or(&right.meta.bit_and(&right.data)?)?,
        CaseMode::XZWildcard => left.meta.bit_or(&right.meta)?,
    };
    Ok(!diff.bit_and(&ignored.bit_not()?)?.any())
}

pub fn conditional(condition: Word, when_true: Word, when_false: Word) -> Result<Word, ValueError> {
    let width = common_width(&when_true, &when_false)?;
    match truth(condition) {
        Logic::Zero => Ok(when_false),
        Logic::One => Ok(when_true),
        Logic::X | Logic::Z => {
            let ones = known_one(&when_true).bit_and(&known_one(&when_false))?;
            let zeros = known_zero(&when_true).bit_and(&known_zero(&when_false))?;
            Word::new(width, ones.bit_or(&zeros)?.bit_not()?, ones)
        }
    }
}

fn known_one(value: &Word) -> PackedValue {
    value
        .data
        .bit_and(&value.meta.bit_not().expect("valid packed width"))
        .expect("equal-width word rails")
}

fn known_zero(value: &Word) -> PackedValue {
    value
        .mask()
        .expect("valid word width")
        .bit_and(
            &value
                .data
                .bit_or(&value.meta)
                .expect("equal-width word rails")
                .bit_not()
                .expect("valid packed width"),
        )
        .expect("equal-width word rails")
}

fn common_width(left: &Word, right: &Word) -> Result<u32, ValueError> {
    if left.width != right.width {
        return Err(ValueError::invalid("four-state operand widths differ"));
    }
    Ok(left.width)
}

fn invert(value: Logic) -> Logic {
    match value {
        Logic::Zero => Logic::One,
        Logic::One => Logic::Zero,
        Logic::X | Logic::Z => Logic::X,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn signed_index_handles_minimum_and_overflow() {
        let min = Word::new(
            64,
            PackedValue::new(64, 0).unwrap(),
            PackedValue::from_signed(64, i64::MIN).unwrap(),
        )
        .unwrap();
        assert_eq!(packed_index(min, true), Some(i64::MIN));
    }

    #[test]
    fn index_offsets_use_checked_signed_arithmetic() {
        assert_eq!(offset_packed_index(i64::MAX, 1), None);
        assert_eq!(offset_packed_index(i64::MIN, -1), None);
        assert_eq!(offset_packed_index(i64::MIN, 1), Some(i64::MIN + 1));
    }
}
