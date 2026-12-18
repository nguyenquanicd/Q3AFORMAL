//! Win32 window and system dialog adapter. Preview decoding stays in safe Rust.

use crate::BundleFallback;
use crate::archive_project::ArchivedProject;
use crate::canvas;
use crate::preview::{self, Inspection, Preview};
use crate::session::SourceLocation;
use crate::session_binding::{BoundSession, SessionResolver};
use crate::waveform::{Navigation, SessionAction, Waveform};
use crate::win32_groups::{GroupMode, pick_group};
use crate::win32_project::{ProjectTree, pick_directory};
use crate::win32_signals::pick_signals;
use crate::win32_wave_input::{self, WM_WAVE_CLICK};
use std::cell::{Cell, RefCell};
use std::ffi::OsString;
use std::io;
use std::os::windows::ffi::OsStringExt;
use std::path::{Path, PathBuf};
use std::ptr::{null, null_mut};
use std::rc::Rc;

use windows_sys::Win32::Foundation::{
    ERROR_CLASS_ALREADY_EXISTS, HINSTANCE, HWND, LPARAM, LRESULT, POINT, RECT, WPARAM,
};
use windows_sys::Win32::Graphics::Gdi::{
    COLOR_WINDOW, DEFAULT_GUI_FONT, GetMonitorInfoW, GetStockObject, InvalidateRect,
    MONITOR_DEFAULTTONEAREST, MONITORINFO, MonitorFromWindow, SYSTEM_FIXED_FONT, ScreenToClient,
};
use windows_sys::Win32::System::LibraryLoader::GetModuleHandleW;
use windows_sys::Win32::UI::Controls::Dialogs::{
    CommDlgExtendedError, GetOpenFileNameW, GetSaveFileNameW, OFN_EXPLORER, OFN_FILEMUSTEXIST,
    OFN_NOCHANGEDIR, OFN_OVERWRITEPROMPT, OFN_PATHMUSTEXIST, OPENFILENAMEW,
};
use windows_sys::Win32::UI::Controls::{
    DRAWITEMSTRUCT, EM_GETSEL, EM_LINEINDEX, EM_LINELENGTH, EM_SCROLLCARET, EM_SETSEL,
    ICC_TREEVIEW_CLASSES, INITCOMMONCONTROLSEX, InitCommonControlsEx, NMHDR, NMTREEVIEWW,
    TVE_EXPAND, TVGN_CARET, TVGN_CHILD, TVGN_ROOT, TVM_EXPAND, TVM_GETNEXTITEM, TVM_SELECTITEM,
    TVN_ITEMEXPANDINGW, TVN_SELCHANGEDW, TVS_HASBUTTONS, TVS_HASLINES, TVS_LINESATROOT,
};
use windows_sys::Win32::UI::Input::KeyboardAndMouse::{
    EnableWindow, IsWindowEnabled, ReleaseCapture, SetCapture, SetFocus, VK_ESCAPE, VK_F11,
};
use windows_sys::Win32::UI::WindowsAndMessaging::*;

const OPEN_PREVIEW: usize = 100;
const WAVE_CANVAS: usize = 101;
const TOGGLE_FULLSCREEN: usize = 106;
const EXIT_FULLSCREEN: usize = 107;
const OPEN_PROJECT: usize = 108;
const PROJECT_TREE: usize = 109;
const OPEN_SESSION: usize = 110;
const SAVE_SESSION: usize = 111;
const JUMP_WITNESS: usize = 112;
const TOGGLE_MARKER: usize = 113;
const NEXT_MARKER: usize = 114;
const CYCLE_RADIX: usize = 115;
const SELECT_SIGNALS: usize = 116;
const PREVIOUS_CHANGE: usize = 117;
const NEXT_CHANGE: usize = 118;
const SAVE_GROUP: usize = 119;
const LOAD_GROUP: usize = 120;
const SHOW_SIGNAL_SOURCE: usize = 121;
const BRAND_LOGO: usize = 122;
const WAVE_COMMANDS: [(usize, &str, u8); 10] = [
    (JUMP_WITNESS, "Jump to witness\tCtrl+J", b'J'),
    (TOGGLE_MARKER, "Mark or clear cursor\tCtrl+M", b'M'),
    (NEXT_MARKER, "Next marker\tCtrl+N", b'N'),
    (CYCLE_RADIX, "Cycle radix\tCtrl+R", b'R'),
    (SELECT_SIGNALS, "Select signals…\tCtrl+L", b'L'),
    (PREVIOUS_CHANGE, "Previous signal change\tCtrl+B", b'B'),
    (NEXT_CHANGE, "Next signal change\tCtrl+F", b'F'),
    (SAVE_GROUP, "Save signal group…\tCtrl+G", b'G'),
    (LOAD_GROUP, "Use signal group…\tCtrl+U", b'U'),
    (SHOW_SIGNAL_SOURCE, "Show signal source\tCtrl+I", b'I'),
];
const WAVE_TOP: i32 = 76;
const DIVIDER_HEIGHT: i32 = 8;
const BOTTOM_MARGIN: i32 = 12;
const MIN_PANE: i32 = 64;
const SPLIT_SCALE: i32 = 1000;
const NAVIGATION: [(usize, &str, Navigation); 4] = [
    (102, "Previous", Navigation::Earlier),
    (103, "Next", Navigation::Later),
    (104, "Zoom +", Navigation::ZoomIn),
    (105, "Zoom −", Navigation::ZoomOut),
];
const STATIC_NO_PREFIX: u32 = 0x0080;
const STATIC_OWNER_DRAW: u32 = 0x000d;
const STATIC_NOTIFY: u32 = 0x0100;
const APP_TITLE: &str = "Q3AFORMAL Native Debugger";
const EMPTY_PRODUCT_BODY: &str = "No bundle loaded. Select Open bundle to begin.";
const EMPTY_BODY: &str = "Open a trace file or select a Q3AFORMAL bundle manifest.";

#[derive(Clone, Copy)]
struct Controls {
    open: HWND,
    logo: HWND,
    open_project: HWND,
    open_session: HWND,
    save_session: HWND,
    project_tree: HWND,
    label: HWND,
    viewer: HWND,
    canvas: HWND,
    navigation: [HWND; 4],
    wave_menu: HMENU,
    quit_on_close: bool,
}

struct WindowState {
    controls: Controls,
    waveform: RefCell<Option<Waveform>>,
    focused_signal: RefCell<Option<String>>,
    session: RefCell<Option<BoundSession>>,
    archive: RefCell<Option<Rc<ArchivedProject>>>,
    resolve_session: Option<SessionResolver>,
    bundle_mode: BundleMode,
    split: Cell<i32>,
    dragging: Cell<bool>,
    fullscreen: Cell<Option<WindowedPlacement>>,
    project: ProjectTree,
}

#[derive(Clone, Copy)]
enum BundleMode {
    Preview,
    Replay(Option<BundleFallback>),
}

impl BundleMode {
    fn requires_replay(self) -> bool {
        matches!(self, Self::Replay(_))
    }
}

enum SessionSmoke<'a> {
    Restore(&'a Path),
    Load { bundle: &'a Path, session: &'a Path },
}

#[derive(Clone, Copy)]
struct WindowedPlacement {
    placement: WINDOWPLACEMENT,
    style: isize,
    extended_style: isize,
}

struct Window {
    handle: HWND,
    state: Option<Box<WindowState>>,
}

impl Drop for Window {
    fn drop(&mut self) {
        // SAFETY: The handle is created on the current GUI thread. Destroying
        // an already-closed window simply reports failure.
        unsafe { DestroyWindow(self.handle) };
    }
}

struct Accelerator(HACCEL);

impl Drop for Accelerator {
    fn drop(&mut self) {
        // SAFETY: The handle belongs to this wrapper.
        unsafe { DestroyAcceleratorTable(self.0) };
    }
}

pub fn run(initial: Option<&Path>, hidden_smoke: bool) -> Result<(), String> {
    run_window(initial, hidden_smoke, None, None)
}

pub(super) fn run_with_sessions(
    initial: Option<&Path>,
    resolve: SessionResolver,
) -> Result<(), String> {
    run_window(initial, false, None, Some(resolve))
}

pub(super) fn smoke_project_window(root: &Path) -> Result<(), String> {
    run_window(None, true, Some(root), None)
}

