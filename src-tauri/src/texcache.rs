//! Compressed texture cache. A texture is decoded once, given a full mip chain and compressed to
//! BC7, and kept as a KTX2 file in the app's cache folder, each level zstd-compressed on disk
//! (about 38% of the BC7 size). Later loads read it straight into the GPU: no JPEG decode, no
//! mipmap generation, and a quarter of the memory of RGBA8.
//!
//! Entries are keyed by the source's path, size and modification time plus how it is sampled
//! (sRGB colour or linear data, and whether three.js flips it), so editing a texture re-cooks it.
//! The base level's sides are multiples of 32, which lets a reader drop up to three top levels
//! and keep a base whose sides are whole 4x4 blocks (the renderer does, for a texture held smaller).
//!
//! A cook can also compose: a cutout map into the alpha, PBRSkin makeup, a bump map onto a normal
//! map, and an eye map's iris recoloured (`recolour_iris`), the last as the C++ export does it.

use std::collections::{HashMap, HashSet};
use std::fs;
use std::io::{Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Condvar, Mutex};
use std::time::{SystemTime, UNIX_EPOCH};

use image::{imageops, ImageReader};
use rayon::prelude::*;

/// Bump when the cooked output changes, so old entries are cooked again.
/// 3: resized bases filtered as the mips are (linear light); colour maps averaged by alpha.
/// 4: normal maps compressed with BC7's best preset (`encode_bc7`).
/// (Levels zstd-compressed on disk needed no bump: entries cooked before read as they are. Nor did
/// BC5 for new normal-map cooks: a BC7 entry cooked before answers the same request as well.)
const COOKER_VERSION: u32 = 4;
/// WebGPU's default limit for 2D textures.
const MAX_SIZE: u32 = 8192;
/// Cooks running at once, in 4K textures: an 8K one counts as four. Decoding is single-threaded,
/// encoding spreads across cores; the limit bounds memory (a decoded 4K source plus its first two
/// mips as floats is about 144 MB, an 8K one four times that), so at most about 1.2 GB.
const MAX_COOKS: usize = 8;
pub const DEFAULT_CAP_BYTES: u64 = 20 * 1024 * 1024 * 1024;
/// A temporary file `write_entry` left this long ago is from a write that never finished (the
/// app was killed between writing and renaming it); a live write takes seconds.
const STALE_TMP: std::time::Duration = std::time::Duration::from_secs(10 * 60);

const VK_FORMAT_BC4_UNORM: u32 = 139;
const VK_FORMAT_BC5_UNORM: u32 = 141;
const VK_FORMAT_BC7_UNORM: u32 = 145;
const VK_FORMAT_BC7_SRGB: u32 = 146;

#[derive(Clone, Debug, Default)]
pub struct CookOptions {
    /// Colour data: mips are averaged in linear light and the GPU decodes sRGB on sampling.
    pub srgb: bool,
    /// Store rows bottom-up, the way three.js uploads textures with `flip` (compressed data can't
    /// be flipped on upload).
    pub flip: bool,
    pub channels: Channels,
    /// Compositing with other images, done before the channel conversion: the RTX export's
    /// two-source textures, which glTF has one slot for.
    pub compose: Compose,
    /// A normal map (the `nm=1` query), cooked to BC5. The RTX export's normal map variants
    /// (`FlipGreen`, `BumpNormal`) are normal maps without it.
    pub normal: bool,
    /// A normal map whose length the renderer reads (the `nl=1` query): a mip's averaged normals are
    /// short where they vary, which the procedural droplets take for roughness (Toksvig). BC5 keeps
    /// only X and Y, so these stay BC7, at its best preset.
    pub normal_length: bool,
    /// A height map's full range in UV units (the `bh` query), for `BumpNormal` and the bump layer:
    /// a texel's slope is its height step over its width in UV, the same bump at any resolution.
    /// `None`: `BUMP_NORMAL_SLOPE` per texel.
    pub bump_height: Option<f32>,
}

impl CookOptions {
    /// Whether the result holds normals, which BC7's fast presets bend visibly (see `encode_bc7`).
    fn is_normal_map(&self) -> bool {
        self.normal || self.compose.bump.is_some() || matches!(self.channels, Channels::FlipGreen | Channels::BumpNormal)
    }

    /// Whether it cooks to BC5: X and Y, and Z rebuilt where it is sampled (the renderer's
    /// `decodeTangentSpaceNormal`). Closer to the source normals than BC7's best preset (2.1° mean
    /// against 2.8° on a pore map) and many times quicker to encode.
    fn two_channel(&self) -> bool {
        self.is_normal_map() && !self.normal_length
    }
}

/// An upper layer of a DAZ layered image (`lay_over`).
#[derive(Clone, Debug, PartialEq)]
pub struct Layer {
    /// `None`: a flat `color`.
    pub path: Option<PathBuf>,
    /// "multiply", "overlay", "screen", "hard_light" or "color_burn"; anything else lies over.
    pub blend: String,
    /// How much of it shows, 0 to 1.
    pub opacity: f32,
    /// An image whose grey weighs it; past its edge nothing of the layer shows.
    pub mask: Option<PathBuf>,
    pub color: [f32; 3],
    /// The width of the image it was made for, when it may go over a map of another size: it is
    /// scaled by that share. 0: at its own size.
    pub canvas: u32,
}

impl Layer {
    pub fn file(path: PathBuf) -> Self {
        Self { path: Some(path), blend: String::new(), opacity: 1.0, mask: None, color: [1.0; 3], canvas: 0 }
    }

    /// One layer of `ly=`: its source, or `<source>^<blend>^<opacity>^<mask source>^<r,g,b>^<canvas>`
    /// (no source: a flat colour). None for an empty one. `source` finds a file from its source text.
    pub fn parse(value: &str, source: impl Fn(&str) -> Result<Option<PathBuf>, (u16, String)>) -> Result<Option<Self>, (u16, String)> {
        let fields: Vec<&str> = value.split('^').collect();
        if fields.len() == 1 {
            return Ok(source(value)?.map(Self::file));
        }
        let [file, blend, opacity, mask, color, canvas] = fields[..] else {
            return Err((400, "ly: a layer has 1 or 6 fields".into()));
        };
        let rgb: Vec<f32> = color.split(',').map(|x| x.parse::<f32>()).collect::<Result<_, _>>().map_err(|e| (400, format!("ly: {e}")))?;
        let color: [f32; 3] = rgb.try_into().map_err(|_| (400, "ly: a colour has 3 numbers".to_string()))?;
        Ok(Some(Self {
            path: source(file)?,
            blend: blend.to_string(),
            opacity: opacity.parse().map_err(|e| (400, format!("ly: {e}")))?,
            mask: source(mask)?,
            color,
            canvas: canvas.parse().map_err(|e| (400, format!("ly: {e}")))?,
        }))
    }

    /// A file laid over by its own alpha: all a layer said before opacities, and its key still.
    fn is_plain(&self) -> bool {
        self.path.is_some() && self.blend.is_empty() && self.opacity == 1.0 && self.mask.is_none() && self.canvas == 0
    }
}

/// A colour's alpha from another image, and PBRSkin makeup laid over it. Paths are resolved
/// source files; `None` for a map the material lacks.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Compose {
    /// Cutout map whose green channel becomes the alpha (three.js samples alpha maps' green).
    pub alpha: Option<PathBuf>,
    /// The cutout is the map's own alpha channel instead (DAZ's texture instance grayscale_mode
    /// "alpha": a logo whose RGB is white where its alpha cuts the panel away).
    pub alpha_from_alpha: bool,
    /// A metal mask whose grey (the mean of R, G, B, read as data) becomes `RoughnessMetal`'s blue:
    /// Iray's metal is Metallic Weight times this map.
    pub metal: Option<PathBuf>,
    pub makeup: Option<Makeup>,
    /// A bump map blended onto a normal map by reoriented normal mapping.
    pub bump: Option<BumpLayer>,
    /// A second height map under a `BumpNormal`'s source, summed with it before the slopes are taken:
    /// DAZ's Displacement Strength map under a bump map.
    pub displacement: Option<HeightLayer>,
    /// The iris recoloured (and on Genesis 9 the sclera tinted), before the makeup.
    pub iris: Option<IrisRecolour>,
    /// The whole image moved to another colour: a hair's after the makeup and the cutout, a skin
    /// tone (one with a reference) before the makeup, so a lipstick keeps its colour.
    pub recolour: Option<Recolour>,
    /// A DAZ layered image's upper layers, laid over the source in order (Genesis 9's default
    /// eyes: the iris over the sclera), before anything else.
    pub layers: Vec<Layer>,
    /// Maps whose grey (`grey`: DAZ's grayscale_mode "average") multiplies the colour channels,
    /// right after the layers: a lobe's weight map times its reflectivity map, each DAZ texture
    /// instance being its value times its map.
    pub multiply: Vec<PathBuf>,
}

/// The `rc=` query: the whole image's mean colour moved to `color` (linear) by `strength`, its
/// detail kept (`recolour`; figure/materials/texture_request.hpp RecolorRequest). With a
/// `reference` (a skin tone), that image's mean instead, and all of the image's own variation kept
/// (`tone`): every image toned against one reference moves by the same shift.
#[derive(Clone, Debug, PartialEq)]
pub struct Recolour {
    pub color: [f32; 3],
    pub strength: f32,
    pub reference: Option<PathBuf>,
}

impl Recolour {
    /// `<r,g,b>|<strength>`, already percent-decoded, with no reference (the query's third field,
    /// a source, is the server's to resolve: `split_reference`). Colour and strength are clamped to 0..1.
    pub fn parse(v: &str) -> Result<Self, String> {
        let (c, s) = v.split_once('|').ok_or_else(|| format!("{v:?}: expected <r,g,b>|<strength>"))?;
        let color: Vec<f32> = c.split(',').map(|x| x.trim().parse::<f32>().map_err(|e| format!("{x:?}: {e}"))).collect::<Result<_, _>>()?;
        let strength: f32 = s.trim().parse().map_err(|e| format!("{s:?}: {e}"))?;
        if color.len() != 3 {
            return Err(format!("{c:?}: expected 3 numbers"));
        }
        if let Some(bad) = color.iter().chain([&strength]).find(|x| !x.is_finite()) {
            return Err(format!("{bad} isn't finite"));
        }
        Ok(Self { color: [0, 1, 2].map(|i| color[i].clamp(0.0, 1.0)), strength: strength.clamp(0.0, 1.0), reference: None })
    }

    /// An `rc=` value split into what `parse` reads and the reference's source, when it has one:
    /// `<r,g,b>|<strength>|<source>`.
    pub fn split_reference(v: &str) -> (&str, Option<&str>) {
        match v.match_indices('|').nth(1) {
            Some((at, _)) => (&v[..at], Some(&v[at + 1..])),
            None => (v, None),
        }
    }
}

/// Which part of the image an iris recolour changes.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum IrisMask {
    /// Genesis 9 'Eye Left'/'Eye Right': iris and sclera share the map, so only a soft disc fitted
    /// to each limbus changes, and the sclera colour multiplies the rest.
    Eye,
    /// Genesis 8 'Irises': the map shows only on iris geometry, so all of it changes; the discs
    /// (the surface's UV islands) only bound the statistics, and aren't fitted.
    Iris,
}

/// The `ir=` query: the iris's mean colour moved to `color` (linear) by `strength`, keeping its
/// detail, and the sclera multiplied by `sclera` (linear) outside the iris. Discs are (cx, cy, r)
/// in UV-like fractions of the image, file orientation (x right, y down): x a fraction of the
/// width, y of the height, and r a distance in those fractions (texel centres at (x + 0.5) / w,
/// (y + 0.5) / h). On a non-square map a disc is therefore an ellipse in texels, as it is a circle
/// in UV space; a port (the GLB export's) must measure the same way to match.
#[derive(Clone, Debug, PartialEq)]
pub struct IrisRecolour {
    pub color: Option<[f32; 3]>,
    pub strength: f32,
    pub mask: IrisMask,
    pub discs: Vec<[f32; 3]>,
    pub sclera: Option<[f32; 3]>,
}

impl IrisRecolour {
    /// `<r,g,b | ->|<strength>|<eye|iris>|<cx,cy,r>[;<cx,cy,r>...]|<r,g,b | ->`, already
    /// percent-decoded. Strength is clamped to 0..1; one to four discs, r in (0, 0.5].
    pub fn parse(v: &str) -> Result<Self, String> {
        let parts: Vec<&str> = v.split('|').collect();
        if parts.len() != 5 {
            return Err(format!("expected 5 fields, got {}", parts.len()));
        }
        let nums = |s: &str, n: usize| -> Result<Vec<f32>, String> {
            let v: Vec<f32> = s.split(',').map(|x| x.trim().parse::<f32>().map_err(|e| format!("{x:?}: {e}"))).collect::<Result<_, _>>()?;
            if v.len() != n {
                return Err(format!("{s:?}: expected {n} numbers"));
            }
            if let Some(bad) = v.iter().find(|x| !x.is_finite()) {
                return Err(format!("{s:?}: {bad} isn't finite"));
            }
            Ok(v)
        };
        let rgb = |s: &str| -> Result<Option<[f32; 3]>, String> {
            if s == "-" {
                return Ok(None);
            }
            let v = nums(s, 3)?;
            if v.iter().any(|x| *x < 0.0) {
                return Err(format!("{s:?}: a colour can't be negative"));
            }
            Ok(Some([v[0], v[1], v[2]]))
        };
        let strength = nums(parts[1], 1)?[0].clamp(0.0, 1.0);
        let mask = match parts[2] {
            "eye" => IrisMask::Eye,
            "iris" => IrisMask::Iris,
            m => return Err(format!("mode {m:?}: expected eye or iris")),
        };
        let discs = parts[3]
            .split(';')
            .map(|d| {
                let v = nums(d, 3)?;
                if !(v[2] > 0.0 && v[2] <= 0.5) {
                    return Err(format!("{d:?}: r must be in (0, 0.5]"));
                }
                Ok([v[0], v[1], v[2]])
            })
            .collect::<Result<Vec<_>, String>>()?;
        if discs.len() > IRIS_MAX_DISCS {
            return Err(format!("{} discs, at most {IRIS_MAX_DISCS}", discs.len()));
        }
        Ok(Self { color: rgb(parts[0])?, strength, mask, discs, sclera: rgb(parts[4])? })
    }
}

/// A height map turned into a normal and blended over the cooked normal map. `strength` scales
/// the bump normal's x and y before the blend, and is part of the cook key.
#[derive(Clone, Debug, PartialEq)]
pub struct BumpLayer {
    pub path: PathBuf,
    pub strength: f32,
}

/// A height map summed into another (`Compose::displacement`): `height` is its full range in UV
/// units, as `CookOptions::bump_height` is the source's. Part of the cook key.
#[derive(Clone, Debug, PartialEq)]
pub struct HeightLayer {
    pub path: PathBuf,
    pub height: f32,
}

/// Makeup blended over the base colour in linear light: base x `factor` towards the makeup
/// colour map x `tint` by `weight` x the weight map's red. The base colour is the cooked image
/// itself when `base_is_source`, else the flat colour `factor` (a material with makeup maps but
/// no base map).
#[derive(Clone, Debug, PartialEq)]
pub struct Makeup {
    pub base_is_source: bool,
    pub factor: [f32; 3],
    pub color: Option<PathBuf>,
    pub tint: [f32; 3],
    pub weight: Option<PathBuf>,
    pub weight_factor: f32,
}

/// What the channels hold, for the RTX renderer's glTF conventions where they differ from what
/// three.js samples. Converting here, once, saves the export decoding and re-encoding the image.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Channels {
    #[default]
    AsIs,
    /// Green inverted: a normal map in the convention glTF uses for meshes without tangents.
    FlipGreen,
    /// glTF metallic-roughness from a roughness map: roughness in green, and in blue full
    /// metalness, or `Compose::metal`'s grey (the material's metalness factor scales it).
    RoughnessMetal,
    /// glTF metallic-roughness from a metal map alone: its grey in blue, green white (roughness is
    /// the material's factor).
    Metal,
    /// A tangent-space normal map derived from a bump (height) map, green already inverted as
    /// `FlipGreen` does: glTF has no bump maps, and DAZ skin keeps its pores in them.
    BumpNormal,
    /// A weight map's grey in all four channels, so glTF's specularTexture (alpha) and
    /// clearcoatTexture (red) read the same weight from one image.
    Weight,
}

impl Channels {
    /// The `ch=` query value: `ng`, `mr`, `mt`, `bn` or `wa`.
    pub fn parse(v: Option<&str>) -> Self {
        match v {
            Some("ng") => Self::FlipGreen,
            Some("mr") => Self::RoughnessMetal,
            Some("mt") => Self::Metal,
            Some("bn") => Self::BumpNormal,
            Some("wa") => Self::Weight,
            _ => Self::AsIs,
        }
    }
}

pub struct TexCache {
    dir: PathBuf,
    cap_bytes: AtomicU64,
    /// Bytes on disk; u64::MAX until the folder has been measured.
    total: AtomicU64,
    /// One lock per entry being cooked, so concurrent requests for it cook it once.
    cooking: Mutex<HashMap<String, Arc<Mutex<()>>>>,
    slots: (Mutex<usize>, Condvar),
    /// What this session has handed out: eviction leaves it.
    resident: Mutex<HashSet<PathBuf>>,
}

impl TexCache {
    pub fn new(dir: PathBuf) -> Self {
        let cache = Self {
            dir,
            cap_bytes: AtomicU64::new(DEFAULT_CAP_BYTES),
            total: AtomicU64::new(u64::MAX),
            cooking: Mutex::new(HashMap::new()),
            slots: (Mutex::new(0), Condvar::new()),
            resident: Mutex::new(HashSet::new()),
        };
        cache.sweep_tmp(STALE_TMP);
        cache
    }

    /// Deletes what interrupted writes left behind (`write_entry`'s `<entry>.tmp<pid>`), which
    /// nothing else counts, evicts or clears. Only files older than `age`: another instance of
    /// the app may be writing into the same folder right now.
    fn sweep_tmp(&self, age: std::time::Duration) {
        let Ok(dir) = fs::read_dir(&self.dir) else { return };
        let now = SystemTime::now();
        for e in dir.filter_map(|e| e.ok()) {
            let path = e.path();
            let is_tmp = path.extension().and_then(|x| x.to_str()).and_then(|x| x.strip_prefix("tmp")).is_some_and(|pid| !pid.is_empty() && pid.bytes().all(|b| b.is_ascii_digit()));
            if !is_tmp {
                continue;
            }
            let old = e.metadata().and_then(|m| m.modified()).ok().and_then(|t| now.duration_since(t).ok()).is_some_and(|d| d >= age);
            if old {
                let _ = fs::remove_file(&path);
            }
        }
    }

    pub fn dir(&self) -> &Path {
        &self.dir
    }

    pub fn set_cap(&self, bytes: u64) {
        self.cap_bytes.store(bytes, Ordering::Relaxed);
    }

    /// Evicts down under the cap now, when the cache is over it (a lowered cap); otherwise the
    /// next write would. Lists the folder, so off the UI thread.
    pub fn trim(&self) {
        if self.measured_total() > self.cap_bytes.load(Ordering::Relaxed) {
            self.evict();
        }
    }

    /// Path of the cooked file for `src`, cooking it if it isn't cached, for a reader that takes
    /// the file itself (the RTX renderer). Its header and level index are checked first, so a
    /// damaged entry is cooked again rather than failing there.
    pub fn cooked_checked(&self, src: &Path, opts: &CookOptions) -> Result<PathBuf, String> {
        self.read_checked(src, opts, |path| read_index(path).map(|_| path.to_path_buf()))
    }

    /// Path of the cooked file for `src` if it is cached and readable; never cooks.
    pub fn cached_checked(&self, src: &Path, opts: &CookOptions) -> Result<Option<PathBuf>, String> {
        let meta = fs::metadata(src).map_err(|e| format!("{}: {e}", src.display()))?;
        let path = self.dir.join(format!("{}.ktx2", entry_key(src, &meta, opts)?));
        let found = touch(&path) && read_index(&path).is_ok();
        if found {
            self.handed_out(&path);
        }
        Ok(found.then_some(path))
    }

    /// `read` of the cooked file for `src`. A damaged entry (the machine stopped before the file
    /// reached the disk) fails `read`'s checks: it is deleted and cooked again, once.
    fn read_checked<T>(&self, src: &Path, opts: &CookOptions, read: impl Fn(&Path) -> Result<T, String>) -> Result<T, String> {
        let path = self.cooked(src, opts)?;
        match read(&path) {
            Ok(out) => Ok(out),
            Err(e) => {
                eprintln!("[texcache] {}: {e}; cooking it again", path.display());
                self.forget(&path);
                read(&self.cooked(src, opts)?)
            }
        }
    }

    /// Deletes one entry.
    fn forget(&self, path: &Path) {
        let size = fs::metadata(path).map_or(0, |m| m.len());
        if fs::remove_file(path).is_ok() {
            let total = self.measured_total().saturating_sub(size);
            self.total.store(total, Ordering::Relaxed);
        }
    }

    /// Path of the cooked file for `src`, cooking it if it isn't cached.
    pub fn cooked(&self, src: &Path, opts: &CookOptions) -> Result<PathBuf, String> {
        let meta = fs::metadata(src).map_err(|e| format!("{}: {e}", src.display()))?;
        let key = entry_key(src, &meta, opts)?;
        let path = self.dir.join(format!("{key}.ktx2"));
        self.handed_out(&path);
        if touch(&path) {
            return Ok(path);
        }
        let lock = {
            let mut map = self.cooking.lock().map_err(|e| e.to_string())?;
            map.entry(key.clone()).or_insert_with(|| Arc::new(Mutex::new(()))).clone()
        };
        // (a failed cook, or a lock a panicking cook left poisoned, still takes its entry out of the map)
        let result = (|| {
            let _guard = lock.lock().unwrap_or_else(|poisoned| poisoned.into_inner());
            // another request may have cooked it while this one waited
            if path.exists() {
                Ok(())
            } else {
                let _slot = self.slot(cook_weight(src));
                self.write_entry(&path, &cook(src, opts)?)
            }
        })();
        if let Ok(mut map) = self.cooking.lock() {
            map.remove(&key);
        }
        result.map(|_| path)
    }

    /// A file a running renderer may read again, for a texture that comes back up to size.
    fn handed_out(&self, path: &Path) {
        if let Ok(mut set) = self.resident.lock() {
            set.insert(path.to_path_buf());
        }
    }

    fn write_entry(&self, path: &Path, bytes: &[u8]) -> Result<(), String> {
        fs::create_dir_all(&self.dir).map_err(|e| e.to_string())?;
        let tmp = path.with_extension(format!("tmp{}", std::process::id()));
        let mut f = fs::File::create(&tmp).map_err(|e| e.to_string())?;
        f.write_all(bytes).map_err(|e| e.to_string())?;
        // on the disk before it has the name: a machine stopping right after would otherwise leave an
        // entry of the right length with nothing in its levels, which the checks don't read
        f.sync_all().map_err(|e| e.to_string())?;
        drop(f);
        if let Err(e) = fs::rename(&tmp, path) {
            let _ = fs::remove_file(&tmp);
            // another process (an app, the harness) cooked the same key first and the renderer has it
            // open, so it can't be replaced: that one is this one, and it is there
            if read_index(path).is_ok() {
                return Ok(());
            }
            return Err(e.to_string());
        }
        let total = self.measured_total().saturating_add(bytes.len() as u64);
        self.total.store(total, Ordering::Relaxed);
        if total > self.cap_bytes.load(Ordering::Relaxed) {
            self.evict();
        }
        Ok(())
    }

    /// Waits until `weight` cook slots are free (one alone always fits); they free when the guard drops.
    fn slot(&self, weight: usize) -> SlotGuard<'_> {
        let (lock, cv) = &self.slots;
        let mut n = lock.lock().unwrap_or_else(|e| e.into_inner());
        while *n > 0 && *n + weight > MAX_COOKS {
            n = cv.wait(n).unwrap_or_else(|e| e.into_inner());
        }
        *n += weight;
        SlotGuard(&self.slots, weight)
    }

    /// Entries and bytes on disk.
    pub fn usage(&self) -> (usize, u64) {
        let entries = self.entries();
        let bytes = entries.iter().map(|e| e.1).sum();
        self.total.store(bytes, Ordering::Relaxed);
        (entries.len(), bytes)
    }

    /// Deletes every entry. One the renderer has open can't be deleted on Windows: the rest still
    /// go, and the error says how many stayed.
    pub fn clear(&self) -> Result<(), String> {
        let mut kept = 0;
        let mut first = None;
        for (path, _, _) in self.entries() {
            if let Err(e) = fs::remove_file(&path) {
                kept += 1;
                first.get_or_insert(e);
            }
        }
        // and the leftovers of interrupted writes, but not a write in flight
        self.sweep_tmp(STALE_TMP);
        // what stayed is measured again when next asked
        self.total.store(if kept == 0 { 0 } else { u64::MAX }, Ordering::Relaxed);
        match first {
            None => Ok(()),
            Some(e) => Err(format!("{kept} {} in use stayed, the rest are cleared ({e})", if kept == 1 { "file" } else { "files" })),
        }
    }

    fn measured_total(&self) -> u64 {
        match self.total.load(Ordering::Relaxed) {
            u64::MAX => self.usage().1,
            t => t,
        }
    }

    /// Deletes the least recently used entries until the cache is under 90% of its cap, leaving what this
    /// session has handed out: a scene that is larger than the cap stays over it until the app next starts.
    fn evict(&self) {
        let mut entries = self.entries();
        entries.sort_by_key(|e| e.2);
        let target = self.cap_bytes.load(Ordering::Relaxed) / 10 * 9;
        let mut total: u64 = entries.iter().map(|e| e.1).sum();
        for (path, size, _) in entries {
            if total <= target {
                break;
            }
            // asked for at each file, not once: a request that found an old entry while this ran has
            // handed it out, and the renderer is about to read it
            if self.resident.lock().is_ok_and(|set| set.contains(&path)) {
                continue;
            }
            if fs::remove_file(&path).is_ok() {
                total -= size;
            }
        }
        self.total.store(total, Ordering::Relaxed);
    }

    /// (path, size, last used) of every cooked file.
    fn entries(&self) -> Vec<(PathBuf, u64, SystemTime)> {
        let Ok(dir) = fs::read_dir(&self.dir) else { return Vec::new() };
        dir.filter_map(|e| e.ok())
            .filter(|e| e.path().extension().is_some_and(|x| x == "ktx2"))
            .filter_map(|e| {
                let m = e.metadata().ok()?;
                // last used is the access time `touch` sets; mtime where the platform has none
                Some((e.path(), m.len(), m.accessed().or_else(|_| m.modified()).unwrap_or(UNIX_EPOCH)))
            })
            .collect()
    }
}

