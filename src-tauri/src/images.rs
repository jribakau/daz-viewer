//! The Clothes tab's texture files: a picture picked from disk made a library rel the renderer can
//! cook (`import`), and the size of the maps a surface uses (`info`). A picked file outside the
//! content folders is copied into the installed-content library, under
//! `Runtime/Textures/FigureViewer/User/<content hash>/<name>`, so the rel resolves through the
//! one union mount for the cooker, the renderer's own lookup and saved scenes alike.

use std::fs;
use std::io::{self, Write};
use std::path::{Component, Path, PathBuf};

use image::{ImageFormat, ImageReader};
use percent_encoding::{percent_decode_str, utf8_percent_encode, AsciiSet, CONTROLS};
use serde::Serialize;

use crate::protocol::Roots;
use crate::texcache::{fnv1a, FNV_OFFSET};

/// The picture files a map can be replaced with: the formats this build's `image` decodes.
pub const EXTENSIONS: [&str; 8] = ["png", "jpg", "jpeg", "tif", "tiff", "bmp", "tga", "webp"];

/// Where copies of picked pictures go, under the installed-content library.
pub const USER_DIR: &str = "Runtime/Textures/FigureViewer/User";

/// What a rel keeps percent-encoded, as DSON writes paths: what the renderer's `decodeUri` would
/// otherwise misread (`%`), its layer separator (`|`), and what a URL can't carry plainly.
const REL_ENCODE: &AsciiSet = &CONTROLS.add(b' ').add(b'%').add(b'|').add(b'#').add(b'?');

/// A map file's pixel size, size on disk and format (`png`, `jpeg`, `tiff`, `tga`, `bmp`, `webp`).
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct ImageInfo {
    pub width: u32,
    pub height: u32,
    pub bytes: u64,
    pub format: String,
}

/// The library rel (leading `/`) for the picture at `path`. A file that lies in one of the folders
/// mount `root_id` searches, and is the file its rel resolves to there, is named where it is;
/// any other is copied once into `<library>/Runtime/Textures/FigureViewer/User/<hash>/<name>`, by
/// its content's FNV-1a-64, with every character of its name outside `[A-Za-z0-9._-]` made `_`.
/// Refused: a file whose extension isn't one of `EXTENSIONS`, or whose header doesn't read as one.
pub fn import(library: &Path, roots: &Roots, root_id: Option<&str>, path: &Path) -> Result<String, String> {
    let file = dunce::canonicalize(path).map_err(|e| format!("{}: {e}", path.display()))?;
    if !file.is_file() {
        return Err(format!("{}: not a file", file.display()));
    }
    check_picture(&file)?;
    if let Some(rel) = root_id.and_then(|id| rel_in_mount(roots, id, &file)) {
        return Ok(rel);
    }
    let name = file.file_name().map(|n| sanitise(&n.to_string_lossy())).unwrap_or_default();
    if name.trim_matches('.').is_empty() {
        return Err(format!("{}: no file name to keep", file.display()));
    }
    let bytes = fs::read(&file).map_err(|e| format!("{}: {e}", file.display()))?;
    let hash = format!("{:016x}", fnv1a(&bytes, FNV_OFFSET));
    let dest = library.join(USER_DIR).join(&hash).join(&name);
    if !dest.is_file() {
        fs::create_dir_all(dest.parent().expect("a file under the library")).map_err(|e| format!("{}: {e}", dest.display()))?;
        write_new(&dest, &bytes).map_err(|e| format!("{}: {e}", dest.display()))?;
    }
    Ok(format!("/{USER_DIR}/{hash}/{name}"))
}

/// For each rel (as DSON writes it: percent-encoded, a leading `/`), the file it names under mount
/// `root_id`, read only as far as its header. None for a file that isn't there or isn't a picture,
/// and for a rel that leaves the mount's folders.
pub fn info(roots: &Roots, root_id: &str, rels: &[String]) -> Vec<Option<ImageInfo>> {
    rels.iter().map(|rel| roots.resolve(root_id, &plain_rel(rel)).and_then(|p| info_of(&p))).collect()
}

fn info_of(path: &Path) -> Option<ImageInfo> {
    let bytes = fs::metadata(path).ok().filter(|m| m.is_file())?.len();
    if crate::dds::is_dds(path) {
        let (width, height) = crate::dds::dimensions(path)?;
        return Some(ImageInfo { width, height, bytes, format: "dds".into() });
    }
    let reader = ImageReader::open(path).ok()?.with_guessed_format().ok()?;
    let format = reader.format().map(format_name)?;
    let (width, height) = reader.into_dimensions().ok()?;
    Some(ImageInfo { width, height, bytes, format })
}

