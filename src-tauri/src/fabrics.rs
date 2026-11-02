//! The built-in fabric details' maps (the Clothes tab's Denim, Canvas, ...): for each, a tileable
//! height map and roughness multiplier the renderer lays over a garment as a tiled detail, and a
//! shaded preview for the tab's tiles. They are made here from functions periodic on the tile, so
//! the right edge continues into the left and the bottom into the top, and written into the
//! installed-content library under `Runtime/Textures/FigureViewer/Fabrics/v1/` when missing, where
//! the renderer's fabric table (figure/materials/fabric.cpp) names them by rel. Deterministic: a
//! changed pattern goes into a new `v<N>` folder, so a library made by an older build isn't stale.
//!
//! One texture tile holds several repeats of the weave, so the mips stay clean. Threads per tile
//! (across x by down y): denim 64 x 48 (3/1 twill), canvas 32 x 32, linen 48 x 48 (plain), knit 32
//! wales x 40 courses, satin 96 x 64 (8-shaft), corduroy 16 wales, leather about 14 grain cells.
//! Warp, wales and corduroy's wales run down the image (along v).
//!
//! The height maps are 8-bit: the cooker decodes every source to RGBA8 (texcache.rs `decode`)
//! before `bump_to_normal` takes its luma, so 16 bits would be thrown away.

use std::f32::consts::{PI, TAU};
use std::fs;
use std::path::Path;
use std::sync::Mutex;

use image::{GrayImage, ImageFormat, RgbImage};
use rayon::prelude::*;

use crate::images::write_new;

/// The fabric keys, as `material.set {fabric}` takes them.
pub const KEYS: [&str; 7] = ["denim", "canvas", "linen", "knit", "satin", "corduroy", "leather"];

/// The maps' folder under the library.
pub const DIR: &str = "Runtime/Textures/FigureViewer/Fabrics/v1";

/// The height and roughness maps' side, in pixels.
pub const SIZE: u32 = 512;

/// The preview's side, in pixels.
pub const PREVIEW: u32 = 256;

/// Skin's micro-relief (figure/materials/fabric.hpp, which names it by this rel): the renderer lays
/// it over skin as a tiled detail, one tile 25.6 mm on the skin. A height map like the fabrics', with
/// no roughness or preview: it is no choice in the Clothes tab.
pub const SKIN_MICRO_REL: &str = "/Runtime/Textures/FigureViewer/Skin/v1/micro-height.png";

/// The micro-relief's side, in pixels: 25 microns a texel, so a crease is two or three texels wide.
pub const SKIN_MICRO_SIZE: u32 = 1024;

/// Sweat's tile (figure/materials/procedural.hpp, which names these by rel): the beads' height, baked
/// to a normal map, and what the shader reads per bead and for the film. One tile is 51.2 mm on the skin.
pub const SWEAT_HEIGHT_REL: &str = "/Runtime/Textures/FigureViewer/Sweat/v3/drops-height.png";
pub const SWEAT_COVER_REL: &str = "/Runtime/Textures/FigureViewer/Sweat/v3/drops-cover.png";

/// The sweat tile's side, in pixels: 50 microns a texel, so the smallest bead is about 8 across.
pub const SWEAT_SIZE: u32 = 1024;

/// The three files of a fabric.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Map {
    /// Tileable height, 8-bit grey, its full range used.
    Height,
    /// Tileable roughness multiplier, 8-bit grey, mean about 0.5.
    Rough,
    /// The fabric's relief lit from the upper left in neutral grey, sRGB.
    Preview,
}

impl Map {
    pub const ALL: [Map; 3] = [Map::Height, Map::Rough, Map::Preview];

    fn suffix(self) -> &'static str {
        match self {
            Map::Height => "height",
            Map::Rough => "rough",
            Map::Preview => "preview",
        }
    }
}

/// A fabric map's library rel: `/Runtime/Textures/FigureViewer/Fabrics/v1/<key>-<map>.png`.
pub fn rel(key: &str, map: Map) -> String {
    format!("/{DIR}/{key}-{}.png", map.suffix())
}

/// A fabric's three maps.
pub struct Maps {
    pub height: GrayImage,
    pub rough: GrayImage,
    pub preview: RgbImage,
}

/// One `ensure` at a time in this process (the startup one and a command's); other instances
/// are kept apart by `write_new`'s temporaries.
static ENSURING: Mutex<()> = Mutex::new(());

/// Makes the fabric files `library` doesn't have yet. Returns how many it wrote.
pub fn ensure(library: &Path) -> Result<usize, String> {
    let _one = ENSURING.lock().unwrap_or_else(|e| e.into_inner());
    let dir = library.join(DIR);
    let mut written = 0;
    for key in KEYS {
        let path = |map: Map| library.join(rel(key, map).trim_start_matches('/'));
        let missing: Vec<Map> = Map::ALL.into_iter().filter(|&m| !path(m).is_file()).collect();
        if missing.is_empty() {
            continue;
        }
        fs::create_dir_all(&dir).map_err(|e| format!("{}: {e}", dir.display()))?;
        let maps = generate(key).expect("a known fabric");
        for map in missing {
            let bytes = match map {
                Map::Height => png(maps.height.clone().into()),
                Map::Rough => png(maps.rough.clone().into()),
                Map::Preview => png(maps.preview.clone().into()),
            };
            let path = path(map);
            write_new(&path, &bytes).map_err(|e| format!("{}: {e}", path.display()))?;
            written += 1;
        }
    }
    let micro = library.join(SKIN_MICRO_REL.trim_start_matches('/'));
    if !micro.is_file() {
        if let Some(parent) = micro.parent() {
            fs::create_dir_all(parent).map_err(|e| format!("{}: {e}", parent.display()))?;
        }
        write_new(&micro, &png(skin_micro().into())).map_err(|e| format!("{}: {e}", micro.display()))?;
        written += 1;
    }
    let sweat_height = library.join(SWEAT_HEIGHT_REL.trim_start_matches('/'));
    let sweat_cover = library.join(SWEAT_COVER_REL.trim_start_matches('/'));
    if !sweat_height.is_file() || !sweat_cover.is_file() {
        if let Some(parent) = sweat_height.parent() {
            fs::create_dir_all(parent).map_err(|e| format!("{}: {e}", parent.display()))?;
        }
        let (height, cover) = sweat_tile();
        for (path, bytes) in [(&sweat_height, png(height.into())), (&sweat_cover, png(cover.into()))] {
            if !path.is_file() {
                write_new(path, &bytes).map_err(|e| format!("{}: {e}", path.display()))?;
                written += 1;
            }
        }
    }
    Ok(written)
}

