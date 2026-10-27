//! SPIKE producer for src/viewport.rs: stands in for the renderer. It reads commands from stdin:
//! `surface <handle>` (a composition surface handle the app duplicated into this process) and
//! `size <w> <h>` (the viewport in client pixels), and presents a test pattern into the surface:
//! a slowly cycling background, a bar sweeping left to right, a red 4 px frame on the edges and a
//! white cross at the centre. The frame shows whether the visual lines up with the viewport; the
//! sweep shows that presents keep coming. It exits when stdin closes (the app ended or replaced it).
//!
//! Build: `cargo build --example spike_producer` (from src-tauri).

#[cfg(not(windows))]
fn main() {}

#[cfg(windows)]
fn main() {
    if let Err(e) = win::run() {
        eprintln!("[spike-producer] {e}");
        std::process::exit(1);
    }
}

#[cfg(windows)]
mod win {
    use std::io::BufRead;
    use std::sync::mpsc::{channel, Receiver, TryRecvError};
    use std::time::Instant;
    use windows::core::Interface;
    use windows::Win32::Foundation::{HANDLE, HMODULE, RECT};
    use windows::Win32::Graphics::Direct3D::D3D_DRIVER_TYPE_HARDWARE;
    use windows::Win32::Graphics::Direct3D11::{
        D3D11CreateDevice, ID3D11Device, ID3D11DeviceContext, ID3D11DeviceContext1, ID3D11RenderTargetView, ID3D11Texture2D,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT, D3D11_SDK_VERSION,
    };
    use windows::Win32::Graphics::Dxgi::Common::{DXGI_ALPHA_MODE_IGNORE, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_UNKNOWN, DXGI_SAMPLE_DESC};
    use windows::Win32::Graphics::Dxgi::{
        CreateDXGIFactory2, IDXGIFactoryMedia, IDXGISwapChain1, IDXGISwapChain2, DXGI_CREATE_FACTORY_FLAGS, DXGI_MATRIX_3X2_F, DXGI_PRESENT,
        DXGI_SCALING_STRETCH, DXGI_SWAP_CHAIN_DESC1, DXGI_SWAP_CHAIN_FLAG, DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT,
        DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, DXGI_USAGE_RENDER_TARGET_OUTPUT,
    };
    use windows::Win32::System::Threading::WaitForSingleObjectEx;

    enum Cmd {
        Surface(usize),
        Size(u32, u32),
    }

    fn commands() -> Receiver<Option<Cmd>> {
        let (tx, rx) = channel();
        std::thread::spawn(move || {
            for line in std::io::stdin().lock().lines() {
                let Ok(line) = line else { break };
                let parts: Vec<&str> = line.split_whitespace().collect();
                let cmd = match parts.as_slice() {
                    ["surface", h] => h.parse().ok().map(Cmd::Surface),
                    ["size", w, h] => w.parse().ok().zip(h.parse().ok()).map(|(w, h)| Cmd::Size(w, h)),
                    _ => None,
                };
                if let Some(cmd) = cmd {
                    let _ = tx.send(Some(cmd));
                }
            }
            // stdin closed: the app is gone or replaced us
            let _ = tx.send(None);
        });
        rx
    }

    const FLAGS: DXGI_SWAP_CHAIN_FLAG = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;

