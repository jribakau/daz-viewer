//! Native presentation (docs/foundations-roadmap.md item 1): the renderer presents its frames
//! straight into this window. It is the viewport's only view: the renderer's JPEG stream is for the
//! headless tools.
//!
//! A DirectComposition target is made on the main window with topmost = false, so its visual draws
//! below the WebView2's child windows, and the webview's background is transparent: the page shows
//! the visual wherever the page itself is transparent (the viewport, under `html.native-present`),
//! and every menu, dialog and overlay stays above it. The visual's content is a composition surface
//! whose handle is duplicated into the renderer process; the renderer makes a D3D11 swapchain on it
//! (native/vk_gltf_renderer/src/frame_present.hpp, `POST /present/attach`). Rust never touches a frame.
//!
//! Each renderer session gets a surface of its own; a stopped or crashed one leaves the visual
//! empty until the next attach. A CDP screenshot sees only the page, not the layer under it: the
//! renderer's `GET /frame` has the picture.

use serde::Serialize;
use std::cell::RefCell;
use std::sync::Mutex;
use std::time::Duration;
use tauri::{AppHandle, Manager, State};
use windows::core::IUnknown;
use windows::Win32::Foundation::{CloseHandle, DuplicateHandle, DUPLICATE_SAME_ACCESS, HANDLE, HWND};
use windows::Win32::Graphics::DirectComposition::{
    DCompositionCreateDevice3, DCompositionCreateSurfaceHandle, IDCompositionDesktopDevice, IDCompositionTarget, IDCompositionVisual2,
};
use windows::Win32::Graphics::Dwm::{DwmSetWindowAttribute, DWMWA_BORDER_COLOR, DWMWA_WINDOW_CORNER_PREFERENCE, DWMWCP_ROUND, DWM_WINDOW_CORNER_PREFERENCE};
use windows::Win32::System::Threading::GetCurrentProcess;

use crate::native::Native;

/// COMPOSITIONOBJECT_READ | COMPOSITIONOBJECT_WRITE (dcomp.h), not in the windows crate.
const COMPOSITIONOBJECT_ALL_ACCESS: u32 = 0x0003;

/// The composition tree; COM objects of the main thread, so they live there.
struct Comp {
    device: IDCompositionDesktopDevice,
    _target: IDCompositionTarget,
    visual: IDCompositionVisual2,
    /// The surface of the current renderer session, and our handle to it.
    surface: Option<(IUnknown, HANDLE)>,
}

thread_local! {
    static COMP: RefCell<Option<Comp>> = const { RefCell::new(None) };
}

/// Whether the window can present natively, and why not.
#[derive(Default)]
pub struct Viewport {
    unavailable: Mutex<Option<String>>,
}

#[derive(Serialize)]
pub struct ViewportStatus {
    available: bool,
    reason: Option<String>,
}

/// Called from `setup` (the main thread): the window's frame, the transparent webview and the
/// composition tree.
pub fn setup(app: &AppHandle) {
    if let Some(window) = app.get_webview_window("main") {
        frame(&window);
    }
    let reason = build(app).err();
    if let Some(r) = &reason {
        eprintln!("[viewport] native presentation unavailable: {r}");
    }
    app.manage(Viewport { unavailable: Mutex::new(reason) });
}

/// The window has no system title bar (tauri.conf.json): the page's toolbar is one. Windows 11 still
/// draws its edge, in the accent colour when the user has title bars coloured, and leaves the corners
/// square; this rounds them and makes the edge a grey of the page's own (src/app.css). Ignored
/// before Windows 11, where neither attribute exists.
fn frame(window: &tauri::WebviewWindow) {
    let Ok(hwnd) = window.hwnd() else { return };
    // COLORREF is 0x00BBGGRR: #2a2a2a
    let edge: u32 = 0x002a_2a2a;
    unsafe {
        let _ = DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, (&DWMWCP_ROUND as *const DWM_WINDOW_CORNER_PREFERENCE).cast(), size_of::<DWM_WINDOW_CORNER_PREFERENCE>() as u32);
        let _ = DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, (&edge as *const u32).cast(), size_of::<u32>() as u32);
    }
}