pub(super) fn smoke_session_window(
    initial: &Path,
    resolve: SessionResolver,
    session: &Path,
) -> Result<(), String> {
    let directory = if initial
        .file_name()
        .is_some_and(|name| name == "manifest.json")
    {
        initial
            .parent()
            .filter(|parent| !parent.as_os_str().is_empty())
            .unwrap_or_else(|| Path::new("."))
    } else {
        initial
    };
    let prepared = super::PreparedWitness::open(directory, resolve)?
        .ok_or("No formally replayed indexed witness is available")?;
    run_prepared(prepared, Some(session))
}

pub(super) fn run_empty_product(
    resolve: SessionResolver,
    fallback: BundleFallback,
    smoke: Option<(&Path, &Path)>,
) -> Result<(), String> {
    show_window(
        empty_inspection(EMPTY_PRODUCT_BODY),
        smoke.is_some(),
        None,
        Some(resolve),
        smoke.map(|(bundle, session)| SessionSmoke::Load { bundle, session }),
        BundleMode::Replay(Some(fallback)),
    )
}

fn empty_inspection(text: &str) -> (Inspection, Option<BoundSession>) {
    (
        Inspection {
            preview: Preview {
                label: "No trace open".into(),
                text: text.into(),
            },
            waveform: None,
            bundle: None,
        },
        None,
    )
}

fn inspect_selection(
    path: &Path,
    resolve: Option<SessionResolver>,
) -> Result<(Inspection, Option<BoundSession>), String> {
    let mut inspection = preview::inspect(path)?;
    let session = match resolve {
        Some(resolve) => BoundSession::attach(&mut inspection, resolve)?,
        None => None,
    };
    Ok((inspection, session))
}

pub(super) fn run_prepared(
    prepared: super::PreparedWitness,
    smoke_session_path: Option<&Path>,
) -> Result<(), String> {
    show_window(
        (prepared.inspection, Some(prepared.session)),
        smoke_session_path.is_some(),
        None,
        Some(prepared.resolve),
        smoke_session_path.map(SessionSmoke::Restore),
        BundleMode::Replay(None),
    )
}

fn run_window(
    initial: Option<&Path>,
    hidden_smoke: bool,
    project_root: Option<&Path>,
    resolve_session: Option<SessionResolver>,
) -> Result<(), String> {
    let prepared = initial
        .map(|path| inspect_selection(path, resolve_session))
        .transpose()?
        .unwrap_or_else(|| empty_inspection(EMPTY_BODY));
    show_window(
        prepared,
        hidden_smoke,
        project_root,
        resolve_session,
        None,
        BundleMode::Preview,
    )
}

fn show_window(
    (inspection, session): (Inspection, Option<BoundSession>),
    hidden_smoke: bool,
    project_root: Option<&Path>,
    resolve_session: Option<SessionResolver>,
    session_smoke: Option<SessionSmoke<'_>>,
    bundle_mode: BundleMode,
) -> Result<(), String> {
    let class_name = wide("Q3AFORMALNativeInspector");
    let title = wide(APP_TITLE);

    // SAFETY: All pointers supplied to Win32 are valid for the duration of
    // their calls. All window handles are owned by this GUI thread.
    unsafe {
        let instance = GetModuleHandleW(null());
        if instance.is_null() {
            return Err(last_error("GetModuleHandleW"));
        }
        let common = INITCOMMONCONTROLSEX {
            dwSize: std::mem::size_of::<INITCOMMONCONTROLSEX>() as u32,
            dwICC: ICC_TREEVIEW_CLASSES,
        };
        if InitCommonControlsEx(&common) == 0 {
            return Err(last_error("InitCommonControlsEx project tree"));
        }
        let class = WNDCLASSW {
            lpfnWndProc: Some(window_proc),
            hInstance: instance,
            hCursor: LoadCursorW(null_mut(), IDC_ARROW),
            hbrBackground: (COLOR_WINDOW + 1) as _,
            lpszClassName: class_name.as_ptr(),
            ..Default::default()
        };
        if RegisterClassW(&class) == 0
            && io::Error::last_os_error().raw_os_error() != Some(ERROR_CLASS_ALREADY_EXISTS as i32)
        {
            return Err(last_error("RegisterClassW"));
        }
        let handle = CreateWindowExW(
            0,
            class_name.as_ptr(),
            title.as_ptr(),
            WS_OVERLAPPEDWINDOW,
            CW_USEDEFAULT,
            CW_USEDEFAULT,
            920,
            640,
            null_mut(),
            null_mut(),
            instance,
            null(),
        );
        if handle.is_null() {
            return Err(last_error("CreateWindowExW"));
        }
        let mut window = Window {
            handle,
            state: None,
        };
        let controls = make_controls(
            handle,
            instance,
            !hidden_smoke,
            bundle_mode.requires_replay(),
        )?;
        let has_waveform = inspection.waveform.is_some();
        let archive = archived_project(&inspection);
        let boxed = Box::new(WindowState {
            controls,
            waveform: RefCell::new(inspection.waveform),
            focused_signal: RefCell::new(None),
            session: RefCell::new(session),
            archive: RefCell::new(archive.clone()),
            resolve_session,
            bundle_mode,
            split: Cell::new(600),
            dragging: Cell::new(false),
            fullscreen: Cell::new(None),
            project: ProjectTree::default(),
        });
        let userdata = (&*boxed as *const WindowState) as isize;
        // The owning guard destroys the window before its boxed state is dropped.
        window.state = Some(boxed);
        SetWindowLongPtrW(handle, GWLP_USERDATA, userdata);
        let state = window.state.as_deref().expect("window state was installed");
        state
            .project
            .replace_archive(controls.project_tree, archive)?;
        refresh_waveform(handle, state);
        let source = state
            .session
            .borrow()
            .as_ref()
            .map(|session| archived_source(state, session.default_source()))
            .transpose()?
            .flatten();
        let displayed = if let Some((source, line)) = &source {
            display_source(controls, source, *line)?;
            source
        } else {
            display(controls, &inspection.preview)?;
            &inspection.preview
        };

        let bindings: Vec<_> = [
            ACCEL {
                fVirt: FVIRTKEY | FCONTROL,
                key: b'O' as u16,
                cmd: OPEN_PREVIEW as u16,
            },
            ACCEL {
                fVirt: FVIRTKEY,
                key: VK_F11,
                cmd: TOGGLE_FULLSCREEN as u16,
            },
            ACCEL {
                fVirt: FVIRTKEY,
                key: VK_ESCAPE,
                cmd: EXIT_FULLSCREEN as u16,
            },
        ]
        .into_iter()
        .chain(WAVE_COMMANDS.map(|(id, _, key)| ACCEL {
            fVirt: FVIRTKEY | FCONTROL,
            key: u16::from(key),
            cmd: id as u16,
        }))
        .collect();
        let accelerator = CreateAcceleratorTableW(bindings.as_ptr(), bindings.len() as i32);
        if accelerator.is_null() {
            return Err(last_error("CreateAcceleratorTableW"));
        }
        let accelerator = Accelerator(accelerator);

        if hidden_smoke {
            // Exercise the same WM_SIZE path used during an interactive resize.
            if SetWindowPos(
                handle,
                null_mut(),
                0,
                0,
                500,
                360,
                SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE,
            ) == 0
            {
                return Err(last_error("SetWindowPos smoke resize"));
            }
            let mut client = RECT::default();
            let mut viewer = RECT::default();
            if GetClientRect(handle, &mut client) == 0
                || GetWindowRect(controls.viewer, &mut viewer) == 0
                || viewer.right - viewer.left
                    != (client.right - viewer_left(controls, client.right) - 12).max(0)
                || viewer.bottom - viewer.top
                    != (client.bottom
                        - preview_top(client.bottom, has_waveform, state.split.get())
                        - BOTTOM_MARGIN)
                        .max(0)
            {
                return Err("Native viewer did not resize with its window".into());
            }
            if GetWindowLongPtrW(controls.viewer, GWL_STYLE) & ES_READONLY as isize == 0 {
                return Err("Native viewer is missing its read-only style".into());
            }
            let expected = wide(&edit_text(&displayed.text));
            let mut actual = vec![0_u16; expected.len()];
            let count = GetWindowTextW(controls.viewer, actual.as_mut_ptr(), actual.len() as i32);
            if count as usize != expected.len() - 1 || actual != expected {
                return Err("Native viewer did not retain the requested preview text".into());
            }
            if has_waveform {
                smoke_divider(handle, state, client.bottom)?;
                canvas::smoke(|dc, rect| {
                    let logo = DRAWITEMSTRUCT {
                        CtlID: BRAND_LOGO as u32,
                        hwndItem: controls.logo,
                        hDC: dc,
                        rcItem: RECT {
                            right: 154,
                            bottom: 28,
                            ..Default::default()
                        },
                        ..Default::default()
                    };
                    if SendMessageW(
                        handle,
                        WM_DRAWITEM,
                        BRAND_LOGO,
                        (&logo as *const DRAWITEMSTRUCT) as isize,
                    ) == 0
                    {
                        return false;
                    }
                    let item = DRAWITEMSTRUCT {
                        CtlID: WAVE_CANVAS as u32,
                        hwndItem: controls.canvas,
                        hDC: dc,
                        rcItem: rect,
                        ..Default::default()
                    };
                    SendMessageW(
                        handle,
                        WM_DRAWITEM,
                        WAVE_CANVAS,
                        (&item as *const DRAWITEMSTRUCT) as isize,
                    ) != 0
                })?;
                let before = state.waveform.borrow().as_ref().and_then(|waveform| {
                    waveform
                        .can_navigate(Navigation::Later)
                        .then(|| waveform.viewport().ticks())
                });
                if let Some(before) = before {
                    SendMessageW(handle, WM_COMMAND, NAVIGATION[1].0, 0);
                    let after = state
                        .waveform
                        .borrow()
                        .as_ref()
                        .expect("loaded waveform")
                        .viewport()
                        .ticks();
                    SendMessageW(handle, WM_COMMAND, NAVIGATION[0].0, 0);
                    let restored = state
                        .waveform
                        .borrow()
                        .as_ref()
                        .expect("loaded waveform")
                        .viewport()
                        .ticks();
                    if after[0] <= before[0] || restored != before {
                        return Err(
                            "Waveform Previous/Next did not move and restore its viewport".into(),
                        );
                    }
                }
            }
            smoke_fullscreen(handle, state, accelerator.0)?;
            if let Some(root) = project_root {
                smoke_project(handle, state, root)?;
            }
            if let Some(SessionSmoke::Restore(path)) = session_smoke {
                smoke_session(handle, state, path)?;
            } else {
                if IsWindowEnabled(controls.open_session) != 0
                    || IsWindowEnabled(controls.save_session) != 0
                {
                    return Err("Session actions enabled without a verified indexed witness".into());
                }
                if let Some(SessionSmoke::Load { bundle, session }) = session_smoke {
                    if state.waveform.borrow().is_some() || IsWindowEnabled(controls.open) == 0 {
                        return Err("Product debugger did not start ready to load a bundle".into());
                    }
                    open_selection(handle, state, bundle)?;
                    if IsWindowEnabled(controls.open_session) == 0
                        || IsWindowEnabled(controls.save_session) == 0
                    {
                        return Err(
                            "Loading a verified bundle did not enable session actions".into()
                        );
                    }
                    smoke_session(handle, state, session)?;
                }
            }
            return Ok(());
        }

        ShowWindow(window.handle, SW_SHOWNORMAL);
        SetFocus(controls.open);
        let mut message = MSG::default();
        loop {
            match GetMessageW(&mut message, null_mut(), 0, 0) {
                -1 => return Err(last_error("GetMessageW")),
                0 if message.wParam != 0 => return Err("Native window callback failed".into()),
                0 => return Ok(()),
                _ => {
                    if TranslateAcceleratorW(window.handle, accelerator.0, &message) == 0 {
                        TranslateMessage(&message);
                        DispatchMessageW(&message);
                    }
                }
            }
        }
    }
}

