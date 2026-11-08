//! Filesystem helpers: directory listing, texture indexing for DAZ FBX exports, and the
//! DAZ content library scan for `.duf` files.

use crate::installer;
use crate::metadata::{self, AssetMeta, Depth, DsfFacts, DufFacts};
use rayon::prelude::*;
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
    /// What the whole file says, when it was read whole (metadata.rs `Depth::Body`).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    duf: Option<DufFacts>,
    /// What its vendor says the asset it loads is, for loadables no product describes.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    dsf: Option<DsfFacts>,
    /// When the file came to this disk, in milliseconds since 1970 (`added_times`), for the Library's
    /// newest-first order. None for a scan saved before it was kept.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    added: Option<u64>,
}

/// When each file came to this disk: its creation time (an install's or a copy's moment, where
/// the archive's own date is its last change), else its last change, in milliseconds since 1970.
/// Read from the folders' listings, which on Windows carry the times: a folder read rather than a
/// stat per file, which costs more than the walk there.
fn added_times(paths: &[PathBuf]) -> Vec<Option<u64>> {
    let mut dirs: HashMap<&Path, Vec<usize>> = HashMap::new();
    for (i, p) in paths.iter().enumerate() {
        if let Some(d) = p.parent() {
            dirs.entry(d).or_default().push(i);
        }
    }
    let found: Vec<(usize, u64)> = dirs
        .par_iter()
        .flat_map_iter(|(dir, idx)| {
            let wanted: HashMap<std::ffi::OsString, usize> = idx.iter().filter_map(|&i| Some((paths[i].file_name()?.to_owned(), i))).collect();
            std::fs::read_dir(dir)
                .into_iter()
                .flatten()
                .filter_map(Result::ok)
                .filter_map(|e| {
                    let i = *wanted.get(&e.file_name())?;
                    let m = e.metadata().ok()?;
                    let t = m.created().or_else(|_| m.modified()).ok()?;
                    Some((i, t.duration_since(std::time::UNIX_EPOCH).ok()?.as_millis() as u64))
                })
                .collect::<Vec<_>>()
        })
        .collect();
    let mut out = vec![None; paths.len()];
    for (i, t) in found {
        out[i] = Some(t);
    }
    out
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
    let mut dsas: Vec<PathBuf> = Vec::new();
    let mut pngs: HashMap<String, PathBuf> = HashMap::new();
    for e in walker.into_iter().filter_map(Result::ok) {
        if !e.file_type().is_file() {
            continue;
        }
        let p = e.path();
        match p.extension().and_then(|x| x.to_str()) {
            Some(x) if x.eq_ignore_ascii_case("duf") => dufs.push(p),
            Some(x) if x.eq_ignore_ascii_case("dsa") => dsas.push(p),
            Some(x) if x.eq_ignore_ascii_case("png") => {
                pngs.insert(p.to_string_lossy().to_lowercase(), p);
            }
            _ => {}
        }
    }
    // of the scripts, DAZ's script material presets, which the renderer reads as data
    dufs.extend(dsas.into_par_iter().filter(|p| metadata::is_script_material_preset(p)).collect::<Vec<_>>());
    let added = added_times(&dufs);
    let mut out = Vec::new();
    for (p, added) in dufs.into_iter().zip(added) {
        let Some(rel) = rel_string(root, &p) else { continue };
        let name = p.file_stem().map(|s| s.to_string_lossy().into_owned()).unwrap_or_default();
        let ext = p.extension().map(|x| x.to_string_lossy().into_owned()).unwrap_or_default();
        let thumb = [p.with_extension(format!("{ext}.png")), p.with_extension("png"), p.with_extension("tip.png")]
            .iter()
            .find_map(|t| pngs.get(&t.to_string_lossy().to_lowercase()))
            .and_then(|t| rel_string(root, t));
        let parts: Vec<&str> = rel.split('/').collect();
        let category = if parts.len() > 2 { parts[..2].join("/") } else if parts.len() == 2 { parts[0].to_string() } else { String::new() };
        out.push(LibraryItem { rel, name, thumb, category, meta: None, duf_type: None, duf: None, dsf: None, added });
    }
    let rels: Vec<String> = out.iter().map(|i| i.rel.clone()).collect();
    // a head read: an outside DAZ library can hold tens of gigabytes of .duf files
    for (item, d) in out.iter_mut().zip(metadata::describe(root, &rels, cache, Depth::Head)) {
        item.meta = d.meta;
        item.duf_type = d.duf_type;
        item.duf = d.duf.map(slim);
        item.dsf = d.dsf;
    }
    out.sort_by(|a, b| a.category.cmp(&b.category).then_with(|| a.name.to_lowercase().cmp(&b.name.to_lowercase())));
    out
}

