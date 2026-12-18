//! Native modal waveform signal picker with a case-insensitive filter.

use std::cell::{Cell, RefCell};
use std::io;
use std::ptr::{null, null_mut};
use windows_sys::Win32::Foundation::{HINSTANCE, HWND, LPARAM, WPARAM};
use windows_sys::Win32::Graphics::Gdi::{DEFAULT_GUI_FONT, GetStockObject};
use windows_sys::Win32::System::LibraryLoader::GetModuleHandleW;
use windows_sys::Win32::UI::WindowsAndMessaging::*;

const FILTER: usize = 201;
const LIST: usize = 202;
const MAX_SELECTED: usize = 16;

#[repr(C, align(4))]
struct EmptyDialog {
    header: DLGTEMPLATE,
    // No menu, predefined dialog class, and initially empty title.
    menu_class_title: [u16; 3],
}

fn empty_dialog() -> EmptyDialog {
    EmptyDialog {
        header: DLGTEMPLATE {
            style: WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_CENTER as u32 | DS_MODALFRAME as u32,
            cx: 320,
            cy: 245,
            ..Default::default()
        },
        menu_class_title: [0; 3],
    }
}

#[derive(Clone, Copy)]
struct Controls {
    filter: HWND,
    list: HWND,
    count: HWND,
    apply: HWND,
}

struct Selection<'a> {
    names: &'a [String],
    initial_order: Vec<usize>,
    folded: Vec<String>,
    chosen: Vec<bool>,
    visible: Vec<usize>,
}

impl<'a> Selection<'a> {
    fn new(names: &'a [String], selected: &[String]) -> Result<Self, String> {
        let mut chosen = vec![false; names.len()];
        let mut initial_order = Vec::new();
        for name in selected {
            let id = names
                .iter()
                .position(|candidate| candidate == name)
                .ok_or("The selected signal is missing from the trace dictionary")?;
            if std::mem::replace(&mut chosen[id], true) {
                return Err("The trace selection contains a duplicate signal".into());
            }
            initial_order.push(id);
        }
        Ok(Self {
            names,
            initial_order,
            folded: names.iter().map(|name| name.to_lowercase()).collect(),
            chosen,
            visible: Vec::new(),
        })
    }

    fn index_visible(&mut self, filter: &str) {
        let filter = filter.to_lowercase();
        self.visible.clear();
        self.visible.extend(
            self.folded
                .iter()
                .enumerate()
                .filter_map(|(id, name)| name.contains(&filter).then_some(id)),
        );
    }

    fn result(&self) -> Vec<String> {
        self.initial_order
            .iter()
            .copied()
            .chain((0..self.names.len()).filter(|id| !self.initial_order.contains(id)))
            .filter(|&id| self.chosen[id])
            .map(|id| self.names[id].clone())
            .collect()
    }
}

struct Picker<'a> {
    instance: HINSTANCE,
    controls: Cell<Option<Controls>>,
    selection: RefCell<Selection<'a>>,
    result: RefCell<Option<Result<Vec<String>, String>>>,
    finish: unsafe fn(HWND, isize),
}

