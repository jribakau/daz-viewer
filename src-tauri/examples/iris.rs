//! The cooker's iris recolour on real eye maps, offline, for a look at the results without the app
//! (scripts/iris-recolour.py runs it over a set and builds a contact sheet).
//!
//!   cargo run --release --example iris -- <out dir> [--mode eye|iris] [--discs cx,cy,r;...]
//!       [--color #rrggbb]... [--sclera #rrggbb] [--strength s] [--audit] <texture>...
//!
//! Per texture it writes, cropped to the discs and 1024 wide: `<name>_before.png`, `<name>_mask.png`
//! (given discs in yellow, the discs used in cyan) and `<name>_<hex>.png` per colour; and prints one
//! JSON line: the fits, the iris's Oklab mean before and after against the target, the pupil's
//! lightness and chroma, and how far the sclera moved. `--audit` only fits and measures.
use figure_viewer_lib::texcache::{fit_limbus, iris_means, iris_means_of, oklab, recolour_iris, IrisMask, IrisRecolour};
use image::{imageops, Rgba, RgbaImage};
use serde_json::{json, Value};
use std::path::{Path, PathBuf};

/// Genesis 9's iris discs in the eye map (fractions, y down).
const G9_DISCS: &str = "0.249,0.249,0.108;0.749,0.249,0.108";
const PREVIEW_WIDTH: u32 = 1024;

fn srgb_to_linear(v: f32) -> f32 {
    if v <= 0.04045 { v / 12.92 } else { ((v + 0.055) / 1.055).powf(2.4) }
}

fn hex_to_linear(hex: &str) -> Result<[f32; 3], String> {
    let h = hex.trim_start_matches('#');
    let n = u32::from_str_radix(h, 16).map_err(|e| format!("{hex}: {e}"))?;
    if h.len() != 6 {
        return Err(format!("{hex}: expected #rrggbb"));
    }
    Ok([(n >> 16) & 255, (n >> 8) & 255, n & 255].map(|c| srgb_to_linear(c as f32 / 255.0)))
}

fn lab_at(img: &RgbaImage, x: u32, y: u32) -> [f32; 3] {
    let p = img.get_pixel(x, y).0;
    oklab([0, 1, 2].map(|c| srgb_to_linear(p[c] as f32 / 255.0)))
}

/// Texel centres (x, y) at a distance from `disc`'s centre, over its radius, in [lo, hi).
fn ring(img: &RgbaImage, disc: [f32; 3], lo: f32, hi: f32) -> Vec<(u32, u32)> {
    let (w, h) = img.dimensions();
    let reach = disc[2] * hi;
    let x0 = ((disc[0] - reach) * w as f32).floor().max(0.0) as u32;
    let x1 = (((disc[0] + reach) * w as f32).ceil().max(0.0) as u32).min(w);
    let y0 = ((disc[1] - reach) * h as f32).floor().max(0.0) as u32;
    let y1 = (((disc[1] + reach) * h as f32).ceil().max(0.0) as u32).min(h);
    let mut out = Vec::new();
    for y in y0..y1 {
        for x in x0..x1 {
            let (u, v) = ((x as f32 + 0.5) / w as f32, (y as f32 + 0.5) / h as f32);
            let q = (u - disc[0]).hypot(v - disc[1]) / disc[2];
            if q >= lo && q < hi {
                out.push((x, y));
            }
        }
    }
    out
}

/// The pupil (texels within 0.3r darker than the iris's pupil cut-off) before and after: mean L
/// before, after, and mean chroma after.
fn pupil(before: &RgbaImage, after: &RgbaImage, disc: [f32; 3]) -> Value {
    let px: Vec<(u32, u32)> = ring(before, disc, 0.0, 0.3).into_iter().filter(|&(x, y)| lab_at(before, x, y)[0] < 0.2).collect();
    if px.is_empty() {
        return Value::Null;
    }
    let n = px.len() as f32;
    let l0 = px.iter().map(|&(x, y)| lab_at(before, x, y)[0]).sum::<f32>() / n;
    let l1 = px.iter().map(|&(x, y)| lab_at(after, x, y)[0]).sum::<f32>() / n;
    let c1 = px.iter().map(|&(x, y)| {
        let l = lab_at(after, x, y);
        l[1].hypot(l[2])
    }).sum::<f32>() / n;
    json!({ "texels": px.len(), "L_before": round(l0), "L_after": round(l1), "chroma_after": round(c1) })
}