struct SlotGuard<'a>(&'a (Mutex<usize>, Condvar), usize);

impl Drop for SlotGuard<'_> {
    fn drop(&mut self) {
        let (lock, cv) = self.0;
        let mut n = lock.lock().unwrap_or_else(|e| e.into_inner());
        *n -= self.1;
        // waiters need different amounts: each looks again
        cv.notify_all();
    }
}

/// Cook slots a source takes: its pixels in 4K textures, from the file's header (1 when unknown).
fn cook_weight(src: &Path) -> usize {
    let size = if crate::dds::is_dds(src) { crate::dds::dimensions(src).ok_or(()) } else { image::image_dimensions(src).map_err(|_| ()) };
    size.map_or(1, |(w, h)| ((w as u64 * h as u64).div_ceil(4096 * 4096) as usize).clamp(1, MAX_COOKS))
}

/// Marks an entry as used (eviction goes by access time). False if it doesn't exist. The
/// modification time is left alone: an entry is written once, and the RTX renderer keeps a GPU
/// image across scene loads only while the file's path, size and mtime are unchanged.
fn touch(path: &Path) -> bool {
    match fs::OpenOptions::new().append(true).open(path) {
        Ok(f) => {
            let _ = f.set_times(fs::FileTimes::new().set_accessed(SystemTime::now()));
            true
        }
        Err(_) => false,
    }
}

/// FNV-1a's 64-bit offset basis, the `h` a plain FNV-1a-64 starts from.
pub(crate) const FNV_OFFSET: u64 = 0xcbf29ce484222325;

/// FNV-1a: stable across builds, unlike std's hasher.
pub(crate) fn fnv1a(bytes: &[u8], mut h: u64) -> u64 {
    for b in bytes {
        h ^= *b as u64;
        h = h.wrapping_mul(0x100000001b3);
    }
    h
}

/// A source file's identity for a cache key: its path, size and modification time.
fn file_desc(path: &Path) -> Result<String, String> {
    let meta = fs::metadata(path).map_err(|e| format!("{}: {e}", path.display()))?;
    Ok(file_desc_of(path, &meta))
}

fn file_desc_of(path: &Path, meta: &fs::Metadata) -> String {
    let p = path.to_string_lossy().replace('\\', "/").to_lowercase();
    let mtime = meta.modified().ok().and_then(|t| t.duration_since(UNIX_EPOCH).ok()).map_or(0, |d| d.as_nanos());
    format!("{p}|{}|{mtime}", meta.len())
}

fn entry_key(src: &Path, meta: &fs::Metadata, opts: &CookOptions) -> Result<String, String> {
    let mut desc = format!("v{COOKER_VERSION}|{}|srgb{}|flip{}", file_desc_of(src, meta), opts.srgb as u8, opts.flip as u8);
    // only variants add to the key, so the plain entries cooked before it existed stay valid
    if opts.channels != Channels::AsIs {
        desc += &format!("|{:?}", opts.channels);
    }
    if opts.normal {
        desc += "|normal";
    }
    if opts.normal_length {
        // "unit": cooked from unit texels (unit_normal), unlike the entries made before
        desc += "|length unit";
    }
    if let Some(alpha) = &opts.compose.alpha {
        desc += &format!("|alpha:{}", file_desc(alpha)?);
        if opts.compose.alpha_from_alpha {
            desc += "|aa";
        }
    }
    if let Some(metal) = &opts.compose.metal {
        desc += &format!("|metal:{}", file_desc(metal)?);
    }
    if let Some(mk) = &opts.compose.makeup {
        let f = |p: &Option<PathBuf>| p.as_deref().map(file_desc).transpose().map(|d| d.unwrap_or_default());
        desc += &format!("|mk:{}:{:?}:{}:{:?}:{}:{}", mk.base_is_source as u8, mk.factor, f(&mk.color)?, mk.tint, f(&mk.weight)?, mk.weight_factor);
    }
    if let Some(bump) = &opts.compose.bump {
        desc += &format!("|bump:{}:{:.5}", file_desc(&bump.path)?, bump.strength);
    }
    if let Some(height) = opts.bump_height {
        desc += &format!("|bh:{height:.6}");
    }
    if let Some(d) = &opts.compose.displacement {
        desc += &format!("|disp:{}:{:.6}", file_desc(&d.path)?, d.height);
    }
    for layer in &opts.compose.layers {
        let file = layer.path.as_deref().map(file_desc).transpose()?.unwrap_or_default();
        desc += &format!("|ly:{file}");
        if !layer.is_plain() {
            let mask = layer.mask.as_deref().map(file_desc).transpose()?.unwrap_or_default();
            desc += &format!(":{}:{:.5}:{mask}:{:?}:{}", layer.blend, layer.opacity, layer.color, layer.canvas);
        }
    }
    for m in &opts.compose.multiply {
        desc += &format!("|mul:{}", file_desc(m)?);
    }
    if let Some(ir) = &opts.compose.iris {
        desc += &format!("|ir:{:?}:{:.4}:{:?}:{:?}:{:?}", ir.color, ir.strength, ir.mask, ir.discs, ir.sclera);
    }
    if let Some(rc) = &opts.compose.recolour {
        desc += &format!("|rc:{:?}:{:.4}", rc.color, rc.strength);
        if let Some(reference) = &rc.reference {
            desc += &format!(":{}", file_desc(reference)?);
        }
    }
    // two seeds: 128 bits, so collisions across a large library are not a concern
    Ok(format!("{:016x}{:016x}", fnv1a(desc.as_bytes(), 0xcbf29ce484222325), fnv1a(desc.as_bytes(), 0x84222325cbf29ce4)))
}

// ------------------------------------------------------------------ cooking

/// An image file decoded to RGBA8.
/// The most a source may take decoded. `image`'s default, 512 MiB, rejects an 8-bit 16K source
/// (768 MiB as RGB), though it's downscaled to 8K straight after; this admits a 16K one with 16-bit
/// channels (2 GiB as RGBA) and its decoder's working buffers. A source that size takes every cook
/// slot (`cook_weight`), so only one decodes at a time.
const MAX_DECODE_BYTES: u64 = 3 << 30;

fn decode(path: &Path) -> Result<image::RgbaImage, String> {
    // a game texture (a Skyrim outfit's), which `image` doesn't read
    if crate::dds::is_dds(path) {
        return crate::dds::decode_file(path);
    }
    let mut reader = ImageReader::open(path).map_err(|e| format!("{}: {e}", path.display()))?.with_guessed_format().map_err(|e| e.to_string())?;
    let mut limits = image::Limits::default();
    limits.max_alloc = Some(MAX_DECODE_BYTES);
    reader.limits(limits);
    Ok(reader
        .decode()
        .map_err(|e| format!("{}: {e}", path.display()))?
        .into_rgba8())
}

/// An image file of data (a cutout map) at `w` x `h`, resized when it isn't that size.
fn decode_at(path: &Path, w: u32, h: u32) -> Result<image::RgbaImage, String> {
    let img = decode(path)?;
    Ok(if img.dimensions() == (w, h) { img } else { resize(&img, w, h, false) })
}

/// A mask's grey: the mean of R, G and B, rounded (DAZ's grayscale_mode "average", which the
/// presets that set a metal map name). figure/gltf/export_glb.cpp reads it the same way.
fn grey(p: [u8; 4]) -> u8 {
    ((p[0] as u32 + p[1] as u32 + p[2] as u32 + 1) / 3) as u8
}

/// A layer's blend of what is under it and its own value, 0 to 1. figure/gltf/export_glb.cpp has
/// the same.
fn blend_layer(blend: &str, under: f32, top: f32) -> f32 {
    match blend {
        "multiply" => under * top,
        "screen" => 1.0 - (1.0 - under) * (1.0 - top),
        "overlay" if under < 0.5 => 2.0 * under * top,
        "overlay" => 1.0 - 2.0 * (1.0 - under) * (1.0 - top),
        "hard_light" if top < 0.5 => 2.0 * under * top,
        "hard_light" => 1.0 - 2.0 * (1.0 - under) * (1.0 - top),
        "color_burn" if top <= 0.0 => 0.0,
        "color_burn" => 1.0 - ((1.0 - under) / top).min(1.0),
        _ => top,
    }
}

/// A layer over `base`, as DAZ composites a layered image's layers: each pixel moves from what is
/// under it toward the blend of the two, by the layer's alpha x its opacity x its mask's grey, in
/// the image's own values. At its own size from the top left, not stretched (Genesis 9's iris layer
/// is the top half of the sclera's square), unless it was made for another size than `base`.
/// figure/gltf/export_glb.cpp composeImage keeps the same.
fn lay_over(base: &mut image::RgbaImage, layer: &Layer, srgb: bool) -> Result<(), String> {
    let (base_w, base_h) = base.dimensions();
    let read = |path: &Path, srgb: bool| -> Result<image::RgbaImage, String> {
        let img = decode(path)?;
        Ok(if layer.canvas > 0 && layer.canvas != base_w {
            let scaled = |n: u32| ((n as u64 * base_w as u64 / layer.canvas as u64) as u32).max(1);
            resize(&img, scaled(img.width()), scaled(img.height()), srgb)
        } else {
            img
        })
    };
    let top = layer.path.as_deref().map(|p| read(p, srgb)).transpose()?;
    let mask = layer.mask.as_deref().map(|p| read(p, false)).transpose()?;
    let (w, h) = top.as_ref().or(mask.as_ref()).map_or((base_w, base_h), |i| i.dimensions());
    for y in 0..h.min(base_h) {
        for x in 0..w.min(base_w) {
            let mut m = layer.opacity;
            let mut tc = layer.color;
            if let Some(top) = &top {
                let t = top.get_pixel(x, y).0;
                m *= t[3] as f32 / 255.0;
                tc = [t[0] as f32 / 255.0, t[1] as f32 / 255.0, t[2] as f32 / 255.0];
            }
            if let Some(mask) = &mask {
                m *= if x < mask.width() && y < mask.height() { grey(mask.get_pixel(x, y).0) as f32 / 255.0 } else { 0.0 };
            }
            let b = base.get_pixel_mut(x, y);
            for c in 0..3 {
                let under = b.0[c] as f32 / 255.0;
                let v = under + (blend_layer(&layer.blend, under, tc[c]) - under) * m;
                b.0[c] = (v.clamp(0.0, 1.0) * 255.0).round() as u8;
            }
            b.0[3] = ((m + b.0[3] as f32 / 255.0 * (1.0 - m)) * 255.0).round() as u8;
        }
    }
    Ok(())
}

/// Decodes, resizes, composes, builds mips and BC7-encodes `src` into a KTX2 file.
pub fn cook(src: &Path, opts: &CookOptions) -> Result<Vec<u8>, String> {
    let mut rgba = decode(src)?;
    // at the source's size, where the layers' own sizes place them
    for layer in &opts.compose.layers {
        lay_over(&mut rgba, layer, opts.srgb)?;
    }
    let (w, h) = base_size(rgba.width(), rgba.height());
    if (w, h) != rgba.dimensions() {
        rgba = resize(&rgba, w, h, opts.srgb);
    }
    // data maps multiplied in, before anything is laid over them
    for m in &opts.compose.multiply {
        let q = decode_at(m, w, h)?;
        for (p, q) in rgba.pixels_mut().zip(q.pixels()) {
            let g = grey(q.0) as u32;
            for c in 0..3 {
                p.0[c] = ((p.0[c] as u32 * g + 127) / 255) as u8;
            }
        }
    }
    // at base size and in file orientation, as the discs are given; the C++ export's
    // composeImage keeps the same order (iris, makeup, alpha)
    if let Some(ir) = &opts.compose.iris {
        rgba = recolour_iris(&rgba, ir, opts.srgb).0;
    }
    // a skin tone under the makeup: a lipstick isn't moved with the skin
    if let Some(rc) = opts.compose.recolour.as_ref().filter(|rc| rc.reference.is_some()) {
        rgba = tone(&rgba, rc, opts.srgb)?;
    }
    if let Some(mk) = &opts.compose.makeup {
        rgba = bake_makeup(&rgba, mk, opts.srgb)?;
    }
    if let Some(alpha) = &opts.compose.alpha {
        let a = decode_at(alpha, w, h)?;
        let from = if opts.compose.alpha_from_alpha { 3 } else { 1 };
        for (p, q) in rgba.pixels_mut().zip(a.pixels()) {
            p.0[3] = q.0[from];
        }
    }
    if let Some(metal) = &opts.compose.metal {
        let m = decode_at(metal, w, h)?;
        for (p, q) in rgba.pixels_mut().zip(m.pixels()) {
            p.0[2] = grey(q.0);
        }
    }
    // last of the colour: the hair as it shows, translucency laid in and its gaps (alpha) left out
    if let Some(rc) = opts.compose.recolour.as_ref().filter(|rc| rc.reference.is_none()) {
        rgba = recolour(&rgba, rc, opts.srgb);
    }
    // The bump normal is already in glTF's green convention, so the normal map is brought into
    // it before the blend and the later FlipGreen is skipped.
    let mut green_done = false;
    if let Some(bump) = &opts.compose.bump {
        let height = decode_at(&bump.path, w, h)?;
        let detail = bump_to_normal(&height, opts.flip, opts.bump_height);
        rgba.pixels_mut().for_each(|p| p.0[1] = 255 - p.0[1]);
        rgba = reoriented_normals(&rgba, &detail, bump.strength);
        green_done = true;
    }
    // derived in file orientation: the slope signs assume rows run top-down
    if opts.channels == Channels::BumpNormal {
        rgba = match (&opts.compose.displacement, opts.bump_height) {
            (Some(d), Some(bh)) => summed_bump_to_normal(&rgba, bh, &decode_at(&d.path, w, h)?, d.height, opts.flip),
            _ => bump_to_normal(&rgba, opts.flip, opts.bump_height),
        };
    }
    if opts.flip {
        imageops::flip_vertical_in_place(&mut rgba);
    }
    match opts.channels {
        Channels::AsIs | Channels::BumpNormal => {}
        Channels::FlipGreen if !green_done => rgba.pixels_mut().for_each(|p| p.0[1] = 255 - p.0[1]),
        Channels::FlipGreen => {}
        Channels::RoughnessMetal => {
            let metal = opts.compose.metal.is_some();
            rgba.pixels_mut().for_each(|p| p.0 = [p.0[0], p.0[1], if metal { p.0[2] } else { 255 }, 255])
        }
        Channels::Metal => rgba.pixels_mut().for_each(|p| p.0 = [255, 255, grey(p.0), 255]),
        Channels::Weight => rgba.pixels_mut().for_each(|p| {
            let m = grey(p.0);
            p.0 = [m, m, m, m];
        }),
    }
    // A map whose length the renderer reads (Toksvig: a mip's mean normal is as short as the normals
    // under it vary) starts from unit texels, or the length an authored map lacks reads as relief
    // that isn't there: HID Kelly's pore map averages 0.90 long.
    if opts.normal_length {
        rgba.pixels_mut().for_each(|p| p.0 = unit_normal(p.0));
    }
    let alpha = rgba.pixels().any(|p| p.0[3] != 255);

    // a map of one grey says so in half the bytes, and a swizzle says where the grey goes
    let one_grey = if opts.srgb || opts.is_normal_map() { None } else { GreyMap::of(&rgba) };
    let (two, fine) = (opts.two_channel(), opts.is_normal_map());
    let encode = |px: &[u8], lw: u32, lh: u32| match &one_grey {
        _ if two => encode_bc5(px, lw, lh),
        Some(g) => encode_bc4(px, lw, lh, g.channel),
        None => encode_bc7(px, lw, lh, alpha, fine),
    };
    let mut levels = vec![encode(rgba.as_raw(), w, h)];
    let (mut lw, mut lh) = (w, h);
    // mips are averaged as floats, colour in linear light for sRGB textures (alpha is linear) and
    // by alpha where a colour texture has one; the first one straight from the 8-bit base, which
    // would be 268 MB as floats at 4K
    let weighted = alpha && opts.srgb;
    let lut = decode_lut(opts.srgb);
    let base = rgba.as_raw();
    let mut prev: Option<Vec<f32>> = None;
    while lw > 1 || lh > 1 {
        let (nw, nh) = ((lw / 2).max(1), (lh / 2).max(1));
        let next = match &prev {
            None => downsample(|i| if i % 4 == 3 { base[i] as f32 / 255.0 } else { lut[base[i] as usize] }, lw, lh, nw, nh, weighted),
            Some(p) => downsample(|i| p[i], lw, lh, nw, nh, weighted),
        };
        (lw, lh) = (nw, nh);
        levels.push(encode(&to_bytes(&next, opts.srgb), lw, lh));
        prev = Some(next);
    }
    Ok(write_ktx2(w, h, opts, &levels, one_grey.as_ref()))
}

/// A map whose channels are one grey, and full or empty besides: BC4 holds it in half what BC7 would.
struct GreyMap {
    /// The channel holding the grey.
    channel: usize,
    /// Where each of red, green, blue and alpha comes from: KTXswizzle's value.
    swizzle: String,
}

impl GreyMap {
    fn of(rgba: &image::RgbaImage) -> Option<GreyMap> {
        // which channels are the same as which: the first that isn't a constant is the grey
        let first = rgba.pixels().next()?.0;
        let mut varies = [false; 4];
        let mut same_as = [None::<usize>; 4];
        for c in 0..4 {
            same_as[c] = (0..c).find(|&d| rgba.pixels().all(|p| p.0[c] == p.0[d]));
            varies[c] = rgba.pixels().any(|p| p.0[c] != first[c]);
        }
        let channel = (0..4).find(|&c| varies[c]).unwrap_or(0);
        let mut swizzle = String::new();
        for c in 0..4 {
            if varies[c] {
                if c != channel && same_as[c].is_none_or(|d| d != channel && same_as[d] != Some(channel)) {
                    return None;
                }
                swizzle.push('r');
            } else if first[c] == 255 {
                swizzle.push('1');
            } else if first[c] == 0 {
                swizzle.push('0');
            } else if !varies[channel] && first[channel] == first[c] {
                swizzle.push('r');
            } else {
                return None;
            }
        }
        Some(GreyMap { channel, swizzle })
    }
}

/// PBRSkin makeup over a base colour, blended in linear light as Iray layers it (and as the
/// real-time view blends it): base x factor towards the makeup colour x tint by the weight.
/// `base` is the cooked image, or ignored for a flat base. The alpha is the base's.
fn bake_makeup(base: &image::RgbaImage, mk: &Makeup, srgb: bool) -> Result<image::RgbaImage, String> {
    let (w, h) = base.dimensions();
    let color = mk.color.as_deref().map(|p| decode_at(p, w, h)).transpose()?;
    let weight = mk.weight.as_deref().map(|p| decode_at(p, w, h)).transpose()?;
    let lut = decode_lut(srgb);
    let to_byte = |v: f32| ((if srgb { linear_to_srgb(v) } else { v }).clamp(0.0, 1.0) * 255.0).round() as u8;
    let mut out = image::RgbaImage::new(w, h);
    out.par_chunks_mut(w as usize * 4).enumerate().for_each(|(y, row)| {
        for x in 0..w as usize {
            let i = y * w as usize + x;
            let px = |img: &image::RgbaImage| img.as_raw()[i * 4..i * 4 + 4].to_vec();
            let wt = mk.weight_factor * weight.as_ref().map_or(1.0, |img| px(img)[0] as f32 / 255.0);
            let b = if mk.base_is_source { px(base) } else { vec![255, 255, 255, 255] };
            let c = color.as_ref().map(px);
            for ch in 0..3 {
                let from = (if mk.base_is_source { lut[b[ch] as usize] } else { 1.0 }) * mk.factor[ch];
                let to = c.as_ref().map_or(1.0, |c| lut[c[ch] as usize]) * mk.tint[ch];
                row[x * 4 + ch] = to_byte(from + (to - from) * wt);
            }
            row[x * 4 + 3] = if mk.base_is_source { b[3] } else { 255 };
        }
    });
    Ok(out)
}

// ------------------------------------------------------------------ iris recolour
//
// The C++ export composes the same image (figure/materials/iris.cpp): keep the constants and
// the steps of the two in step. The golden test (`iris_golden`) pins both.

/// Most discs an `ir=` value may name: two eyes, with room to spare.
const IRIS_MAX_DISCS: usize = 4;
/// The soft iris edge, as fractions of the disc's radius: all iris inside 0.9r, none past r.
/// The fitted radius is the limbus's steepest rise, which on soft-edged maps (G9_Eyes01) lies
/// past a pale shadow band: an edge reaching beyond it (to 1.1r) gave light targets a glowing
/// ring there, and one starting further in (0.85r) left the outer fibres of G9_Eyes03 grey.
const IRIS_EDGE: (f32, f32) = (0.9, 1.0);
/// Oklab L over which a texel comes to count towards the iris's mean, leaving out the pupil
/// (L 0.0-0.2); iris means are 0.45-0.65.
const IRIS_PUPIL_L: (f32, f32) = (0.20, 0.35);
/// A disc whose plain mean lightness (soft disc weight only, pupil included) is under this is a
/// dark iris, and IRIS_PUPIL_L scales down with it: G8.1's base brown iris (mean 0.22) is as dark
/// as the cut-off, and would otherwise count as pupil.
const IRIS_DARK_L: f32 = 0.4;
/// Bounds on the lightness scale towards the target's: multiplied, so the pupil and the limbal
/// ring stay dark, and bounded, so detail isn't crushed or blown out. 3 lets G8.1's dark brown
/// reach a light blue; G9 irises (means 0.45-0.65) never need over 2.
const IRIS_GAIN: (f32, f32) = (0.5, 3.0);
/// How much of the source's own colour variation (collarette, flecks) stays around the new mean.
const IRIS_VARIATION: f32 = 0.5;
/// Chroma goes with a texel's lightness over the mean's, up to this: none in the pupil, a bounded
/// amount in highlights.
const IRIS_CHROMA_MAX: f32 = 1.5;

/// Limbus fit: rays cast from the given centre, each sampled from FIT_INNER r to FIT_OUTER r for
/// the steepest rise in lightness (iris to sclera).
const FIT_RAYS: usize = 64;
const FIT_SAMPLES: usize = 48;
const FIT_INNER: f32 = 0.75;
const FIT_OUTER: f32 = 1.3;
/// Samples each side of an edge whose mean lightness gives the ray's contrast (about 0.1r).
const FIT_CONTRAST_SAMPLES: usize = 8;
/// Median edge contrast in Oklab L under which there is no clear limbus (a grey iris on grey
/// sclera, stylised eyes) and the given disc is kept. Real G9 eyes measure 0.09-0.5.
const FIT_MIN_CONTRAST: f32 = 0.04;
/// Edges a vein or fleck pulled off the circle are dropped: those further from it than FIT_REJECT
/// times the median distance (never under FIT_REJECT_FLOOR r), in each of FIT_REJECT_ROUNDS fits.
const FIT_REJECT: f64 = 2.0;
const FIT_REJECT_FLOOR: f32 = 0.01;
const FIT_REJECT_ROUNDS: usize = 2;
/// Fewest edges a circle is fitted to.
const FIT_MIN_RAYS: usize = 24;
/// RMS distance of the kept edges from the circle, over its radius, past which the fit isn't trusted.
const FIT_MAX_RESIDUAL: f32 = 0.05;
/// Furthest the centre may move from the given one (Addy Florence's limbus sits about 0.001
/// off the G9 centre, other sets' pupils up to 0.011).
const FIT_MAX_SHIFT: f32 = 0.02;

/// Oklab (Björn Ottosson) from linear sRGB. The matrices are his published ones, digit for digit,
/// as the C++ port writes them.
#[allow(clippy::excessive_precision)]
pub fn oklab(c: [f32; 3]) -> [f32; 3] {
    let l = (0.4122214708 * c[0] + 0.5363325363 * c[1] + 0.0514459929 * c[2]).cbrt();
    let m = (0.2119034982 * c[0] + 0.6806995451 * c[1] + 0.1073969566 * c[2]).cbrt();
    let s = (0.0883024619 * c[0] + 0.2817188376 * c[1] + 0.6299787005 * c[2]).cbrt();
    [
        0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s,
        1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s,
        0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s,
    ]
}

