//! Extend a sampled transition model with the frame-zero image of a reset sequence.

use q3aformal_model::{TIREquation, TIRInitialValue, TIRModule, TIRSignal, TypedExpression};
use std::collections::{BTreeMap, HashMap, HashSet};

pub(super) struct StartupReset {
    pub active_high: bool,
    pub cycles: usize,
}

pub(super) fn apply(model: &mut TIRModule, resets: &BTreeMap<String, StartupReset>) -> Option<()> {
    if resets.is_empty() {
        return Some(());
    }
    let [clock] = model.clocks.as_slice() else {
        return None;
    };
    if !model.history_guards.is_empty() || model.next_state_equations.is_empty() {
        return None;
    }
    let symbols: HashMap<_, _> = model
        .signals
        .iter()
        .map(|signal| (signal.name.as_str(), signal))
        .collect();
    for name in resets.keys() {
        let signal = symbols.get(name.as_str())?;
        if signal.role != "input" || signal.width != 1 || signal.is_signed || signal.name == *clock
        {
            return None;
        }
    }
    let cycles = resets.values().map(|reset| reset.cycles).max()?;
    if cycles.checked_mul(model.signals.len())? > 4096 {
        return None;
    }
    let drivers: HashSet<_> = model
        .combinational_equations
        .iter()
        .map(|equation| equation.target.as_str())
        .collect();
    let mut image = ResetImage {
        symbols,
        signals: Vec::new(),
        equations: Vec::new(),
    };
    // Each pre-reset state and unforced input is a fresh symbolic witness.
    let mut previous = BTreeMap::new();
    for equation in &model.next_state_equations {
        let source = *image.symbols.get(equation.target.as_str())?;
        if source.role != "state" {
            return None;
        }
        previous.insert(source.name.as_str(), image.add(source, "input")?);
    }
    for cycle in 0..cycles {
        let mut names = previous.clone();
        for signal in &model.signals {
            if names.contains_key(signal.name.as_str()) {
                continue;
            }
            let level = if signal.name == *clock {
                Some(true)
            } else {
                resets
                    .get(&signal.name)
                    .map(|reset| (cycle < reset.cycles) == reset.active_high)
            };
            let is_driven = level.is_some() || drivers.contains(signal.name.as_str());
            let generated = image.add(signal, if is_driven { "internal" } else { "input" })?;
            if let Some(level) = level {
                image.equations.push(TIREquation {
                    target: generated.clone(),
                    target_width: 1,
                    expression: TypedExpression {
                        kind: "constant".into(),
                        value: if level { "1" } else { "0" }.into(),
                        width: 1,
                        location: signal.location.clone(),
                        ..TypedExpression::default()
                    },
                    location: signal.location.clone(),
                    ..TIREquation::default()
                });
            }
            names.insert(signal.name.as_str(), generated);
        }
        for equation in &model.combinational_equations {
            image.emit(
                equation,
                names.get(equation.target.as_str())?.clone(),
                &names,
            )?;
        }
        for equation in &model.next_state_equations {
            let state = *image.symbols.get(equation.target.as_str())?;
            let updated = image.add(state, "internal")?;
            image.emit(equation, updated.clone(), &names)?;
            previous.insert(state.name.as_str(), updated);
        }
    }
    let mut initial = Vec::with_capacity(previous.len());
    for (name, copy) in previous {
        let state = *image.symbols.get(name)?;
        let shape = TIRSignal {
            width: 1,
            location: state.location.clone(),
            ..TIRSignal::default()
        };
        let predicate = image.add(&shape, "initial_predicate")?;
        let reference = |name: String| TypedExpression {
            kind: "signal".into(),
            value: name,
            width: state.width,
            is_signed: state.is_signed,
            location: state.location.clone(),
            ..TypedExpression::default()
        };
        image.equations.push(TIREquation {
            target: predicate.clone(),
            target_width: 1,
            expression: TypedExpression {
                kind: "binary".into(),
                value: "==".into(),
                width: 1,
                location: state.location.clone(),
                operands: vec![reference(name.to_owned()), reference(copy)],
                ..TypedExpression::default()
            },
            location: state.location.clone(),
            ..TIREquation::default()
        });
        initial.push(TIRInitialValue::new_bit(predicate, 1, state.location.clone()).ok()?);
    }
    model.initial_values.extend(initial);
    model.combinational_equations.extend(image.equations);
    model.signals.extend(image.signals);
    Some(())
}

struct ResetImage<'a> {
    symbols: HashMap<&'a str, &'a TIRSignal>,
    signals: Vec<TIRSignal>,
    equations: Vec<TIREquation>,
}

impl ResetImage<'_> {
    fn add(&mut self, shape: &TIRSignal, role: &str) -> Option<String> {
        let name = format!("__q3a_startup_reset_{}", self.signals.len());
        if self.symbols.contains_key(name.as_str()) {
            return None;
        }
        self.signals.push(TIRSignal {
            name: name.clone(),
            width: shape.width,
            is_signed: shape.is_signed,
            role: role.into(),
            location: shape.location.clone(),
            ..TIRSignal::default()
        });
        Some(name)
    }

    fn emit(
        &mut self,
        equation: &TIREquation,
        target: String,
        names: &BTreeMap<&str, String>,
    ) -> Option<()> {
        fn rename(value: &mut TypedExpression, names: &BTreeMap<&str, String>) -> Option<()> {
            if matches!(value.kind.as_str(), "signal" | "history_ref") {
                value.value = names.get(value.value.as_str())?.clone();
            }
            for operand in &mut value.operands {
                rename(operand, names)?;
            }
            Some(())
        }
        let mut equation = equation.clone();
        equation.target = target;
        rename(&mut equation.expression, names)?;
        self.equations.push(equation);
        Some(())
    }
}
