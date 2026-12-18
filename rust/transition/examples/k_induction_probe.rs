use q3aformal_model::{
    TIREquation, TIRModule, TIRProperty, TIRSequenceTerm, TIRSignal, TypedExpression,
};
use q3aformal_sat::{SatStatus, SolveLimits};
use q3aformal_transition::{InductionConclusion, check_direct_k_induction};

fn signal(name: &str) -> TypedExpression {
    TypedExpression {
        kind: "signal".into(),
        value: name.into(),
        width: 1,
        ..TypedExpression::default()
    }
}

fn expression(kind: &str, operator: &str, operands: Vec<TypedExpression>) -> TypedExpression {
    TypedExpression {
        kind: kind.into(),
        value: operator.into(),
        width: 1,
        operands,
        ..TypedExpression::default()
    }
}

fn signal_decl(name: &str, role: &str) -> TIRSignal {
    TIRSignal {
        name: name.into(),
        width: 1,
        role: role.into(),
        ..TIRSignal::default()
    }
}

fn known_pass_equivalent() -> TIRModule {
    let predicate = expression(
        "binary",
        "||",
        vec![expression("unary", "!", vec![signal("y")]), signal("a")],
    );
    let mut property = TIRProperty {
        name: "p_y_implies_a".into(),
        kind: "assert".into(),
        clock: "clk".into(),
        implication: "sequence".into(),
        ..TIRProperty::default()
    };
    property.antecedent.terms.push(TIRSequenceTerm {
        predicate,
        ..TIRSequenceTerm::default()
    });

    let mut module = TIRModule {
        name: "known_pass_top".into(),
        semantic_profile: "Q3A-P0-R0.9.1".into(),
        clocks: vec!["clk".into()],
        signals: vec![
            signal_decl("clk", "input"),
            signal_decl("a", "input"),
            signal_decl("b", "input"),
            signal_decl("y", "output"),
        ],
        properties: vec![property],
        ..TIRModule::default()
    };
    module.combinational_equations.push(TIREquation {
        target: "y".into(),
        target_width: 1,
        expression: expression("binary", "&&", vec![signal("a"), signal("b")]),
        ..TIREquation::default()
    });
    module
}

fn main() {
    let module = known_pass_equivalent();
    for depth in [1, 2] {
        let result =
            check_direct_k_induction(&module, "p_y_implies_a", depth, SolveLimits::default())
                .expect("Rust k-induction query");
        let base = result.base.as_ref().map(|query| query.status);
        let step = result.step.as_ref().map(|query| query.status);
        let conclusion = match result.conclusion {
            InductionConclusion::Proven => "PROVEN",
            InductionConclusion::Counterexample => "FAIL",
            InductionConclusion::NotKInductive => "NOT_INDUCTIVE",
            InductionConclusion::InconsistentModel => "INCONSISTENT_MODEL",
            InductionConclusion::Unknown => "UNKNOWN",
        };
        println!(
            "Q3A_ORACLE_CASE k={depth} status={conclusion} base={} step={}",
            base.map(status_name).unwrap_or("SKIPPED"),
            step.map(status_name).unwrap_or("SKIPPED")
        );
        assert_eq!(result.conclusion, InductionConclusion::Proven);
        assert_eq!(base, Some(SatStatus::Unsatisfiable));
        assert_eq!(step, Some(SatStatus::Unsatisfiable));
        assert!(result.initial_feasibility.status == SatStatus::Satisfiable);
        assert!(result.base.as_ref().unwrap().drat_checked);
        assert!(result.step.expect("induction step").drat_checked);
    }
}

fn status_name(status: SatStatus) -> &'static str {
    match status {
        SatStatus::Satisfiable => "SAT",
        SatStatus::Unsatisfiable => "UNSAT",
        SatStatus::Unknown => "UNKNOWN",
    }
}
