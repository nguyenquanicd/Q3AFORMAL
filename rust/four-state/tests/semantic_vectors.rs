use q3aformal_four_state::*;

fn word(text: &str) -> Word {
    Word::parse(text).unwrap()
}

#[test]
fn cpp_oracle_vectors_match_packed_and_four_state_operations() {
    let parsed = PackedValue::parse_unsigned(65, "18446744073709551617", 10).unwrap();
    assert_eq!(parsed.hex(), "10000000000000001");
    assert_eq!(parsed.decimal(), "18446744073709551617");
    assert_eq!(parsed.binary(65).unwrap(), format!("1{}1", "0".repeat(63)));

    let carry = PackedValue::new(65, u64::MAX)
        .unwrap()
        .add(&PackedValue::new(65, 1).unwrap(), false)
        .unwrap();
    assert_eq!(carry.hex(), "10000000000000000");

    let product = PackedValue::new(65, u64::MAX)
        .unwrap()
        .multiply(&PackedValue::new(65, 2).unwrap())
        .unwrap();
    assert_eq!(product.hex(), "1fffffffffffffffe");

    let sign_extended = PackedValue::from_signed(65, -1)
        .unwrap()
        .resized(130, true)
        .unwrap();
    assert_eq!(sign_extended.hex(), format!("3{}", "f".repeat(32)));
    assert_eq!(
        sign_extended.decimal(),
        "1361129467683753853853498429727072845823"
    );

    let parsed_word = word("xz01");
    assert_eq!(parsed_word.bits(), "xz01");
    assert_eq!(truth(parsed_word.clone()), Logic::One);
    assert_eq!(reduce_and(parsed_word.clone()), Logic::Zero);
    assert_eq!(reduce_or(parsed_word.clone()), Logic::One);
    assert_eq!(reduce_xor(parsed_word), Logic::X);

    assert_eq!(bit_and(word("10xz"), word("01zx")).unwrap().bits(), "00xx");
    assert_eq!(bit_or(word("10xz"), word("01zx")).unwrap().bits(), "11xx");
    assert_eq!(bit_xor(word("10xz"), word("01zx")).unwrap().bits(), "11xx");
    assert_eq!(logical_and(word("0x"), word("xz")), Logic::X);
    assert_eq!(logical_or(word("1x"), word("xz")), Logic::One);

    assert_eq!(
        add_subtract(word("1111"), word("0001"), false)
            .unwrap()
            .bits(),
        "0000"
    );
    assert_eq!(
        add_subtract(word("0000"), word("0001"), true)
            .unwrap()
            .bits(),
        "1111"
    );
    assert_eq!(multiply(word("1111"), word("0010")).unwrap().bits(), "1110");
    assert_eq!(
        divide(word("1101"), word("0011"), true, false)
            .unwrap()
            .bits(),
        "1111"
    );
    assert_eq!(
        divide(word("1101"), word("0011"), true, true)
            .unwrap()
            .bits(),
        "0000"
    );

    assert_eq!(
        less_than(word("1101"), word("0011"), true).unwrap(),
        Logic::One
    );
    assert_eq!(equal(word("10xz"), word("10xz")).unwrap(), Logic::X);
    assert_eq!(
        wildcard_equal(word("10xz"), word("1011")).unwrap(),
        Logic::X
    );
    assert!(!case_match(word("10xz"), word("1011"), CaseMode::Exact).unwrap());
    assert!(!case_match(word("10xz"), word("1011"), CaseMode::ZWildcard).unwrap());
    assert!(case_match(word("10xz"), word("1011"), CaseMode::XZWildcard).unwrap());

    assert_eq!(
        conditional(word("x"), word("10xz"), word("11zz"))
            .unwrap()
            .bits(),
        "1xxx"
    );
    assert_eq!(
        shift(word("x101"), word("0010"), Shift::Left)
            .unwrap()
            .bits(),
        "0100"
    );
    assert_eq!(
        shift(word("x101"), word("0010"), Shift::ArithmeticRight)
            .unwrap()
            .bits(),
        "xxx1"
    );
    assert_eq!(concatenate(word("xz"), word("01")).unwrap().bits(), "xz01");
    assert_eq!(word("xz0110").slice(1, 3).unwrap().bits(), "011");
}

