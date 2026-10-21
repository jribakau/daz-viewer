//! Filesystem helpers: directory listing, texture indexing for DAZ FBX exports, and the
//! DAZ content library scan for `.duf` files.

use serde::Serialize;
use std::collections::HashMap;
use std::path::{Path, PathBuf};

#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
pub struct DirEntry {
    name: String,
    is_dir: bool,
    size: u64,
}

pub fn list_dir(path: &Path) -> Result<Vec<DirEntry>, String> {
    let mut out = Vec::new();
    for e in std::fs::read_dir(path).map_err(|e| format!("{}: {e}", path.display()))? {
        let Ok(e) = e else { continue };
        let Ok(meta) = e.metadata() else { continue };
        out.push(DirEntry { name: e.file_name().to_string_lossy().into_owned(), is_dir: meta.is_dir(), size: meta.len() });
    }
    out.sort_by(|a, b| b.is_dir.cmp(&a.is_dir).then_with(|| a.name.to_lowercase().cmp(&b.name.to_lowercase())));
    Ok(out)
}

const IMAGE_EXT: &[&str] = &["png", "jpg", "jpeg", "tif", "tiff", "bmp", "tga", "webp", "exr", "hdr"];

fn rel_string(root: &Path, p: &Path) -> Option<String> {
    p.strip_prefix(root).ok().map(|r| r.to_string_lossy().replace('\\', "/"))
}

/// A parallel walk of `root` (jwalk, on rayon's pool) that, like walkdir's, doesn't follow links
/// and keeps hidden entries.
fn walk(root: &Path) -> jwalk::WalkDir {
    jwalk::WalkDir::new(root).follow_links(false).skip_hidden(false)
}

/// Every image under `root`, as paths relative to it (forward slashes), shallowest first.
pub fn index_images(root: &Path) -> Vec<String> {
    let mut out: Vec<(usize, String)> = Vec::new();
    for e in walk(root).into_iter().filter_map(Result::ok) {
        if !e.file_type().is_file() {
            continue;
        }
        let p = e.path();
        let ext = p.extension().and_then(|s| s.to_str()).map(str::to_ascii_lowercase);
        if !ext.is_some_and(|x| IMAGE_EXT.contains(&x.as_str())) {
            continue;
        }
        if let Some(rel) = rel_string(root, &p) {
            out.push((e.depth, rel));
        }
    }
    out.sort_by(|a, b| a.0.cmp(&b.0).then_with(|| a.1.cmp(&b.1)));
    out.into_iter().map(|(_, r)| r).collect()
}

#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
pub struct LibraryItem {
    /// Path relative to the library root, forward slashes.
    rel: String,
    name: String,
    /// Relative path of the thumbnail, if any.
    thumb: Option<String>,
    /// First two folders, e.g. "People/Genesis 9".
    category: String,
}

/// Lists user-facing `.duf` files. `data/` holds `.dsf` assets and is skipped, as are
/// `Runtime/` and hidden files and folders.
///
/// Folders are read in parallel (jwalk, on rayon's pool), and each file's thumbnail is looked up
/// among the PNGs the walk saw rather than asked of the disk: three stats per `.duf` cost more than
/// the walk on Windows. Thumbnail names match regardless of case, as on Windows and macOS.
pub fn scan_library(root: &Path) -> Vec<LibraryItem> {
    let walker = walk(root).process_read_dir(|depth, _, _, children| {
        // `depth` is the folder being read; its children are one deeper
        let top = depth == Some(0);
        children.retain(|c| {
            c.as_ref().map_or(true, |c| {
                let n = c.file_name.to_string_lossy();
                !n.starts_with('.') && !(top && (n.eq_ignore_ascii_case("data") || n.eq_ignore_ascii_case("runtime")))
            })
        });
    });
    let mut dufs: Vec<PathBuf> = Vec::new();
    let mut pngs: HashMap<String, PathBuf> = HashMap::new();
    for e in walker.into_iter().filter_map(Result::ok) {
        if !e.file_type().is_file() {
            continue;
        }
        let p = e.path();
        match p.extension().and_then(|x| x.to_str()) {
            Some(x) if x.eq_ignore_ascii_case("duf") => dufs.push(p),
            Some(x) if x.eq_ignore_ascii_case("png") => {
                pngs.insert(p.to_string_lossy().to_lowercase(), p);
            }
            _ => {}
        }
    }
    let mut out = Vec::new();
    for p in dufs {
        let Some(rel) = rel_string(root, &p) else { continue };
        let name = p.file_stem().map(|s| s.to_string_lossy().into_owned()).unwrap_or_default();
        let thumb = [p.with_extension("duf.png"), p.with_extension("png"), p.with_extension("tip.png")]
            .iter()
            .find_map(|t| pngs.get(&t.to_string_lossy().to_lowercase()))
            .and_then(|t| rel_string(root, t));
        let parts: Vec<&str> = rel.split('/').collect();
        let category = if parts.len() > 2 { parts[..2].join("/") } else if parts.len() == 2 { parts[0].to_string() } else { String::new() };
        out.push(LibraryItem { rel, name, thumb, category });
    }
    out.sort_by(|a, b| a.category.cmp(&b.category).then_with(|| a.name.to_lowercase().cmp(&b.name.to_lowercase())));
    out
}

