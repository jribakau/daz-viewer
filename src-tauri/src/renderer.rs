//! The renderer process: our fork of NVIDIA's vk_gltf_renderer in `native/vk_gltf_renderer`, which
//! hosts the scene (`native.rs`). Where its executable is, its scratch and shader cache folders,
//! what to report when it fails to start, and the job object that ties its lifetime to the app's.

use serde::Serialize;
use std::path::{Path, PathBuf};
use tauri::{AppHandle, Manager, State};

use crate::native::Native;

const EXE_NAME: &str = "vk_gltf_renderer.exe";

/// The renderer executable: `FIGURE_VIEWER_RTX` if set (its old name, kept for existing setups), then `rtx/` next to the app, then the
/// build output of `native/vk_gltf_renderer` found by walking up from the working directory.
pub fn locate(app: &AppHandle) -> Option<PathBuf> {
    if let Ok(p) = std::env::var("FIGURE_VIEWER_RTX") {
        let p = PathBuf::from(p);
        if p.is_file() {
            return Some(p);
        }
    }
    if let Ok(dir) = app.path().resource_dir() {
        let p = dir.join("rtx").join(EXE_NAME);
        if p.is_file() {
            return Some(p);
        }
    }
    let mut dir = std::env::current_dir().ok()?;
    for _ in 0..4 {
        let p = dir.join("native/vk_gltf_renderer/_bin/Release").join(EXE_NAME);
        if p.is_file() {
            return Some(p);
        }
        if !dir.pop() {
            break;
        }
    }
    None
}

pub(crate) fn free_port() -> Result<u16, String> {
    let l = std::net::TcpListener::bind("127.0.0.1:0").map_err(|e| e.to_string())?;
    Ok(l.local_addr().map_err(|e| e.to_string())?.port())
}

pub(crate) fn scratch(app: &AppHandle) -> Result<PathBuf, String> {
    let dir = app.path().app_cache_dir().map_err(|e| e.to_string())?.join("rtx");
    std::fs::create_dir_all(&dir).map_err(|e| e.to_string())?;
    Ok(dir)
}

/// The renderer's `--cacheDir`: its pipeline cache and compiled path-tracer SPIR-V.
pub(crate) fn shader_cache_dir(scratch: &Path) -> PathBuf {
    scratch.join("cache")
}

/// Files and bytes under `dir`, counted recursively; zero for a folder that isn't there.
pub(crate) fn folder_usage(dir: &Path) -> (usize, u64) {
    let Ok(entries) = std::fs::read_dir(dir) else { return (0, 0) };
    let mut usage = (0, 0);
    for entry in entries.flatten() {
        let Ok(kind) = entry.file_type() else { continue };
        if kind.is_dir() {
            let (files, bytes) = folder_usage(&entry.path());
            usage = (usage.0 + files, usage.1 + bytes);
        } else if kind.is_file() {
            usage = (usage.0 + 1, usage.1 + entry.metadata().map(|m| m.len()).unwrap_or(0));
        }
    }
    usage
}

/// The last six non-empty lines of a log.
fn tail_of(text: &str) -> String {
    let lines: Vec<&str> = text.lines().filter(|l| !l.trim().is_empty()).collect();
    lines.iter().rev().take(6).rev().cloned().collect::<Vec<_>>().join("\n")
}

/// What to show when the renderer exits before its frame server answers. An older build rejects a flag
/// the app passes (`--cacheDir`) and prints its help after the error, so the tail alone would be
/// help text: the parser's own line is quoted with the fix.
pub(crate) fn startup_failure(log: &str) -> String {
    let tail = tail_of(log);
    match log.lines().find(|l| l.contains("unknown parameter")) {
        Some(line) => format!(
            "The renderer exited during startup: {}\nThis renderer build does not accept a flag the app passes; rebuild it (pnpm renderer:build).",
            line.trim()
        ),
        None => format!("The renderer exited during startup.\n{tail}"),
    }
}

#[cfg(windows)]
pub(crate) mod win {
    use std::os::windows::io::AsRawHandle;
    use std::sync::OnceLock;
    use windows_sys::Win32::Foundation::HANDLE;
    use windows_sys::Win32::System::JobObjects::*;