/// Linear sRGB from Oklab, unclamped.
#[allow(clippy::excessive_precision)]
pub fn oklab_to_linear(lab: [f32; 3]) -> [f32; 3] {
    let l = lab[0] + 0.3963377774 * lab[1] + 0.2158037573 * lab[2];
    let m = lab[0] - 0.1055613458 * lab[1] - 0.0638541728 * lab[2];
    let s = lab[0] - 0.0894841775 * lab[1] - 1.2914855480 * lab[2];
    let (l, m, s) = (l * l * l, m * m * m, s * s * s);
    [
        4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s,
        -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s,
        -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s,
    ]
}

fn smoothstep(e0: f32, e1: f32, x: f32) -> f32 {
    let t = ((x - e0) / (e1 - e0)).clamp(0.0, 1.0);
    t * t * (3.0 - 2.0 * t)
}

fn median(mut v: Vec<f64>) -> f64 {
    v.sort_by(f64::total_cmp);
    let n = v.len();
    match n {
        0 => 0.0,
        _ if n % 2 == 1 => v[n / 2],
        _ => (v[n / 2 - 1] + v[n / 2]) * 0.5,
    }
}

/// An image's texels as linear colour and Oklab L, sampled by image fraction (texel centres at
/// (x + 0.5) / w): bilinear, edges clamped.
struct Texels<'a> {
    raw: &'a [u8],
    w: usize,
    h: usize,
    lut: Vec<f32>,
}

impl<'a> Texels<'a> {
    fn new(img: &'a image::RgbaImage, srgb: bool) -> Self {
        Self { raw: img.as_raw(), w: img.width() as usize, h: img.height() as usize, lut: decode_lut(srgb) }
    }

    fn linear(&self, x: usize, y: usize) -> [f32; 3] {
        let i = (y * self.w + x) * 4;
        [self.lut[self.raw[i] as usize], self.lut[self.raw[i + 1] as usize], self.lut[self.raw[i + 2] as usize]]
    }

    fn lightness(&self, u: f32, v: f32) -> f32 {
        let x = (u * self.w as f32 - 0.5).clamp(0.0, (self.w - 1) as f32);
        let y = (v * self.h as f32 - 0.5).clamp(0.0, (self.h - 1) as f32);
        let (x0, y0) = (x.floor() as usize, y.floor() as usize);
        let (x1, y1) = ((x0 + 1).min(self.w - 1), (y0 + 1).min(self.h - 1));
        let (fx, fy) = (x - x0 as f32, y - y0 as f32);
        let l = |x, y| oklab(self.linear(x, y))[0];
        let top = l(x0, y0) * (1.0 - fx) + l(x1, y0) * fx;
        let bottom = l(x0, y1) * (1.0 - fx) + l(x1, y1) * fx;
        top * (1.0 - fy) + bottom * fy
    }
}

/// A disc as `fit_limbus` settled it.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct LimbusFit {
    /// The fitted disc, or the given one when the fit isn't trusted.
    pub disc: [f32; 3],
    pub fitted: bool,
    /// Median lightness step (Oklab L) across the edges found.
    pub contrast: f32,
    /// RMS distance of the kept edges from the circle, over its radius.
    pub residual: f32,
    /// Edges the circle went through.
    pub rays: usize,
}

/// The limbus around a nominal disc (cx, cy, r in image fractions): along FIT_RAYS rays, the
/// steepest rise in lightness between FIT_INNER r and FIT_OUTER r, then a least-squares circle
/// through those edges with the outliers dropped. The given disc is kept when the limbus is
/// faint or the edges aren't a circle; the centre moves at most FIT_MAX_SHIFT.
pub fn fit_limbus(img: &image::RgbaImage, srgb: bool, disc: [f32; 3]) -> LimbusFit {
    let texels = Texels::new(img, srgb);
    let [cx, cy, r] = disc;
    let keep = |contrast: f32, residual: f32, rays: usize| LimbusFit { disc, fitted: false, contrast, residual, rays };
    let step = (FIT_OUTER - FIT_INNER) * r / (FIT_SAMPLES - 1) as f32;
    let radius = |i: f32| r * (FIT_INNER + (FIT_OUTER - FIT_INNER) * i / (FIT_SAMPLES - 1) as f32);
    // a 3x3 box of taps one sample apart, so the texture's grain doesn't make edges
    let sample = |u: f32, v: f32| {
        let mut sum = 0.0;
        for j in -1..=1 {
            for i in -1..=1 {
                sum += texels.lightness(u + i as f32 * step, v + j as f32 * step);
            }
        }
        sum / 9.0
    };
    let mut edges: Vec<[f64; 2]> = Vec::with_capacity(FIT_RAYS);
    let mut contrasts = Vec::with_capacity(FIT_RAYS);
    let mut p = [0f32; FIT_SAMPLES];
    for k in 0..FIT_RAYS {
        let (sin, cos) = (std::f32::consts::TAU * k as f32 / FIT_RAYS as f32).sin_cos();
        for (i, s) in p.iter_mut().enumerate() {
            let rho = radius(i as f32);
            *s = sample(cx + rho * cos, cy + rho * sin);
        }
        // [1 2 1] smoothed (ends repeated), then the steepest rise outwards
        let smooth = |i: usize| (p[i.saturating_sub(1)] + 2.0 * p[i] + p[(i + 1).min(FIT_SAMPLES - 1)]) * 0.25;
        let rise = |i: usize| smooth(i + 1) - smooth(i - 1);
        let (mut best, mut top) = (0, 0.0f32);
        for i in 1..FIT_SAMPLES - 1 {
            let g = rise(i);
            if g > top {
                (best, top) = (i, g);
            }
        }
        if best == 0 {
            continue;
        }
        // a parabola through the peak and its neighbours places the edge between samples
        let mut off = 0.0;
        if best > 1 && best < FIT_SAMPLES - 2 {
            let (a, c) = (rise(best - 1), rise(best + 1));
            let d = a - 2.0 * top + c;
            if d < 0.0 {
                off = (0.5 * (a - c) / d).clamp(-0.5, 0.5);
            }
        }
        let mean = |s: &[f32]| s.iter().sum::<f32>() / s.len() as f32;
        let inside = &p[best.saturating_sub(FIT_CONTRAST_SAMPLES)..best];
        let outside = &p[best + 1..(best + 1 + FIT_CONTRAST_SAMPLES).min(FIT_SAMPLES)];
        contrasts.push((mean(outside) - mean(inside)) as f64);
        let rho = radius(best as f32 + off);
        // relative to the given centre
        edges.push([(rho * cos) as f64, (rho * sin) as f64]);
    }
    let contrast = median(contrasts) as f32;
    if edges.len() < FIT_MIN_RAYS || contrast < FIT_MIN_CONTRAST {
        return keep(contrast, 0.0, edges.len());
    }
    let dist = |e: &[f64; 2], c: [f64; 2]| (e[0] - c[0]).hypot(e[1] - c[1]);
    for _ in 0..FIT_REJECT_ROUNDS {
        let Some(c) = fit_circle(&edges) else { return keep(contrast, 0.0, edges.len()) };
        let d: Vec<f64> = edges.iter().map(|e| dist(e, c)).collect();
        let mean = d.iter().sum::<f64>() / d.len() as f64;
        let off: Vec<f64> = d.iter().map(|x| (x - mean).abs()).collect();
        let limit = (FIT_REJECT * median(off.clone())).max((FIT_REJECT_FLOOR * r) as f64);
        edges = edges.into_iter().zip(off).filter(|(_, o)| *o <= limit).map(|(e, _)| e).collect();
        if edges.len() < FIT_MIN_RAYS {
            return keep(contrast, 0.0, edges.len());
        }
    }
    let Some(mut c) = fit_circle(&edges) else { return keep(contrast, 0.0, edges.len()) };
    let mean_dist = |c: [f64; 2]| edges.iter().map(|e| dist(e, c)).sum::<f64>() / edges.len() as f64;
    // how round the edges are, about the circle's own centre
    let rf = mean_dist(c);
    let residual = ((edges.iter().map(|e| (dist(e, c) - rf).powi(2)).sum::<f64>() / edges.len() as f64).sqrt() / rf) as f32;
    if residual > FIT_MAX_RESIDUAL {
        return keep(contrast, residual, edges.len());
    }
    let shift = c[0].hypot(c[1]);
    if shift > FIT_MAX_SHIFT as f64 {
        c = [c[0] * FIT_MAX_SHIFT as f64 / shift, c[1] * FIT_MAX_SHIFT as f64 / shift];
    }
    // the radius from the (maybe moved) centre
    let rf = (mean_dist(c) as f32).clamp(FIT_INNER * r, FIT_OUTER * r);
    LimbusFit { disc: [cx + c[0] as f32, cy + c[1] as f32, rf], fitted: true, contrast, residual, rays: edges.len() }
}

/// The centre of the least-squares circle through `points` (Kåsa: x² + y² + Dx + Ey + F = 0 by
/// linear least squares, the centre at -D/2, -E/2); None when they are on a line.
fn fit_circle(points: &[[f64; 2]]) -> Option<[f64; 2]> {
    let (mut sxx, mut sxy, mut syy, mut sx, mut sy, n) = (0.0, 0.0, 0.0, 0.0, 0.0, points.len() as f64);
    let (mut bx, mut by, mut b1) = (0.0, 0.0, 0.0);
    for &[x, y] in points {
        let b = -(x * x + y * y);
        (sxx, sxy, syy, sx, sy) = (sxx + x * x, sxy + x * y, syy + y * y, sx + x, sy + y);
        (bx, by, b1) = (bx + x * b, by + y * b, b1 + b);
    }
    // Cramer's rule on [[sxx sxy sx] [sxy syy sy] [sx sy n]] [D E F] = [bx by b1]
    let det3 = |m: [[f64; 3]; 3]| m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    let a = [[sxx, sxy, sx], [sxy, syy, sy], [sx, sy, n]];
    let det = det3(a);
    if det.abs() < 1e-30 {
        return None;
    }
    let d = det3([[bx, sxy, sx], [by, syy, sy], [b1, sy, n]]) / det;
    let e = det3([[sxx, bx, sx], [sxy, by, sy], [sx, b1, n]]) / det;
    Some([-d / 2.0, -e / 2.0])
}

/// A texel centre's distance from a disc's centre over its radius.
fn disc_ratio(disc: &[f32; 3], u: f32, v: f32) -> f32 {
    (u - disc[0]).hypot(v - disc[1]) / disc[2]
}

/// The iris part of a texel at `ratio` (distance over radius) from its disc: 1 inside, 0 outside.
fn iris_weight(ratio: f32) -> f32 {
    1.0 - smoothstep(IRIS_EDGE.0, IRIS_EDGE.1, ratio)
}

/// Each disc's mean Oklab colour, weighted by the soft disc and by IRIS_PUPIL_L (the pupil left
/// out; scaled down for a dark iris, see IRIS_DARK_L), summed in row order; None for a disc with
/// nothing to weigh.
pub fn iris_means(img: &image::RgbaImage, srgb: bool, discs: &[[f32; 3]]) -> Vec<Option<[f32; 3]>> {
    iris_means_of(img, img, srgb, discs)
}

/// `iris_means` of `values` with the weights `weights` gives (the same size): a recoloured
/// image's mean over the texels the source's mean counted.
pub fn iris_means_of(weights: &image::RgbaImage, values: &image::RgbaImage, srgb: bool, discs: &[[f32; 3]]) -> Vec<Option<[f32; 3]>> {
    disc_stats(weights, values, srgb, discs).into_iter().map(|s| s.map(|s| s.mean)).collect()
}

/// A disc's statistics: its iris's mean Oklab colour, and the lightness band (IRIS_PUPIL_L,
/// scaled for a dark iris) over which a texel goes from pupil to iris.
#[derive(Clone, Copy)]
struct DiscStats {
    mean: [f32; 3],
    pupil: (f32, f32),
}

fn disc_stats(weights: &image::RgbaImage, values: &image::RgbaImage, srgb: bool, discs: &[[f32; 3]]) -> Vec<Option<DiscStats>> {
    let texels = Texels::new(weights, srgb);
    let other = Texels::new(values, srgb);
    let (w, h) = (texels.w as f32, texels.h as f32);
    discs
        .iter()
        .map(|disc| {
            // texels whose centres can be inside IRIS_EDGE.1 r: (soft disc weight, Oklab, x, y)
            let reach = disc[2] * IRIS_EDGE.1;
            let span = |c: f32, size: f32| (((c - reach) * size).floor().max(0.0) as usize, (((c + reach) * size).ceil().max(0.0) as usize).min(size as usize));
            let ((x0, x1), (y0, y1)) = (span(disc[0], w), span(disc[1], h));
            let mut inside = Vec::new();
            let mut plain = [0f64; 2];
            for y in y0..y1 {
                for x in x0..x1 {
                    let m = iris_weight(disc_ratio(disc, (x as f32 + 0.5) / w, (y as f32 + 0.5) / h));
                    if m > 0.0 {
                        let lab = oklab(texels.linear(x, y));
                        plain = [plain[0] + m as f64, plain[1] + (m * lab[0]) as f64];
                        inside.push((m, lab, x, y));
                    }
                }
            }
            let dark = if plain[0] > 0.0 { ((plain[1] / plain[0]) as f32 / IRIS_DARK_L).min(1.0) } else { 1.0 };
            let pupil = (IRIS_PUPIL_L.0 * dark, IRIS_PUPIL_L.1 * dark);
            let mut sum = [0f64; 4];
            for (m, mut lab, x, y) in inside {
                let wt = (m * smoothstep(pupil.0, pupil.1, lab[0])) as f64;
                if !std::ptr::eq(weights, values) {
                    lab = oklab(other.linear(x, y));
                }
                sum = [sum[0] + wt, sum[1] + wt * lab[0] as f64, sum[2] + wt * lab[1] as f64, sum[3] + wt * lab[2] as f64];
            }
            (sum[0] > 1e-6).then(|| DiscStats { mean: [(sum[1] / sum[0]) as f32, (sum[2] / sum[0]) as f32, (sum[3] / sum[0]) as f32], pupil })
        })
        .collect()
}

/// One texel (Oklab) recoloured, to linear: lightness scaled towards the target's, colour moved
/// to the target's keeping IRIS_VARIATION of the source's variation, and fading with darkness.
fn recolour_texel(lab: [f32; 3], mean: [f32; 3], target: [f32; 3]) -> [f32; 3] {
    let [l, a, b] = lab;
    let gain = (target[0] / mean[0]).clamp(IRIS_GAIN.0, IRIS_GAIN.1);
    let chroma = (l / mean[0]).clamp(0.0, IRIS_CHROMA_MAX);
    let lab = [l * gain, (target[1] + (a - mean[1]) * IRIS_VARIATION) * chroma, (target[2] + (b - mean[2]) * IRIS_VARIATION) * chroma];
    oklab_to_linear(lab).map(|v| v.clamp(0.0, 1.0))
}

/// How far a texel's lightness departure from the mean follows the target's lightness over the
/// mean: dark hair made blonde keeps its strands distinct without blowing its highlights out.
const RECOLOUR_GAIN: (f32, f32) = (0.5, 1.5);
/// The share of a texel's own hue and chroma departure from the mean it keeps.
const RECOLOUR_VARIATION: f32 = 0.5;
/// The most a texel's chroma is scaled by its lightness over the target's.
const RECOLOUR_CHROMA_MAX: f32 = 1.5;

/// How far a skin tone's lightness may scale the image's: wider than a hair's, as a tone goes from
/// the palest skin to the deepest.
const TONE_GAIN: (f32, f32) = (0.25, 2.5);

/// The whole image moved to `rc.color`, in Oklab, blended in by `rc.strength` in linear light;
/// alpha untouched. The mean is taken over the image weighted by its alpha. A texel's lightness
/// becomes the target's plus its departure from the mean times the target's lightness over the
/// mean (RECOLOUR_GAIN); its hue and chroma the target's plus RECOLOUR_VARIATION of its own
/// departure, scaled by its lightness over the target's, so roots, strands and highlights stay.
pub fn recolour(img: &image::RgbaImage, rc: &Recolour, srgb: bool) -> image::RgbaImage {
    if rc.strength <= 0.0 {
        return img.clone();
    }
    match image_mean(img, srgb) {
        Some(mean) => shift(img, rc, srgb, mean, RECOLOUR_GAIN, RECOLOUR_VARIATION),
        None => img.clone(),
    }
}

/// A skin tone: the image moved as `recolour` moves it, but against the mean of `rc.reference`
/// (the figure's body map), with all of its own variation kept (TONE_GAIN), so each of a figure's
/// skin maps moves by the same shift and their seams stay matched. Without a reference, against its own mean.
pub fn tone(img: &image::RgbaImage, rc: &Recolour, srgb: bool) -> Result<image::RgbaImage, String> {
    if rc.strength <= 0.0 {
        return Ok(img.clone());
    }
    let mean = match &rc.reference {
        Some(reference) => Some(reference_mean(reference, srgb)?),
        None => image_mean(img, srgb),
    };
    Ok(match mean {
        Some(mean) => shift(img, rc, srgb, mean, TONE_GAIN, 1.0),
        None => img.clone(),
    })
}

/// An image's mean Oklab colour weighted by its alpha; none when it is all transparent.
fn image_mean(img: &image::RgbaImage, srgb: bool) -> Option<[f32; 3]> {
    let texels = Texels::new(img, srgb);
    let (w, h) = (img.width() as usize, img.height() as usize);
    let raw = img.as_raw();
    let (sum, weight) = (0..h)
        .into_par_iter()
        .map(|y| {
            let (mut s, mut n) = ([0f64; 3], 0f64);
            for x in 0..w {
                let a = raw[(y * w + x) * 4 + 3] as f64 / 255.0;
                if a > 0.0 {
                    let lab = oklab(texels.linear(x, y));
                    (0..3).for_each(|c| s[c] += lab[c] as f64 * a);
                    n += a;
                }
            }
            (s, n)
        })
        .reduce(|| ([0.0; 3], 0.0), |a, b| ([a.0[0] + b.0[0], a.0[1] + b.0[1], a.0[2] + b.0[2]], a.1 + b.1));
    (weight > 0.0).then(|| sum.map(|v| (v / weight) as f32))
}

/// A tone reference's mean, decoded once per file as it is now: every skin map of a figure asks for it.
fn reference_mean(path: &Path, srgb: bool) -> Result<[f32; 3], String> {
    static MEANS: std::sync::OnceLock<Mutex<HashMap<(String, bool), [f32; 3]>>> = std::sync::OnceLock::new();
    let key = (file_desc(path)?, srgb);
    let means = MEANS.get_or_init(Default::default);
    if let Some(m) = means.lock().unwrap().get(&key) {
        return Ok(*m);
    }
    let img = decode(path)?;
    // a mean needs no more than a quarter of a 4K map
    let (w, h) = (img.width().min(1024), img.height().min(1024));
    let img = if (w, h) == img.dimensions() { img } else { resize(&img, w, h, srgb) };
    let mean = image_mean(&img, srgb).ok_or_else(|| format!("{}: nothing opaque to take a tone from", path.display()))?;
    means.lock().unwrap().insert(key, mean);
    Ok(mean)
}

/// `img` moved from `mean` to `rc.color` (Oklab), by `rc.strength` in linear light: lightness the
/// target's plus the departure from the mean scaled by the target's over the mean (within `gains`),
/// hue and chroma the target's plus `variation` of the departure, scaled by lightness over the target's.
fn shift(img: &image::RgbaImage, rc: &Recolour, srgb: bool, mean: [f32; 3], gains: (f32, f32), variation: f32) -> image::RgbaImage {
    let texels = Texels::new(img, srgb);
    let w = img.width() as usize;
    let target = oklab(rc.color);
    let gain = (target[0] / mean[0].max(1e-3)).clamp(gains.0, gains.1);
    let to_byte = |v: f32| ((if srgb { linear_to_srgb(v) } else { v }).clamp(0.0, 1.0) * 255.0).round() as u8;
    let mut out = img.clone();
    out.par_chunks_mut(w * 4).enumerate().for_each(|(y, row)| {
        for x in 0..w {
            let c = texels.linear(x, y);
            let [l, a, b] = oklab(c);
            let l2 = (target[0] + (l - mean[0]) * gain).max(0.0);
            let chroma = (l2 / target[0].max(1e-3)).clamp(0.0, RECOLOUR_CHROMA_MAX);
            let lab = [l2, (target[1] + (a - mean[1]) * variation) * chroma, (target[2] + (b - mean[2]) * variation) * chroma];
            let n = oklab_to_linear(lab).map(|v| v.clamp(0.0, 1.0));
            for ch in 0..3 {
                row[x * 4 + ch] = to_byte(c[ch] + (n[ch] - c[ch]) * rc.strength);
            }
        }
    });
    out
}

/// What `recolour_iris` found, for the offline check.
#[derive(Clone, Debug, Default)]
pub struct IrisReport {
    /// Eye mode's fits, one per disc; empty in iris mode.
    pub fits: Vec<LimbusFit>,
    /// The discs used.
    pub discs: Vec<[f32; 3]>,
    /// Each disc's mean Oklab colour before the recolour.
    pub means: Vec<Option<[f32; 3]>>,
}

/// The iris moved to `ir.color` and the sclera tinted, in linear light; alpha untouched. Eye mode
/// fits each disc to its limbus first and changes only inside it (softly, per IRIS_EDGE), the
/// sclera colour multiplying the rest; iris mode changes the whole image. A texel takes the
/// statistics of its nearest disc (by distance over radius), and fades back to the source over
/// the disc's pupil band.
pub fn recolour_iris(img: &image::RgbaImage, ir: &IrisRecolour, srgb: bool) -> (image::RgbaImage, IrisReport) {
    let fits: Vec<LimbusFit> = match ir.mask {
        IrisMask::Eye => ir.discs.iter().map(|d| fit_limbus(img, srgb, *d)).collect(),
        IrisMask::Iris => Vec::new(),
    };
    let discs: Vec<[f32; 3]> = if fits.is_empty() { ir.discs.clone() } else { fits.iter().map(|f| f.disc).collect() };
    let stats = disc_stats(img, img, srgb, &discs);
    // a disc with nothing to measure borrows the others' average
    let found: Vec<DiscStats> = stats.iter().flatten().copied().collect();
    let pooled = (!found.is_empty()).then(|| {
        let n = found.len() as f32;
        found.iter().fold(DiscStats { mean: [0.0; 3], pupil: (0.0, 0.0) }, |s, d| DiscStats {
            mean: [0, 1, 2].map(|c| s.mean[c] + d.mean[c] / n),
            pupil: (s.pupil.0 + d.pupil.0 / n, s.pupil.1 + d.pupil.1 / n),
        })
    });
    let report = IrisReport { fits, discs: discs.clone(), means: stats.iter().map(|s| s.map(|s| s.mean)).collect() };
    let target = ir.color.filter(|_| ir.strength > 0.0 && pooled.is_some()).map(oklab);
    let sclera = ir.sclera.filter(|_| ir.mask == IrisMask::Eye);
    if (target.is_none() && sclera.is_none()) || discs.is_empty() {
        return (img.clone(), report);
    }
    let texels = Texels::new(img, srgb);
    let (w, h) = img.dimensions();
    let to_byte = |v: f32| ((if srgb { linear_to_srgb(v) } else { v }).clamp(0.0, 1.0) * 255.0).round() as u8;
    let mut out = img.clone();
    out.par_chunks_mut(w as usize * 4).enumerate().for_each(|(y, row)| {
        let v = (y as f32 + 0.5) / h as f32;
        for x in 0..w as usize {
            let u = (x as f32 + 0.5) / w as f32;
            let (near, ratio) = discs.iter().enumerate().map(|(i, d)| (i, disc_ratio(d, u, v))).fold((0, f32::INFINITY), |a, b| if b.1 < a.1 { b } else { a });
            let m = match ir.mask {
                IrisMask::Eye => iris_weight(ratio),
                IrisMask::Iris => 1.0,
            };
            let iris = if target.is_some() { m * ir.strength } else { 0.0 };
            if iris <= 0.0 && (sclera.is_none() || m >= 1.0) {
                continue;
            }
            let c = texels.linear(x, y);
            let mut px = match sclera {
                Some(s) => [0, 1, 2].map(|ch| c[ch] * (1.0 + (s[ch] - 1.0) * (1.0 - m))),
                None => c,
            };
            if let (Some(t), true) = (target, iris > 0.0) {
                let st = stats[near].or(pooled).expect("statistics when there is a target");
                let lab = oklab(c);
                // the pupil stays as it is, as the statistics leave it out
                let iris = iris * smoothstep(st.pupil.0, st.pupil.1, lab[0]);
                let n = recolour_texel(lab, st.mean, t);
                px = [0, 1, 2].map(|ch| px[ch] + (n[ch] - px[ch]) * iris);
            }
            for ch in 0..3 {
                row[x * 4 + ch] = to_byte(px[ch]);
            }
        }
    });
    (out, report)
}

/// Slope per unit of height difference between neighbouring texels: how steep a bump map's normals
/// come out at a glTF normal scale of 1 when the map's size on the surface is unknown (no `bh`).
/// Tuned for 8-bit DAZ pore maps; the material's normal scale carries the DAZ bump strength on top.
const BUMP_NORMAL_SLOPE: f32 = 10.0;

