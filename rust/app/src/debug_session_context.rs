//! Connect supported bundle replay to the native trace inspector.

use q3aformal_bundle::VerifiedBundle;
use q3aformal_native_debug::VerifiedSession;
use q3aformal_native_debug::session::SourceLocation;

pub(super) fn resolve(bundle: &VerifiedBundle) -> Result<Option<VerifiedSession>, String> {
    let Some(witness) = q3aformal_bundle::verify_bmc_indexed_debug_witness(bundle)? else {
        return Ok(None);
    };
    if !witness.source_tir_recompiled || !witness.query_cnf_regenerated {
        return Ok(None);
    }
    let Some(session) = witness.debug_session else {
        return Ok(None);
    };
    let trace = session
        .indexed_trace
        .path
        .rsplit('/')
        .next()
        .ok_or("verified witness has no trace name")?
        .to_owned();
    Ok(Some(VerifiedSession {
        bundle: session.bundle_sha256,
        obligation: "bounded".to_owned(),
        trace,
        frame_count: u64::try_from(witness.frame_count)
            .map_err(|_| "verified witness frame count exceeds the session format")?,
        known_signals: session.known_signals,
        known_sources: session.known_sources,
        signal_sources: session
            .signal_sources
            .into_iter()
            .map(|(name, location)| (name, into_debug_source(location)))
            .collect(),
        default_groups: session.default_groups,
        default_signals: session.indexed_trace.default_signals,
        default_source: into_debug_source(session.default_source),
        candidate_frame: witness.candidate_frame,
        trace_path: session.indexed_trace.path,
        trace_sha256: session.indexed_trace.sha256,
    }))
}

fn into_debug_source(location: q3aformal_model::SourceLocation) -> SourceLocation {
    SourceLocation {
        file: location.file,
        line: location.line,
        column: location.column,
    }
}
