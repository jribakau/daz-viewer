//! The renderer as the Figure Viewer's scene host (`renderer.rs` finds it), started without a scene.
//! It loads, poses and renders figures itself, and the webview talks to it directly over loopback
//! HTTP on its frame-stream port (commands, events, input and the MJPEG stream; see
//! native/vk_gltf_renderer/src/fv_protocol.hpp), with a random token on every request. This module
//! only starts and stops the process and tells the webview where it is.
//!
//! The child is placed in a kill-on-close job object, so it can never outlive the app, even when
//! the app is killed.

use serde::Serialize;
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};
use tauri::{AppHandle, Manager, State};

use crate::renderer::{free_port, locate, scratch, shader_cache_dir, startup_failure, win};
use crate::texserve::{random_token, TexServer};

#[derive(Default)]
pub struct Native(Arc<Mutex<Option<Session>>>, StartLock);

/// Held for the whole of a start, so a second start (a reloaded webview) waits for the first and
/// gets its renderer, ready, instead of spawning another and orphaning it.
#[derive(Default)]
struct StartLock(tauri::async_runtime::Mutex<()>);

impl Native {
    /// A renderer process is alive.
    pub fn running(&self) -> bool {
        self.0.lock().unwrap().as_mut().is_some_and(alive)
    }

    /// `f` with the running renderer's port, token and process handle (held for the call), or None.
    /// viewport.rs duplicates a composition surface handle into the process with it.
    #[cfg(windows)]
    pub fn with_session<R>(&self, f: impl FnOnce(u16, &str, *mut std::ffi::c_void) -> R) -> Option<R> {
        use std::os::windows::io::AsRawHandle;
        let mut guard = self.0.lock().unwrap();
        let s = guard.as_mut()?;
        if !alive(s) {
            return None;
        }
        Some(f(s.port, &s.token, s.child.as_raw_handle()))
    }
}

struct Session {
    child: Child,
    port: u16,
    token: String,
    log: PathBuf,
}

#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
pub struct NativeStatus {
    exe: Option<String>,
    running: bool,
    /// `http://127.0.0.1:<port>`: /stream, /cmd, /events, /input, /size, /stats.
    base: Option<String>,
    token: Option<String>,
    /// The texture server the renderer asks for cooked textures (`settings.apply`).
    tex_server: Option<String>,
    log: Option<String>,
}

fn alive(s: &mut Session) -> bool {
    matches!(s.child.try_wait(), Ok(None))
}

fn status_of(app: &AppHandle, guard: &Option<Session>) -> NativeStatus {
    NativeStatus {
        exe: locate(app).map(|p| p.to_string_lossy().into_owned()),
        running: guard.is_some(),
        base: guard.as_ref().map(|s| format!("http://127.0.0.1:{}", s.port)),
        token: guard.as_ref().map(|s| s.token.clone()),
        tex_server: app.try_state::<TexServer>().map(|s| s.0.clone()),
        log: guard.as_ref().map(|s| s.log.to_string_lossy().into_owned()),
    }
}

fn get(agent: &ureq::Agent, port: u16, token: &str, path: &str) -> Result<String, String> {
    agent
        .get(&format!("http://127.0.0.1:{port}{path}{}t={token}", if path.contains('?') { '&' } else { '?' }))
        .timeout(Duration::from_secs(2))
        .call()
        .map_err(|e| e.to_string())?
        .into_string()
        .map_err(|e| e.to_string())
}

/// What `start_once` returns when the renderer could not bind the port it was given: `free_port`
/// finds a free one and lets it go before the renderer binds it, so another program can take it in
/// between. The caller tries another.
const PORT_TAKEN: &str = "The renderer could not open its port: another program took it first.";

/// Starts the renderer with a `width`x`height` viewport and no scene, and waits until its frame
/// server answers. Returns where it is. A renderer already running is kept. A port taken between
/// its choice and the renderer's bind is tried again with another, twice.
#[tauri::command]
pub async fn native_start(app: AppHandle, native: State<'_, Native>, width: u32, height: u32) -> Result<NativeStatus, String> {
    let _starting = native.1 .0.lock().await;
    let mut attempt = 0;
    loop {
        match start_once(&app, native.inner(), width, height).await {
            Err(e) if e == PORT_TAKEN && attempt < 2 => attempt += 1,
            result => return result,
        }
    }
}

