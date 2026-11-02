//! The app's texture server without the app, for a headless renderer driven from a script
//! (scripts/pipeline-baseline.py). The same cache folder and the same keys as the app, so a
//! texture the app cooked is found here and one cooked here is found by the app.
//!
//!   cargo run --release --example texserve -- <port> <token> <cache dir> <content root>...
//!
//! The roots are mounted as one id, `r0`, searched in order, as the app's `mount_roots` mounts
//! them. Each request is answered by the app's own `protocol::texture_request` (`&path=1`: the
//! cooked file's path, cooking it on a miss; `&path=1&cached=1`: 202 while it isn't cooked), so
//! the two read a request alike.
use figure_viewer_lib::protocol::{texture_request, Roots};
use figure_viewer_lib::texcache::TexCache;
use std::path::PathBuf;
use std::sync::Arc;
use tiny_http::{Response, Server};

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.len() < 4 {
        eprintln!("usage: texserve <port> <token> <cache dir> <content root>...");
        std::process::exit(2);
    }
    let (port, token, cache_dir) = (args[0].clone(), args[1].clone(), PathBuf::from(&args[2]));
    let roots = Arc::new(Roots::default());
    // the first mount of a table is `r0`, the id the script gives the renderer
    let dirs: Vec<PathBuf> = args[3..].iter().map(PathBuf::from).collect();
    let id = roots.mount_all(&dirs).unwrap_or_else(|e| {
        eprintln!("[texserve] {e}");
        std::process::exit(2);
    });
    assert_eq!(id, "r0");
    let cache = Arc::new(TexCache::new(cache_dir));
    let server = Arc::new(Server::http(format!("127.0.0.1:{port}")).expect("bind"));
    let counts = Arc::new(std::sync::Mutex::new([0usize; 4])); // hit, cooked, uncooked, error
    println!("[texserve] http://127.0.0.1:{port}/{token} roots {:?}", roots.dirs(&id).unwrap_or_default());
    let workers: Vec<_> = (0..16)
        .map(|_| {
            let (server, roots, cache, token, counts) = (server.clone(), roots.clone(), cache.clone(), token.clone(), counts.clone());
            std::thread::spawn(move || {
                while let Ok(req) = server.recv() {
                    let t = std::time::Instant::now();
                    let url = req.url().to_string();
                    let (status, body) = texture_request(&roots, &cache, &token, &url);
                    let ms = t.elapsed().as_secs_f64() * 1e3;
                    let slot = match status {
                        200 if ms < 50.0 => 0,
                        200 => 1,
                        202 => 2,
                        _ => 3,
                    };
                    let c = {
                        let mut c = counts.lock().unwrap();
                        c[slot] += 1;
                        *c
                    };
                    if slot != 0 {
                        let what = if slot == 3 { String::from_utf8_lossy(&body).into_owned() } else { String::new() };
                        println!("[texserve] {status} {ms:.0} ms {} {what}", url.split('?').next().unwrap_or(""));
                    }
                    println!("[texserve-count] hit {} cooked {} uncooked {} error {}", c[0], c[1], c[2], c[3]);
                    let _ = req.respond(Response::from_data(body).with_status_code(status));
                }
            })
        })
        .collect();
    for w in workers {
        let _ = w.join();
    }
}
