//! Windows folder picker and lazy adapter for local and archived projects.

use crate::archive_project::ArchivedProject;
use crate::preview::Preview;
use crate::project_tree::{LocalProject, ProjectEntry};
use std::cell::RefCell;
use std::ffi::OsString;
use std::os::windows::ffi::{OsStrExt, OsStringExt};
use std::path::{Path, PathBuf};
use std::ptr::null;
use std::rc::Rc;
use windows_sys::Win32::Foundation::{HWND, LPARAM, RPC_E_CHANGED_MODE};
use windows_sys::Win32::System::Com::{
    COINIT_APARTMENTTHREADED, COINIT_DISABLE_OLE1DDE, CoInitializeEx, CoTaskMemFree, CoUninitialize,
};
use windows_sys::Win32::UI::Controls::*;
use windows_sys::Win32::UI::Shell::{
    BIF_EDITBOX, BIF_NEWDIALOGSTYLE, BIF_RETURNONLYFSDIRS, BROWSEINFOW, GPFIDL_DEFAULT,
    SHBrowseForFolderW, SHGetPathFromIDListEx,
};
use windows_sys::Win32::UI::WindowsAndMessaging::{SW_HIDE, SW_SHOWNA, SendMessageW, ShowWindow};

#[derive(Default)]
pub(super) struct ProjectTree {
    project: RefCell<Option<Project>>,
    nodes: RefCell<Vec<Node>>,
}

enum Project {
    Local(LocalProject),
    Archive(Rc<ArchivedProject>),
}

impl Project {
    fn children(&self, path: &Path) -> Result<Vec<ProjectEntry>, String> {
        match self {
            Self::Local(project) => project.children(path),
            Self::Archive(project) => project.children(path),
        }
    }

    fn preview(&self, path: &Path) -> Result<Preview, String> {
        match self {
            Self::Local(project) => project.preview(path),
            Self::Archive(project) => project.preview(path),
        }
    }
}

struct Node {
    path: PathBuf,
    directory: bool,
    expanded: bool,
}

impl ProjectTree {
    pub(super) fn open(&self, control: HWND, path: &Path) -> Result<(), String> {
        let project = LocalProject::open(path)?;
        let name = project
            .root()
            .file_name()
            .unwrap_or_else(|| project.root().as_os_str())
            .to_owned();
        self.display(control, Project::Local(project), name)
    }

    pub(super) fn replace_archive(
        &self,
        control: HWND,
        archive: Option<Rc<ArchivedProject>>,
    ) -> Result<(), String> {
        if let Some(archive) = archive {
            self.display(
                control,
                Project::Archive(archive),
                "Verified project snapshot".into(),
            )?;
        } else if self.has_archive() {
            self.clear(control);
        }
        Ok(())
    }

    fn has_archive(&self) -> bool {
        matches!(self.project.borrow().as_ref(), Some(Project::Archive(_)))
    }

    fn clear(&self, control: HWND) {
        // Deletion can notify the parent. Invalidate item keys before deleting
        // the native items without holding a borrow across the message.
        self.nodes.borrow_mut().clear();
        self.project.replace(None);
        // SAFETY: the live tree control owns the item handles.
        unsafe {
            SendMessageW(control, TVM_DELETEITEM, 0, TVI_ROOT);
            ShowWindow(control, SW_HIDE);
        }
    }

    fn display(&self, control: HWND, project: Project, name: OsString) -> Result<(), String> {
        let children = project.children(Path::new(""))?;
        let is_archive = matches!(project, Project::Archive(_));
        self.clear(control);
        self.project.replace(Some(project));
        let result = self.display_root(control, name, children, is_archive);
        if result.is_err() {
            self.clear(control);
        }
        result
    }

    fn display_root(
        &self,
        control: HWND,
        name: OsString,
        children: Vec<ProjectEntry>,
        is_archive: bool,
    ) -> Result<(), String> {
        let root = self.insert(
            control,
            TVI_ROOT,
            ProjectEntry {
                name,
                relative_path: PathBuf::new(),
                is_dir: true,
            },
            !children.is_empty(),
            true,
        )?;
        let mut rtl = None;
        for child in children {
            let directory = child.is_dir;
            let expand = is_archive && directory && child.name == "rtl";
            let item = self.insert(control, root, child, directory, !directory)?;
            if expand {
                rtl = Some(item);
            }
        }
        // SAFETY: root belongs to the live control and messages are synchronous.
        unsafe {
            SendMessageW(control, TVM_EXPAND, TVE_EXPAND as usize, root);
            if let Some(rtl) = rtl {
                SendMessageW(control, TVM_EXPAND, TVE_EXPAND as usize, rtl);
            }
            ShowWindow(control, SW_SHOWNA);
        }
        Ok(())
    }

