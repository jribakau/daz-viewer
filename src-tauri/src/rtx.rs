//! Bridge to the native Vulkan RTX renderer: our fork of NVIDIA's vk_gltf_renderer in
//! `native/vk_gltf_renderer` (path tracing with DLSS Ray Reconstruction).
//!
//! The renderer runs headless as a render server: `--stream` serves its frames as an MJPEG stream
//! on one local port, which the viewport shows in an `<img>`, and `--mcp` exposes every renderer
//! parameter (scene file, HDR, camera, tonemapper, DLSS, screenshot, ...) on another. This module
//! starts and stops the process and proxies the MCP calls; nothing native ever touches our window.
//!
//! The child is placed in a kill-on-close job object, so it can never outlive the app, even when
//! the app is killed.

use serde::Serialize;
use serde_json::{json, Value};
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};
use tauri::{AppHandle, Manager, State};

const EXE_NAME: &str = "vk_gltf_renderer.exe";

#[derive(Default)]
pub struct Rtx(Arc<Mutex<Option<Session>>>);

struct Session {
    child: Child,
    port: u16,
    stream_port: u16,
    mcp_session: Option<String>,
    agent: ureq::Agent,
    log: PathBuf,
}

#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
pub struct RtxStatus {
    exe: Option<String>,
    running: bool,
    port: Option<u16>,
    stream_port: Option<u16>,
    log: Option<String>,
}

static NEXT_ID: AtomicU64 = AtomicU64::new(1);