#[test]
fn packed_value_boundaries_cover_inline_and_maximum_widths() {
    let one = PackedValue::all_ones(1).unwrap();
    assert_eq!(one.width(), 1);
    assert_eq!(one.count_ones(), 1);
    assert_eq!(one.hex(), "1");

    let sixty_four = PackedValue::all_ones(64).unwrap();
    assert_eq!(sixty_four.count_ones(), 64);
    assert_eq!(sixty_four.limb(0), u64::MAX);
    assert_eq!(sixty_four.limb(1), 0);

    let sixty_five = PackedValue::all_ones(65).unwrap();
    assert_eq!(sixty_five.count_ones(), 65);
    assert_eq!(sixty_five.limb(0), u64::MAX);
    assert_eq!(sixty_five.limb(1), 1);

    let maximum = PackedValue::all_ones(8192).unwrap();
    assert_eq!(maximum.count_ones(), 8192);
    assert_eq!(maximum.hex().len(), 2048);
    assert!(maximum.hex().bytes().all(|digit| digit == b'f'));
    assert!(maximum.bit(0).unwrap());
    assert!(maximum.bit(8191).unwrap());
    assert_eq!(maximum.binary(8192).unwrap().len(), 8192);
    assert!(PackedValue::new(3, 7).unwrap().reduce("?"));
}

#[test]
fn packed_value_preserves_limb_parse_slice_resize_and_shift_rules() {
    assert_eq!(
        PackedValue::parse_unsigned(16, "ff", 16).unwrap().hex(),
        "ff"
    );
    assert_eq!(
        PackedValue::parse_unsigned(16, "377", 8).unwrap().hex(),
        "ff"
    );
    assert_eq!(
        PackedValue::parse_unsigned(16, "11111111", 2)
            .unwrap()
            .hex(),
        "ff"
    );

    let crossing = PackedValue::from_limbs(130, |index| match index {
        0 => 0x0123_4567_89ab_cdef,
        1 => 0xfedc_ba98_7654_3210,
        2 => 0x2,
        _ => 0,
    })
    .unwrap();
    assert_eq!(crossing.slice(60, 12).unwrap().hex(), "100");
    assert_eq!(
        crossing.slice(64, 64).unwrap().limb(0),
        0xfedc_ba98_7654_3210
    );

    let negative = PackedValue::from_signed(5, -1).unwrap();
    assert_eq!(
        negative.resized(7, true).unwrap().binary(7).unwrap(),
        "1111111"
    );
    assert_eq!(
        negative.resized(7, false).unwrap().binary(7).unwrap(),
        "0011111"
    );
    assert_eq!(
        PackedValue::new(65, 1)
            .unwrap()
            .shifted(64, true, false)
            .unwrap()
            .hex(),
        "10000000000000000"
    );
    assert_eq!(
        PackedValue::from_signed(65, -1)
            .unwrap()
            .shifted(64, false, true)
            .unwrap()
            .hex(),
        "1ffffffffffffffff"
    );
}