fn build(app: &AppHandle) -> Result<(), String> {
    let window = app.get_webview_window("main").ok_or("no main window")?;
    let hwnd: HWND = window.hwnd().map_err(|e| e.to_string())?;
    unsafe {
        let device: IDCompositionDesktopDevice = DCompositionCreateDevice3(None::<&IUnknown>).map_err(|e| format!("DCompositionCreateDevice3: {e}"))?;
        // topmost = false: below the window's child windows, where the WebView2 draws
        let target = device.CreateTargetForHwnd(hwnd, false).map_err(|e| format!("CreateTargetForHwnd: {e}"))?;
        let visual = device.CreateVisual().map_err(|e| format!("CreateVisual: {e}"))?;
        target.SetRoot(&visual).map_err(|e| format!("SetRoot: {e}"))?;
        device.Commit().map_err(|e| format!("Commit: {e}"))?;
        COMP.with(|c| *c.borrow_mut() = Some(Comp { device, _target: target, visual, surface: None }));
    }
    // the window keeps its colour (alpha is ignored there); the webview's alpha 0 lets the page be
    // transparent, which it is only over the viewport and only once a renderer presents
    window.set_background_color(Some(tauri::window::Color(0x14, 0x14, 0x14, 0))).map_err(|e| e.to_string())?;
    Ok(())
}

/// Runs `f` on the main thread, where the composition tree lives, and returns what it returns.
fn on_main<R: Send + 'static>(app: &AppHandle, f: impl FnOnce(Option<&mut Comp>) -> R + Send + 'static) -> Result<R, String> {
    let (tx, rx) = std::sync::mpsc::channel();
    app.run_on_main_thread(move || {
        let r = COMP.with(|c| f(c.borrow_mut().as_mut()));
        let _ = tx.send(r);
    })
    .map_err(|e| e.to_string())?;
    rx.recv().map_err(|e| e.to_string())
}

/// A new surface as the visual's content (the last one goes); its handle, as a number.
fn new_surface(comp: Option<&mut Comp>) -> Result<usize, String> {
    let comp = comp.ok_or("no composition tree")?;
    unsafe {
        let handle = DCompositionCreateSurfaceHandle(COMPOSITIONOBJECT_ALL_ACCESS, None).map_err(|e| format!("DCompositionCreateSurfaceHandle: {e}"))?;
        let surface = comp.device.CreateSurfaceFromHandle(handle).map_err(|e| format!("CreateSurfaceFromHandle: {e}"))?;
        comp.visual.SetContent(&surface).map_err(|e| format!("SetContent: {e}"))?;
        comp.device.Commit().map_err(|e| format!("Commit: {e}"))?;
        if let Some((_, old)) = comp.surface.replace((surface, handle)) {
            let _ = CloseHandle(old);
        }
        Ok(handle.0 as usize)
    }
}

fn clear_surface(comp: Option<&mut Comp>) {
    if let Some(comp) = comp {
        unsafe {
            let _ = comp.visual.SetContent(None::<&IUnknown>);
            let _ = comp.device.Commit();
            if let Some((_, old)) = comp.surface.take() {
                let _ = CloseHandle(old);
            }
        }
    }
}

/// The renderer stopped or crashed: nothing presents into the visual any more, so it goes empty
/// rather than showing the last frame forever.
pub fn release(app: &AppHandle) {
    if app.try_state::<Viewport>().is_some() {
        let _ = app.run_on_main_thread(|| COMP.with(|c| clear_surface(c.borrow_mut().as_mut())));
    }
}

fn post(port: u16, token: &str, path: &str, timeout: Duration) -> Result<String, String> {
    let sep = if path.contains('?') { '&' } else { '?' };
    ureq::AgentBuilder::new()
        .timeout_connect(Duration::from_secs(1))
        .build()
        .post(&format!("http://127.0.0.1:{port}{path}{sep}t={token}"))
        .timeout(timeout)
        // a POST with no body at all carries no parameters through httplib: send an empty one
        .send_string("")
        .map_err(|e| match e {
            // a renderer older than the app has no /present routes
            ureq::Error::Status(404, _) => "the renderer is older than the app (no /present)".to_string(),
            e => e.to_string(),
        })?
        .into_string()
        .map_err(|e| e.to_string())
}

