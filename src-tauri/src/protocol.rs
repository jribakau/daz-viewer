//! `model://` URI scheme. Serves files from folders the frontend has mounted, as
//! `http://model.localhost/<rootId>/<relative/path>` on Windows. Real path segments keep
//! the three.js loaders' relative lookups (`.bin`, textures, `.mtl`, `../`) working.
//!
//! Images from the compressed texture cache go through texserve.rs instead, which moves large
//! files several times faster; `cached_texture` is the part the two share.

use std::collections::HashMap;
use std::path::{Component, Path, PathBuf};
use std::sync::RwLock;

use percent_encoding::percent_decode_str;
use tauri::http::{header, Request, Response, StatusCode};
use tauri::{Manager, Runtime, UriSchemeContext, UriSchemeResponder};

use crate::texcache::{BumpLayer, Channels, Compose, CookOptions, Makeup, TexCache};

#[derive(Default)]
pub struct Roots {
    inner: RwLock<RootTable>,
}

#[derive(Default)]
struct RootTable {
    by_id: HashMap<String, Vec<PathBuf>>,
    by_path: HashMap<Vec<PathBuf>, String>,
}

impl Roots {
    /// Registers a folder and returns its stable id. Mounting the same folder twice returns the same id.
    pub fn mount(&self, path: &Path) -> Result<String, String> {
        self.mount_all(&[path.to_path_buf()])
    }

    /// Registers several folders under one id, searched in order like DAZ Studio's content
    /// directories. Folders that don't exist are left out; at least one must exist.
    pub fn mount_all(&self, paths: &[PathBuf]) -> Result<String, String> {
        let mut canon = Vec::new();
        let mut first_err = None;
        for path in paths {
            match dunce::canonicalize(path) {
                Ok(c) if c.is_dir() => {
                    if !canon.contains(&c) {
                        canon.push(c);
                    }
                }
                Ok(c) => first_err = first_err.or(Some(format!("{} is not a folder", c.display()))),
                Err(e) => first_err = first_err.or(Some(format!("{}: {e}", path.display()))),
            }
        }
        if canon.is_empty() {
            return Err(first_err.unwrap_or_else(|| "no folder to mount".into()));
        }
        let mut t = self.inner.write().map_err(|e| e.to_string())?;
        if let Some(id) = t.by_path.get(&canon) {
            return Ok(id.clone());
        }
        let id = format!("r{}", t.by_id.len());
        t.by_id.insert(id.clone(), canon.clone());
        t.by_path.insert(canon, id.clone());
        Ok(id)
    }

    /// The file `rel` names under mount `id`: the first root that has it, or the path under the
    /// first root when none does (so the caller reports 404). None if `rel` escapes the roots.
    pub fn resolve(&self, id: &str, rel: &str) -> Option<PathBuf> {
        let t = self.inner.read().ok()?;
        let roots = t.by_id.get(id)?;
        let candidates: Vec<PathBuf> = roots.iter().map(|root| join_inside(root, rel)).collect::<Option<_>>()?;
        if candidates.len() > 1 {
            if let Some(hit) = candidates.iter().find(|c| c.exists()) {
                return Some(hit.clone());
            }
        }
        candidates.into_iter().next()
    }
}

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
    out.starts_with(root).then_some(out)
}

pub fn handle<R: Runtime>(ctx: UriSchemeContext<'_, R>, request: Request<Vec<u8>>, responder: UriSchemeResponder) {
    let app = ctx.app_handle().clone();
    let path = request.uri().path().to_string();
    // on tokio's blocking pool, whose threads are reused: a figure load makes hundreds of requests,
    // and a new thread for each costs several times what reading a morph file does
    tauri::async_runtime::spawn_blocking(move || {
        let roots = app.state::<Roots>();
        responder.respond(serve(&roots, &path));
    });
}

/// An HTTP status and the message that goes with it.
type HttpError = (u16, String);

/// The file `<rootId>/<path>` (percent-encoded) names, which must exist: 403 outside the mounted
/// roots, 404 when it isn't there (the message names the path).
fn mounted_file(roots: &Roots, uri_path: &str) -> Result<PathBuf, HttpError> {
    let decoded = percent_decode_str(uri_path).decode_utf8_lossy().replace('\\', "/");
    let (id, rel) = decoded.split_once('/').unwrap_or((decoded.as_str(), ""));
    let file = roots.resolve(id, rel).ok_or((403, "path outside mounted roots".to_string()))?;
    if !file.is_file() {
        return Err((404, format!("{rel}: not found")));
    }
    Ok(file)
}

