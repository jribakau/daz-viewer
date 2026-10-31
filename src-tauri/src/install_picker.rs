//! One dialog for everything the installer takes: archives, or a folder. A system file dialog picks
//! files or a folder, never both, so this is the files one with a button of its own, "Install this
//! folder": the folder selected in the list, else the one it is showing. What was picked is the
//! installer's to work out. The plugin's picker can't add a button.

use std::path::{Path, PathBuf};

/// The dialog's filter: "*.zip;*.rar".
pub(crate) fn filter_spec(extensions: &[String]) -> String {
    extensions.iter().map(|e| format!("*.{}", e.trim_start_matches('.'))).collect::<Vec<_>>().join(";")
}

/// What "Install this folder" means: the selection when it is a folder (a zip reads as a folder to
/// the shell, and isn't one), else the folder on show. None where neither is on disk (This PC).
pub(crate) fn folder_to_install(selected: Option<PathBuf>, showing: Option<PathBuf>) -> Option<PathBuf> {
    selected.filter(|p| Path::is_dir(p)).or(showing.filter(|p| Path::is_dir(p)))
}

#[cfg(windows)]
mod dialog {
    use super::*;
    use std::os::windows::ffi::OsStrExt;
    use std::sync::{Arc, Mutex};
    use windows::core::{implement, Interface, Ref, Result, HSTRING, PCWSTR};
    use windows::Win32::Foundation::{ERROR_CANCELLED, HWND, S_OK};
    use windows::Win32::System::Com::{CoCreateInstance, CoInitializeEx, CoTaskMemFree, CoUninitialize, CLSCTX_INPROC_SERVER, COINIT_APARTMENTTHREADED};
    use windows::Win32::UI::Shell::Common::COMDLG_FILTERSPEC;
    use windows::Win32::UI::Shell::{
        FileOpenDialog, IFileDialog, IFileDialogControlEvents, IFileDialogControlEvents_Impl, IFileDialogCustomize, IFileDialogEvents, IFileDialogEvents_Impl, IFileOpenDialog, IShellItem, SHCreateItemFromParsingName,
        FDE_OVERWRITE_RESPONSE, FDE_SHAREVIOLATION_RESPONSE, FOS_ALLOWMULTISELECT, FOS_FILEMUSTEXIST, FOS_FORCEFILESYSTEM, FOS_PATHMUSTEXIST, SIGDN_FILESYSPATH,
    };

    const FOLDER_BUTTON: u32 = 1;

    fn wide(s: &str) -> Vec<u16> {
        std::ffi::OsStr::new(s).encode_wide().chain(Some(0)).collect()
    }

    fn path_of(item: &IShellItem) -> Option<PathBuf> {
        // SAFETY: the string the shell allocated is copied, then freed with the allocator it asks for
        unsafe {
            let name = item.GetDisplayName(SIGDN_FILESYSPATH).ok()?;
            let path = name.to_string().ok().map(PathBuf::from);
            CoTaskMemFree(Some(name.0 as *const _));
            path
        }
    }

    #[implement(IFileDialogEvents, IFileDialogControlEvents)]
    struct Events {
        folder: Arc<Mutex<Option<PathBuf>>>,
    }

    #[allow(non_snake_case)]
    impl IFileDialogControlEvents_Impl for Events_Impl {
        fn OnButtonClicked(&self, dialog: Ref<IFileDialogCustomize>, control: u32) -> Result<()> {
            if control != FOLDER_BUTTON {
                return Ok(());
            }
            let dialog: IFileDialog = dialog.ok()?.cast()?;
            // SAFETY: called by the dialog on its own thread, while it is open
            let (selected, showing) = unsafe { (dialog.GetCurrentSelection().ok(), dialog.GetFolder().ok()) };
            // a click on This PC, which has no folder on disk, leaves the dialog open
            let Some(folder) = folder_to_install(selected.as_ref().and_then(path_of), showing.as_ref().and_then(path_of)) else {
                return Ok(());
            };
            *self.folder.lock().unwrap() = Some(folder);
            // SAFETY: as above; S_OK makes Show return as if the dialog was accepted
            unsafe { dialog.Close(S_OK) }
        }
        fn OnItemSelected(&self, _: Ref<IFileDialogCustomize>, _: u32, _: u32) -> Result<()> {
            Ok(())
        }
        fn OnCheckButtonToggled(&self, _: Ref<IFileDialogCustomize>, _: u32, _: windows::core::BOOL) -> Result<()> {
            Ok(())
        }
        fn OnControlActivating(&self, _: Ref<IFileDialogCustomize>, _: u32) -> Result<()> {
            Ok(())
        }
    }

    #[allow(non_snake_case)]
    impl IFileDialogEvents_Impl for Events_Impl {
        fn OnFileOk(&self, _: Ref<IFileDialog>) -> Result<()> {
            Ok(())
        }
        fn OnFolderChanging(&self, _: Ref<IFileDialog>, _: Ref<IShellItem>) -> Result<()> {
            Ok(())
        }
        fn OnFolderChange(&self, _: Ref<IFileDialog>) -> Result<()> {
            Ok(())
        }
        fn OnSelectionChange(&self, _: Ref<IFileDialog>) -> Result<()> {
            Ok(())
        }
        fn OnShareViolation(&self, _: Ref<IFileDialog>, _: Ref<IShellItem>) -> Result<FDE_SHAREVIOLATION_RESPONSE> {
            Ok(FDE_SHAREVIOLATION_RESPONSE(0))
        }
        fn OnTypeChange(&self, _: Ref<IFileDialog>) -> Result<()> {
            Ok(())
        }
        fn OnOverwrite(&self, _: Ref<IFileDialog>, _: Ref<IShellItem>) -> Result<FDE_OVERWRITE_RESPONSE> {
            Ok(FDE_OVERWRITE_RESPONSE(0))
        }
    }