/// One loadable file of an installed package.
#[derive(Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct AssetItem {
    rel: String,
    name: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    thumb: Option<String>,
    /// What its product's metadata says it is (metadata.rs).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    meta: Option<AssetMeta>,
    /// The type the file declares, for files no product describes.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    duf_type: Option<String>,
    /// What the whole file says (metadata.rs), with its references cut to the ones the Library uses.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    duf: Option<DufFacts>,
    /// What its vendor says the asset it loads is, for loadables no product describes.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    dsf: Option<DsfFacts>,
}

#[derive(Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct PackageView {
    id: String,
    name: String,
    sku: Option<String>,
    source: String,
    installed_at: String,
    file_count: usize,
    /// Bytes on disk, as placed or last compacted; 0 when not yet known.
    #[serde(default)]
    bytes: u64,
    /// The product's picture: the one DAZ packages ship in Runtime/Support, else the folder icon
    /// DAZ Studio shows for the product's folder.
    #[serde(default)]
    image: Option<String>,
    /// The package's .duf files: what a user can load.
    items: Vec<AssetItem>,
}

impl PackageView {
    /// The product's picture, library-relative.
    pub fn image(&self) -> Option<&str> {
        self.image.as_deref()
    }
}

/// A user-facing .duf of a package: not under `data/` or `Runtime/` (same as `scan_library`). A
/// .dsa may be one, a script material preset: what its first line says decides (`installed_views`).
fn loadable(rel: &str) -> bool {
    let l = rel.to_lowercase();
    // (a Mac's `._x.duf` beside each preset, installed before the installer left them out, is not one)
    (l.ends_with(".duf") || l.ends_with(".dsa")) && !l.starts_with("data/") && !l.starts_with("runtime/") && !l.split('/').any(installer::mac_junk)
}

fn is_dsa(rel: &str) -> bool {
    rel.to_lowercase().ends_with(".dsa")
}

fn is_nif(rel: &str) -> bool {
    rel.to_lowercase().ends_with(".nif")
}

/// `all` is every installed file by lowercase path, for a thumbnail another package installed
/// (DAZ's Starter Essentials share theirs).
fn package_view(p: installer::Package, all: &HashMap<String, String>) -> PackageView {
    let by_lower: HashMap<String, &String> = p.files.iter().map(|f| (f.to_lowercase(), f)).collect();
    let find = |rel: String| {
        let l = rel.to_lowercase();
        by_lower.get(&l).map(|s| (*s).clone()).or_else(|| all.get(&l).cloned())
    };
    let items: Vec<AssetItem> = p
        .files
        .iter()
        .filter(|f| loadable(f))
        .map(|rel| {
            let stem = &rel[..rel.len() - 4];
            let thumb = find(format!("{rel}.png")).or_else(|| find(format!("{stem}.png"))).or_else(|| find(format!("{stem}.tip.png")));
            let name = stem.rsplit('/').next().unwrap_or(stem).to_string();
            AssetItem { rel: rel.clone(), name, thumb, meta: None, duf_type: None, duf: None, dsf: None }
        })
        // an installed Skyrim mod's meshes a figure wears (skyrim.rs), which have no thumbnails
        .chain(crate::skyrim::wearables(&p.files).into_iter().map(|(rel, name)| AssetItem { rel, name, thumb: None, meta: None, duf_type: None, duf: None, dsf: None }))
        .collect();
    // (scripts aside: a package's tools sit elsewhere than its presets)
    let image = product_image(&p.files, items.iter().filter(|i| !is_dsa(&i.rel)).map(|i| i.rel.as_str()), &find);
    PackageView {
        image,
        items,
        file_count: p.files.len(),
        bytes: p.bytes,
        id: p.id,
        // packages installed before plain-archive names were cleaned up read the same as new ones
        name: if p.kind == "loose" { installer::loose_name(&p.name) } else { p.name },
        sku: p.sku,
        source: p.source,
        installed_at: p.installed_at,
    }
}

