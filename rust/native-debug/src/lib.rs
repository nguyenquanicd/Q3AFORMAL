#![deny(unsafe_code)]

pub mod archive_project;
pub mod preview;
#[cfg_attr(windows, allow(unsafe_code))]
pub mod project_tree;
pub mod session;
mod session_binding;
pub mod waveform;

#[cfg(windows)]
#[allow(unsafe_code)]
mod canvas;

#[cfg(windows)]
#[allow(unsafe_code)]
mod win32;

#[cfg(windows)]
#[allow(unsafe_code)]
mod win32_project;

#[cfg(windows)]
#[allow(unsafe_code)]
mod win32_groups;

#[cfg(windows)]
#[allow(unsafe_code)]
mod win32_signals;

#[cfg(windows)]
#[allow(unsafe_code)]
mod win32_wave_input;

use std::path::Path;

pub use session_binding::{SessionResolver, VerifiedSession};

/// Open an empty editor or inspect an explicitly selected artifact.
pub fn launch(initial: Option<&Path>) -> Result<(), String> {
    #[cfg(windows)]
    return win32::run(initial, false);
    #[cfg(not(windows))]
    {
        let _ = initial;
        Err("Q3A_GUI_UNSUPPORTED: native GUI is available on Windows".into())
    }
}

/// Open the inspector with a formal verifier for bundle-bound sessions.
pub fn launch_with_sessions(
    initial: Option<&Path>,
    resolve: SessionResolver,
) -> Result<(), String> {
    #[cfg(windows)]
    return win32::run_with_sessions(initial, resolve);
    #[cfg(not(windows))]
    {
        let _ = resolve;
        launch(initial)
    }
}

/// Open a bundle in the reference debugger if the Rust viewer cannot replay it.
#[cfg(windows)]
pub type BundleFallback = fn(&Path) -> Result<(), String>;

/// Open the product debugger without a bundle. Validate a selection before loading it.
#[cfg(windows)]
pub fn launch_empty_product(
    resolve: SessionResolver,
    fallback: BundleFallback,
) -> Result<(), String> {
    win32::run_empty_product(resolve, fallback, None)
}

/// Exercise empty product startup, opening a bundle, and session save without showing a window.
#[cfg(windows)]
pub fn smoke_empty_product(
    resolve: SessionResolver,
    fallback: BundleFallback,
    bundle: &Path,
    session: &Path,
) -> Result<(), String> {
    win32::run_empty_product(resolve, fallback, Some((bundle, session)))
}

/// A debugger whose initial waveform is bound to formally replayed evidence.
#[cfg(windows)]
pub struct PreparedWitness {
    inspection: preview::Inspection,
    session: session_binding::BoundSession,
    resolve: SessionResolver,
}

#[cfg(windows)]
impl PreparedWitness {
    /// Prepare the verified waveform, or decline an unsupported bundle.
    pub fn open(directory: &Path, resolve: SessionResolver) -> Result<Option<Self>, String> {
        if !directory.is_dir() {
            return Ok(None);
        }
        let mut inspection = preview::inspect(directory)?;
        let Some(session) = session_binding::BoundSession::attach(&mut inspection, resolve)? else {
            return Ok(None);
        };
        Ok(Some(Self {
            inspection,
            session,
            resolve,
        }))
    }

    /// Show the already prepared waveform without reopening the initial evidence.
    pub fn launch(self) -> Result<(), String> {
        win32::run_prepared(self, None)
    }
}

/// Exercise native window creation and preview rendering on a hidden window.
#[cfg(windows)]
pub fn smoke(initial: Option<&Path>) -> Result<(), String> {
    win32::run(initial, true)
}

/// Exercise loading and expanding a source project without showing a window.
#[cfg(windows)]
pub fn smoke_project(root: &Path) -> Result<(), String> {
    win32::smoke_project_window(root)
}

/// Exercise native session controls and restore a saved waveform in a hidden window.
#[cfg(windows)]
pub fn smoke_with_sessions(
    initial: &Path,
    resolve: SessionResolver,
    session: &Path,
) -> Result<(), String> {
    win32::smoke_session_window(initial, resolve, session)
}