/// The renderer executable: `FIGURE_VIEWER_RTX` if set, then `rtx/` next to the app, then the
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
fn folder_usage(dir: &Path) -> (usize, u64) {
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

fn log_tail(path: &Path) -> String {
    tail_of(&std::fs::read_to_string(path).unwrap_or_default())
}

/// The last six non-empty lines of a log.
fn tail_of(text: &str) -> String {
    let lines: Vec<&str> = text.lines().filter(|l| !l.trim().is_empty()).collect();
    lines.iter().rev().take(6).rev().cloned().collect::<Vec<_>>().join("\n")
}

/// What to show when the renderer exits before answering MCP. An older build rejects a flag
/// the app passes (`--cacheDir`) and prints its help after the error, so the tail alone would be
/// help text: the parser's own line is quoted with the fix.
pub(crate) fn startup_failure(log: &str) -> String {
    let tail = tail_of(log);
    match log.lines().find(|l| l.contains("unknown parameter")) {
        Some(line) => format!(
            "RTX renderer exited during startup: {}\nThis renderer build does not accept a flag the app passes; rebuild it (pnpm rtx:build).",
            line.trim()
        ),
        None => format!("RTX renderer exited during startup.\n{tail}"),
    }
}

// ---------------------------------------------------------------- MCP over Streamable HTTP

/// Posts one JSON-RPC message. Returns the session id header (if any) and the JSON-RPC response
/// (None for notifications). Responses may come as plain JSON or as a server-sent event stream.
fn mcp_post(agent: &ureq::Agent, port: u16, session: Option<&str>, body: &Value, timeout: Duration) -> Result<(Option<String>, Option<Value>), String> {
    let mut req = agent
        .post(&format!("http://127.0.0.1:{port}/mcp"))
        .timeout(timeout)
        .set("Content-Type", "application/json")
        .set("Accept", "application/json, text/event-stream");
    if let Some(s) = session {
        req = req.set("Mcp-Session-Id", s);
    }
    let resp = match req.send_string(&body.to_string()) {
        Ok(r) => r,
        Err(ureq::Error::Status(code, r)) => {
            let text = r.into_string().unwrap_or_default();
            return Err(format!("MCP HTTP {code}: {text}"));
        }
        Err(e) => return Err(format!("MCP: {e}")),
    };
    let sid = resp.header("Mcp-Session-Id").or_else(|| resp.header("mcp-session-id")).map(str::to_string);
    if resp.status() == 202 {
        return Ok((sid, None));
    }
    let is_sse = resp.content_type().contains("event-stream");
    let text = resp.into_string().map_err(|e| e.to_string())?;
    if text.trim().is_empty() {
        return Ok((sid, None));
    }
    let value = if is_sse {
        // the last event whose data parses as JSON-RPC
        sse_data(&text)
            .iter()
            .filter_map(|d| serde_json::from_str::<Value>(d).ok())
            .next_back()
            .ok_or_else(|| format!("MCP: no data in event stream: {text}"))?
    } else {
        serde_json::from_str(&text).map_err(|e| format!("MCP: bad JSON ({e}): {text}"))?
    };
    Ok((sid, Some(value)))
}

/// The data of each event in a server-sent event stream: its `data` lines joined by newlines, as
/// the SSE format has them, the event ended by a blank line (or the end of the stream).
fn sse_data(text: &str) -> Vec<String> {
    let mut out = Vec::new();
    let mut data: Option<String> = None;
    for line in text.lines() {
        if line.is_empty() {
            out.extend(data.take());
            continue;
        }
        // `data:value`, `data: value` (one space dropped) or a bare `data`; other fields don't matter here
        let Some(rest) = line.strip_prefix("data") else { continue };
        let value = match rest.strip_prefix(':') {
            Some(v) => v.strip_prefix(' ').unwrap_or(v),
            None if rest.is_empty() => "",
            None => continue,
        };
        match &mut data {
            Some(d) => {
                d.push('\n');
                d.push_str(value);
            }
            None => data = Some(value.to_string()),
        }
    }
    out.extend(data);
    out
}

fn mcp_initialize(agent: &ureq::Agent, port: u16) -> Result<Option<String>, String> {
    let init = json!({
        "jsonrpc": "2.0",
        "id": NEXT_ID.fetch_add(1, Ordering::Relaxed),
        "method": "initialize",
        "params": {
            "protocolVersion": "2025-03-26",
            "capabilities": {},
            "clientInfo": { "name": "figure-viewer", "version": env!("CARGO_PKG_VERSION") }
        }
    });
    let (sid, resp) = mcp_post(agent, port, None, &init, Duration::from_secs(5))?;
    if let Some(err) = resp.as_ref().and_then(|r| r.get("error")) {
        return Err(format!("MCP initialize: {err}"));
    }
    let note = json!({ "jsonrpc": "2.0", "method": "notifications/initialized" });
    mcp_post(agent, port, sid.as_deref(), &note, Duration::from_secs(5))?;
    Ok(sid)
}

/// Calls an MCP tool and returns its text content (joined), or an error with the tool's message.
fn mcp_tool(agent: &ureq::Agent, port: u16, session: Option<&str>, name: &str, args: Value, timeout: Duration) -> Result<String, String> {
    let body = json!({
        "jsonrpc": "2.0",
        "id": NEXT_ID.fetch_add(1, Ordering::Relaxed),
        "method": "tools/call",
        "params": { "name": name, "arguments": args }
    });
    let (_, resp) = mcp_post(agent, port, session, &body, timeout)?;
    let resp = resp.ok_or("MCP: empty response")?;
    if let Some(err) = resp.get("error") {
        return Err(format!("{name}: {err}"));
    }
    let result = &resp["result"];
    let text = result["content"]
        .as_array()
        .map(|items| items.iter().filter_map(|c| c["text"].as_str()).collect::<Vec<_>>().join("\n"))
        .unwrap_or_default();
    if result["isError"].as_bool() == Some(true) {
        return Err(format!("{name}: {text}"));
    }
    Ok(text)
}

// ---------------------------------------------------------------- Windows: job object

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

// ---------------------------------------------------------------- commands

fn alive(s: &mut Session) -> bool {
    matches!(s.child.try_wait(), Ok(None))
}

fn status_of(app: &AppHandle, guard: &Option<Session>) -> RtxStatus {
    RtxStatus {
        exe: locate(app).map(|p| p.to_string_lossy().into_owned()),
        running: guard.is_some(),
        port: guard.as_ref().map(|s| s.port),
        stream_port: guard.as_ref().map(|s| s.stream_port),
        log: guard.as_ref().map(|s| s.log.to_string_lossy().into_owned()),
    }
}

/// Looks for the renderer's executable on disk, so it runs on a blocking thread.
#[tauri::command]
pub async fn rtx_status(app: AppHandle, rtx: State<'_, Rtx>) -> Result<RtxStatus, String> {
    let shared = Arc::clone(&rtx.0);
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

/// Starts the renderer headless on `scene` (a .gltf/.glb) with a `width`x`height` viewport and
/// waits until it answers over MCP. Replaces a running renderer.
#[tauri::command]
pub async fn rtx_start(
    app: AppHandle,
    rtx: State<'_, Rtx>,
    scene: String,
    hdr: Option<String>,
    width: u32,
    height: u32,
    args: Option<Vec<String>>,
) -> Result<RtxStatus, String> {
    stop_in_background(Arc::clone(&rtx.0)).await;
    let exe = locate(&app).ok_or("RTX renderer not built. See native/README.md.")?;
    let port = free_port()?;
    let stream_port = free_port()?;
    let scratch_dir = scratch(&app)?;
    let log = scratch_dir.join("rtx.log");
    // The renderer runs without a disk cache when this folder cannot be created.
    let cache_dir = shader_cache_dir(&scratch_dir);
    let cache_arg = if std::fs::create_dir_all(&cache_dir).is_ok() { Some(cache_dir.to_string_lossy().to_string()) } else { None };
    let out = std::fs::File::create(&log).map_err(|e| e.to_string())?;
    let err = out.try_clone().map_err(|e| e.to_string())?;

    let mut cmd = Command::new(&exe);
    cmd.current_dir(exe.parent().unwrap_or(Path::new(".")))
        .args(["--headless", "--frames", "0"])
        .args(["--mcp", "--mcpPort", &port.to_string()])
        .args(["--stream", "--streamPort", &stream_port.to_string()])
        .args(["--size", &width.clamp(16, 16384).to_string(), &height.clamp(16, 16384).to_string()])
        .args(["--scenefile", &scene]);
    if let Some(cache_arg) = &cache_arg {
        cmd.args(["--cacheDir", cache_arg]);
    }
    cmd
        .stdin(Stdio::null())
        .stdout(Stdio::from(out))
        .stderr(Stdio::from(err));
    if let Some(hdr) = &hdr {
        cmd.args(["--hdrfile", hdr]);
    }
    if let Some(extra) = args {
        cmd.args(extra);
    }
    let child = cmd.spawn().map_err(|e| format!("{}: {e}", exe.display()))?;
    win::bind_lifetime(&child);
    let agent = ureq::AgentBuilder::new().timeout_connect(Duration::from_secs(2)).build();
    *rtx.0.lock().unwrap() = Some(Session { child, port, stream_port, mcp_session: None, agent: agent.clone(), log: log.clone() });

    // Startup (Vulkan device, shader compile, scene load) takes several seconds; wait for MCP.
    let shared = Arc::clone(&rtx.0);
    let waited = tauri::async_runtime::spawn_blocking(move || -> Result<Option<String>, String> {
        let deadline = Instant::now() + Duration::from_secs(120);
        loop {
            if let Ok(sid) = mcp_initialize(&agent, port) {
                return Ok(sid);
            }
            {
                let mut guard = shared.lock().unwrap();
                match guard.as_mut() {
                    Some(s) if s.port == port => {
                        if !alive(s) {
                            *guard = None;
                            return Err(startup_failure(&std::fs::read_to_string(&log).unwrap_or_default()));
                        }
                    }
                    _ => return Err("RTX renderer was stopped".into()),
                }
            }
            if Instant::now() > deadline {
                return Err("RTX renderer did not start within 2 minutes".into());
            }
            std::thread::sleep(Duration::from_millis(150));
        }
    })
    .await
    .map_err(|e| e.to_string())?;
    let sid = match waited {
        Ok(sid) => sid,
        Err(e) => {
            stop_in_background(Arc::clone(&rtx.0)).await;
            return Err(e);
        }
    };

    let mut guard = rtx.0.lock().unwrap();
    match guard.as_mut() {
        Some(s) if s.port == port => s.mcp_session = sid,
        _ => return Err("RTX renderer was stopped".into()),
    }
    Ok(status_of(&app, &guard))
}

fn session(rtx: &State<'_, Rtx>) -> Result<(ureq::Agent, u16, u16, Option<String>), String> {
    let mut guard = rtx.0.lock().unwrap();
    let s = guard.as_mut().ok_or("RTX renderer is not running")?;
    if !alive(s) {
        let tail = log_tail(&s.log);
        *guard = None;
        return Err(format!("RTX renderer has exited.\n{tail}"));
    }
    Ok((s.agent.clone(), s.port, s.stream_port, s.mcp_session.clone()))
}

/// Sets renderer parameters (`nvpro_set_parameters`), e.g. `{"cameraString": "...", "tmExposure": 1.2}`.
/// Scene and HDR loads run synchronously in the renderer, hence the long timeout.
#[tauri::command]
pub async fn rtx_set(rtx: State<'_, Rtx>, values: Value) -> Result<String, String> {
    let (agent, port, _, sid) = session(&rtx)?;
    tauri::async_runtime::spawn_blocking(move || {
        mcp_tool(&agent, port, sid.as_deref(), "nvpro_set_parameters", json!({ "values": values }), Duration::from_secs(180))
    })
    .await
    .map_err(|e| e.to_string())?
}

/// Calls any MCP tool the renderer exposes (`nvpro_get_parameters`, `nvpro_get_logs`, ...).
#[tauri::command]
pub async fn rtx_call(rtx: State<'_, Rtx>, tool: String, args: Option<Value>) -> Result<String, String> {
    let (agent, port, _, sid) = session(&rtx)?;
    tauri::async_runtime::spawn_blocking(move || {
        mcp_tool(&agent, port, sid.as_deref(), &tool, args.unwrap_or_else(|| json!({})), Duration::from_secs(60))
    })
    .await
    .map_err(|e| e.to_string())?
}

/// GET on the frame server (`/size?w=&h=`, `/stats`); returns the response body.
#[tauri::command]
pub async fn rtx_stream_get(rtx: State<'_, Rtx>, path: String) -> Result<String, String> {
    let (agent, _, stream_port, _) = session(&rtx)?;
    tauri::async_runtime::spawn_blocking(move || {
        agent
            .get(&format!("http://127.0.0.1:{stream_port}{path}"))
            .timeout(Duration::from_secs(5))
            .call()
            .map_err(|e| format!("stream: {e}"))?
            .into_string()
            .map_err(|e| e.to_string())
    })
    .await
    .map_err(|e| e.to_string())?
}

/// Folder for the exported scene and environment handed to the renderer (app cache dir).
#[tauri::command]
pub async fn rtx_scratch_dir(app: AppHandle) -> Result<String, String> {
    tauri::async_runtime::spawn_blocking(move || Ok(scratch(&app)?.to_string_lossy().replace('\\', "/"))).await.map_err(|e| e.to_string())?
}

#[derive(Serialize)]
pub struct ShaderCacheInfo {
    files: usize,
    bytes: u64,
}

/// Size of the renderer's shader cache (`--cacheDir`): compiled SPIR-V and the pipeline cache.
#[tauri::command]
pub async fn rtx_shader_cache_info(app: AppHandle) -> Result<ShaderCacheInfo, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let (files, bytes) = folder_usage(&shader_cache_dir(&scratch(&app)?));
        Ok(ShaderCacheInfo { files, bytes })
    })
    .await
    .map_err(|e| e.to_string())?
}