pub(super) fn pick_signals(
    owner: HWND,
    all: &[String],
    selected: &[String],
) -> Result<Option<Vec<String>>, String> {
    let selection = Selection::new(all, selected)?;
    let instance = unsafe { GetModuleHandleW(null()) };
    if instance.is_null() {
        return Err(last_error("GetModuleHandleW"));
    }
    let picker = Picker {
        instance,
        controls: Cell::new(None),
        selection: RefCell::new(selection),
        result: RefCell::new(None),
        finish: end_modal,
    };
    let dialog = empty_dialog();
    // SAFETY: The template is DWORD aligned. The modal call and its callbacks
    // finish while the template, state, and borrowed trace dictionary are live.
    let status = unsafe {
        DialogBoxIndirectParamW(
            instance,
            &dialog.header,
            owner,
            Some(dialog_proc),
            (&picker as *const Picker<'_>) as isize,
        )
    };
    if status == -1 {
        return Err(last_error("DialogBoxIndirectParamW"));
    }
    picker.result.into_inner().transpose()
}

unsafe fn end_modal(dialog: HWND, status: isize) {
    unsafe { EndDialog(dialog, status) };
}

unsafe extern "system" fn dialog_proc(
    dialog: HWND,
    message: u32,
    word: WPARAM,
    long: LPARAM,
) -> isize {
    std::panic::catch_unwind(|| unsafe { dispatch(dialog, message, word, long) }).unwrap_or_else(
        |_| {
            // SAFETY: Abort the native modal loop without unwinding into Win32.
            unsafe { EndDialog(dialog, -1) };
            1
        },
    )
}

unsafe fn dispatch(dialog: HWND, message: u32, word: WPARAM, long: LPARAM) -> isize {
    let id = word & 0xffff;
    let initialize = message == WM_INITDIALOG;
    if !initialize && !matches!(message, WM_COMMAND | WM_CLOSE) {
        return 0;
    }
    let pointer = if initialize {
        unsafe { SetWindowLongPtrW(dialog, GWLP_USERDATA, long) };
        long
    } else {
        unsafe { GetWindowLongPtrW(dialog, GWLP_USERDATA) }
    };
    // SAFETY: Only the lifetime-bound pointer supplied by pick_signals is stored.
    let Some(state) = (unsafe { (pointer as *const Picker<'_>).as_ref() }) else {
        return 0;
    };
    if message == WM_CLOSE || (message == WM_COMMAND && id == IDCANCEL as usize) {
        unsafe { (state.finish)(dialog, IDCANCEL as isize) };
        return 1;
    }
    let result = if initialize {
        unsafe { make_controls(dialog, state.instance) }.and_then(|controls| {
            state.controls.set(Some(controls));
            refill(state, controls, "")?;
            unsafe { SendMessageW(dialog, DM_SETDEFID, IDOK as usize, 0) };
            Ok(())
        })
    } else if let Some(controls) = state.controls.get() {
        match (id, (word >> 16) as u32) {
            (FILTER, EN_CHANGE) => {
                // The filter control may re-enter before controls is set.
                let mut text = [0_u16; 256];
                let length = unsafe {
                    GetWindowTextW(controls.filter, text.as_mut_ptr(), text.len() as i32)
                };
                refill(
                    state,
                    controls,
                    &String::from_utf16_lossy(&text[..length as usize]),
                )
            }
            (LIST, LBN_SELCHANGE) => read_selection(state, controls),
            (id, _) if id == IDOK as usize => read_selection(state, controls).map(|()| {
                let names = state.selection.borrow().result();
                if names.len() <= MAX_SELECTED {
                    state.result.replace(Some(Ok(names)));
                    unsafe { (state.finish)(dialog, IDOK as isize) };
                }
            }),
            _ => return 0,
        }
    } else {
        return 0;
    };
    if let Err(error) = result {
        state.result.replace(Some(Err(error)));
        unsafe { (state.finish)(dialog, IDCANCEL as isize) };
    }
    1
}

unsafe fn make_controls(dialog: HWND, instance: HINSTANCE) -> Result<Controls, String> {
    let mut rect = Default::default();
    if unsafe { GetClientRect(dialog, &mut rect) } == 0 {
        return Err(last_error("GetClientRect"));
    }
    let (width, height) = (rect.right, rect.bottom);
    let title = wide("Waveform signals");
    unsafe { SetWindowTextW(dialog, title.as_ptr()) };
    let make = |class: &str, text: &str, style, ex_style, id, (x, y, w, h)| {
        let class = wide(class);
        let text = wide(text);
        // SAFETY: The dialog owns each child and both strings outlive this call.
        let control = unsafe {
            CreateWindowExW(
                ex_style,
                class.as_ptr(),
                text.as_ptr(),
                WS_CHILD | WS_VISIBLE | style,
                x,
                y,
                w,
                h,
                dialog,
                id as _,
                instance,
                null_mut(),
            )
        };
        if control.is_null() {
            return Err(last_error("CreateWindowExW signal picker control"));
        }
        unsafe {
            SendMessageW(
                control,
                WM_SETFONT,
                GetStockObject(DEFAULT_GUI_FONT) as usize,
                1,
            )
        };
        Ok(control)
    };
    make("STATIC", "Filter", 0, 0, 0, (12, 15, 48, 22))?;
    let filter = make(
        "EDIT",
        "",
        WS_TABSTOP | ES_AUTOHSCROLL as u32,
        WS_EX_CLIENTEDGE,
        FILTER,
        (64, 10, width - 76, 25),
    )?;
    let list = make(
        "LISTBOX",
        "",
        WS_TABSTOP
            | WS_VSCROLL
            | WS_HSCROLL
            | (LBS_MULTIPLESEL | LBS_NOINTEGRALHEIGHT | LBS_NOTIFY) as u32,
        WS_EX_CLIENTEDGE,
        LIST,
        (12, 44, width - 24, height - 92),
    )?;
    let count = make("STATIC", "", 0, 0, 0, (12, height - 35, width - 195, 25))?;
    let apply = make(
        "BUTTON",
        "Apply",
        WS_TABSTOP | BS_DEFPUSHBUTTON as u32,
        0,
        IDOK as usize,
        (width - 172, height - 39, 74, 27),
    )?;
    make(
        "BUTTON",
        "Cancel",
        WS_TABSTOP,
        0,
        IDCANCEL as usize,
        (width - 86, height - 39, 74, 27),
    )?;
    Ok(Controls {
        filter,
        list,
        count,
        apply,
    })
}

fn refill(state: &Picker<'_>, controls: Controls, filter: &str) -> Result<(), String> {
    let mut selection = state.selection.borrow_mut();
    selection.index_visible(filter);
    // Native listbox updates do not send LBN_SELCHANGE to the parent.
    unsafe { SendMessageW(controls.list, WM_SETREDRAW, 0, 0) };
    let result = (|| {
        unsafe { SendMessageW(controls.list, LB_RESETCONTENT, 0, 0) };
        let mut longest = 0;
        for &id in &selection.visible {
            let name = wide(&selection.names[id]);
            longest = longest.max(name.len());
            let row =
                unsafe { SendMessageW(controls.list, LB_ADDSTRING, 0, name.as_ptr() as isize) };
            if row < 0 {
                return Err("Could not add a waveform signal to the selection list".to_owned());
            }
            if selection.chosen[id] {
                unsafe { SendMessageW(controls.list, LB_SETSEL, 1, row) };
            }
        }
        unsafe {
            SendMessageW(
                controls.list,
                LB_SETHORIZONTALEXTENT,
                longest.saturating_mul(12),
                0,
            )
        };
        Ok(())
    })();
    unsafe {
        SendMessageW(controls.list, WM_SETREDRAW, 1, 0);
        windows_sys::Win32::Graphics::Gdi::InvalidateRect(controls.list, null(), 1);
    }
    update_count(controls, &selection.chosen);
    result
}

fn read_selection(state: &Picker<'_>, controls: Controls) -> Result<(), String> {
    let mut selection = state.selection.borrow_mut();
    let count = unsafe { SendMessageW(controls.list, LB_GETSELCOUNT, 0, 0) };
    if count < 0 {
        return Err("Could not read the waveform signal selection count".into());
    }
    let mut rows = vec![0_i32; count as usize];
    if count > 0 {
        let received = unsafe {
            SendMessageW(
                controls.list,
                LB_GETSELITEMS,
                rows.len(),
                rows.as_mut_ptr() as isize,
            )
        };
        if received != count {
            return Err("Could not read the selected waveform signals".into());
        }
    }
    let Selection {
        visible, chosen, ..
    } = &mut *selection;
    for &id in visible.iter() {
        chosen[id] = false;
    }
    for row in rows {
        let id = *visible
            .get(row as usize)
            .ok_or("Unknown waveform signal row")?;
        chosen[id] = true;
    }
    update_count(controls, chosen);
    Ok(())
}

fn update_count(controls: Controls, chosen: &[bool]) {
    let count = chosen.iter().filter(|&&value| value).count();
    let message = wide(&format!("{count} selected, maximum {MAX_SELECTED}"));
    unsafe {
        SetWindowTextW(controls.count, message.as_ptr());
        windows_sys::Win32::UI::Input::KeyboardAndMouse::EnableWindow(
            controls.apply,
            i32::from(count <= MAX_SELECTED),
        );
    }
}

fn wide(text: &str) -> Vec<u16> {
    text.encode_utf16().chain([0]).collect()
}

fn last_error(operation: &str) -> String {
    format!("{operation}: {}", io::Error::last_os_error())
}

#[cfg(test)]
mod tests {
    use super::*;

    unsafe fn end_hidden(dialog: HWND, _: isize) {
        unsafe { DestroyWindow(dialog) };
    }

    #[test]
    fn hidden_signal_dialog_applies_and_cancels_native_controls() {
        let names = ["top.alpha", "top.beta", "aux"].map(str::to_owned);
        let initially_selected = ["aux".to_owned()];
        let template = empty_dialog();
        for apply in [true, false] {
            let instance = unsafe { GetModuleHandleW(null()) };
            let picker = Picker {
                instance,
                controls: Cell::new(None),
                selection: RefCell::new(Selection::new(&names, &initially_selected).unwrap()),
                result: RefCell::new(None),
                finish: end_hidden,
            };
            // SAFETY: This window uses a template without WS_VISIBLE and
            // gets destroyed before the borrowed state leaves this iteration.
            unsafe {
                let dialog = CreateDialogIndirectParamW(
                    instance,
                    &template.header,
                    null_mut(),
                    Some(dialog_proc),
                    (&picker as *const Picker<'_>) as isize,
                );
                assert!(!dialog.is_null());
                struct Hidden(HWND);
                impl Drop for Hidden {
                    fn drop(&mut self) {
                        unsafe {
                            if IsWindow(self.0) != 0 {
                                DestroyWindow(self.0);
                            }
                        }
                    }
                }
                let _guard = Hidden(dialog);
                assert_eq!(IsWindowVisible(dialog), 0);
                let controls = picker.controls.get().expect("signal picker controls");
                let filter = wide("BETA");
                assert_ne!(SetWindowTextW(controls.filter, filter.as_ptr()), 0);
                assert_eq!(SendMessageW(controls.list, LB_GETCOUNT, 0, 0), 1);
                assert_eq!(SendMessageW(controls.list, LB_SETSEL, 1, 0), 0);
                let button = if apply {
                    controls.apply
                } else {
                    GetDlgItem(dialog, IDCANCEL)
                };
                assert!(!button.is_null());
                let id = if apply { IDOK } else { IDCANCEL };
                // A hidden dialog is not active, so send the same notification
                // delivered by the native push button when clicked.
                SendMessageW(dialog, WM_COMMAND, id as usize, button as isize);
                assert_eq!(IsWindow(dialog), 0);
            }
            let actual = picker.result.into_inner().transpose().unwrap();
            assert_eq!(
                actual,
                apply.then(|| vec!["aux".to_owned(), "top.beta".to_owned()])
            );
        }
    }

    #[test]
    fn filter_keeps_hidden_selection_and_preserves_signal_order() {
        let names = ["top.A", "Top.B", "top.A.B", "aux"].map(str::to_owned);
        let mut state = Selection::new(&names, &["aux".to_owned(), "top.A".to_owned()]).unwrap();
        state.index_visible("TOP.A");
        assert_eq!(state.visible, [0, 2]);
        state.chosen[2] = true;
        state.index_visible("TOP.B");
        assert_eq!(state.visible, [1]);
        state.chosen[1] = true;
        assert_eq!(state.result(), ["aux", "top.A", "Top.B", "top.A.B"]);
    }
}