fn png(img: image::DynamicImage) -> Vec<u8> {
    let mut out = std::io::Cursor::new(Vec::new());
    img.write_to(&mut out, ImageFormat::Png).expect("a PNG encodes into memory");
    out.into_inner()
}

/// The maps of fabric `key`, None for a key that isn't one of `KEYS`.
pub fn generate(key: &str) -> Option<Maps> {
    let fabric = fabric(key)?;
    let n = SIZE as usize;
    // 2 x 2 samples a pixel, so thin yarn edges don't alias
    let mut height = vec![0f32; n * n];
    let mut rough = vec![0f32; n * n];
    height.par_chunks_mut(n).zip(rough.par_chunks_mut(n)).enumerate().for_each(|(y, (hrow, rrow))| {
        for x in 0..n {
            let (mut h, mut r) = (0.0, 0.0);
            for (sx, sy) in [(0.25, 0.25), (0.75, 0.25), (0.25, 0.75), (0.75, 0.75)] {
                let s = fabric.sample((x as f32 + sx) / SIZE as f32, (y as f32 + sy) / SIZE as f32);
                h += s.height * 0.25;
                r += s.rough * 0.25;
            }
            hrow[x] = h;
            rrow[x] = r;
        }
    });
    // the height's full range, which the renderer's relief is a fraction of the tile for
    let (lo, hi) = height.iter().fold((f32::MAX, f32::MIN), |(lo, hi), &h| (lo.min(h), hi.max(h)));
    let span = (hi - lo).max(1e-6);
    height.iter_mut().for_each(|h| *h = (*h - lo) / span);
    // the multiplier's mean at 0.5, its contrast as the pattern made it
    let mean = rough.iter().map(|&r| r as f64).sum::<f64>() as f32 / rough.len() as f32;
    rough.iter_mut().for_each(|r| *r = (*r - mean + 0.5).clamp(0.0, 1.0));
    let grey = |v: &[f32]| GrayImage::from_raw(SIZE, SIZE, v.iter().map(|&x| (x * 255.0).round() as u8).collect()).expect("a full tile");
    Some(Maps { height: grey(&height), rough: grey(&rough), preview: preview(&height, &rough, fabric.preview_slope) })
}

/// The relief lit from the upper left: the tile halved, its normals from the height (wrapping, as
/// the tile repeats), neutral grey with a little gloss where the roughness map is low.
fn preview(height: &[f32], rough: &[f32], slope: f32) -> RgbImage {
    let (n, p) = (SIZE as usize, PREVIEW as usize);
    let half = |v: &[f32], x: usize, y: usize| (v[2 * y * n + 2 * x] + v[2 * y * n + 2 * x + 1] + v[(2 * y + 1) * n + 2 * x] + v[(2 * y + 1) * n + 2 * x + 1]) * 0.25;
    let h: Vec<f32> = (0..p * p).map(|i| half(height, i % p, i / p)).collect();
    let r: Vec<f32> = (0..p * p).map(|i| half(rough, i % p, i / p)).collect();
    let light = norm([-1.0, -1.0, 1.3]);
    let half_vec = norm([light[0], light[1], light[2] + 1.0]);
    let mut out = RgbImage::new(PREVIEW, PREVIEW);
    for (i, px) in out.pixels_mut().enumerate() {
        let (x, y) = (i % p, i / p);
        let at = |dx: isize, dy: isize| h[((y as isize + dy).rem_euclid(p as isize) as usize) * p + (x as isize + dx).rem_euclid(p as isize) as usize];
        // x right, y down the image, z out of it
        let dx = (at(1, 0) - at(-1, 0)) * 0.5 * slope;
        let dy = (at(0, 1) - at(0, -1)) * 0.5 * slope;
        let nrm = norm([-dx, -dy, 1.0]);
        let ndl = dot(nrm, light).max(0.0);
        let gloss = (1.0 - r[i]).powi(2) * dot(nrm, half_vec).max(0.0).powf(30.0) * 0.25;
        let lin = 0.035 + 0.4 * ndl * (0.8 + 0.2 * h[i]) + gloss;
        let c = to_srgb(lin);
        *px = image::Rgb([c, c, c]);
    }
    out
}

fn norm(v: [f32; 3]) -> [f32; 3] {
    let l = dot(v, v).sqrt();
    [v[0] / l, v[1] / l, v[2] / l]
}

fn dot(a: [f32; 3], b: [f32; 3]) -> f32 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}

fn to_srgb(lin: f32) -> u8 {
    let l = lin.clamp(0.0, 1.0);
    let s = if l <= 0.0031308 { l * 12.92 } else { 1.055 * l.powf(1.0 / 2.4) - 0.055 };
    (s * 255.0).round() as u8
}

// ------------------------------------------------------------------ sweat

/// One size of bead: a jittered grid of cells across the tile, one bead a cell, its radius a fraction
/// of the tile, and how early that size shows as the skin gets wetter.
struct BeadSize {
    cells: u32,
    radius: (f32, f32),
    early: (f32, f32),
    seed: u32,
}

/// Sweat starts as fine beads at the pores, which grow and run together: the small show first, the
/// large last, and there are many more small than large (each size about a ninth as many as the one
/// below it). Diameters, of a tile 51.2 mm across: 0.3-0.6 mm, 0.6-1.2 mm and 1.2-2.2 mm. A cell's
/// bead stays inside it with its neighbours' reach, so a bead is whole on the lattice.
const BEADS: [BeadSize; 3] = [
    BeadSize { cells: 56, radius: (0.00293, 0.00586), early: (0.55, 1.0), seed: 101 },
    BeadSize { cells: 24, radius: (0.00586, 0.0117), early: (0.25, 0.6), seed: 211 },
    BeadSize { cells: 9, radius: (0.0117, 0.0215), early: (0.06, 0.3), seed: 307 },
];

/// A bead is a spherical cap meeting the skin at this angle, so its highlight is a point and a rim, not
/// a lit disc: flat on top, steep at the edge.
const BEAD_CONTACT: f32 = std::f32::consts::FRAC_PI_3;

