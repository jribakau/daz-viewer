//! The app's texture server without the app, for a headless renderer driven from a script
//! (scripts/pipeline-baseline.py). The same cache folder and the same keys as the app, so a
//! texture the app cooked is found here and one cooked here is found by the app.
//!
//!   cargo run --release --example texserve -- <port> <token> <cache dir> <content root>...
//!
//! The roots are mounted as one id, `r0`, searched in order like the app's `mount_roots`. It
//! answers the renderer's two requests (`src/texserve.rs`): `&path=1` (the cooked file's path,
//! cooking it on a miss) and `&path=1&cached=1` (202 while it isn't cooked). The query parsing
//! mirrors `protocol::cook_options`, which is private to the app; keep the two in step.
use figure_viewer_lib::texcache::{BumpLayer, Channels, Compose, CookOptions, IrisRecolour, Layer, Makeup, Recolour, TexCache};
use percent_encoding::percent_decode_str;
use std::path::{Component, Path, PathBuf};
use std::sync::Arc;
use tiny_http::{Response, Server};

type HttpError = (u16, String);

fn join_inside(root: &Path, rel: &str) -> Option<PathBuf> {
    let mut out = root.to_path_buf();
    for comp in Path::new(rel).components() {
        match comp {
            Component::Normal(c) => out.push(c),
            Component::CurDir => {}
            Component::ParentDir => {
                out.pop();
                if !out.starts_with(root) {
                    return None;
                }
            }
            _ => return None,
        }
    }
    Some(out)
}

struct Roots {
    id: String,
    dirs: Vec<PathBuf>,
}

impl Roots {
    fn resolve(&self, id: &str, rel: &str) -> Option<PathBuf> {
        if id != self.id {
            return None;
        }
        let candidates: Vec<PathBuf> = self.dirs.iter().map(|root| join_inside(root, rel)).collect::<Option<_>>()?;
        if candidates.len() > 1 {
            if let Some(hit) = candidates.iter().find(|c| c.exists()) {
                return Some(hit.clone());
            }
        }
        candidates.into_iter().next()
    }

    fn mounted_file(&self, uri_path: &str) -> Result<PathBuf, HttpError> {
        let decoded = percent_decode_str(uri_path).decode_utf8_lossy().replace('\\', "/");
        let (id, rel) = decoded.split_once('/').unwrap_or((decoded.as_str(), ""));
        let file = self.resolve(id, rel).ok_or((403, "path outside mounted roots".to_string()))?;
        if !file.is_file() {
            return Err((404, format!("{rel}: not found")));
        }
        Ok(file)
    }

    fn source_param(&self, value: Option<&str>) -> Result<Option<PathBuf>, HttpError> {
        let Some(value) = value.filter(|v| !v.is_empty() && *v != "-") else { return Ok(None) };
        self.mounted_file(value).map(Some)
    }

    fn cook_options(&self, query: &str) -> Result<CookOptions, HttpError> {
        let param = |name: &str| query.split('&').find_map(|kv| kv.strip_prefix(name)?.strip_prefix('='));
        let mut compose = Compose { alpha: self.source_param(param("alpha"))?, ..Default::default() };
        if let Some(mk) = param("mk") {
            let mk = percent_decode_str(mk).decode_utf8_lossy().into_owned();
            let parts: Vec<&str> = mk.split('|').collect();
            if parts.len() != 6 {
                return Err((400, "mk: expected 6 fields".into()));
            }
            let rgb = |s: &str| -> Result<[f32; 3], HttpError> {
                let v: Vec<f32> = s.split(',').map(|x| x.parse::<f32>()).collect::<Result<_, _>>().map_err(|e| (400, format!("mk: {e}")))?;
                v.try_into().map_err(|_| (400, "mk: a colour has 3 numbers".into()))
            };
            compose.makeup = Some(Makeup {
                base_is_source: parts[0] == "1",
                color: self.source_param(Some(parts[1]))?,
                weight: self.source_param(Some(parts[2]))?,
                weight_factor: parts[3].parse().map_err(|e| (400, format!("mk: {e}")))?,
                tint: rgb(parts[4])?,
                factor: rgb(parts[5])?,
            });
        }
        if let Some(bump) = self.source_param(param("bump"))? {
            let strength = param("bs").unwrap_or("1").parse::<f32>().map_err(|e| (400, format!("bs: {e}")))?;
            compose.bump = Some(BumpLayer { path: bump, strength });
        }
        if let Some(ly) = param("ly") {
            for layer in percent_decode_str(ly).decode_utf8_lossy().split(';') {
                compose.layers.extend(Layer::parse(layer, |source| self.source_param(Some(source)))?);
            }
        }
        if let Some(ir) = param("ir") {
            compose.iris = Some(IrisRecolour::parse(&percent_decode_str(ir).decode_utf8_lossy()).map_err(|e| (400, format!("ir: {e}")))?);
        }
        if let Some(rc) = param("rc") {
            let rc = percent_decode_str(rc).decode_utf8_lossy().into_owned();
            let (value, reference) = Recolour::split_reference(&rc);
            let mut recolour = Recolour::parse(value).map_err(|e| (400, format!("rc: {e}")))?;
            recolour.reference = self.source_param(reference)?;
            compose.recolour = Some(recolour);
        }
        let bump_height = param("bh").map(|v| v.parse::<f32>().map_err(|e| (400, format!("bh: {e}")))).transpose()?.filter(|h| *h > 0.0);
        Ok(CookOptions {
            srgb: param("srgb") == Some("1"),
            flip: param("flip") == Some("1"),
            channels: Channels::parse(param("ch")),
            compose,
            normal: param("nm") == Some("1"),
            bump_height,
        })
    }
}