    pub(super) fn notify(
        &self,
        control: HWND,
        tree: &NMTREEVIEWW,
    ) -> Result<Option<Preview>, String> {
        let Some(index) = usize::try_from(tree.itemNew.lParam)
            .ok()
            .and_then(|key| key.checked_sub(1))
        else {
            return Ok(None);
        };
        let (path, directory, expanded) = {
            let nodes = self.nodes.borrow();
            let Some(node) = nodes.get(index) else {
                return Ok(None);
            };
            (node.path.clone(), node.directory, node.expanded)
        };
        if tree.hdr.code == TVN_ITEMEXPANDINGW
            && tree.action == TVE_EXPAND
            && directory
            && !expanded
        {
            let children = self
                .project
                .borrow()
                .as_ref()
                .ok_or("No project is open")?
                .children(&path)?;
            self.nodes.borrow_mut()[index].expanded = true;
            let item = tree.itemNew.hItem;
            if children.is_empty() {
                let update = TVITEMW {
                    mask: TVIF_CHILDREN,
                    hItem: item,
                    cChildren: 0,
                    ..Default::default()
                };
                // SAFETY: update is live for the synchronous control message.
                unsafe {
                    SendMessageW(
                        control,
                        TVM_SETITEMW,
                        0,
                        (&update as *const TVITEMW) as LPARAM,
                    )
                };
            }
            self.insert_children(control, item, children)?;
        } else if tree.hdr.code == TVN_SELCHANGEDW && !directory {
            return self
                .project
                .borrow()
                .as_ref()
                .ok_or("No project is open")?
                .preview(&path)
                .map(Some);
        }
        Ok(None)
    }

    fn insert_children(
        &self,
        control: HWND,
        parent: HTREEITEM,
        children: Vec<ProjectEntry>,
    ) -> Result<(), String> {
        for child in children {
            let directory = child.is_dir;
            self.insert(control, parent, child, directory, !directory)?;
        }
        Ok(())
    }

    fn insert(
        &self,
        control: HWND,
        parent: HTREEITEM,
        entry: ProjectEntry,
        has_children: bool,
        expanded: bool,
    ) -> Result<HTREEITEM, String> {
        let mut wide: Vec<_> = entry.name.encode_wide().chain(std::iter::once(0)).collect();
        let key = {
            let mut nodes = self.nodes.borrow_mut();
            nodes.push(Node {
                path: entry.relative_path,
                directory: entry.is_dir,
                expanded,
            });
            nodes.len()
        };
        let item = TVINSERTSTRUCTW {
            hParent: parent,
            hInsertAfter: TVI_LAST,
            Anonymous: TVINSERTSTRUCTW_0 {
                item: TVITEMW {
                    mask: TVIF_TEXT | TVIF_PARAM | TVIF_CHILDREN,
                    pszText: wide.as_mut_ptr(),
                    lParam: key as LPARAM,
                    cChildren: i32::from(has_children),
                    ..TVITEMW::default()
                },
            },
        };
        // SAFETY: the tree copies the item and its name during this synchronous message.
        let handle = unsafe {
            SendMessageW(
                control,
                TVM_INSERTITEMW,
                0,
                (&item as *const TVINSERTSTRUCTW) as LPARAM,
            )
        };
        if handle == 0 {
            return Err("Could not add an entry to the project tree".to_owned());
        }
        Ok(handle)
    }
}

pub(super) fn pick_directory(owner: HWND) -> Result<Option<PathBuf>, String> {
    struct Apartment;
    impl Drop for Apartment {
        fn drop(&mut self) {
            // SAFETY: the successful initialization occurred on this same thread.
            unsafe { CoUninitialize() };
        }
    }

    let title: Vec<_> = "Open a local project directory"
        .encode_utf16()
        .chain(std::iter::once(0))
        .collect();
    // SAFETY: all Win32 pointers below are valid for the duration of the synchronous calls.
    unsafe {
        let status = CoInitializeEx(
            null(),
            (COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE) as u32,
        );
        if status < 0 && status != RPC_E_CHANGED_MODE {
            return Err("Could not initialize the Windows folder picker".into());
        }
        let _apartment = if status >= 0 { Some(Apartment) } else { None };
        let dialog = BROWSEINFOW {
            hwndOwner: owner,
            lpszTitle: title.as_ptr(),
            ulFlags: BIF_RETURNONLYFSDIRS
                | if status >= 0 {
                    BIF_NEWDIALOGSTYLE | BIF_EDITBOX
                } else {
                    0
                },
            ..Default::default()
        };
        let item = SHBrowseForFolderW(&dialog);
        if item.is_null() {
            return Ok(None);
        }
        let mut path = vec![0_u16; 32_768];
        let resolved =
            SHGetPathFromIDListEx(item, path.as_mut_ptr(), path.len() as u32, GPFIDL_DEFAULT);
        CoTaskMemFree(item.cast());
        if resolved == 0 {
            return Err("Could not resolve the selected project folder".into());
        }
        let length = path
            .iter()
            .position(|&unit| unit == 0)
            .ok_or("Unterminated project path")?;
        Ok(Some(PathBuf::from(OsString::from_wide(&path[..length]))))
    }
}