#[test]
fn packed_arithmetic_wraps_and_divides_at_declared_width() {
    let max = PackedValue::all_ones(65).unwrap();
    let one = PackedValue::new(65, 1).unwrap();
    assert_eq!(max.add(&one, false).unwrap().hex(), "0");
    assert_eq!(
        one.add(&PackedValue::new(65, 2).unwrap(), true)
            .unwrap()
            .hex(),
        "1ffffffffffffffff"
    );

    let numerator = PackedValue::parse_unsigned(65, "18446744073709551633", 10).unwrap();
    let divisor = PackedValue::new(65, 3).unwrap();
    assert_eq!(
        numerator
            .quotient_or_remainder(&divisor, false, false)
            .unwrap()
            .decimal(),
        "6148914691236517211"
    );
    assert_eq!(
        numerator
            .quotient_or_remainder(&divisor, true, false)
            .unwrap()
            .decimal(),
        "0"
    );

    let dividend = PackedValue::from_signed(8, -13).unwrap();
    let divisor = PackedValue::from_signed(8, 3).unwrap();
    assert_eq!(
        dividend
            .quotient_or_remainder(&divisor, false, true)
            .unwrap()
            .hex(),
        "fc"
    );
    assert_eq!(
        dividend
            .quotient_or_remainder(&divisor, true, true)
            .unwrap()
            .hex(),
        "ff"
    );

    let minimum = PackedValue::from_signed(8, -128).unwrap();
    let negative_one = PackedValue::all_ones(8).unwrap();
    assert_eq!(
        minimum
            .quotient_or_remainder(&negative_one, false, true)
            .unwrap()
            .hex(),
        "80"
    );
    assert_eq!(
        minimum
            .quotient_or_remainder(&negative_one, true, true)
            .unwrap()
            .hex(),
        "0"
    );
}

#[test]
fn four_state_rails_and_operator_corner_cases_are_preserved() {
    let high_z = word("z");
    assert_eq!(truth(high_z.clone()), Logic::X);
    assert_eq!(bit_not(high_z.clone()).unwrap().bits(), "x");
    assert_eq!(
        shift(high_z.clone(), word("1"), Shift::ArithmeticRight)
            .unwrap()
            .bits(),
        "z"
    );
    assert_eq!(shift(high_z, word("1"), Shift::Right).unwrap().bits(), "0");

    assert_eq!(bit_and(word("0x"), word("1z")).unwrap().bits(), "0x");
    assert_eq!(bit_or(word("1x"), word("0z")).unwrap().bits(), "1x");
    assert_eq!(bit_xor(word("1x"), word("0z")).unwrap().bits(), "1x");
    assert_eq!(logical_not(word("xz")), Logic::X);
    assert_eq!(reduce_and(word("0x")), Logic::Zero);
    assert_eq!(reduce_and(word("11")), Logic::One);
    assert_eq!(reduce_xor(word("11")), Logic::Zero);

    assert_eq!(
        divide(word("10x1"), word("0010"), false, false)
            .unwrap()
            .bits(),
        "xxxx"
    );
    assert_eq!(
        divide(word("1010"), word("0000"), false, true)
            .unwrap()
            .bits(),
        "xxxx"
    );
    assert_eq!(less_than(word("1x"), word("01"), false).unwrap(), Logic::X);
    assert_eq!(equal(word("00"), word("0z")).unwrap(), Logic::X);
    assert_eq!(equal(word("10"), word("00")).unwrap(), Logic::Zero);
    assert_eq!(wildcard_equal(word("xz"), word("xx")).unwrap(), Logic::One);
    assert_eq!(
        shift(word("1010"), word("xxxx"), Shift::Right)
            .unwrap()
            .bits(),
        "xxxx"
    );
    assert_eq!(
        shift(word("z010"), word("1111"), Shift::ArithmeticRight)
            .unwrap()
            .bits(),
        "zzzz"
    );
    assert_eq!(
        shift(word("1010"), word("1111"), Shift::Left)
            .unwrap()
            .bits(),
        "0000"
    );
}

