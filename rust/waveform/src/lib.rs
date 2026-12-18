#![forbid(unsafe_code)]

//! Streaming waveform serialization for decoded Q3AFORMAL samples.

use q3aformal_model::{
    TIRModule, TIRProperty, TypedExpression, antecedent_history_guard, consequent_history_guard,
};
use std::collections::{BTreeMap, HashMap, HashSet};
use std::io::{self, Write};

mod import;
mod indexed;
mod viewer;
pub use import::{
    Q3aRoundtripVcd, VcdChange, VcdSample, VcdSignal, VcdTrace, import_vcd, load_vcd,
    write_import_json,
};
pub use indexed::{IndexedSignal, IndexedTrace, open_indexed_trace, write_indexed_window};
pub use viewer::write_vcd_viewer;

#[derive(Default)]
struct Scope<'a> {
    children: BTreeMap<&'a str, Scope<'a>>,
    signals: Vec<(&'a str, usize)>,
}

/// Select captured model indices in the same order as the C++ waveform writer.
pub fn select_capture_signals(
    model: &TIRModule,
    property: &TIRProperty,
    all: bool,
    extra: &[&str],
) -> io::Result<Vec<usize>> {
    let mut requested = HashSet::with_capacity(extra.len());
    for &name in extra {
        if !requested.insert(name) {
            return Err(invalid(&format!("duplicate trace signal '{name}'")));
        }
    }
    let dependencies = if all {
        HashSet::new()
    } else {
        capture_dependencies(model, property)
    };
    let indices = model
        .signals
        .iter()
        .enumerate()
        .filter_map(|(index, signal)| {
            let explicit = requested.remove(signal.name.as_str());
            let top_port =
                !signal.name.contains('.') && matches!(signal.role.as_str(), "input" | "output");
            (all || explicit
                || top_port
                || signal.role == "state"
                || dependencies.contains(signal.name.as_str()))
            .then_some(index)
        })
        .collect();
    if let Some(name) = requested.into_iter().min() {
        return Err(invalid(&format!("unknown trace signal '{name}'")));
    }
    Ok(indices)
}

fn capture_dependencies<'a>(model: &'a TIRModule, property: &'a TIRProperty) -> HashSet<&'a str> {
    let mut pending: Vec<_> = model.clocks.iter().map(String::as_str).collect();
    property_inputs(property, &mut pending);
    for assumption in model
        .properties
        .iter()
        .filter(|property| property.kind == "assume")
    {
        property_inputs(assumption, &mut pending);
    }
    let mut drivers = HashMap::new();
    for equation in &model.combinational_equations {
        drivers
            .entry(equation.target.as_str())
            .or_insert(&equation.expression);
    }
    for equation in &model.next_state_equations {
        drivers
            .entry(equation.target.as_str())
            .or_insert(&equation.expression);
        control_inputs(&equation.expression, &mut pending);
    }
    let mut selected = HashSet::new();
    while let Some(name) = pending.pop() {
        if selected.insert(name)
            && let Some(driver) = drivers.get(name)
        {
            expression_inputs(driver, &mut pending);
        }
    }
    selected
}

fn property_inputs<'a>(property: &'a TIRProperty, pending: &mut Vec<&'a str>) {
    for sequence in std::iter::once(&property.antecedent).chain(property.consequent.as_ref()) {
        for transition in &sequence.automaton.transitions {
            expression_inputs(&transition.predicate, pending);
        }
    }
    pending.extend(
        [
            property.clock.as_str(),
            antecedent_history_guard(property),
            consequent_history_guard(property),
        ]
        .into_iter()
        .filter(|name| !name.is_empty()),
    );
}

fn expression_inputs<'a>(expression: &'a TypedExpression, pending: &mut Vec<&'a str>) {
    if matches!(expression.kind.as_str(), "signal" | "history_ref") {
        pending.push(&expression.value);
    }
    for operand in &expression.operands {
        expression_inputs(operand, pending);
    }
}

