//! `model://` URI scheme. Serves files from folders the frontend has mounted, as
//! `http://model.localhost/<rootId>/<relative/path>` on Windows. Real path segments keep
//! the three.js loaders' relative lookups (`.bin`, textures, `.mtl`, `../`) working.
//!
//! Images from the compressed texture cache go through texserve.rs instead, which moves large
//! files several times faster; `cook_options` reads its requests. A picture asked for
//! with `?s=<pixels>` is served as a thumbnail fitting that size (thumbs.rs). Every file goes out
//! with an ETag of its size and stamp and `no-cache`, so the webview revalidates (mount ids follow
//! mount order, so a cached body could be another folder's after a restart) and gets a bodiless
//! 304 while the file is unchanged.

use std::collections::HashMap;
use std::path::{Component, Path, PathBuf};
use std::sync::RwLock;

use percent_encoding::percent_decode_str;
use tauri::http::{header, Request, Response, StatusCode};
use tauri::{Manager, Runtime, UriSchemeContext, UriSchemeResponder};

use crate::texcache::{BumpLayer, Channels, Compose, CookOptions, HeightLayer, IrisRecolour, Layer, Makeup, Recolour, TexCache};
use crate::thumbs::Thumbs;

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

    /// The folders mount `id` searches, in order.
    pub fn dirs(&self, id: &str) -> Option<Vec<PathBuf>> {
        self.inner.read().ok()?.by_id.get(id).cloned()
    }
}