/// Recursive listing of files ending in one of `exts` under `root/rel`, returned relative to `root`,
/// each folder's in name order. A figure's morphs folder can hold thousands of files.
pub fn find_files(root: &Path, rel: &str, exts: &[String]) -> Vec<String> {
    let base = root.join(rel);
    let exts: Vec<String> = exts.iter().map(|x| x.to_lowercase()).collect();
    walk(&base)
        .sort(true)
        .into_iter()
        .filter_map(Result::ok)
        .filter(|e| e.file_type().is_file())
        .filter(|e| {
            let n = e.file_name().to_string_lossy().to_lowercase();
            exts.iter().any(|x| n.ends_with(x.as_str()))
        })
        .filter_map(|e| rel_string(root, &e.path()))
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn scan_and_index() {
        let root = std::env::temp_dir().join("fv library test");
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(root.join("People/Genesis 9")).unwrap();
        std::fs::create_dir_all(root.join("data/DAZ 3D")).unwrap();
        std::fs::create_dir_all(root.join("Runtime/Textures/DAZ/G9")).unwrap();
        std::fs::write(root.join("People/Genesis 9/Genesis 9.duf"), b"{}").unwrap();
        std::fs::write(root.join("People/Genesis 9/Genesis 9.duf.png"), b"").unwrap();
        std::fs::write(root.join("data/DAZ 3D/hidden.duf"), b"{}").unwrap();
        std::fs::write(root.join("Runtime/Textures/DAZ/G9/Body_D.JPG"), b"").unwrap();

        let items = scan_library(&root);
        assert_eq!(items.len(), 1);
        assert_eq!(items[0].rel, "People/Genesis 9/Genesis 9.duf");
        assert_eq!(items[0].thumb.as_deref(), Some("People/Genesis 9/Genesis 9.duf.png"));
        assert_eq!(items[0].category, "People/Genesis 9");

        // hidden folders and files, top-level data/ and Runtime/ in any case, but not a nested data/
        for d in [".hidden", "RUNTIME/Poses", "People/Genesis 9/data", "Props/Box"] {
            std::fs::create_dir_all(root.join(d)).unwrap();
        }
        std::fs::write(root.join(".hidden/secret.duf"), b"{}").unwrap();
        std::fs::write(root.join("People/.dotted.duf"), b"{}").unwrap();
        std::fs::write(root.join("RUNTIME/Poses/pose.duf"), b"{}").unwrap();
        std::fs::write(root.join("People/Genesis 9/data/kept.duf"), b"{}").unwrap();
        // thumbnails: .duf.png before .png before .tip.png, and in whatever case they are on disk
        for f in ["Props/Box/Box.duf", "Props/Box/Box.duf.png", "Props/Box/Box.png", "Props/Box/Box.tip.png", "Props/Box/Lid.duf", "Props/Box/Lid.tip.png", "Props/Box/Cap.duf", "Props/Box/CAP.PNG"] {
            std::fs::write(root.join(f), b"").unwrap();
        }
        let items = scan_library(&root);
        let found: Vec<(&str, Option<&str>)> = items.iter().map(|i| (i.rel.as_str(), i.thumb.as_deref())).collect();
        assert_eq!(
            found,
            vec![
                ("People/Genesis 9/Genesis 9.duf", Some("People/Genesis 9/Genesis 9.duf.png")),
                ("People/Genesis 9/data/kept.duf", None),
                ("Props/Box/Box.duf", Some("Props/Box/Box.duf.png")),
                ("Props/Box/Cap.duf", Some("Props/Box/CAP.PNG")),
                ("Props/Box/Lid.duf", Some("Props/Box/Lid.tip.png")),
            ]
        );
        for f in [".hidden", "People/.dotted.duf", "RUNTIME", "People/Genesis 9/data", "Props"] {
            let p = root.join(f);
            if p.is_dir() { std::fs::remove_dir_all(p).unwrap() } else { std::fs::remove_file(p).unwrap() }
        }

        let idx = index_images(&root);
        assert_eq!(idx, vec!["People/Genesis 9/Genesis 9.duf.png".to_string(), "Runtime/Textures/DAZ/G9/Body_D.JPG".to_string()]);
        assert_eq!(find_files(&root, "data", &[".duf".into()]), vec!["data/DAZ 3D/hidden.duf".to_string()]);

        // a morphs folder: every match at any depth, hidden ones too, any extension case, and each
        // folder in name order whatever the disk's order (here neither creation order nor its reverse)
        let morphs = root.join("data/DAZ 3D/Morphs");
        for d in ["Vendor B", "Vendor A/Sub", ".hidden"] {
            std::fs::create_dir_all(morphs.join(d)).unwrap();
        }
        for f in ["m.dsf", "z.dsf", "a.DSF", "notes.txt", "Vendor B/b.dsf", "Vendor A/Sub/s.dsf", "Vendor A/m.dsf", ".hidden/h.dsf"] {
            std::fs::write(morphs.join(f), b"").unwrap();
        }
        let found = find_files(&root, "data/DAZ 3D/Morphs", &[".dsf".into()]);
        let expected = [".hidden/h.dsf", "Vendor A/Sub/s.dsf", "Vendor A/m.dsf", "Vendor B/b.dsf", "a.DSF", "m.dsf", "z.dsf"];
        assert_eq!(found, expected.map(|f| format!("data/DAZ 3D/Morphs/{f}")));
        assert!(find_files(&root, "data/none", &[".dsf".into()]).is_empty());
        let _ = std::fs::remove_dir_all(&root);
    }
}