/// A cap's height over its footprint's radius, at `s` of the way out (0 the middle, 1 the edge).
fn bead_profile(s: f32) -> f32 {
    let (sin, cos) = BEAD_CONTACT.sin_cos();
    (((1.0 - (s * sin).powi(2)).max(0.0)).sqrt() - cos) / sin
}

/// At (u, v): the height as a fraction of the tile, and how early the bead there shows (0 off every
/// bead). A larger bead lies over what it covers; every lookup wraps, so the tile repeats.
fn sweat_beads_at(u: f32, v: f32) -> (f32, f32) {
    let (mut height, mut early) = (0.0f32, 0.0f32);
    for size in &BEADS {
        let n = size.cells;
        let (x, y) = (u * n as f32, v * n as f32);
        let (cx, cy) = (x.floor() as i64, y.floor() as i64);
        for dy in -1..=1 {
            for dx in -1..=1 {
                let (gx, gy) = (cx + dx, cy + dy);
                let id = (wrap(gx, n), wrap(gy, n));
                let at_x = gx as f32 + 0.1 + 0.8 * rand(id.0, id.1, size.seed);
                let at_y = gy as f32 + 0.1 + 0.8 * rand(id.0, id.1, size.seed ^ 0x2c1b_3c6d);
                let radius = size.radius.0 + (size.radius.1 - size.radius.0) * rand(id.0, id.1, size.seed ^ 0x51ed_270b);
                let d = ((x - at_x).powi(2) + (y - at_y).powi(2)).sqrt() / n as f32;
                if d >= radius {
                    continue;
                }
                let h = radius * bead_profile(d / radius);
                if h > height {
                    height = h;
                    early = size.early.0 + (size.early.1 - size.early.0) * rand(id.0, id.1, size.seed ^ 0x6a09_e667);
                }
            }
        }
    }
    (height, early)
}

/// The tile's two images. The height map is a grey of the height over the largest bead's rise, what
/// figure/materials/procedural.hpp's kSweatRelief is the full range of. The cover map's red is each
/// bead's `early`, so it shows once the skin is wet enough for it; green and blue are unused. (v1 had a
/// patchiness for the film in green, which read as blotches; v2 had paraboloid beads up to 3 mm, which
/// looked too big on a face and lit like discs.)
pub fn sweat_tile() -> (GrayImage, RgbImage) {
    let n = SWEAT_SIZE as usize;
    let top = bead_profile(0.0) * BEADS[2].radius.1;
    let rows: Vec<(Vec<u8>, Vec<u8>)> = (0..n)
        .into_par_iter()
        .map(|y| {
            let mut height = vec![0u8; n];
            let mut cover = vec![0u8; n * 3];
            for x in 0..n {
                // 2 x 2 samples a pixel, so a bead's edge doesn't alias
                let (mut h, mut early) = (0.0, 0.0f32);
                for (sx, sy) in [(0.25, 0.25), (0.75, 0.25), (0.25, 0.75), (0.75, 0.75)] {
                    let (bead, e) = sweat_beads_at((x as f32 + sx) / SWEAT_SIZE as f32, (y as f32 + sy) / SWEAT_SIZE as f32);
                    h += bead * 0.25;
                    early = early.max(e);
                }
                height[x] = ((h / top).clamp(0.0, 1.0) * 255.0).round() as u8;
                cover[x * 3] = (early * 255.0).round() as u8;
            }
            (height, cover)
        })
        .collect();
    let height = rows.iter().flat_map(|r| r.0.iter().copied()).collect();
    let cover: Vec<u8> = rows.iter().flat_map(|r| r.1.iter().copied()).collect();
    (GrayImage::from_raw(SWEAT_SIZE, SWEAT_SIZE, height).expect("a full tile"), RgbImage::from_raw(SWEAT_SIZE, SWEAT_SIZE, cover).expect("a full tile"))
}

// ------------------------------------------------------------------ the fabrics

struct Fabric {
    pattern: Pattern,
    seed: u32,
    /// The preview's slope per unit of height per preview pixel: how deep its relief looks.
    preview_slope: f32,
}

enum Pattern {
    Woven(Weave),
    Knit { wales: u32, courses: u32 },
    Corduroy { wales: u32 },
    Leather { cells: u32 },
}

/// Which thread is on top where warp `i` crosses weft `j`.
#[derive(Clone, Copy)]
enum Interlace {
    /// Over one, under one.
    Plain,
    /// Warp over three, under one, a step right each weft: diagonals rising to the right.
    Twill31,
    /// 8-shaft warp satin: under one weft in eight, the points scattered (move 3), long floats.
    Satin8,
}

struct Weave {
    warps: u32,
    wefts: u32,
    interlace: Interlace,
    /// Yarn width as a fraction of its pitch.
    warp_width: f32,
    weft_width: f32,
    /// How thick the slubs (thick spots along a yarn) get, and how many lie along a yarn per tile.
    slub: f32,
    slubs: u32,
    /// The yarn's cross-section: 1 round, lower flatter.
    round: f32,
    /// Loose fibre noise over everything.
    fuzz: f32,
    /// How much smoother a float's crown is than the rest (satin's shine).
    shine: f32,
}

impl Interlace {
    fn warp_over(self, i: u32, j: u32) -> bool {
        match self {
            Interlace::Plain => (i + j) % 2 == 0,
            Interlace::Twill31 => (i + j) % 4 != 0,
            Interlace::Satin8 => (i + 5 * j) % 8 != 0,
        }
    }
}

fn fabric(key: &str) -> Option<Fabric> {
    let woven = |w: Weave, seed: u32, preview_slope: f32| Fabric { pattern: Pattern::Woven(w), seed, preview_slope };
    Some(match key {
        "denim" => woven(
            Weave { warps: 64, wefts: 48, interlace: Interlace::Twill31, warp_width: 0.92, weft_width: 0.8, slub: 0.35, slubs: 5, round: 0.8, fuzz: 0.05, shine: 0.0 },
            11,
            8.0,
        ),
        "canvas" => woven(
            Weave { warps: 32, wefts: 32, interlace: Interlace::Plain, warp_width: 0.96, weft_width: 0.96, slub: 0.08, slubs: 3, round: 0.6, fuzz: 0.04, shine: 0.0 },
            23,
            6.0,
        ),
        "linen" => woven(
            Weave { warps: 48, wefts: 48, interlace: Interlace::Plain, warp_width: 0.78, weft_width: 0.74, slub: 0.6, slubs: 4, round: 0.85, fuzz: 0.07, shine: 0.0 },
            37,
            7.0,
        ),
        "satin" => woven(
            Weave { warps: 96, wefts: 64, interlace: Interlace::Satin8, warp_width: 1.0, weft_width: 0.9, slub: 0.03, slubs: 2, round: 0.5, fuzz: 0.01, shine: 0.6 },
            41,
            4.0,
        ),
        "knit" => Fabric { pattern: Pattern::Knit { wales: 32, courses: 40 }, seed: 53, preview_slope: 7.0 },
        "corduroy" => Fabric { pattern: Pattern::Corduroy { wales: 16 }, seed: 67, preview_slope: 5.0 },
        "leather" => Fabric { pattern: Pattern::Leather { cells: 14 }, seed: 79, preview_slope: 6.0 },
        _ => return None,
    })
}

