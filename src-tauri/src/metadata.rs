//! What each library file is, for the Library window to sort by type: the product metadata DAZ
//! packages install in `Runtime/Support/*.dsx` (content type, categories, what an item fits), and,
//! for files no product describes, the `asset_info.type` the file itself declares.
//!
//! Both are kept in one cache file next to the library, keyed by each source file's size and
//! modification time, so a rescan reads only what changed: a DAZ library can hold thousands of
//! metadata files and tens of thousands of .duf files.

use rayon::prelude::*;
use serde::{Deserialize, Serialize};
use std::collections::HashMap;
use std::fs;
use std::io::{BufRead, BufReader, Read};
use std::path::{Path, PathBuf};
use std::sync::Mutex;
use std::time::UNIX_EPOCH;

/// One asset as its product's metadata describes it. Empty fields are left out of the JSON.
#[derive(Clone, Debug, Default, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", default)]
pub struct AssetMeta {
    /// e.g. "Follower/Wardrobe/Shirt", "Preset/Materials/MDL", "Script/Utility".
    #[serde(skip_serializing_if = "String::is_empty")]
    pub content_type: String,
    /// e.g. "/Default/Wardrobe/Outfits".
    #[serde(skip_serializing_if = "Vec::is_empty")]
    pub categories: Vec<String>,
    /// What it applies to: "/Genesis 9/Base", or for a material preset, the item it recolors
    /// ("/dForce Casual Bow Suit Outfit for Genesis 9/CBSO Coat").
    #[serde(skip_serializing_if = "Vec::is_empty")]
    pub compatibilities: Vec<String>,
    /// The name other assets use for this one in their compatibilities.
    #[serde(skip_serializing_if = "String::is_empty")]
    pub compatibility_base: String,
    #[serde(skip_serializing_if = "String::is_empty")]
    pub product: String,
    #[serde(skip_serializing_if = "String::is_empty")]
    pub artist: String,
}

/// What is known about one .duf: its product metadata, or failing that its declared type.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Described {
    pub meta: Option<AssetMeta>,
    /// `asset_info.type`, e.g. "wearable", "preset_material"; only read for files without `meta`.
    pub duf_type: Option<String>,
}

/// The key a library path is looked up by: forward slashes, no leading slash, lowercase.
pub fn key(rel: &str) -> String {
    rel.replace('\\', "/").trim_start_matches('/').to_lowercase()
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Serialize, Deserialize)]
struct Stamp {
    size: u64,
    mtime: u64,
}

fn stamp(path: &Path) -> Option<Stamp> {
    let m = fs::metadata(path).ok()?;
    let mtime = m.modified().ok().and_then(|t| t.duration_since(UNIX_EPOCH).ok()).map_or(0, |d| d.as_nanos() as u64);
    Some(Stamp { size: m.len(), mtime })
}

#[derive(Serialize, Deserialize)]
struct DsxEntry {
    stamp: Stamp,
    /// By `key(rel)`.
    assets: HashMap<String, AssetMeta>,
}

#[derive(Serialize, Deserialize)]
struct DufEntry {
    stamp: Stamp,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    ty: Option<String>,
}

const CACHE_VERSION: u32 = 1;

/// The cache file: entries for every content root, by absolute path in `key` form.
#[derive(Serialize, Deserialize)]
struct CacheFile {
    version: u32,
    dsx: HashMap<String, DsxEntry>,
    duf: HashMap<String, DufEntry>,
}

impl Default for CacheFile {
    fn default() -> Self {
        Self { version: CACHE_VERSION, dsx: HashMap::new(), duf: HashMap::new() }
    }
}

fn load(path: Option<&Path>) -> CacheFile {
    path.and_then(|p| fs::read(p).ok())
        .and_then(|b| serde_json::from_slice::<CacheFile>(&b).ok())
        .filter(|c| c.version == CACHE_VERSION)
        .unwrap_or_default()
}

