use q3aformal_four_state::{
    Logic, PackedValue, Word, bit_and, bit_not, bit_or, bit_xor, conditional, equal, logical_and,
    logical_not, logical_or,
};
use q3aformal_model::{TIRModule, TypedExpression, serialize_tir};
use q3aformal_sat::sha256_hex;
use std::collections::{BTreeMap, HashMap, HashSet, VecDeque};
use std::ffi::OsString;
use std::io::Write;
use std::path::Path;
use std::process::ExitCode;

pub fn try_run(arguments: &[OsString]) -> Option<ExitCode> {
    let [command, project, tail @ ..] = arguments else {
        return None;
    };
    let (model, manifest_digest) =
        q3aformal_source_manager::lower_four_state_project(Path::new(project))?;
    let tir = serialize_tir(&model);
    let mut output = match command.to_str()? {
        "dev-lower-four-state" if tail.is_empty() => tir,
        "dev-eval-four-state" => {
            let mut inputs = BTreeMap::new();
            for input in tail.chunks(3) {
                let [flag, name, bits] = input else {
                    return None;
                };
                if flag != "--input"
                    || inputs
                        .insert(name.to_str()?, Word::parse(bits.to_str()?).ok()?)
                        .is_some()
                {
                    return None;
                }
            }
            let signals = evaluate_combinational(&model, inputs)?
                .into_iter()
                .map(|(name, value)| format!("\"{name}\":\"{}\"", value.bits()))
                .collect::<Vec<_>>()
                .join(",");
            format!(
                "{{\"schema_version\":1,\"status\":\"EVALUATED\",\"exit_code\":0,\"profile\":\"{}\",\"manifest_sha256\":\"{manifest_digest}\",\"model_sha256\":\"{}\",\"signals\":{{{signals}}}}}",
                model.semantic_profile,
                sha256_hex(tir.as_bytes()).ok()?,
            )
        }
        _ => return None,
    };
    if cfg!(windows) {
        output.push_str("\r\n");
    } else {
        output.push('\n');
    }
    std::io::stdout().lock().write_all(output.as_bytes()).ok()?;
    Some(ExitCode::SUCCESS)
}

fn evaluate_combinational<'a>(
    model: &'a TIRModule,
    mut values: BTreeMap<&'a str, Word>,
) -> Option<BTreeMap<&'a str, Word>> {
    if !model.properties.is_empty()
        || !model.clocks.is_empty()
        || !model.next_state_equations.is_empty()
        || !model.four_state_async_resets.is_empty()
    {
        return None;
    }
    let mut input_count = 0;
    for signal in &model.signals {
        if !signal
            .name
            .bytes()
            .all(|byte| byte.is_ascii_alphanumeric() || matches!(byte, b'_' | b'$'))
        {
            return None;
        }
        if signal.role == "input" {
            input_count += 1;
            if u64::from(values.get(signal.name.as_str())?.width()) != signal.width {
                return None;
            }
        }
    }
    if values.len() != input_count {
        return None;
    }
    let equations = &model.combinational_equations;
    let mut dependents = HashMap::<&str, Vec<usize>>::new();
    let mut pending = Vec::with_capacity(equations.len());
    let mut ready = VecDeque::new();
    for (index, equation) in equations.iter().enumerate() {
        let mut dependencies = HashSet::new();
        expression_signals(&equation.expression, &mut dependencies);
        dependencies.retain(|name| !values.contains_key(name));
        for &dependency in &dependencies {
            dependents.entry(dependency).or_default().push(index);
        }
        pending.push(dependencies.len());
        if dependencies.is_empty() {
            ready.push_back(index);
        }
    }
    while let Some(index) = ready.pop_front() {
        let equation = &equations[index];
        let value = evaluate(&equation.expression, &values)?;
        if u64::from(value.width()) != equation.target_width
            || values.insert(equation.target.as_str(), value).is_some()
        {
            return None;
        }
        for next in dependents
            .remove(equation.target.as_str())
            .unwrap_or_default()
        {
            pending[next] -= 1;
            if pending[next] == 0 {
                ready.push_back(next);
            }
        }
    }
    (values.len() == model.signals.len()).then_some(values)
}

fn expression_signals<'a>(expression: &'a TypedExpression, dependencies: &mut HashSet<&'a str>) {
    if expression.kind == "signal" {
        dependencies.insert(&expression.value);
    }
    for operand in &expression.operands {
        expression_signals(operand, dependencies);
    }
}