/// `rel` under `root`, or none when it would lead out of it (`..`, a drive or a root of its own).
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
    let query = request.uri().query().unwrap_or_default().to_string();
    let etag = request.headers().get(header::IF_NONE_MATCH).and_then(|v| v.to_str().ok()).map(String::from);
    // on tokio's blocking pool, whose threads are reused: a figure load makes hundreds of requests,
    // and a new thread for each costs several times what reading a morph file does
    tauri::async_runtime::spawn_blocking(move || {
        let roots = app.state::<Roots>();
        let thumbs = app.try_state::<Thumbs>();
        responder.respond(serve(&roots, thumbs.as_deref(), &path, &query, etag.as_deref()));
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

/// A `<rootId>/<path>` (percent-encoded) from a query value, resolved to a file; `-` is none.
fn source_param(roots: &Roots, value: Option<&str>) -> Result<Option<PathBuf>, HttpError> {
    let Some(value) = value.filter(|v| !v.is_empty() && *v != "-") else { return Ok(None) };
    mounted_file(roots, value).map(Some)
}

/// `srgb=1`, `flip=1`, `ch=ng|bn|mr|mt|wa`, `nm=1` (a normal map, cooked to BC5), `nl=1` (a normal
/// map whose length the renderer reads, kept in BC7 at its best preset),
/// and the compositing the RTX export asks for: `bump=<source>&bs=<strength>` (a bump map blended
/// onto a normal map), `alpha=<source>` (cutout map; `aa=1`: its alpha channel, not its green),
/// `metal=<source>` (a metal mask whose grey goes in `mr`'s blue),
/// `mk=<base 1|0>|<color source>|<weight source>|<weight>|<r,g,b tint>|<r,g,b factor>` (PBRSkin
/// makeup; sources as `<rootId>/<path>`, percent-encoded within the percent-encoded value), and
/// `ir=<r,g,b | ->|<strength>|<eye|iris>|<cx,cy,r>[;...]|<r,g,b | ->` (an eye map's iris recoloured
/// and sclera tinted, colours linear; `IrisRecolour::parse`), and `ly=<layer>[;<layer>...]` (a
/// layered image's upper layers, laid over the source; `Layer::parse`; percent-encoded as a whole),
/// `mul=<source>[;<source>...]` (maps whose grey multiplies the colour: a lobe's weight map times
/// its reflectivity map; percent-encoded as a whole),
/// and `rc=<r,g,b>|<strength>[|<reference source>]` (the whole image moved to a colour, linear;
/// `Recolour::parse`; a skin tone names the map whose mean it moves from).
fn cook_options(roots: &Roots, query: &str) -> Result<CookOptions, HttpError> {
    let source = |value: Option<&str>| source_param(roots, value);
    let param = |name: &str| query.split('&').find_map(|kv| kv.strip_prefix(name)?.strip_prefix('='));
    let mut compose = Compose {
        alpha: source(param("alpha"))?,
        alpha_from_alpha: param("aa") == Some("1"),
        metal: source(param("metal"))?,
        ..Default::default()
    };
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
            color: source(Some(parts[1]))?,
            weight: source(Some(parts[2]))?,
            weight_factor: parts[3].parse().map_err(|e| (400, format!("mk: {e}")))?,
            tint: rgb(parts[4])?,
            factor: rgb(parts[5])?,
        });
    }
    if let Some(bump) = source(param("bump"))? {
        let strength = param("bs").unwrap_or("1").parse::<f32>().map_err(|e| (400, format!("bs: {e}")))?;
        compose.bump = Some(BumpLayer { path: bump, strength });
    }
    // a height map under a bump: its source and its range in UV units (figure's TextureRequest::displaceRel)
    if let Some(path) = source(param("disp"))? {
        let height = param("dh").unwrap_or("0").parse::<f32>().map_err(|e| (400, format!("dh: {e}")))?;
        if height > 0.0 {
            compose.displacement = Some(HeightLayer { path, height });
        }
    }
    if let Some(ly) = param("ly") {
        for layer in percent_decode_str(ly).decode_utf8_lossy().split(';') {
            compose.layers.extend(Layer::parse(layer, |s| source(Some(s)))?);
        }
    }
    if let Some(mul) = param("mul") {
        for m in percent_decode_str(mul).decode_utf8_lossy().split(';') {
            compose.multiply.extend(source(Some(m))?);
        }
    }
    if let Some(ir) = param("ir") {
        compose.iris = Some(IrisRecolour::parse(&percent_decode_str(ir).decode_utf8_lossy()).map_err(|e| (400, format!("ir: {e}")))?);
    }
    if let Some(rc) = param("rc") {
        let rc = percent_decode_str(rc).decode_utf8_lossy().into_owned();
        let (value, reference) = Recolour::split_reference(&rc);
        let mut recolour = Recolour::parse(value).map_err(|e| (400, format!("rc: {e}")))?;
        recolour.reference = source(reference)?;
        compose.recolour = Some(recolour);
    }
    let bump_height = param("bh").map(|v| v.parse::<f32>().map_err(|e| (400, format!("bh: {e}")))).transpose()?.filter(|h| *h > 0.0);
    Ok(CookOptions {
        srgb: param("srgb") == Some("1"),
        flip: param("flip") == Some("1"),
        channels: Channels::parse(param("ch")),
        compose,
        normal: param("nm") == Some("1"),
        normal_length: param("nl") == Some("1"),
        bump_height,
    })
}

/// Absolute path of the full cooked KTX2 for the same request, cooking it if needed. The RTX
/// renderer reads cached textures straight from disk, so the file is checked first (a damaged
/// one is cooked again).
pub fn cached_texture_path(roots: &Roots, cache: &TexCache, uri_path: &str, query: &str) -> Result<String, HttpError> {
    let file = mounted_file(roots, uri_path)?;
    let opts = cook_options(roots, query)?;
    let path = cache.cooked_checked(&file, &opts).map_err(|e| (422, e))?;
    let abs = dunce::canonicalize(&path).map_err(|e| (500, e.to_string()))?;
    Ok(abs.to_string_lossy().replace('\\', "/"))
}