/// A point of a fabric: its height (any scale, normalised later) and roughness (mean moved to 0.5 later).
struct Sample {
    height: f32,
    rough: f32,
}

impl Fabric {
    /// The fabric at (u, v) in the tile, both in [0, 1).
    fn sample(&self, u: f32, v: f32) -> Sample {
        match &self.pattern {
            Pattern::Woven(w) => woven(w, self.seed, u, v),
            Pattern::Knit { wales, courses } => knit(*wales, *courses, self.seed, u, v),
            Pattern::Corduroy { wales } => corduroy(*wales, self.seed, u, v),
            Pattern::Leather { cells } => leather(*cells, self.seed, u, v),
        }
    }
}

/// Two yarn systems crossing: the warp running down (along v), the weft across. Each yarn is a
/// rounded profile across it, raised where it floats over the other and lowered where it dips
/// under, eased between crossings; the higher of the two is the surface.
fn woven(w: &Weave, seed: u32, u: f32, v: f32) -> Sample {
    let (x, y) = (u * w.warps as f32, v * w.wefts as f32);
    let (i, j) = (wrap(x.floor() as i64, w.warps), wrap(y.floor() as i64, w.wefts));
    let (fx, fy) = (x - x.floor(), y - y.floor());
    let warp_e = eased(y - 0.5, |jj| if w.interlace.warp_over(i, wrap(jj, w.wefts)) { 1.0 } else { -1.0 });
    let weft_e = eased(x - 0.5, |ii| if w.interlace.warp_over(wrap(ii, w.warps), j) { -1.0 } else { 1.0 });
    let warp_t = thickness(seed, i, v, w.slub, w.slubs);
    let weft_t = thickness(seed ^ 0x5bd1_e995, j, u, w.slub, w.slubs);
    let warp_p = profile(fx, w.warp_width * warp_t, w.round);
    let weft_p = profile(fy, w.weft_width * weft_t, w.round);
    // the yarn's twist: fine stripes slanting across it, three to a crossing
    let twist = |p: f32, along: f32, across: f32| p * 0.07 * (TAU * (along * 3.0 + across * 0.6)).sin();
    let hw = warp_p * warp_t * (0.6 + 0.4 * warp_e) + twist(warp_p, y, fx);
    let hf = weft_p * weft_t * (0.6 + 0.4 * weft_e) + twist(weft_p, x, fy);
    let fibre = fbm(u, v, 64, 3, seed ^ 0x27d4_eb2f);
    let height = hw.max(hf) + w.fuzz * (fibre - 0.5);
    // a yarn's crown is smoother than the gaps and the fuzz; a float's more so by `shine`
    let (top_p, top_e) = if hw >= hf { (warp_p, warp_e) } else { (weft_p, weft_e) };
    let rough = 0.75 - 0.25 * top_p - w.shine * top_p * top_e.max(0.0) + 0.3 * (fibre - 0.5);
    Sample { height, rough }
}

/// Jersey's face: columns (wales) of V-shaped stitches, each V two slanted yarn legs meeting at
/// the bottom, the tops of its legs tucked under the stitch above.
fn knit(wales: u32, courses: u32, seed: u32, u: f32, v: f32) -> Sample {
    let (x, y) = (u * wales as f32, v * courses as f32);
    let (i, j) = (x.floor() as i64, y.floor() as i64);
    let (fx, fy) = (x - x.floor(), y - y.floor());
    // a stitch's height over its width, so distances are measured in true proportion
    let aspect = wales as f32 / courses as f32;
    let radius = 0.19;
    let (mut best, mut cover) = (0f32, 0f32);
    for dj in -1..=1i64 {
        for di in -1..=1i64 {
            let (si, sj) = (wrap(i + di, wales), wrap(j + dj, courses));
            let jitter = (rand(si, sj, seed) - 0.5) * 0.06;
            let thick = 0.9 + 0.2 * rand(si, sj, seed ^ 0x68e3_1da4);
            let (lx, ly) = (fx - di as f32 - jitter, (fy - dj as f32) * aspect);
            for side in [-1.0f32, 1.0] {
                let a = [0.5 + side * 0.4, -0.3 * aspect];
                let b = [0.5 + side * 0.05, 0.95 * aspect];
                let (d, s) = segment(lx, ly, a, b);
                let p = profile_d(d / (radius * thick), 0.8);
                if p <= 0.0 {
                    continue;
                }
                // fullest at the middle of the leg, lower where it goes under the loop above
                let along = 0.6 + 0.4 * (PI * s.clamp(0.0, 1.0)).sin() * (0.7 + 0.3 * s);
                let twist = 0.06 * (TAU * (s * 4.0 + d / radius * 0.5)).sin();
                let h = p * (along + twist) * thick;
                if h > best {
                    best = h;
                    cover = p;
                }
            }
        }
    }
    let fibre = fbm(u, v, 64, 3, seed ^ 0x27d4_eb2f);
    Sample { height: best + 0.04 * (fibre - 0.5), rough: 0.75 - 0.2 * cover + 0.3 * (fibre - 0.5) }
}

/// Parallel rounded wales running down the tile with narrow grooves between, their pile combed
/// along them.
fn corduroy(wales: u32, seed: u32, u: f32, v: f32) -> Sample {
    let x = u * wales as f32;
    let i = wrap(x.floor() as i64, wales);
    let fx = x - x.floor();
    let p = profile(fx, 0.86, 0.7);
    let tall = 0.92 + 0.08 * rand(i, 0, seed);
    // pile: fine across the wale, long streaks along it
    let pile = noise2(u, v, 384, 24, seed ^ 0x1b87_3593);
    let fibre = fbm(u, v, 128, 2, seed ^ 0x27d4_eb2f);
    let height = p * tall + 0.05 * p * (pile - 0.5) + 0.02 * (fibre - 0.5);
    Sample { height, rough: 0.55 + 0.3 * (1.0 - p) + 0.15 * (pile - 0.5) }
}

