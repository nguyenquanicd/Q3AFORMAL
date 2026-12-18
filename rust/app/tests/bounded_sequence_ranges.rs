use std::path::PathBuf;

use q3aformal_model::{TIRModule, parse_tir_model_for_replay};
use q3aformal_sat::{SatStatus, SolveLimits, solve_cnf};
use q3aformal_transition::{
    encode_bounded_cover_query, encode_direct_assertion_query, validate_bmc_counterexample,
    validate_bmc_cover_witness,
};

fn load_sequence_model() -> TIRModule {
    let project = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("tests/fixtures/bmc-fixed-sequences/project.q3a");
    let serialized = q3aformal_source_manager::lower_scalar_assignments_json(&project).unwrap();
    parse_tir_model_for_replay(&serialized).unwrap()
}

fn check_all_traces(
    model: &TIRModule,
    property: &str,
    frame_count: usize,
    driven_inputs: &[&str],
    expected_candidate: impl Fn(&[Vec<u64>]) -> Option<usize>,
) {
    assert!(model.signals.iter().all(|signal| signal.width == 1));
    let cover = model
        .properties
        .iter()
        .any(|entry| entry.name == property && entry.kind == "cover");
    let transitions = (frame_count - 1) as u64;
    let query = if cover {
        encode_bounded_cover_query(model, property, transitions)
    } else {
        encode_direct_assertion_query(model, property, transitions)
    }
    .unwrap();
    let input_indices = driven_inputs
        .iter()
        .map(|name| {
            model
                .signals
                .iter()
                .position(|signal| signal.name == *name)
                .unwrap()
        })
        .collect::<Vec<_>>();
    for assignment in 0..1_u64 << (frame_count * input_indices.len()) {
        let mut trace = vec![vec![0; model.signals.len()]; frame_count];
        for (sample, frame) in trace.iter_mut().enumerate() {
            for (bit, signal_index) in input_indices.iter().enumerate() {
                frame[*signal_index] = (assignment >> (sample * input_indices.len() + bit)) & 1;
            }
        }
        let expected = expected_candidate(&trace);
        // The transition encoder allocates visible signal bits in model order
        // for each frame before it allocates any equation or property gates.
        let pinned_inputs = trace
            .iter()
            .flatten()
            .enumerate()
            .map(|(index, value)| {
                let variable = i32::try_from(index + 1).unwrap();
                if *value == 1 { variable } else { -variable }
            })
            .collect::<Vec<_>>();
        let result = solve_cnf(&query, SolveLimits::default(), &pinned_inputs).unwrap();
        let expected_status = if expected.is_some() {
            SatStatus::Satisfiable
        } else {
            SatStatus::Unsatisfiable
        };
        assert_eq!(
            result.status, expected_status,
            "{property}, {assignment:#x}, {trace:?}"
        );
        let accepted_candidate = (0..frame_count).find(|sample| {
            let sample = *sample as u64;
            if cover {
                validate_bmc_cover_witness(model, property, &trace, sample).is_ok()
            } else {
                validate_bmc_counterexample(model, property, &trace, sample).is_ok()
            }
        });
        assert_eq!(
            accepted_candidate, expected,
            "{property}, {assignment:#x}, {trace:?}"
        );
    }
}