/// The texture server's answer (status, body) to a request URL,
/// `/<token>/<rootId>/<path>?srgb=1&flip=1&path=1`: the cooked KTX2's absolute path, cooking it on
/// first request, for the renderer to read the file itself; with `&cached=1` at once, the path when
/// it is cooked, else 202 without cooking it. Errors carry an HTTP status: 422 when the source exists
/// but can't be cooked (format, corrupt file). The app's server (texserve.rs) and the scripts'
/// (examples/texserve.rs) both answer with this, so the two read a request alike.
pub fn texture_request(roots: &Roots, cache: &TexCache, token: &str, url: &str) -> (u16, Vec<u8>) {
    let (path, query) = url.split_once('?').unwrap_or((url, ""));
    let Some(rest) = path.strip_prefix('/').and_then(|p| p.strip_prefix(token)).and_then(|p| p.strip_prefix('/')) else {
        return (403, b"forbidden".to_vec());
    };
    // `path=1`: where the cooked file is, for the renderer to read it from disk; the only answer
    if !query.split('&').any(|kv| kv == "path=1") {
        return (400, b"only path=1 requests are served".to_vec());
    }
    // `cached=1`: only an entry cooked already, 202 when it isn't (nothing is cooked)
    if query.split('&').any(|kv| kv == "cached=1") {
        return match cached_texture_path_if_cooked(roots, cache, rest, query) {
            Ok(Some(path)) => (200, path.into_bytes()),
            Ok(None) => (202, b"not cooked".to_vec()),
            Err((status, msg)) => (status, msg.into_bytes()),
        };
    }
    match cached_texture_path(roots, cache, rest, query) {
        Ok(path) => (200, path.into_bytes()),
        Err((status, msg)) => (status, msg.into_bytes()),
    }
}

/// `cached_texture_path` without cooking: `None` when the file isn't cooked yet.
pub fn cached_texture_path_if_cooked(roots: &Roots, cache: &TexCache, uri_path: &str, query: &str) -> Result<Option<String>, HttpError> {
    let file = mounted_file(roots, uri_path)?;
    let opts = cook_options(roots, query)?;
    let Some(path) = cache.cached_checked(&file, &opts).map_err(|e| (422, e))? else { return Ok(None) };
    let abs = dunce::canonicalize(&path).map_err(|e| (500, e.to_string()))?;
    Ok(Some(abs.to_string_lossy().replace('\\', "/")))
}

/// The file `<rootId>/<path>` names, or with `s=<pixels>` in `query` and `thumbs` a copy of the
/// picture fitting that size; 304 when `if_none_match` is the file's current ETag.
fn serve(roots: &Roots, thumbs: Option<&Thumbs>, uri_path: &str, query: &str, if_none_match: Option<&str>) -> Response<Vec<u8>> {
    let decoded = percent_decode_str(uri_path.trim_start_matches('/')).decode_utf8_lossy().replace('\\', "/");
    let (id, rel) = decoded.split_once('/').unwrap_or((decoded.as_str(), ""));
    let Some(mut file) = roots.resolve(id, rel) else {
        return error(StatusCode::FORBIDDEN, "path outside mounted roots");
    };
    let size = query.split('&').find_map(|kv| kv.strip_prefix("s=")).and_then(|v| v.parse::<u32>().ok()).filter(|s| *s > 0);
    if let (Some(size), Some(thumbs)) = (size, thumbs) {
        match thumbs.thumbnail(&file, size) {
            Ok(small) => file = small,
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => return error(StatusCode::NOT_FOUND, "not found"),
            // a picture that can't be resized goes out whole
            Err(_) => {}
        }
    }
    let Ok(meta) = std::fs::metadata(&file) else { return error(StatusCode::NOT_FOUND, "not found") };
    let etag = etag_of(&meta);
    if if_none_match.is_some_and(|v| v.split(',').any(|t| t.trim() == etag)) {
        return Response::builder()
            .status(StatusCode::NOT_MODIFIED)
            .header(header::ETAG, &etag)
            .header(header::ACCESS_CONTROL_ALLOW_ORIGIN, "*")
            .header(header::CACHE_CONTROL, "no-cache")
            .body(Vec::new())
            .unwrap_or_else(|_| error(StatusCode::INTERNAL_SERVER_ERROR, "response"));
    }
    match std::fs::read(&file) {
        Ok(bytes) => {
            let mime = mime_guess::from_path(&file).first_or_octet_stream();
            Response::builder()
                .status(StatusCode::OK)
                .header(header::CONTENT_TYPE, mime.essence_str())
                .header(header::CONTENT_LENGTH, bytes.len())
                .header(header::ETAG, &etag)
                .header(header::ACCESS_CONTROL_ALLOW_ORIGIN, "*")
                .header(header::CACHE_CONTROL, "no-cache")
                .body(bytes)
                .unwrap_or_else(|_| error(StatusCode::INTERNAL_SERVER_ERROR, "response"))
        }
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => error(StatusCode::NOT_FOUND, "not found"),
        Err(e) => error(StatusCode::INTERNAL_SERVER_ERROR, &e.to_string()),
    }
}