/// Cellular grain: domed cells parted by creases (periodic Worley, F2 - F1), a finer grain over
/// them, scattered pores.
fn leather(cells: u32, seed: u32, u: f32, v: f32) -> Sample {
    // a periodic wobble, so the cells aren't a jittered grid
    let wu = (fbm(u, v, 4, 3, seed ^ 0x9e37_79b9) - 0.5) * 0.08;
    let wv = (fbm(u, v, 4, 3, seed ^ 0x7f4a_7c15) - 0.5) * 0.08;
    let (f1, f2, cell) = worley(u + wu, v + wv, cells, seed);
    let crease = smoothstep(0.0, 0.22, f2 - f1);
    let dome = (1.0 - f1 * 0.7).clamp(0.0, 1.0);
    let big = crease * (0.75 + 0.25 * dome) * (0.85 + 0.15 * rand(cell.0, cell.1, seed ^ 0x3c6e_f372));
    let (g1, g2, _) = worley(u + wv * 0.5, v + wu * 0.5, cells * 3, seed ^ 0xa54f_f53a);
    let fine = smoothstep(0.0, 0.15, g2 - g1);
    let pores = smoothstep(0.74, 0.9, noise2(u, v, 160, 160, seed ^ 0x510e_527f));
    let fibre = fbm(u, v, 32, 3, seed ^ 0x27d4_eb2f);
    let height = 0.75 * big + 0.25 * fine - 0.15 * pores + 0.06 * (fibre - 0.5);
    Sample { height, rough: 0.5 + 0.3 * (1.0 - crease) + 0.2 * pores - 0.1 * dome + 0.1 * (fibre - 0.5) }
}

// ------------------------------------------------------------------ skin's micro-relief

/// The micro-relief's image, its full range used. 2 x 2 samples a pixel, as the fabrics'.
pub fn skin_micro() -> GrayImage {
    let n = SKIN_MICRO_SIZE as usize;
    let mut height = vec![0f32; n * n];
    height.par_chunks_mut(n).enumerate().for_each(|(y, row)| {
        for (x, h) in row.iter_mut().enumerate() {
            for (sx, sy) in [(0.25, 0.25), (0.75, 0.25), (0.25, 0.75), (0.75, 0.75)] {
                *h += skin_micro_at((x as f32 + sx) / SKIN_MICRO_SIZE as f32, (y as f32 + sy) / SKIN_MICRO_SIZE as f32) * 0.25;
            }
        }
    });
    let (lo, hi) = height.iter().fold((f32::MAX, f32::MIN), |(lo, hi), &h| (lo.min(h), hi.max(h)));
    let span = (hi - lo).max(1e-6);
    GrayImage::from_raw(SKIN_MICRO_SIZE, SKIN_MICRO_SIZE, height.iter().map(|&h| ((h - lo) / span * 255.0).round() as u8).collect()).expect("a full tile")
}

/// Skin's surface at (u, v) in the tile: plateaus parted by a network of creases (periodic Worley,
/// F2 - F1) at two sizes, about 0.55 mm and 0.22 mm, scattered pores about 0.13 to 0.26 mm across,
/// about 1.3 mm apart, and a little fine grain. Its scale is any: the renderer sets the slopes.
fn skin_micro_at(u: f32, v: f32) -> f32 {
    const SEED: u32 = 97;
    // a periodic wobble of about half a cell, so that creases aren't straight between their points
    let wu = (fbm(u, v, 24, 3, SEED ^ 0x9e37_79b9) - 0.5) * 0.024;
    let wv = (fbm(u, v, 24, 3, SEED ^ 0x7f4a_7c15) - 0.5) * 0.024;
    let (f1, f2, cell) = worley(u + wu, v + wv, 46, SEED);
    let crease = 1.0 - smoothstep(0.0, 0.2, f2 - f1);
    let plateau = (1.0 - f1 * 0.6).clamp(0.0, 1.0) * (0.8 + 0.2 * rand(cell.0, cell.1, SEED ^ 0x3c6e_f372));
    let (g1, g2, _) = worley(u + wv * 0.5, v + wu * 0.5, 116, SEED ^ 0xa54f_f53a);
    let fine = 1.0 - smoothstep(0.0, 0.22, g2 - g1);
    let (p1, _, at) = worley(u + wu * 0.3, v + wv * 0.3, 20, SEED ^ 0x510e_527f);
    // not every feature point is a pore, and pores differ in size; radius in cells of 1.28 mm
    let radius = 0.05 + 0.05 * rand(at.0, at.1, SEED ^ 0x1b87_3593);
    let pore = if rand(at.0, at.1, SEED ^ 0x68e3_1da4) < 0.65 { (1.0 - (p1 / radius).powi(2)).max(0.0).powi(2) } else { 0.0 };
    let grain = fbm(u, v, 256, 2, SEED ^ 0x27d4_eb2f);
    0.12 * plateau - 0.55 * crease - 0.22 * fine - 1.4 * pore + 0.08 * (grain - 0.5)
}

// ------------------------------------------------------------------ periodic building blocks

fn wrap(i: i64, n: u32) -> u32 {
    i.rem_euclid(n as i64) as u32
}

fn smoothstep(a: f32, b: f32, x: f32) -> f32 {
    let t = ((x - a) / (b - a)).clamp(0.0, 1.0);
    t * t * (3.0 - 2.0 * t)
}

/// A yarn's cross-section at `f` across its cell (0..1, the yarn centred), `width` of the cell
/// wide: 1 on its axis, 0 at its edges and beyond.
fn profile(f: f32, width: f32, round: f32) -> f32 {
    profile_d((f - 0.5).abs() * 2.0 / width.min(1.0), round)
}

/// The cross-section at `d` radii from the axis.
fn profile_d(d: f32, round: f32) -> f32 {
    if d >= 1.0 { 0.0 } else { (1.0 - d * d).sqrt().powf(round) }
}