fn format_name(format: ImageFormat) -> String {
    match format {
        ImageFormat::Png => "png".into(),
        ImageFormat::Jpeg => "jpeg".into(),
        ImageFormat::Tiff => "tiff".into(),
        ImageFormat::Tga => "tga".into(),
        ImageFormat::Bmp => "bmp".into(),
        ImageFormat::WebP => "webp".into(),
        other => format!("{other:?}").to_lowercase(),
    }
}

/// A rel as a path under a root: decoded, forward slashes, without the leading `/` (which
/// `Roots::resolve` would take for the drive's root and refuse).
fn plain_rel(rel: &str) -> String {
    let decoded = percent_decode_str(rel).decode_utf8_lossy().replace('\\', "/");
    decoded.trim_start_matches('/').to_string()
}

/// An extension this viewer reads and a header that reads as a picture with pixels.
fn check_picture(file: &Path) -> Result<(), String> {
    let name = file.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
    let ext = file.extension().map(|e| e.to_string_lossy().to_lowercase()).unwrap_or_default();
    if !EXTENSIONS.contains(&ext.as_str()) {
        return Err(format!("{name}: not a picture this viewer reads ({})", EXTENSIONS.join(", ")));
    }
    let unreadable = |e: String| format!("{name}: not a readable picture ({e})");
    let reader = ImageReader::open(file).map_err(|e| unreadable(e.to_string()))?.with_guessed_format().map_err(|e| unreadable(e.to_string()))?;
    match reader.into_dimensions() {
        Ok((w, h)) if w > 0 && h > 0 => Ok(()),
        Ok(_) => Err(unreadable("no pixels".into())),
        Err(e) => Err(unreadable(e.to_string())),
    }
}

/// `file`'s rel under mount `id`, encoded: when one of its folders holds it and the rel resolves
/// back to it (an earlier folder of the mount could hold a file of the same rel, which would win).
fn rel_in_mount(roots: &Roots, id: &str, file: &Path) -> Option<String> {
    roots.dirs(id)?.iter().find_map(|dir| {
        let rest = file.strip_prefix(dir).ok()?;
        let parts: Vec<String> = rest
            .components()
            .map(|c| match c {
                Component::Normal(s) => Some(s.to_string_lossy().into_owned()),
                _ => None,
            })
            .collect::<Option<_>>()?;
        let rel = parts.join("/");
        let resolved = roots.resolve(id, &rel).and_then(|p| dunce::canonicalize(p).ok())?;
        (resolved == file).then(|| format!("/{}", utf8_percent_encode(&rel, REL_ENCODE)))
    })
}

/// A file name with every character outside `[A-Za-z0-9._-]` made `_`.
fn sanitise(name: &str) -> String {
    name.chars().map(|c| if c.is_ascii_alphanumeric() || matches!(c, '.' | '_' | '-') { c } else { '_' }).collect()
}

/// Writes a file whose content is the same whoever writes it (a copy named by its hash, a
/// generated map): through a temporary of this process's own, renamed into place, so a reader
/// never sees half a file and two app instances writing it at once don't mix their bytes. One
/// already there is kept.
pub(crate) fn write_new(path: &Path, bytes: &[u8]) -> io::Result<()> {
    let mut name = path.file_name().map(|n| n.to_os_string()).unwrap_or_default();
    name.push(format!(".tmp{}", std::process::id()));
    let tmp: PathBuf = path.with_file_name(name);
    let written = (|| {
        let mut f = fs::File::create(&tmp)?;
        f.write_all(bytes)?;
        f.sync_all()
    })();
    let placed = written.and_then(|()| fs::rename(&tmp, path));
    if placed.is_err() {
        let _ = fs::remove_file(&tmp);
        // another instance put the same file there first
        if path.is_file() {
            return Ok(());
        }
    }
    placed
}

#[cfg(test)]
mod tests {
    use super::*;