fn save(path: &Path, cache: &CacheFile) {
    let Ok(bytes) = serde_json::to_vec(cache) else { return };
    if let Some(dir) = path.parent() {
        let _ = fs::create_dir_all(dir);
    }
    // a temporary file renamed over the old one, so a crash mid-write leaves the old cache
    let tmp = path.with_extension("json.tmp");
    if fs::write(&tmp, bytes).is_ok() && fs::rename(&tmp, path).is_err() {
        let _ = fs::remove_file(&tmp);
    }
}

/// Held for a whole `describe`, so two scans (the DAZ library and the installed packages) don't
/// each write the cache over the other's entries.
static CACHE_LOCK: Mutex<()> = Mutex::new(());

/// Describes `rels` (library paths of .duf files under `root`), reading `root`'s
/// `Runtime/Support/*.dsx` and, for files none of them names, the files themselves. `cache` is
/// where results are kept between runs; `None` reads everything every time.
pub fn describe(root: &Path, rels: &[String], cache: Option<&Path>) -> Vec<Described> {
    let _guard = CACHE_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut file = load(cache);
    let root_key = format!("{}/", key(&root.to_string_lossy()).trim_end_matches('/'));
    let mut dirty = false;

    // ---- product metadata: every .dsx in Runtime/Support, re-read when it changed
    let support = root.join("Runtime").join("Support");
    let dsx: Vec<(String, PathBuf, Stamp)> = fs::read_dir(&support)
        .into_iter()
        .flatten()
        .filter_map(Result::ok)
        .map(|e| e.path())
        .filter(|p| p.extension().is_some_and(|x| x.eq_ignore_ascii_case("dsx")))
        .filter_map(|p| Some((key(&p.to_string_lossy()), p.clone(), stamp(&p)?)))
        .collect();
    let stale: Vec<&(String, PathBuf, Stamp)> = dsx.iter().filter(|(k, _, s)| file.dsx.get(k).is_none_or(|e| e.stamp != *s)).collect();
    let fresh: Vec<(String, DsxEntry)> =
        stale.par_iter().map(|(k, p, s)| (k.clone(), DsxEntry { stamp: *s, assets: fs::read_to_string(p).map(|t| parse_dsx(&t)).unwrap_or_default() })).collect();
    dirty |= !fresh.is_empty();
    file.dsx.extend(fresh);
    // metadata files that were removed from this root
    let present: std::collections::HashSet<&str> = dsx.iter().map(|(k, _, _)| k.as_str()).collect();
    let before = file.dsx.len();
    file.dsx.retain(|k, _| !k.starts_with(&root_key) || present.contains(k.as_str()));
    dirty |= file.dsx.len() != before;

    // sorted by file name, so when two products describe one file the outcome doesn't depend on
    // the order the folder was read in
    let mut names: Vec<&str> = present.iter().copied().collect();
    names.sort();
    let mut meta: HashMap<&str, &AssetMeta> = HashMap::new();
    for e in names.iter().filter_map(|n| file.dsx.get(*n)) {
        for (rel, m) in &e.assets {
            meta.entry(rel.as_str()).or_insert(m);
        }
    }

    // ---- declared types of the files no product describes
    // per file: its metadata, or the cache key and path of the file to read the type from
    let found: Vec<Result<&AssetMeta, (String, PathBuf)>> = rels
        .iter()
        .map(|r| {
            meta.get(key(r).as_str()).copied().ok_or_else(|| {
                let p = root.join(r);
                (key(&p.to_string_lossy()), p)
            })
        })
        .collect();
    let read: Vec<(String, DufEntry)> = found
        .par_iter()
        .filter_map(|f| {
            let (k, p) = f.as_ref().err()?;
            let s = stamp(p)?;
            let current = file.duf.get(k).is_some_and(|e| e.stamp == s);
            (!current).then(|| (k.clone(), DufEntry { stamp: s, ty: read_duf_type(p) }))
        })
        .collect();
    dirty |= !read.is_empty();
    file.duf.extend(read);

    let out = found
        .iter()
        .map(|f| match f {
            Ok(m) => Described { meta: Some((*m).clone()), duf_type: None },
            Err((k, _)) => Described { meta: None, duf_type: file.duf.get(k).and_then(|e| e.ty.clone()) },
        })
        .collect();

    // .duf entries under this root that weren't asked about are files that are gone; the
    // installed library and a DAZ library are always described whole, so they can go
    let asked: std::collections::HashSet<&str> = found.iter().filter_map(|f| f.as_ref().err()).map(|(k, _)| k.as_str()).collect();
    let before = file.duf.len();
    file.duf.retain(|k, _| !k.starts_with(&root_key) || asked.contains(k.as_str()));
    dirty |= file.duf.len() != before;

    if dirty {
        if let Some(p) = cache {
            save(p, &file);
        }
    }
    out
}