/// A normal map from a height map, in file orientation (rows top-down, x right, y down), in the
/// convention glTF uses for a mesh without tangents: three's derivative frame with green inverted
/// (see `FlipGreen`). The normal leans away from rising height, red = -dH/du and green = -dH/dv in
/// three's frame. u runs with x. For a texture three.js flips on upload (`flip`), v runs up the
/// image, so -dH/dv = +dH/dy, and the inversion makes green -dH/dy; unflipped, v runs down and
/// green ends up +dH/dy. Edges wrap, as DAZ maps repeat. Height is the pixel's luma. `height`: the
/// map's full range in UV units, so the slope along u is the step per texel times w (one texel is
/// 1/w of u); `None`: `BUMP_NORMAL_SLOPE` per texel.
fn bump_to_normal(src: &image::RgbaImage, flip: bool, height: Option<f32>) -> image::RgbaImage {
    let (w, h) = src.dimensions();
    let (su, sv) = height.map_or((BUMP_NORMAL_SLOPE, BUMP_NORMAL_SLOPE), |bh| (bh * w as f32, bh * h as f32));
    normals_from_heights(&luma_heights(src), w, h, flip, su, sv)
}

/// A bump map and a height map under it (`Compose::displacement`, decoded at the bump's size), each
/// at its own full range in UV units, summed before the slopes are taken: DAZ's Displacement
/// Strength map under its bump, one relief. As `bump_to_normal` otherwise.
fn summed_bump_to_normal(bump: &image::RgbaImage, bump_height: f32, under: &image::RgbaImage, under_height: f32, flip: bool) -> image::RgbaImage {
    let (w, h) = bump.dimensions();
    let lower = luma_heights(under);
    let height: Vec<f32> = luma_heights(bump).iter().zip(&lower).map(|(a, b)| a * bump_height + b * under_height).collect();
    normals_from_heights(&height, w, h, flip, w as f32, h as f32)
}

/// A normal map's texel made unit length, its alpha kept; one pointing nowhere turns flat.
fn unit_normal(p: [u8; 4]) -> [u8; 4] {
    let v = |c: u8| c as f32 / 127.5 - 1.0;
    let (x, y, z) = (v(p[0]), v(p[1]), v(p[2]));
    let len = (x * x + y * y + z * z).sqrt();
    if len < 1e-3 {
        return [128, 128, 255, p[3]];
    }
    let enc = |c: f32| ((c / len * 0.5 + 0.5) * 255.0).round().clamp(0.0, 255.0) as u8;
    [enc(x), enc(y), enc(z), p[3]]
}

/// A height map's heights: the pixel's luma, 0 to 1.
fn luma_heights(src: &image::RgbaImage) -> Vec<f32> {
    src.as_raw().par_chunks(4).map(|p| (p[0] as f32 * 0.299 + p[1] as f32 * 0.587 + p[2] as f32 * 0.114) / 255.0).collect()
}

/// A normal map from `w` x `h` heights, as `bump_to_normal` lays it out: `su`, `sv` are the slope a
/// unit of height difference between neighbouring texels makes along x and y.
fn normals_from_heights(height: &[f32], w: u32, h: u32, flip: bool, su: f32, sv: f32) -> image::RgbaImage {
    let sy = if flip { -1.0 } else { 1.0 };
    let (wu, hu) = (w as usize, h as usize);
    let mut out = vec![0u8; wu * hu * 4];
    out.par_chunks_mut(wu * 4).enumerate().for_each(|(y, row)| {
        let (y0, y1) = ((y + hu - 1) % hu, (y + 1) % hu);
        for x in 0..wu {
            let (x0, x1) = ((x + wu - 1) % wu, (x + 1) % wu);
            let dx = (height[y * wu + x1] - height[y * wu + x0]) * 0.5;
            let dy = (height[y1 * wu + x] - height[y0 * wu + x]) * 0.5;
            let (nx, ny, nz) = (-dx * su, sy * dy * sv, 1.0f32);
            let len = (nx * nx + ny * ny + nz * nz).sqrt();
            let enc = |v: f32| ((v / len * 0.5 + 0.5) * 255.0).round().clamp(0.0, 255.0) as u8;
            row[x * 4..x * 4 + 4].copy_from_slice(&[enc(nx), enc(ny), enc(nz), 255]);
        }
    });
    image::RgbaImage::from_raw(w, h, out).expect("normal map buffer matches its size")
}

/// Reoriented normal mapping: the detail normal bends the base without flattening it (Stephen Hill,
/// "Blending in Detail"). Both images are in one tangent space. `strength` scales the detail's x and y.
fn reoriented_normals(base: &image::RgbaImage, detail: &image::RgbaImage, strength: f32) -> image::RgbaImage {
    let (w, h) = base.dimensions();
    let dec = |v: u8| v as f32 / 255.0 * 2.0 - 1.0;
    let enc = |v: f32| ((v * 0.5 + 0.5) * 255.0).round().clamp(0.0, 255.0) as u8;
    let bp = base.as_raw();
    let dp = detail.as_raw();
    let mut out = vec![0u8; (w * h * 4) as usize];
    out.par_chunks_mut(4).enumerate().for_each(|(i, px)| {
        let b = i * 4;
        let (nx, ny, nz) = (dec(bp[b]), dec(bp[b + 1]), dec(bp[b + 2]));
        let (mut dx, mut dy, mut dz) = (dec(dp[b]), dec(dp[b + 1]), dec(dp[b + 2]));
        // Strength 0 is a flat detail. Z stays positive: a tangent-space normal faces out of the surface.
        dx *= strength;
        dy *= strength;
        dz = dz.abs().max(1e-4);
        let len = (dx * dx + dy * dy + dz * dz).sqrt().max(1e-8);
        dx /= len;
        dy /= len;
        dz /= len;
        // t = n + (0, 0, 1), u = (-d.x, -d.y, d.z), r = t * dot(t, u) - u * t.z
        let t = (nx, ny, nz + 1.0);
        let u = (-dx, -dy, dz);
        let dot = t.0 * u.0 + t.1 * u.1 + t.2 * u.2;
        let r = (t.0 * dot - u.0 * t.2, t.1 * dot - u.1 * t.2, t.2 * dot - u.2 * t.2);
        let rl = (r.0 * r.0 + r.1 * r.1 + r.2 * r.2).sqrt().max(1e-8);
        px.copy_from_slice(&[enc(r.0 / rl), enc(r.1 / rl), enc(r.2 / rl), 255]);
    });
    image::RgbaImage::from_raw(w, h, out).expect("blended normal buffer matches its size")
}

/// At most 8K on the long edge, each side a multiple of 32 (of 4 for tiny textures). Sizes that
/// aren't are stretched to the nearest one, which a 2500 px map barely notices.
fn base_size(w: u32, h: u32) -> (u32, u32) {
    let s = (MAX_SIZE as f64 / w.max(h) as f64).min(1.0);
    let fit = |v: u32| {
        let v = ((v as f64 * s).round() as u32).max(1);
        let m = if v >= 64 { 32 } else { 4 };
        (((v as f64 / m as f64).round() as u32) * m).max(m)
    };
    (fit(w), fit(h))
}

fn srgb_to_linear(v: f32) -> f32 {
    if v <= 0.04045 { v / 12.92 } else { ((v + 0.055) / 1.055).powf(2.4) }
}

fn linear_to_srgb(v: f32) -> f32 {
    if v <= 0.0031308 { v * 12.92 } else { 1.055 * v.powf(1.0 / 2.4) - 0.055 }
}

/// 8-bit colour value to the float the mips are averaged in: linear light for sRGB textures.
fn decode_lut(srgb: bool) -> Vec<f32> {
    (0..256).map(|i| if srgb { srgb_to_linear(i as f32 / 255.0) } else { i as f32 / 255.0 }).collect()
}

const ENCODE_LUT: usize = 16384;

/// Float colour value (linear light for sRGB textures) to 8 bits, in ENCODE_LUT steps.
fn encode_lut(srgb: bool) -> Vec<u8> {
    (0..=ENCODE_LUT)
        .map(|i| {
            let v = i as f32 / ENCODE_LUT as f32;
            ((if srgb { linear_to_srgb(v) } else { v }) * 255.0).round() as u8
        })
        .collect()
}

/// One float RGBA texel to bytes; alpha is linear.
fn encode_px(lut: &[u8], p: &[f32]) -> [u8; 4] {
    let q = |v: f32| (v.clamp(0.0, 1.0) * ENCODE_LUT as f32).round() as usize;
    [lut[q(p[0])], lut[q(p[1])], lut[q(p[2])], (p[3].clamp(0.0, 1.0) * 255.0).round() as u8]
}

fn to_bytes(px: &[f32], srgb: bool) -> Vec<u8> {
    let lut = encode_lut(srgb);
    px.par_chunks(4).flat_map_iter(|p| encode_px(&lut, p)).collect()
}

/// `src` at `w` x `h` with the mips' filter: area weights, and for sRGB (colour) textures colour
/// in linear light, averaged by alpha where there is one. Rows in parallel, written straight to
/// bytes, so an 8K resize holds no float copy of the image.
fn resize(src: &image::RgbaImage, w: u32, h: u32, srgb: bool) -> image::RgbaImage {
    let (sw, sh) = src.dimensions();
    let raw = src.as_raw();
    let weighted = srgb && raw.chunks_exact(4).any(|p| p[3] != 255);
    let (dec, enc) = (decode_lut(srgb), encode_lut(srgb));
    let sample = |i: usize| if i % 4 == 3 { raw[i] as f32 / 255.0 } else { dec[raw[i] as usize] };
    let (wx, wy) = (area_weights(sw, w), area_weights(sh, h));
    let mut out = vec![0u8; (w * h * 4) as usize];
    out.par_chunks_mut((w * 4) as usize).enumerate().for_each(|(y, row)| {
        for (x, px) in row.chunks_mut(4).enumerate() {
            px.copy_from_slice(&encode_px(&enc, &area_texel(&sample, sw, &wx[x], &wy[y], weighted)));
        }
    });
    image::RgbaImage::from_raw(w, h, out).expect("w x h RGBA")
}

/// Area weights for shrinking `src` samples to `dst`: 2 taps per output for an exact halving,
/// 3 when the source is odd.
fn area_weights(src: u32, dst: u32) -> Vec<Vec<(usize, f32)>> {
    let scale = src as f64 / dst as f64;
    (0..dst)
        .map(|i| {
            let (a, b) = (i as f64 * scale, (i + 1) as f64 * scale);
            let mut taps = Vec::with_capacity(3);
            let mut j = a.floor() as u32;
            while (j as f64) < b && j < src {
                let w = ((j + 1) as f64).min(b) - (j as f64).max(a);
                if w > 1e-9 {
                    taps.push((j as usize, (w / scale) as f32));
                }
                j += 1;
            }
            taps
        })
        .collect()
}

/// One output texel: the source texels under it (rows `wy`, columns `wx` of a source `w` wide),
/// by the share of it each covers. With `weighted`, colour is averaged by alpha, as premultiplied
/// colour would be, so the colour of transparent texels doesn't bleed into their neighbours (hair,
/// cutouts); alpha itself, and colour where everything is transparent, are plain averages. Only
/// for colour: in a data map alpha needn't be coverage.
#[inline]
fn area_texel(sample: &impl Fn(usize) -> f32, w: u32, wx: &[(usize, f32)], wy: &[(usize, f32)], weighted: bool) -> [f32; 4] {
    let mut acc = [0f32; 4];
    let mut plain = [0f32; 3];
    for &(sy, fy) in wy {
        let base = sy * w as usize;
        for &(sx, fx) in wx {
            let f = fy * fx;
            let at = (base + sx) * 4;
            let a = sample(at + 3);
            let k = if weighted { f * a } else { f };
            for c in 0..3 {
                let v = sample(at + c);
                acc[c] += v * k;
                if weighted {
                    plain[c] += v * f;
                }
            }
            acc[3] += a * f;
        }
    }
    if weighted {
        let a = acc[3];
        if a > 1e-6 {
            for c in &mut acc[..3] {
                *c /= a;
            }
        } else {
            acc[..3].copy_from_slice(&plain);
        }
    }
    acc
}

/// Shrinks a w x h RGBA image to nw x nh; `sample(i)` is the source's i-th channel value.
fn downsample(sample: impl Fn(usize) -> f32 + Sync, w: u32, h: u32, nw: u32, nh: u32, weighted: bool) -> Vec<f32> {
    let (wx, wy) = (area_weights(w, nw), area_weights(h, nh));
    let mut out = vec![0f32; (nw * nh * 4) as usize];
    out.par_chunks_mut((nw * 4) as usize).enumerate().for_each(|(y, row)| {
        for (x, px) in row.chunks_mut(4).enumerate() {
            px.copy_from_slice(&area_texel(&sample, w, &wx[x], &wy[y], weighted));
        }
    });
    out
}

/// BC7 blocks for a w x h RGBA8 level, encoded in parallel strips of block rows. Levels whose
/// sides aren't whole blocks (the last few mips) are padded by repeating their edge.
/// BC7 blocks for an RGBA image, with BC7's best preset (`basic`) when `fine`: for the normal maps
/// that don't cook to BC5 (`CookOptions::normal_length`).
fn encode_bc7(px: &[u8], w: u32, h: u32, alpha: bool, fine: bool) -> Vec<u8> {
    let (bw, bh) = (w.div_ceil(4) * 4, h.div_ceil(4) * 4);
    let padded;
    let data = if (bw, bh) == (w, h) {
        px
    } else {
        padded = pad(px, w, h, bw, bh);
        &padded[..]
    };
    // "ultra fast" is 18x quicker than "fast" for 0.3 dB less PSNR on a 4K colour map (45.7 dB), and
    // as good as "basic" on grayscale. Normals are another matter: on a pore normal map it bends
    // them by 7 degrees on average and up to 71, "basic" by 2.8 and 31, at about 10x the time, once
    // per texture. BC5 gives 2.1 and 28, so most normal maps cook to it (`encode_bc5`).
    use intel_tex_2::bc7;
    let settings = match (alpha, fine) {
        (false, false) => bc7::opaque_ultra_fast_settings(),
        (true, false) => bc7::alpha_ultra_fast_settings(),
        (false, true) => bc7::opaque_basic_settings(),
        (true, true) => bc7::alpha_basic_settings(),
    };
    let stride = (bw * 4) as usize;
    // 16 block rows (64 pixel rows) per strip
    const STRIP: u32 = 64;
    let block_row_bytes = (bw / 4) as usize * 16;
    let mut out = vec![0u8; intel_tex_2::bc7::calc_output_size(bw, bh)];
    out.par_chunks_mut(block_row_bytes * (STRIP / 4) as usize).enumerate().for_each(|(i, chunk)| {
        let y0 = i as u32 * STRIP;
        let rows = STRIP.min(bh - y0);
        let surface = intel_tex_2::RgbaSurface { data: &data[y0 as usize * stride..(y0 + rows) as usize * stride], width: bw, height: rows, stride: stride as u32 };
        intel_tex_2::bc7::compress_blocks_into(&settings, &surface, chunk);
    });
    out
}

/// One channel of `px` (RGBA) as BC4 blocks: smaller and better than BC7 at holding one grey.
fn encode_bc4(px: &[u8], w: u32, h: u32, channel: usize) -> Vec<u8> {
    let (bw, bh) = (w.div_ceil(4) * 4, h.div_ceil(4) * 4);
    let padded;
    let data = if (bw, bh) == (w, h) {
        px
    } else {
        padded = pad(px, w, h, bw, bh);
        &padded[..]
    };
    let grey: Vec<u8> = data.chunks_exact(4).map(|p| p[channel]).collect();
    const STRIP: u32 = 64;
    let block_row_bytes = (bw / 4) as usize * 8;
    let mut out = vec![0u8; (bw / 4) as usize * (bh / 4) as usize * 8];
    out.par_chunks_mut(block_row_bytes * (STRIP / 4) as usize).enumerate().for_each(|(i, chunk)| {
        let y0 = i as u32 * STRIP;
        let rows = STRIP.min(bh - y0);
        let surface = intel_tex_2::RSurface { data: &grey[(y0 * bw) as usize..((y0 + rows) * bw) as usize], width: bw, height: rows, stride: bw };
        chunk.copy_from_slice(&intel_tex_2::bc4::compress_blocks(&surface));
    });
    out
}

/// A normal map's texels (RGBA) as BC5 blocks: X and Y, each held as BC4 holds a grey, and Z rebuilt
/// from them where the map is sampled. Each texel is made unit length first (`unit_xy`).
fn encode_bc5(px: &[u8], w: u32, h: u32) -> Vec<u8> {
    let (bw, bh) = (w.div_ceil(4) * 4, h.div_ceil(4) * 4);
    let padded;
    let data = if (bw, bh) == (w, h) {
        px
    } else {
        padded = pad(px, w, h, bw, bh);
        &padded[..]
    };
    let mut xy = vec![0u8; (bw * bh * 2) as usize];
    xy.par_chunks_mut(2).zip(data.par_chunks_exact(4)).for_each(|(o, p)| o.copy_from_slice(&unit_xy(p)));
    const STRIP: u32 = 64;
    let row_bytes = (bw * 2) as usize;
    let block_row_bytes = (bw / 4) as usize * 16;
    let mut out = vec![0u8; (bw / 4) as usize * (bh / 4) as usize * 16];
    out.par_chunks_mut(block_row_bytes * (STRIP / 4) as usize).enumerate().for_each(|(i, chunk)| {
        let y0 = i as u32 * STRIP;
        let rows = STRIP.min(bh - y0);
        let surface = intel_tex_2::RgSurface { data: &xy[y0 as usize * row_bytes..(y0 + rows) as usize * row_bytes], width: bw, height: rows, stride: bw * 2 };
        intel_tex_2::bc5::compress_blocks_into(&surface, chunk);
    });
    out
}

/// A normal map texel's X and Y once it is unit length, as bytes; a texel with no direction is flat.
/// So the Z rebuilt from them points where the texel normalised would, as a BC7 texel is when it is
/// shaded: a mip's averaged normals are short, and their X and Y as they are would rebuild a Z that
/// tilts them toward the surface's normal.
fn unit_xy(p: &[u8]) -> [u8; 2] {
    let v = [p[0], p[1], p[2]].map(|c| c as f32 / 127.5 - 1.0);
    let len = (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]).sqrt();
    if len < 1e-4 {
        return [128, 128];
    }
    let byte = |x: f32| ((x / len * 0.5 + 0.5) * 255.0).round().clamp(0.0, 255.0) as u8;
    [byte(v[0]), byte(v[1])]
}

fn pad(px: &[u8], w: u32, h: u32, bw: u32, bh: u32) -> Vec<u8> {
    let mut out = vec![0u8; (bw * bh * 4) as usize];
    for y in 0..bh {
        let sy = y.min(h - 1);
        for x in 0..bw {
            let sx = x.min(w - 1);
            let s = ((sy * w + sx) * 4) as usize;
            let d = ((y * bw + x) * 4) as usize;
            out[d..d + 4].copy_from_slice(&px[s..s + 4]);
        }
    }
    out
}

// ------------------------------------------------------------------ KTX2

const KTX2_ID: [u8; 12] = [0xAB, 0x4B, 0x54, 0x58, 0x20, 0x32, 0x30, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A];
const HEADER_LEN: usize = 12 + 9 * 4 + 4 * 4 + 2 * 8;
/// KTX2's supercompression schemes: none (entries cooked before compression), Zstandard.
const SUPERCOMPRESSION_NONE: u32 = 0;
const SUPERCOMPRESSION_ZSTD: u32 = 2;
const ZSTD_LEVEL: i32 = 3;

/// Data Format Descriptor for BC7 (Khronos Data Format spec, basic descriptor block).
fn bc7_dfd(srgb: bool) -> Vec<u8> {
    let mut d = Vec::new();
    let block_size: u32 = 24 + 16;
    let words: [u32; 11] = [
        4 + block_size,      // dfdTotalSize
        0,                   // vendorId 0 (Khronos), descriptorType 0 (basic)
        2 | (block_size << 16), // versionNumber 2, descriptorBlockSize
        // colorModel BC7 (134), primaries BT.709 (1), transfer sRGB (2) or linear (1), flags 0
        134 | (1 << 8) | ((if srgb { 2 } else { 1 }) << 16),
        3 | (3 << 8),        // texel block 4x4x1x1 (stored minus one)
        16,                  // bytesPlane0
        0,
        // one sample: offset 0, 128 bits (stored minus one), channel 0 (colour)
        127 << 16,
        0,                   // sample position
        0,                   // sampleLower
        u32::MAX,            // sampleUpper
    ];
    for w in words {
        d.extend_from_slice(&w.to_le_bytes());
    }
    d
}

/// bc7_dfd's for BC4: one 64-bit sample a block, linear.
fn bc4_dfd() -> Vec<u8> {
    let mut d = Vec::new();
    let block_size: u32 = 24 + 16;
    let words: [u32; 11] = [
        4 + block_size,
        0,
        2 | (block_size << 16),
        131 | (1 << 8) | (1 << 16), // colorModel BC4 (131), primaries BT.709, transfer linear
        3 | (3 << 8),
        8,
        0,
        63 << 16,
        0,
        0,
        u32::MAX,
    ];
    for w in words {
        d.extend_from_slice(&w.to_le_bytes());
    }
    d
}

/// bc7_dfd's for BC5: two 64-bit samples a block, red then green, linear.
fn bc5_dfd() -> Vec<u8> {
    let mut d = Vec::new();
    let block_size: u32 = 24 + 2 * 16;
    let words: [u32; 15] = [
        4 + block_size,
        0,
        2 | (block_size << 16),
        132 | (1 << 8) | (1 << 16), // colorModel BC5 (132), primaries BT.709, transfer linear
        3 | (3 << 8),
        16,
        0,
        63 << 16, // red: offset 0, 64 bits, channel 0
        0,
        0,
        u32::MAX,
        64 | (63 << 16) | (1 << 24), // green: offset 64, 64 bits, channel 1
        0,
        0,
        u32::MAX,
    ];
    for w in words {
        d.extend_from_slice(&w.to_le_bytes());
    }
    d
}

fn kv_entry(key: &str, value: &str) -> Vec<u8> {
    let mut kv = Vec::new();
    let body_len = key.len() + 1 + value.len() + 1;
    kv.extend_from_slice(&(body_len as u32).to_le_bytes());
    kv.extend_from_slice(key.as_bytes());
    kv.push(0);
    kv.extend_from_slice(value.as_bytes());
    kv.push(0);
    while kv.len() % 4 != 0 {
        kv.push(0);
    }
    kv
}

/// Each level zstd-compressed (KTX2 supercompression): a cooked map's BC7 blocks shrink to about
/// 38% at level 3 and decompress at about 1.7 GB/s a thread, which the renderer's KTX2 reader
/// does as it loads them.
fn write_ktx2(w: u32, h: u32, opts: &CookOptions, levels: &[Vec<u8>], grey: Option<&GreyMap>) -> Vec<u8> {
    // sorted by key; "ru": rows run upwards when flipped, as three.js expects
    let mut kvd = kv_entry("KTXorientation", if opts.flip { "ru" } else { "rd" });
    if let Some(g) = grey {
        kvd.extend(kv_entry("KTXswizzle", &g.swizzle));
    }
    kvd.extend(kv_entry("KTXwriter", "figure-viewer texcache"));
    let (vk, dfd) = if opts.two_channel() {
        (VK_FORMAT_BC5_UNORM, bc5_dfd())
    } else if grey.is_some() {
        (VK_FORMAT_BC4_UNORM, bc4_dfd())
    } else if opts.srgb {
        (VK_FORMAT_BC7_SRGB, bc7_dfd(true))
    } else {
        (VK_FORMAT_BC7_UNORM, bc7_dfd(false))
    };
    let packed: Vec<Vec<u8>> = levels.par_iter().map(|l| zstd::bulk::compress(l, ZSTD_LEVEL).expect("zstd")).collect();
    let lens: Vec<(usize, usize)> = packed.iter().zip(levels).map(|(p, l)| (p.len(), l.len())).collect();
    let (mut out, offsets) = ktx2_head(vk, w, h, &dfd, &kvd, &lens, SUPERCOMPRESSION_ZSTD);
    for i in (0..packed.len()).rev() {
        out.resize(offsets[i], 0);
        out.extend_from_slice(&packed[i]);
    }
    out
}

/// A KTX2 file up to its level data (header, level index, data format descriptor, key/values),
/// and where each level's data starts: smallest level first, each aligned to the 16-byte block.
/// `lens` is each level's (stored, uncompressed) length.
fn ktx2_head(vk: u32, w: u32, h: u32, dfd: &[u8], kvd: &[u8], lens: &[(usize, usize)], supercompression: u32) -> (Vec<u8>, Vec<usize>) {
    let dfd_offset = HEADER_LEN + lens.len() * 24;
    let kvd_offset = dfd_offset + dfd.len();
    let mut data_offset = kvd_offset + kvd.len();
    let mut offsets = vec![0usize; lens.len()];
    for i in (0..lens.len()).rev() {
        data_offset = data_offset.div_ceil(16) * 16;
        offsets[i] = data_offset;
        data_offset += lens[i].0;
    }
    let mut out = Vec::with_capacity(data_offset);
    out.extend_from_slice(&KTX2_ID);
    for v in [vk, 1, w, h, 0, 0, 1, lens.len() as u32, supercompression] {
        out.extend_from_slice(&v.to_le_bytes());
    }
    for v in [dfd_offset as u32, dfd.len() as u32, kvd_offset as u32, kvd.len() as u32] {
        out.extend_from_slice(&v.to_le_bytes());
    }
    out.extend_from_slice(&0u64.to_le_bytes()); // sgd offset
    out.extend_from_slice(&0u64.to_le_bytes()); // sgd length
    for (i, &(stored, len)) in lens.iter().enumerate() {
        for v in [offsets[i] as u64, stored as u64, len as u64] {
            out.extend_from_slice(&v.to_le_bytes());
        }
    }
    out.extend_from_slice(dfd);
    out.extend_from_slice(kvd);
    (out, offsets)
}