    struct Job(HANDLE);
    unsafe impl Send for Job {}
    unsafe impl Sync for Job {}
    static JOB: OnceLock<Option<Job>> = OnceLock::new();

    /// Puts the child in a job that kills it when our last handle closes, i.e. when we exit.
    pub fn bind_lifetime(child: &std::process::Child) {
        let job = JOB.get_or_init(|| unsafe {
            let h = CreateJobObjectW(std::ptr::null(), std::ptr::null());
            if h.is_null() {
                return None;
            }
            let mut info: JOBOBJECT_EXTENDED_LIMIT_INFORMATION = std::mem::zeroed();
            info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject(
                h,
                JobObjectExtendedLimitInformation,
                &info as *const _ as *const _,
                std::mem::size_of::<JOBOBJECT_EXTENDED_LIMIT_INFORMATION>() as u32,
            );
            Some(Job(h))
        });
        if let Some(job) = job {
            unsafe {
                AssignProcessToJobObject(job.0, child.as_raw_handle() as HANDLE);
            }
        }
    }
}

#[cfg(not(windows))]
pub(crate) mod win {
    pub fn bind_lifetime(_: &std::process::Child) {}
}

// ---------------------------------------------------------------- shader cache

#[derive(Serialize)]
pub struct ShaderCacheInfo {
    files: usize,
    bytes: u64,
}

/// Size of the renderer's shader cache (`--cacheDir`): compiled SPIR-V and the pipeline cache.
#[tauri::command]
pub async fn shader_cache_info(app: AppHandle) -> Result<ShaderCacheInfo, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let (files, bytes) = folder_usage(&shader_cache_dir(&scratch(&app)?));
        Ok(ShaderCacheInfo { files, bytes })
    })
    .await
    .map_err(|e| e.to_string())?
}

/// Deletes the renderer's shader cache, and with it the graphics driver's cache of the renderer's
/// pipelines: the renderer keeps that in a `driver` folder of its own there, and empties it itself
/// when it fills. Refused while the renderer runs: it holds the pipeline cache and the driver holds
/// its files (the app stops it first, then starts it again). The next start creates the folder
/// again and rebuilds what it needs.
#[tauri::command]
pub async fn shader_cache_clear(app: AppHandle, native: State<'_, Native>) -> Result<(), String> {
    if native.running() {
        return Err("Stop the renderer before clearing its shader cache".to_string());
    }
    tauri::async_runtime::spawn_blocking(move || {
        let dir = shader_cache_dir(&scratch(&app)?);
        match std::fs::remove_dir_all(&dir) {
            Ok(()) => Ok(()),
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(()),
            Err(e) => Err(format!("{}: {e}", dir.display())),
        }
    })
    .await
    .map_err(|e| e.to_string())?
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn shader_cache_usage_counts_nested_files() {
        let dir = std::env::temp_dir().join(format!("fv renderer cache test {}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        assert_eq!(folder_usage(&dir), (0, 0));
        std::fs::create_dir_all(dir.join("shaders")).unwrap();
        std::fs::write(dir.join("pipeline_cache.bin"), [0u8; 100]).unwrap();
        std::fs::write(dir.join("shaders").join("pt-1.spv"), [0u8; 40]).unwrap();
        std::fs::write(dir.join("shaders").join("pt-1.deps"), [0u8; 2]).unwrap();
        assert_eq!(folder_usage(&dir), (3, 142));
        std::fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn startup_failure_quotes_the_unknown_flag() {
        let help: String = (0..40).map(|i| format!("  --option{i}  help text\n")).collect();
        let log = format!("Creating Vulkan Context\nparser: 12: --cacheDir - unknown parameter\n{help}");
        let message = startup_failure(&log);
        assert!(message.contains("parser: 12: --cacheDir - unknown parameter"), "{message}");
        assert!(message.contains("pnpm renderer:build"), "{message}");
        assert!(!message.contains("--option39"), "{message}");
        assert!(!message.ends_with('\n') && !message.contains("\n\n"), "{message:?}");

        let crash = startup_failure("a\n\nb\nVK_ERROR_DEVICE_LOST\n");
        assert_eq!(crash, "The renderer exited during startup.\na\nb\nVK_ERROR_DEVICE_LOST");
    }
}
