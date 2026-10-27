//! SPIKE (docs/foundations-roadmap.md item 1, M0), on only with FIGURE_VIEWER_PRESENT_SPIKE=1.
//!
//! A DirectComposition visual under the webview: the target is made on the main window with
//! topmost = false, so it draws below the WebView2 child windows, and the webview's background is
//! made transparent so the page shows it wherever the page is transparent (the viewport, styled by
//! `html.native-present`). The visual's content is a composition surface whose handle goes to
//! another process, `examples/spike_producer.rs`, which presents a test pattern into it through
//! `IDXGIFactoryMedia::CreateSwapChainForCompositionSurfaceHandle`, as the renderer would.
//!
//! The spike answers: does the layering hold (every HTML element above, input intact), does the
//! cross-process surface work, and can a new producer take the surface over after the old one dies.

use serde::Serialize;
use std::cell::RefCell;
use std::io::Write;
use std::os::windows::io::AsRawHandle;
use std::path::PathBuf;
use std::process::{Child, ChildStdin, Command, Stdio};
use std::sync::Mutex;
use tauri::{AppHandle, Manager};
use windows::core::IUnknown;
use windows::Win32::Foundation::{CloseHandle, DuplicateHandle, DUPLICATE_SAME_ACCESS, HANDLE, HWND};
use windows::Win32::Graphics::Direct2D::Common::D2D_RECT_F;
use windows::Win32::Graphics::DirectComposition::{
    DCompositionCreateDevice3, DCompositionCreateSurfaceHandle, IDCompositionDesktopDevice, IDCompositionTarget, IDCompositionVisual2,
};
use windows::Win32::System::Threading::GetCurrentProcess;

/// COMPOSITIONOBJECT_READ | COMPOSITIONOBJECT_WRITE (dcomp.h), not in the windows crate.
const COMPOSITIONOBJECT_ALL_ACCESS: u32 = 0x0003;

pub fn enabled() -> bool {
    std::env::var("FIGURE_VIEWER_PRESENT_SPIKE").is_ok_and(|v| v == "1")
}

/// The composition tree; COM objects of the main thread, so they live there.
struct Comp {
    device: IDCompositionDesktopDevice,
    _target: IDCompositionTarget,
    visual: IDCompositionVisual2,
    /// The surface the producer presents into, and our copy of its handle.
    surface: Option<(IUnknown, HANDLE)>,
}

thread_local! {
    static COMP: RefCell<Option<Comp>> = const { RefCell::new(None) };
}

/// The producer process and the pipe it reads its commands from.
struct Producer {
    child: Child,
    stdin: ChildStdin,
}

#[derive(Default)]
pub struct Spike {
    producer: Mutex<Option<Producer>>,
    /// The last layout, in client pixels, so a new producer starts at the right size.
    size: Mutex<(u32, u32)>,
    error: Mutex<Option<String>>,
}

#[derive(Serialize)]
pub struct SpikeStatus {
    on: bool,
    error: Option<String>,
}

/// Called from `setup` (the main thread): the transparent webview, the tree and the first producer.
pub fn setup(app: &AppHandle) {
    app.manage(Spike::default());
    if let Err(e) = build(app) {
        eprintln!("[present-spike] setup: {e}");
        *app.state::<Spike>().error.lock().unwrap() = Some(e);
        return;
    }
    if let Err(e) = start_producer(app) {
        eprintln!("[present-spike] producer: {e}");
        *app.state::<Spike>().error.lock().unwrap() = Some(e);
    }
}

