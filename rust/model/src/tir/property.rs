use super::{antecedent_history_guard, consequent_history_guard, TIRModule};
use crate::common::SourceLocation;
use crate::expression::TypedExpression;
use crate::tir::sequence::TIRSequence;
use std::collections::{BTreeMap, BTreeSet};

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct TIRProperty {
    pub name: String,
    pub kind: String,
    pub clock: String,
    pub implication: String,
    /// Legacy property-wide guard fields retained for bundle compatibility.
    pub history_guard_delay: u64,
    pub history_guard_signal: String,
    /// T-IR 0.4+ operand-specific guards coexist with the legacy fields.
    pub split_history_guards: bool,
    pub antecedent_history_guard_delay: u64,
    pub antecedent_history_guard_signal: String,
    pub consequent_history_guard_delay: u64,
    pub consequent_history_guard_signal: String,
    pub antecedent: TIRSequence,
    pub consequent: Option<TIRSequence>,
    pub location: SourceLocation,
    pub disable_iff: Option<TypedExpression>,
    pub falling_edge: bool,
}

/// Resolve property signal inventories against a single transition model.
pub struct PropertySignalIndex<'a> {
    signals: BTreeMap<&'a str, &'a str>,
    state_drivers: BTreeMap<&'a str, &'a TypedExpression>,
}

impl<'a> PropertySignalIndex<'a> {
    pub fn new(model: &'a TIRModule) -> Self {
        Self {
            signals: model
                .signals
                .iter()
                .map(|signal| (signal.name.as_str(), signal.role.as_str()))
                .collect(),
            state_drivers: model
                .next_state_equations
                .iter()
                .map(|equation| (equation.target.as_str(), &equation.expression))
                .collect(),
        }
    }

    /// Return sorted RTL and model signals, including dependencies of sampled history.
    pub fn for_property(&self, property: &TIRProperty) -> Option<(Vec<String>, Vec<String>)> {
        fn collect<'a>(expression: &'a TypedExpression, names: &mut Vec<&'a str>) {
            if matches!(expression.kind.as_str(), "signal" | "history_ref") {
                names.push(&expression.value);
            }
            for operand in &expression.operands {
                collect(operand, names);
            }
        }
        let mut pending = Vec::new();
        for sequence in std::iter::once(&property.antecedent).chain(property.consequent.iter()) {
            for transition in &sequence.automaton.transitions {
                collect(&transition.predicate, &mut pending);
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
        let modeled = pending.iter().copied().collect::<BTreeSet<_>>();
        let mut visited = BTreeSet::new();
        let mut rtl = BTreeSet::new();
        while let Some(name) = pending.pop() {
            if !visited.insert(name) {
                continue;
            }
            match *self.signals.get(name)? {
                "history_data" | "history_valid" => {
                    if let Some(driver) = self.state_drivers.get(name) {
                        collect(driver, &mut pending);
                    }
                }
                _ => {
                    rtl.insert(name);
                }
            }
        }
        let owned = |names: BTreeSet<&str>| names.into_iter().map(str::to_owned).collect();
        Some((owned(rtl), owned(modeled)))
    }
}
