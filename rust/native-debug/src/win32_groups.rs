//! Native save and load dialogs for debugger signal groups.

use std::cell::{Cell, RefCell};
use std::collections::BTreeMap;
use std::io;
use std::ptr::{null, null_mut};
use windows_sys::Win32::Foundation::{HINSTANCE, HWND, LPARAM, WPARAM};
use windows_sys::Win32::Graphics::Gdi::{DEFAULT_GUI_FONT, GetStockObject};
use windows_sys::Win32::System::LibraryLoader::GetModuleHandleW;
use windows_sys::Win32::UI::WindowsAndMessaging::*;

const NAME: usize = 301;
const STATUS: usize = 302;
const MAX_NAME_BYTES: usize = 80;
const STATIC_NO_PREFIX: u32 = 0x0080;

#[derive(Clone, Copy, PartialEq, Eq)]
pub(super) enum GroupMode {
    Save,
    Load,
}

#[repr(C, align(4))]
struct Template {
    header: DLGTEMPLATE,
    menu_class_title: [u16; 3],
}

impl Default for Template {
    fn default() -> Self {
        Self {
            header: DLGTEMPLATE {
                style: WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_CENTER as u32 | DS_MODALFRAME as u32,
                cx: 255,
                cy: 92,
                ..Default::default()
            },
            menu_class_title: [0; 3],
        }
    }
}

struct Picker<'a> {
    instance: HINSTANCE,
    mode: GroupMode,
    existing: &'a BTreeMap<String, Vec<String>>,
    selected: &'a str,
    name: Cell<HWND>,
    status: Cell<HWND>,
    result: RefCell<Option<Result<String, String>>>,
    finish: unsafe fn(HWND, isize),
}