unsafe fn make_controls(
    parent: HWND,
    instance: HINSTANCE,
    quit_on_close: bool,
    require_replayed_bundle: bool,
) -> Result<Controls, String> {
    let make = |class_name: &str, text: &str, style: u32, ex_style, id| {
        let class_name = wide(class_name);
        let text = wide(text);
        // SAFETY: Parent and module handles are live, text is NUL-terminated,
        // and the integer control ID is the documented child-window value.
        let child = unsafe {
            CreateWindowExW(
                ex_style,
                class_name.as_ptr(),
                text.as_ptr(),
                WS_CHILD | WS_VISIBLE | style,
                0,
                0,
                0,
                0,
                parent,
                id as _,
                instance,
                null(),
            )
        };
        if child.is_null() {
            Err(last_error("CreateWindowExW child"))
        } else {
            Ok(child)
        }
    };
    let open_label = if require_replayed_bundle {
        "Open bundle"
    } else {
        "Open…"
    };
    let open = make("BUTTON", open_label, WS_TABSTOP, 0, OPEN_PREVIEW)?;
    let logo = make("STATIC", "", STATIC_OWNER_DRAW, 0, BRAND_LOGO)?;
    let open_project = make("BUTTON", "Open project…", WS_TABSTOP, 0, OPEN_PROJECT)?;
    let open_session = make("BUTTON", "Open session", WS_TABSTOP, 0, OPEN_SESSION)?;
    let save_session = make("BUTTON", "Save session", WS_TABSTOP, 0, SAVE_SESSION)?;
    let project_tree = make(
        "SysTreeView32",
        "",
        WS_TABSTOP | TVS_HASBUTTONS | TVS_HASLINES | TVS_LINESATROOT,
        WS_EX_CLIENTEDGE,
        PROJECT_TREE,
    )?;
    let label = make("STATIC", "", STATIC_NO_PREFIX, 0, 0)?;
    let viewer = make(
        "EDIT",
        "",
        WS_TABSTOP
            | WS_VSCROLL
            | WS_HSCROLL
            | (ES_MULTILINE | ES_READONLY | ES_NOHIDESEL | ES_AUTOHSCROLL | ES_AUTOVSCROLL) as u32,
        WS_EX_CLIENTEDGE,
        0,
    )?;
    let canvas = make(
        "STATIC",
        "",
        STATIC_OWNER_DRAW | STATIC_NOTIFY,
        WS_EX_CLIENTEDGE,
        WAVE_CANVAS,
    )?;
    let mut navigation = [null_mut(); 4];
    for (button, (id, name, _)) in navigation.iter_mut().zip(NAVIGATION) {
        *button = make("BUTTON", name, WS_TABSTOP, 0, id)?;
    }
    // SAFETY: The handles came from this window and fonts are borrowed stock
    // GDI handles owned by Windows.
    unsafe {
        win32_wave_input::install(canvas, parent)?;
        ShowWindow(project_tree, SW_HIDE);
        for child in [
            open,
            open_project,
            open_session,
            save_session,
            project_tree,
            label,
        ]
        .into_iter()
        .chain(navigation)
        {
            SendMessageW(
                child,
                WM_SETFONT,
                GetStockObject(DEFAULT_GUI_FONT) as usize,
                1,
            );
        }
        SendMessageW(
            viewer,
            WM_SETFONT,
            GetStockObject(SYSTEM_FIXED_FONT) as usize,
            1,
        );
    }
    let wave_menu = unsafe { attach_wave_menu(parent)? };
    Ok(Controls {
        open,
        logo,
        open_project,
        open_session,
        save_session,
        project_tree,
        label,
        viewer,
        canvas,
        navigation,
        wave_menu,
        quit_on_close,
    })
}

unsafe fn attach_wave_menu(window: HWND) -> Result<HMENU, String> {
    // SAFETY: The window is live and this thread owns the resulting menus.
    unsafe {
        let main = CreateMenu();
        if main.is_null() {
            return Err(last_error("CreateMenu"));
        }
        let wave = CreatePopupMenu();
        if wave.is_null() {
            let error = last_error("CreatePopupMenu");
            DestroyMenu(main);
            return Err(error);
        }
        if AppendMenuW(main, MF_POPUP, wave as usize, wide("&Waveform").as_ptr()) == 0 {
            let error = last_error("AppendMenuW waveform menu");
            DestroyMenu(wave);
            DestroyMenu(main);
            return Err(error);
        }
        for (id, label, _) in WAVE_COMMANDS {
            if AppendMenuW(wave, MF_STRING | MF_GRAYED, id, wide(label).as_ptr()) == 0 {
                let error = last_error("AppendMenuW waveform command");
                DestroyMenu(main);
                return Err(error);
            }
        }
        if SetMenu(window, main) == 0 {
            let error = last_error("SetMenu");
            DestroyMenu(main);
            return Err(error);
        }
        // The window now owns the menu and its submenu.
        Ok(wave)
    }
}