/// The cached BC7 KTX2 for `<rootId>/<path>` (percent-encoded), with `srgb=1&flip=1&max=N&ch=ng|mr&nm=1`
/// query options. Errors carry an HTTP status: 422 when the source exists but can't be cooked
/// (format, corrupt file), so the frontend falls back to the image itself. Also returns the
/// full chain's base size, which `max` may have trimmed.
pub fn cached_texture(roots: &Roots, cache: &TexCache, uri_path: &str, query: &str) -> Result<(Vec<u8>, (u32, u32)), HttpError> {
    let file = mounted_file(roots, uri_path)?;
    let opts = cook_options(roots, query)?;
    let param = |name: &str| query.split('&').find_map(|kv| kv.strip_prefix(name)?.strip_prefix('='));
    let max = param("max").and_then(|v| v.parse().ok()).unwrap_or(u32::MAX);
    cache.serve(&file, &opts, max).map_err(|e| (422, e))
}

/// A `<rootId>/<path>` (percent-encoded) from a query value, resolved to a file; `-` is none.
fn source_param(roots: &Roots, value: Option<&str>) -> Result<Option<PathBuf>, HttpError> {
    let Some(value) = value.filter(|v| !v.is_empty() && *v != "-") else { return Ok(None) };
    mounted_file(roots, value).map(Some)
}

/// `srgb=1`, `flip=1`, `ch=ng|bn|mr`, `nm=1` (a normal map, compressed at BC7's best preset), and
/// the compositing the RTX export asks for: `bump=<source>&bs=<strength>` (a bump map blended onto
/// a normal map), `alpha=<source>` (cutout map),
/// `mk=<base 1|0>|<color source>|<weight source>|<weight>|<r,g,b tint>|<r,g,b factor>` (PBRSkin
/// makeup; sources as `<rootId>/<path>`, percent-encoded within the percent-encoded value).
fn cook_options(roots: &Roots, query: &str) -> Result<CookOptions, HttpError> {
    let param = |name: &str| query.split('&').find_map(|kv| kv.strip_prefix(name)?.strip_prefix('='));
    let mut compose = Compose { alpha: source_param(roots, param("alpha"))?, ..Default::default() };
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
            color: source_param(roots, Some(parts[1]))?,
            weight: source_param(roots, Some(parts[2]))?,
            weight_factor: parts[3].parse().map_err(|e| (400, format!("mk: {e}")))?,
            tint: rgb(parts[4])?,
            factor: rgb(parts[5])?,
        });
    }
    if let Some(bump) = source_param(roots, param("bump"))? {
        let strength = param("bs").unwrap_or("1").parse::<f32>().map_err(|e| (400, format!("bs: {e}")))?;
        compose.bump = Some(BumpLayer { path: bump, strength });
    }
    Ok(CookOptions { srgb: param("srgb") == Some("1"), flip: param("flip") == Some("1"), channels: Channels::parse(param("ch")), compose, normal: param("nm") == Some("1") })
}

/// Absolute path of the full cooked KTX2 for the same request, cooking it if needed. The RTX
/// renderer reads cached textures straight from disk, so the file is checked first (a damaged
/// one is cooked again), as it is when served.
pub fn cached_texture_path(roots: &Roots, cache: &TexCache, uri_path: &str, query: &str) -> Result<String, HttpError> {
    let file = mounted_file(roots, uri_path)?;
    let opts = cook_options(roots, query)?;
    let path = cache.cooked_checked(&file, &opts).map_err(|e| (422, e))?;
    let abs = dunce::canonicalize(&path).map_err(|e| (500, e.to_string()))?;
    Ok(abs.to_string_lossy().replace('\\', "/"))
}

/// `cached_texture_path` without cooking: `None` when the file isn't cooked yet.
pub fn cached_texture_path_if_cooked(roots: &Roots, cache: &TexCache, uri_path: &str, query: &str) -> Result<Option<String>, HttpError> {
    let file = mounted_file(roots, uri_path)?;
    let opts = cook_options(roots, query)?;
    let Some(path) = cache.cached_checked(&file, &opts).map_err(|e| (422, e))? else { return Ok(None) };
    let abs = dunce::canonicalize(&path).map_err(|e| (500, e.to_string()))?;
    Ok(Some(abs.to_string_lossy().replace('\\', "/")))
}

