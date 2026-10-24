//! Filesystem helpers: directory listing, texture indexing for DAZ FBX exports, and the
//! DAZ content library scan for `.duf` files.

use crate::metadata::{self, AssetMeta};
use serde::{Deserialize, Serialize};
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

fn rel_string(root: &Path, p: &Path) -> Option<String> {
    p.strip_prefix(root).ok().map(|r| r.to_string_lossy().replace('\\', "/"))
}

/// A parallel walk of `root` (jwalk, on rayon's pool) that, like walkdir's, doesn't follow links
/// and keeps hidden entries.
fn walk(root: &Path) -> jwalk::WalkDir {
    jwalk::WalkDir::new(root).follow_links(false).skip_hidden(false)
}

#[derive(Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct LibraryItem {
    /// Path relative to the library root, forward slashes.
    rel: String,
    name: String,
    /// Relative path of the thumbnail, if any.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    thumb: Option<String>,
    /// First two folders, e.g. "People/Genesis 9".
    category: String,
    /// What its product's metadata says it is (metadata.rs).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    meta: Option<AssetMeta>,
    /// The type the file declares, for files no product describes.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    duf_type: Option<String>,
}

/// Lists user-facing `.duf` files. `data/` holds `.dsf` assets and is skipped, as are
/// `Runtime/` and hidden files and folders.
///
/// Folders are read in parallel (jwalk, on rayon's pool), and each file's thumbnail is looked up
/// among the PNGs the walk saw rather than asked of the disk: three stats per `.duf` cost more than
/// the walk on Windows. Thumbnail names match regardless of case, as on Windows and macOS.
///
/// Each item carries what `root`'s product metadata or the file itself says it is; `cache` is
/// where that is kept between scans (metadata.rs).
pub fn scan_library(root: &Path, cache: Option<&Path>, exclude: Option<&Path>) -> Vec<LibraryItem> {
    let exclude = exclude.and_then(|p| dunce::canonicalize(p).ok());
    // the folder being scanned is the installed assets folder: there is nothing else to list
    if exclude.as_ref().is_some_and(|ex| dunce::canonicalize(root).ok().as_ref() == Some(ex)) {
        return Vec::new();
    }
    let skip = exclude.clone();
    let walker = walk(root).process_read_dir(move |depth, _, _, children| {
        // `depth` is the folder being read; its children are one deeper
        let top = depth == Some(0);
        children.retain(|c| {
            c.as_ref().map_or(true, |c| {
                if skip.as_ref().is_some_and(|ex| c.path().starts_with(ex)) {
                    return false;
                }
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
        out.push(LibraryItem { rel, name, thumb, category, meta: None, duf_type: None });
    }
    let rels: Vec<String> = out.iter().map(|i| i.rel.clone()).collect();
    for (item, d) in out.iter_mut().zip(metadata::describe(root, &rels, cache)) {
        item.meta = d.meta;
        item.duf_type = d.duf_type;
    }
    out.sort_by(|a, b| a.category.cmp(&b.category).then_with(|| a.name.to_lowercase().cmp(&b.name.to_lowercase())));
    out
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
        // Runtime/ isn't listed, but its product metadata describes what is
        std::fs::create_dir_all(root.join("Runtime/Support")).unwrap();
        let dsx = r#"<ContentDBInstall><Products><Product VALUE="G9"><Assets><Asset VALUE="People/Genesis 9/Genesis 9.duf"><ContentType VALUE="Actor/Character"/></Asset></Assets></Product></Products></ContentDBInstall>"#;
        std::fs::write(root.join("Runtime/Support/G9.dsx"), dsx).unwrap();

        let items = scan_library(&root, None, None);
        assert_eq!(items.len(), 1);
        assert_eq!(items[0].rel, "People/Genesis 9/Genesis 9.duf");
        assert_eq!(items[0].thumb.as_deref(), Some("People/Genesis 9/Genesis 9.duf.png"));
        assert_eq!(items[0].category, "People/Genesis 9");
        assert_eq!(items[0].meta.as_ref().map(|m| m.content_type.as_str()), Some("Actor/Character"));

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
        let items = scan_library(&root, None, None);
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
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn an_excluded_folder_is_not_walked() {
        let root = std::env::temp_dir().join(format!("fv library exclude {}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(root.join("People")).unwrap();
        std::fs::create_dir_all(root.join("assets/daz/People")).unwrap();
        std::fs::write(root.join("People/Kept.duf"), b"{}").unwrap();
        std::fs::write(root.join("assets/daz/People/Installed.duf"), b"{}").unwrap();
        let items = scan_library(&root, None, Some(&root.join("assets")));
        assert_eq!(items.iter().map(|i| i.rel.as_str()).collect::<Vec<_>>(), vec!["People/Kept.duf"]);
        assert!(scan_library(&root.join("assets"), None, Some(&root.join("assets"))).is_empty());
        let _ = std::fs::remove_dir_all(&root);
    }
}