unsafe extern "system" fn window_proc(
    window: HWND,
    message: u32,
    word: WPARAM,
    long: LPARAM,
) -> LRESULT {
    // A panic must never unwind across Win32 callbacks.
    std::panic::catch_unwind(|| {
        // SAFETY: Win32 supplies these message parameters, and dispatch checks
        // the registered userdata before using the child handles.
        unsafe { dispatch(window, message, word, long) }
    })
    .unwrap_or_else(|_| {
        unsafe { PostQuitMessage(1) };
        0
    })
}

unsafe fn dispatch(window: HWND, message: u32, word: WPARAM, long: LPARAM) -> LRESULT {
    // SAFETY: The owning GUI window keeps the boxed state live throughout
    // dispatch. No RefCell borrow is retained across modal or layout calls.
    let state =
        unsafe { (GetWindowLongPtrW(window, GWLP_USERDATA) as *const WindowState).as_ref() };
    match message {
        WM_SIZE if state.is_some() => {
            // SAFETY: The window and the copied child handles are live.
            let state = state.expect("checked window state");
            let has_waveform = state.waveform.borrow().is_some();
            unsafe { resize(window, state.controls, has_waveform, state.split.get()) };
            0
        }
        WM_SETCURSOR if state.is_some() => {
            let state = state.expect("checked window state");
            let mut cursor = POINT::default();
            if state.dragging.get()
                || (unsafe {
                    GetCursorPos(&mut cursor) != 0 && ScreenToClient(window, &mut cursor) != 0
                } && unsafe { over_divider(window, state, cursor.x, cursor.y) })
            {
                unsafe { SetCursor(LoadCursorW(null_mut(), IDC_SIZENS)) };
                return 1;
            }
            unsafe { DefWindowProcW(window, message, word, long) }
        }
        WM_LBUTTONDOWN if state.is_some() => {
            let state = state.expect("checked window state");
            let (x, y) = mouse_position(long);
            if unsafe { over_divider(window, state, x, y) } {
                state.dragging.set(true);
                unsafe { SetCapture(window) };
                return 0;
            }
            unsafe { DefWindowProcW(window, message, word, long) }
        }
        WM_MOUSEMOVE if state.is_some_and(|state| state.dragging.get()) => {
            let state = state.expect("checked window state");
            let (_, y) = mouse_position(long);
            let mut area = RECT::default();
            if unsafe { GetClientRect(window, &mut area) } != 0 {
                let available = pane_space(area.bottom);
                if available >= 2 * MIN_PANE {
                    let wave_height = (y - WAVE_TOP).clamp(MIN_PANE, available - MIN_PANE);
                    state.split.set(wave_height * SPLIT_SCALE / available);
                    unsafe { resize(window, state.controls, true, state.split.get()) };
                }
            }
            0
        }
        WM_LBUTTONUP | WM_CANCELMODE
            if state.is_some_and(|state| state.dragging.replace(false)) =>
        {
            unsafe { ReleaseCapture() };
            0
        }
        WM_CAPTURECHANGED if state.is_some() => {
            state.expect("checked window state").dragging.set(false);
            0
        }
        WM_DRAWITEM if matches!(word, WAVE_CANVAS | BRAND_LOGO) && long != 0 => {
            if let Some(state) = state {
                // SAFETY: WM_DRAWITEM supplies a valid drawing record for the control.
                let item = unsafe { &*(long as *const DRAWITEMSTRUCT) };
                if word == BRAND_LOGO && item.hwndItem == state.controls.logo {
                    return unsafe { canvas::draw_logo(item.hDC, item.rcItem) } as isize;
                }
                if item.hwndItem == state.controls.canvas {
                    let wave = state.waveform.borrow();
                    let focused = state.focused_signal.borrow();
                    let active = wave.as_ref().and_then(|waveform| {
                        waveform.session_cursor()?;
                        active_signal(waveform, focused.as_deref())
                    });
                    return unsafe { canvas::draw(item.hDC, item.rcItem, wave.as_ref(), active) }
                        as isize;
                }
            }
            0
        }
        WM_WAVE_CLICK if state.is_some_and(|state| state.controls.canvas as usize == word) => {
            let state = state.expect("checked canvas owner");
            let sample = state.waveform.borrow().as_ref().and_then(|waveform| {
                unsafe { win32_wave_input::sample_at_click(state.controls.canvas, long, waveform) }
                    .map(|(frame, lane)| (frame, lane.map(str::to_owned)))
            });
            if let Some((frame, lane)) = sample {
                let result = update_waveform(state, SessionAction::Cursor(frame));
                if result.is_ok()
                    && let Some(lane) = lane
                {
                    state.focused_signal.replace(Some(lane));
                }
                unsafe { finish_wave_action(window, state, result) };
                return 1;
            }
            0
        }
        WM_NOTIFY if word == PROJECT_TREE && long != 0 => {
            let Some(state) = state else { return 0 };
            // SAFETY: The header is present on every WM_NOTIFY notification.
            let header = unsafe { &*(long as *const NMHDR) };
            if header.hwndFrom != state.controls.project_tree
                || !matches!(header.code, TVN_ITEMEXPANDINGW | TVN_SELCHANGEDW)
            {
                return unsafe { DefWindowProcW(window, message, word, long) };
            }
            // SAFETY: Both selected notifications carry NMTREEVIEWW.
            let event = unsafe { &*(long as *const NMTREEVIEWW) };
            let result = state.project.notify(state.controls.project_tree, event);
            match result {
                Ok(Some(preview)) => {
                    if let Err(error) = unsafe { display(state.controls, &preview) }
                        && state.controls.quit_on_close
                    {
                        unsafe { preview_error(window, &error) };
                    }
                }
                Err(error) if state.controls.quit_on_close => {
                    unsafe { preview_error(window, &error) };
                    return isize::from(header.code == TVN_ITEMEXPANDINGW);
                }
                _ => {}
            }
            0
        }
        WM_COMMAND if word & 0xffff == OPEN_PROJECT && (word >> 16) <= 1 => {
            if let Some(state) = state {
                let result = pick_directory(window).and_then(|selection| {
                    if let Some(root) = selection {
                        state.project.open(state.controls.project_tree, &root)?;
                        unsafe { refresh_waveform(window, state) };
                    }
                    Ok(())
                });
                if let Err(error) = result {
                    unsafe { preview_error(window, &error) };
                }
            }
            0
        }
        WM_COMMAND if word & 0xffff == OPEN_PREVIEW && (word >> 16) <= 1 => {
            if let Some(state) = state {
                // SAFETY: The current window is a valid dialog owner.
                let dialog = if state.bundle_mode.requires_replay() {
                    FileDialog::Bundle
                } else {
                    FileDialog::Preview
                };
                let selection = unsafe { pick_file(window, dialog) };
                let result = selection.and_then(|path| {
                    if let Some(path) = path {
                        unsafe { open_selection(window, state, &path)? };
                    }
                    Ok(())
                });
                if let Err(error) = result {
                    // SAFETY: The native owner is live on the callback thread.
                    unsafe { preview_error(window, &error) };
                }
            }
            0
        }
        WM_COMMAND if (word >> 16) <= 1 => {
            let id = word & 0xffff;
            if let Some(state) = state
                && matches!(id, OPEN_SESSION | SAVE_SESSION)
                && state.session.borrow().is_some()
            {
                let save = id == SAVE_SESSION;
                let dialog = if save {
                    FileDialog::SaveSession
                } else {
                    FileDialog::OpenSession
                };
                let result = unsafe { pick_file(window, dialog) }.and_then(|path| {
                    if let Some(path) = path {
                        if let Some((source, line)) = transfer_session(state, &path, save)? {
                            unsafe { display_source(state.controls, &source, line)? };
                        }
                        unsafe { refresh_waveform(window, state) };
                    }
                    Ok(())
                });
                if let Err(error) = result {
                    unsafe { preview_error(window, &error) };
                }
                return 0;
            }
            if let Some(state) = state
                && WAVE_COMMANDS.iter().any(|(command, _, _)| *command == id)
            {
                if state.session.borrow().is_some() {
                    let result = unsafe { run_wave_command(window, state, id) };
                    unsafe { finish_wave_action(window, state, result) };
                }
                return 0;
            }
            if let Some(state) = state
                && matches!(id, TOGGLE_FULLSCREEN | EXIT_FULLSCREEN)
            {
                let result = if state.fullscreen.get().is_some() {
                    unsafe { leave_fullscreen(window, state) }
                } else if id == TOGGLE_FULLSCREEN {
                    unsafe { enter_fullscreen(window, state) }
                } else {
                    Ok(())
                };
                if let Err(error) = result
                    && state.controls.quit_on_close
                {
                    unsafe { preview_error(window, &error) };
                }
                return 0;
            }
            if let Some(state) = state
                && let Some((_, _, direction)) =
                    NAVIGATION.iter().find(|(nav_id, _, _)| *nav_id == id)
            {
                let result = state
                    .waveform
                    .borrow_mut()
                    .as_mut()
                    .map_or(Ok(()), |waveform| waveform.navigate(*direction));
                if let Err(error) = result {
                    // SAFETY: The state borrow has ended before the modal dialog.
                    unsafe {
                        preview_error(
                            window,
                            &format!("Could not read this waveform window: {error}"),
                        )
                    };
                }
                // SAFETY: The native controls remain owned by this window.
                unsafe { refresh_waveform(window, state) };
                return 0;
            }
            unsafe { DefWindowProcW(window, message, word, long) }
        }
        WM_DESTROY => {
            // SAFETY: The callback runs on the message loop's thread.
            if state.is_some_and(|state| state.controls.quit_on_close) {
                unsafe { PostQuitMessage(0) };
            }
            0
        }
        WM_NCDESTROY => {
            // SAFETY: Forget the borrowed pointer before returning to the caller.
            unsafe { SetWindowLongPtrW(window, GWLP_USERDATA, 0) };
            unsafe { DefWindowProcW(window, message, word, long) }
        }
        _ => unsafe { DefWindowProcW(window, message, word, long) },
    }
}