fn canonical(path: &Path) -> Result<String, HttpError> {
    let abs = dunce::canonicalize(path).map_err(|e| (500, e.to_string()))?;
    Ok(abs.to_string_lossy().replace('\\', "/"))
}

fn answer(roots: &Roots, cache: &TexCache, token: &str, url: &str) -> (u16, Vec<u8>) {
    let (path, query) = url.split_once('?').unwrap_or((url, ""));
    let Some(rest) = path.strip_prefix('/').and_then(|p| p.strip_prefix(token)).and_then(|p| p.strip_prefix('/')) else {
        return (403, b"forbidden".to_vec());
    };
    if !query.split('&').any(|kv| kv == "path=1") {
        return (400, b"only path=1 requests are served here".to_vec());
    }
    let cached_only = query.split('&').any(|kv| kv == "cached=1");
    let result = (|| -> Result<Option<String>, HttpError> {
        let file = roots.mounted_file(rest)?;
        let opts = roots.cook_options(query)?;
        if cached_only {
            return match cache.cached_checked(&file, &opts).map_err(|e| (422, e))? {
                Some(p) => canonical(&p).map(Some),
                None => Ok(None),
            };
        }
        canonical(&cache.cooked_checked(&file, &opts).map_err(|e| (422, e))?).map(Some)
    })();
    match result {
        Ok(Some(p)) => (200, p.into_bytes()),
        Ok(None) => (202, b"not cooked".to_vec()),
        Err((status, msg)) => (status, msg.into_bytes()),
    }
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.len() < 4 {
        eprintln!("usage: texserve <port> <token> <cache dir> <content root>...");
        std::process::exit(2);
    }
    let (port, token, cache_dir) = (args[0].clone(), args[1].clone(), PathBuf::from(&args[2]));
    let mut dirs = Vec::new();
    for root in &args[3..] {
        match dunce::canonicalize(root) {
            Ok(c) if c.is_dir() && !dirs.contains(&c) => dirs.push(c),
            Ok(_) => {}
            Err(e) => eprintln!("[texserve] {root}: {e}"),
        }
    }
    let roots = Arc::new(Roots { id: "r0".into(), dirs });
    let cache = Arc::new(TexCache::new(cache_dir));
    let server = Arc::new(Server::http(format!("127.0.0.1:{port}")).expect("bind"));
    let counts = Arc::new(std::sync::Mutex::new([0usize; 4])); // hit, cooked, uncooked, error
    println!("[texserve] http://127.0.0.1:{port}/{token} roots {:?}", roots.dirs);
    let workers: Vec<_> = (0..16)
        .map(|_| {
            let (server, roots, cache, token, counts) = (server.clone(), roots.clone(), cache.clone(), token.clone(), counts.clone());
            std::thread::spawn(move || {
                while let Ok(req) = server.recv() {
                    let t = std::time::Instant::now();
                    let url = req.url().to_string();
                    let (status, body) = answer(&roots, &cache, &token, &url);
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
