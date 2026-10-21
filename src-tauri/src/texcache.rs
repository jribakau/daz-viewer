//! Compressed texture cache. A texture is decoded once, given a full mip chain and compressed to
//! BC7, and kept as a KTX2 file in the app's cache folder. Later loads read it straight into the
//! GPU: no JPEG decode, no mipmap generation, and a quarter of the memory of RGBA8.
//!
//! Entries are keyed by the source's path, size and modification time plus how it is sampled
//! (sRGB colour or linear data, and whether three.js flips it), so editing a texture re-cooks it.
//! The base level's sides are multiples of 32, which lets `serve` drop up to three top levels
//! and still hand WebGPU a base whose sides are whole 4x4 blocks.

use std::collections::HashMap;
use std::fs;
use std::io::Write;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Condvar, Mutex};
use std::time::{SystemTime, UNIX_EPOCH};

use image::{imageops, ImageReader};
use rayon::prelude::*;

/// Bump when the cooked output changes, so old entries are cooked again.
/// 3: resized bases filtered as the mips are (linear light); colour maps averaged by alpha.
const COOKER_VERSION: u32 = 3;
/// WebGPU's default limit for 2D textures.
const MAX_SIZE: u32 = 8192;
/// Cooks running at once, in 4K textures: an 8K one counts as four. Decoding is single-threaded,
/// encoding spreads across cores; the limit bounds memory (a decoded 4K source plus its first two
/// mips as floats is about 144 MB, an 8K one four times that), so at most about 1.2 GB.
const MAX_COOKS: usize = 8;
pub const DEFAULT_CAP_BYTES: u64 = 20 * 1024 * 1024 * 1024;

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
}

/// A colour's alpha from another image, and PBRSkin makeup laid over it. Paths are resolved
/// source files; `None` for a map the material lacks.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Compose {
    /// Cutout map whose green channel becomes the alpha (three.js samples alpha maps' green).
    pub alpha: Option<PathBuf>,
    pub makeup: Option<Makeup>,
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
    /// glTF metallic-roughness from a roughness map: roughness in green, full metalness in blue
    /// (the material's metalness factor scales it).
    RoughnessMetal,
    /// A tangent-space normal map derived from a bump (height) map, green already inverted as
    /// `FlipGreen` does: glTF has no bump maps, and DAZ skin keeps its pores in them.
    BumpNormal,
}