fn build(app: &AppHandle) -> Result<(), String> {
    let window = app.get_webview_window("main").ok_or("no main window")?;
    // the window keeps its colour (alpha is ignored there); the webview's alpha 0 makes it transparent
    window.set_background_color(Some(tauri::window::Color(0x0e, 0x10, 0x13, 0))).map_err(|e| e.to_string())?;
    let hwnd: HWND = window.hwnd().map_err(|e| e.to_string())?;
    unsafe {
        let device: IDCompositionDesktopDevice = DCompositionCreateDevice3(None::<&IUnknown>).map_err(|e| format!("DCompositionCreateDevice3: {e}"))?;
        // topmost = false: below the window's child windows, where the WebView2 draws
        let target = device.CreateTargetForHwnd(hwnd, false).map_err(|e| format!("CreateTargetForHwnd: {e}"))?;
        let visual = device.CreateVisual().map_err(|e| format!("CreateVisual: {e}"))?;
        target.SetRoot(&visual).map_err(|e| format!("SetRoot: {e}"))?;
        device.Commit().map_err(|e| format!("Commit: {e}"))?;
        eprintln!("[present-spike] composition target on {hwnd:?}");
        COMP.with(|c| *c.borrow_mut() = Some(Comp { device, _target: target, visual, surface: None }));
    }
    Ok(())
}

/// A new composition surface, set as the visual's content; its handle, which the caller passes on.
/// Runs on the main thread. The previous surface and handle are released.
fn new_surface() -> Result<HANDLE, String> {
    COMP.with(|c| {
        let mut c = c.borrow_mut();
        let comp = c.as_mut().ok_or("no composition tree")?;
        unsafe {
            let handle = DCompositionCreateSurfaceHandle(COMPOSITIONOBJECT_ALL_ACCESS, None).map_err(|e| format!("DCompositionCreateSurfaceHandle: {e}"))?;
            let surface = comp.device.CreateSurfaceFromHandle(handle).map_err(|e| format!("CreateSurfaceFromHandle: {e}"))?;
            comp.visual.SetContent(&surface).map_err(|e| format!("SetContent: {e}"))?;
            comp.device.Commit().map_err(|e| format!("Commit: {e}"))?;
            if let Some((_, old)) = comp.surface.replace((surface, handle)) {
                let _ = CloseHandle(old);
            }
            Ok(handle)
        }
    })
}

/// The producer next to the app: `cargo build --example spike_producer` puts it in target/<profile>/examples.
fn producer_exe() -> Result<PathBuf, String> {
    if let Ok(p) = std::env::var("FIGURE_VIEWER_SPIKE_PRODUCER") {
        return Ok(PathBuf::from(p));
    }
    let exe = std::env::current_exe().map_err(|e| e.to_string())?;
    let p = exe.parent().ok_or("no exe dir")?.join("examples").join("spike_producer.exe");
    if p.exists() {
        Ok(p)
    } else {
        Err(format!("{} not found (cargo build --example spike_producer)", p.display()))
    }
}

fn start_producer(app: &AppHandle) -> Result<(), String> {
    let spike = app.state::<Spike>();
    // the old producer first: it exits when its stdin closes, and is killed in case it doesn't
    if let Some(mut old) = spike.producer.lock().unwrap().take() {
        drop(old.stdin);
        let _ = old.child.kill();
        let _ = old.child.wait();
    }
    let handle = new_surface()?;
    let mut child = Command::new(producer_exe()?).stdin(Stdio::piped()).spawn().map_err(|e| format!("spawn producer: {e}"))?;
    let mut theirs = HANDLE::default();
    unsafe {
        DuplicateHandle(
            GetCurrentProcess(),
            handle,
            HANDLE(child.as_raw_handle()),
            &mut theirs,
            0,
            false,
            DUPLICATE_SAME_ACCESS,
        )
        .map_err(|e| format!("DuplicateHandle: {e}"))?;
    }
    let mut stdin = child.stdin.take().ok_or("no producer stdin")?;
    let (w, h) = *spike.size.lock().unwrap();
    writeln!(stdin, "surface {}", theirs.0 as usize).map_err(|e| e.to_string())?;
    if w > 0 && h > 0 {
        writeln!(stdin, "size {w} {h}").map_err(|e| e.to_string())?;
    }
    eprintln!("[present-spike] producer {} started with surface {:?}", child.id(), theirs);
    *spike.producer.lock().unwrap() = Some(Producer { child, stdin });
    Ok(())
}