fn control_inputs<'a>(expression: &'a TypedExpression, pending: &mut Vec<&'a str>) {
    let operands = if expression.kind == "conditional"
        && let [condition, branches @ ..] = expression.operands.as_slice()
        && branches.len() == 2
    {
        expression_inputs(condition, pending);
        branches
    } else {
        &expression.operands
    };
    for operand in operands {
        control_inputs(operand, pending);
    }
}

/// Write the Q3AFORMAL bounded witness VCD. Samples follow model signal order,
/// and the signal indices give the capture order. The caller performs semantic
/// replay and selects a safe output location before publishing the VCD.
///
/// Validation finishes before the first write. This interface accepts digital
/// two-state values up to 64 bits and optionally marks one diagnostic sample.
pub fn write_bounded_vcd(
    mut output: impl Write,
    model: &TIRModule,
    samples: &[Vec<u64>],
    capture: &[usize],
    failure_sample: Option<usize>,
) -> io::Result<()> {
    if samples.is_empty() || failure_sample.is_some_and(|index| index >= samples.len()) {
        return Err(invalid(
            "VCD requires a nonempty trace and a valid failure sample",
        ));
    }
    if !is_simple_identifier(&model.name) || capture.is_empty() {
        return Err(invalid(
            "VCD requires a simple top name and a nonempty signal capture",
        ));
    }

    let mut selected = HashSet::with_capacity(capture.len());
    let mut names = HashSet::with_capacity(capture.len());
    let mut hierarchy = Scope::default();
    for (display_index, &model_index) in capture.iter().enumerate() {
        let signal = model
            .signals
            .get(model_index)
            .ok_or_else(|| invalid("VCD signal index is outside the model"))?;
        if !selected.insert(model_index) || !names.insert(signal.name.as_str()) {
            return Err(invalid("VCD capture contains a duplicate signal"));
        }
        if !(1..=64).contains(&signal.width)
            || signal.unpacked_memory.is_some()
            || signal.unpacked_array
            || signal.packed_left_index.is_some() != signal.packed_right_index.is_some()
        {
            return Err(invalid(
                "VCD capture requires packed two-state signals of width 1 through 64",
            ));
        }
        let mut parts = signal.name.split('.').peekable();
        let mut scope = &mut hierarchy;
        let mut depth = 0;
        while let Some(part) = parts.next() {
            if !is_escaped_identifier(part) || depth == 128 {
                return Err(invalid("VCD signal has an unsupported hierarchical name"));
            }
            if parts.peek().is_none() {
                scope.signals.push((part, display_index));
            } else {
                scope = scope.children.entry(part).or_default();
            }
            depth += 1;
        }
    }
    let mut clocks = HashSet::with_capacity(model.clocks.len());
    if model.clocks.iter().any(|clock| {
        !clock.split('.').all(is_escaped_identifier)
            || !clocks.insert(clock)
            || !model
                .signals
                .iter()
                .any(|signal| signal.name == *clock && signal.width == 1)
    }) {
        return Err(invalid(
            "VCD clock list contains a duplicate or invalid signal",
        ));
    }
    for sample in samples {
        if sample.len() != model.signals.len() {
            return Err(invalid("VCD sample signal count does not match the model"));
        }
        for &index in capture {
            let width = model.signals[index].width;
            if width < 64 && sample[index] >> width != 0 {
                return Err(invalid("VCD sample value exceeds its declared width"));
            }
        }
    }

    let mixed = model.four_state_mixed_edges();
    let sampling_events = !mixed && !model.clocks.is_empty();
    let suffix = if sampling_events {
        " with sampling events"
    } else {
        ""
    };
    writeln!(output, "$date generated by Q3AFormal $end")?;
    writeln!(
        output,
        "$version Q3AFormal bounded T-IR trace exporter{suffix} $end"
    )?;
    writeln!(output, "$timescale 1ns $end")?;
    let edge_description = if mixed {
        "Clock levels denote alternating positive and negative edge samples."
    } else if model.four_state_falling_edge {
        "Clock events denote abstract negative-edge samples."
    } else {
        "Clock events denote abstract positive-edge samples."
    };
    writeln!(
        output,
        "$comment Each timestamp is one discrete T-IR sample frame. Sampled wire bits are witness values. {edge_description} $end"
    )?;
    writeln!(output, "$scope module {} $end", model.name)?;
    write_scope(&mut output, &hierarchy, model, capture)?;
    if sampling_events {
        let sampling_scope = sampling_scope_name(&hierarchy);
        writeln!(output, "$scope module {sampling_scope} $end")?;
        for (index, clock) in model.clocks.iter().enumerate() {
            writeln!(output, "$var event 1 e{} \\{clock} $end", index + 1)?;
        }
        writeln!(output, "$upscope $end")?;
    }
    if failure_sample.is_some() {
        writeln!(output, "$scope module __q3a_diagnostic $end")?;
        writeln!(output, "$var wire 1 f failure_sample $end")?;
        writeln!(output, "$upscope $end")?;
    }
    writeln!(output, "$upscope $end\n$enddefinitions $end")?;
    for (sample_index, sample) in samples.iter().enumerate() {
        writeln!(output, "#{sample_index}")?;
        if sample_index == 0 {
            writeln!(output, "$dumpvars")?;
        }
        for (display_index, &model_index) in capture.iter().enumerate() {
            let value = sample[model_index];
            let width = model.signals[model_index].width as usize;
            let id = display_index + 1;
            if width == 1 {
                writeln!(output, "{value}v{id}")?;
            } else {
                writeln!(output, "b{value:0width$b} v{id}")?;
            }
        }
        if sampling_events {
            for index in 1..=model.clocks.len() {
                writeln!(output, "1e{index}")?;
            }
        }
        if let Some(failure) = failure_sample {
            writeln!(output, "{}f", u8::from(failure == sample_index))?;
        }
        if sample_index == 0 {
            writeln!(output, "$end")?;
        }
    }
    Ok(())
}