/// The product's picture among `files`: the Runtime/Support image named like the package's
/// metadata (`.dsx`), else any image there, else the icon DAZ Studio shows for the folder the
/// loadables share (`<folder>.png` beside it; the deepest such folder).
fn product_image<'a>(files: &[String], loadables: impl Iterator<Item = &'a str>, find: &dyn Fn(String) -> Option<String>) -> Option<String> {
    let is_image = |l: &str| l.ends_with(".jpg") || l.ends_with(".png");
    let support: Vec<&String> = files.iter().filter(|f| f.to_lowercase().starts_with("runtime/support/")).collect();
    let stems: Vec<String> = support.iter().filter_map(|f| f.to_lowercase().strip_suffix(".dsx").map(String::from)).collect();
    if let Some(named) = support.iter().find(|f| {
        let l = f.to_lowercase();
        is_image(&l) && stems.iter().any(|s| l.rsplit_once('.').is_some_and(|(stem, _)| stem == s))
    }) {
        return Some((*named).clone());
    }
    if let Some(any) = support.iter().find(|f| is_image(&f.to_lowercase())) {
        return Some((*any).clone());
    }
    // the folder every loadable sits in, or under
    let mut common: Option<Vec<&str>> = None;
    for rel in loadables {
        let parts: Vec<&str> = rel.split('/').collect();
        let dir = &parts[..parts.len().saturating_sub(1)];
        common = Some(match common {
            None => dir.to_vec(),
            Some(c) => c.iter().zip(dir).take_while(|(a, b)| a.eq_ignore_ascii_case(b)).map(|(a, _)| *a).collect(),
        });
    }
    let mut dir = common?;
    while !dir.is_empty() {
        if let Some(icon) = find(format!("{}.png", dir.join("/"))) {
            return Some(icon);
        }
        dir.pop();
    }
    None
}

/// The most references a Library item carries: enough for the asset it loads, its UV set and the
/// figure, not a scene's hundreds. The metadata cache keeps them all for the dependency check.
const ITEM_REFS: usize = 12;

/// Body facts as the Library uses them: `.dsf` references only, at most `ITEM_REFS`.
fn slim(mut f: DufFacts) -> DufFacts {
    f.refs.retain(|r| r.to_lowercase().ends_with(".dsf"));
    f.refs.truncate(ITEM_REFS);
    f
}