/// Mean Oklab distance between before and after over the sclera next to the iris (1.25r to 1.6r).
fn sclera_shift(before: &RgbaImage, after: &RgbaImage, disc: [f32; 3]) -> f32 {
    let px = ring(before, disc, 1.25, 1.6);
    let d: f32 = px
        .iter()
        .map(|&(x, y)| {
            let (a, b) = (lab_at(before, x, y), lab_at(after, x, y));
            ((a[0] - b[0]).powi(2) + (a[1] - b[1]).powi(2) + (a[2] - b[2]).powi(2)).sqrt()
        })
        .sum();
    round(d / px.len().max(1) as f32)
}

fn round(v: f32) -> f32 {
    (v * 10000.0).round() / 10000.0
}

fn lab_json(m: &Option<[f32; 3]>) -> Value {
    m.map_or(Value::Null, |m| json!(m.map(round)))
}

/// The region around the discs (1.5r), as pixels.
fn crop_box(img: &RgbaImage, discs: &[[f32; 3]]) -> (u32, u32, u32, u32) {
    let (w, h) = img.dimensions();
    let (mut u0, mut v0, mut u1, mut v1) = (1f32, 1f32, 0f32, 0f32);
    for d in discs {
        (u0, v0) = (u0.min(d[0] - 1.5 * d[2]), v0.min(d[1] - 1.5 * d[2]));
        (u1, v1) = (u1.max(d[0] + 1.5 * d[2]), v1.max(d[1] + 1.5 * d[2]));
    }
    let x0 = (u0.max(0.0) * w as f32) as u32;
    let y0 = (v0.max(0.0) * h as f32) as u32;
    let x1 = ((u1.min(1.0) * w as f32) as u32).max(x0 + 1);
    let y1 = ((v1.min(1.0) * h as f32) as u32).max(y0 + 1);
    (x0, y0, x1 - x0, y1 - y0)
}

fn preview(img: &RgbaImage, b: (u32, u32, u32, u32)) -> RgbaImage {
    let crop = imageops::crop_imm(img, b.0, b.1, b.2, b.3).to_image();
    let w = PREVIEW_WIDTH.min(b.2);
    let h = ((b.3 as f32 * w as f32 / b.2 as f32).round() as u32).max(1);
    imageops::resize(&crop, w, h, imageops::FilterType::Triangle)
}

/// Circles drawn over the preview: (disc, colour).
fn draw_circles(img: &mut RgbaImage, full: (u32, u32), b: (u32, u32, u32, u32), circles: &[([f32; 3], [u8; 3])]) {
    let scale = img.width() as f32 / b.2 as f32;
    for (d, c) in circles {
        let steps = 2000;
        for i in 0..steps {
            let t = std::f32::consts::TAU * i as f32 / steps as f32;
            let x = ((d[0] + d[2] * t.cos()) * full.0 as f32 - b.0 as f32) * scale;
            let y = ((d[1] + d[2] * t.sin()) * full.1 as f32 - b.1 as f32) * scale;
            if x >= 0.0 && y >= 0.0 && (x as u32) < img.width() && (y as u32) < img.height() {
                img.put_pixel(x as u32, y as u32, Rgba([c[0], c[1], c[2], 255]));
            }
        }
    }
}

fn stem(path: &Path) -> String {
    let s = path.file_stem().map_or_else(|| "texture".into(), |s| s.to_string_lossy().into_owned());
    s.chars().map(|c| if c.is_ascii_alphanumeric() || c == '-' { c } else { '_' }).collect()
}