/// The assets a ContentDBInstall .dsx describes, by `key(rel)`. A malformed file gives the assets
/// before the fault.
fn parse_dsx(xml: &str) -> HashMap<String, AssetMeta> {
    use quick_xml::events::{BytesStart, Event};
    let value = |e: &BytesStart| -> Option<String> {
        let a = e.attributes().with_checks(false).filter_map(Result::ok).find(|a| a.key.as_ref().eq_ignore_ascii_case("VALUE"))?;
        let v = a.normalized_value(quick_xml::XmlVersion::Implicit1_0).map_or_else(|_| a.value.to_string(), |v| v.into_owned());
        let v = v.trim();
        (!v.is_empty()).then(|| v.to_string())
    };
    let mut reader = quick_xml::Reader::from_str(xml);
    reader.config_mut().check_end_names = false;
    let mut out = HashMap::new();
    let (mut product, mut artist) = (String::new(), String::new());
    let mut asset: Option<(String, AssetMeta)> = None;
    loop {
        let (e, empty) = match reader.read_event() {
            Ok(Event::Start(e)) => (e, false),
            Ok(Event::Empty(e)) => (e, true),
            Ok(Event::End(e)) => {
                let n = e.name();
                if n.as_ref().eq_ignore_ascii_case("Asset") {
                    if let Some((rel, m)) = asset.take() {
                        out.insert(key(&rel), m);
                    }
                } else if n.as_ref().eq_ignore_ascii_case("Product") {
                    product.clear();
                    artist.clear();
                }
                continue;
            }
            Ok(Event::Eof) | Err(_) => break,
            _ => continue,
        };
        let name = e.name();
        let is = |n: &str| name.as_ref().eq_ignore_ascii_case(n);
        if is("Product") {
            product = value(&e).unwrap_or_default();
            artist.clear();
        } else if is("Asset") {
            if let Some(rel) = value(&e) {
                let m = AssetMeta { product: product.clone(), artist: artist.clone(), ..Default::default() };
                if empty {
                    out.insert(key(&rel), m);
                } else {
                    asset = Some((rel, m));
                }
            }
        } else if let Some((_, m)) = asset.as_mut() {
            let Some(v) = value(&e) else { continue };
            if is("ContentType") {
                m.content_type = v;
            } else if is("Category") {
                m.categories.push(v);
            } else if is("Compatibility") {
                m.compatibilities.push(v);
            } else if is("CompatibilityBase") {
                m.compatibility_base = v;
            }
        } else if is("Artist") && artist.is_empty() {
            artist = value(&e).unwrap_or_default();
        }
    }
    out
}

/// How much of a .duf is read for its type: `asset_info` comes first in every file DAZ writes.
const HEAD: u64 = 16 * 1024;

/// `asset_info.type` of a .duf, gzipped or not; `None` when it can't be read or doesn't say.
fn read_duf_type(path: &Path) -> Option<String> {
    let mut r = BufReader::new(fs::File::open(path).ok()?);
    let gz = r.fill_buf().ok()?.starts_with(&[0x1f, 0x8b]);
    let mut head = Vec::new();
    if gz {
        // a truncated read of a large file is still a valid prefix
        let _ = flate2::read::GzDecoder::new(r).take(HEAD).read_to_end(&mut head);
    } else {
        r.take(HEAD).read_to_end(&mut head).ok()?;
    }
    asset_type(&String::from_utf8_lossy(&head))
}