#[test]
fn cover_implication_sat_and_replay_match_enumerated_traces() {
    let fixture = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("../source-manager/fixtures/cover-implication/project.q3a");
    let tir = q3aformal_source_manager::lower_scalar_assignments_json(&fixture).unwrap();
    let model = parse_tir_model_for_replay(&tir).unwrap();
    let index = |name| {
        model
            .signals
            .iter()
            .position(|signal| signal.name == name)
            .unwrap()
    };
    let (a, b) = (index("a"), index("b"));
    for frames in 1..=4 {
        check_all_traces(&model, "c_consequent_range", frames, &["a", "b"], |trace| {
            for (start, sample) in trace.iter().enumerate() {
                if sample[a] == 1 {
                    for offset in [2, 3] {
                        let end = start + offset;
                        if trace.get(end).is_some_and(|sample| sample[b] == 1) {
                            return Some(end);
                        }
                    }
                }
            }
            None
        });
        check_all_traces(&model, "c_repetition", frames, &["a", "b"], |trace| {
            for start in 0..trace.len() {
                for length in [1, 2] {
                    let right = start + length;
                    if right + 1 < trace.len()
                        && trace[start..right].iter().all(|sample| sample[a] == 1)
                        && trace[right..=right + 1].iter().all(|sample| sample[b] == 1)
                    {
                        return Some(right + 1);
                    }
                }
            }
            None
        });
    }
}

#[test]
fn all_ranged_antecedent_endpoints_are_checked_with_complete_consequents() {
    let model = load_sequence_model();
    let signal = |name| {
        model
            .signals
            .iter()
            .position(|signal| signal.name == name)
            .unwrap()
    };
    let (launch, request, acknowledge) = (signal("launch"), signal("req"), signal("ack"));
    for frames in 1..=4 {
        check_all_traces(
            &model,
            "p_all_antecedent_lengths",
            frames,
            &["launch", "req", "ack"],
            |trace| {
                for start in 0..trace.len() {
                    if trace[start][launch] == 0 {
                        continue;
                    }
                    for length in 1..=2 {
                        let consequent = start + length;
                        if consequent < trace.len()
                            && trace[start..consequent]
                                .iter()
                                .all(|frame| frame[request] == 1)
                            && trace[consequent][acknowledge] == 0
                        {
                            return Some(consequent);
                        }
                    }
                }
                None
            },
        );
    }
}

#[test]
fn converging_endpoints_keep_each_match_under_its_own_predicates() {
    let mut model = load_sequence_model();
    let request = model
        .signals
        .iter()
        .position(|signal| signal.name == "req")
        .unwrap();
    let acknowledge = model
        .signals
        .iter()
        .position(|signal| signal.name == "ack")
        .unwrap();
    let property = model
        .properties
        .iter_mut()
        .find(|property| property.name == "p_range_merge")
        .unwrap();
    // Reuse the C++-qualified sequence shape and make its converging paths
    // distinguishable by setting a different predicate on the middle term.
    for (index, signal) in ["req", "ack", "req"].into_iter().enumerate() {
        let predicate = &mut property.antecedent.terms[index].predicate;
        predicate.kind = "signal".to_owned();
        predicate.value = signal.to_owned();
        property.antecedent.automaton.transitions[index].predicate = predicate.clone();
    }
    check_all_traces(&model, "p_range_merge", 5, &["req", "ack"], |trace| {
        let success = (1..=2).any(|first| {
            (1..=2).any(|second| {
                trace[..first].iter().all(|frame| frame[request] == 1)
                    && trace[first..first + second]
                        .iter()
                        .all(|frame| frame[acknowledge] == 1)
                    && trace[first + second][request] == 1
            })
        });
        (!success).then_some(0)
    });
}

#[test]
fn ranged_consequent_is_an_existential_choice_after_the_full_window_fits() {
    let project = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("tests/fixtures/sva-delay-range/project.q3a");
    let serialized = q3aformal_source_manager::lower_scalar_assignments_json(&project).unwrap();
    let model = parse_tir_model_for_replay(&serialized).unwrap();
    let index = |name| {
        model
            .signals
            .iter()
            .position(|signal| signal.name == name)
            .unwrap()
    };
    let launch = index("launch");
    let ack = index("ack");
    for frames in 1..=4 {
        check_all_traces(&model, "p_rhs", frames, &["launch", "ack"], |trace| {
            (trace.len() == 4
                && trace[0][launch] == 1
                && trace[1..].iter().all(|sample| sample[ack] == 0))
            .then_some(0)
        });
    }
}