    /// Asks, and answers with what was picked; empty when the dialog was cancelled.
    pub(super) fn pick(owner: isize, start: Option<&str>, extensions: &[String]) -> Result<Vec<PathBuf>> {
        // SAFETY: the dialog and what it uses live on this thread, an apartment of its own (pick_install_paths)
        unsafe {
            let dialog: IFileOpenDialog = CoCreateInstance(&FileOpenDialog, None, CLSCTX_INPROC_SERVER)?;
            dialog.SetOptions(dialog.GetOptions()? | FOS_ALLOWMULTISELECT | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST | FOS_FORCEFILESYSTEM)?;
            dialog.SetTitle(&HSTRING::from("Install archives or a folder"))?;
            dialog.SetOkButtonLabel(&HSTRING::from("Install"))?;
            let name = wide("Archives");
            let spec = wide(&filter_spec(extensions));
            dialog.SetFileTypes(&[COMDLG_FILTERSPEC { pszName: PCWSTR(name.as_ptr()), pszSpec: PCWSTR(spec.as_ptr()) }])?;
            if let Some(start) = start {
                // a folder since gone isn't worth failing for: the dialog picks its own
                if let Ok(item) = SHCreateItemFromParsingName::<_, _, IShellItem>(&HSTRING::from(start), None) {
                    let _ = dialog.SetFolder(&item);
                }
            }
            let customize: IFileDialogCustomize = dialog.cast()?;
            customize.AddPushButton(FOLDER_BUTTON, &HSTRING::from("Install this folder"))?;
            let folder = Arc::new(Mutex::new(None));
            let events: IFileDialogEvents = Events { folder: folder.clone() }.into();
            let cookie = dialog.Advise(&events)?;
            let shown = dialog.Show(Some(HWND(owner as *mut _)));
            let _ = dialog.Unadvise(cookie);
            if let Err(e) = shown {
                return if e.code() == ERROR_CANCELLED.to_hresult() { Ok(Vec::new()) } else { Err(e) };
            }
            if let Some(folder) = folder.lock().unwrap().take() {
                return Ok(vec![folder]);
            }
            let results = dialog.GetResults()?;
            let mut out = Vec::new();
            for i in 0..results.GetCount()? {
                out.extend(path_of(&results.GetItemAt(i)?));
            }
            Ok(out)
        }
    }

    /// An apartment of its own for as long as `run` takes: a pool thread's may be another kind, or none.
    pub(super) fn in_apartment<T: Send + 'static>(run: impl FnOnce() -> T + Send + 'static) -> Result<T> {
        std::thread::spawn(move || {
            // SAFETY: paired below on this thread, which does nothing else
            unsafe { CoInitializeEx(None, COINIT_APARTMENTTHREADED).ok()? };
            let out = run();
            // SAFETY: as above
            unsafe { CoUninitialize() };
            Ok(out)
        })
        .join()
        .unwrap_or_else(|_| Err(windows::core::Error::from_hresult(windows::Win32::Foundation::E_FAIL)))
    }
}

/// What the person chose to install. None where this dialog doesn't exist, for the plain picker.
#[cfg(windows)]
#[tauri::command]
pub async fn pick_install_paths(window: tauri::WebviewWindow, start: Option<String>, extensions: Vec<String>) -> Result<Option<Vec<String>>, String> {
    let owner = window.hwnd().map_err(|e| e.to_string())?.0 as isize;
    tauri::async_runtime::spawn_blocking(move || {
        let picked = dialog::in_apartment(move || dialog::pick(owner, start.as_deref(), &extensions)).map_err(|e| e.to_string())?.map_err(|e| e.to_string())?;
        Ok(Some(picked.iter().map(|p| p.to_string_lossy().into_owned()).collect()))
    })
    .await
    .map_err(|e| e.to_string())?
}

#[cfg(not(windows))]
#[tauri::command]
pub async fn pick_install_paths(_start: Option<String>, _extensions: Vec<String>) -> Result<Option<Vec<String>>, String> {
    Ok(None)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_filter_names_each_extension() {
        assert_eq!(filter_spec(&["zip".into(), ".rar".into()]), "*.zip;*.rar");
    }

    #[test]
    fn this_folder_is_the_selected_one_else_the_one_on_show() {
        let dir = std::env::temp_dir().join(format!("fv_install_picker_{}", std::process::id()));
        let inner = dir.join("Inner");
        std::fs::create_dir_all(&inner).unwrap();
        let archive = dir.join("product.zip");
        std::fs::write(&archive, b"").unwrap();
        let gone = dir.join("gone");

        assert_eq!(folder_to_install(Some(inner.clone()), Some(dir.clone())), Some(inner.clone()));
        // an archive selected is no folder, and the shell's "folder" of a zip neither
        assert_eq!(folder_to_install(Some(archive), Some(dir.clone())), Some(dir.clone()));
        assert_eq!(folder_to_install(None, Some(dir.clone())), Some(dir.clone()));
        // This PC: nothing on disk, so no answer and the dialog stays
        assert_eq!(folder_to_install(None, None), None);
        assert_eq!(folder_to_install(Some(gone.clone()), Some(gone)), None);
        std::fs::remove_dir_all(dir).unwrap();
    }
}