/// ±1 per cell, eased from one cell's centre to the next; `t` in cells, centres on integers.
fn eased(t: f32, at: impl Fn(i64) -> f32) -> f32 {
    let t0 = t.floor();
    let s = smoothstep(0.0, 1.0, t - t0);
    let a = at(t0 as i64);
    a + (at(t0 as i64 + 1) - a) * s
}

/// A yarn's thickness at `along` (0..1 down its length): its own, a little off the others', and
/// swelling at `slubs` scattered thick spots.
fn thickness(seed: u32, yarn: u32, along: f32, slub: f32, slubs: u32) -> f32 {
    let own = rand(yarn, 0, seed) - 0.5;
    let n = noise1(along, slubs * 3, seed.wrapping_add(yarn.wrapping_mul(0x2545_f491)));
    (1.0 + slub * (0.3 * own + smoothstep(0.6, 0.95, n) - 0.15)).clamp(0.6, 1.6)
}

/// Distance from (x, y) to the segment a-b, and how far along it (0 at a, 1 at b) the nearest point is.
fn segment(x: f32, y: f32, a: [f32; 2], b: [f32; 2]) -> (f32, f32) {
    let (ex, ey) = (b[0] - a[0], b[1] - a[1]);
    let s = (((x - a[0]) * ex + (y - a[1]) * ey) / (ex * ex + ey * ey)).clamp(0.0, 1.0);
    let (dx, dy) = (x - a[0] - ex * s, y - a[1] - ey * s);
    ((dx * dx + dy * dy).sqrt(), s)
}

fn hash(a: u32, b: u32, seed: u32) -> u32 {
    let mut h = a.wrapping_mul(0x8da6_b343) ^ b.wrapping_mul(0xd816_3841) ^ seed.wrapping_mul(0xcb1a_b31f);
    h ^= h >> 16;
    h = h.wrapping_mul(0x7feb_352d);
    h ^= h >> 15;
    h = h.wrapping_mul(0x846c_a68b);
    h ^= h >> 16;
    h
}

/// A value in [0, 1) for lattice point (a, b).
fn rand(a: u32, b: u32, seed: u32) -> f32 {
    (hash(a, b, seed) >> 8) as f32 / (1u32 << 24) as f32
}

/// Value noise with `p` lattice cells along the tile, periodic on it.
fn noise1(t: f32, p: u32, seed: u32) -> f32 {
    let x = t * p as f32;
    let x0 = x.floor();
    let s = smoothstep(0.0, 1.0, x - x0);
    let (a, b) = (rand(wrap(x0 as i64, p), 0, seed), rand(wrap(x0 as i64 + 1, p), 0, seed));
    a + (b - a) * s
}

/// Value noise with `px` by `py` lattice cells over the tile, periodic on it.
fn noise2(u: f32, v: f32, px: u32, py: u32, seed: u32) -> f32 {
    let (x, y) = (u * px as f32, v * py as f32);
    let (x0, y0) = (x.floor(), y.floor());
    let (sx, sy) = (smoothstep(0.0, 1.0, x - x0), smoothstep(0.0, 1.0, y - y0));
    let (i0, i1) = (wrap(x0 as i64, px), wrap(x0 as i64 + 1, px));
    let (j0, j1) = (wrap(y0 as i64, py), wrap(y0 as i64 + 1, py));
    let top = rand(i0, j0, seed) + (rand(i1, j0, seed) - rand(i0, j0, seed)) * sx;
    let bottom = rand(i0, j1, seed) + (rand(i1, j1, seed) - rand(i0, j1, seed)) * sx;
    top + (bottom - top) * sy
}

/// `octaves` of value noise from `p` cells up, each twice as fine and half as strong; in [0, 1].
fn fbm(u: f32, v: f32, p: u32, octaves: u32, seed: u32) -> f32 {
    let (mut sum, mut amp, mut total) = (0.0, 1.0, 0.0);
    for o in 0..octaves {
        let cells = p << o;
        sum += amp * noise2(u, v, cells, cells, seed.wrapping_add(o.wrapping_mul(0x9e37_79b9)));
        total += amp;
        amp *= 0.5;
    }
    sum / total
}

/// Worley noise on an `n` by `n` grid wrapping on the tile: the distances (in cells) to the
/// nearest and second-nearest feature point, and the nearest one's cell.
fn worley(u: f32, v: f32, n: u32, seed: u32) -> (f32, f32, (u32, u32)) {
    let (x, y) = (u * n as f32, v * n as f32);
    let (cx, cy) = (x.floor() as i64, y.floor() as i64);
    let (mut f1, mut f2, mut near) = (f32::MAX, f32::MAX, (0, 0));
    for dy in -1..=1 {
        for dx in -1..=1 {
            let (gx, gy) = (cx + dx, cy + dy);
            let id = (wrap(gx, n), wrap(gy, n));
            let px = gx as f32 + 0.1 + 0.8 * rand(id.0, id.1, seed);
            let py = gy as f32 + 0.1 + 0.8 * rand(id.0, id.1, seed ^ 0x2c1b_3c6d);
            let d = ((x - px).powi(2) + (y - py).powi(2)).sqrt();
            if d < f1 {
                (f2, f1, near) = (f1, d, id);
            } else if d < f2 {
                f2 = d;
            }
        }
    }
    (f1, f2, near)
}

#[cfg(test)]
mod tests {
    use super::*;

    /// figure/materials/fabric.hpp's kSkinMicroRelief.
    const SKIN_MICRO_RELIEF_FOR_TEST: f64 = 0.00146;

    /// Mean absolute step between neighbouring columns (`cols`) or rows, for each pair: index k is
    /// the step from k to k + 1, the last the step across the wrap, from the last back to the first.
    fn steps(img: &[u8], w: usize, h: usize, channels: usize, cols: bool) -> Vec<f64> {
        let at = |x: usize, y: usize| img[(y * w + x) * channels] as f64;
        let n = if cols { w } else { h };
        (0..n)
            .map(|k| {
                let next = (k + 1) % n;
                let m = if cols { h } else { w };
                (0..m).map(|t| if cols { (at(k, t) - at(next, t)).abs() } else { (at(t, k) - at(t, next)).abs() }).sum::<f64>() / m as f64
            })
            .collect()
    }

