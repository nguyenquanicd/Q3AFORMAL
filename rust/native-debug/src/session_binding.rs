#[cfg(windows)]
use crate::preview::Inspection;
use crate::session::SourceLocation;
#[cfg(windows)]
use crate::session::{DebugSessionState, SessionContext};
#[cfg(windows)]
use crate::waveform::Waveform;
use std::collections::{BTreeMap, BTreeSet};
#[cfg(windows)]
use std::path::Path;

/// Bundle and trace identity produced by the embedding application's evidence verifier.
pub struct VerifiedSession {
    pub bundle: String,
    pub obligation: String,
    pub trace: String,
    pub trace_path: String,
    pub trace_sha256: String,
    pub frame_count: u64,
    pub candidate_frame: u64,
    pub known_signals: BTreeSet<String>,
    pub default_signals: Vec<String>,
    pub default_groups: BTreeMap<String, Vec<String>>,
    pub known_sources: BTreeSet<String>,
    pub signal_sources: BTreeMap<String, SourceLocation>,
    pub default_source: SourceLocation,
}

pub type SessionResolver =
    fn(&q3aformal_bundle::VerifiedBundle) -> Result<Option<VerifiedSession>, String>;

#[cfg(windows)]
pub(crate) struct BoundSession {
    identity: VerifiedSession,
    pub(crate) state: DebugSessionState,
}

#[cfg(windows)]
impl BoundSession {
    pub(crate) fn default_source(&self) -> &SourceLocation {
        &self.identity.default_source
    }

    pub(crate) fn signal_source(&self, name: &str) -> Result<Option<&SourceLocation>, String> {
        if !self.identity.known_signals.contains(name) {
            return Err(format!("Unknown waveform signal: {name}"));
        }
        Ok(self.identity.signal_sources.get(name))
    }

    pub(crate) fn attach(
        inspection: &mut Inspection,
        resolve: SessionResolver,
    ) -> Result<Option<Self>, String> {
        let Some(bundle) = &inspection.bundle else {
            return Ok(None);
        };
        let Some(path) = &bundle.indexed_path else {
            return Ok(None);
        };
        let Some(identity) = resolve(&bundle.inventory)? else {
            return Ok(None);
        };
        let waveform = inspection
            .waveform
            .as_mut()
            .ok_or("missing indexed trace")?;
        if bundle.inventory.manifest_sha256() != identity.bundle
            || path != &identity.trace_path
            || bundle.inventory.artifacts()[path].sha256 != identity.trace_sha256
            || waveform.indexed_identity().map(|(_, n, frame)| (n, frame))
                != Some((identity.frame_count, identity.candidate_frame))
            || waveform.indexed_signal_names().collect::<BTreeSet<_>>()
                != identity.known_signals.iter().map(String::as_str).collect()
        {
            return Err("The displayed trace differs from the formally verified trace".into());
        }
        let state = DebugSessionState {
            frame: identity.candidate_frame,
            signals: identity.default_signals.clone(),
            groups: identity.default_groups.clone(),
            source: identity.default_source.clone(),
            ..DebugSessionState::default()
        };
        let session = Self { identity, state };
        crate::session::encode(&session.context(), &session.state)?;
        apply(waveform, &session.state)?;
        inspection.preview.mark_replayed();
        Ok(Some(session))
    }

    fn context(&self) -> SessionContext<'_> {
        let identity = &self.identity;
        SessionContext {
            bundle: &identity.bundle,
            obligation: &identity.obligation,
            trace: &identity.trace,
            frame_count: identity.frame_count,
            known_signals: &identity.known_signals,
            default_groups: &identity.default_groups,
            known_sources: &identity.known_sources,
            default_source: &identity.default_source,
        }
    }

    pub(crate) fn open<T>(
        &mut self,
        path: &Path,
        waveform: &mut Waveform,
        prepare_source: impl FnOnce(&SourceLocation) -> Result<T, String>,
    ) -> Result<T, String> {
        let state = crate::session::read(&self.context(), path)?;
        let source = prepare_source(&state.source)?;
        apply(waveform, &state)?;
        self.state = state;
        Ok(source)
    }

    pub(crate) fn save(&self, path: &Path, waveform: &Waveform) -> Result<(), String> {
        let mut state = self.state.clone();
        waveform.update_session(&mut state);
        crate::session::write(&self.context(), path, &state)
    }
}

#[cfg(windows)]
fn apply(waveform: &mut Waveform, state: &DebugSessionState) -> Result<(), String> {
    waveform
        .apply_session(state)
        .map_err(|error| format!("Could not restore the saved debug waveform: {error}"))
}