/// Deletes the renderer's shader cache. Refused while a renderer runs: it holds the pipeline cache
/// and writes to both folders. The session lock is held throughout, so no renderer is registered
/// meanwhile; one started later creates the folder again and rebuilds what it needs.
#[tauri::command]
pub async fn rtx_shader_cache_clear(app: AppHandle, rtx: State<'_, Rtx>) -> Result<(), String> {
    let shared = Arc::clone(&rtx.0);
    tauri::async_runtime::spawn_blocking(move || {
        let mut guard = shared.lock().unwrap();
        if guard.as_mut().is_some_and(alive) {
            return Err("Stop the RTX renderer before clearing its shader cache".to_string());
        }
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

/// Stops the renderer, asking it to shut down first. Waits up to about five seconds, so it runs on
/// a blocking thread, never on the main one (the window would freeze for as long).
fn stop_session(shared: &Mutex<Option<Session>>) {
    if let Some(mut s) = shared.lock().unwrap().take() {
        if alive(&mut s) {
            // ask nicely first so DLSS/NGX shuts down cleanly
            let _ = mcp_tool(&s.agent, s.port, s.mcp_session.as_deref(), "nvpro_shutdown", json!({}), Duration::from_secs(2));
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
pub async fn rtx_stop(rtx: State<'_, Rtx>) -> Result<(), String> {
    stop_in_background(Arc::clone(&rtx.0)).await;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn shader_cache_usage_counts_nested_files() {
        let dir = std::env::temp_dir().join(format!("fv rtx cache test {}", std::process::id()));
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
        assert!(message.contains("pnpm rtx:build"), "{message}");
        assert!(!message.contains("--option39"), "{message}");
        assert!(!message.ends_with('\n') && !message.contains("\n\n"), "{message:?}");

        let crash = startup_failure("a\n\nb\nVK_ERROR_DEVICE_LOST\n");
        assert_eq!(crash, "RTX renderer exited during startup.\na\nb\nVK_ERROR_DEVICE_LOST");
    }

    #[test]
    fn sse_events() {
        // one-line events, a multi-line one, other fields, CRLF, a bare `data`, no final blank line
        let text = "event: message\nid: 1\ndata: {\"a\":1}\n\ndata:{\"b\":\ndata:  2}\r\n\r\n: comment\ndata\ndata: x\n\ndatum: no\ndata: {\"c\":3}";
        assert_eq!(sse_data(text), vec!["{\"a\":1}", "{\"b\":\n 2}", "\nx", "{\"c\":3}"]);
        let last = sse_data(text).iter().filter_map(|d| serde_json::from_str::<Value>(d).ok()).next_back();
        assert_eq!(last, Some(json!({ "c": 3 })));
        // the multi-line event is JSON once joined
        assert_eq!(serde_json::from_str::<Value>(&sse_data(text)[1]).unwrap(), json!({ "b": 2 }));
    }
}