#[tauri::command]
pub fn viewport_status(viewport: State<'_, Viewport>) -> ViewportStatus {
    let reason = viewport.unavailable.lock().unwrap().clone();
    ViewportStatus { available: reason.is_none(), reason }
}

/// Hands the running renderer a new surface and asks it to present into it. Returns the
/// renderer's answer (`{"ok":..,"pending":..,"status":..}`, frame_present.cpp). A pending one keeps
/// the surface: the renderer attaches to it when its loop comes back.
#[tauri::command]
pub async fn viewport_attach(app: AppHandle, native: State<'_, Native>) -> Result<serde_json::Value, String> {
    if let Some(reason) = app.state::<Viewport>().unavailable.lock().unwrap().clone() {
        return Err(reason);
    }
    let ours = on_main(&app, new_surface)??;
    // into the renderer's process: the renderer closes its copy when it lets the surface go
    let (port, token, theirs) = native
        .with_session(|port, token, process| {
            let mut theirs = HANDLE::default();
            unsafe { DuplicateHandle(GetCurrentProcess(), HANDLE(ours as *mut _), HANDLE(process), &mut theirs, 0, false, DUPLICATE_SAME_ACCESS) }
                .map(|_| (port, token.to_string(), theirs.0 as usize))
                .map_err(|e| format!("DuplicateHandle: {e}"))
        })
        .ok_or("the renderer is not running")??;
    // the window too: the renderer looks at the display it is on, for HDR (a window handle is the session's)
    let window = app.get_webview_window("main").and_then(|w| w.hwnd().ok()).map_or(0, |h| h.0 as usize);
    let path = format!("/present/attach?surface={theirs:#x}&window={window:#x}");
    let answer = tauri::async_runtime::spawn_blocking(move || post(port, &token, &path, Duration::from_secs(15)))
        .await
        .map_err(|e| e.to_string())?;
    let value: serde_json::Value = match answer {
        Ok(text) => serde_json::from_str(&text).map_err(|e| e.to_string())?,
        Err(e) => {
            on_main(&app, clear_surface)?;
            return Err(e);
        }
    };
    let yes = |key: &str| value.get(key) == Some(&serde_json::Value::Bool(true));
    if !yes("ok") && !yes("pending") {
        on_main(&app, clear_surface)?;
    }
    Ok(value)
}

/// Where the frame goes, in client pixels. Its size is the renderer's (`/present/view`): the
/// swapchain is the viewport's size and shows at 1:1.
#[tauri::command]
pub fn viewport_layout(app: AppHandle, x: f32, y: f32) -> Result<(), String> {
    on_main(&app, move |comp| {
        if let Some(comp) = comp {
            unsafe {
                let _ = comp.visual.SetOffsetX2(x);
                let _ = comp.visual.SetOffsetY2(y);
                let _ = comp.device.Commit();
            }
        }
    })
}

/// The window was hidden or shown: a hidden one is not presented to.
#[tauri::command]
pub async fn viewport_visible(native: State<'_, Native>, visible: bool) -> Result<(), String> {
    let (port, token) = native.with_session(|port, token, _| (port, token.to_string())).ok_or("the renderer is not running")?;
    let path = format!("/present/visible?on={}", u8::from(visible));
    tauri::async_runtime::spawn_blocking(move || post(port, &token, &path, Duration::from_secs(15)))
        .await
        .map_err(|e| e.to_string())?
        .map(|_| ())
}

/// The renderer stops presenting and the visual goes empty (its session ended).
#[tauri::command]
pub async fn viewport_detach(app: AppHandle, native: State<'_, Native>) -> Result<(), String> {
    if let Some((port, token)) = native.with_session(|port, token, _| (port, token.to_string())) {
        let _ = tauri::async_runtime::spawn_blocking(move || post(port, &token, "/present/detach", Duration::from_secs(15))).await;
    }
    on_main(&app, clear_surface)
}