    fn fresh(name: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!("fv images {name} {}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        dunce::canonicalize(&dir).unwrap()
    }

    fn picture(path: &Path, w: u32, h: u32) {
        fs::create_dir_all(path.parent().unwrap()).unwrap();
        image::RgbImage::from_fn(w, h, |x, y| image::Rgb([x as u8, y as u8, 7])).save(path).unwrap();
    }

    fn files_under(dir: &Path) -> usize {
        walkdir::WalkDir::new(dir).into_iter().filter_map(Result::ok).filter(|e| e.file_type().is_file()).count()
    }

    #[test]
    fn a_picture_in_the_content_folders_is_named_where_it_is() {
        let dir = fresh("inside");
        let (assets, daz, library) = (dir.join("assets"), dir.join("daz"), dir.join("library"));
        fs::create_dir_all(&assets).unwrap();
        let src = daz.join("Runtime/Textures/My Shop/denim 50%.png");
        picture(&src, 8, 4);
        let roots = Roots::default();
        let id = roots.mount_all(&[assets.clone(), daz.clone()]).unwrap();
        assert_eq!(import(&library, &roots, Some(&id), &src).unwrap(), "/Runtime/Textures/My%20Shop/denim%2050%25.png");
        assert!(!library.exists(), "nothing copied");
        // the rel goes back to the file through images_info's decoding
        let info = info(&roots, &id, &["/Runtime/Textures/My%20Shop/denim%2050%25.png".into()]);
        assert_eq!(info[0].as_ref().map(|i| (i.width, i.height)), Some((8, 4)));

        // a file of the same rel in an earlier folder would be what the rel names: copied instead
        picture(&assets.join("Runtime/Textures/My Shop/denim 50%.png"), 2, 2);
        let rel = import(&library, &roots, Some(&id), &src).unwrap();
        assert!(rel.starts_with("/Runtime/Textures/FigureViewer/User/"), "{rel}");
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn a_picture_from_elsewhere_is_copied_once_by_its_content() {
        let dir = fresh("outside");
        let library = dir.join("library");
        let src = dir.join("picked").join("Jeans (blue) é.png");
        picture(&src, 16, 16);
        let roots = Roots::default();
        let id = roots.mount(&dir.join("picked")).unwrap();
        fs::create_dir_all(dir.join("content")).unwrap();
        let other = roots.mount(&dir.join("content")).unwrap();
        let rel = import(&library, &roots, Some(&other), &src).unwrap();
        let hash = format!("{:016x}", fnv1a(&fs::read(&src).unwrap(), FNV_OFFSET));
        assert_eq!(rel, format!("/Runtime/Textures/FigureViewer/User/{hash}/Jeans__blue___.png"));
        let copy = library.join(USER_DIR).join(&hash).join("Jeans__blue___.png");
        assert_eq!(fs::read(&copy).unwrap(), fs::read(&src).unwrap());
        // again, and with no mount: the same rel, no second copy, no temporary left
        let stamp = fs::metadata(&copy).unwrap().modified().unwrap();
        assert_eq!(import(&library, &roots, None, &src).unwrap(), rel);
        assert_eq!(fs::metadata(&copy).unwrap().modified().unwrap(), stamp);
        assert_eq!(files_under(&library), 1);
        // in the picked folder's own mount it is named there
        assert_eq!(import(&library, &roots, Some(&id), &src).unwrap(), "/Jeans%20(blue)%20%C3%A9.png");
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn what_is_not_a_picture_is_refused() {
        let dir = fresh("refused");
        let library = dir.join("library");
        let roots = Roots::default();
        let text = dir.join("notes.png");
        fs::write(&text, b"not a picture at all").unwrap();
        assert!(import(&library, &roots, None, &text).unwrap_err().contains("not a readable picture"));
        let psd = dir.join("layered.psd");
        picture(&dir.join("real.png"), 4, 4);
        fs::copy(dir.join("real.png"), &psd).unwrap();
        assert!(import(&library, &roots, None, &psd).unwrap_err().contains("not a picture this viewer reads"));
        assert!(import(&library, &roots, None, &dir.join("missing.png")).is_err());
        assert!(import(&library, &roots, None, &dir).is_err());
        assert!(!library.exists());
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn info_reads_headers_and_stays_inside_the_mount() {
        let dir = fresh("info");
        let root = dir.join("root");
        picture(&root.join("Runtime/Textures/a.png"), 30, 20);
        let tga = root.join("Runtime/Textures/b.tga");
        image::RgbaImage::from_pixel(5, 3, image::Rgba([1, 2, 3, 255])).save(&tga).unwrap();
        fs::write(root.join("Runtime/Textures/c.jpg"), b"text").unwrap();
        picture(&dir.join("secret.png"), 2, 2);
        let roots = Roots::default();
        let id = roots.mount(&root).unwrap();
        let rels: Vec<String> = ["/Runtime/Textures/a.png", "Runtime\\Textures\\b.tga", "/Runtime/Textures/missing.png", "/Runtime/Textures/c.jpg", "/../secret.png", "../secret.png", "C:/Windows/win.ini"]
            .into_iter()
            .map(String::from)
            .collect();
        let out = info(&roots, &id, &rels);
        let a = out[0].as_ref().unwrap();
        assert_eq!((a.width, a.height, a.format.as_str()), (30, 20, "png"));
        assert_eq!(a.bytes, fs::metadata(root.join("Runtime/Textures/a.png")).unwrap().len());
        let b = out[1].as_ref().unwrap();
        assert_eq!((b.width, b.height, b.format.as_str()), (5, 3, "tga"));
        assert!(out[2..].iter().all(Option::is_none), "{out:?}");
        assert!(info(&roots, "nope", &rels[..1]).iter().all(Option::is_none));
        assert_eq!(serde_json::to_value(a).unwrap()["bytes"], a.bytes);
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn names_keep_only_plain_characters() {
        assert_eq!(sanitise("a b/ç?.PNG"), "a_b___.PNG");
        assert_eq!(sanitise("x-1_y.2.tga"), "x-1_y.2.tga");
    }
}