fn serve(roots: &Roots, uri_path: &str) -> Response<Vec<u8>> {
    let decoded = percent_decode_str(uri_path.trim_start_matches('/')).decode_utf8_lossy().replace('\\', "/");
    let (id, rel) = decoded.split_once('/').unwrap_or((decoded.as_str(), ""));
    let Some(file) = roots.resolve(id, rel) else {
        return error(StatusCode::FORBIDDEN, "path outside mounted roots");
    };
    match std::fs::read(&file) {
        Ok(bytes) => {
            let mime = mime_guess::from_path(&file).first_or_octet_stream();
            Response::builder()
                .status(StatusCode::OK)
                .header(header::CONTENT_TYPE, mime.essence_str())
                .header(header::CONTENT_LENGTH, bytes.len())
                .header(header::ACCESS_CONTROL_ALLOW_ORIGIN, "*")
                .header(header::CACHE_CONTROL, "no-cache")
                .body(bytes)
                .unwrap_or_else(|_| error(StatusCode::INTERNAL_SERVER_ERROR, "response"))
        }
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => error(StatusCode::NOT_FOUND, "not found"),
        Err(e) => error(StatusCode::INTERNAL_SERVER_ERROR, &e.to_string()),
    }
}

fn error(status: StatusCode, msg: &str) -> Response<Vec<u8>> {
    Response::builder()
        .status(status)
        .header(header::ACCESS_CONTROL_ALLOW_ORIGIN, "*")
        .header(header::CONTENT_TYPE, "text/plain")
        .body(msg.as_bytes().to_vec())
        .expect("static response")
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn resolve_rejects_escape() {
        let roots = Roots::default();
        let dir = std::env::temp_dir();
        let id = roots.mount(&dir).unwrap();
        assert!(roots.resolve(&id, "a/b.png").is_some());
        assert!(roots.resolve(&id, "a/../b.png").is_some());
        assert!(roots.resolve(&id, "../outside.png").is_none());
        assert!(roots.resolve(&id, "C:/Windows/win.ini").is_none());
        assert!(roots.resolve("nope", "a.png").is_none());
        assert_eq!(roots.mount(&dir).unwrap(), id);
    }

    #[test]
    fn serve_decodes_spaces() {
        let roots = Roots::default();
        let dir = std::env::temp_dir().join("fv protocol test");
        std::fs::create_dir_all(dir.join("sub dir")).unwrap();
        std::fs::write(dir.join("sub dir").join("a b.txt"), b"hi").unwrap();
        let id = roots.mount(&dir).unwrap();
        let res = serve(&roots, &format!("/{id}/sub%20dir/a%20b.txt"));
        assert_eq!(res.status(), StatusCode::OK);
        assert_eq!(res.body(), b"hi");
        assert_eq!(serve(&roots, &format!("/{id}/missing.txt")).status(), StatusCode::NOT_FOUND);
        assert_eq!(serve(&roots, &format!("/{id}/..%2F..%2Fx")).status(), StatusCode::FORBIDDEN);
    }

    #[test]
    fn union_mount_searches_in_order() {
        let base = std::env::temp_dir().join("fv union test");
        let (a, b) = (base.join("a"), base.join("b"));
        std::fs::create_dir_all(a.join("data")).unwrap();
        std::fs::create_dir_all(b.join("data")).unwrap();
        std::fs::write(a.join("data/both.txt"), b"a").unwrap();
        std::fs::write(b.join("data/both.txt"), b"b").unwrap();
        std::fs::write(b.join("data/only_b.txt"), b"b").unwrap();
        let roots = Roots::default();
        let id = roots.mount_all(&[a.clone(), base.join("missing"), b.clone()]).unwrap();
        assert_eq!(serve(&roots, &format!("/{id}/data/both.txt")).body(), b"a");
        assert_eq!(serve(&roots, &format!("/{id}/data/only_b.txt")).body(), b"b");
        assert_eq!(serve(&roots, &format!("/{id}/data/none.txt")).status(), StatusCode::NOT_FOUND);
        assert_eq!(serve(&roots, &format!("/{id}/../x")).status(), StatusCode::FORBIDDEN);
        assert!(roots.mount_all(&[base.join("missing")]).is_err());
    }
}