    /// The step across the wrap, from the last column (row) to the first, is like the steps inside
    /// the tile: a seam would stand out above all of them. (It can be the largest of them by a
    /// little: a corduroy groove lies on the edge, and the wales differ in height.)
    fn assert_seamless(name: &str, img: &[u8], w: usize, h: usize, channels: usize) {
        for cols in [true, false] {
            let s = steps(img, w, h, channels, cols);
            let (inner, across) = (&s[..s.len() - 1], s[s.len() - 1]);
            let max = inner.iter().cloned().fold(0.0, f64::max);
            assert!(across <= max * 1.1 + 1.0, "{name}: {} step across the wrap {across:.2} > the largest inside {max:.2}", if cols { "column" } else { "row" });
        }
    }

    /// The per-axis RMS slope a height map makes at `relief` (its range as a fraction of the tile),
    /// by the central differences the cooker bakes it with (texcache.rs `bump_to_normal`).
    fn rms_slope(img: &GrayImage, relief: f64) -> f64 {
        let (w, h) = (img.width() as i64, img.height() as i64);
        let at = |x: i64, y: i64| img.get_pixel(x.rem_euclid(w) as u32, y.rem_euclid(h) as u32)[0] as f64 / 255.0;
        let mut sum = 0.0;
        for y in 0..h {
            for x in 0..w {
                let dx = (at(x + 1, y) - at(x - 1, y)) * 0.5 * relief * w as f64;
                let dy = (at(x, y + 1) - at(x, y - 1)) * 0.5 * relief * h as f64;
                sum += dx * dx + dy * dy;
            }
        }
        (sum / (2 * w * h) as f64).sqrt()
    }

    /// figure/materials/fabric.hpp's kSkinMicroRelief gives the slope it says it does. A changed
    /// pattern moves this, and goes into a new `v<N>` folder.
    #[test]
    fn the_skin_micro_relief_has_the_slope_the_renderer_counts_on() {
        const RELIEF: f64 = SKIN_MICRO_RELIEF_FOR_TEST;
        let img = skin_micro();
        let slope = rms_slope(&img, RELIEF);
        assert!((slope - 0.07).abs() < 0.002, "RMS slope {slope:.4} at relief {RELIEF}");
    }

    #[test]
    fn the_skin_micro_relief_tiles() {
        for y in (0..SKIN_MICRO_SIZE).step_by(7) {
            for x in (0..SKIN_MICRO_SIZE).step_by(11) {
                let (u, v) = ((x as f32 + 0.25) / SKIN_MICRO_SIZE as f32, (y as f32 + 0.75) / SKIN_MICRO_SIZE as f32);
                let here = skin_micro_at(u, v);
                for (du, dv) in [(1.0, 0.0), (0.0, 1.0), (-1.0, -1.0)] {
                    let there = skin_micro_at(u + du, v + dv);
                    assert!((here - there).abs() < 0.02, "({u}, {v}) moved {du}, {dv}: {here} vs {there}");
                }
            }
        }
        let img = skin_micro();
        assert_seamless("skin micro", img.as_raw(), SKIN_MICRO_SIZE as usize, SKIN_MICRO_SIZE as usize, 1);
    }

    /// figure/materials/procedural.hpp's kSweatRelief: the tallest bead's height, as a fraction of the tile.
    #[test]
    fn the_sweat_relief_is_the_tallest_bead() {
        let top = bead_profile(0.0) as f64 * BEADS[2].radius.1 as f64;
        assert!((top - 0.0124).abs() < 0.0002, "tallest bead {top:.4} of the tile");
        // a cap: steep at its edge, flat on top
        assert!(bead_profile(0.95) < 0.25 * bead_profile(0.0) && bead_profile(0.3) > 0.9 * bead_profile(0.0));
    }

    #[test]
    fn the_sweat_beads_tile() {
        for y in (0..SWEAT_SIZE).step_by(7) {
            for x in (0..SWEAT_SIZE).step_by(11) {
                let (u, v) = ((x as f32 + 0.25) / SWEAT_SIZE as f32, (y as f32 + 0.75) / SWEAT_SIZE as f32);
                let here = sweat_beads_at(u, v);
                for (du, dv) in [(1.0, 0.0), (0.0, 1.0), (-1.0, -1.0)] {
                    let there = sweat_beads_at(u + du, v + dv);
                    assert!((here.0 - there.0).abs() < 1e-3 && (here.1 - there.1).abs() < 1e-3, "({u}, {v}) moved {du}, {dv}: {here:?} vs {there:?}");
                }
            }
        }
    }

    /// What the shader counts on: red 0 between beads, so dry skin stays dry at full reach; the small
    /// beads ahead of the large; bare skin between them; and height only where a bead shows.
    #[test]
    fn the_sweat_tile_holds_what_the_shader_reads() {
        let (height, cover) = sweat_tile();
        assert_seamless("sweat cover", cover.as_raw(), SWEAT_SIZE as usize, SWEAT_SIZE as usize, 3);
        let (mut beads, mut mismatched, mut early_sum, mut early_large, mut large) = (0u64, 0u64, 0f64, 0f64, 0u64);
        for (h, c) in height.pixels().zip(cover.pixels()) {
            if c[0] > 0 {
                beads += 1;
                early_sum += c[0] as f64;
                if h[0] > 128 {
                    early_large += c[0] as f64;
                    large += 1;
                }
            }
            mismatched += (h[0] > 2 && c[0] == 0) as u64;
        }
        let share = beads as f64 / (SWEAT_SIZE as f64 * SWEAT_SIZE as f64);
        assert!((0.3..0.6).contains(&share), "beads cover {share:.3} of the tile");
        assert_eq!(mismatched, 0, "height with nothing to say when it shows");
        assert!(large > 0, "no bead reaches half the relief");
        assert!(early_large / (large as f64) < early_sum / beads as f64, "the tall beads show after the rest");
    }

    /// The pattern a tile over is the same pattern: what makes the edges continue each other.
    #[test]
    fn every_pattern_repeats_one_tile_over() {
        for key in KEYS {
            let f = fabric(key).unwrap();
            for y in (0..SIZE).step_by(3) {
                for x in (0..SIZE).step_by(5) {
                    let (u, v) = ((x as f32 + 0.25) / SIZE as f32, (y as f32 + 0.75) / SIZE as f32);
                    let here = f.sample(u, v);
                    for (du, dv) in [(1.0, 0.0), (0.0, 1.0), (-1.0, -1.0)] {
                        let there = f.sample(u + du, v + dv);
                        let off = (here.height - there.height).abs().max((here.rough - there.rough).abs());
                        assert!(off < 1e-3, "{key} at ({u}, {v}) differs by {off} a tile over ({du}, {dv})");
                    }
                }
            }
        }
    }