/// `"<size>-<modified, in seconds>"`: changes whenever the file is written.
fn etag_of(meta: &std::fs::Metadata) -> String {
    let mtime = meta.modified().ok().and_then(|t| t.duration_since(std::time::UNIX_EPOCH).ok()).map_or(0, |d| d.as_secs());
    format!("\"{}-{mtime}\"", meta.len())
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
        let res = serve(&roots, None, &format!("/{id}/sub%20dir/a%20b.txt"), "", None);
        assert_eq!(res.status(), StatusCode::OK);
        assert_eq!(res.body(), b"hi");
        assert_eq!(serve(&roots, None, &format!("/{id}/missing.txt"), "", None).status(), StatusCode::NOT_FOUND);
        assert_eq!(serve(&roots, None, &format!("/{id}/..%2F..%2Fx"), "", None).status(), StatusCode::FORBIDDEN);
    }

    #[test]
    fn an_unchanged_file_answers_304_and_a_picture_can_be_asked_for_small() {
        let roots = Roots::default();
        let dir = std::env::temp_dir().join(format!("fv protocol etag {}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(dir.join("a.txt"), b"one").unwrap();
        let id = roots.mount(&dir).unwrap();
        let first = serve(&roots, None, &format!("/{id}/a.txt"), "", None);
        let etag = first.headers().get(header::ETAG).unwrap().to_str().unwrap().to_string();
        assert!(etag.starts_with("\"3-"));
        let again = serve(&roots, None, &format!("/{id}/a.txt"), "", Some(&etag));
        assert_eq!(again.status(), StatusCode::NOT_MODIFIED);
        assert!(again.body().is_empty());
        // a changed file is sent again, with a new tag
        std::fs::write(dir.join("a.txt"), b"three").unwrap();
        let changed = serve(&roots, None, &format!("/{id}/a.txt"), "", Some(&etag));
        assert_eq!(changed.status(), StatusCode::OK);
        assert_ne!(changed.headers().get(header::ETAG).unwrap().to_str().unwrap(), etag);

        // a thumbnail: the picture resized, with its own tag; without a cache the picture itself
        image::RgbImage::from_fn(800, 400, |x, _| image::Rgb([x as u8, 0, 0])).save(dir.join("promo.jpg")).unwrap();
        let thumbs = Thumbs::new(dir.join("thumbs"));
        let small = serve(&roots, Some(&thumbs), &format!("/{id}/promo.jpg"), "s=200", None);
        assert_eq!(small.status(), StatusCode::OK);
        let img = image::load_from_memory(small.body()).unwrap();
        assert_eq!((img.width(), img.height()), (200, 100));
        let whole = serve(&roots, None, &format!("/{id}/promo.jpg"), "s=200", None);
        assert_eq!(image::load_from_memory(whole.body()).unwrap().width(), 800);
        assert_eq!(serve(&roots, Some(&thumbs), &format!("/{id}/none.jpg"), "s=200", None).status(), StatusCode::NOT_FOUND);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// `ir=` reaches the cook as an `IrisRecolour`, percent-decoded; a malformed one is a 400.
    #[test]
    fn cook_options_reads_iris() {
        use crate::texcache::IrisMask;
        let roots = Roots::default();
        let enc = |v: &str| percent_encoding::utf8_percent_encode(v, percent_encoding::NON_ALPHANUMERIC).to_string();
        let opts = cook_options(&roots, &format!("srgb=1&ir={}", enc("0.05,0.2,0.6|0.8|eye|0.249,0.249,0.108;0.749,0.249,0.108|1,0.95,0.9"))).unwrap();
        assert!(opts.srgb);
        let ir = opts.compose.iris.unwrap();
        assert_eq!(ir.color, Some([0.05, 0.2, 0.6]));
        assert_eq!((ir.strength, ir.mask), (0.8, IrisMask::Eye));
        assert_eq!(ir.discs, vec![[0.249, 0.249, 0.108], [0.749, 0.249, 0.108]]);
        assert_eq!(ir.sclera, Some([1.0, 0.95, 0.9]));
        let none = cook_options(&roots, &format!("ir={}", enc("-|1|iris|0.25,0.75,0.2|-"))).unwrap().compose.iris.unwrap();
        assert_eq!((none.color, none.mask, none.sclera), (None, IrisMask::Iris, None));
        assert!(cook_options(&roots, "srgb=1").unwrap().compose.iris.is_none());
        for bad in ["0,0,0|1|eye|0.25,0.25,0.1", "0,0,0|1|both|0.25,0.25,0.1|-", "0,0,0|1|eye|0.25,0.25,0.6|-"] {
            assert_eq!(cook_options(&roots, &format!("ir={}", enc(bad))).unwrap_err().0, 400, "{bad}");
        }
    }

    /// `nl=1` marks a normal map whose length the renderer reads; `nm=1` alone doesn't.
    #[test]
    fn cook_options_reads_a_normal_length() {
        let roots = Roots::default();
        let length = cook_options(&roots, "ch=bn&nl=1").unwrap();
        assert!(length.normal_length && !length.normal);
        let normal = cook_options(&roots, "nm=1").unwrap();
        assert!(normal.normal && !normal.normal_length);
    }

    /// `rc=` reaches the cook as a `Recolour`, percent-decoded; a malformed one is a 400.
    #[test]
    fn cook_options_reads_a_recolour() {
        let roots = Roots::default();
        let enc = |v: &str| percent_encoding::utf8_percent_encode(v, percent_encoding::NON_ALPHANUMERIC).to_string();
        let rc = cook_options(&roots, &format!("srgb=1&rc={}", enc("0.62,0.48,0.28|0.5"))).unwrap().compose.recolour.unwrap();
        assert_eq!((rc.color, rc.strength), ([0.62, 0.48, 0.28], 0.5));
        assert!(cook_options(&roots, "srgb=1").unwrap().compose.recolour.is_none());
        assert_eq!(cook_options(&roots, &format!("rc={}", enc("0.5,0.5|1"))).unwrap_err().0, 400);
        // a skin tone names its reference as a source, encoded within the encoded value
        let dir = std::env::temp_dir().join(format!("fv protocol tone {}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(dir.join("body d.png"), b"x").unwrap();
        let id = roots.mount(&dir).unwrap();
        let source = enc(&format!("{id}/body d.png"));
        let tone = cook_options(&roots, &format!("rc={}", enc(&format!("0.4,0.3,0.2|1|{source}")))).unwrap().compose.recolour.unwrap();
        assert_eq!(tone.reference.unwrap().file_name().unwrap(), "body d.png");
        assert_eq!(rc.reference, None);
        assert_eq!(cook_options(&roots, &format!("rc={}", enc(&format!("0.4,0.3,0.2|1|{}", enc(&format!("{id}/none.png")))))).unwrap_err().0, 404);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// `metal=` names the mask whose grey goes in `mr`'s blue; `mt` is the mask alone.
    #[test]
    fn cook_options_reads_a_metal_map() {
        let roots = Roots::default();
        let enc = |v: &str| percent_encoding::utf8_percent_encode(v, percent_encoding::NON_ALPHANUMERIC).to_string();
        let dir = std::env::temp_dir().join(format!("fv protocol metal {}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(dir.join("belt m.png"), b"x").unwrap();
        let id = roots.mount(&dir).unwrap();
        let opts = cook_options(&roots, &format!("ch=mr&metal={}", enc(&format!("{id}/belt m.png")))).unwrap();
        assert_eq!(opts.channels, Channels::RoughnessMetal);
        assert_eq!(opts.compose.metal.unwrap().file_name().unwrap(), "belt m.png");
        let alone = cook_options(&roots, "ch=mt").unwrap();
        assert_eq!((alone.channels, alone.compose.metal), (Channels::Metal, None));
        assert_eq!(cook_options(&roots, &format!("ch=mr&metal={}", enc(&format!("{id}/none.png")))).unwrap_err().0, 404);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// `mul=` names the maps multiplied in, each a source, the list percent-encoded as a whole.
    #[test]
    fn cook_options_reads_maps_to_multiply() {
        let roots = Roots::default();
        let enc = |v: &str| percent_encoding::utf8_percent_encode(v, percent_encoding::NON_ALPHANUMERIC).to_string();
        let dir = std::env::temp_dir().join(format!("fv protocol mul {}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(dir.join("head s.jpg"), b"x").unwrap();
        std::fs::write(dir.join("gloss.jpg"), b"x").unwrap();
        let id = roots.mount(&dir).unwrap();
        let list = format!("{};{}", enc(&format!("{id}/head s.jpg")), enc(&format!("{id}/gloss.jpg")));
        let opts = cook_options(&roots, &format!("ch=wa&mul={}", enc(&list))).unwrap();
        assert_eq!(opts.channels, Channels::Weight);
        let names: Vec<_> = opts.compose.multiply.iter().map(|p| p.file_name().unwrap().to_string_lossy().into_owned()).collect();
        assert_eq!(names, ["head s.jpg", "gloss.jpg"]);
        assert!(cook_options(&roots, "ch=wa").unwrap().compose.multiply.is_empty());
        assert_eq!(cook_options(&roots, &format!("mul={}", enc(&enc(&format!("{id}/none.jpg"))))).unwrap_err().0, 404);
        let _ = std::fs::remove_dir_all(&dir);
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
        assert_eq!(serve(&roots, None, &format!("/{id}/data/both.txt"), "", None).body(), b"a");
        assert_eq!(serve(&roots, None, &format!("/{id}/data/only_b.txt"), "", None).body(), b"b");
        assert_eq!(serve(&roots, None, &format!("/{id}/data/none.txt"), "", None).status(), StatusCode::NOT_FOUND);
        assert_eq!(serve(&roots, None, &format!("/{id}/../x"), "", None).status(), StatusCode::FORBIDDEN);
        assert!(roots.mount_all(&[base.join("missing")]).is_err());
    }

    /// The texture server's answers, as the app's and the scripts' servers give them.
    #[test]
    fn a_texture_request_answers_with_the_cooked_files_path() {
        let dir = std::env::temp_dir().join(format!("fv texture request {}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(dir.join("content/Tex")).unwrap();
        image::RgbImage::from_fn(64, 64, |x, y| image::Rgb([x as u8 * 4, y as u8 * 4, 0])).save(dir.join("content/Tex/a b.png")).unwrap();
        let roots = Roots::default();
        let id = roots.mount_all(&[dir.join("content")]).unwrap();
        let cache = TexCache::new(dir.join("cache"));
        let ask = |url: &str| {
            let (status, body) = texture_request(&roots, &cache, "tok", url);
            (status, String::from_utf8(body).unwrap())
        };
        assert_eq!(ask(&format!("/other/{id}/Tex/a%20b.png?path=1")).0, 403);
        assert_eq!(ask(&format!("/tok/{id}/Tex/a%20b.png?srgb=1")).0, 400);
        assert_eq!(ask(&format!("/tok/{id}/Tex/none.png?path=1")).0, 404);
        assert_eq!(ask(&format!("/tok/{id}/Tex/a%20b.png?path=1&cached=1")).0, 202);
        let (status, path) = ask(&format!("/tok/{id}/Tex/a%20b.png?srgb=1&path=1"));
        assert_eq!(status, 200, "{path}");
        assert!(path.ends_with(".ktx2") && !path.contains('\\') && std::path::Path::new(&path).is_file(), "{path}");
        // cooked once, it is found without cooking, and at the same path
        assert_eq!(ask(&format!("/tok/{id}/Tex/a%20b.png?srgb=1&path=1&cached=1")), (200, path));
        let _ = std::fs::remove_dir_all(&dir);
    }
}