#[test]
fn errors_retain_categories_and_messages() {
    let error = PackedValue::new(0, 0).unwrap_err();
    assert_eq!(error.kind, ErrorKind::InvalidArgument);
    assert_eq!(
        error.to_string(),
        "packed value width outside profile limit"
    );
    assert_eq!(
        PackedValue::new(8193, 0).unwrap_err().kind,
        ErrorKind::InvalidArgument
    );
    assert_eq!(
        PackedValue::parse_unsigned(8, "", 10).unwrap_err().kind,
        ErrorKind::InvalidArgument
    );
    assert_eq!(
        PackedValue::parse_unsigned(8, "8", 8)
            .unwrap_err()
            .to_string(),
        "unsupported numeric literal"
    );
    assert_eq!(
        PackedValue::parse_unsigned(4, "10000", 2)
            .unwrap_err()
            .to_string(),
        "out-of-range numeric literal"
    );
    assert_eq!(
        PackedValue::new(1, 0).unwrap().bit(1).unwrap_err().kind,
        ErrorKind::OutOfRange
    );
    assert_eq!(
        PackedValue::all_ones(65)
            .unwrap()
            .to_uint64()
            .unwrap_err()
            .kind,
        ErrorKind::Overflow
    );
    assert_eq!(
        PackedValue::new(8, 1)
            .unwrap()
            .slice(8, 0)
            .unwrap_err()
            .kind,
        ErrorKind::InvalidArgument
    );
    assert_eq!(
        word("1").slice(0, 0).unwrap_err().to_string(),
        "four-state select is outside the word"
    );
    assert_eq!(
        Word::parse("").unwrap_err().kind,
        ErrorKind::InvalidArgument
    );
    assert_eq!(
        Word::parse("10q").unwrap_err().to_string(),
        "invalid four-state digit"
    );
    assert_eq!(
        PackedValue::new(8, 4)
            .unwrap()
            .quotient_or_remainder(&PackedValue::new(8, 0).unwrap(), false, false)
            .unwrap_err()
            .kind,
        ErrorKind::Domain
    );
    assert_eq!(
        add_subtract(word("1"), word("00"), false)
            .unwrap_err()
            .to_string(),
        "four-state operand widths differ"
    );
}

#[test]
fn indexed_select_math_handles_signed_and_unsigned_bounds() {
    assert_eq!(packed_index(word("11111111"), true), Some(-1));
    assert_eq!(packed_index(word("11111111"), false), Some(255));
    assert_eq!(packed_index(word("x"), false), None);
    assert_eq!(offset_packed_index(i64::MAX, 1), None);
    assert_eq!(offset_packed_index(i64::MIN, -1), None);
    assert_eq!(
        offset_word_index(word("1111111111111111"), true, 1),
        Some(0)
    );
    let near_signed_limit = Word::new(
        64,
        PackedValue::new(64, 0).unwrap(),
        PackedValue::new(64, 0x8000_0000_0000_0005).unwrap(),
    )
    .unwrap();
    assert_eq!(
        offset_word_index(near_signed_limit, false, -10),
        Some(i64::MAX - 4)
    );
    assert_eq!(indexed_result_delta(true, true, 8, 2), 2);
    assert_eq!(indexed_result_delta(true, false, 8, 2), -5);
    assert_eq!(indexed_result_delta(false, true, 8, 2), 5);
    assert_eq!(indexed_result_delta(false, false, 8, 2), -2);
}

#[test]
fn constructors_and_case_modes_keep_width_and_unknown_rules() {
    let extended = Word::new(
        4,
        PackedValue::new(2, 2).unwrap(),
        PackedValue::new(2, 1).unwrap(),
    )
    .unwrap();
    assert_eq!(extended.bits(), "00x1");

    assert!(!case_match(word("xz"), word("zx"), CaseMode::Exact).unwrap());
    assert!(!case_match(word("xz"), word("00"), CaseMode::ZWildcard).unwrap());
    assert!(case_match(word("xz"), word("00"), CaseMode::XZWildcard).unwrap());
    assert_eq!(
        conditional(word("1"), word("1010"), word("xxxx"))
            .unwrap()
            .bits(),
        "1010"
    );
    assert_eq!(
        conditional(word("0"), word("1010"), word("xxxx"))
            .unwrap()
            .bits(),
        "xxxx"
    );
    assert_eq!(
        concatenate(word(&"1".repeat(8192)), word("0"))
            .unwrap_err()
            .to_string(),
        "packed value width outside profile limit"
    );
}
