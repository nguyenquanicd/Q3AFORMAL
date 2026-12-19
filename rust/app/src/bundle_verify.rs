use std::ffi::OsStr;
use std::path::Path;
use std::process::ExitCode;

mod interruption_record;

pub(super) fn try_run_induction(argument: &OsStr) -> Option<ExitCode> {
    let path = Path::new(argument);
    let Some(verification) = q3aformal_bundle::verify_induction_bundle(path) else {
        return q3aformal_bundle::verify_induction_contradiction_bundle(path)
            .map(report_bmc_reexecution);
    };
    Some(match verification {
        Ok(proof) => {
            println!("Q3A_BUNDLE_INTEGRITY VERIFIED");
            println!("Q3A_BUNDLE_RUN_ID {:?}", proof.run_id);
            println!("Q3A_BUNDLE_RESULT_STATUS {}", proof.result_status);
            println!("Q3A_BUNDLE_PROPERTY {:?}", proof.property);
            println!("Q3A_BUNDLE_MODEL_SHA256 {}", proof.model_sha256);
            println!("Q3A_BUNDLE_SOURCE_MODEL VERIFIED");
            println!("Q3A_BUNDLE_SOURCE_TO_TIR RECOMPILED_MATCHED");
            println!("Q3A_BUNDLE_SOURCE_SEMANTICS INDEPENDENTLY_UNVERIFIED");
            println!(
                "Q3A_BUNDLE_INDUCTION_FEASIBILITY VERIFIED bound={}",
                proof.feasibility_bound
            );
            if proof.base_witness_frame.is_some() || proof.step_witness_frame.is_some() {
                println!("Q3A_BUNDLE_WAVEFORM_CAPTURE VERIFIED");
            }
            let mut proof_count = 0;
            for ((phase, witness), records) in [
                ("base", proof.base_witness_frame),
                ("step", proof.step_witness_frame),
            ]
            .into_iter()
            .zip(proof.obligation_drat_records)
            {
                if witness.is_some() {
                    println!("Q3A_BUNDLE_INDUCTION_INDEXED_TRACE VERIFIED id={phase}");
                    println!("Q3A_BUNDLE_INDUCTION_WITNESS_QUERY VERIFIED id={phase}");
                    println!("Q3A_BUNDLE_INDUCTION_REPLAY VALIDATED id={phase}");
                } else {
                    proof_count += 1;
                    println!("Q3A_BUNDLE_PROOF_CHECK ACCEPTED id={phase} records={records}");
                }
            }
            println!("Q3A_BUNDLE_REVALIDATION ACCEPTED proof_artifacts={proof_count}");
            println!("Q3A_BUNDLE_STATUS REVALIDATED");
            ExitCode::SUCCESS
        }
        Err(error) => {
            eprintln!("Q3A_BUNDLE_ERROR {error}");
            ExitCode::from(1)
        }
    })
}

