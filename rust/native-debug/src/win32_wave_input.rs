//! Relay owner-drawn waveform mouse input to the owning Win32 workbench.

use crate::{canvas, waveform::Waveform};
use windows_sys::Win32::Foundation::{HWND, LPARAM, LRESULT, RECT, WPARAM};
use windows_sys::Win32::UI::Shell::{DefSubclassProc, RemoveWindowSubclass, SetWindowSubclass};
use windows_sys::Win32::UI::WindowsAndMessaging::{
    GetClientRect, SendMessageW, WM_APP, WM_LBUTTONDOWN, WM_NCDESTROY,
};

pub(super) const WM_WAVE_CLICK: u32 = WM_APP + 1;
const SUBCLASS_ID: usize = 1;

/// Subclass a live waveform control owned by the supplied parent on this GUI thread.
pub(super) unsafe fn install(control: HWND, parent: HWND) -> Result<(), String> {
    // SAFETY: The caller supplies the live child and parent window handles.
    if unsafe { SetWindowSubclass(control, Some(dispatch), SUBCLASS_ID, parent as usize) } == 0 {
        return Err("Could not attach the waveform mouse handler".into());
    }
    Ok(())
}

unsafe extern "system" fn dispatch(
    hwnd: HWND,
    message: u32,
    word: WPARAM,
    long: LPARAM,
    subclass_id: usize,
    reference: usize,
) -> LRESULT {
    // SAFETY: The control and subclass are live during dispatch. The parent
    // was registered as a live owning window and outlives its child controls.
    unsafe {
        if message == WM_LBUTTONDOWN
            && SendMessageW(reference as HWND, WM_WAVE_CLICK, hwnd as usize, long) != 0
        {
            return 0;
        }
        if message == WM_NCDESTROY {
            RemoveWindowSubclass(hwnd, Some(dispatch), subclass_id);
        }
        DefSubclassProc(hwnd, message, word, long)
    }
}

/// Translate a child-relative WM_LBUTTONDOWN from the live waveform control.
pub(super) unsafe fn sample_at_click(
    control: HWND,
    position: LPARAM,
    waveform: &Waveform,
) -> Option<(u64, Option<&str>)> {
    waveform.session_cursor()?;
    let mut rect = RECT::default();
    // SAFETY: The supplied control is live, and rect is a writable output.
    if unsafe { GetClientRect(control, &mut rect) } == 0 {
        return None;
    }
    let x = i32::from(position as i16);
    let y = i32::from((position >> 16) as i16);
    let frame = canvas::frame_at_pixel(rect, waveform.viewport(), x, y)?;
    let lane = canvas::lane_at_pixel(rect, y)
        .and_then(|lane| waveform.tracks.get(lane))
        .map(|track| track.name.as_str());
    Some((frame, lane))
}