unsafe fn refresh_waveform(window: HWND, state: &WindowState) {
    let (available, has_signals, navigation) = {
        let waveform = state.waveform.borrow();
        (
            waveform.is_some(),
            waveform
                .as_ref()
                .is_some_and(|wave| !wave.tracks.is_empty()),
            NAVIGATION.map(|(_, _, direction)| {
                waveform
                    .as_ref()
                    .is_some_and(|waveform| waveform.can_navigate(direction))
            }),
        )
    };
    let (session_available, has_groups) = {
        let session = state.session.borrow();
        (
            session.is_some(),
            session
                .as_ref()
                .is_some_and(|current| !current.state.groups.is_empty()),
        )
    };
    // SAFETY: The controls are owned by this window on the current thread.
    unsafe {
        ShowWindow(
            state.controls.canvas,
            if available { SW_SHOWNA } else { SW_HIDE },
        );
        for (button, enabled) in state.controls.navigation.into_iter().zip(navigation) {
            ShowWindow(button, if available { SW_SHOWNA } else { SW_HIDE });
            EnableWindow(button, enabled.into());
        }
        for button in [state.controls.open_session, state.controls.save_session] {
            EnableWindow(button, session_available.into());
        }
        for (command, _, _) in WAVE_COMMANDS {
            let enabled = session_available
                && match command {
                    PREVIOUS_CHANGE | NEXT_CHANGE | SAVE_GROUP | SHOW_SIGNAL_SOURCE => has_signals,
                    LOAD_GROUP => has_groups,
                    _ => true,
                };
            let availability = if enabled { MF_ENABLED } else { MF_GRAYED };
            EnableMenuItem(
                state.controls.wave_menu,
                command as u32,
                MF_BYCOMMAND | availability,
            );
        }
        resize(window, state.controls, available, state.split.get());
        InvalidateRect(state.controls.canvas, null(), 0);
    }
}

fn update_waveform(state: &WindowState, action: SessionAction) -> Result<(), String> {
    state
        .waveform
        .borrow_mut()
        .as_mut()
        .map_or(Ok(()), |waveform| {
            waveform
                .session_action(action)
                .map_err(|error| error.to_string())
        })
}

fn active_signal<'a>(waveform: &'a Waveform, focused: Option<&str>) -> Option<&'a str> {
    waveform
        .tracks
        .iter()
        .find(|track| focused == Some(track.name.as_str()))
        .or_else(|| waveform.tracks.first())
        .map(|track| track.name.as_str())
}

unsafe fn change_signal_frame(state: &WindowState, forward: bool) -> Result<(), String> {
    let (signal, frame) = {
        let mut wave = state.waveform.borrow_mut();
        let wave = wave.as_mut().ok_or("Missing the verified waveform")?;
        let focused = state.focused_signal.borrow();
        let Some(signal) = active_signal(wave, focused.as_deref()).map(str::to_owned) else {
            return Ok(());
        };
        let changed = wave
            .jump_to_signal_change(&signal, forward)
            .map_err(|error| error.to_string())?;
        (signal, changed.then(|| wave.session_cursor()).flatten())
    };
    let status = match frame {
        Some(frame) => format!("{signal} · frame {frame}"),
        None if forward => format!("{signal} · no later transition"),
        None => format!("{signal} · no earlier transition"),
    };
    unsafe { SetWindowTextW(state.controls.label, wide(&status).as_ptr()) };
    Ok(())
}

unsafe fn show_signal_source(state: &WindowState) -> Result<(), String> {
    let signal = {
        let waveform = state.waveform.borrow();
        let focused = state.focused_signal.borrow();
        waveform
            .as_ref()
            .and_then(|waveform| active_signal(waveform, focused.as_deref()))
            .map(str::to_owned)
    };
    let Some(signal) = signal else {
        return Ok(());
    };
    let source = {
        let session = state.session.borrow();
        let session = session
            .as_ref()
            .ok_or("Open a verified witness bundle first")?;
        session.signal_source(&signal)?.cloned()
    };
    if let Some(source) = source
        && let Some((preview, line)) = archived_source(state, &source)?
    {
        unsafe { display_source(state.controls, &preview, line)? };
        if let Some(session) = state.session.borrow_mut().as_mut() {
            session.state.source = source;
        }
    } else {
        let message = wide(&format!("{signal} · no archived source location"));
        unsafe { SetWindowTextW(state.controls.label, message.as_ptr()) };
    }
    Ok(())
}

fn selected_signals(state: &WindowState) -> Result<Vec<String>, String> {
    let wave = state.waveform.borrow();
    let wave = wave.as_ref().ok_or("Missing the verified waveform")?;
    Ok(wave.tracks.iter().map(|track| track.name.clone()).collect())
}

fn apply_signal_group(state: &WindowState, mode: GroupMode, name: &str) -> Result<(), String> {
    let mut session = state.session.borrow_mut();
    let session = session
        .as_mut()
        .ok_or("Open a verified witness bundle first")?;
    match mode {
        GroupMode::Save => {
            if name.is_empty() || name.len() > 80 {
                return Err("Enter a group name with 1 to 80 UTF-8 bytes".into());
            }
            let selected = selected_signals(state)?;
            if selected.is_empty() {
                return Err("Select at least one waveform signal".into());
            }
            session.state.groups.insert(name.to_owned(), selected);
        }
        GroupMode::Load => {
            let names = session
                .state
                .groups
                .get(name)
                .ok_or("Select a saved waveform group")?;
            update_waveform(state, SessionAction::SelectSignals(names.clone()))?;
        }
    }
    session.state.group = name.to_owned();
    Ok(())
}

fn edit_signal_group(window: HWND, state: &WindowState, mode: GroupMode) -> Result<(), String> {
    let (groups, current) = {
        let session = state.session.borrow();
        let session = session
            .as_ref()
            .ok_or("Open a verified witness bundle first")?;
        (session.state.groups.clone(), session.state.group.clone())
    };
    match mode {
        GroupMode::Save if selected_signals(state)?.is_empty() => return Ok(()),
        GroupMode::Load if groups.is_empty() => return Ok(()),
        _ => {}
    }
    if let Some(name) = pick_group(window, mode, &groups, &current)? {
        apply_signal_group(state, mode, &name)?;
    }
    Ok(())
}

unsafe fn finish_wave_action(window: HWND, state: &WindowState, result: Result<(), String>) {
    if let Err(error) = result
        && state.controls.quit_on_close
    {
        unsafe { preview_error(window, &error) };
    }
    unsafe { refresh_waveform(window, state) };
}