/// Handle the Rust-supported BMC witness bundle slice. `None` means the
/// serialized result class is outside this slice and should use the reference
/// verifier; a recognized but invalid bundle fails closed.
pub(super) fn try_run(argument: &OsStr) -> Option<ExitCode> {
    if let Some(code) = try_run_induction(argument) {
        return Some(code);
    }
    let path = Path::new(argument);
    if path.is_file() {
        return interruption_record::try_run(path);
    }
    if let Some(verification) = q3aformal_bundle::verify_bmc_failure_bundle(path) {
        return Some(match verification {
            Ok(witness) => {
                println!("Q3A_BUNDLE_INTEGRITY VERIFIED");
                println!("Q3A_BUNDLE_RUN_ID {:?}", witness.run_id);
                println!("Q3A_BUNDLE_RESULT_STATUS {}", witness.result_status);
                println!("Q3A_BUNDLE_MODEL_SHA256 {}", witness.model_sha256);
                if witness.indexed_attachments_verified {
                    println!("Q3A_BUNDLE_WAVEFORM_CAPTURE VERIFIED");
                    println!("Q3A_BUNDLE_INDEXED_TRACE VERIFIED");
                }
                if witness.vcd_verified {
                    println!("Q3A_BUNDLE_VCD VERIFIED");
                }
                println!(
                    "Q3A_BUNDLE_TRACE_REPLAY VALIDATED frames={} candidate_frame={}",
                    witness.frame_count, witness.candidate_frame
                );
                println!(
                    "Q3A_BUNDLE_BMC_WITNESS_QUERY {}",
                    if witness.query_cnf_regenerated {
                        "REGENERATED_MATCHED"
                    } else {
                        "UNVERIFIED"
                    }
                );
                println!("Q3A_BUNDLE_SOURCE_MODEL UNVERIFIED");
                println!("Q3A_BUNDLE_SOURCE_TO_TIR RECOMPILED_MATCHED");
                println!("Q3A_BUNDLE_SOURCE_SEMANTICS INDEPENDENTLY_UNVERIFIED");
                println!("Q3A_BUNDLE_SCOPE REPLAYED_BMC_WITNESS_AND_RECOMPILED_SOURCE_TIR");
                println!("Q3A_BUNDLE_STATUS REVALIDATED");
                ExitCode::SUCCESS
            }
            Err(error) => {
                eprintln!("Q3A_BUNDLE_ERROR {error}");
                ExitCode::from(1)
            }
        });
    }
    if let Some(verification) = q3aformal_bundle::verify_bmc_cover_bundle(path) {
        return Some(match verification {
            Ok(witness) => {
                println!("Q3A_BUNDLE_INTEGRITY VERIFIED");
                println!("Q3A_BUNDLE_RUN_ID {:?}", witness.run_id);
                println!("Q3A_BUNDLE_RESULT_STATUS COVERED");
                println!("Q3A_BUNDLE_PROPERTY {:?}", witness.property);
                println!("Q3A_BUNDLE_MODEL_SHA256 {}", witness.model_sha256);
                if witness.indexed_attachments_verified {
                    println!("Q3A_BUNDLE_WAVEFORM_CAPTURE VERIFIED");
                    println!("Q3A_BUNDLE_INDEXED_TRACE VERIFIED");
                }
                if witness.vcd_verified {
                    println!("Q3A_BUNDLE_VCD VERIFIED");
                }
                println!(
                    "Q3A_BUNDLE_TRACE_REPLAY VALIDATED frames={} candidate_frame={}",
                    witness.frame_count, witness.candidate_frame
                );
                println!(
                    "Q3A_BUNDLE_BMC_WITNESS_QUERY {}",
                    if witness.query_cnf_regenerated {
                        "REGENERATED_MATCHED"
                    } else {
                        "UNVERIFIED"
                    }
                );
                println!("Q3A_BUNDLE_SOURCE_MODEL UNVERIFIED");
                println!(
                    "Q3A_BUNDLE_SOURCE_TO_TIR {}",
                    if witness.source_tir_recompiled {
                        "RECOMPILED_MATCHED"
                    } else {
                        "NOT_RECOMPILED"
                    }
                );
                println!("Q3A_BUNDLE_SOURCE_SEMANTICS INDEPENDENTLY_UNVERIFIED");
                println!("Q3A_BUNDLE_SCOPE REPLAYED_BMC_COVER_WITNESS_FOR_SERIALIZED_TIR");
                println!("Q3A_BUNDLE_STATUS REVALIDATED");
                ExitCode::SUCCESS
            }
            Err(error) => {
                eprintln!("Q3A_BUNDLE_ERROR {error}");
                ExitCode::from(1)
            }
        });
    }
    if let Some(verification) = q3aformal_bundle::verify_bmc_cover_miss_bundle(path) {
        return Some(match verification {
            Ok(cover_miss) => {
                println!("Q3A_BUNDLE_INTEGRITY VERIFIED");
                println!("Q3A_BUNDLE_RUN_ID {:?}", cover_miss.run_id);
                println!("Q3A_BUNDLE_RESULT_STATUS UNKNOWN");
                println!("Q3A_BUNDLE_COVER_RESULT NOT_FOUND_WITHIN_BOUND");
                println!("Q3A_BUNDLE_PROPERTY {:?}", cover_miss.property);
                println!("Q3A_BUNDLE_MODEL_SHA256 {}", cover_miss.model_sha256);
                println!(
                    "Q3A_BUNDLE_QUERY_REGENERATION MATCHED variables={} clauses={}",
                    cover_miss.variables, cover_miss.clauses
                );
                println!(
                    "Q3A_BUNDLE_DRAT_ARTIFACT ACCEPTED records={}",
                    cover_miss.drat_records
                );
                println!("Q3A_BUNDLE_SOURCE_MODEL UNVERIFIED");
                println!("Q3A_BUNDLE_SOURCE_TO_TIR RECOMPILED_MATCHED");
                println!("Q3A_BUNDLE_SOURCE_SEMANTICS INDEPENDENTLY_UNVERIFIED");
                println!(
                    "Q3A_BUNDLE_SCOPE REEXECUTED_BOUNDED_COVER_QUERY_AND_DRAT_FOR_SERIALIZED_TIR"
                );
                println!("Q3A_BUNDLE_STATUS REVALIDATED");
                ExitCode::SUCCESS
            }
            Err(error) => {
                eprintln!("Q3A_BUNDLE_ERROR {error}");
                ExitCode::from(1)
            }
        });
    }
    let verification = q3aformal_bundle::verify_bmc_pass_bundle(path)
        .or_else(|| q3aformal_bundle::verify_bmc_contradiction_bundle(path))?;
    Some(report_bmc_reexecution(verification))
}