fn evaluate(expression: &TypedExpression, values: &BTreeMap<&str, Word>) -> Option<Word> {
    let width = u32::try_from(expression.width)
        .ok()
        .filter(|width| (1..=64).contains(width))?;
    if expression.is_signed {
        return None;
    }
    let read = |operand| evaluate(operand, values);
    let value = match (expression.kind.as_str(), expression.operands.as_slice()) {
        ("signal", []) => values.get(expression.value.as_str())?.clone(),
        ("literal" | "constant", []) => literal(&expression.value, width)?,
        ("unary", [operand]) => match expression.value.as_str() {
            "~" => bit_not(read(operand)?).ok()?,
            "!" => logic(logical_not(read(operand)?))?,
            _ => return None,
        },
        ("binary", [left, right]) => {
            let left = read(left)?;
            let right = read(right)?;
            let op = expression.value.as_str();
            if op == "&&" || op == "||" {
                logic(if op == "&&" {
                    logical_and(left, right)
                } else {
                    logical_or(left, right)
                })?
            } else {
                let common = left.width().max(right.width());
                let left = left.resized(common, false).ok()?;
                let right = right.resized(common, false).ok()?;
                match op {
                    "&" => bit_and(left, right).ok()?,
                    "|" => bit_or(left, right).ok()?,
                    "^" => bit_xor(left, right).ok()?,
                    "~^" | "^~" => bit_not(bit_xor(left, right).ok()?).ok()?,
                    "==" | "!=" => {
                        let comparison = equal(left, right).ok()?;
                        let matched = logic(comparison)?;
                        if op == "==" {
                            matched
                        } else {
                            logic(logical_not(matched))?
                        }
                    }
                    "===" | "!==" => Word::parse(
                        if (left.meta() == right.meta() && left.data() == right.data())
                            == (op == "===")
                        {
                            "1"
                        } else {
                            "0"
                        },
                    )
                    .ok()?,
                    _ => return None,
                }
            }
        }
        ("conditional", [condition, yes, no]) => {
            conditional(read(condition)?, read(yes)?, read(no)?).ok()?
        }
        ("assignment_resize", [value]) => read(value)?.resized(width, false).ok()?,
        _ => return None,
    };
    (value.width() == width).then_some(value)
}

fn literal(text: &str, width: u32) -> Option<Word> {
    let (_, based) = text.split_once('\'')?;
    let digits = based.get(1..)?.replace('_', "");
    let base = based.as_bytes().first()?.to_ascii_lowercase();
    if base == b'b' {
        let fill = match digits.chars().next()?.to_ascii_lowercase() {
            'x' => 'x',
            'z' => 'z',
            _ => '0',
        };
        let padding = (width as usize).checked_sub(digits.len())?;
        return Word::parse(&format!("{}{digits}", fill.to_string().repeat(padding))).ok();
    }
    let radix = match base {
        b'o' => 8,
        b'd' => 10,
        b'h' => 16,
        _ => return None,
    };
    let bits = PackedValue::parse_unsigned(width as usize, &digits, radix)
        .ok()?
        .to_uint64()
        .ok()?;
    Word::parse(&format!("{bits:0width$b}", width = width as usize)).ok()
}

fn logic(value: Logic) -> Option<Word> {
    Word::parse(match value {
        Logic::Zero => "0",
        Logic::One => "1",
        Logic::X => "x",
        Logic::Z => "z",
    })
    .ok()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn same_sample_disable_masks_only_a_definite_one() {
        let project = Path::new(env!("CARGO_MANIFEST_DIR"))
            .join("tests/fixtures/four-state-guard/project.q3a");
        let (model, _) = q3aformal_source_manager::lower_four_state_project(&project).unwrap();
        for (reset, expected_direct, expected_overlap) in [
            ("0", "0", "0"),
            ("1", "1", "1"),
            ("x", "0", "1"),
            ("z", "0", "1"),
        ] {
            let values = BTreeMap::from([
                ("rst", Word::parse(reset).unwrap()),
                ("req", Word::parse("1").unwrap()),
                ("ack", Word::parse("0").unwrap()),
            ]);
            let direct = &model.properties[0].antecedent.terms[0].predicate;
            let overlapped = &model.properties[1].antecedent.terms[0].predicate;
            assert_eq!(evaluate(direct, &values).unwrap().bits(), expected_direct);
            assert_eq!(
                evaluate(overlapped, &values).unwrap().bits(),
                expected_overlap
            );
        }
    }
}