/// A layout rectangle from CSS pixels to whole client pixels.
pub fn to_client(x: f64, y: f64, w: f64, h: f64, dpr: f64) -> (f32, f32, u32, u32) {
    let px = |v: f64| (v * dpr).round();
    let (x0, y0) = (px(x), px(y));
    // the far edges rounded on their own, so neighbouring panels meet the frame without a seam
    let (x1, y1) = (px(x + w), px(y + h));
    (x0 as f32, y0 as f32, (x1 - x0).max(0.0) as u32, (y1 - y0).max(0.0) as u32)
}

#[tauri::command]
pub fn spike_present_status(app: AppHandle) -> SpikeStatus {
    let error = app.try_state::<Spike>().and_then(|s| s.error.lock().unwrap().clone());
    SpikeStatus { on: enabled() && app.try_state::<Spike>().is_some(), error }
}

/// The viewport's rectangle in CSS pixels and the device pixel ratio: the visual's offset and clip,
/// and the producer's size.
#[tauri::command]
pub fn spike_present_layout(app: AppHandle, x: f64, y: f64, w: f64, h: f64, dpr: f64) -> Result<(), String> {
    let spike = app.try_state::<Spike>().ok_or("spike off")?;
    let (ox, oy, pw, ph) = to_client(x, y, w, h, dpr);
    *spike.size.lock().unwrap() = (pw, ph);
    app.run_on_main_thread(move || {
        COMP.with(|c| {
            if let Some(comp) = c.borrow().as_ref() {
                unsafe {
                    let _ = comp.visual.SetOffsetX2(ox);
                    let _ = comp.visual.SetOffsetY2(oy);
                    // in the visual's own space, before its offset
                    let _ = comp.visual.SetClip2(&D2D_RECT_F { left: 0.0, top: 0.0, right: pw as f32, bottom: ph as f32 });
                    let _ = comp.device.Commit();
                }
            }
        })
    })
    .map_err(|e| e.to_string())?;
    if let Some(p) = spike.producer.lock().unwrap().as_mut() {
        writeln!(p.stdin, "size {pw} {ph}").map_err(|e| e.to_string())?;
    }
    Ok(())
}

/// Kills the producer and starts another on a new surface: can the visual be taken over?
#[tauri::command]
pub fn spike_present_restart(app: AppHandle) -> Result<(), String> {
    let (tx, rx) = std::sync::mpsc::channel();
    let handle = app.clone();
    app.run_on_main_thread(move || {
        let _ = tx.send(start_producer(&handle));
    })
    .map_err(|e| e.to_string())?;
    rx.recv().map_err(|e| e.to_string())?
}

/// Ends the producer with the app.
pub fn shutdown(app: &AppHandle) {
    if let Some(spike) = app.try_state::<Spike>() {
        if let Some(mut p) = spike.producer.lock().unwrap().take() {
            let _ = p.child.kill();
        }
    }
}

#[cfg(test)]
mod tests {
    use super::to_client;

    #[test]
    fn whole_pixels_at_fractional_scales() {
        assert_eq!(to_client(0.0, 41.0, 800.0, 600.0, 1.0), (0.0, 41.0, 800, 600));
        assert_eq!(to_client(0.0, 41.0, 800.0, 600.0, 1.25), (0.0, 51.0, 1000, 750));
        // 41 * 1.5 = 61.5 rounds up; the bottom edge at 641 * 1.5 = 961.5 rounds up too
        assert_eq!(to_client(0.0, 41.0, 800.0, 600.0, 1.5), (0.0, 62.0, 1200, 900));
        assert_eq!(to_client(10.0, 20.0, 0.0, 0.0, 2.0), (20.0, 40.0, 0, 0));
    }
}