fn report_bmc_reexecution(
    verification: Result<q3aformal_bundle::ReexecutedBmcPass, String>,
) -> ExitCode {
    match verification {
        Ok(pass) => {
            println!("Q3A_BUNDLE_INTEGRITY VERIFIED");
            println!("Q3A_BUNDLE_RUN_ID {:?}", pass.run_id);
            println!("Q3A_BUNDLE_RESULT_STATUS {}", pass.result_status);
            println!("Q3A_BUNDLE_PROPERTY {:?}", pass.property);
            println!("Q3A_BUNDLE_MODEL_SHA256 {}", pass.model_sha256);
            if let Some(hash) = &pass.run_configuration_sha256 {
                println!("Q3A_BUNDLE_RUN_CONFIGURATION VERIFIED sha256={hash}");
            }
            println!(
                "Q3A_BUNDLE_QUERY_REGENERATION MATCHED variables={} clauses={}",
                pass.variables, pass.clauses
            );
            let drat = if pass.archived_drat_verified {
                "Q3A_BUNDLE_DRAT_ARTIFACT"
            } else {
                "Q3A_BUNDLE_DRAT_REGENERATED"
            };
            println!("{drat} ACCEPTED records={}", pass.drat_records);
            if pass.induction_depth.is_some() {
                println!("Q3A_BUNDLE_SOURCE_MODEL VERIFIED");
                println!(
                    "Q3A_BUNDLE_BMC_QUERY REVALIDATED status={} bound={}",
                    pass.result_status, pass.bound
                );
                let boundary = if pass.boundary_incomplete {
                    "INCOMPLETE"
                } else {
                    "COMPLETE"
                };
                println!("Q3A_BUNDLE_BMC_BOUNDARY_OBLIGATIONS {boundary}");
            } else {
                println!("Q3A_BUNDLE_SOURCE_MODEL UNVERIFIED");
            }
            println!("Q3A_BUNDLE_SOURCE_TO_TIR RECOMPILED_MATCHED");
            println!("Q3A_BUNDLE_SOURCE_SEMANTICS INDEPENDENTLY_UNVERIFIED");
            let scope = if pass.result_status == "INCONSISTENT_MODEL_OR_ASSUMPTIONS" {
                "REEXECUTED_BMC_FEASIBILITY_AND_DRAT_FOR_SERIALIZED_TIR"
            } else {
                "REEXECUTED_BMC_QUERY_DRAT_AND_SOURCE_TIR_RECOMPILATION"
            };
            println!("Q3A_BUNDLE_SCOPE {scope}");
            println!("Q3A_BUNDLE_STATUS REVALIDATED");
            ExitCode::SUCCESS
        }
        Err(error) => {
            eprintln!("Q3A_BUNDLE_ERROR {error}");
            ExitCode::from(1)
        }
    }
}