    pub fn run() -> Result<(), String> {
        let rx = commands();
        let surface = loop {
            match rx.recv() {
                Ok(Some(Cmd::Surface(h))) => break HANDLE(h as *mut _),
                Ok(Some(Cmd::Size(..))) => continue,
                _ => return Ok(()),
            }
        };
        let (mut want_w, mut want_h) = (640u32, 480u32);
        unsafe {
            let mut device: Option<ID3D11Device> = None;
            let mut context: Option<ID3D11DeviceContext> = None;
            D3D11CreateDevice(
                None,
                D3D_DRIVER_TYPE_HARDWARE,
                HMODULE::default(),
                D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                None,
                D3D11_SDK_VERSION,
                Some(&mut device),
                None,
                Some(&mut context),
            )
            .map_err(|e| format!("D3D11CreateDevice: {e}"))?;
            let device = device.ok_or("no device")?;
            let context: ID3D11DeviceContext1 = context.ok_or("no context")?.cast().map_err(|e| format!("ID3D11DeviceContext1: {e}"))?;
            let factory: IDXGIFactoryMedia = CreateDXGIFactory2(DXGI_CREATE_FACTORY_FLAGS(0)).map_err(|e| format!("IDXGIFactoryMedia: {e}"))?;
            // the buffers only grow; SetSourceSize shows the part the viewport covers
            let (mut cap_w, mut cap_h) = (want_w, want_h);
            let desc = DXGI_SWAP_CHAIN_DESC1 {
                Width: cap_w,
                Height: cap_h,
                Format: DXGI_FORMAT_R8G8B8A8_UNORM,
                Stereo: false.into(),
                SampleDesc: DXGI_SAMPLE_DESC { Count: 1, Quality: 0 },
                BufferUsage: DXGI_USAGE_RENDER_TARGET_OUTPUT,
                BufferCount: 2,
                Scaling: DXGI_SCALING_STRETCH,
                SwapEffect: DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL,
                AlphaMode: DXGI_ALPHA_MODE_IGNORE,
                Flags: FLAGS.0 as u32,
            };
            let swap1: IDXGISwapChain1 =
                factory.CreateSwapChainForCompositionSurfaceHandle(&device, Some(surface), &desc, None).map_err(|e| format!("CreateSwapChainForCompositionSurfaceHandle: {e}"))?;
            eprintln!("[spike-producer] swapchain on surface {surface:?}: RGBA8, flip-sequential, waitable");
            let swap: IDXGISwapChain2 = swap1.cast().map_err(|e| format!("IDXGISwapChain2: {e}"))?;
            match swap.SetMaximumFrameLatency(1) {
                Ok(()) => eprintln!("[spike-producer] SetMaximumFrameLatency(1): ok"),
                Err(e) => eprintln!("[spike-producer] SetMaximumFrameLatency(1): {e}"),
            }
            let identity = DXGI_MATRIX_3X2_F { _11: 1.0, _12: 0.0, _21: 0.0, _22: 1.0, _31: 0.0, _32: 0.0 };
            match swap.SetMatrixTransform(&identity) {
                Ok(()) => eprintln!("[spike-producer] SetMatrixTransform: ok"),
                Err(e) => eprintln!("[spike-producer] SetMatrixTransform: {e}"),
            }
            let waitable = swap.GetFrameLatencyWaitableObject();
            let start = Instant::now();
            let mut frames = 0u64;
            let mut last_report = Instant::now();
            loop {
                loop {
                    match rx.try_recv() {
                        Ok(Some(Cmd::Size(w, h))) if w > 0 && h > 0 => (want_w, want_h) = (w, h),
                        Ok(Some(_)) => {}
                        Ok(None) | Err(TryRecvError::Disconnected) => return Ok(()),
                        Err(TryRecvError::Empty) => break,
                    }
                }
                if want_w > cap_w || want_h > cap_h {
                    (cap_w, cap_h) = (cap_w.max(want_w), cap_h.max(want_h));
                    swap.ResizeBuffers(0, cap_w, cap_h, DXGI_FORMAT_UNKNOWN, FLAGS).map_err(|e| format!("ResizeBuffers: {e}"))?;
                    eprintln!("[spike-producer] buffers {cap_w}x{cap_h}");
                }
                if let Err(e) = swap.SetSourceSize(want_w, want_h) {
                    eprintln!("[spike-producer] SetSourceSize({want_w}, {want_h}): {e}");
                }
                WaitForSingleObjectEx(waitable, 100, true);
                let back: ID3D11Texture2D = swap.GetBuffer(0).map_err(|e| format!("GetBuffer: {e}"))?;
                let mut rtv: Option<ID3D11RenderTargetView> = None;
                device.CreateRenderTargetView(&back, None, Some(&mut rtv)).map_err(|e| format!("CreateRenderTargetView: {e}"))?;
                let rtv = rtv.ok_or("no rtv")?;
                draw(&context, &rtv, want_w as i32, want_h as i32, start.elapsed().as_secs_f32());
                let hr = swap.Present(1, DXGI_PRESENT(0));
                if hr.is_err() {
                    return Err(format!("Present: {hr:?}"));
                }
                frames += 1;
                if last_report.elapsed().as_secs() >= 5 {
                    eprintln!("[spike-producer] {frames} frames, {:.1} fps, {want_w}x{want_h}", frames as f64 / start.elapsed().as_secs_f64());
                    last_report = Instant::now();
                }
            }
        }
    }

    unsafe fn draw(ctx: &ID3D11DeviceContext1, rtv: &ID3D11RenderTargetView, w: i32, h: i32, t: f32) {
        let hue = |o: f32| 0.18 + 0.12 * (t * 0.5 + o).sin();
        unsafe {
            ctx.ClearView(rtv, &[hue(0.0), hue(2.1), hue(4.2), 1.0], Some(&[RECT { left: 0, top: 0, right: w, bottom: h }]));
            let x = ((t * 0.25).fract() * w as f32) as i32;
            ctx.ClearView(rtv, &[0.9, 0.9, 0.9, 1.0], Some(&[RECT { left: x, top: 0, right: x + 24, bottom: h }]));
            let b = 4;
            let edges = [
                RECT { left: 0, top: 0, right: w, bottom: b },
                RECT { left: 0, top: h - b, right: w, bottom: h },
                RECT { left: 0, top: 0, right: b, bottom: h },
                RECT { left: w - b, top: 0, right: w, bottom: h },
            ];
            ctx.ClearView(rtv, &[0.95, 0.15, 0.15, 1.0], Some(&edges));
            let (cx, cy) = (w / 2, h / 2);
            let cross = [RECT { left: cx - 20, top: cy - 1, right: cx + 20, bottom: cy + 1 }, RECT { left: cx - 1, top: cy - 20, right: cx + 1, bottom: cy + 20 }];
            ctx.ClearView(rtv, &[1.0, 1.0, 1.0, 1.0], Some(&cross));
        }
    }
}
