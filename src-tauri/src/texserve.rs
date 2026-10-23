//! Loopback HTTP server for the compressed texture cache. WebView2 delivers custom-protocol
//! responses at about 210 MB/s; plain HTTP from 127.0.0.1 runs at about 900 MB/s, which matters
//! for BC7 files (a 4K map with its mips is 21 MB).
//!
//! `GET http://127.0.0.1:<port>/<token>/<rootId>/<path>?srgb=1&flip=1&max=4096` answers with
//! the cached KTX2 (see `protocol::cached_texture`), cooking it on first request, with the full
//! chain's base size in `X-Texture-Size: <w>x<h>`. With `&path=1` it answers with the cooked
//! file's absolute path instead, and `&path=1&cached=1` answers at once: the path when it is
//! cooked, else 202 without cooking it. Every path
//! starts with a random per-run token, so other programs on the machine can't read files
//! through it.

use std::collections::hash_map::RandomState;
use std::hash::{BuildHasher, Hasher};
use std::sync::Arc;
use std::time::{SystemTime, UNIX_EPOCH};

use tauri::{AppHandle, Manager};
use tiny_http::{Header, Response, Server};

use crate::protocol::{cached_texture, cached_texture_path, cached_texture_path_if_cooked, Roots};
use crate::texcache::TexCache;

/// Requests served at once: cache hits are file reads, cooks queue in TexCache.
const WORKERS: usize = 16;

/// Base URL of the running server, `http://127.0.0.1:<port>/<token>`.
pub struct TexServer(pub String);

pub fn start(app: AppHandle) -> Result<TexServer, String> {
    let server = Arc::new(Server::http("127.0.0.1:0").map_err(|e| e.to_string())?);
    let port = server.server_addr().to_ip().ok_or("no port")?.port();
    let token = random_token();
    for _ in 0..WORKERS {
        let (server, app, token) = (server.clone(), app.clone(), token.clone());
        std::thread::spawn(move || {
            while let Ok(req) = server.recv() {
                let (status, body, full) = answer(&app, &token, req.url());
                let mut res = Response::from_data(body).with_status_code(status);
                res.add_header(Header::from_bytes("Access-Control-Allow-Origin", "*").expect("header"));
                res.add_header(Header::from_bytes("Cache-Control", "no-cache").expect("header"));
                if let Some((w, h)) = full {
                    res.add_header(Header::from_bytes("Content-Type", "image/ktx2").expect("header"));
                    // the texture streamer asks for more levels later, up to this size
                    res.add_header(Header::from_bytes("X-Texture-Size", format!("{w}x{h}")).expect("header"));
                    res.add_header(Header::from_bytes("Access-Control-Expose-Headers", "X-Texture-Size").expect("header"));
                }
                let _ = req.respond(res);
            }
        });
    }
    Ok(TexServer(format!("http://127.0.0.1:{port}/{token}")))
}

/// (status, body, full base size of a KTX2) for a request URL.
fn answer(app: &AppHandle, token: &str, url: &str) -> (u16, Vec<u8>, Option<(u32, u32)>) {
    let (path, query) = url.split_once('?').unwrap_or((url, ""));
    let Some(rest) = path.strip_prefix('/').and_then(|p| p.strip_prefix(token)).and_then(|p| p.strip_prefix('/')) else {
        return (403, b"forbidden".to_vec(), None);
    };
    // `path=1`: where the cooked file is, for the RTX renderer to read it from disk
    if query.split('&').any(|kv| kv == "path=1") {
        // `cached=1`: only an entry cooked already, 202 when it isn't (nothing is cooked)
        if query.split('&').any(|kv| kv == "cached=1") {
            return match cached_texture_path_if_cooked(&app.state::<Roots>(), &app.state::<TexCache>(), rest, query) {
                Ok(Some(path)) => (200, path.into_bytes(), None),
                Ok(None) => (202, b"not cooked".to_vec(), None),
                Err((status, msg)) => (status, msg.into_bytes(), None),
            };
        }
        return match cached_texture_path(&app.state::<Roots>(), &app.state::<TexCache>(), rest, query) {
            Ok(path) => (200, path.into_bytes(), None),
            Err((status, msg)) => (status, msg.into_bytes(), None),
        };
    }
    match cached_texture(&app.state::<Roots>(), &app.state::<TexCache>(), rest, query) {
        Ok((bytes, full)) => (200, bytes, Some(full)),
        Err((status, msg)) => (status, msg.into_bytes(), None),
    }
}

/// 128 bits from the process's randomly seeded hasher keys.
pub(crate) fn random_token() -> String {
    let nanos = SystemTime::now().duration_since(UNIX_EPOCH).map_or(0, |d| d.as_nanos() as u64);
    (0..2)
        .map(|i| {
            let mut h = RandomState::new().build_hasher();
            h.write_u64(nanos ^ i);
            format!("{:016x}", h.finish())
        })
        .collect()
}