pub(super) fn pick_group(
    owner: HWND,
    mode: GroupMode,
    existing: &BTreeMap<String, Vec<String>>,
    selected: &str,
) -> Result<Option<String>, String> {
    if mode == GroupMode::Load && existing.is_empty() {
        return Err("No waveform groups have been saved".into());
    }
    let instance = unsafe { GetModuleHandleW(null()) };
    if instance.is_null() {
        return Err(last_error("GetModuleHandleW"));
    }
    let picker = Picker {
        instance,
        mode,
        existing,
        selected,
        name: Cell::new(null_mut()),
        status: Cell::new(null_mut()),
        result: RefCell::new(None),
        finish: end_modal,
    };
    let template = Template::default();
    // SAFETY: The modal dialog and callbacks finish before their borrowed state expires.
    let code = unsafe {
        DialogBoxIndirectParamW(
            instance,
            &template.header,
            owner,
            Some(dialog_proc),
            (&picker as *const Picker<'_>) as isize,
        )
    };
    if code == -1 {
        return Err(last_error("DialogBoxIndirectParamW"));
    }
    picker.result.into_inner().transpose()
}

unsafe fn end_modal(dialog: HWND, code: isize) {
    unsafe { EndDialog(dialog, code) };
}

unsafe extern "system" fn dialog_proc(
    dialog: HWND,
    message: u32,
    word: WPARAM,
    long: LPARAM,
) -> isize {
    std::panic::catch_unwind(|| unsafe { dispatch(dialog, message, word, long) }).unwrap_or_else(
        |_| {
            unsafe { EndDialog(dialog, -1) };
            1
        },
    )
}

unsafe fn dispatch(dialog: HWND, message: u32, word: WPARAM, long: LPARAM) -> isize {
    let pointer = match message {
        WM_INITDIALOG => {
            unsafe { SetWindowLongPtrW(dialog, GWLP_USERDATA, long) };
            long
        }
        WM_COMMAND | WM_CLOSE => unsafe { GetWindowLongPtrW(dialog, GWLP_USERDATA) },
        _ => return 0,
    };
    // SAFETY: Userdata receives only the lifetime-bound Picker passed at initialization.
    let Some(state) = (unsafe { (pointer as *const Picker<'_>).as_ref() }) else {
        return 0;
    };
    let id = (word & 0xffff) as i32;
    match (message, id) {
        (WM_INITDIALOG, _) => {
            if let Err(error) = unsafe { initialize(dialog, state) } {
                state.result.replace(Some(Err(error)));
                unsafe { (state.finish)(dialog, IDCANCEL as isize) };
            }
        }
        (WM_CLOSE, _) | (WM_COMMAND, IDCANCEL) => unsafe {
            (state.finish)(dialog, IDCANCEL as isize)
        },
        (WM_COMMAND, IDOK) => match unsafe { read_name(state) } {
            Ok(name) => {
                state.result.replace(Some(Ok(name)));
                unsafe { (state.finish)(dialog, IDOK as isize) };
            }
            Err(error) => unsafe {
                SetWindowTextW(state.status.get(), wide(&error).as_ptr());
            },
        },
        _ => return 0,
    }
    1
}

unsafe fn read_name(state: &Picker<'_>) -> Result<String, String> {
    if state.mode == GroupMode::Load {
        let row = unsafe { SendMessageW(state.name.get(), CB_GETCURSEL, 0, 0) };
        return usize::try_from(row)
            .ok()
            .and_then(|row| state.existing.keys().nth(row))
            .cloned()
            .ok_or_else(|| "Select a saved waveform group".to_owned());
    }
    // 81 UTF-16 units suffice to detect input exceeding the UTF-8 byte limit.
    let mut text = [0u16; MAX_NAME_BYTES + 2];
    let length = unsafe { GetWindowTextW(state.name.get(), text.as_mut_ptr(), text.len() as i32) };
    let name = String::from_utf16(&text[..length.max(0) as usize])
        .map_err(|_| "Enter a valid UTF-8 group name")?;
    if name.is_empty() || name.len() > MAX_NAME_BYTES {
        return Err("Enter a group name with 1 to 80 UTF-8 bytes".into());
    }
    Ok(name)
}

unsafe fn initialize(dialog: HWND, state: &Picker<'_>) -> Result<(), String> {
    let mut rect = Default::default();
    if unsafe { GetClientRect(dialog, &mut rect) } == 0 {
        return Err(last_error("GetClientRect group picker"));
    }
    let save = state.mode == GroupMode::Save;
    let title = if save {
        "Save signal group"
    } else {
        "Load signal group"
    };
    unsafe { SetWindowTextW(dialog, wide(title).as_ptr()) };
    let make = |class: &str, label: &str, style: u32, id: usize, (x, y, w, h)| {
        // SAFETY: Dialog is live, and both temporary UTF-16 strings survive the call.
        let handle = unsafe {
            CreateWindowExW(
                0,
                wide(class).as_ptr(),
                wide(label).as_ptr(),
                WS_CHILD | WS_VISIBLE | style,
                x,
                y,
                w,
                h,
                dialog,
                id as _,
                state.instance,
                null_mut(),
            )
        };
        if handle.is_null() {
            return Err(last_error("CreateWindowExW group picker control"));
        }
        unsafe {
            SendMessageW(
                handle,
                WM_SETFONT,
                GetStockObject(DEFAULT_GUI_FONT) as usize,
                1,
            )
        };
        Ok(handle)
    };
    let width = rect.right;
    let height = rect.bottom;
    make(
        "STATIC",
        "Group name",
        STATIC_NO_PREFIX,
        0,
        (12, 12, 86, 22),
    )?;
    let combo = make(
        "COMBOBOX",
        "",
        WS_TABSTOP | WS_VSCROLL | if save { CBS_DROPDOWN } else { CBS_DROPDOWNLIST } as u32,
        NAME,
        (103, 8, width - 115, 130),
    )?;
    state.name.set(combo);
    let status = make(
        "STATIC",
        "",
        STATIC_NO_PREFIX,
        STATUS,
        (12, 39, width - 24, 22),
    )?;
    state.status.set(status);
    let label = if save { "Save" } else { "Load" };
    make(
        "BUTTON",
        label,
        WS_TABSTOP | BS_DEFPUSHBUTTON as u32,
        IDOK as usize,
        (width - 174, height - 37, 74, 27),
    )?;
    make(
        "BUTTON",
        "Cancel",
        WS_TABSTOP,
        IDCANCEL as usize,
        (width - 86, height - 37, 74, 27),
    )?;
    let mut initial = None;
    for name in state.existing.keys() {
        // SAFETY: The combo copies the NUL-terminated value synchronously.
        let index = unsafe { SendMessageW(combo, CB_ADDSTRING, 0, wide(name).as_ptr() as isize) };
        if index < 0 {
            return Err("Could not add the saved waveform group to the picker".into());
        }
        if name == state.selected {
            initial = Some(index as usize);
        }
    }
    unsafe {
        if save {
            SendMessageW(combo, CB_LIMITTEXT, MAX_NAME_BYTES + 1, 0);
        }
        if let Some(index) = initial.or_else(|| (!save && !state.existing.is_empty()).then_some(0))
        {
            SendMessageW(combo, CB_SETCURSEL, index, 0);
        }
        SendMessageW(dialog, DM_SETDEFID, IDOK as usize, 0);
    }
    Ok(())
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

    unsafe fn destroy(dialog: HWND, _: isize) {
        unsafe { DestroyWindow(dialog) };
    }

    #[test]
    fn hidden_group_picker_preserves_exact_names_and_handles_cancel() {
        let existing = BTreeMap::from([
            ("é".into(), vec!["clk".into()]),
            ("grüppe  ".into(), vec!["req".into()]),
        ]);
        let template = Template::default();
        for (mode, accept) in [
            (GroupMode::Save, true),
            (GroupMode::Load, true),
            (GroupMode::Save, false),
        ] {
            let instance = unsafe { GetModuleHandleW(null()) };
            let picker = Picker {
                instance,
                mode,
                existing: &existing,
                selected: "é",
                name: Cell::new(null_mut()),
                status: Cell::new(null_mut()),
                result: RefCell::new(None),
                finish: destroy,
            };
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
                assert_eq!(read_name(&picker).unwrap(), "é");
                if mode == GroupMode::Save {
                    SetWindowTextW(picker.name.get(), wide(&"é".repeat(41)).as_ptr());
                    SendMessageW(dialog, WM_COMMAND, IDOK as usize, 0);
                    assert_ne!(IsWindow(dialog), 0);
                    assert!(picker.result.borrow().is_none());
                    SetWindowTextW(picker.name.get(), wide(" Unicode µ  ").as_ptr());
                } else {
                    SendMessageW(picker.name.get(), CB_SETCURSEL, 0, 0);
                }
                let button = if accept { IDOK } else { IDCANCEL };
                SendMessageW(
                    dialog,
                    WM_COMMAND,
                    button as usize,
                    GetDlgItem(dialog, button) as isize,
                );
                assert_eq!(IsWindow(dialog), 0);
            }
            assert_eq!(
                picker.result.into_inner().transpose().unwrap(),
                accept.then(|| if mode == GroupMode::Save {
                    " Unicode µ  ".into()
                } else {
                    "grüppe  ".into()
                }),
            );
        }
    }
}
