//! Filesystem helpers: directory listing, texture indexing for DAZ FBX exports, and the
//! DAZ content library scan for `.duf` files.

use serde::Serialize;
use std::path::Path;
use walkdir::WalkDir;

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

/// Every image under `root`, as paths relative to it (forward slashes), shallowest first.
pub fn index_images(root: &Path) -> Vec<String> {
    let mut out: Vec<(usize, String)> = Vec::new();
    for e in WalkDir::new(root).follow_links(false).into_iter().filter_map(Result::ok) {
        if !e.file_type().is_file() {
            continue;
        }
        let p = e.path();
        let ext = p.extension().and_then(|s| s.to_str()).map(str::to_ascii_lowercase);
        if !ext.is_some_and(|x| IMAGE_EXT.contains(&x.as_str())) {
            continue;
        }
        if let Some(rel) = rel_string(root, p) {
            out.push((e.depth(), rel));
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
/// `Runtime/` and hidden folders.
pub fn scan_library(root: &Path) -> Vec<LibraryItem> {
    let mut out = Vec::new();
    let walker = WalkDir::new(root).follow_links(false).into_iter().filter_entry(|e| {
        let n = e.file_name().to_string_lossy();
        let skip_top = e.depth() == 1 && (n.eq_ignore_ascii_case("data") || n.eq_ignore_ascii_case("runtime"));
        !skip_top && !n.starts_with('.')
    });
    for e in walker.filter_map(Result::ok) {
        if !e.file_type().is_file() {
            continue;
        }
        let p = e.path();
        if !p.extension().is_some_and(|x| x.eq_ignore_ascii_case("duf")) {
            continue;
        }
        let Some(rel) = rel_string(root, p) else { continue };
        let name = p.file_stem().map(|s| s.to_string_lossy().into_owned()).unwrap_or_default();
        let thumb = [p.with_extension("duf.png"), p.with_extension("png"), p.with_extension("tip.png")]
            .into_iter()
            .find(|t| t.is_file())
            .and_then(|t| rel_string(root, &t));
        let parts: Vec<&str> = rel.split('/').collect();
        let category = if parts.len() > 2 { parts[..2].join("/") } else if parts.len() == 2 { parts[0].to_string() } else { String::new() };
        out.push(LibraryItem { rel, name, thumb, category });
    }
    out.sort_by(|a, b| a.category.cmp(&b.category).then_with(|| a.name.to_lowercase().cmp(&b.name.to_lowercase())));
    out
}

/// Recursive listing of files ending in one of `exts` under `root/rel`, returned relative to `root`.
pub fn find_files(root: &Path, rel: &str, exts: &[String]) -> Vec<String> {
    let base = root.join(rel);
    let exts: Vec<String> = exts.iter().map(|x| x.to_lowercase()).collect();
    WalkDir::new(&base)
        .into_iter()
        .filter_map(Result::ok)
        .filter(|e| e.file_type().is_file())
        .filter(|e| {
            let n = e.file_name().to_string_lossy().to_lowercase();
            exts.iter().any(|x| n.ends_with(x.as_str()))
        })
        .filter_map(|e| rel_string(root, e.path()))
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

        let idx = index_images(&root);
        assert_eq!(idx, vec!["People/Genesis 9/Genesis 9.duf.png".to_string(), "Runtime/Textures/DAZ/G9/Body_D.JPG".to_string()]);
        assert_eq!(find_files(&root, "data", &[".duf".into()]), vec!["data/DAZ 3D/hidden.duf".to_string()]);
    }
}