/// The `type` member of the top-level `asset_info` object in (the start of) a DSON document.
fn asset_type(text: &str) -> Option<String> {
    let at = text.find("\"asset_info\"")? + "\"asset_info\"".len();
    let b = text[at..].as_bytes();
    let mut i = b.iter().position(|&c| c == b'{')? + 1;
    let mut depth = 1;
    // a JSON string starting at the quote at `i`: its contents and the index after it
    let string = |mut i: usize| -> Option<(String, usize)> {
        let start = i + 1;
        i = start;
        while i < b.len() {
            match b[i] {
                b'\\' => i += 2,
                b'"' => return Some((String::from_utf8_lossy(&b[start..i]).into_owned(), i + 1)),
                _ => i += 1,
            }
        }
        None
    };
    let skip_ws = |mut i: usize| {
        while i < b.len() && b[i].is_ascii_whitespace() {
            i += 1;
        }
        i
    };
    while i < b.len() {
        match b[i] {
            b'"' => {
                let (s, next) = string(i)?;
                let after = skip_ws(next);
                i = next;
                if depth == 1 && s == "type" && b.get(after) == Some(&b':') {
                    let v = skip_ws(after + 1);
                    if b.get(v) == Some(&b'"') {
                        let (ty, _) = string(v)?;
                        return (!ty.is_empty()).then_some(ty);
                    }
                    return None;
                }
            }
            b'{' | b'[' => {
                depth += 1;
                i += 1;
            }
            b'}' | b']' => {
                depth -= 1;
                if depth == 0 {
                    return None;
                }
                i += 1;
            }
            _ => i += 1,
        }
    }
    None
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::Write;

    const DSX: &str = r#"<?xml version="1.0" encoding="UTF-8"?>
<ContentDBInstall VERSION="1.0">
 <Products>
  <Product VALUE="Bow Suit &amp; Co">
   <Artists><Artist VALUE="sjdlkad"/></Artists>
   <Assets>
    <Asset VALUE="People/Genesis 9/Clothing/Bow/CBSO Coat.duf">
     <ContentType VALUE="Follower/Wardrobe/Outerwear/Top"/>
     <Categories><Category VALUE="/Default/Wardrobe/Outerwear/Tops"/></Categories>
     <Tags><Tag VALUE=""/></Tags>
     <Compatibilities><Compatibility VALUE="/Genesis 9/Base"/></Compatibilities>
     <CompatibilityBase VALUE="/Bow Suit/CBSO Coat"/>
    </Asset>
    <Asset VALUE="/People/Genesis 9/Clothing/Bow/Materials/CBSO Coat Black.duf">
     <ContentType VALUE="Preset/Materials/MDL"/>
     <Compatibilities><Compatibility VALUE="/Bow Suit/CBSO Coat"/></Compatibilities>
    </Asset>
    <Asset VALUE="People/Genesis 9/Clothing/Bow/Readme.duf"/>
   </Assets>
  </Product>
 </Products>
</ContentDBInstall>"#;

    #[test]
    fn parses_product_metadata() {
        let m = parse_dsx(DSX);
        assert_eq!(m.len(), 3);
        let coat = &m["people/genesis 9/clothing/bow/cbso coat.duf"];
        assert_eq!(coat.content_type, "Follower/Wardrobe/Outerwear/Top");
        assert_eq!(coat.categories, vec!["/Default/Wardrobe/Outerwear/Tops"]);
        assert_eq!(coat.compatibilities, vec!["/Genesis 9/Base"]);
        assert_eq!(coat.compatibility_base, "/Bow Suit/CBSO Coat");
        assert_eq!(coat.product, "Bow Suit & Co");
        assert_eq!(coat.artist, "sjdlkad");
        // a leading slash and any case find the same file
        let black = &m[&key("People/Genesis 9/Clothing/Bow/Materials/CBSO Coat Black.duf")];
        assert_eq!(black.compatibilities, vec!["/Bow Suit/CBSO Coat"]);
        assert!(black.categories.is_empty());
        assert_eq!(m["people/genesis 9/clothing/bow/readme.duf"].product, "Bow Suit & Co");
        // a truncated file keeps the assets before the fault
        assert!(parse_dsx(&DSX[..DSX.find("CBSO Coat Black").unwrap()]).contains_key("people/genesis 9/clothing/bow/cbso coat.duf"));
    }

    #[test]
    fn reads_the_declared_type() {
        assert_eq!(asset_type(r#"{"file_version":"0.6.0.0","asset_info":{"id":"/a.duf","type":"wearable"}}"#).as_deref(), Some("wearable"));
        // a "type" inside a nested object or before asset_info is not it
        let nested = r#"{"type":"x","asset_info":{"contributor":{"type":"nope","author":"a \"q\""},"type":"preset_pose"}}"#;
        assert_eq!(asset_type(nested).as_deref(), Some("preset_pose"));
        assert_eq!(asset_type(r#"{"asset_info":{"id":"/a.duf"},"type":"x"}"#), None);
        assert_eq!(asset_type(r#"{"scene":{}}"#), None);
    }

    fn write_gz(path: &Path, text: &str) {
        let mut enc = flate2::write::GzEncoder::new(fs::File::create(path).unwrap(), flate2::Compression::default());
        enc.write_all(text.as_bytes()).unwrap();
        enc.finish().unwrap();
    }

    #[test]
    fn describes_from_metadata_then_the_file_and_caches_both() {
        let root = std::env::temp_dir().join("fv metadata test");
        let _ = fs::remove_dir_all(&root);
        fs::create_dir_all(root.join("Runtime/Support")).unwrap();
        fs::create_dir_all(root.join("People/Genesis 9/Clothing/Bow/Materials")).unwrap();
        fs::create_dir_all(root.join("Props/Loose")).unwrap();
        fs::write(root.join("Runtime/Support/DAZ_3D_1_Bow.dsx"), DSX).unwrap();
        fs::write(root.join("People/Genesis 9/Clothing/Bow/CBSO Coat.duf"), "{}").unwrap();
        fs::write(root.join("Props/Loose/Chair.duf"), r#"{"asset_info":{"id":"/Props/Loose/Chair.duf","type":"prop"}}"#).unwrap();
        write_gz(&root.join("Props/Loose/Pose.duf"), r#"{"asset_info":{"type":"preset_pose"}}"#);
        let cache = root.join(".cache/library-meta.json");

        let rels: Vec<String> = ["PEOPLE/Genesis 9/Clothing/Bow/CBSO Coat.duf", "Props/Loose/Chair.duf", "Props/Loose/Pose.duf", "Props/Loose/Gone.duf"].map(String::from).to_vec();
        let d = describe(&root, &rels, Some(&cache));
        assert_eq!(d[0].meta.as_ref().unwrap().content_type, "Follower/Wardrobe/Outerwear/Top");
        assert_eq!(d[0].duf_type, None);
        assert_eq!((d[1].meta.as_ref(), d[1].duf_type.as_deref()), (None, Some("prop")));
        assert_eq!(d[2].duf_type.as_deref(), Some("preset_pose"));
        assert_eq!(d[3], Described::default());
        assert!(cache.is_file());

        // answered from the cache: a file whose stamp didn't change isn't read again
        let saved = fs::read(&cache).unwrap();
        let again = describe(&root, &rels, Some(&cache));
        assert_eq!(again, d);
        assert_eq!(fs::read(&cache).unwrap(), saved, "nothing changed, so nothing is written");

        // a changed file is read again
        fs::write(root.join("Props/Loose/Chair.duf"), r#"{"asset_info":{"type":"scene_subset"}}  "#).unwrap();
        assert_eq!(describe(&root, &rels, Some(&cache))[1].duf_type.as_deref(), Some("scene_subset"));

        // a removed metadata file takes its descriptions with it
        fs::remove_file(root.join("Runtime/Support/DAZ_3D_1_Bow.dsx")).unwrap();
        let d = describe(&root, &rels, Some(&cache));
        assert_eq!(d[0].meta, None);
        assert_eq!(d[0].duf_type, None, "the coat has no asset_info");
        let _ = fs::remove_dir_all(&root);
    }
}
