//! Small copies of the library's pictures for the Library window's cards. A DAZ thumbnail is
//! 91×91 and goes out as it is; a product's promo picture is often over a thousand pixels on a
//! side and is resized once into `<cache>/thumbs/<key>.jpg` (PNG when it has transparency), keyed
//! by the source's path, size and stamp, so a replaced picture gets a new copy. The folder is
//! derived data: safe to delete, swept of copies not asked for in 90 days.

use std::fs;
use std::io;
use std::path::{Path, PathBuf};
use std::time::{Duration, SystemTime, UNIX_EPOCH};

/// Copies older than this (by modification time, which a hit refreshes) go on the next open.
const STALE: Duration = Duration::from_secs(90 * 24 * 3600);

pub struct Thumbs {
    dir: PathBuf,
}

impl Thumbs {
    pub fn new(dir: PathBuf) -> Self {
        let t = Self { dir };
        t.sweep(STALE);
        t
    }

    pub fn dir(&self) -> &Path {
        &self.dir
    }

    /// The picture at `src` fitting in `size` pixels on its longer side: `src` itself when it
    /// already fits (or isn't an image this build decodes), else the cached resized copy. A TIFF,
    /// TGA or BMP is always a copy, as JPEG or PNG: the webview can't show those formats.
    pub fn thumbnail(&self, src: &Path, size: u32) -> io::Result<PathBuf> {
        let meta = fs::metadata(src)?;
        let mtime = meta.modified().ok().and_then(|t| t.duration_since(UNIX_EPOCH).ok()).map_or(0, |d| d.as_nanos() as u64);
        let key = fnv(&format!("{}|{size}|{}|{mtime}", src.to_string_lossy().to_lowercase(), meta.len()));
        for ext in ["jpg", "png"] {
            let hit = self.dir.join(format!("{key:016x}.{ext}"));
            if hit.is_file() {
                // the stamp a sweep reads: this copy is in use
                let _ = fs::OpenOptions::new().write(true).open(&hit).and_then(|f| f.set_modified(SystemTime::now()));
                return Ok(hit);
            }
        }
        let Ok(reader) = image::ImageReader::open(src).and_then(|r| r.with_guessed_format()) else { return Ok(src.to_path_buf()) };
        // the webview shows none of these, so they're re-encoded even when they fit
        let unshowable = matches!(reader.format(), Some(image::ImageFormat::Tiff | image::ImageFormat::Tga | image::ImageFormat::Bmp));
        let Ok(img) = reader.decode() else { return Ok(src.to_path_buf()) };
        let fits = img.width().max(img.height()) <= size;
        if fits && !unshowable {
            return Ok(src.to_path_buf());
        }
        let small = if fits { img } else { img.thumbnail(size, size) };
        fs::create_dir_all(&self.dir)?;
        let alpha = small.color().has_alpha();
        let out = self.dir.join(format!("{key:016x}.{}", if alpha { "png" } else { "jpg" }));
        let tmp = self.dir.join(format!("{key:016x}.tmp{}", std::process::id()));
        {
            let mut w = io::BufWriter::new(fs::File::create(&tmp)?);
            let written = if alpha {
                small.write_to(&mut w, image::ImageFormat::Png)
            } else {
                let mut enc = image::codecs::jpeg::JpegEncoder::new_with_quality(&mut w, 85);
                enc.encode_image(&small.to_rgb8())
            };
            if let Err(e) = written {
                drop(w);
                let _ = fs::remove_file(&tmp);
                return Err(io::Error::other(e.to_string()));
            }
        }
        fs::rename(&tmp, &out).or_else(|e| {
            let _ = fs::remove_file(&tmp);
            // another request made the same copy first
            if out.is_file() { Ok(()) } else { Err(e) }
        })?;
        Ok(out)
    }

    /// Removes copies not used for `age`, and temporaries left by an interrupted write.
    fn sweep(&self, age: Duration) {
        let Ok(dir) = fs::read_dir(&self.dir) else { return };
        let now = SystemTime::now();
        for e in dir.filter_map(Result::ok) {
            let path = e.path();
            let tmp = path.extension().and_then(|x| x.to_str()).is_some_and(|x| x.starts_with("tmp"));
            let old = e.metadata().and_then(|m| m.modified()).ok().and_then(|t| now.duration_since(t).ok()).is_some_and(|d| d >= if tmp { Duration::from_secs(600) } else { age });
            if old {
                let _ = fs::remove_file(&path);
            }
        }
    }
}

fn fnv(s: &str) -> u64 {
    let mut h: u64 = 0xcbf29ce484222325;
    for b in s.bytes() {
        h ^= b as u64;
        h = h.wrapping_mul(0x100000001b3);
    }
    h
}

#[cfg(test)]
mod tests {
    use super::*;