    #[test]
    fn every_fabric_tiles_seamlessly_at_its_size() {
        for key in KEYS {
            let m = generate(key).unwrap();
            assert_eq!(m.height.dimensions(), (SIZE, SIZE));
            assert_eq!(m.rough.dimensions(), (SIZE, SIZE));
            assert_eq!(m.preview.dimensions(), (PREVIEW, PREVIEW));
            let n = SIZE as usize;
            assert_seamless(&format!("{key} height"), m.height.as_raw(), n, n, 1);
            assert_seamless(&format!("{key} rough"), m.rough.as_raw(), n, n, 1);
            assert_seamless(&format!("{key} preview"), m.preview.as_raw(), PREVIEW as usize, PREVIEW as usize, 3);
            // the height uses its full range; the roughness sits about 0.5 and varies
            let (lo, hi) = m.height.as_raw().iter().fold((255u8, 0u8), |(lo, hi), &v| (lo.min(v), hi.max(v)));
            assert_eq!((lo, hi), (0, 255), "{key}");
            let mean = m.rough.as_raw().iter().map(|&v| v as f64).sum::<f64>() / (n * n) as f64;
            assert!((mean - 127.5).abs() < 8.0, "{key} roughness mean {mean}");
            let spread = m.rough.as_raw().iter().map(|&v| (v as f64 - mean).abs()).sum::<f64>() / (n * n) as f64;
            assert!(spread > 3.0, "{key} roughness is flat ({spread})");
            // the preview is a picture of relief, not a flat grey
            let px = m.preview.as_raw();
            let pm = px.iter().map(|&v| v as f64).sum::<f64>() / px.len() as f64;
            assert!((40.0..220.0).contains(&pm), "{key} preview mean {pm}");
            assert!(px.iter().any(|&v| (v as f64 - pm).abs() > 30.0), "{key} preview has no relief");
        }
        assert!(generate("velvet").is_none());
    }

    #[test]
    fn the_twill_runs_diagonally_and_satin_floats_are_long() {
        // denim: a warp column's ups shift by one weft per warp, so the height pattern of warp i
        // is that of warp i + 1 moved by one weft
        let m = generate("denim").unwrap();
        let (cw, ch) = (SIZE as f32 / 64.0, SIZE as f32 / 48.0);
        // on the warp's axis, between two wefts: high where the warp floats over both, low where it dips
        let col = |i: u32| -> Vec<f32> { (0..48).map(|j| m.height.get_pixel((i as f32 * cw + cw / 2.0) as u32, (j as f32 * ch) as u32).0[0] as f32).collect() };
        let corr = |a: &[f32], b: &[f32]| a.iter().zip(b).map(|(x, y)| x * y).sum::<f32>();
        let (c0, c1) = (col(8), col(9));
        let shifted: Vec<f32> = (0..48).map(|j| c1[(j + 47) % 48]).collect();
        let other: Vec<f32> = (0..48).map(|j| c1[(j + 1) % 48]).collect();
        assert!(corr(&c0, &shifted) > corr(&c0, &other), "the diagonal goes the way the interlace says");
        // satin: the warp is on top at seven crossings in eight
        let ups = (0..96).flat_map(|i| (0..64).map(move |j| (i, j))).filter(|&(i, j)| Interlace::Satin8.warp_over(i, j)).count();
        assert_eq!(ups, 96 * 64 * 7 / 8);
    }

    #[test]
    fn ensure_writes_every_file_once_and_the_same_every_time() {
        let base = std::env::temp_dir().join(format!("fv fabrics {}", std::process::id()));
        let _ = fs::remove_dir_all(&base);
        let (a, b) = (base.join("a"), base.join("b"));
        assert_eq!(ensure(&a).unwrap(), KEYS.len() * 3 + 3);
        assert!(a.join(SKIN_MICRO_REL.trim_start_matches('/')).is_file());
        assert!(a.join(SWEAT_HEIGHT_REL.trim_start_matches('/')).is_file());
        assert!(a.join(SWEAT_COVER_REL.trim_start_matches('/')).is_file());
        assert_eq!(ensure(&a).unwrap(), 0, "nothing missing the second time");
        let gone = a.join(rel("satin", Map::Rough).trim_start_matches('/'));
        fs::remove_file(&gone).unwrap();
        assert_eq!(ensure(&a).unwrap(), 1, "only the missing file");
        assert_eq!(ensure(&b).unwrap(), KEYS.len() * 3 + 3);
        for path in [SWEAT_HEIGHT_REL, SWEAT_COVER_REL] {
            let (fa, fb) = (a.join(path.trim_start_matches('/')), b.join(path.trim_start_matches('/')));
            assert_eq!(fs::read(&fa).unwrap(), fs::read(&fb).unwrap(), "{path} differs between two runs");
        }
        for key in KEYS {
            for map in Map::ALL {
                let path = rel(key, map);
                let (fa, fb) = (a.join(path.trim_start_matches('/')), b.join(path.trim_start_matches('/')));
                let bytes = fs::read(&fa).unwrap();
                assert_eq!(bytes, fs::read(&fb).unwrap(), "{path} differs between two runs");
                let img = image::load_from_memory_with_format(&bytes, ImageFormat::Png).unwrap();
                let want = match map {
                    Map::Height | Map::Rough => (image::ColorType::L8, SIZE),
                    Map::Preview => (image::ColorType::Rgb8, PREVIEW),
                };
                assert_eq!((img.color(), img.width(), img.height()), (want.0, want.1, want.1), "{path}");
            }
        }
        // no temporaries left
        let files = fs::read_dir(a.join(DIR)).unwrap().count();
        assert_eq!(files, KEYS.len() * 3);
        let _ = fs::remove_dir_all(&base);
    }

    #[test]
    fn rels_are_the_contracts() {
        assert_eq!(rel("denim", Map::Height), "/Runtime/Textures/FigureViewer/Fabrics/v1/denim-height.png");
        assert_eq!(rel("leather", Map::Rough), "/Runtime/Textures/FigureViewer/Fabrics/v1/leather-rough.png");
        assert_eq!(rel("knit", Map::Preview), "/Runtime/Textures/FigureViewer/Fabrics/v1/knit-preview.png");
        assert_eq!(KEYS, ["denim", "canvas", "linen", "knit", "satin", "corduroy", "leather"]);
    }
}
