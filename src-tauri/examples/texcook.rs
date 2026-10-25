//! Cooks every image under a folder into the compressed texture cache and reports timings.
//! Requests come from plain threads, one per file, like the model:// protocol handler's.
//! cargo run --release --example texcook -- <folder> [cache dir]
use figure_viewer_lib::texcache::{CookOptions, TexCache};
use std::sync::Arc;
use std::time::Instant;

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let dir = std::path::PathBuf::from(args.first().expect("folder"));
    let cache = Arc::new(TexCache::new(args.get(1).map(Into::into).unwrap_or_else(|| std::env::temp_dir().join("fv-texcook"))));
    let files: Vec<_> = walkdir::WalkDir::new(&dir)
        .into_iter()
        .filter_map(|e| e.ok())
        .filter(|e| e.path().extension().is_some_and(|x| ["jpg", "jpeg", "png", "tif", "tiff"].contains(&x.to_string_lossy().to_lowercase().as_str())))
        .map(|e| e.into_path())
        .collect();
    let src_bytes: u64 = files.iter().map(|f| std::fs::metadata(f).map_or(0, |m| m.len())).sum();
    let run = |label: &str| {
        let t = Instant::now();
        let handles: Vec<_> = files
            .iter()
            .cloned()
            .map(|f| {
                let cache = cache.clone();
                std::thread::spawn(move || {
                    let t = Instant::now();
                    let r = cache.cooked(&f, &CookOptions { srgb: true, flip: true, ..Default::default() });
                    (f, r, t.elapsed())
                })
            })
            .collect();
        let mut fails = 0;
        for h in handles {
            let (f, r, d) = h.join().unwrap();
            if let Err(e) = r {
                fails += 1;
                println!("FAIL {} {e}", f.display());
            } else if d.as_secs_f32() > 3.0 {
                println!("  {:.1}s {}", d.as_secs_f32(), f.file_name().unwrap().to_string_lossy());
            }
        }
        println!("{label}: {} files in {:.2}s, {fails} failed", files.len(), t.elapsed().as_secs_f32());
    };
    run("cook");
    let (n, bytes) = cache.usage();
    println!("sources {:.0} MB, cache {n} files {:.0} MB", src_bytes as f64 / 1e6, bytes as f64 / 1e6);
    run("cached");
}