impl Channels {
    /// The `ch=` query value: `ng`, `mr` or `bn`.
    pub fn parse(v: Option<&str>) -> Self {
        match v {
            Some("ng") => Self::FlipGreen,
            Some("mr") => Self::RoughnessMetal,
            Some("bn") => Self::BumpNormal,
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
}

impl TexCache {
    pub fn new(dir: PathBuf) -> Self {
        Self {
            dir,
            cap_bytes: AtomicU64::new(DEFAULT_CAP_BYTES),
            total: AtomicU64::new(u64::MAX),
            cooking: Mutex::new(HashMap::new()),
            slots: (Mutex::new(0), Condvar::new()),
        }
    }

    pub fn dir(&self) -> &Path {
        &self.dir
    }

    pub fn set_cap(&self, bytes: u64) {
        self.cap_bytes.store(bytes, Ordering::Relaxed);
    }

    /// The cooked KTX2 for `src`, cooking it first if needed, with levels larger than `max`
    /// on their long edge left out, and the size of the full chain's base level.
    pub fn serve(&self, src: &Path, opts: &CookOptions, max: u32) -> Result<(Vec<u8>, (u32, u32)), String> {
        let path = self.cooked(src, opts)?;
        let bytes = fs::read(&path).map_err(|e| e.to_string())?;
        let trimmed = trim_levels(&bytes, max)?;
        Ok((trimmed, (u32_at(&bytes, 20), u32_at(&bytes, 24))))
    }

    /// Path of the cooked file for `src`, cooking it if it isn't cached.
    pub fn cooked(&self, src: &Path, opts: &CookOptions) -> Result<PathBuf, String> {
        let meta = fs::metadata(src).map_err(|e| format!("{}: {e}", src.display()))?;
        let key = entry_key(src, &meta, opts)?;
        let path = self.dir.join(format!("{key}.ktx2"));
        if touch(&path) {
            return Ok(path);
        }
        let lock = {
            let mut map = self.cooking.lock().map_err(|e| e.to_string())?;
            map.entry(key.clone()).or_insert_with(|| Arc::new(Mutex::new(()))).clone()
        };
        let result = {
            let _guard = lock.lock().map_err(|e| e.to_string())?;
            // another request may have cooked it while this one waited
            if path.exists() {
                Ok(())
            } else {
                let _slot = self.slot(cook_weight(src));
                self.write_entry(&path, &cook(src, opts)?)
            }
        };
        if let Ok(mut map) = self.cooking.lock() {
            map.remove(&key);
        }
        result.map(|_| path)
    }

    fn write_entry(&self, path: &Path, bytes: &[u8]) -> Result<(), String> {
        fs::create_dir_all(&self.dir).map_err(|e| e.to_string())?;
        let tmp = path.with_extension(format!("tmp{}", std::process::id()));
        let mut f = fs::File::create(&tmp).map_err(|e| e.to_string())?;
        f.write_all(bytes).map_err(|e| e.to_string())?;
        drop(f);
        fs::rename(&tmp, path).map_err(|e| {
            let _ = fs::remove_file(&tmp);
            e.to_string()
        })?;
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

    pub fn clear(&self) -> Result<(), String> {
        for (path, _, _) in self.entries() {
            fs::remove_file(&path).map_err(|e| e.to_string())?;
        }
        self.total.store(0, Ordering::Relaxed);
        Ok(())
    }

    fn measured_total(&self) -> u64 {
        match self.total.load(Ordering::Relaxed) {
            u64::MAX => self.usage().1,
            t => t,
        }
    }

    /// Deletes the least recently used entries until the cache is under 90% of its cap.
    fn evict(&self) {
        let mut entries = self.entries();
        entries.sort_by_key(|e| e.2);
        let target = self.cap_bytes.load(Ordering::Relaxed) / 10 * 9;
        let mut total: u64 = entries.iter().map(|e| e.1).sum();
        for (path, size, _) in entries {
            if total <= target {
                break;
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
                Some((e.path(), m.len(), m.modified().unwrap_or(UNIX_EPOCH)))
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
    image::image_dimensions(src).map_or(1, |(w, h)| ((w as u64 * h as u64).div_ceil(4096 * 4096) as usize).clamp(1, MAX_COOKS))
}

/// Marks an entry as used (eviction goes by modification time). False if it doesn't exist.
fn touch(path: &Path) -> bool {
    match fs::OpenOptions::new().append(true).open(path) {
        Ok(f) => {
            let _ = f.set_modified(SystemTime::now());
            true
        }
        Err(_) => false,
    }
}

/// FNV-1a: stable across builds, unlike std's hasher.
fn fnv1a(bytes: &[u8], mut h: u64) -> u64 {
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
    if let Some(alpha) = &opts.compose.alpha {
        desc += &format!("|alpha:{}", file_desc(alpha)?);
    }
    if let Some(mk) = &opts.compose.makeup {
        let f = |p: &Option<PathBuf>| p.as_deref().map(file_desc).transpose().map(|d| d.unwrap_or_default());
        desc += &format!("|mk:{}:{:?}:{}:{:?}:{}:{}", mk.base_is_source as u8, mk.factor, f(&mk.color)?, mk.tint, f(&mk.weight)?, mk.weight_factor);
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

/// Decodes, resizes, composes, builds mips and BC7-encodes `src` into a KTX2 file.
pub fn cook(src: &Path, opts: &CookOptions) -> Result<Vec<u8>, String> {
    let mut rgba = decode(src)?;
    let (w, h) = base_size(rgba.width(), rgba.height());
    if (w, h) != rgba.dimensions() {
        rgba = resize(&rgba, w, h, opts.srgb);
    }
    if let Some(mk) = &opts.compose.makeup {
        rgba = bake_makeup(&rgba, mk, opts.srgb)?;
    }
    if let Some(alpha) = &opts.compose.alpha {
        let a = decode_at(alpha, w, h)?;
        for (p, q) in rgba.pixels_mut().zip(a.pixels()) {
            p.0[3] = q.0[1];
        }
    }
    // derived in file orientation: the slope signs assume rows run top-down
    if opts.channels == Channels::BumpNormal {
        rgba = bump_to_normal(&rgba, opts.flip);
    }
    if opts.flip {
        imageops::flip_vertical_in_place(&mut rgba);
    }
    match opts.channels {
        Channels::AsIs | Channels::BumpNormal => {}
        Channels::FlipGreen => rgba.pixels_mut().for_each(|p| p.0[1] = 255 - p.0[1]),
        Channels::RoughnessMetal => rgba.pixels_mut().for_each(|p| p.0 = [p.0[0], p.0[1], 255, 255]),
    }
    let alpha = rgba.pixels().any(|p| p.0[3] != 255);

    let mut levels = vec![encode_bc7(rgba.as_raw(), w, h, alpha)];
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
        levels.push(encode_bc7(&to_bytes(&next, opts.srgb), lw, lh, alpha));
        prev = Some(next);
    }
    Ok(write_ktx2(w, h, opts, &levels))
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

/// Slope per unit of height difference between neighbouring texels: how steep a bump map's normals
/// come out at a glTF normal scale of 1. Tuned for 8-bit DAZ pore maps, whose neighbouring texels
/// differ by a few levels; the material's normal scale carries the DAZ bump strength on top.
const BUMP_NORMAL_SLOPE: f32 = 10.0;

/// A normal map from a height map, in file orientation (rows top-down, x right, y down), in the
/// convention glTF uses for a mesh without tangents: three's derivative frame with green inverted
/// (see `FlipGreen`). The normal leans away from rising height, red = -dH/du and green = -dH/dv in
/// three's frame. u runs with x. For a texture three.js flips on upload (`flip`), v runs up the
/// image, so -dH/dv = +dH/dy, and the inversion makes green -dH/dy; unflipped, v runs down and
/// green ends up +dH/dy. Edges wrap, as DAZ maps repeat. Height is the pixel's luma.
fn bump_to_normal(src: &image::RgbaImage, flip: bool) -> image::RgbaImage {
    let sy = if flip { -1.0 } else { 1.0 };
    let (w, h) = src.dimensions();
    let (wu, hu) = (w as usize, h as usize);
    let px = src.as_raw();
    let height: Vec<f32> = px
        .par_chunks(4)
        .map(|p| (p[0] as f32 * 0.299 + p[1] as f32 * 0.587 + p[2] as f32 * 0.114) / 255.0)
        .collect();
    let mut out = vec![0u8; wu * hu * 4];
    out.par_chunks_mut(wu * 4).enumerate().for_each(|(y, row)| {
        let (y0, y1) = ((y + hu - 1) % hu, (y + 1) % hu);
        for x in 0..wu {
            let (x0, x1) = ((x + wu - 1) % wu, (x + 1) % wu);
            let dx = (height[y * wu + x1] - height[y * wu + x0]) * 0.5;
            let dy = (height[y1 * wu + x] - height[y0 * wu + x]) * 0.5;
            let (nx, ny, nz) = (-dx * BUMP_NORMAL_SLOPE, sy * dy * BUMP_NORMAL_SLOPE, 1.0f32);
            let len = (nx * nx + ny * ny + nz * nz).sqrt();
            let enc = |v: f32| ((v / len * 0.5 + 0.5) * 255.0).round().clamp(0.0, 255.0) as u8;
            row[x * 4..x * 4 + 4].copy_from_slice(&[enc(nx), enc(ny), enc(nz), 255]);
        }
    });
    image::RgbaImage::from_raw(w, h, out).expect("normal map buffer matches its size")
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
fn encode_bc7(px: &[u8], w: u32, h: u32, alpha: bool) -> Vec<u8> {
    let (bw, bh) = (w.div_ceil(4) * 4, h.div_ceil(4) * 4);
    let padded;
    let data = if (bw, bh) == (w, h) {
        px
    } else {
        padded = pad(px, w, h, bw, bh);
        &padded[..]
    };
    // "ultra fast" is 18x quicker than "fast" for 0.3 dB less PSNR on a 4K colour map (45.7 dB)
    let settings = if alpha { intel_tex_2::bc7::alpha_ultra_fast_settings() } else { intel_tex_2::bc7::opaque_ultra_fast_settings() };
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

fn write_ktx2(w: u32, h: u32, opts: &CookOptions, levels: &[Vec<u8>]) -> Vec<u8> {
    let dfd = bc7_dfd(opts.srgb);
    // sorted by key; "ru": rows run upwards when flipped, as three.js expects
    let mut kvd = kv_entry("KTXorientation", if opts.flip { "ru" } else { "rd" });
    kvd.extend(kv_entry("KTXwriter", "figure-viewer texcache"));
    let level_index_len = levels.len() * 24;
    let dfd_offset = HEADER_LEN + level_index_len;
    let kvd_offset = dfd_offset + dfd.len();
    let mut data_offset = kvd_offset + kvd.len();
    // levels are stored smallest first, each aligned to the 16-byte block size
    let mut offsets = vec![0usize; levels.len()];
    for i in (0..levels.len()).rev() {
        data_offset = data_offset.div_ceil(16) * 16;
        offsets[i] = data_offset;
        data_offset += levels[i].len();
    }

    let mut out = Vec::with_capacity(data_offset);
    out.extend_from_slice(&KTX2_ID);
    let vk = if opts.srgb { VK_FORMAT_BC7_SRGB } else { VK_FORMAT_BC7_UNORM };
    for v in [vk, 1, w, h, 0, 0, 1, levels.len() as u32, 0] {
        out.extend_from_slice(&v.to_le_bytes());
    }
    for v in [dfd_offset as u32, dfd.len() as u32, kvd_offset as u32, kvd.len() as u32] {
        out.extend_from_slice(&v.to_le_bytes());
    }
    out.extend_from_slice(&0u64.to_le_bytes()); // sgd offset
    out.extend_from_slice(&0u64.to_le_bytes()); // sgd length
    for (i, l) in levels.iter().enumerate() {
        for v in [offsets[i] as u64, l.len() as u64, l.len() as u64] {
            out.extend_from_slice(&v.to_le_bytes());
        }
    }
    out.extend_from_slice(&dfd);
    out.extend_from_slice(&kvd);
    for i in (0..levels.len()).rev() {
        out.resize(offsets[i], 0);
        out.extend_from_slice(&levels[i]);
    }
    out
}

fn u32_at(b: &[u8], at: usize) -> u32 {
    u32::from_le_bytes(b[at..at + 4].try_into().unwrap())
}

fn u64_at(b: &[u8], at: usize) -> u64 {
    u64::from_le_bytes(b[at..at + 8].try_into().unwrap())
}

/// The same KTX2 without the levels larger than `max` on their long edge. Only drops levels
/// whose replacement base still has sides that are whole 4x4 blocks.
fn trim_levels(b: &[u8], max: u32) -> Result<Vec<u8>, String> {
    if b.len() < HEADER_LEN || b[..12] != KTX2_ID {
        return Err("not a KTX2 file".into());
    }
    let (w, h, count) = (u32_at(b, 20), u32_at(b, 24), u32_at(b, 40) as usize);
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
        return Ok(b.to_vec());
    }
    let levels: Vec<&[u8]> = (skip..count)
        .map(|i| {
            let at = HEADER_LEN + i * 24;
            let (off, len) = (u64_at(b, at) as usize, u64_at(b, at + 8) as usize);
            &b[off..off + len]
        })
        .collect();
    let dfd = &b[u32_at(b, 48) as usize..(u32_at(b, 48) + u32_at(b, 52)) as usize];
    let kvd = &b[u32_at(b, 56) as usize..(u32_at(b, 56) + u32_at(b, 60)) as usize];
    let level_index_len = levels.len() * 24;
    let dfd_offset = HEADER_LEN + level_index_len;
    let kvd_offset = dfd_offset + dfd.len();
    let mut data_offset = kvd_offset + kvd.len();
    let mut offsets = vec![0usize; levels.len()];
    for i in (0..levels.len()).rev() {
        data_offset = data_offset.div_ceil(16) * 16;
        offsets[i] = data_offset;
        data_offset += levels[i].len();
    }
    let mut out = Vec::with_capacity(data_offset);
    out.extend_from_slice(&b[..20]);
    out.extend_from_slice(&(w >> skip).max(1).to_le_bytes());
    out.extend_from_slice(&(h >> skip).max(1).to_le_bytes());
    out.extend_from_slice(&b[28..40]);
    out.extend_from_slice(&(levels.len() as u32).to_le_bytes());
    out.extend_from_slice(&b[44..48]);
    for v in [dfd_offset as u32, dfd.len() as u32, kvd_offset as u32, kvd.len() as u32] {
        out.extend_from_slice(&v.to_le_bytes());
    }
    out.extend_from_slice(&b[64..80]);
    for (i, l) in levels.iter().enumerate() {
        for v in [offsets[i] as u64, l.len() as u64, l.len() as u64] {
            out.extend_from_slice(&v.to_le_bytes());
        }
    }
    out.extend_from_slice(dfd);
    out.extend_from_slice(kvd);
    for i in (0..levels.len()).rev() {
        out.resize(offsets[i], 0);
        out.extend_from_slice(levels[i]);
    }
    Ok(out)
}

#[cfg(test)]
mod tests {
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
        assert_eq!(bump_to_normal(&flat, true).get_pixel(1, 1).0, [128, 128, 255, 255]);
        let n = bump_to_normal(&img, true);
        // at the vertical edge (x = 3 -> 4) in the top rows: slope along +x only
        let p = n.get_pixel(3, 1).0;
        assert!(p[0] < 128 && p[1] == 128 && p[2] < 255, "{p:?}");
        assert_eq!(n.get_pixel(4, 1).0, p);
        // at the horizontal edge (y = 3 -> 4) in the left columns: a rise down the image
        let q = n.get_pixel(1, 3).0;
        assert!(q[0] == 128 && q[1] < 128, "{q:?}");
        let r = bump_to_normal(&img, false).get_pixel(1, 3).0;
        assert!(r[1] > 128 && (r[1] as i32 + q[1] as i32 - 255).abs() <= 1, "{r:?} vs {q:?}");
        // rows wrap: the bottom row sees the top row as its neighbour and leans back up
        assert!(n.get_pixel(1, 7).0[1] > 128);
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
        let o = u64_at(&ktx, HEADER_LEN + 24) as usize;
        let mut px = vec![0u32; 32 * 32];
        texture2ddecoder::decode_bc7(&ktx[o..o + 8 * 8 * 16], 32, 32, &mut px).unwrap();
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
        let _ = encode_bc7(img.as_raw(), w, h, false);
        println!("bc7 ultra fast, all cores: {:.0} ms", t.elapsed().as_secs_f64() * 1e3);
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
        // level 0 is 64x32 blocks of 16 bytes
        assert_eq!(u64_at(&ktx, HEADER_LEN + 8), 64 * 32 * 16);
        let t = trim_levels(&ktx, 64).unwrap();
        assert_eq!((u32_at(&t, 20), u32_at(&t, 24), u32_at(&t, 40)), (64, 32, 7));
        assert_eq!(u64_at(&t, HEADER_LEN + 8), 16 * 8 * 16);
        // the kept levels are the same bytes
        let at = |b: &[u8], i: usize| {
            let o = u64_at(b, HEADER_LEN + i * 24) as usize;
            b[o..o + u64_at(b, HEADER_LEN + i * 24 + 8) as usize].to_vec()
        };
        assert_eq!(at(&t, 0), at(&ktx, 2));
        assert_eq!(at(&t, 6), at(&ktx, 8));

        let cache = TexCache::new(dir.join("cache"));
        cache.clear().unwrap();
        let p1 = cache.cooked(&src, &CookOptions::default()).unwrap();
        let p2 = cache.cooked(&src, &CookOptions::default()).unwrap();
        assert_eq!(p1, p2);
        assert_eq!(cache.usage().0, 1);
        cache.clear().unwrap();
        assert_eq!(cache.usage().0, 0);
    }

    #[test]
    fn channel_variants() {
        let dir = std::env::temp_dir().join("fv texcache channels");
        fs::create_dir_all(&dir).unwrap();
        let src = dir.join("flat.png");
        RgbaImage::from_pixel(32, 32, image::Rgba([128, 200, 40, 255])).save(&src).unwrap();
        let base_texel = |opts: CookOptions| {
            let ktx = cook(&src, &opts).unwrap();
            let o = u64_at(&ktx, HEADER_LEN) as usize;
            let mut px = vec![0u32; 32 * 32];
            texture2ddecoder::decode_bc7(&ktx[o..o + 8 * 8 * 16], 32, 32, &mut px).unwrap();
            // BGRA
            let p = px[0];
            [(p >> 16) as u8, (p >> 8) as u8, p as u8]
        };
        let near = |a: [u8; 3], b: [u8; 3]| a.iter().zip(b).all(|(x, y)| x.abs_diff(y) <= 2);
        assert!(near(base_texel(CookOptions::default()), [128, 200, 40]));
        assert!(near(base_texel(CookOptions { channels: Channels::FlipGreen, ..Default::default() }), [128, 55, 40]));
        assert!(near(base_texel(CookOptions { channels: Channels::RoughnessMetal, ..Default::default() }), [128, 200, 255]));
        // variants are separate entries; the plain key is unchanged by the option existing
        let meta = fs::metadata(&src).unwrap();
        let plain = entry_key(&src, &meta, &CookOptions::default()).unwrap();
        assert_ne!(plain, entry_key(&src, &meta, &CookOptions { channels: Channels::FlipGreen, ..Default::default() }).unwrap());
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
            let o = u64_at(ktx, HEADER_LEN) as usize;
            let mut px = vec![0u32; 32 * 32];
            texture2ddecoder::decode_bc7(&ktx[o..o + 8 * 8 * 16], 32, 32, &mut px).unwrap();
            let p = px[x];
            [(p >> 16) as u8, (p >> 8) as u8, p as u8, (p >> 24) as u8]
        };
        let near = |a: [u8; 4], b: [u8; 4]| a.iter().zip(b).all(|(x, y)| x.abs_diff(y) <= 3);
        let with_alpha = CookOptions { srgb: true, compose: Compose { alpha: Some(alpha.clone()), makeup: None }, ..Default::default() };
        assert!(near(texel(&cook(&base, &with_alpha).unwrap(), 0), [200, 100, 50, 77]));
        let mk = Makeup { base_is_source: true, factor: [1.0, 1.0, 1.0], color: Some(paint.clone()), tint: [1.0, 1.0, 1.0], weight: Some(mask.clone()), weight_factor: 1.0 };
        let with_makeup = CookOptions { srgb: true, compose: Compose { alpha: None, makeup: Some(mk.clone()) }, ..Default::default() };
        let ktx = cook(&base, &with_makeup).unwrap();
        assert!(near(texel(&ktx, 0), [200, 100, 50, 255]), "masked out: the base");
        assert!(near(texel(&ktx, 20), [0, 0, 255, 255]), "masked in: the paint");
        // half weight blends in linear light: sRGB 200 and 0 meet at linear 0.29, sRGB 148
        let half = Makeup { weight: None, weight_factor: 0.5, ..mk.clone() };
        let ktx = cook(&base, &CookOptions { srgb: true, compose: Compose { alpha: None, makeup: Some(half) }, ..Default::default() }).unwrap();
        let p = texel(&ktx, 0);
        assert!(p[0].abs_diff(148) <= 4 && p[2].abs_diff(188) <= 4, "{p:?}");
        // a flat base: the factor, not the cooked image
        let flat = Makeup { base_is_source: false, factor: [0.0, 1.0, 0.0], weight: None, weight_factor: 0.0, ..mk };
        let ktx = cook(&paint, &CookOptions { srgb: true, compose: Compose { alpha: None, makeup: Some(flat.clone()) }, ..Default::default() }).unwrap();
        assert!(near(texel(&ktx, 0), [0, 255, 0, 255]));
        // every composed source is part of the key
        let meta = fs::metadata(&base).unwrap();
        let k1 = entry_key(&base, &meta, &with_alpha).unwrap();
        let k2 = entry_key(&base, &meta, &with_makeup).unwrap();
        assert_ne!(k1, k2);
        assert_ne!(k1, entry_key(&base, &meta, &CookOptions::default()).unwrap());
    }
}