unsafe fn run_wave_command(
    window: HWND,
    state: &WindowState,
    command: usize,
) -> Result<(), String> {
    let action = match command {
        JUMP_WITNESS => {
            let source = state
                .session
                .borrow()
                .as_ref()
                .map(|session| session.default_source().clone());
            let preview = source
                .as_ref()
                .map(|source| archived_source(state, source))
                .transpose()?
                .flatten();
            update_waveform(state, SessionAction::Witness)?;
            if let Some(source) = source {
                if let Some((preview, line)) = preview {
                    unsafe { display_source(state.controls, &preview, line)? };
                }
                if let Some(session) = state.session.borrow_mut().as_mut() {
                    session.state.source = source;
                }
            }
            return Ok(());
        }
        TOGGLE_MARKER => SessionAction::ToggleMarker,
        NEXT_MARKER => SessionAction::NextMarker,
        CYCLE_RADIX => SessionAction::CycleRadix,
        PREVIOUS_CHANGE | NEXT_CHANGE => {
            return unsafe { change_signal_frame(state, command == NEXT_CHANGE) };
        }
        SAVE_GROUP => return edit_signal_group(window, state, GroupMode::Save),
        LOAD_GROUP => return edit_signal_group(window, state, GroupMode::Load),
        SHOW_SIGNAL_SOURCE => return unsafe { show_signal_source(state) },
        SELECT_SIGNALS => {
            let (all, selected) = {
                let wave = state.waveform.borrow();
                let wave = wave.as_ref().ok_or("Missing the verified waveform")?;
                (
                    wave.indexed_signal_names()
                        .map(str::to_owned)
                        .collect::<Vec<_>>(),
                    wave.tracks
                        .iter()
                        .map(|track| track.name.clone())
                        .collect::<Vec<_>>(),
                )
            };
            let Some(selected) = pick_signals(window, &all, &selected)? else {
                return Ok(());
            };
            SessionAction::SelectSignals(selected)
        }
        _ => return Err("Unknown waveform menu command".into()),
    };
    update_waveform(state, action)
}

fn pane_space(height: i32) -> i32 {
    (height - WAVE_TOP - DIVIDER_HEIGHT - BOTTOM_MARGIN).max(0)
}

fn preview_top(height: i32, has_waveform: bool, split: i32) -> i32 {
    if has_waveform {
        let available = pane_space(height);
        let minimum = MIN_PANE.min(available / 2);
        let waveform = (available * split / SPLIT_SCALE).clamp(minimum, available - minimum);
        WAVE_TOP + waveform + DIVIDER_HEIGHT
    } else {
        49
    }
}

unsafe fn resize(parent: HWND, controls: Controls, has_waveform: bool, split: i32) {
    let mut rect = RECT::default();
    // SAFETY: The rectangle is writable and the handles belong to the window.
    unsafe {
        if GetClientRect(parent, &mut rect) == 0 {
            return;
        }
        let show_logo = rect.right >= 700;
        let offset = if show_logo { 162 } else { 0 };
        ShowWindow(controls.logo, if show_logo { SW_SHOWNA } else { SW_HIDE });
        MoveWindow(controls.logo, 12, 10, 154, 29, 1);
        MoveWindow(controls.open, 12 + offset, 10, 94, 29, 1);
        MoveWindow(controls.open_project, 116 + offset, 10, 112, 29, 1);
        MoveWindow(controls.open_session, 238 + offset, 10, 104, 29, 1);
        MoveWindow(controls.save_session, 352 + offset, 10, 104, 29, 1);
        let label_left = 468 + offset;
        MoveWindow(
            controls.label,
            label_left,
            17,
            (rect.right - label_left - 12).max(0),
            22,
            1,
        );
        let left = viewer_left(controls, rect.right);
        if left > 12 {
            MoveWindow(
                controls.project_tree,
                12,
                49,
                left - 24,
                (rect.bottom - 61).max(0),
                1,
            );
        }
        let top = preview_top(rect.bottom, has_waveform, split);
        if has_waveform {
            for (index, button) in controls.navigation.into_iter().enumerate() {
                MoveWindow(button, left + index as i32 * 79, 44, 73, 25, 1);
            }
            MoveWindow(
                controls.canvas,
                left,
                WAVE_TOP,
                (rect.right - left - 12).max(0),
                top - WAVE_TOP - DIVIDER_HEIGHT,
                1,
            );
        }
        MoveWindow(
            controls.viewer,
            left,
            top,
            (rect.right - left - 12).max(0),
            (rect.bottom - top - BOTTOM_MARGIN).max(0),
            1,
        );
    }
}

fn viewer_left(controls: Controls, width: i32) -> i32 {
    // SAFETY: The tree control lives for the duration of the layout.
    let visible =
        unsafe { GetWindowLongPtrW(controls.project_tree, GWL_STYLE) & WS_VISIBLE as isize != 0 };
    if visible {
        (width / 3).clamp(72, 250) + 24
    } else {
        12
    }
}

fn mouse_position(long: LPARAM) -> (i32, i32) {
    ((long as i16).into(), ((long >> 16) as i16).into())
}

unsafe fn over_divider(window: HWND, state: &WindowState, x: i32, y: i32) -> bool {
    let mut area = RECT::default();
    if state.waveform.borrow().is_none() || unsafe { GetClientRect(window, &mut area) } == 0 {
        return false;
    }
    let top = preview_top(area.bottom, true, state.split.get());
    (viewer_left(state.controls, area.right)..area.right - 12).contains(&x)
        && (top - DIVIDER_HEIGHT..top).contains(&y)
}

unsafe fn smoke_project(window: HWND, state: &WindowState, root: &Path) -> Result<(), String> {
    let tree = state.controls.project_tree;
    state.project.open(tree, root)?;
    // SAFETY: Simulate expanding the fixture's directory and selecting its first source
    // via the same native tree messages used by the visible control.
    unsafe {
        refresh_waveform(window, state);
        let root_item = SendMessageW(tree, TVM_GETNEXTITEM, TVGN_ROOT as usize, 0);
        let directory = SendMessageW(tree, TVM_GETNEXTITEM, TVGN_CHILD as usize, root_item);
        if directory == 0 || SendMessageW(tree, TVM_EXPAND, TVE_EXPAND as usize, directory) == 0 {
            return Err("Could not expand the fixture's RTL folder".into());
        }
        let source = SendMessageW(tree, TVM_GETNEXTITEM, TVGN_CHILD as usize, directory);
        if source == 0 || SendMessageW(tree, TVM_SELECTITEM, TVGN_CARET as usize, source) == 0 {
            return Err("Could not select the fixture's source file".into());
        }
        let mut actual = [0_u16; 80];
        let length = GetWindowTextW(
            state.controls.viewer,
            actual.as_mut_ptr(),
            actual.len() as i32,
        );
        if length < 0
            || !String::from_utf16_lossy(&actual[..length as usize]).contains("module gui_smoke")
        {
            return Err("Project tree selection did not open the source preview".into());
        }
    }
    Ok(())
}

unsafe fn enter_fullscreen(window: HWND, state: &WindowState) -> Result<(), String> {
    let mut placement = WINDOWPLACEMENT {
        length: std::mem::size_of::<WINDOWPLACEMENT>() as u32,
        ..Default::default()
    };
    let mut monitor_info = MONITORINFO {
        cbSize: std::mem::size_of::<MONITORINFO>() as u32,
        ..Default::default()
    };
    // SAFETY: The parent is live on this GUI thread and both records are writable.
    unsafe {
        if GetWindowPlacement(window, &mut placement) == 0 {
            return Err(last_error("GetWindowPlacement"));
        }
        let monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
        if monitor.is_null() || GetMonitorInfoW(monitor, &mut monitor_info) == 0 {
            return Err(last_error("GetMonitorInfoW"));
        }
        if IsWindowVisible(window) == 0 {
            placement.showCmd = SW_HIDE as u32;
        }
        let style = GetWindowLongPtrW(window, GWL_STYLE);
        let extended_style = GetWindowLongPtrW(window, GWL_EXSTYLE);
        state.fullscreen.set(Some(WindowedPlacement {
            placement,
            style,
            extended_style,
        }));
        SetWindowLongPtrW(window, GWL_STYLE, style & !(WS_OVERLAPPEDWINDOW as isize));
        SetWindowLongPtrW(
            window,
            GWL_EXSTYLE,
            extended_style & !((WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE) as isize),
        );
        let area = monitor_info.rcMonitor;
        if SetWindowPos(
            window,
            null_mut(),
            area.left,
            area.top,
            area.right - area.left,
            area.bottom - area.top,
            SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOACTIVATE,
        ) == 0
        {
            let error = last_error("SetWindowPos fullscreen");
            leave_fullscreen(window, state)?;
            return Err(error);
        }
    }
    Ok(())
}