fn u32_at(b: &[u8], at: usize) -> u32 {
    u32::from_le_bytes(b[at..at + 4].try_into().unwrap())
}

fn u64_at(b: &[u8], at: usize) -> u64 {
    u64::from_le_bytes(b[at..at + 8].try_into().unwrap())
}

/// A cached KTX2 without the levels larger than `max` on their long edge, and the full chain's
/// base size. Only drops levels whose replacement base still has sides that are whole 4x4 blocks.
/// Reads only the levels it keeps, each straight into its place in the result: levels are stored
/// smallest first, so an 8K entry served at 4K reads 21 of its 85 MB. Every offset and size is
/// checked against the file, so a damaged entry is an error, not a panic. The renderer reads the
/// files itself; the tests read what a cook wrote with this.
#[cfg(test)]
fn read_levels(path: &Path, max: u32) -> Result<(Vec<u8>, (u32, u32)), String> {
    let Ktx2Index { mut file, vk, w, h, supercompression, levels, dfd, kvd } = read_index(path)?;
    let count = levels.len();
    let mut skip = 0usize;
    while skip + 1 < count {
        let (lw, lh) = ((w >> skip).max(1), (h >> skip).max(1));
        let (nw, nh) = ((w >> (skip + 1)).max(1), (h >> (skip + 1)).max(1));
        if lw.max(lh) <= max || nw % 4 != 0 || nh % 4 != 0 {
            break;
        }
        skip += 1;
    }
    if skip == 0 {
        // nothing to drop: the file is the answer, in one read
        drop(file);
        return Ok((fs::read(path).map_err(|e| e.to_string())?, (w, h)));
    }
    let kept = &levels[skip..];
    let lens: Vec<(usize, usize)> = kept.iter().map(|l| (l.1, l.2)).collect();
    let (mut out, offsets) = ktx2_head(vk, (w >> skip).max(1), (h >> skip).max(1), &dfd, &kvd, &lens, supercompression);
    let end = offsets.first().map_or(out.len(), |o| o + lens[0].0);
    out.resize(end, 0);
    for (&(off, len, _), &at) in kept.iter().zip(&offsets) {
        file.seek(SeekFrom::Start(off)).and_then(|_| file.read_exact(&mut out[at..at + len])).map_err(|e| e.to_string())?;
    }
    Ok((out, (w, h)))
}

/// A cached KTX2's header and level index, read and checked, with the file left open on it. The app
/// only checks an entry with it (`cooked_checked`); the tests read the levels it finds.
#[cfg_attr(not(test), allow(dead_code))]
struct Ktx2Index {
    file: fs::File,
    vk: u32,
    w: u32,
    h: u32,
    supercompression: u32,
    /// Each level's (offset, stored length, uncompressed length), base first.
    levels: Vec<(u64, usize, usize)>,
    dfd: Vec<u8>,
    kvd: Vec<u8>,
}

/// Reads a cached KTX2's header, level index, data format descriptor and key/values, a few hundred
/// bytes, checking every offset and size against the file: each level must be the size its format
/// makes it (before supercompression) and lie inside the file. A damaged entry is an error, not a panic, and nothing is allocated
/// for a length the file can't hold.
fn read_index(path: &Path) -> Result<Ktx2Index, String> {
    let mut f = fs::File::open(path).map_err(|e| e.to_string())?;
    let file_len = f.metadata().map_err(|e| e.to_string())?.len();
    let mut read_at = |at: u64, len: usize| -> Result<Vec<u8>, String> {
        if at.checked_add(len as u64).is_none_or(|end| end > file_len) {
            return Err(format!("{len} bytes at {at} run past the end ({file_len} bytes)"));
        }
        let mut b = vec![0u8; len];
        f.seek(SeekFrom::Start(at)).and_then(|_| f.read_exact(&mut b)).map_err(|e| e.to_string())?;
        Ok(b)
    };
    let head = read_at(0, HEADER_LEN)?;
    let vk = u32_at(&head, 12);
    if head[..12] != KTX2_ID || ![VK_FORMAT_BC7_UNORM, VK_FORMAT_BC7_SRGB, VK_FORMAT_BC4_UNORM, VK_FORMAT_BC5_UNORM].contains(&vk) {
        return Err("not a cooked KTX2 file".into());
    }
    let (w, h, count, supercompression) = (u32_at(&head, 20), u32_at(&head, 24), u32_at(&head, 40) as usize, u32_at(&head, 44));
    if w == 0 || h == 0 || !(1..=32).contains(&count) {
        return Err(format!("bad header: {w}x{h}, {count} levels"));
    }
    if supercompression != SUPERCOMPRESSION_NONE && supercompression != SUPERCOMPRESSION_ZSTD {
        return Err(format!("supercompression scheme {supercompression}"));
    }
    let index = read_at(HEADER_LEN as u64, count * 24)?;
    let dfd = read_at(u32_at(&head, 48) as u64, u32_at(&head, 52) as usize)?;
    let kvd = read_at(u32_at(&head, 56) as u64, u32_at(&head, 60) as usize)?;
    // each level where the index says, as long as its format makes a level that size
    let mut levels = Vec::with_capacity(count);
    for i in 0..count {
        let (off, stored, len) = (u64_at(&index, i * 24), u64_at(&index, i * 24 + 8), u64_at(&index, i * 24 + 16));
        let (lw, lh) = ((w >> i).max(1) as u64, (h >> i).max(1) as u64);
        let block_bytes = if vk == VK_FORMAT_BC4_UNORM { 8 } else { 16 };
        if len != lw.div_ceil(4) * lh.div_ceil(4) * block_bytes
            || (supercompression == SUPERCOMPRESSION_NONE && stored != len)
            || off.checked_add(stored).is_none_or(|end| end > file_len)
        {
            return Err(format!("level {i}: {stored} bytes at {off} don't fit a {lw}x{lh} level in {file_len} bytes"));
        }
        levels.push((off, stored as usize, len as usize));
    }
    Ok(Ktx2Index { file: f, vk, w, h, supercompression, levels, dfd, kvd })
}

/// The cache's size cap from the setting (`textureCacheGb`, GB): the default without one, and
/// kept between 1 GB and 1 TB.
pub fn cap_from_setting(gb: Option<f64>) -> u64 {
    match gb {
        Some(g) if g.is_finite() => (g.clamp(1.0, 1024.0) * (1u64 << 30) as f64) as u64,
        _ => DEFAULT_CAP_BYTES,
    }
}

/// The folder of its own the cache gets inside one the setting names.
const OWN_FOLDER: &str = "fv-texture-cache";

/// Where the cache lives: beside the library (`default`), or in a folder of its own inside the
/// one the setting names (`textureCacheDir`), so it never mixes with what else is there.
pub fn dir_from_setting(default: PathBuf, chosen: Option<&str>) -> PathBuf {
    match chosen.map(str::trim).filter(|c| !c.is_empty()) {
        Some(c) => PathBuf::from(c).join(OWN_FOLDER),
        None => default,
    }
}

/// The folder the cache was in when the app last started (`remember_dir` wrote it to `marker`),
/// when that was a folder of its own in one the setting named and the cache is now elsewhere: what
/// is left there is moved or deleted, not left to fill that drive. Never `dir`, nor a folder that
/// holds it or that it holds.
pub fn previous_dir(marker: &Path, dir: &Path) -> Option<PathBuf> {
    let last = PathBuf::from(fs::read_to_string(marker).ok()?.trim());
    let same = |a: &Path, b: &Path| a == b || dunce::canonicalize(a).ok().is_some_and(|a| dunce::canonicalize(b).is_ok_and(|b| a == b));
    let ours = last.file_name().is_some_and(|n| n == OWN_FOLDER);
    (ours && !same(&last, dir) && !dir.starts_with(&last) && !last.starts_with(dir)).then_some(last)
}

/// Notes the folder the cache is in, for `previous_dir` at the next start.
pub fn remember_dir(marker: &Path, dir: &Path) {
    if let Some(parent) = marker.parent() {
        let _ = fs::create_dir_all(parent);
    }
    let _ = fs::write(marker, dir.to_string_lossy().as_bytes());
}

#[cfg(test)]
mod tests {
    #[test]
    fn the_cache_settings_read_as_a_cap_and_a_place() {
        use super::*;
        assert_eq!(cap_from_setting(None), DEFAULT_CAP_BYTES);
        assert_eq!(cap_from_setting(Some(5.0)), 5 << 30);
        assert_eq!(cap_from_setting(Some(0.1)), 1 << 30);
        assert_eq!(cap_from_setting(Some(1e9)), 1024 << 30);
        assert_eq!(cap_from_setting(Some(f64::NAN)), DEFAULT_CAP_BYTES);
        let d = PathBuf::from("lib/.cache/textures");
        assert_eq!(dir_from_setting(d.clone(), None), d);
        assert_eq!(dir_from_setting(d.clone(), Some("  ")), d);
        assert_eq!(dir_from_setting(d, Some("D:/Cache")), PathBuf::from("D:/Cache").join("fv-texture-cache"));
    }

