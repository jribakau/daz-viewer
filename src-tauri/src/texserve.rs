//! Loopback HTTP server for the compressed texture cache. WebView2 delivers custom-protocol
//! responses at about 210 MB/s; plain HTTP from 127.0.0.1 runs at about 900 MB/s, which matters
//! for BC7 files (a 4K map with its mips is 21 MB).
//!
//! `GET http://127.0.0.1:<port>/<token>/<rootId>/<path>?srgb=1&flip=1&path=1` answers with the
//! cooked KTX2's absolute path, cooking it on first request, for the renderer to read the file
//! itself; `&path=1&cached=1` answers at once: the path when it is cooked, else 202 without
//! cooking it. Every path starts with a random per-run token, so other programs on the machine
//! can't read files through it.

use std::collections::hash_map::RandomState;
use std::hash::{BuildHasher, Hasher};
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::sync::Arc;
use std::time::{SystemTime, UNIX_EPOCH};

use tauri::{AppHandle, Manager};
use tiny_http::{Header, Response, Server};

use crate::protocol::{texture_request, Roots};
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
                // a cook that panics (a decoder's bug on an odd image) fails its request, not the worker,
                // which would otherwise be gone for the session with the renderer waiting on it
                let (status, body) = catch_unwind(AssertUnwindSafe(|| texture_request(&app.state::<Roots>(), &app.state::<TexCache>(), &token, req.url()))).unwrap_or_else(|_| (500, b"the texture could not be cooked".to_vec()));
                let mut res = Response::from_data(body).with_status_code(status);
                res.add_header(Header::from_bytes("Access-Control-Allow-Origin", "*").expect("header"));
                res.add_header(Header::from_bytes("Cache-Control", "no-cache").expect("header"));
                let _ = req.respond(res);
            }
        });
    }
    Ok(TexServer(format!("http://127.0.0.1:{port}/{token}")))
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