unsafe fn leave_fullscreen(window: HWND, state: &WindowState) -> Result<(), String> {
    let Some(saved) = state.fullscreen.get() else {
        return Ok(());
    };
    // SAFETY: The saved placement belongs to this live window.
    unsafe {
        SetWindowLongPtrW(window, GWL_STYLE, saved.style);
        SetWindowLongPtrW(window, GWL_EXSTYLE, saved.extended_style);
        if SetWindowPlacement(window, &saved.placement) == 0
            || SetWindowPos(
                window,
                null_mut(),
                0,
                0,
                0,
                0,
                SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE,
            ) == 0
        {
            return Err(last_error("Restore window placement"));
        }
    }
    state.fullscreen.set(None);
    Ok(())
}

/// The caller owns the live window and its controls on this thread.
unsafe fn open_selection(window: HWND, state: &WindowState, path: &Path) -> Result<(), String> {
    let (inspection, session) = match (
        state.bundle_mode,
        inspect_selection(path, state.resolve_session),
    ) {
        (BundleMode::Preview, result) => result?,
        (BundleMode::Replay(_), Ok((inspection, Some(session)))) => (inspection, Some(session)),
        (BundleMode::Replay(Some(fallback)), _) => return fallback(path),
        (BundleMode::Replay(None), Err(error)) => return Err(error),
        (BundleMode::Replay(None), Ok((_, None))) => {
            return Err("This bundle is outside the Rust debugger's replay profile. Open it with q3aformal-sourcecheck gui <bundle-directory>.".into());
        }
    };
    let archive = archived_project(&inspection);
    state
        .project
        .replace_archive(state.controls.project_tree, archive.clone())?;
    // SAFETY: The caller guarantees these window handles are live.
    unsafe { display(state.controls, &inspection.preview)? };
    state.waveform.replace(inspection.waveform);
    state.focused_signal.replace(None);
    state.session.replace(session);
    state.archive.replace(archive);
    let source = state
        .session
        .borrow()
        .as_ref()
        .map(|session| archived_source(state, session.default_source()))
        .transpose()?
        .flatten();
    if let Some((source, line)) = source {
        // SAFETY: The caller guarantees these window handles are live.
        unsafe { display_source(state.controls, &source, line)? };
    }
    // SAFETY: The caller owns the live window and its children.
    unsafe { refresh_waveform(window, state) };
    Ok(())
}

unsafe fn smoke_fullscreen(window: HWND, state: &WindowState, table: HACCEL) -> Result<(), String> {
    let send_key = |key: u16| {
        let message = MSG {
            hwnd: state.controls.viewer,
            message: WM_KEYDOWN,
            wParam: key.into(),
            ..Default::default()
        };
        // SAFETY: The existing accelerator table and child edit control are live.
        unsafe { TranslateAcceleratorW(window, table, &message) != 0 }
    };
    let mut before = RECT::default();
    let mut after = RECT::default();
    // SAFETY: The test exercises the real window procedure while the window stays hidden.
    unsafe {
        let style = GetWindowLongPtrW(window, GWL_STYLE);
        if GetWindowRect(window, &mut before) == 0
            || !send_key(VK_F11)
            || state.fullscreen.get().is_none()
            || GetWindowLongPtrW(window, GWL_STYLE) & WS_OVERLAPPEDWINDOW as isize != 0
            || !send_key(VK_ESCAPE)
            || state.fullscreen.get().is_some()
            || GetWindowLongPtrW(window, GWL_STYLE) != style
            || GetWindowRect(window, &mut after) == 0
            || (before.left, before.top, before.right, before.bottom)
                != (after.left, after.top, after.right, after.bottom)
            || IsWindowVisible(window) != 0
        {
            return Err("Native F11/Esc accelerators did not restore the hidden window".into());
        }
    }
    Ok(())
}

unsafe fn smoke_divider(window: HWND, state: &WindowState, height: i32) -> Result<(), String> {
    let initial = state.split.get();
    let y = preview_top(height, true, initial) - DIVIDER_HEIGHT / 2;
    let mut preview = RECT::default();
    // SAFETY: The mouse messages are sent synchronously to the live hidden parent.
    unsafe {
        let mut client = RECT::default();
        if GetClientRect(window, &mut client) == 0 {
            return Err(last_error("GetClientRect smoke divider"));
        }
        let x = viewer_left(state.controls, client.right) + 12;
        let point = |y: i32| (y << 16 | x) as isize;
        SendMessageW(window, WM_LBUTTONDOWN, 0, point(y));
        SendMessageW(window, WM_MOUSEMOVE, 0, point(y - 30));
        SendMessageW(window, WM_LBUTTONUP, 0, point(y - 30));
        let split = state.split.get();
        if split >= initial
            || state.dragging.get()
            || SetWindowPos(
                window,
                null_mut(),
                0,
                0,
                550,
                420,
                SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE,
            ) == 0
        {
            return Err("Native waveform divider did not drag and release".into());
        }
        let mut area = RECT::default();
        if GetClientRect(window, &mut area) == 0
            || GetWindowRect(state.controls.viewer, &mut preview) == 0
            || preview.bottom - preview.top
                != (area.bottom - preview_top(area.bottom, true, split) - BOTTOM_MARGIN).max(0)
        {
            return Err("Native waveform divider position was not retained on resize".into());
        }
    }
    Ok(())
}

fn archived_project(inspection: &Inspection) -> Option<Rc<ArchivedProject>> {
    inspection
        .bundle
        .as_ref()
        .and_then(|bundle| ArchivedProject::new(Rc::clone(&bundle.inventory)))
        .map(Rc::new)
}

fn archived_source(
    state: &WindowState,
    source: &SourceLocation,
) -> Result<Option<(Preview, usize)>, String> {
    let archive = state.archive.borrow();
    let Some(archive) = archive.as_ref() else {
        return Ok(None);
    };
    let logical = format!("rtl/{}", source.file);
    let logical = Path::new(&logical);
    if !archive.contains_file(logical) {
        return Ok(None);
    }
    let mut preview = archive.preview(logical)?;
    preview.label = format!("{}:{}:{}", preview.label, source.line, source.column);
    Ok(Some((preview, source.line)))
}

fn transfer_session(
    state: &WindowState,
    path: &Path,
    save: bool,
) -> Result<Option<(Preview, usize)>, String> {
    let mut session = state.session.borrow_mut();
    let session = session
        .as_mut()
        .ok_or("Open a verified witness bundle first")?;
    let mut waveform = state.waveform.borrow_mut();
    let waveform = waveform.as_mut().ok_or("Missing the verified waveform")?;
    if save {
        session.save(path, waveform)?;
        Ok(None)
    } else {
        let source = session.open(path, waveform, |source| archived_source(state, source))?;
        state.focused_signal.replace(None);
        Ok(source)
    }
}

unsafe fn smoke_session(window: HWND, state: &WindowState, path: &Path) -> Result<(), String> {
    if unsafe {
        IsWindowEnabled(state.controls.open_session) == 0
            || IsWindowEnabled(state.controls.save_session) == 0
    } {
        return Err("Session actions were unavailable for a verified witness".into());
    }
    let ticks = || {
        state
            .waveform
            .borrow()
            .as_ref()
            .expect("loaded waveform")
            .viewport()
            .ticks()
    };
    let original = ticks();
    transfer_session(state, path, true)?;
    unsafe { SendMessageW(window, WM_COMMAND, NAVIGATION[0].0, 0) };
    if ticks() == original {
        return Err("Session fixture did not support paging".into());
    }
    if let Some((source, line)) = transfer_session(state, path, false)? {
        unsafe {
            display_source(state.controls, &source, line)?;
            let mut start = 0_u32;
            let mut end = 0_u32;
            SendMessageW(
                state.controls.viewer,
                EM_GETSEL,
                (&mut start as *mut u32) as usize,
                (&mut end as *mut u32) as isize,
            );
            let expected_start: usize = source
                .text
                .lines()
                .take(line - 1)
                .map(|text| text.encode_utf16().count() + 2)
                .sum();
            let expected_length = source
                .text
                .lines()
                .nth(line - 1)
                .map_or(0, |text| text.encode_utf16().count());
            if (start as usize, end as usize) != (expected_start, expected_start + expected_length)
            {
                return Err("Restoring the session did not select its archived source line".into());
            }
        }
    } else if state.archive.borrow().is_some() {
        return Err("The smoke fixture did not restore its archived source".into());
    }
    if ticks() != original {
        return Err("Opening the session did not restore the saved waveform".into());
    }
    smoke_signal_groups(state, path)?;
    unsafe { smoke_wave_actions(window, state)? };
    Ok(())
}