    /// Moved from one chosen folder to another, or back beside the library: the one it was in is
    /// found at the next start. Nothing is found the first time, when it has not moved, or when
    /// the note names a folder that is not the cache's own.
    #[test]
    fn the_folder_the_cache_was_in_is_found_once_it_moves() {
        use super::*;
        let dir = std::env::temp_dir().join(format!("fv texcache moved {}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        let marker = dir.join("config/texture-cache-dir.txt");
        let beside = dir.join("assets/.cache/textures");
        let a = dir_from_setting(beside.clone(), Some(dir.join("A").to_str().unwrap()));
        let b = dir_from_setting(beside.clone(), Some(dir.join("B").to_str().unwrap()));
        assert_eq!(previous_dir(&marker, &a), None, "no note yet");
        remember_dir(&marker, &a);
        assert_eq!(previous_dir(&marker, &a), None, "not moved");
        assert_eq!(previous_dir(&marker, &b), Some(a.clone()));
        assert_eq!(previous_dir(&marker, &beside), Some(a.clone()));
        // a chosen folder inside the cache's own, or holding it, is left alone
        assert_eq!(previous_dir(&marker, &a.join(OWN_FOLDER)), None);
        remember_dir(&marker, &beside);
        assert_eq!(previous_dir(&marker, &a), None, "beside the library is moved by the start-up as before");
        remember_dir(&marker, &dir.join("Somewhere"));
        assert_eq!(previous_dir(&marker, &a), None, "only a folder of the cache's own");
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn a_lowered_cap_trims_the_cache_now() {
        use super::*;
        let dir = std::env::temp_dir().join(format!("fv texcache trim {}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let cache = TexCache::new(dir.clone());
        // three cooked entries of 1 MB, as entries() counts them
        for i in 0..3 {
            fs::write(dir.join(format!("{i:032x}.ktx2")), vec![0u8; 1 << 20]).unwrap();
        }
        let (files, bytes) = cache.usage();
        assert_eq!(files, 3, "the test's files are not counted as entries");
        cache.set_cap(bytes * 2);
        cache.trim();
        assert_eq!(cache.usage().0, 3);
        cache.set_cap(bytes / 2);
        cache.trim();
        assert!(cache.usage().1 <= bytes / 2 / 10 * 9, "{:?}", cache.usage());
        let _ = fs::remove_dir_all(&dir);
    }

    use super::*;
    use image::RgbaImage;

    #[test]
    fn base_sizes() {
        assert_eq!(base_size(4096, 4096), (4096, 4096));
        assert_eq!(base_size(2500, 2500), (2496, 2496));
        assert_eq!(base_size(415, 2000), (416, 2016));
        assert_eq!(base_size(16384, 8192), (8192, 4096));
        assert_eq!(base_size(30, 6), (32, 8));
        assert_eq!(base_size(1, 1), (4, 4));
    }

    /// A height step: the normal leans away from the rise, towards -x for a rise along +x, and
    /// green follows the flip rule (a rise down the image gives green below 128 when flipped).
    #[test]
    fn bump_normals_lean_downhill() {
        let w = 8;
        // 0 on the left half, 255 on the right half; 0 in the top half, 255 in the bottom half
        let img = RgbaImage::from_fn(w, w, |x, y| {
            let v = if x >= w / 2 { 255 } else { 0 };
            let hv = if y >= w / 2 { 255 } else { 0 };
            image::Rgba([v.max(hv), v.max(hv), v.max(hv), 255])
        });
        let flat = RgbaImage::from_pixel(4, 4, image::Rgba([90, 90, 90, 255]));
        assert_eq!(bump_to_normal(&flat, true, None).get_pixel(1, 1).0, [128, 128, 255, 255]);
        // a flat detail leaves a unit base normal; strength 0 does too, whatever the detail
        let base = RgbaImage::from_pixel(2, 2, image::Rgba([255, 128, 128, 255]));
        let detail = RgbaImage::from_pixel(2, 2, image::Rgba([128, 128, 255, 255]));
        let kept = reoriented_normals(&base, &detail, 1.0).get_pixel(0, 0).0;
        assert!(kept[0].abs_diff(255) <= 1 && kept[1].abs_diff(128) <= 1 && kept[2].abs_diff(128) <= 1, "{kept:?}");
        let tilted = RgbaImage::from_pixel(2, 2, image::Rgba([255, 40, 40, 255]));
        let off = reoriented_normals(&base, &tilted, 0.0).get_pixel(0, 0).0;
        assert!(off[0].abs_diff(255) <= 1 && off[1].abs_diff(128) <= 1 && off[2].abs_diff(128) <= 1, "{off:?}");
        let n = bump_to_normal(&img, true, None);
        // at the vertical edge (x = 3 -> 4) in the top rows: slope along +x only
        let p = n.get_pixel(3, 1).0;
        assert!(p[0] < 128 && p[1] == 128 && p[2] < 255, "{p:?}");
        assert_eq!(n.get_pixel(4, 1).0, p);
        // at the horizontal edge (y = 3 -> 4) in the left columns: a rise down the image
        let q = n.get_pixel(1, 3).0;
        assert!(q[0] == 128 && q[1] < 128, "{q:?}");
        let r = bump_to_normal(&img, false, None).get_pixel(1, 3).0;
        assert!(r[1] > 128 && (r[1] as i32 + q[1] as i32 - 255).abs() <= 1, "{r:?} vs {q:?}");
        // rows wrap: the bottom row sees the top row as its neighbour and leans back up
        assert!(n.get_pixel(1, 7).0[1] > 128);
    }

    #[test]
    fn a_bump_height_gives_the_same_slope_at_any_resolution() {
        // one ramp across u at two resolutions: the same rise per UV unit, so the same normal
        let ramp = |w: u32| RgbaImage::from_fn(w, 4, |x, _| {
            let v = (x as f32 / w as f32 * 128.0).round() as u8;
            image::Rgba([v, v, v, 255])
        });
        let (lo, hi) = (bump_to_normal(&ramp(32), true, Some(0.01)), bump_to_normal(&ramp(64), true, Some(0.01)));
        let (a, b) = (lo.get_pixel(16, 1).0, hi.get_pixel(32, 1).0);
        assert!(a[0] < 128 && a[0].abs_diff(b[0]) <= 1, "{a:?} vs {b:?}");
        // the fixed slope per texel halves it at twice the texels
        let (c, d) = (bump_to_normal(&ramp(32), true, None).get_pixel(16, 1).0, bump_to_normal(&ramp(64), true, None).get_pixel(32, 1).0);
        assert!(d[0] > c[0] + 2, "{c:?} vs {d:?}");
    }

    #[test]
    fn a_displacement_under_a_bump_adds_its_slope() {
        // DAZ's Displacement Strength map under its bump (Compose::displacement): the heights add, each
        // at its own range, so a flat bump leaves the displacement's own slope, two ramps the sum of theirs
        let ramp = RgbaImage::from_fn(32, 4, |x, _| {
            let v = (x as f32 / 32.0 * 128.0).round() as u8;
            image::Rgba([v, v, v, 255])
        });
        let flat = RgbaImage::from_pixel(32, 4, image::Rgba([90, 90, 90, 255]));
        let at = |img: &RgbaImage| img.get_pixel(16, 1).0;
        assert_eq!(at(&summed_bump_to_normal(&flat, 0.01, &ramp, 0.02, true)), at(&bump_to_normal(&ramp, true, Some(0.02))));
        assert_eq!(at(&summed_bump_to_normal(&ramp, 0.01, &flat, 0.02, true)), at(&bump_to_normal(&ramp, true, Some(0.01))));
        let both = at(&summed_bump_to_normal(&ramp, 0.01, &ramp, 0.02, true));
        assert!(both[0].abs_diff(at(&bump_to_normal(&ramp, true, Some(0.03)))[0]) <= 1, "{both:?}");
        // the normal leans away from the rise (red under half), more than the bump's alone
        assert!(both[0] < at(&bump_to_normal(&ramp, true, Some(0.01)))[0], "{both:?}");
    }

    #[test]
    fn a_displacement_is_in_the_cook_key() {
        let dir = std::env::temp_dir().join(format!("fv-texcache-disp-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let (bump, under) = (dir.join("bump.png"), dir.join("disp.png"));
        RgbaImage::from_pixel(8, 8, image::Rgba([90, 90, 90, 255])).save(&bump).unwrap();
        RgbaImage::from_fn(8, 8, |x, _| image::Rgba([x as u8 * 30, x as u8 * 30, x as u8 * 30, 255])).save(&under).unwrap();
        let meta = std::fs::metadata(&bump).unwrap();
        let opts = |height: Option<f32>| CookOptions {
            channels: Channels::BumpNormal,
            bump_height: Some(0.01),
            compose: Compose { displacement: height.map(|height| HeightLayer { path: under.clone(), height }), ..Default::default() },
            ..Default::default()
        };
        let keys: Vec<_> = [None, Some(0.02), Some(0.03)].into_iter().map(|h| entry_key(&bump, &meta, &opts(h)).unwrap()).collect();
        assert!(keys[0] != keys[1] && keys[1] != keys[2], "{keys:?}");
        // and the cook takes it: the flat bump's normal is flat, with the ramp under it no longer
        assert!(cook(&bump, &opts(None)).unwrap() != cook(&bump, &opts(Some(0.02))).unwrap());
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn weights_sum_to_one() {
        for (s, d) in [(8, 4), (625, 312), (3, 1), (1, 1)] {
            for taps in area_weights(s, d) {
                let sum: f32 = taps.iter().map(|t| t.1).sum();
                assert!((sum - 1.0).abs() < 1e-5, "{s}->{d}: {sum}");
            }
        }
    }

    /// The base resize filters as the mips do: in linear light for colour, so a fine black and
    /// white pattern averages to sRGB 188 (linear 0.5), not 128; data stays linear; a flat image
    /// stays flat whether shrunk or enlarged; and an exact halving gives the first mip's bytes.
    #[test]
    fn resizes_like_the_mips() {
        let checker = RgbaImage::from_fn(64, 32, |x, y| if (x + y) % 2 == 0 { image::Rgba([0, 0, 0, 255]) } else { image::Rgba([255, 255, 255, 255]) });
        assert_eq!(resize(&checker, 32, 16, true).get_pixel(5, 7).0, [188, 188, 188, 255]);
        assert_eq!(resize(&checker, 32, 16, false).get_pixel(5, 7).0, [128, 128, 128, 255]);
        let flat = RgbaImage::from_pixel(100, 60, image::Rgba([200, 100, 50, 77]));
        for (w, h) in [(96, 64), (33, 17), (128, 7)] {
            let r = resize(&flat, w, h, true);
            assert!(r.pixels().all(|p| p.0 == [200, 100, 50, 77]), "{w}x{h}");
        }
        let img = RgbaImage::from_fn(50, 30, |x, y| image::Rgba([(x * 5) as u8, (y * 8) as u8, ((x * y) % 256) as u8, (255 - x * 3) as u8]));
        for srgb in [false, true] {
            let lut = decode_lut(srgb);
            let raw = img.as_raw();
            let mip = downsample(|i| if i % 4 == 3 { raw[i] as f32 / 255.0 } else { lut[raw[i] as usize] }, 50, 30, 25, 15, srgb);
            assert_eq!(resize(&img, 25, 15, srgb).into_raw(), to_bytes(&mip, srgb));
        }
    }

    /// Hair-like colour: where only some texels are opaque, a colour texture's smaller versions
    /// keep their colour instead of mixing in the transparent texels' (here green); alpha is a
    /// plain average, and where nothing is opaque the colour is too. Data maps aren't weighted.
    #[test]
    fn colour_follows_alpha() {
        const BROWN: [u8; 4] = [120, 70, 30, 255];
        const GREEN: [u8; 4] = [0, 255, 0, 0];
        // one opaque texel in each 2x2
        let strands = RgbaImage::from_fn(64, 64, |x, y| image::Rgba(if x % 2 == 0 && y % 2 == 0 { BROWN } else { GREEN }));
        let p = resize(&strands, 32, 32, true).get_pixel(3, 9).0;
        assert_eq!(p, [120, 70, 30, 64]);
        let data = resize(&strands, 32, 32, false).get_pixel(3, 9).0;
        assert_eq!(data, [30, 209, 8, 64]);
        let clear = RgbaImage::from_pixel(8, 8, image::Rgba([10, 20, 30, 0]));
        assert_eq!(resize(&clear, 3, 3, true).get_pixel(1, 1).0, [10, 20, 30, 0]);

        // and through a cook: the first mip of the KTX2, BC7-decoded
        let dir = std::env::temp_dir().join("fv texcache alpha");
        fs::create_dir_all(&dir).unwrap();
        let src = dir.join("strands.png");
        strands.save(&src).unwrap();
        let ktx = cook(&src, &CookOptions { srgb: true, ..Default::default() }).unwrap();
        let mut px = vec![0u32; 32 * 32];
        decode_cooked(&ktx, 1, 32, 32, &mut px);
        for &q in &px {
            // BGRA
            let c = [(q >> 16) as u8, (q >> 8) as u8, q as u8, (q >> 24) as u8];
            assert!(c.iter().zip([120, 70, 30, 64]).all(|(a, b)| a.abs_diff(b) <= 3), "{c:?}");
        }
    }

    /// Cook slots go by size: a cook as heavy as all of them runs when nothing else does, and a
    /// heavy one waits until enough are free.
    #[test]
    fn slots_go_by_weight() {
        use std::sync::atomic::{AtomicBool, Ordering};
        let dir = std::env::temp_dir().join("fv texcache slots");
        fs::create_dir_all(&dir).unwrap();
        // the size comes from the header: a bitmap's is enough
        let header = |w: u32, h: u32| {
            let p = dir.join(format!("{w}x{h}.bmp"));
            let mut b = b"BM".to_vec();
            b.extend((54 + w * h * 4).to_le_bytes());
            b.extend([0u8; 4]);
            b.extend(54u32.to_le_bytes());
            b.extend(40u32.to_le_bytes());
            b.extend(w.to_le_bytes());
            b.extend(h.to_le_bytes());
            b.extend(1u16.to_le_bytes());
            b.extend(32u16.to_le_bytes());
            b.extend([0u8; 24]);
            fs::write(&p, b).unwrap();
            p
        };
        assert_eq!(cook_weight(&header(2048, 2048)), 1);
        assert_eq!(cook_weight(&header(4096, 4096)), 1);
        assert_eq!(cook_weight(&header(4096, 4097)), 2);
        assert_eq!(cook_weight(&header(8192, 8192)), 4);
        assert_eq!(cook_weight(&header(16384, 16384)), MAX_COOKS);
        assert_eq!(cook_weight(&dir.join("missing.png")), 1);

        let cache = TexCache::new(dir.join("cache"));
        drop(cache.slot(MAX_COOKS));
        let held = cache.slot(MAX_COOKS - 2);
        let light = cache.slot(1);
        let got = AtomicBool::new(false);
        std::thread::scope(|s| {
            s.spawn(|| {
                let _heavy = cache.slot(4);
                got.store(true, Ordering::SeqCst);
            });
            std::thread::sleep(std::time::Duration::from_millis(100));
            assert!(!got.load(Ordering::SeqCst), "fits in the free slot");
            drop(light);
            std::thread::sleep(std::time::Duration::from_millis(100));
            assert!(!got.load(Ordering::SeqCst), "fits in two free slots");
            drop(held);
        });
        assert!(got.load(Ordering::SeqCst));
        assert_eq!(*cache.slots.0.lock().unwrap(), 0);

        // a cook that fails (not an image) leaves no lock behind for its key
        let bad = dir.join("not an image.png");
        fs::write(&bad, b"text").unwrap();
        assert!(cache.cooked(&bad, &CookOptions::default()).is_err());
        assert!(cache.cooking.lock().unwrap().is_empty());
    }

    /// Clear goes past an entry it can't delete (the renderer has it open), and says how many stayed.
    #[cfg(windows)]
    #[test]
    fn clear_deletes_what_it_can_and_counts_the_rest() {
        use std::os::windows::fs::OpenOptionsExt;
        let dir = std::env::temp_dir().join(format!("fv texcache clear held {}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let names = ["a.ktx2", "b.ktx2", "c.ktx2"];
        for n in names {
            fs::write(dir.join(n), b"x").unwrap();
        }
        let cache = TexCache::new(dir.clone());
        // shared for reading only, as the renderer's reader opens it: no delete while it is open
        let held = fs::File::options().read(true).share_mode(1).open(dir.join("a.ktx2")).unwrap();
        let err = cache.clear().unwrap_err();
        assert!(err.starts_with("1 file in use stayed"), "{err}");
        assert!(dir.join("a.ktx2").exists() && !dir.join("b.ktx2").exists() && !dir.join("c.ktx2").exists());
        assert_eq!(cache.measured_total(), 1);
        drop(held);
        cache.clear().unwrap();
        assert_eq!(cache.usage(), (0, 0));
        let _ = fs::remove_dir_all(&dir);
    }

    /// Interrupted writes' temporary files go when the cache opens, unless they are recent enough
    /// to be another instance's write in flight; cooked entries and other files stay.
    #[test]
    fn sweeps_stale_tmp_files() {
        let dir = std::env::temp_dir().join("fv texcache tmp sweep");
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let stale = dir.join("abc.tmp4242");
        let fresh = dir.join("def.tmp4243");
        let entry = dir.join("abc.ktx2");
        let other = dir.join("notes.tmpfile");
        for p in [&stale, &fresh, &entry, &other] {
            fs::write(p, b"x").unwrap();
        }
        let hour_ago = SystemTime::now() - std::time::Duration::from_secs(3600);
        fs::File::options().write(true).open(&stale).unwrap().set_modified(hour_ago).unwrap();

        let cache = TexCache::new(dir.clone());
        assert!(!stale.exists(), "an interrupted write's file is swept");
        assert!(fresh.exists(), "a write that may be in flight stays");
        assert!(entry.exists() && other.exists());

        // Clear takes the entries and the stale leftovers, never a recent write
        fs::write(&stale, b"x").unwrap();
        fs::File::options().write(true).open(&stale).unwrap().set_modified(hour_ago).unwrap();
        cache.clear().unwrap();
        assert!(!stale.exists() && !entry.exists());
        assert!(fresh.exists() && other.exists());
        let _ = fs::remove_dir_all(&dir);
    }

    /// Stage timings and BC7 preset quality for one image:
    /// FV_TEX=<file> cargo test --release --lib texcache::tests::bench -- --ignored --nocapture
    #[test]
    #[ignore]
    fn bench() {
        use std::time::Instant;
        let src = std::env::var("FV_TEX").expect("FV_TEX");
        let t = Instant::now();
        let img = ImageReader::open(&src).unwrap().with_guessed_format().unwrap().decode().unwrap().into_rgba8();
        let (w, h) = img.dimensions();
        println!("{w}x{h}: decode {:.0} ms", t.elapsed().as_secs_f64() * 1e3);
        let t = Instant::now();
        let _ = cook(Path::new(&src), &CookOptions { srgb: true, flip: true, ..Default::default() }).unwrap();
        println!("whole cook {:.0} ms", t.elapsed().as_secs_f64() * 1e3);
        let psnr = |blocks: &[u8], bc1: bool| {
            let mut out = vec![0u32; (w * h) as usize];
            if bc1 {
                texture2ddecoder::decode_bc1(blocks, w as usize, h as usize, &mut out).unwrap();
            } else {
                texture2ddecoder::decode_bc7(blocks, w as usize, h as usize, &mut out).unwrap();
            }
            let mut se = 0f64;
            for (p, s) in out.iter().zip(img.pixels()) {
                // decoder packs BGRA as 0xAARRGGBB
                let d = [(p >> 16) & 255, (p >> 8) & 255, p & 255];
                for (dc, sc) in d.iter().zip(s.0) {
                    let e = *dc as f64 - sc as f64;
                    se += e * e;
                }
            }
            let mse = se / (w * h * 3) as f64;
            10.0 * (255.0f64 * 255.0 / mse).log10()
        };
        use intel_tex_2::bc7;
        for (name, s) in [("ultra_fast", bc7::opaque_ultra_fast_settings()), ("very_fast", bc7::opaque_very_fast_settings()), ("fast", bc7::opaque_fast_settings()), ("basic", bc7::opaque_basic_settings())] {
            let surface = intel_tex_2::RgbaSurface { data: img.as_raw(), width: w, height: h, stride: w * 4 };
            let t = Instant::now();
            let one = bc7::compress_blocks(&s, &surface);
            let single = t.elapsed().as_secs_f64();
            println!("bc7 {name:10} 1 thread {:6.0} ms ({:5.1} Mpx/s)  PSNR {:.2} dB", single * 1e3, (w * h) as f64 / single / 1e6, psnr(&one, false));
        }
        let surface = intel_tex_2::RgbaSurface { data: img.as_raw(), width: w, height: h, stride: w * 4 };
        let t = Instant::now();
        let one = intel_tex_2::bc1::compress_blocks(&surface);
        let single = t.elapsed().as_secs_f64();
        println!("bc1            1 thread {:6.0} ms ({:5.1} Mpx/s)  PSNR {:.2} dB", single * 1e3, (w * h) as f64 / single / 1e6, psnr(&one, true));
        let t = Instant::now();
        let _ = encode_bc7(img.as_raw(), w, h, false, false);
        println!("bc7 ultra fast, all cores: {:.0} ms", t.elapsed().as_secs_f64() * 1e3);
    }

    /// A normal map's base level encoded on one thread, at BC7's best preset and as BC5:
    /// FV_TEX=<file> cargo test --lib texcache::tests::bench_normals -- --ignored --nocapture
    /// The ISPC kernels are native code, so a debug build times them as a release one does.
    #[test]
    #[ignore]
    fn bench_normals() {
        use std::time::Instant;
        let src = std::env::var("FV_TEX").expect("FV_TEX");
        let img = ImageReader::open(&src).unwrap().with_guessed_format().unwrap().decode().unwrap().into_rgba8();
        let (w, h) = img.dimensions();
        let surface = intel_tex_2::RgbaSurface { data: img.as_raw(), width: w, height: h, stride: w * 4 };
        let t = Instant::now();
        let _ = intel_tex_2::bc7::compress_blocks(&intel_tex_2::bc7::opaque_basic_settings(), &surface);
        let bc7 = t.elapsed().as_secs_f64();
        let xy: Vec<u8> = img.pixels().flat_map(|p| unit_xy(&p.0)).collect();
        let t = Instant::now();
        let _ = intel_tex_2::bc5::compress_blocks(&intel_tex_2::RgSurface { data: &xy, width: w, height: h, stride: w * 2 });
        let bc5 = t.elapsed().as_secs_f64();
        println!("{w}x{h}, one thread: BC7 basic {:.0} ms, BC5 {:.0} ms ({:.0}x)", bc7 * 1e3, bc5 * 1e3, bc7 / bc5);
    }

    /// A map of one grey is cooked to BC4 with a swizzle putting the grey back where it was; it survives
    /// the read that takes its top levels off. Colour stays BC7, and so does any map with two greys in it.
    #[test]
    fn a_map_of_one_grey_is_half_the_size() {
        let dir = std::env::temp_dir().join(format!("fv texcache grey {}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        let src = dir.join("grey.png");
        RgbaImage::from_fn(64, 64, |x, y| {
            let v = ((x * 3 + y * 2) % 256) as u8;
            image::Rgba([v, v, v, 255])
        })
        .save(&src)
        .unwrap();
        let swizzle_of = |ktx: &[u8]| {
            let (at, len) = (u32_at(ktx, 56) as usize, u32_at(ktx, 60) as usize);
            let kvd = &ktx[at..at + len];
            let key = b"KTXswizzle\0";
            kvd.windows(key.len()).position(|w| w == key).map(|p| String::from_utf8_lossy(&kvd[p + key.len()..p + key.len() + 4]).to_string())
        };
        let plain = CookOptions::default();
        let grey = cook(&src, &plain).unwrap();
        assert_eq!(u32_at(&grey, 12), VK_FORMAT_BC4_UNORM);
        assert_eq!(swizzle_of(&grey).as_deref(), Some("rrr1"));
        assert_eq!(level(&grey, 0).len(), 16 * 16 * 8, "half of BC7's 16 a block");
        // as a colour map it needs sRGB, which BC4 has not
        assert_eq!(u32_at(&cook(&src, &CookOptions { srgb: true, ..Default::default() }).unwrap(), 12), VK_FORMAT_BC7_SRGB);
        // roughness and full metalness: green the grey, blue full
        let mr = cook(&src, &CookOptions { channels: Channels::RoughnessMetal, ..Default::default() }).unwrap();
        assert_eq!(u32_at(&mr, 12), VK_FORMAT_BC4_UNORM);
        assert_eq!(swizzle_of(&mr).as_deref(), Some("rr11"));
        // a metal map: its grey in blue
        let metal = cook(&src, &CookOptions { channels: Channels::Metal, ..Default::default() }).unwrap();
        assert_eq!(swizzle_of(&metal).as_deref(), Some("11r1"));
        // a weight in all four channels
        let weight = cook(&src, &CookOptions { channels: Channels::Weight, ..Default::default() }).unwrap();
        assert_eq!(swizzle_of(&weight).as_deref(), Some("rrrr"));
        // its grey back as it was, near enough
        let mut px = vec![0u32; 64 * 64];
        texture2ddecoder::decode_bc4(&level(&grey, 0), 64, 64, &mut px).unwrap();
        for (i, p) in px.iter().enumerate() {
            let want = ((i % 64) * 3 + (i / 64) * 2) % 256;
            let got = ((p >> 16) & 255) as i32;
            assert!((got - want as i32).abs() <= 32, "{i}: {got} against {want}");
        }
        // what takes the top levels off reads it
        let file = dir.join("grey.ktx2");
        fs::write(&file, &grey).unwrap();
        let (t, _) = read_levels(&file, 16).unwrap();
        assert_eq!((u32_at(&t, 12), u32_at(&t, 20)), (VK_FORMAT_BC4_UNORM, 16));
        // two greys stay BC7
        let two = dir.join("two.png");
        RgbaImage::from_fn(64, 64, |x, y| image::Rgba([(x * 3) as u8, (y * 3) as u8, 0, 255])).save(&two).unwrap();
        assert_eq!(u32_at(&cook(&two, &plain).unwrap(), 12), VK_FORMAT_BC7_UNORM);
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn cook_and_trim() {
        let dir = std::env::temp_dir().join("fv texcache test");
        fs::create_dir_all(&dir).unwrap();
        let src = dir.join("grad.png");
        let img = RgbaImage::from_fn(256, 128, |x, y| image::Rgba([x as u8, y as u8 * 2, 128, 255]));
        img.save(&src).unwrap();
        let ktx = cook(&src, &CookOptions { srgb: true, flip: true, ..Default::default() }).unwrap();
        assert_eq!(&ktx[..12], &KTX2_ID);
        assert_eq!((u32_at(&ktx, 12), u32_at(&ktx, 20), u32_at(&ktx, 24), u32_at(&ktx, 40)), (VK_FORMAT_BC7_SRGB, 256, 128, 9));
        // level 0 is 64x32 blocks of 16 bytes, zstd-compressed
        assert_eq!(u32_at(&ktx, 44), SUPERCOMPRESSION_ZSTD);
        assert_eq!(u64_at(&ktx, HEADER_LEN + 16), 64 * 32 * 16);
        assert_eq!(level(&ktx, 0).len(), 64 * 32 * 16);
        let file = dir.join("grad.ktx2");
        fs::write(&file, &ktx).unwrap();
        // nothing to drop: the file as it is
        assert_eq!(read_levels(&file, 4096).unwrap(), (ktx.clone(), (256, 128)));
        let (t, full) = read_levels(&file, 64).unwrap();
        assert_eq!(full, (256, 128));
        assert_eq!((u32_at(&t, 20), u32_at(&t, 24), u32_at(&t, 40)), (64, 32, 7));
        assert_eq!(u64_at(&t, HEADER_LEN + 16), 16 * 8 * 16);
        // the kept levels are the same bytes, still compressed
        assert_eq!(u32_at(&t, 44), SUPERCOMPRESSION_ZSTD);
        assert_eq!(level(&t, 0), level(&ktx, 2));
        assert_eq!(level(&t, 6), level(&ktx, 8));
        // levels stay when the one below isn't whole 4x4 blocks: 40x20 can't become 20x10
        let odd = dir.join("odd.png");
        RgbaImage::from_pixel(40, 20, image::Rgba([9, 9, 9, 255])).save(&odd).unwrap();
        fs::write(&file, cook(&odd, &CookOptions::default()).unwrap()).unwrap();
        let (t, _) = read_levels(&file, 8).unwrap();
        assert_eq!((u32_at(&t, 20), u32_at(&t, 24)), (40, 20));

        let cache = TexCache::new(dir.join("cache"));
        cache.clear().unwrap();
        // what this session handed out stays, however far over the cap; the next session's cap holds
        let other = dir.join("other.png");
        RgbaImage::from_pixel(64, 64, image::Rgba([1, 2, 3, 255])).save(&other).unwrap();
        let first = cache.cooked(&src, &CookOptions::default()).unwrap();
        cache.cap_bytes.store(1, Ordering::Relaxed);
        let second = cache.cooked(&other, &CookOptions::default()).unwrap();
        assert!(first.exists() && second.exists());
        let session = TexCache::new(dir.join("cache"));
        session.cap_bytes.store(1, Ordering::Relaxed);
        let third = session.cooked(&other, &CookOptions { srgb: true, ..Default::default() }).unwrap();
        assert!(third.exists());
        assert!(!first.exists() && !second.exists());
        session.clear().unwrap();
        cache.cap_bytes.store(u64::MAX, Ordering::Relaxed);
        let p1 = cache.cooked(&src, &CookOptions::default()).unwrap();
        let p2 = cache.cooked(&src, &CookOptions::default()).unwrap();
        assert_eq!(p1, p2);
        assert_eq!(cache.usage().0, 1);
        cache.clear().unwrap();
        assert_eq!(cache.usage().0, 0);
    }

    /// Normal maps (asked for with `nm=1`, or the RTX export's normal map variants) cook to BC5, and
    /// one whose length the renderer reads (`nl=1`) to BC7 at its best preset: on a pore normal map
    /// either bends the normals far less than the fast preset colour maps use. Each flag makes an
    /// entry of its own.
    #[test]
    fn normal_maps_compress_finely() {
        let dir = std::env::temp_dir().join("fv texcache normals");
        fs::create_dir_all(&dir).unwrap();
        let src = dir.join("pores.png");
        // a height field of pores, as a normal map
        let n = 128u32;
        let h = |x: u32, y: u32| {
            let (x, y) = (x as f32, y as f32);
            ((x * 0.9).sin() * (y * 0.7).cos() + (x * 0.31 + y * 0.53).sin() * 0.5 + ((x * 7.3 + y * 3.1).sin() * 43758.5).fract() * 0.4) * 0.6
        };
        let img = RgbaImage::from_fn(n, n, |x, y| {
            let (dx, dy) = (h((x + 1) % n, y) - h((x + n - 1) % n, y), h(x, (y + 1) % n) - h(x, (y + n - 1) % n));
            let l = (dx * dx + dy * dy + 1.0).sqrt();
            let c = |v: f32| ((v * 0.5 + 0.5) * 255.0).round() as u8;
            image::Rgba([c(-dx / l), c(-dy / l), c(1.0 / l), 255])
        });
        img.save(&src).unwrap();
        // mean angle (degrees) between the source normals and the base level's
        let error = |opts: CookOptions| {
            let ktx = cook(&src, &opts).unwrap();
            let mut px = vec![0u32; (n * n) as usize];
            decode_cooked(&ktx, 0, n as usize, n as usize, &mut px);
            let v = |r: u32, g: u32, b: u32| [r as f64 / 127.5 - 1.0, g as f64 / 127.5 - 1.0, b as f64 / 127.5 - 1.0];
            let mut sum = 0.0;
            for (p, s) in px.iter().zip(img.pixels()) {
                let (a, b) = (v((p >> 16) & 255, (p >> 8) & 255, p & 255), v(s.0[0] as u32, s.0[1] as u32, s.0[2] as u32));
                let dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
                let len = (a.iter().map(|x| x * x).sum::<f64>() * b.iter().map(|x| x * x).sum::<f64>()).sqrt();
                sum += (dot / len).clamp(-1.0, 1.0).acos().to_degrees();
            }
            sum / (n * n) as f64
        };
        let normal = CookOptions { normal: true, ..Default::default() };
        let length = CookOptions { normal: true, normal_length: true, ..Default::default() };
        let plain = error(CookOptions::default());
        let (bc5, basic) = (error(normal.clone()), error(length.clone()));
        assert!(bc5 < plain * 0.75, "normal map as BC5 {bc5:.2}° vs {plain:.2}°");
        assert!(basic < plain * 0.75, "normal map at the best BC7 preset {basic:.2}° vs {plain:.2}°");
        assert!(bc5 < basic * 1.25, "BC5 {bc5:.2}° vs BC7's best preset {basic:.2}°");
        let format = |opts: &CookOptions| u32_at(&cook(&src, opts).unwrap(), 12);
        assert_eq!(format(&normal), VK_FORMAT_BC5_UNORM);
        assert_eq!(format(&length), VK_FORMAT_BC7_UNORM);
        assert_eq!(format(&CookOptions { channels: Channels::FlipGreen, ..Default::default() }), VK_FORMAT_BC5_UNORM);
        assert_eq!(format(&CookOptions { channels: Channels::BumpNormal, ..Default::default() }), VK_FORMAT_BC5_UNORM);
        assert_eq!(format(&CookOptions { channels: Channels::BumpNormal, normal_length: true, ..Default::default() }), VK_FORMAT_BC7_UNORM);
        assert!(!CookOptions { channels: Channels::RoughnessMetal, ..Default::default() }.is_normal_map());
        // a BC5 entry is one the cache reads, its levels the size BC5 makes them
        let file = dir.join("pores.ktx2");
        fs::write(&file, cook(&src, &normal).unwrap()).unwrap();
        let index = read_index(&file).unwrap();
        assert_eq!((index.vk, index.levels.len(), index.levels[0].2), (VK_FORMAT_BC5_UNORM, 8, (n * n) as usize));
        let meta = fs::metadata(&src).unwrap();
        let key = |opts: &CookOptions| entry_key(&src, &meta, opts).unwrap();
        assert_ne!(key(&CookOptions::default()), key(&normal));
        assert_ne!(key(&normal), key(&length));
        let _ = fs::remove_dir_all(&dir);
    }

    /// A BC5 mip points where the BC7 one does once it is normalised for shading: the averaged
    /// normals are made unit length before their X and Y are kept. X and Y as they are would rebuild
    /// a Z that tilts each averaged normal toward the surface's.
    #[test]
    fn bc5_mips_keep_the_averaged_direction() {
        let dir = std::env::temp_dir().join("fv texcache bc5 mips");
        fs::create_dir_all(&dir).unwrap();
        let src = dir.join("ridges.png");
        // ridges a texel wide that lean 69° and 11°: level 1 averages each pair of them into a
        // normal 0.88 long, which X and Y as they are would tilt 6° toward the surface's
        let n = 64u32;
        let img = RgbaImage::from_fn(n, n, |x, y| {
            let a = if x % 2 == 0 { 1.2f32 } else { 0.2 } + (y as f32 * 0.05).sin() * 0.1;
            let c = |v: f32| ((v * 0.5 + 0.5) * 255.0).round() as u8;
            image::Rgba([c(a.sin()), c(0.0), c(a.cos()), 255])
        });
        img.save(&src).unwrap();
        let unit = |p: u32| {
            let v = [(p >> 16) & 255, (p >> 8) & 255, p & 255].map(|c| c as f64 / 127.5 - 1.0);
            let l = (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]).sqrt();
            v.map(|c| c / l)
        };
        let decoded = |opts: CookOptions| {
            let mut px = vec![0u32; ((n / 2) * (n / 2)) as usize];
            decode_cooked(&cook(&src, &opts).unwrap(), 1, (n / 2) as usize, (n / 2) as usize, &mut px);
            px.into_iter().map(unit).collect::<Vec<_>>()
        };
        let bc5 = decoded(CookOptions { normal: true, ..Default::default() });
        let bc7 = decoded(CookOptions { normal: true, normal_length: true, ..Default::default() });
        let angle = |a: &[f64; 3], b: &[f64; 3]| (a[0] * b[0] + a[1] * b[1] + a[2] * b[2]).clamp(-1.0, 1.0).acos().to_degrees();
        let mean = bc5.iter().zip(&bc7).map(|(a, b)| angle(a, b)).sum::<f64>() / bc5.len() as f64;
        assert!(mean < 1.5, "BC5's level 1 is {mean:.2}° from BC7's");
        let _ = fs::remove_dir_all(&dir);
    }

    /// A map whose length the renderer reads starts from unit texels, as the shader takes the ones it
    /// bends by: an authored map's short ones (a JPEG's blue drifts) would read as relief. Its mips are
    /// then as short as the normals under them vary: ridges leaning either way by a average to cos a.
    #[test]
    fn length_maps_start_unit_and_shorten_where_they_vary() {
        let dir = std::env::temp_dir().join("fv texcache unit normals");
        fs::create_dir_all(&dir).unwrap();
        let src = dir.join("short ridges.png");
        let (n, a) = (64u32, 0.4f32);
        let img = RgbaImage::from_fn(n, n, |x, _| {
            let lean = if x % 2 == 0 { a } else { -a };
            let c = |v: f32| ((v * 0.5 + 0.5) * 255.0).round() as u8;
            image::Rgba([c(0.9 * lean.sin()), 128, c(0.9 * lean.cos()), 255])
        });
        img.save(&src).unwrap();
        // the renderer's detail map on skin: "ng" and nl=1
        let ktx = cook(&src, &CookOptions { channels: Channels::FlipGreen, normal_length: true, ..Default::default() }).unwrap();
        let mean_length = |level: usize| {
            let side = (n >> level) as usize;
            let mut px = vec![0u32; side * side];
            decode_cooked(&ktx, level, side, side, &mut px);
            let length = |p: &u32| {
                let v = [(p >> 16) & 255, (p >> 8) & 255, p & 255].map(|c| c as f64 / 127.5 - 1.0);
                (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]).sqrt()
            };
            px.iter().map(length).sum::<f64>() / px.len() as f64
        };
        let base = mean_length(0);
        assert!((base - 1.0).abs() < 0.01, "the base's normals are {base:.3} long");
        let averaged = mean_length(1);
        assert!((averaged - (a as f64).cos()).abs() < 0.01, "level 1's mean normals are {averaged:.3} long, not cos a = {:.3}", (a as f64).cos());
        // BC7's own error shortens a texel nothing averaged, which the shader reads as relief. On pores a
        // few texels across it is a sliver of the map's own variance (its last level's): HID Kelly's
        // pore map gave 0.0026 at the base and 0.004-0.006 over the truth to level 4, of 0.041; the
        // micro-relief's 0.0009 of 0.008. Texels unrelated to their neighbours would give most of it.
        let pores = dir.join("pores.png");
        let height = |x: f32, y: f32| (x * 0.9).sin() * (y * 0.7).cos() + (x * 0.31 + y * 0.53).sin() * 0.5;
        RgbaImage::from_fn(n, n, |x, y| {
            let (x, y) = (x as f32, y as f32);
            let (sx, sy) = ((height(x + 0.5, y) - height(x - 0.5, y)) * 0.25, (height(x, y + 0.5) - height(x, y - 0.5)) * 0.25);
            let l = (sx * sx + sy * sy + 1.0).sqrt();
            let c = |v: f32| ((v * 0.5 + 0.5) * 255.0).round() as u8;
            image::Rgba([c(-sx / l), c(-sy / l), c(1.0 / l), 255])
        })
        .save(&pores)
        .unwrap();
        let ktx = cook(&pores, &CookOptions { channels: Channels::FlipGreen, normal_length: true, ..Default::default() }).unwrap();
        let toksvig = |level: usize| {
            let side = (n >> level) as usize;
            let mut px = vec![0u32; side * side];
            decode_cooked(&ktx, level, side, side, &mut px);
            px.iter()
                .map(|p| {
                    let v = [(p >> 16) & 255, (p >> 8) & 255, p & 255].map(|c| c as f64 / 127.5 - 1.0);
                    let len = (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]).sqrt().min(1.0);
                    (1.0 - len) / len
                })
                .sum::<f64>()
                / px.len() as f64
        };
        let (base, whole) = (toksvig(0), toksvig(6));
        assert!(whole > 0.005, "the map's own variance {whole:.4}");
        assert!(base < 0.15 * whole, "the base level reads as relief of variance {base:.4}, of the map's {whole:.4}");
        let _ = fs::remove_dir_all(&dir);
    }

    /// A cache file cut short or with a bad level index is an error, never a panic (which would
    /// end a texture server thread for good), and serving it cooks the entry again.
    /// An entry cooked before levels were compressed (no supercompression) passes the same checks
    /// and serves the same way, its levels left as they are.
    #[test]
    fn entries_cooked_before_compression_still_read() {
        let dir = std::env::temp_dir().join("fv texcache uncompressed");
        fs::create_dir_all(&dir).unwrap();
        let src = dir.join("grad.png");
        RgbaImage::from_fn(256, 128, |x, y| image::Rgba([x as u8, y as u8 * 2, 40, 255])).save(&src).unwrap();
        let ktx = cook(&src, &CookOptions { srgb: true, ..Default::default() }).unwrap();
        let file = dir.join("new.ktx2");
        fs::write(&file, &ktx).unwrap();
        let Ktx2Index { vk, w, h, levels, dfd, kvd, .. } = read_index(&file).unwrap();
        let raw: Vec<Vec<u8>> = (0..levels.len()).map(|i| level(&ktx, i)).collect();
        let lens: Vec<(usize, usize)> = raw.iter().map(|l| (l.len(), l.len())).collect();
        let (mut old, offsets) = ktx2_head(vk, w, h, &dfd, &kvd, &lens, SUPERCOMPRESSION_NONE);
        for i in (0..raw.len()).rev() {
            old.resize(offsets[i], 0);
            old.extend_from_slice(&raw[i]);
        }
        let file = dir.join("old.ktx2");
        fs::write(&file, &old).unwrap();
        assert!(read_index(&file).is_ok());
        assert_eq!(read_levels(&file, 4096).unwrap(), (old.clone(), (256, 128)));
        let (t, _) = read_levels(&file, 64).unwrap();
        assert_eq!(u32_at(&t, 44), SUPERCOMPRESSION_NONE);
        assert_eq!(level(&t, 0), raw[2]);
        // a stored length other than the level's is damage when nothing is compressed
        let mut b = old.clone();
        b[HEADER_LEN + 8..HEADER_LEN + 16].copy_from_slice(&17u64.to_le_bytes());
        fs::write(&file, &b).unwrap();
        assert!(read_index(&file).is_err());
    }

    #[test]
    fn damaged_entries() {
        let dir = std::env::temp_dir().join("fv texcache damaged");
        fs::create_dir_all(&dir).unwrap();
        let src = dir.join("grad.png");
        RgbaImage::from_fn(128, 64, |x, y| image::Rgba([x as u8, y as u8, 7, 255])).save(&src).unwrap();
        let ktx = cook(&src, &CookOptions::default()).unwrap();
        let file = dir.join("bad.ktx2");
        for cut in [0, 11, HEADER_LEN - 1, HEADER_LEN + 30, ktx.len() / 2, ktx.len() - 1] {
            fs::write(&file, &ktx[..cut]).unwrap();
            assert!(read_levels(&file, 4096).is_err(), "cut at {cut}");
        }
        // a data format descriptor 4 GB long (refused before anything is allocated), a level index
        // pointing past the end, or at a level of the wrong size
        for (at, v) in [(52, u32::MAX as u64), (HEADER_LEN, u64::MAX - 4), (HEADER_LEN + 16, 17)] {
            let mut b = ktx.clone();
            let n = if at == 52 { 4 } else { 8 };
            b[at..at + n].copy_from_slice(&v.to_le_bytes()[..n]);
            fs::write(&file, &b).unwrap();
            let err = read_levels(&file, 4096).unwrap_err();
            assert!(at != 52 || err.contains("past the end"), "{err}");
        }
        // not a KTX2 file at all
        let mut b = ktx.clone();
        b[0] = 0;
        fs::write(&file, &b).unwrap();
        assert!(read_levels(&file, 4096).is_err());
        // a damaged entry in the cache is cooked again
        let cache = TexCache::new(dir.join("cache"));
        cache.clear().unwrap();
        let entry = cache.cooked(&src, &CookOptions::default()).unwrap();
        let good = fs::read(&entry).unwrap();
        // handed to the renderer as a path: checked first, and cooked again
        fs::write(&entry, &good[..1000]).unwrap();
        assert_eq!(cache.cooked_checked(&src, &CookOptions::default()).unwrap(), entry);
        assert_eq!(fs::read(&entry).unwrap(), good);
        cache.clear().unwrap();
    }

    #[test]
    fn hits_keep_the_mtime() {
        // The RTX renderer keys a resident image on the file's path, size and mtime, so a cache hit
        // must mark the entry as used through its access time and leave the mtime alone.
        let dir = std::env::temp_dir().join("fv texcache hits");
        fs::create_dir_all(&dir).unwrap();
        let src = dir.join("grad.png");
        RgbaImage::from_fn(64, 64, |x, y| image::Rgba([x as u8, y as u8, 7, 255])).save(&src).unwrap();
        let cache = TexCache::new(dir.join("cache"));
        cache.clear().unwrap();
        let entry = cache.cooked(&src, &CookOptions::default()).unwrap();
        let hour_ago = SystemTime::now() - std::time::Duration::from_secs(3600);
        let times = fs::FileTimes::new().set_accessed(hour_ago).set_modified(hour_ago);
        fs::File::options().write(true).open(&entry).unwrap().set_times(times).unwrap();
        let before = fs::metadata(&entry).unwrap();

        assert_eq!(cache.cooked(&src, &CookOptions::default()).unwrap(), entry);
        let after = fs::metadata(&entry).unwrap();
        assert_eq!(after.modified().unwrap(), before.modified().unwrap());
        assert!(after.accessed().unwrap() > before.accessed().unwrap() + std::time::Duration::from_secs(1800));
        // and eviction reads that access time as the last use
        let (_, _, used) = cache.entries().into_iter().find(|e| e.0 == entry).unwrap();
        assert_eq!(used, after.accessed().unwrap());
        cache.clear().unwrap();
    }

    #[test]
    fn cached_checked_never_cooks() {
        let dir = std::env::temp_dir().join("fv texcache cached");
        fs::create_dir_all(&dir).unwrap();
        let src = dir.join("grad.png");
        RgbaImage::from_fn(64, 64, |x, y| image::Rgba([x as u8, y as u8, 7, 255])).save(&src).unwrap();
        let cache = TexCache::new(dir.join("cache"));
        cache.clear().unwrap();
        let opts = CookOptions { flip: true, ..Default::default() };
        assert_eq!(cache.cached_checked(&src, &opts).unwrap(), None);
        assert_eq!(cache.usage().0, 0);
        let entry = cache.cooked(&src, &opts).unwrap();
        assert_eq!(cache.cached_checked(&src, &opts).unwrap(), Some(entry));
        // another variant of the same source is another entry, not cooked yet
        assert_eq!(cache.cached_checked(&src, &CookOptions::default()).unwrap(), None);
        cache.clear().unwrap();
    }

    #[test]
    fn channel_variants() {
        let dir = std::env::temp_dir().join("fv texcache channels");
        fs::create_dir_all(&dir).unwrap();
        let src = dir.join("flat.png");
        RgbaImage::from_pixel(32, 32, image::Rgba([128, 200, 40, 255])).save(&src).unwrap();
        let base_texel = |opts: CookOptions| {
            let ktx = cook(&src, &opts).unwrap();
            let mut px = vec![0u32; 32 * 32];
            decode_cooked(&ktx, 0, 32, 32, &mut px);
            // BGRA
            let p = px[0];
            [(p >> 16) as u8, (p >> 8) as u8, p as u8]
        };
        let near = |a: [u8; 3], b: [u8; 3]| a.iter().zip(b).all(|(x, y)| x.abs_diff(y) <= 2);
        assert!(near(base_texel(CookOptions::default()), [128, 200, 40]));
        // green flipped in a normal map (0, 0.6, 0.8), which cooks to BC5: Z comes back from X and Y
        let normal = dir.join("normal.png");
        RgbaImage::from_pixel(32, 32, image::Rgba([128, 204, 230, 255])).save(&normal).unwrap();
        let ktx = cook(&normal, &CookOptions { channels: Channels::FlipGreen, ..Default::default() }).unwrap();
        let mut px = vec![0u32; 32 * 32];
        decode_cooked(&ktx, 0, 32, 32, &mut px);
        assert!(near([(px[0] >> 16) as u8, (px[0] >> 8) as u8, px[0] as u8], [128, 51, 230]));
        assert!(near(base_texel(CookOptions { channels: Channels::RoughnessMetal, ..Default::default() }), [128, 200, 255]));
        // a metal mask's grey, (30 + 60 + 90) / 3, in the roughness map's blue; a mask alone fills
        // blue with its own grey, (128 + 200 + 40) / 3, and leaves the rest white
        let metal = dir.join("metal.png");
        RgbaImage::from_pixel(32, 32, image::Rgba([30, 60, 90, 255])).save(&metal).unwrap();
        let masked = CookOptions { channels: Channels::RoughnessMetal, compose: Compose { metal: Some(metal.clone()), ..Default::default() }, ..Default::default() };
        assert!(near(base_texel(masked.clone()), [128, 200, 60]));
        assert!(near(base_texel(CookOptions { channels: Channels::Metal, ..Default::default() }), [255, 255, 123]));
        // variants are separate entries; the plain key is unchanged by the option existing
        let meta = fs::metadata(&src).unwrap();
        let plain = entry_key(&src, &meta, &CookOptions::default()).unwrap();
        assert_ne!(plain, entry_key(&src, &meta, &CookOptions { channels: Channels::FlipGreen, ..Default::default() }).unwrap());
        let roughness_metal = entry_key(&src, &meta, &CookOptions { channels: Channels::RoughnessMetal, ..Default::default() }).unwrap();
        assert_ne!(roughness_metal, entry_key(&src, &meta, &masked).unwrap());
        assert_ne!(roughness_metal, entry_key(&src, &meta, &CookOptions { channels: Channels::Metal, ..Default::default() }).unwrap());
    }

    /// A weight map's grey (the mean of R, G and B) in all four channels, and maps multiplied in by
    /// their grey before it: Skin_SLW's flat 153 times a 128 map is 77.
    #[test]
    fn weight_maps_and_products() {
        let dir = std::env::temp_dir().join("fv texcache weights");
        fs::create_dir_all(&dir).unwrap();
        let texel = |src: &Path, opts: CookOptions| {
            let ktx = cook(src, &opts).unwrap();
            let mut px = vec![0u32; 32 * 32];
            decode_cooked(&ktx, 0, 32, 32, &mut px);
            // BGRA
            let p = px[0];
            [(p >> 16) as u8, (p >> 8) as u8, p as u8, (p >> 24) as u8]
        };
        let near = |a: [u8; 4], b: [u8; 4]| a.iter().zip(b).all(|(x, y)| x.abs_diff(y) <= 2);
        let flat = dir.join("slw.png");
        RgbaImage::from_pixel(32, 32, image::Rgba([153, 153, 153, 255])).save(&flat).unwrap();
        let weight = CookOptions { channels: Channels::Weight, ..Default::default() };
        assert!(near(texel(&flat, weight.clone()), [153, 153, 153, 153]));
        // a coloured texel gives its average, not its red
        let coloured = dir.join("coloured.png");
        RgbaImage::from_pixel(32, 32, image::Rgba([200, 100, 0, 255])).save(&coloured).unwrap();
        assert!(near(texel(&coloured, weight.clone()), [100, 100, 100, 100]));
        assert_eq!(Channels::parse(Some("wa")), Channels::Weight);
        // the product, in every channel with the weight op and in the colour alone without
        let half = dir.join("half.png");
        RgbaImage::from_pixel(32, 32, image::Rgba([128, 128, 128, 255])).save(&half).unwrap();
        let multiply = Compose { multiply: vec![half.clone()], ..Default::default() };
        let product = CookOptions { channels: Channels::Weight, compose: multiply.clone(), ..Default::default() };
        assert!(near(texel(&flat, product.clone()), [77, 77, 77, 77]));
        assert!(near(texel(&flat, CookOptions { compose: multiply, ..Default::default() }), [77, 77, 77, 255]));
        let meta = fs::metadata(&flat).unwrap();
        let plain = entry_key(&flat, &meta, &CookOptions::default()).unwrap();
        let alone = entry_key(&flat, &meta, &weight).unwrap();
        assert_ne!(plain, alone);
        assert_ne!(alone, entry_key(&flat, &meta, &product).unwrap());
    }

    /// A hair recolour: the mean goes to the target, strands stay apart, the cutout's gaps don't
    /// count, alpha stays, and strength 0 is the image as it was.
    #[test]
    fn recolours_the_whole_image_keeping_its_detail() {
        // dark brown strands, light and dark in stripes, and a transparent gap of pure red
        let img = RgbaImage::from_fn(32, 32, |x, y| {
            if y >= 24 {
                image::Rgba([255, 0, 0, 0])
            } else if x % 2 == 0 {
                image::Rgba([70, 45, 30, 255])
            } else {
                image::Rgba([40, 25, 15, 255])
            }
        });
        let blonde = [0.62, 0.48, 0.28];
        let out = recolour(&img, &Recolour { color: blonde, strength: 1.0, reference: None }, true);
        let lab = |p: &image::Rgba<u8>| oklab([0, 1, 2].map(|c| srgb_to_linear(p.0[c] as f32 / 255.0)));
        let opaque: Vec<[f32; 3]> = out.pixels().filter(|p| p.0[3] == 255).map(lab).collect();
        let mean = [0, 1, 2].map(|c| opaque.iter().map(|v| v[c]).sum::<f32>() / opaque.len() as f32);
        let t = oklab(blonde);
        assert!((mean[0] - t[0]).abs() < 0.03, "lightness {} vs {}", mean[0], t[0]);
        assert!((mean[1] - t[1]).abs() < 0.02 && (mean[2] - t[2]).abs() < 0.02, "hue {mean:?} vs {t:?}");
        // the stripes stay apart
        let (light, dark) = (lab(out.get_pixel(0, 0)), lab(out.get_pixel(1, 0)));
        assert!(light[0] - dark[0] > 0.05, "{light:?} {dark:?}");
        // alpha as it was
        assert_eq!(out.get_pixel(0, 30).0[3], 0);
        assert_eq!(out.get_pixel(0, 0).0[3], 255);
        // none of it: the image unchanged
        assert_eq!(recolour(&img, &Recolour { color: blonde, strength: 0.0, reference: None }, true), img);
    }

    /// A skin tone: two maps toned against one reference move by the same shift (a texel the same in
    /// both comes out the same, so a seam stays matched), keep all of their own variation (lips stay
    /// redder than cheeks), and the reference's mean lands on the target.
    #[test]
    fn a_tone_moves_every_map_by_the_same_shift() {
        let dir = std::env::temp_dir().join(format!("fv texcache tone {}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        let skin = |x: u32, y: u32| image::Rgba([200 + (x % 8) as u8, 150 + (y % 8) as u8, 130, 255]);
        let body = RgbaImage::from_fn(32, 32, skin);
        let reference = dir.join("body.png");
        body.save(&reference).unwrap();
        // the face: the same skin, with lips
        let face = RgbaImage::from_fn(32, 32, |x, y| if (12..20).contains(&x) && y > 24 { image::Rgba([180, 60, 70, 255]) } else { skin(x, y) });
        let target = [0.12, 0.06, 0.035];
        let rc = Recolour { color: target, strength: 1.0, reference: Some(reference.clone()) };
        let (b, f) = (tone(&body, &rc, true).unwrap(), tone(&face, &rc, true).unwrap());
        for (x, y) in [(0, 0), (5, 3), (31, 10)] {
            assert_eq!(b.get_pixel(x, y), f.get_pixel(x, y), "({x}, {y})");
        }
        let lab = |p: &image::Rgba<u8>| oklab(p.0[..3].iter().map(|&c| srgb_to_linear(c as f32 / 255.0)).collect::<Vec<_>>().try_into().unwrap());
        let (cheek, lip) = (lab(f.get_pixel(2, 2)), lab(f.get_pixel(15, 28)));
        assert!(lip[1] > cheek[1] + 0.05, "lips {lip:?} cheek {cheek:?}");
        let mean = image_mean(&b, true).unwrap();
        let want = oklab(target);
        assert!((mean[0] - want[0]).abs() < 0.02 && (mean[1] - want[1]).abs() < 0.02, "{mean:?} vs {want:?}");
        // nothing at strength 0, and the reference is part of the key
        assert_eq!(tone(&face, &Recolour { strength: 0.0, ..rc.clone() }, true).unwrap(), face);
        let key = |rc: Recolour| {
            let opts = CookOptions { compose: Compose { recolour: Some(rc), ..Default::default() }, ..Default::default() };
            entry_key(&reference, &fs::metadata(&reference).unwrap(), &opts).unwrap()
        };
        assert_ne!(key(rc.clone()), key(Recolour { reference: None, ..rc.clone() }));
        assert_eq!(Recolour::split_reference("1,1,1|1|r0/a%7Cb.png"), ("1,1,1|1", Some("r0/a%7Cb.png")));
        assert_eq!(Recolour::split_reference("1,1,1|1"), ("1,1,1|1", None));
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn parses_a_recolour() {
        assert_eq!(Recolour::parse("0.5,0.25,2|1.5").unwrap(), Recolour { color: [0.5, 0.25, 1.0], strength: 1.0, reference: None });
        for bad in ["", "0.5,0.5|1", "0.5,0.5,0.5", "a,b,c|1", "0.5,0.5,0.5|NaN"] {
            assert!(Recolour::parse(bad).is_err(), "{bad}");
        }
    }

    /// A layered image (Genesis 9's default eyes): each layer over the source by its alpha, at
    /// its own size from the top left; the layers are part of the cache key.
    #[test]
    fn lays_layers_over_the_source() {
        let dir = std::env::temp_dir().join("fv texcache layers");
        fs::create_dir_all(&dir).unwrap();
        let (sclera, iris) = (dir.join("sclera.png"), dir.join("iris.png"));
        RgbaImage::from_pixel(32, 32, image::Rgba([230, 220, 215, 255])).save(&sclera).unwrap();
        // the iris layer, half the height and laid at its own size: opaque on the left, half on the
        // right; nothing below it
        RgbaImage::from_fn(32, 16, |x, _| image::Rgba([40, 120, 60, if x < 16 { 255 } else { 128 }])).save(&iris).unwrap();
        let opts = CookOptions { srgb: true, compose: Compose { layers: vec![Layer::file(iris.clone())], ..Default::default() }, ..Default::default() };
        let ktx = cook(&sclera, &opts).unwrap();
        let mut px = vec![0u32; 32 * 32];
        decode_cooked(&ktx, 0, 32, 32, &mut px);
        let at = |x: usize, y: usize| {
            let p = px[y * 32 + x];
            [(p >> 16) as u8, (p >> 8) as u8, p as u8, (p >> 24) as u8]
        };
        let near = |a: [u8; 4], b: [u8; 4]| a.iter().zip(b).all(|(x, y)| x.abs_diff(y) <= 3);
        assert!(near(at(2, 2), [40, 120, 60, 255]), "opaque layer: {:?}", at(2, 2));
        assert!(near(at(24, 2), [135, 170, 137, 255]), "half layer: {:?}", at(24, 2));
        assert!(near(at(2, 24), [230, 220, 215, 255]), "clear layer: {:?}", at(2, 24));
        let meta = fs::metadata(&sclera).unwrap();
        assert_ne!(entry_key(&sclera, &meta, &opts).unwrap(), entry_key(&sclera, &meta, &CookOptions { srgb: true, ..Default::default() }).unwrap());
    }

    /// A makeup or a tattoo: how much of a layer shows, how it blends, what its mask lets through,
    /// a flat colour, and a layer made for a map of another size.
    #[test]
    fn lays_layers_by_opacity_blend_and_mask() {
        let dir = std::env::temp_dir().join("fv texcache layer blends");
        fs::create_dir_all(&dir).unwrap();
        let (top, mask) = (dir.join("top.png"), dir.join("mask.png"));
        RgbaImage::from_pixel(8, 8, image::Rgba([100, 200, 50, 255])).save(&top).unwrap();
        // white on the left half, black on the right
        RgbaImage::from_fn(8, 8, |x, _| if x < 4 { image::Rgba([255, 255, 255, 255]) } else { image::Rgba([0, 0, 0, 255]) }).save(&mask).unwrap();
        let under = || RgbaImage::from_pixel(8, 8, image::Rgba([200, 100, 40, 255]));
        let near = |a: [u8; 4], b: [u8; 4]| a.iter().zip(b).all(|(x, y)| x.abs_diff(y) <= 1);
        let lay = |layer: Layer| {
            let mut base = under();
            lay_over(&mut base, &layer, true).unwrap();
            base
        };

        let half = lay(Layer { opacity: 0.5, ..Layer::file(top.clone()) });
        assert!(near(half.get_pixel(1, 1).0, [150, 150, 45, 255]), "half shows: {:?}", half.get_pixel(1, 1));

        let none = lay(Layer { opacity: 0.0, ..Layer::file(top.clone()) });
        assert!(near(none.get_pixel(1, 1).0, [200, 100, 40, 255]), "none shows: {:?}", none.get_pixel(1, 1));

        let multiply = lay(Layer { blend: "multiply".into(), ..Layer::file(top.clone()) });
        assert!(near(multiply.get_pixel(1, 1).0, [78, 78, 8, 255]), "multiply: {:?}", multiply.get_pixel(1, 1));

        let masked = lay(Layer { mask: Some(mask.clone()), ..Layer::file(top.clone()) });
        assert!(near(masked.get_pixel(1, 1).0, [100, 200, 50, 255]), "white in the mask: {:?}", masked.get_pixel(1, 1));
        assert!(near(masked.get_pixel(6, 1).0, [200, 100, 40, 255]), "black in the mask: {:?}", masked.get_pixel(6, 1));

        // a lipstick: no file, its colour where the mask says, by overlay
        let colour = lay(Layer { path: None, mask: Some(mask.clone()), color: [0.5, 0.25, 1.0], blend: "overlay".into(), ..Layer::file(top.clone()) });
        assert!(near(colour.get_pixel(1, 1).0, [200, 50, 80, 255]), "a flat colour: {:?}", colour.get_pixel(1, 1));
        assert!(near(colour.get_pixel(6, 1).0, [200, 100, 40, 255]), "outside its mask: {:?}", colour.get_pixel(6, 1));

        // made for 4 wide, over a map 8 wide: it covers all of it
        let small = dir.join("small.png");
        RgbaImage::from_pixel(4, 4, image::Rgba([10, 20, 30, 255])).save(&small).unwrap();
        let scaled = lay(Layer { canvas: 4, ..Layer::file(small.clone()) });
        assert!(near(scaled.get_pixel(7, 7).0, [10, 20, 30, 255]), "scaled to its map: {:?}", scaled.get_pixel(7, 7));
        // made for nothing in particular: at its own size
        let own = lay(Layer::file(small.clone()));
        assert!(near(own.get_pixel(7, 7).0, [200, 100, 40, 255]), "at its own size: {:?}", own.get_pixel(7, 7));

        // what it is goes in the key: another opacity is another image
        let meta = fs::metadata(&top).unwrap();
        let key = |layer: Layer| entry_key(&top, &meta, &CookOptions { srgb: true, compose: Compose { layers: vec![layer], ..Default::default() }, ..Default::default() }).unwrap();
        assert_ne!(key(Layer::file(small.clone())), key(Layer { opacity: 0.5, ..Layer::file(small.clone()) }));
    }

    /// The RTX export's two-source textures: a cutout map's green as the alpha, and makeup over
    /// the base colour, blended in linear light.
    #[test]
    fn composes_alpha_and_makeup() {
        let dir = std::env::temp_dir().join("fv texcache compose");
        fs::create_dir_all(&dir).unwrap();
        let base = dir.join("base.png");
        let alpha = dir.join("alpha.png");
        let paint = dir.join("paint.png");
        let mask = dir.join("mask.png");
        RgbaImage::from_pixel(32, 32, image::Rgba([200, 100, 50, 255])).save(&base).unwrap();
        RgbaImage::from_pixel(32, 32, image::Rgba([0, 77, 0, 255])).save(&alpha).unwrap();
        RgbaImage::from_pixel(32, 32, image::Rgba([0, 0, 255, 255])).save(&paint).unwrap();
        // left half masked out, right half in
        RgbaImage::from_fn(32, 32, |x, _| image::Rgba([if x < 16 { 0 } else { 255 }, 0, 0, 255])).save(&mask).unwrap();
        let texel = |ktx: &[u8], x: usize| {
            let mut px = vec![0u32; 32 * 32];
            decode_cooked(ktx, 0, 32, 32, &mut px);
            let p = px[x];
            [(p >> 16) as u8, (p >> 8) as u8, p as u8, (p >> 24) as u8]
        };
        let near = |a: [u8; 4], b: [u8; 4]| a.iter().zip(b).all(|(x, y)| x.abs_diff(y) <= 3);
        let with_alpha = CookOptions { srgb: true, compose: Compose { alpha: Some(alpha.clone()), ..Default::default() }, ..Default::default() };
        assert!(near(texel(&cook(&base, &with_alpha).unwrap(), 0), [200, 100, 50, 77]));
        let mk = Makeup { base_is_source: true, factor: [1.0, 1.0, 1.0], color: Some(paint.clone()), tint: [1.0, 1.0, 1.0], weight: Some(mask.clone()), weight_factor: 1.0 };
        let with_makeup = CookOptions { srgb: true, compose: Compose { makeup: Some(mk.clone()), ..Default::default() }, ..Default::default() };
        let ktx = cook(&base, &with_makeup).unwrap();
        assert!(near(texel(&ktx, 0), [200, 100, 50, 255]), "masked out: the base");
        assert!(near(texel(&ktx, 20), [0, 0, 255, 255]), "masked in: the paint");
        // half weight blends in linear light: sRGB 200 and 0 meet at linear 0.29, sRGB 148
        let half = Makeup { weight: None, weight_factor: 0.5, ..mk.clone() };
        let ktx = cook(&base, &CookOptions { srgb: true, compose: Compose { makeup: Some(half), ..Default::default() }, ..Default::default() }).unwrap();
        let p = texel(&ktx, 0);
        assert!(p[0].abs_diff(148) <= 4 && p[2].abs_diff(188) <= 4, "{p:?}");
        // a flat base: the factor, not the cooked image
        let flat = Makeup { base_is_source: false, factor: [0.0, 1.0, 0.0], weight: None, weight_factor: 0.0, ..mk };
        let ktx = cook(&paint, &CookOptions { srgb: true, compose: Compose { makeup: Some(flat.clone()), ..Default::default() }, ..Default::default() }).unwrap();
        assert!(near(texel(&ktx, 0), [0, 255, 0, 255]));
        // every composed source is part of the key
        let meta = fs::metadata(&base).unwrap();
        let k1 = entry_key(&base, &meta, &with_alpha).unwrap();
        let k2 = entry_key(&base, &meta, &with_makeup).unwrap();
        assert_ne!(k1, k2);
        assert_ne!(k1, entry_key(&base, &meta, &CookOptions::default()).unwrap());
    }

    /// DAZ's grayscale_mode "alpha" on a cutout: the map's own alpha cuts, not its colour. A logo
    /// (booperfooper's Gamer Girl Outfit) is white where its alpha is clear; read as grey, its
    /// panel would stay a solid rectangle.
    #[test]
    fn a_cutout_can_be_its_maps_alpha() {
        let dir = std::env::temp_dir().join("fv texcache alpha channel");
        fs::create_dir_all(&dir).unwrap();
        let base = dir.join("base.png");
        let logo = dir.join("logo.png");
        RgbaImage::from_pixel(32, 32, image::Rgba([200, 100, 50, 255])).save(&base).unwrap();
        // white throughout, opaque only in the right half
        RgbaImage::from_fn(32, 32, |x, _| image::Rgba([255, 255, 255, if x < 16 { 0 } else { 255 }])).save(&logo).unwrap();
        let texel = |ktx: &[u8], x: usize| {
            let mut px = vec![0u32; 32 * 32];
            decode_cooked(ktx, 0, 32, 32, &mut px);
            (px[x] >> 24) as u8
        };
        let compose = |alpha_from_alpha| CookOptions {
            srgb: true,
            compose: Compose { alpha: Some(logo.clone()), alpha_from_alpha, ..Default::default() },
            ..Default::default()
        };
        let ktx = cook(&base, &compose(true)).unwrap();
        assert!(texel(&ktx, 2) <= 3, "clear: {}", texel(&ktx, 2));
        assert!(texel(&ktx, 30) >= 252, "opaque: {}", texel(&ktx, 30));
        // as grey the white is opaque everywhere
        assert!(texel(&cook(&base, &compose(false)).unwrap(), 2) >= 252);
        let meta = fs::metadata(&base).unwrap();
        assert_ne!(entry_key(&base, &meta, &compose(true)).unwrap(), entry_key(&base, &meta, &compose(false)).unwrap());
    }

    /// Synthetic eye map, the golden vectors' generator (golden.md has it for the C++ port). For
    /// texel (x, y), u = (x + 0.5) / w and v = (y + 0.5) / h; q² = squared distance in (u, v) over
    /// squared radius, of the eye with the smallest q², in f64. q² < 0.4² pupil (3, 3, 4); q² <
    /// 0.85² iris, `iris` plus (12s, 6s, 0) with s = (7x + 3y) mod 3 for streaks; q² < 1 limbal
    /// ring (70, 45, 30); else sclera (225, 218, 212). Alpha 255.
    fn synthetic_eyes(w: u32, h: u32, eyes: &[[f64; 3]], iris: [u8; 3]) -> RgbaImage {
        RgbaImage::from_fn(w, h, |x, y| {
            let (u, v) = ((x as f64 + 0.5) / w as f64, (y as f64 + 0.5) / h as f64);
            let q2 = eyes.iter().map(|e| ((u - e[0]) * (u - e[0]) + (v - e[1]) * (v - e[1])) / (e[2] * e[2])).fold(f64::INFINITY, f64::min);
            let s = ((7 * x + 3 * y) % 3) as u8;
            image::Rgba(if q2 < 0.4 * 0.4 {
                [3, 3, 4, 255]
            } else if q2 < 0.85 * 0.85 {
                [iris[0] + 12 * s, iris[1] + 6 * s, iris[2], 255]
            } else if q2 < 1.0 {
                [70, 45, 30, 255]
            } else {
                [225, 218, 212, 255]
            })
        })
    }

    /// Oklab of the texels of `img` (sRGB) at q (distance over radius) in [lo, hi) of `disc`.
    fn labs_in(img: &RgbaImage, disc: [f32; 3], lo: f32, hi: f32) -> Vec<[f32; 3]> {
        let (w, h) = img.dimensions();
        let lut = decode_lut(true);
        img.enumerate_pixels()
            .filter(|(x, y, _)| (lo..hi).contains(&disc_ratio(&disc, (*x as f32 + 0.5) / w as f32, (*y as f32 + 0.5) / h as f32)))
            .map(|(_, _, p)| oklab([lut[p.0[0] as usize], lut[p.0[1] as usize], lut[p.0[2] as usize]]))
            .collect()
    }

    fn lab_mean(labs: &[[f32; 3]]) -> [f32; 3] {
        let n = labs.len() as f32;
        labs.iter().fold([0.0; 3], |s, l| [s[0] + l[0] / n, s[1] + l[1] / n, s[2] + l[2] / n])
    }

    fn lab_dist(a: [f32; 3], b: [f32; 3]) -> f32 {
        ((a[0] - b[0]).powi(2) + (a[1] - b[1]).powi(2) + (a[2] - b[2]).powi(2)).sqrt()
    }

    /// Level `i` of a KTX2's BC7 blocks, decompressed when it is supercompressed.
    /// A cooked level as the renderer samples it: BGRA, a BC4's grey where its swizzle puts it, a
    /// BC5's Z rebuilt from X and Y in blue as `decodeTangentSpaceNormal` does.
    fn decode_cooked(ktx: &[u8], i: usize, w: usize, h: usize, px: &mut [u32]) {
        let blocks = level(ktx, i);
        if u32_at(ktx, 12) == VK_FORMAT_BC5_UNORM {
            texture2ddecoder::decode_bc5(&blocks, w, h, px).unwrap();
            for p in px.iter_mut() {
                let (r, g) = ((*p >> 16) & 255, (*p >> 8) & 255);
                let (x, y) = (r as f32 / 127.5 - 1.0, g as f32 / 127.5 - 1.0);
                let z = (1.0 - x * x - y * y).max(0.0).sqrt();
                *p = 255 << 24 | r << 16 | g << 8 | ((z * 0.5 + 0.5) * 255.0).round() as u32;
            }
            return;
        }
        if u32_at(ktx, 12) != VK_FORMAT_BC4_UNORM {
            texture2ddecoder::decode_bc7(&blocks, w, h, px).unwrap();
            return;
        }
        texture2ddecoder::decode_bc4(&blocks, w, h, px).unwrap();
        let (at, len) = (u32_at(ktx, 56) as usize, u32_at(ktx, 60) as usize);
        let kvd = &ktx[at..at + len];
        let key = b"KTXswizzle\0";
        let start = kvd.windows(key.len()).position(|k| k == key).unwrap() + key.len();
        let swizzle = &kvd[start..start + 4];
        for p in px.iter_mut() {
            let grey = (*p >> 16) & 255;
            let of = |c: u8| match c {
                b'r' => grey,
                b'1' => 255,
                _ => 0,
            };
            *p = of(swizzle[3]) << 24 | of(swizzle[0]) << 16 | of(swizzle[1]) << 8 | of(swizzle[2]);
        }
    }

    fn level(ktx: &[u8], i: usize) -> Vec<u8> {
        let at = HEADER_LEN + i * 24;
        let (o, stored, len) = (u64_at(ktx, at) as usize, u64_at(ktx, at + 8) as usize, u64_at(ktx, at + 16) as usize);
        match u32_at(ktx, 44) {
            SUPERCOMPRESSION_ZSTD => zstd::bulk::decompress(&ktx[o..o + stored], len).unwrap(),
            _ => ktx[o..o + stored].to_vec(),
        }
    }

    /// The base level of a cooked KTX2, BC7-decoded.
    fn base_level(ktx: &[u8]) -> RgbaImage {
        let (w, h) = (u32_at(ktx, 20), u32_at(ktx, 24));
        let mut px = vec![0u32; (w * h) as usize];
        decode_cooked(ktx, 0, w as usize, h as usize, &mut px);
        // BGRA
        RgbaImage::from_fn(w, h, |x, y| {
            let p = px[(y * w + x) as usize];
            image::Rgba([(p >> 16) as u8, (p >> 8) as u8, p as u8, (p >> 24) as u8])
        })
    }

    const GOLDEN_EYES: [[f64; 3]; 2] = [[0.26, 0.52, 0.18], [0.75, 0.5, 0.17]];
    const GOLDEN_EYE_FITS: [[f32; 3]; 2] = [[0.2589558, 0.51788276, 0.18084212], [0.75077856, 0.4996965, 0.16930746]];
    const GOLDEN_EYE_MEANS: [[f32; 3]; 2] = [[0.41793665, 0.04346719, 0.059550393], [0.42456797, 0.044587053, 0.061321534]];
    const GOLDEN_EYE_BYTES: [[u8; 3]; 8] = [[3, 3, 4], [86, 131, 210], [33, 75, 131], [52, 64, 104], [225, 208, 192], [3, 3, 4], [73, 118, 193], [225, 208, 192]];
    const GOLDEN_IRIS_MEANS: [[f32; 3]; 2] = [[0.41902345, 0.04366561, 0.05985973], [0.4237762, 0.04445539, 0.061115064]];
    const GOLDEN_IRIS_BYTES: [[u8; 3]; 8] = [[3, 3, 4], [125, 148, 57], [59, 87, 44], [59, 87, 44], [235, 241, 239], [3, 3, 4], [111, 135, 56], [235, 241, 239]];

    /// Golden vectors shared with the C++ port (figure/materials/iris.cpp, tests/figure/
    /// test_export.cpp; written out in golden.md): `synthetic_eyes(64, 32, GOLDEN_EYES, (110, 66,
    /// 36))`, sRGB, recoloured in eye mode from nominal discs (fitted to the painted ones) and in
    /// iris mode with the painted discs. The texels: left pupil, iris, limbal ring, ring in the soft
    /// edge, near sclera; right pupil, iris; far sclera. C++ should match the bytes within 1 and the
    /// fits and means within 1e-4 (cbrt, sin and cos may differ in the last bit).
    #[test]
    fn iris_golden() {
        let img = synthetic_eyes(64, 32, &GOLDEN_EYES, [110, 66, 36]);
        let texels = [(16, 16), (23, 16), (26, 16), (27, 16), (30, 16), (47, 15), (52, 16), (0, 0)];
        let near = |a: &[f32], b: &[f32]| a.iter().zip(b).all(|(x, y)| (x - y).abs() < 1e-5);
        let check = |ir: &IrisRecolour, fits: &[[f32; 3]], means: &[[f32; 3]], bytes: &[[u8; 3]]| {
            let (out, report) = recolour_iris(&img, ir, true);
            assert_eq!(report.fits.len(), fits.len());
            for (f, want) in report.fits.iter().zip(fits) {
                assert!(f.fitted && near(&f.disc, want), "{f:?} vs {want:?}");
            }
            for (m, want) in report.means.iter().zip(means) {
                assert!(near(&m.unwrap(), want), "{m:?} vs {want:?}");
            }
            for (&(x, y), want) in texels.iter().zip(bytes) {
                let p = out.get_pixel(x, y).0;
                assert_eq!(&p[..3], want, "texel ({x}, {y})");
                assert_eq!(p[3], 255);
            }
        };
        let eye = IrisRecolour { color: Some([0.05, 0.15, 0.45]), strength: 1.0, mask: IrisMask::Eye, discs: vec![[0.25, 0.5, 0.16], [0.75, 0.5, 0.16]], sclera: Some([1.0, 0.9, 0.8]) };
        check(&eye, &GOLDEN_EYE_FITS, &GOLDEN_EYE_MEANS, &GOLDEN_EYE_BYTES);
        let iris = IrisRecolour { color: Some([0.1, 0.3, 0.05]), strength: 0.6, mask: IrisMask::Iris, discs: vec![[0.26, 0.52, 0.18], [0.75, 0.5, 0.17]], sclera: None };
        check(&iris, &[], &GOLDEN_IRIS_MEANS, &GOLDEN_IRIS_BYTES);
        // the fit lands near the painted discs
        for (f, e) in GOLDEN_EYE_FITS.iter().zip(GOLDEN_EYES) {
            assert!((f[0] - e[0] as f32).abs() < 0.003 && (f[1] - e[1] as f32).abs() < 0.004 && (f[2] - e[2] as f32).abs() < 0.002, "{f:?} vs {e:?}");
        }
    }

    /// A G9-like map recoloured blue through a cook: the iris's mean lands on the target with its
    /// detail kept, the pupil stays dark, the sclera is untouched; flipped rows are the same texels.
    #[test]
    fn iris_recolour_keeps_sclera_and_pupil() {
        let dir = std::env::temp_dir().join("fv texcache iris");
        fs::create_dir_all(&dir).unwrap();
        let src = dir.join("eyes.png");
        let img = synthetic_eyes(256, 256, &[[0.25, 0.25, 0.11], [0.75, 0.25, 0.11]], [110, 66, 36]);
        img.save(&src).unwrap();
        let blue = [0.08, 0.2, 0.55];
        let ir = IrisRecolour { color: Some(blue), strength: 1.0, mask: IrisMask::Eye, discs: vec![[0.249, 0.249, 0.108], [0.749, 0.249, 0.108]], sclera: None };
        let opts = |flip| CookOptions { srgb: true, flip, compose: Compose { iris: Some(ir.clone()), ..Default::default() }, ..Default::default() };
        let out = base_level(&cook(&src, &opts(false)).unwrap());
        let disc = [0.25, 0.25, 0.11];
        // the iris's mean, over the texels the source's counted, is the target's
        let used = recolour_iris(&img, &ir, true).1.discs;
        for mean in iris_means_of(&img, &out, true, &used) {
            let mean = mean.unwrap();
            assert!(lab_dist(mean, oklab(blue)) < 0.02, "{mean:?} vs {:?}", oklab(blue));
        }
        let (iris, before) = (labs_in(&out, disc, 0.45, 0.8), labs_in(&img, disc, 0.45, 0.8));
        // its streaks survive: a lightness spread within 0.5-2x the source's
        let spread = |labs: &[[f32; 3]]| {
            let m = lab_mean(labs)[0];
            (labs.iter().map(|l| (l[0] - m) * (l[0] - m)).sum::<f32>() / labs.len() as f32).sqrt()
        };
        let ratio = spread(&iris) / spread(&before);
        assert!((0.5..2.0).contains(&ratio), "detail ratio {ratio}");
        // the pupil stays dark and nearly colourless
        let pupil = lab_mean(&labs_in(&out, disc, 0.0, 0.3));
        assert!(pupil[0] < 0.2 && pupil[1].hypot(pupil[2]) < 0.03, "{pupil:?}");
        // the sclera is the source's, within BC7's error
        for (x, y) in [(5, 5), (64, 110), (128, 40), (200, 200)] {
            let (a, b) = (out.get_pixel(x, y).0, img.get_pixel(x, y).0);
            assert!(a.iter().zip(b).all(|(p, q)| p.abs_diff(q) <= 3), "({x}, {y}) {a:?} vs {b:?}");
        }
        // flipped: the same texels, rows mirrored (discs are in file orientation)
        let mut flipped = base_level(&cook(&src, &opts(true)).unwrap());
        imageops::flip_vertical_in_place(&mut flipped);
        assert!(flipped.pixels().zip(out.pixels()).all(|(a, b)| a.0.iter().zip(b.0).all(|(p, q)| p.abs_diff(q) <= 3)));
    }

    /// Grey irises carry little colour of their own, so they take the target's.
    #[test]
    fn grey_irises_take_the_colour() {
        let img = synthetic_eyes(256, 256, &[[0.25, 0.25, 0.11], [0.75, 0.25, 0.11]], [128, 128, 128]);
        let ir = IrisRecolour { color: Some([0.1, 0.3, 0.05]), strength: 1.0, mask: IrisMask::Eye, discs: vec![[0.249, 0.249, 0.108], [0.749, 0.249, 0.108]], sclera: None };
        let (out, _) = recolour_iris(&img, &ir, true);
        let (mut sum, mut n) = ([0u32; 3], 0);
        // q 0.6-0.85 of the left eye
        for y in 60..68 {
            for x in 80..88 {
                for (s, v) in sum.iter_mut().zip(out.get_pixel(x, y).0) {
                    *s += v as u32;
                }
                n += 1;
            }
        }
        let [r, g, b] = sum.map(|s| s / n);
        assert!(g > r + 20 && g > b + 20, "{r} {g} {b}");
    }

    /// The limbus is found from a nominal disc: a smaller one and an offset centre fit the painted
    /// disc, a centre further off moves only FIT_MAX_SHIFT, and a flat image keeps the nominal disc.
    #[test]
    fn limbus_fit() {
        let img = synthetic_eyes(256, 256, &[[0.26, 0.255, 0.11]], [110, 66, 36]);
        let f = fit_limbus(&img, true, [0.25, 0.25, 0.095]);
        let px = 1.0 / 256.0;
        assert!(f.fitted && (f.disc[0] - 0.26).abs() < px && (f.disc[1] - 0.255).abs() < px && (f.disc[2] - 0.11).abs() < px, "{f:?}");
        // 0.03 away: moved 0.02 towards it
        let far = synthetic_eyes(256, 256, &[[0.28, 0.25, 0.11]], [110, 66, 36]);
        let f = fit_limbus(&far, true, [0.25, 0.25, 0.11]);
        assert!(f.fitted && (f.disc[0] - 0.27).abs() < 0.001 && (f.disc[1] - 0.25).abs() < 0.001, "{f:?}");
        let flat = RgbaImage::from_pixel(128, 128, image::Rgba([120, 110, 100, 255]));
        let f = fit_limbus(&flat, true, [0.25, 0.25, 0.1]);
        assert!(!f.fitted && f.disc == [0.25, 0.25, 0.1], "{f:?}");
        // and the recolour keeps it: the disc used is the given one
        let ir = IrisRecolour { color: Some([0.1, 0.3, 0.05]), strength: 1.0, mask: IrisMask::Eye, discs: vec![[0.25, 0.25, 0.1]], sclera: None };
        assert_eq!(recolour_iris(&flat, &ir, true).1.discs, vec![[0.25, 0.25, 0.1]]);
    }

    /// Iris mode (G8 Irises) changes every texel, but takes its statistics from the discs only: a
    /// bright patch outside them doesn't move the result. The sclera colour is eye mode's only.
    #[test]
    fn iris_mode_recolours_whole_image() {
        let eyes = [[0.25, 0.75, 0.2], [0.75, 0.75, 0.2]];
        let img = synthetic_eyes(128, 128, &eyes, [110, 66, 36]);
        let mut patched = img.clone();
        for y in 0..20 {
            for x in 0..20 {
                patched.put_pixel(x, y, image::Rgba([250, 250, 250, 255]));
            }
        }
        let ir = IrisRecolour { color: Some([0.08, 0.2, 0.55]), strength: 1.0, mask: IrisMask::Iris, discs: eyes.map(|e| e.map(|v| v as f32)).to_vec(), sclera: Some([0.5, 0.5, 0.5]) };
        let (a, ra) = recolour_iris(&img, &ir, true);
        let (b, rb) = recolour_iris(&patched, &ir, true);
        assert!(ra.fits.is_empty() && ra.discs == ir.discs);
        assert_eq!(ra.means, rb.means);
        // outside the discs it changed too, the same way in both
        assert_ne!(a.get_pixel(64, 10).0, img.get_pixel(64, 10).0);
        assert_eq!(a.get_pixel(64, 10).0, b.get_pixel(64, 10).0);
        assert_eq!(a.get_pixel(32, 96).0, b.get_pixel(32, 96).0);
        // without the sclera colour: the same image
        assert_eq!(recolour_iris(&img, &IrisRecolour { sclera: None, ..ir }, true).0, a);
    }

    /// Strength 0 changes nothing (a cook gives the plain cook's bytes); 0.5 lands halfway in
    /// linear light; the sclera colour multiplies outside the iris, not inside it.
    #[test]
    fn iris_strength_and_sclera() {
        let dir = std::env::temp_dir().join("fv texcache iris strength");
        fs::create_dir_all(&dir).unwrap();
        let src = dir.join("eyes.png");
        let img = synthetic_eyes(128, 128, &[[0.25, 0.25, 0.11], [0.75, 0.25, 0.11]], [110, 66, 36]);
        img.save(&src).unwrap();
        let ir = |strength, sclera| IrisRecolour { color: Some([0.08, 0.2, 0.55]), strength, mask: IrisMask::Eye, discs: vec![[0.25, 0.25, 0.11], [0.75, 0.25, 0.11]], sclera };
        let none = CookOptions { srgb: true, compose: Compose { iris: Some(ir(0.0, None)), ..Default::default() }, ..Default::default() };
        assert_eq!(cook(&src, &none).unwrap(), cook(&src, &CookOptions { srgb: true, ..Default::default() }).unwrap());
        // an iris texel (q 0.6): half strength is the linear mean of none and full
        let (full, _) = recolour_iris(&img, &ir(1.0, None), true);
        let (half, _) = recolour_iris(&img, &ir(0.5, None), true);
        let lin = |p: [u8; 4], c: usize| srgb_to_linear(p[c] as f32 / 255.0);
        let (x, y) = (40, 32);
        for c in 0..3 {
            let want = (lin(img.get_pixel(x, y).0, c) + lin(full.get_pixel(x, y).0, c)) * 0.5;
            assert!((lin(half.get_pixel(x, y).0, c) - want).abs() < 0.004, "channel {c}");
        }
        // the sclera colour halves red outside, and leaves the iris centre alone
        let (tinted, _) = recolour_iris(&img, &ir(0.0, Some([0.5, 1.0, 1.0])), true);
        let s = (5, 100);
        assert!((lin(tinted.get_pixel(s.0, s.1).0, 0) - 0.5 * lin(img.get_pixel(s.0, s.1).0, 0)).abs() < 0.004);
        assert_eq!(tinted.get_pixel(s.0, s.1).0[1], img.get_pixel(s.0, s.1).0[1]);
        assert_eq!(tinted.get_pixel(x, y).0, img.get_pixel(x, y).0);
    }

    #[test]
    fn iris_parse_and_key() {
        let ok = IrisRecolour::parse("0.1,0.2,0.3|1.5|eye|0.249,0.249,0.108;0.749,0.249,0.108|-").unwrap();
        assert_eq!(ok, IrisRecolour { color: Some([0.1, 0.2, 0.3]), strength: 1.0, mask: IrisMask::Eye, discs: vec![[0.249, 0.249, 0.108], [0.749, 0.249, 0.108]], sclera: None });
        assert_eq!(IrisRecolour::parse("-|0|iris|0.5,0.5,0.5|1,1,1").unwrap().sclera, Some([1.0, 1.0, 1.0]));
        for bad in [
            "0,0,0|1|eye|0.25,0.25,0.1",
            "0,0,0|1|eye|0.25,0.25,0.1|-|-",
            "0,0,0|1|both|0.25,0.25,0.1|-",
            "0,0,0|1|eye||-",
            "0,0,0|1|eye|0.2,0.2,0.1;0.4,0.2,0.1;0.6,0.2,0.1;0.8,0.2,0.1;0.5,0.5,0.1|-",
            "0,0,0|1|eye|0.25,0.25,0|-",
            "0,0,0|1|eye|0.25,0.25,0.6|-",
            "0,0,0|1|eye|0.25,0.25|-",
            "0,0,NaN|1|eye|0.25,0.25,0.1|-",
            "0,0,0|inf|eye|0.25,0.25,0.1|-",
            "0,0,0|1|eye|0.25,inf,0.1|-",
            "0,-0.1,0|1|eye|0.25,0.25,0.1|-",
            "0,0,0|x|eye|0.25,0.25,0.1|-",
        ] {
            assert!(IrisRecolour::parse(bad).is_err(), "{bad}");
        }
        let dir = std::env::temp_dir().join("fv texcache iris key");
        fs::create_dir_all(&dir).unwrap();
        let src = dir.join("flat.png");
        RgbaImage::from_pixel(8, 8, image::Rgba([1, 2, 3, 255])).save(&src).unwrap();
        let meta = fs::metadata(&src).unwrap();
        let key = |iris: Option<IrisRecolour>| entry_key(&src, &meta, &CookOptions { srgb: true, compose: Compose { iris, ..Default::default() }, ..Default::default() }).unwrap();
        // the plain key is the one cooked before `ir` existed
        let plain = key(None);
        assert_eq!(plain, entry_key(&src, &meta, &CookOptions { srgb: true, ..Default::default() }).unwrap());
        let k = key(Some(ok.clone()));
        assert_ne!(k, plain);
        assert_ne!(k, key(Some(IrisRecolour { color: Some([0.1, 0.2, 0.31]), ..ok.clone() })));
        assert_ne!(k, key(Some(IrisRecolour { strength: 0.5, ..ok.clone() })));
        assert_ne!(k, key(Some(IrisRecolour { mask: IrisMask::Iris, ..ok.clone() })));
        assert_ne!(k, key(Some(IrisRecolour { discs: vec![[0.249, 0.249, 0.11]], ..ok.clone() })));
        assert_ne!(k, key(Some(IrisRecolour { sclera: Some([1.0, 0.9, 0.9]), ..ok.clone() })));
        assert_eq!(k, key(Some(ok)));
    }
}
