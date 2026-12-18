use super::{
    BmcError, BoolValue, ProductConstantCache, SignalLayout, add_unit, encode_product_expression,
    equate_vector, validate_model,
};
use q3aformal_model::{TIRModule, TypedExpression};
use q3aformal_sat::CnfBuilder;
use std::collections::HashMap;
use std::fmt::Write;

const MAX_EXPORTED_FRAME_BITS: u64 = 16_384;

/// Export the reference DIMACS layout for qualified unsigned wiring and bitwise logic.
pub fn export_transition_cnf(module: &TIRModule, transitions: u64) -> Result<String, BmcError> {
    validate_model(module, transitions, false, false)?;
    let bits = module
        .signals
        .iter()
        .map(|signal| signal.width)
        .sum::<u64>();
    if !module.cnf_encoding.is_empty()
        || (transitions + 1) * bits > MAX_EXPORTED_FRAME_BITS
        || module
            .combinational_equations
            .iter()
            .chain(&module.next_state_equations)
            .any(|equation| !qualified_expression(&equation.expression))
    {
        return Err(BmcError::new("unsupported product transition CNF model"));
    }

    let mut slots = HashMap::new();
    let mut offset = 0;
    for signal in &module.signals {
        let width = signal.width as usize;
        slots.insert(signal.name.as_str(), SignalLayout { offset, width });
        offset += width;
    }
    let mut ordered: Vec<_> = slots.iter().collect();
    ordered.sort_unstable_by_key(|(name, _)| **name);

    let mut builder = CnfBuilder::new();
    let mut frames = Vec::new();
    let mut constants = Vec::new();
    let mut output = format!(
        "c q3a_transition_cnf schema={} top={} transitions={transitions} frames={} input_sha256={}\n",
        module.schema_version,
        module.name,
        transitions + 1,
        module.input_hash
    );
    for frame in 0..=transitions {
        let mut values = Vec::with_capacity(offset);
        for _ in 0..offset {
            values.push(BoolValue::Literal(builder.new_variable()?));
        }
        for (name, layout) in &ordered {
            for bit in 0..layout.width {
                let BoolValue::Literal(variable) = values[layout.offset + bit] else {
                    return Err(BmcError::new(
                        "transition signal did not allocate a SAT variable",
                    ));
                };
                writeln!(
                    output,
                    "c q3a_signal frame={frame} name={name} bit={bit} var={variable}"
                )
                .expect("writing to String is infallible");
            }
        }
        frames.push(values);
        constants.push(ProductConstantCache::default());
    }
    for initial in &module.initial_values {
        let layout = slots[initial.signal.as_str()];
        let value = initial
            .value
            .to_uint64()
            .map_err(|error| BmcError::new(error.to_string()))?;
        for bit in 0..layout.width {
            add_unit(
                &mut builder,
                frames[0][layout.offset + bit],
                (value >> bit) & 1 != 0,
            )?;
        }
    }
    let mut encode =
        |frame: usize, target_frame: usize, equations: &[q3aformal_model::TIREquation]| {
            for equation in equations {
                let layout = slots[equation.target.as_str()];
                let value = encode_product_expression(
                    &equation.expression,
                    &frames[frame],
                    &slots,
                    &mut builder,
                    &mut constants[frame],
                )?;
                let target = &frames[target_frame][layout.offset..layout.offset + layout.width];
                equate_vector(&mut builder, target, &value)?;
            }
            Ok::<(), BmcError>(())
        };
    // The reference writes every combinational frame before next-state equations.
    for frame in 0..frames.len() {
        encode(frame, frame, &module.combinational_equations)?;
    }
    for frame in 0..frames.len() - 1 {
        encode(frame, frame + 1, &module.next_state_equations)?;
    }
    output.push_str(&builder.finish().to_dimacs());
    Ok(output)
}

fn qualified_expression(expression: &TypedExpression) -> bool {
    if expression.is_signed {
        return false;
    }
    match (expression.kind.as_str(), expression.operands.as_slice()) {
        ("signal" | "literal", []) => true,
        ("concatenation", members) => {
            !members.is_empty() && members.iter().all(qualified_expression)
        }
        ("select", [base, offset]) => {
            matches!(expression.value.as_str(), "bit" | "part")
                && offset.kind == "constant"
                && !offset.is_signed
                && offset.operands.is_empty()
                && qualified_expression(base)
        }
        ("unary", [operand]) => {
            expression.value == "~"
                && expression.width == operand.width
                && qualified_expression(operand)
        }
        ("binary", [left, right]) => {
            matches!(expression.value.as_str(), "&" | "|" | "^" | "~^" | "^~")
                && expression.width == left.width
                && expression.width == right.width
                && qualified_expression(left)
                && qualified_expression(right)
        }
        _ => false,
    }
}