    fn fresh(name: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!("fv thumbs {name} {}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        dir
    }

    fn picture(path: &Path, w: u32, h: u32, alpha: bool) {
        if alpha {
            image::RgbaImage::from_fn(w, h, |x, _| image::Rgba([x as u8, 40, 90, 128])).save(path).unwrap();
        } else {
            image::RgbImage::from_fn(w, h, |x, y| image::Rgb([x as u8, y as u8, 90])).save(path).unwrap();
        }
    }

    #[test]
    fn a_small_picture_goes_out_as_it_is_and_a_large_one_is_resized_once() {
        let dir = fresh("resize");
        let thumbs = Thumbs::new(dir.join("cache"));
        let small = dir.join("thumb.png");
        picture(&small, 91, 91, false);
        assert_eq!(thumbs.thumbnail(&small, 256).unwrap(), small);
        assert!(!dir.join("cache").exists(), "nothing to cache");

        let promo = dir.join("promo.jpg");
        picture(&promo, 1200, 800, false);
        let out = thumbs.thumbnail(&promo, 256).unwrap();
        assert_eq!(out.extension().unwrap(), "jpg");
        let img = image::open(&out).unwrap();
        assert_eq!((img.width(), img.height() / 10), (256, 17));
        assert!(fs::metadata(&out).unwrap().len() < fs::metadata(&promo).unwrap().len() / 4);
        // the second ask is the cached copy
        assert_eq!(thumbs.thumbnail(&promo, 256).unwrap(), out);
        assert_eq!(fs::read_dir(dir.join("cache")).unwrap().count(), 1);
        // another size is another copy; a changed source too
        assert_ne!(thumbs.thumbnail(&promo, 128).unwrap(), out);
        picture(&promo, 1000, 1000, false);
        let again = thumbs.thumbnail(&promo, 256).unwrap();
        assert_ne!(again, out);
        assert_eq!(image::open(&again).unwrap().width(), 256);
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn transparency_is_kept_and_a_file_that_is_not_a_picture_is_passed_through() {
        let dir = fresh("alpha");
        let thumbs = Thumbs::new(dir.join("cache"));
        let logo = dir.join("logo.png");
        picture(&logo, 600, 300, true);
        let out = thumbs.thumbnail(&logo, 200).unwrap();
        assert_eq!(out.extension().unwrap(), "png");
        assert!(image::open(&out).unwrap().color().has_alpha());
        let text = dir.join("readme.png");
        fs::write(&text, b"not a picture").unwrap();
        assert_eq!(thumbs.thumbnail(&text, 200).unwrap(), text);
        assert!(thumbs.thumbnail(&dir.join("missing.png"), 200).is_err());
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn formats_the_webview_cant_show_are_re_encoded_even_when_they_fit() {
        let dir = fresh("formats");
        let thumbs = Thumbs::new(dir.join("cache"));
        let tga = dir.join("small.tga");
        image::RgbaImage::from_fn(40, 20, |x, _| image::Rgba([x as u8, 40, 90, if x < 10 { 0 } else { 255 }])).save(&tga).unwrap();
        let out = thumbs.thumbnail(&tga, 256).unwrap();
        assert_ne!(out, tga);
        assert_eq!(out.extension().unwrap(), "png", "its transparency kept");
        let img = image::open(&out).unwrap();
        assert_eq!((img.width(), img.height()), (40, 20), "not resized");
        let bmp = dir.join("small.bmp");
        picture(&bmp, 30, 30, false);
        let out = thumbs.thumbnail(&bmp, 256).unwrap();
        assert_eq!(out.extension().unwrap(), "jpg");
        assert_eq!(image::open(&out).unwrap().width(), 30);
        // and a large one is resized as before
        let big = dir.join("big.bmp");
        picture(&big, 600, 300, false);
        assert_eq!(image::open(thumbs.thumbnail(&big, 100).unwrap()).unwrap().width(), 100);
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn old_copies_are_swept_on_open() {
        let dir = fresh("sweep");
        let cache = dir.join("cache");
        fs::create_dir_all(&cache).unwrap();
        let old = cache.join("0000000000000001.jpg");
        fs::write(&old, b"x").unwrap();
        fs::OpenOptions::new().write(true).open(&old).unwrap().set_modified(SystemTime::now() - Duration::from_secs(100 * 24 * 3600)).unwrap();
        let kept = cache.join("0000000000000002.jpg");
        fs::write(&kept, b"x").unwrap();
        let tmp = cache.join("0000000000000003.tmp99");
        fs::write(&tmp, b"x").unwrap();
        fs::OpenOptions::new().write(true).open(&tmp).unwrap().set_modified(SystemTime::now() - Duration::from_secs(3600)).unwrap();
        Thumbs::new(cache.clone());
        assert!(!old.exists());
        assert!(kept.exists());
        assert!(!tmp.exists());
        let _ = fs::remove_dir_all(&dir);
    }
}