/// One texture: `base` is the options without a colour, recoloured once per entry of `colors`.
fn run(out: &Path, path: &Path, base: &IrisRecolour, colors: &[String], audit: bool) -> Result<Value, String> {
    let (mode, discs) = (base.mask, &base.discs[..]);
    let img = image::open(path).map_err(|e| format!("{}: {e}", path.display()))?.into_rgba8();
    let name = stem(path);
    let fits: Vec<Value> = match mode {
        IrisMask::Eye => discs
            .iter()
            .map(|d| {
                let f = fit_limbus(&img, true, *d);
                json!({ "given": d, "disc": f.disc.map(round), "fitted": f.fitted, "contrast": round(f.contrast), "residual": round(f.residual), "rays": f.rays })
            })
            .collect(),
        IrisMask::Iris => Vec::new(),
    };
    let mut row = json!({ "texture": path.to_string_lossy(), "name": name, "size": [img.width(), img.height()], "mode": format!("{mode:?}").to_lowercase(), "fits": fits });
    if audit {
        row["means"] = json!(iris_means(&img, true, discs).iter().map(lab_json).collect::<Vec<_>>());
        return Ok(row);
    }
    let b = crop_box(&img, discs);
    let save = |img: &RgbaImage, file: &str| img.save(out.join(file)).map_err(|e| format!("{file}: {e}"));
    save(&preview(&img, b), &format!("{name}_before.png"))?;
    let mut results = Vec::new();
    let mut used = discs.to_vec();
    for hex in colors {
        let color = hex_to_linear(hex)?;
        let ir = IrisRecolour { color: Some(color), ..base.clone() };
        let (after, report) = recolour_iris(&img, &ir, true);
        used = report.discs.clone();
        let file = format!("{name}_{}.png", hex.trim_start_matches('#'));
        save(&preview(&after, b), &file)?;
        // over the texels the source's mean counted
        let means_after = iris_means_of(&img, &after, true, &used);
        results.push(json!({
            "color": hex,
            "image": file,
            "target": oklab(color).map(round),
            "means_before": report.means.iter().map(lab_json).collect::<Vec<_>>(),
            "means_after": means_after.iter().map(lab_json).collect::<Vec<_>>(),
            "pupil": used.iter().map(|d| pupil(&img, &after, *d)).collect::<Vec<_>>(),
            "sclera_shift": if mode == IrisMask::Eye { json!(used.iter().map(|d| sclera_shift(&img, &after, *d)).collect::<Vec<_>>()) } else { Value::Null },
        }));
    }
    let mut mask = preview(&img, b);
    let circles: Vec<([f32; 3], [u8; 3])> = discs.iter().map(|d| (*d, [255, 220, 0])).chain(used.iter().map(|d| (*d, [0, 230, 255]))).collect();
    draw_circles(&mut mask, img.dimensions(), b, &circles);
    save(&mask, &format!("{name}_mask.png"))?;
    row["before"] = json!(format!("{name}_before.png"));
    row["mask"] = json!(format!("{name}_mask.png"));
    row["results"] = json!(results);
    Ok(row)
}

fn main() {
    let mut args = std::env::args().skip(1);
    let usage = "usage: iris <out dir> [--mode eye|iris] [--discs cx,cy,r;...] [--color #rrggbb]... [--sclera #rrggbb] [--strength s] [--audit] <texture>...";
    let Some(out) = args.next().map(PathBuf::from) else {
        eprintln!("{usage}");
        std::process::exit(2);
    };
    let (mut mode, mut discs, mut colors, mut sclera, mut strength, mut audit, mut files) = ("eye".to_string(), G9_DISCS.to_string(), Vec::new(), "-".to_string(), "1".to_string(), false, Vec::new());
    while let Some(a) = args.next() {
        match a.as_str() {
            "--mode" => mode = args.next().unwrap_or_default(),
            "--discs" => discs = args.next().unwrap_or_default(),
            "--color" => colors.push(args.next().unwrap_or_default()),
            "--sclera" => sclera = args.next().unwrap_or_default(),
            "--strength" => strength = args.next().unwrap_or_default(),
            "--audit" => audit = true,
            _ => files.push(PathBuf::from(a)),
        }
    }
    // the cooker's own parser checks the options
    let sclera_field = if sclera == "-" { "-".to_string() } else { hex_to_linear(&sclera).map(|c| format!("{},{},{}", c[0], c[1], c[2])).unwrap_or_else(|e| panic!("{e}")) };
    let parsed = IrisRecolour::parse(&format!("-|{strength}|{mode}|{discs}|{sclera_field}")).unwrap_or_else(|e| {
        eprintln!("{e}\n{usage}");
        std::process::exit(2);
    });
    if colors.is_empty() && !audit {
        colors.push("#6a8db5".into());
    }
    std::fs::create_dir_all(&out).expect("out dir");
    let mut failed = false;
    for f in files {
        match run(&out, &f, &parsed, &colors, audit) {
            Ok(row) => println!("{row}"),
            Err(e) => {
                failed = true;
                println!("{}", json!({ "texture": f.to_string_lossy(), "error": e }));
            }
        }
    }
    std::process::exit(failed as i32);
}