/// Every installed package with what each of its files is. The files are read whole, once, and
/// kept in `cache`; the package files under `data/` are read with them, so the dependency check
/// (`installer::missing_all`) finds them all in the cache.
pub fn installed_views(store: &installer::Store, cache: &Path) -> Vec<PackageView> {
    let packages = store.list();
    let support: Vec<String> = packages.iter().flat_map(|p| p.files.iter().filter(|f| !loadable(f) && f.to_lowercase().ends_with(".duf")).cloned()).collect();
    let all: HashMap<String, String> = packages.iter().flat_map(|p| p.files.iter()).filter(|f| f.to_lowercase().ends_with(".png")).map(|f| (f.to_lowercase(), f.clone())).collect();
    let mut views: Vec<PackageView> = packages.into_iter().map(|p| package_view(p, &all)).collect();
    // every package installs into the one library, whose Runtime/Support holds all their metadata;
    // a Skyrim mesh isn't a DAZ file to describe
    let described_item = |i: &AssetItem| !is_nif(&i.rel);
    let mut rels: Vec<String> = views.iter().flat_map(|v| v.items.iter().filter(|i| described_item(i)).map(|i| i.rel.clone())).collect();
    let items = rels.len();
    rels.extend(support);
    let mut described = metadata::describe(&store.library(), &rels, Some(cache), Depth::Body).into_iter().take(items);
    for item in views.iter_mut().flat_map(|v| v.items.iter_mut()).filter(|i| described_item(i)) {
        let d = described.next().unwrap_or_default();
        item.meta = d.meta;
        item.duf_type = d.duf_type;
        item.duf = d.duf.map(slim);
        item.dsf = d.dsf;
    }
    // of the scripts, only the material presets, which the renderer reads as data
    for v in views.iter_mut() {
        v.items.retain(|i| !is_dsa(&i.rel) || i.duf.as_ref().and_then(|d| d.ty.as_deref()) == Some("preset_material"));
    }
    views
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

        // of the scripts, only DAZ's script material presets, with their .dsa.png thumbnails
        std::fs::create_dir_all(root.join("Props/Car/Lights")).unwrap();
        let preset = "// DAZ Studio version 4.12.0.86 filetype Materials Preset
DsActions.prototype.setMaterialProperties = function(){ switch( sID ){ case \"gauges\": break; } }
";
        std::fs::write(root.join("Props/Car/Lights/Gauges On.dsa"), preset).unwrap();
        std::fs::write(root.join("Props/Car/Lights/Gauges On.dsa.png"), b"").unwrap();
        std::fs::write(root.join("Props/Car/Lights/Tool.dsa"), "// DAZ Studio version 4.12 filetype DAZ Script
print(1);
").unwrap();
        let items = scan_library(&root, None, None);
        let car: Vec<(&str, &str, Option<&str>, Option<&str>)> =
            items.iter().filter(|i| i.rel.starts_with("Props/Car/")).map(|i| (i.rel.as_str(), i.name.as_str(), i.thumb.as_deref(), i.duf_type.as_deref())).collect();
        assert_eq!(car, vec![("Props/Car/Lights/Gauges On.dsa", "Gauges On", Some("Props/Car/Lights/Gauges On.dsa.png"), Some("preset_material"))]);
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn a_product_picture_is_the_named_support_image_or_the_folder_icon() {
        let files: Vec<String> = [
            "People/Genesis 9/Clothing/Mytilus/Urban Elegance/Outfit/Urban Elegance ALL.duf",
            "People/Genesis 9/Clothing/Mytilus/Urban Elegance/Outfit/Urban Elegance ALL.png",
            "People/Genesis 9/Clothing/Mytilus/Urban Elegance/Materials/Shirt Blue.duf",
            "People/Genesis 9/Clothing/Mytilus/Urban Elegance.png",
            "People/Genesis 9/Clothing/Mytilus.png",
            "Runtime/Support/DAZ_3D_104705_Urban_Elegance.dsx",
            "Runtime/Support/other_product.jpg",
            "Runtime/Support/DAZ_3D_104705_Urban_Elegance.jpg",
        ]
        .map(String::from)
        .to_vec();
        let by_lower: HashMap<String, String> = files.iter().map(|f| (f.to_lowercase(), f.clone())).collect();
        let find = |rel: String| by_lower.get(&rel.to_lowercase()).cloned();
        let loadables = || files.iter().filter(|f| loadable(f)).map(String::as_str);
        // the support image named like the .dsx wins over another one there
        assert_eq!(product_image(&files, loadables(), &find).as_deref(), Some("Runtime/Support/DAZ_3D_104705_Urban_Elegance.jpg"));
        let no_named: Vec<String> = files.iter().filter(|f| !f.ends_with("Urban_Elegance.jpg")).cloned().collect();
        assert_eq!(product_image(&no_named, loadables(), &find).as_deref(), Some("Runtime/Support/other_product.jpg"));
        // no support image: the icon of the deepest folder the loadables share
        let loose: Vec<String> = files.iter().filter(|f| !f.starts_with("Runtime/")).cloned().collect();
        assert_eq!(product_image(&loose, loadables(), &find).as_deref(), Some("People/Genesis 9/Clothing/Mytilus/Urban Elegance.png"));
        assert_eq!(product_image(&loose, std::iter::empty(), &find), None);
        // a thumbnail another package installed is found through `all`
        let pkg = installer::Package { id: "a".into(), name: "A".into(), sku: None, source: String::new(), kind: "dim".into(), installed_at: String::new(), files: vec!["Render Presets/Iray/Advanced.duf".into()], bytes: 0 };
        let all: HashMap<String, String> = [("render presets/iray/advanced.png".to_string(), "Render Presets/Iray/Advanced.png".to_string())].into();
        assert_eq!(package_view(pkg, &all).items[0].thumb.as_deref(), Some("Render Presets/Iray/Advanced.png"));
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

    /// An installed Skyrim mod lists the meshes a figure wears, one of each weight pair, and the
    /// DAZ library's scan says when each file came to the disk
    #[test]
    fn an_installed_skyrim_mod_lists_its_pieces_and_a_scan_its_dates() {
        let dir = std::env::temp_dir().join(format!("fv installed skyrim test {}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        let src = dir.join("Helga");
        for f in ["Meshes/Armor/Helga_dress_0.nif", "Meshes/Armor/Helga_dress_1.nif", "Meshes/Armor/Helga_go_dress.nif", "Textures/Armor/Helga_d.dds"] {
            std::fs::create_dir_all(src.join(f).parent().unwrap()).unwrap();
            std::fs::write(src.join(f), b"x").unwrap();
        }
        let store = installer::Store::new(dir.join("assets"));
        let s = store.install(std::slice::from_ref(&src), installer::Options::default(), &mut |_| {});
        assert_eq!(s.installed.len(), 1, "{s:?}");
        let views = installed_views(&store, &dir.join("cache.json"));
        let items: Vec<(&str, &str)> = views[0].items.iter().map(|i| (i.rel.as_str(), i.name.as_str())).collect();
        assert_eq!(items, vec![("Skyrim/Helga/meshes/Armor/Helga_dress_1.nif", "Helga dress")]);

        let root = dir.join("daz");
        std::fs::create_dir_all(root.join("People/G9")).unwrap();
        std::fs::write(root.join("People/G9/A.duf"), b"{}").unwrap();
        let before = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_millis() as u64;
        let items = scan_library(&root, None, None);
        let added = items[0].added.expect("a date");
        assert!(added + 60_000 > before && added <= before + 60_000, "{added} vs {before}");
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// An installed product lists its script material presets beside its .duf files, with the
    /// surfaces they set, and none of its other scripts
    #[test]
    fn installed_packages_list_their_script_material_presets() {
        let dir = std::env::temp_dir().join("fv installed dsa test");
        let _ = std::fs::remove_dir_all(&dir);
        let src = dir.join("Car");
        std::fs::create_dir_all(src.join("Props/Car/Lights")).unwrap();
        // (a content folder: one that holds Runtime/)
        std::fs::create_dir_all(src.join("Runtime/Textures/Car")).unwrap();
        std::fs::write(src.join("Runtime/Textures/Car/Car_2.png"), b"").unwrap();
        std::fs::write(src.join("Props/Car/Car.duf"), br#"{"asset_info":{"type":"prop"}}"#).unwrap();
        let preset = "// DAZ Studio version 4.12.0.86 filetype Materials Preset\nDsActions.prototype.setMaterialProperties = function(){ switch( sID ){ case \"gauges\": break; } }\n";
        std::fs::write(src.join("Props/Car/Lights/Gauges On.dsa"), preset).unwrap();
        std::fs::write(src.join("Props/Car/Lights/Gauges On.dsa.png"), b"").unwrap();
        std::fs::write(src.join("Props/Car/Lights/Tool.dsa"), "// DAZ Studio version 4.12 filetype DAZ Script\nprint(1);\n").unwrap();
        let store = installer::Store::new(dir.join("assets"));
        let s = store.install(std::slice::from_ref(&src), installer::Options::default(), &mut |_| {});
        assert_eq!(s.installed.len(), 1, "{s:?}");
        let views = installed_views(&store, &dir.join("cache.json"));
        let items: Vec<(&str, Option<&str>, Option<&str>, Vec<String>)> = views[0]
            .items
            .iter()
            .map(|i| (i.rel.as_str(), i.thumb.as_deref(), i.duf.as_ref().and_then(|d| d.ty.as_deref()), i.duf.as_ref().map(|d| d.surfaces.clone()).unwrap_or_default()))
            .collect();
        assert_eq!(
            items,
            vec![
                ("Props/Car/Car.duf", None, Some("prop"), vec![]),
                ("Props/Car/Lights/Gauges On.dsa", Some("Props/Car/Lights/Gauges On.dsa.png"), Some("preset_material"), vec!["gauges".to_string()]),
            ]
        );
        let _ = std::fs::remove_dir_all(&dir);
    }
}