unsafe fn smoke_wave_actions(window: HWND, state: &WindowState) -> Result<(), String> {
    use crate::session::Radix;

    let cursor = || {
        state
            .waveform
            .borrow()
            .as_ref()
            .and_then(Waveform::session_cursor)
    };
    let witness = cursor().ok_or("Missing session cursor")?;
    let mut rect = RECT::default();
    unsafe {
        if GetClientRect(state.controls.canvas, &mut rect) == 0 {
            return Err(last_error("GetClientRect waveform smoke"));
        }
        let clicked = (34 << 16) | (rect.right / 3).min(166) as isize;
        SendMessageW(state.controls.canvas, WM_LBUTTONDOWN, 0, clicked);
        let marker = cursor().ok_or("Missing clicked waveform frame")?;
        if marker == witness {
            return Err("Clicking the waveform did not move the cursor".into());
        }
        SendMessageW(window, WM_COMMAND, TOGGLE_MARKER, 0);
        SendMessageW(window, WM_COMMAND, JUMP_WITNESS, 0);
        if cursor() != Some(witness) {
            return Err("Witness menu action did not return to the witness".into());
        }
        SendMessageW(window, WM_COMMAND, NEXT_MARKER, 0);
        SendMessageW(window, WM_COMMAND, CYCLE_RADIX, 0);
        {
            let wave = state.waveform.borrow();
            let wave = wave.as_ref().ok_or("Missing wave after menu actions")?;
            if wave.session_cursor() != Some(marker)
                || wave.session_markers() != [marker]
                || wave.session_radix() != Some(Radix::Binary)
            {
                return Err("Waveform marker navigation or radix command failed".into());
            }
        }
        // Compare native dispatch to the waveform search without requiring
        // every smoke fixture to contain a changing selected signal.
        change_signal_frame(state, true)?;
        let expected = cursor();
        if expected != Some(marker) {
            // The same starting frame is available after jumping to the marker.
            SendMessageW(window, WM_COMMAND, NEXT_MARKER, 0);
            SendMessageW(window, WM_COMMAND, NEXT_CHANGE, 0);
            if cursor() != expected {
                return Err("Next signal change did not focus the active signal".into());
            }
        }
        smoke_signal_source(window, state)?;
    }
    Ok(())
}

unsafe fn smoke_signal_source(window: HWND, state: &WindowState) -> Result<(), String> {
    let expected = {
        let wave = state.waveform.borrow();
        let focused = state.focused_signal.borrow();
        let session = state.session.borrow();
        let Some(signal) = wave
            .as_ref()
            .and_then(|wave| active_signal(wave, focused.as_deref()))
        else {
            return Ok(());
        };
        session
            .as_ref()
            .expect("verified smoke session")
            .signal_source(signal)?
            .cloned()
    };
    if let Some(expected) = expected {
        unsafe { SendMessageW(window, WM_COMMAND, SHOW_SIGNAL_SOURCE, 0) };
        let session = state.session.borrow();
        let selected = session
            .as_ref()
            .ok_or("Missing the verified smoke session")?;
        if selected.state.source != expected {
            return Err("Show signal source did not restore the archived declaration".into());
        }
        let edit = state.controls.viewer;
        let mut first = 0_u32;
        let mut last = 0_u32;
        unsafe {
            SendMessageW(
                edit,
                EM_GETSEL,
                (&mut first as *mut u32) as usize,
                (&mut last as *mut u32) as isize,
            );
            if first >= last
                || SendMessageW(edit, EM_LINEINDEX, expected.line - 1, 0) != first as isize
            {
                return Err("Show signal source did not select its declaration line".into());
            }
        }
    }
    Ok(())
}

fn smoke_signal_groups(state: &WindowState, path: &Path) -> Result<(), String> {
    let selected = selected_signals(state)?;
    let group = "RTL – mẫu";
    apply_signal_group(state, GroupMode::Save, group)?;
    update_waveform(state, SessionAction::SelectSignals(Vec::new()))?;
    apply_signal_group(state, GroupMode::Load, group)?;
    if selected_signals(state)? != selected {
        return Err("Using a saved group did not restore the ordered signals".into());
    }
    transfer_session(state, path, true)?;
    let saved = std::fs::read_to_string(path).map_err(|error| error.to_string())?;
    if !saved.contains(group) {
        return Err("Saved session did not include the group".into());
    }
    Ok(())
}

enum FileDialog {
    Preview,
    Bundle,
    OpenSession,
    SaveSession,
}

unsafe fn pick_file(owner: HWND, kind: FileDialog) -> Result<Option<PathBuf>, String> {
    let mut selected = vec![0_u16; 32_768];
    let filter = wide(match kind {
        FileDialog::Preview => {
            "Trace or bundle manifest\0*.vcd;*.q3atrace;*.json;*.txt\0All files\0*.*\0"
        }
        FileDialog::Bundle => "Q3AFORMAL bundle manifest\0manifest.json\0",
        _ => "Q3A debug session (*.json)\0*.json\0",
    });
    let save = matches!(kind, FileDialog::SaveSession);
    let extension = wide("json");
    let mut dialog = OPENFILENAMEW {
        lStructSize: std::mem::size_of::<OPENFILENAMEW>() as u32,
        hwndOwner: owner,
        lpstrFilter: filter.as_ptr(),
        lpstrFile: selected.as_mut_ptr(),
        nMaxFile: selected.len() as u32,
        lpstrDefExt: if save { extension.as_ptr() } else { null() },
        Flags: OFN_EXPLORER
            | OFN_PATHMUSTEXIST
            | OFN_NOCHANGEDIR
            | if save {
                OFN_OVERWRITEPROMPT
            } else {
                OFN_FILEMUSTEXIST
            },
        ..Default::default()
    };
    // SAFETY: The dialog structure and its backing buffers live for the
    // modal call, and the filter is double-terminated.
    let result = unsafe {
        if save {
            GetSaveFileNameW(&mut dialog)
        } else {
            GetOpenFileNameW(&mut dialog)
        }
    };
    if result == 0 {
        let code = unsafe { CommDlgExtendedError() };
        return if code == 0 {
            Ok(None)
        } else {
            Err(format!("File dialog failed (0x{code:x})"))
        };
    }
    let count = selected
        .iter()
        .position(|value| *value == 0)
        .unwrap_or(selected.len());
    Ok(Some(PathBuf::from(OsString::from_wide(&selected[..count]))))
}

unsafe fn preview_error(window: HWND, message: &str) {
    let title = wide(APP_TITLE);
    let error = wide(message);
    // SAFETY: The strings are terminated, and the dialog copies them during the call.
    unsafe { MessageBoxW(window, error.as_ptr(), title.as_ptr(), MB_OK | MB_ICONERROR) };
}

unsafe fn display(controls: Controls, preview: &Preview) -> Result<(), String> {
    let text = wide(&edit_text(&preview.text));
    let label = wide(&preview.label);
    // SAFETY: Both strings are terminated and copied synchronously by the
    // corresponding child controls on this thread.
    unsafe {
        if SetWindowTextW(controls.viewer, text.as_ptr()) == 0
            || SetWindowTextW(controls.label, label.as_ptr()) == 0
        {
            return Err(last_error("SetWindowTextW"));
        }
    }
    Ok(())
}

unsafe fn display_source(controls: Controls, preview: &Preview, line: usize) -> Result<(), String> {
    unsafe {
        display(controls, preview)?;
        if let Some(line) = line
            .checked_sub(1)
            .and_then(|line| i32::try_from(line).ok())
        {
            let start = SendMessageW(controls.viewer, EM_LINEINDEX, line as usize, 0);
            if start >= 0 {
                let length = SendMessageW(controls.viewer, EM_LINELENGTH, start as usize, 0);
                SendMessageW(controls.viewer, EM_SETSEL, start as usize, start + length);
                SendMessageW(controls.viewer, EM_SCROLLCARET, 0, 0);
            }
        }
    }
    Ok(())
}

fn edit_text(text: &str) -> String {
    text.replace("\r\n", "\n").replace('\n', "\r\n")
}

fn last_error(operation: &str) -> String {
    format!("{operation}: {}", io::Error::last_os_error())
}

fn wide(text: &str) -> Vec<u16> {
    text.encode_utf16().chain([0]).collect()
}