fn write_scope(
    output: &mut impl Write,
    scope: &Scope<'_>,
    model: &TIRModule,
    capture: &[usize],
) -> io::Result<()> {
    for &(name, index) in &scope.signals {
        let signal = &model.signals[capture[index]];
        write!(output, "$var wire {} v{} \\{name}", signal.width, index + 1)?;
        if let (Some(left), Some(right)) = (signal.packed_left_index, signal.packed_right_index) {
            write!(output, " [{left}:{right}]")?;
        }
        writeln!(output, " $end")?;
    }
    for (&name, child) in &scope.children {
        writeln!(output, "$scope module \\{name} $end")?;
        write_scope(output, child, model, capture)?;
        writeln!(output, "$upscope $end")?;
    }
    Ok(())
}

fn sampling_scope_name(scope: &Scope<'_>) -> String {
    let base = "__q3a_sampling";
    let mut name = base.to_owned();
    let mut suffix = 1;
    while scope.children.contains_key(name.as_str())
        || scope.signals.iter().any(|&(signal, _)| signal == name)
    {
        name = format!("{base}_{suffix}");
        suffix += 1;
    }
    name
}

fn is_simple_identifier(name: &str) -> bool {
    let mut bytes = name.bytes();
    bytes
        .next()
        .is_some_and(|first| first.is_ascii_alphabetic() || first == b'_')
        && bytes.all(|byte| byte.is_ascii_alphanumeric() || matches!(byte, b'_' | b'$'))
}

fn is_escaped_identifier(name: &str) -> bool {
    !name.is_empty()
        && name
            .bytes()
            .all(|byte| byte.is_ascii_alphanumeric() || matches!(byte, b'_' | b'$' | b'[' | b']'))
}

fn invalid(message: &str) -> io::Error {
    io::Error::new(io::ErrorKind::InvalidInput, message)
}