async fn start_once(app: &AppHandle, native: &Native, width: u32, height: u32) -> Result<NativeStatus, String> {
    {
        let mut guard = native.0.lock().unwrap();
        if guard.as_mut().is_some_and(alive) {
            return Ok(status_of(app, &guard));
        }
        *guard = None;
    }
    let exe = locate(app).ok_or("The renderer is not built. See native/README.md.")?;
    let port = free_port()?;
    let token = random_token();
    let scratch_dir = scratch(app)?;
    let log = scratch_dir.join("native.log");
    let cache_dir = shader_cache_dir(&scratch_dir);
    let cache_arg = if std::fs::create_dir_all(&cache_dir).is_ok() { Some(cache_dir.to_string_lossy().to_string()) } else { None };
    let out = std::fs::File::create(&log).map_err(|e| e.to_string())?;
    let err = out.try_clone().map_err(|e| e.to_string())?;

    let mut cmd = Command::new(&exe);
    cmd.current_dir(exe.parent().unwrap_or(Path::new(".")))
        .args(["--headless", "--frames", "0"])
        .args(["--stream", "--streamPort", &port.to_string(), "--fvToken", &token])
        .args(["--size", &width.clamp(16, 16384).to_string(), &height.clamp(16, 16384).to_string()]);
    if let Some(cache_arg) = &cache_arg {
        cmd.args(["--cacheDir", cache_arg]);
    }
    cmd.stdin(Stdio::null()).stdout(Stdio::from(out)).stderr(Stdio::from(err));
    let child = cmd.spawn().map_err(|e| format!("{}: {e}", exe.display()))?;
    win::bind_lifetime(&child);
    *native.0.lock().unwrap() = Some(Session { child, port, token: token.clone(), log: log.clone() });

    // Startup (Vulkan device, shaders) takes a few seconds; wait for the frame server.
    let shared = Arc::clone(&native.0);
    let waited = tauri::async_runtime::spawn_blocking(move || -> Result<(), String> {
        let agent = ureq::AgentBuilder::new().timeout_connect(Duration::from_secs(1)).build();
        let deadline = Instant::now() + Duration::from_secs(120);
        loop {
            if get(&agent, port, &token, "/stats").is_ok() {
                return Ok(());
            }
            {
                let mut guard = shared.lock().unwrap();
                match guard.as_mut() {
                    Some(s) if s.port == port => {
                        if !alive(s) {
                            *guard = None;
                            let text = std::fs::read_to_string(&log).unwrap_or_default();
                            // the stream ends the run when it cannot bind (frame_stream.cpp)
                            return Err(if text.contains("could not bind") { PORT_TAKEN.to_string() } else { startup_failure(&text) });
                        }
                    }
                    _ => return Err("The renderer was stopped".into()),
                }
            }
            if Instant::now() > deadline {
                return Err("The renderer did not start within 2 minutes".into());
            }
            std::thread::sleep(Duration::from_millis(150));
        }
    })
    .await
    .map_err(|e| e.to_string())?;
    if let Err(e) = waited {
        stop_in_background(Arc::clone(&native.0)).await;
        return Err(e);
    }
    let guard = native.0.lock().unwrap();
    Ok(status_of(app, &guard))
}

#[tauri::command]
pub async fn native_status(app: AppHandle, native: State<'_, Native>) -> Result<NativeStatus, String> {
    let shared = Arc::clone(&native.0);
    tauri::async_runtime::spawn_blocking(move || {
        let mut guard = shared.lock().unwrap();
        if !guard.as_mut().is_some_and(alive) {
            *guard = None;
        }
        status_of(&app, &guard)
    })
    .await
    .map_err(|e| e.to_string())
}

/// Stops the renderer, asking it to shut down first (DLSS/NGX close cleanly), then ending it.
fn stop_session(shared: &Mutex<Option<Session>>) {
    // taken out first: the lock isn't held through the seconds the shutdown can take
    let taken = shared.lock().unwrap().take();
    if let Some(mut s) = taken {
        if alive(&mut s) {
            let agent = ureq::AgentBuilder::new().timeout_connect(Duration::from_secs(1)).build();
            let _ = agent
                .post(&format!("http://127.0.0.1:{}/cmd?t={}", s.port, s.token))
                .timeout(Duration::from_secs(2))
                .set("Content-Type", "text/plain")
                .send_string(r#"{"cmd":"session.shutdown"}"#);
            let deadline = Instant::now() + Duration::from_secs(3);
            while alive(&mut s) && Instant::now() < deadline {
                std::thread::sleep(Duration::from_millis(50));
            }
            let _ = s.child.kill();
        }
        let _ = s.child.wait();
    }
}

async fn stop_in_background(shared: Arc<Mutex<Option<Session>>>) {
    let _ = tauri::async_runtime::spawn_blocking(move || stop_session(&shared)).await;
}

#[tauri::command]
pub async fn native_stop(app: AppHandle, native: State<'_, Native>) -> Result<(), String> {
    stop_in_background(Arc::clone(&native.0)).await;
    #[cfg(windows)]
    crate::viewport::release(&app);
    #[cfg(not(windows))]
    let _ = app;
    Ok(())
}
