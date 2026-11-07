//! What each library file is, for the Library window to sort by type: the product metadata DAZ
//! packages install in `Runtime/Support/*.dsx` (content type, categories, what an item fits), and
//! what the file itself says. A `Head` read takes only `asset_info.type` from the first 16 KB, for
//! files no product describes. A `Body` read takes the whole file: its type and author, the library
//! files it refers to, and for a material preset the surfaces and nodes it sets; and, for a
//! loadable no product gives a content type, the `presentation` of the asset it loads (its
//! vendor-given content type and the figure it was made for).
//!
//! All of it is kept in one cache file next to the library, keyed by each source file's size and
//! modification time, so a rescan reads only what changed: a DAZ library can hold thousands of
//! metadata files and tens of thousands of .duf files.

use rayon::prelude::*;
use serde::{Deserialize, Serialize};
use std::collections::{HashMap, HashSet};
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

/// What a .duf's body says. Empty fields are left out of the JSON.
#[derive(Clone, Debug, Default, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", default)]
pub struct DufFacts {
    /// `asset_info.type`, e.g. "wearable", "preset_material".
    #[serde(skip_serializing_if = "Option::is_none")]
    pub ty: Option<String>,
    /// `asset_info.contributor.author`.
    #[serde(skip_serializing_if = "String::is_empty")]
    pub author: String,
    /// Library files it refers to ("data/Vendor/Item/Item.dsf"), the most referred to first: for a
    /// wearable that is its geometry, which every bone and binding names.
    #[serde(skip_serializing_if = "Vec::is_empty")]
    pub refs: Vec<String>,
    /// Material surfaces a preset sets, lowercase ("fingernails", "legging").
    #[serde(skip_serializing_if = "Vec::is_empty")]
    pub surfaces: Vec<String>,
    /// Nodes a hierarchical preset addresses, lowercase ("genesis9", "top_3491", "hip").
    #[serde(skip_serializing_if = "Vec::is_empty")]
    pub nodes: Vec<String>,
}

/// The asset a loadable loads: the `presentation` block (what its vendor says it is) and the
/// surfaces of its geometry.
#[derive(Clone, Debug, Default, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", default)]
pub struct DsfFacts {
    /// e.g. "Follower/Wardrobe/Footwear", "Prop"; the same vocabulary as `AssetMeta::content_type`.
    #[serde(skip_serializing_if = "String::is_empty")]
    pub ty: String,
    #[serde(skip_serializing_if = "String::is_empty")]
    pub label: String,
    /// e.g. "/Genesis 9/Base": the figure it was made for.
    #[serde(skip_serializing_if = "String::is_empty")]
    pub preferred_base: String,
    /// The material surfaces of the geometry (`polygon_material_groups`), lowercase: what a
    /// color that names no file can be matched to.
    #[serde(skip_serializing_if = "Vec::is_empty")]
    pub surfaces: Vec<String>,
}

/// What is known about one .duf.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Described {
    pub meta: Option<AssetMeta>,
    /// `asset_info.type`, e.g. "wearable", "preset_material"; only given for files without `meta`.
    pub duf_type: Option<String>,
    /// The body facts; only from a `Body` read.
    pub duf: Option<DufFacts>,
    /// The loaded asset's presentation and surfaces; only from a `Body` read, for loadables.
    pub dsf: Option<DsfFacts>,
}

/// How much of each .duf `describe` reads.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Depth {
    /// `asset_info.type` from the first 16 KB, and only for files no product describes.
    Head,
    /// Every file, whole.
    Body,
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
    /// The whole file was read, not only its head.
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    full: bool,
    #[serde(default)]
    facts: DufFacts,
}

#[derive(Serialize, Deserialize)]
struct DsfEntry {
    stamp: Stamp,
    /// `None`: the file has neither a presentation block nor surfaces, kept so it isn't read again.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    facts: Option<DsfFacts>,
}

const CACHE_VERSION: u32 = 3;

/// The cache file: entries for every content root, by absolute path in `key` form.
#[derive(Serialize, Deserialize)]
struct CacheFile {
    version: u32,
    dsx: HashMap<String, DsxEntry>,
    duf: HashMap<String, DufEntry>,
    #[serde(default)]
    dsf: HashMap<String, DsfEntry>,
}

impl Default for CacheFile {
    fn default() -> Self {
        Self { version: CACHE_VERSION, dsx: HashMap::new(), duf: HashMap::new(), dsf: HashMap::new() }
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

/// Declared types of the loadables whose asset's presentation is worth reading.
const LOADABLE: [&str; 6] = ["wearable", "prop", "character", "figure", "scene_subset", "scene"];

/// Describes `rels` (library paths of .duf files under `root`) from `root`'s
/// `Runtime/Support/*.dsx` and the files themselves, as deep as `depth`. `cache` is where results
/// are kept between runs; `None` reads everything every time.
pub fn describe(root: &Path, rels: &[String], cache: Option<&Path>, depth: Depth) -> Vec<Described> {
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
    let present: HashSet<&str> = dsx.iter().map(|(k, _, _)| k.as_str()).collect();
    let before = file.dsx.len();
    file.dsx.retain(|k, _| !k.starts_with(&root_key) || present.contains(k.as_str()));
    dirty |= file.dsx.len() != before;

    // sorted by file name, so when two products describe one file the outcome doesn't depend on
    // the order the folder was read in
    let mut names: Vec<&str> = present.iter().copied().collect();
    names.sort();
    let mut meta: HashMap<String, AssetMeta> = HashMap::new();
    for e in names.iter().filter_map(|n| file.dsx.get(*n)) {
        for (rel, m) in &e.assets {
            meta.entry(rel.clone()).or_insert_with(|| m.clone());
        }
    }

    // ---- the files themselves: a head read for the ones no product describes, or every file whole
    let found: Vec<(Option<AssetMeta>, String, PathBuf)> = rels
        .iter()
        .map(|r| {
            let p = root.join(r);
            (meta.get(key(r).as_str()).cloned(), key(&p.to_string_lossy()), p)
        })
        .collect();
    let full = depth == Depth::Body;
    let asked: Vec<(&str, &Path)> = found.iter().filter(|(m, _, _)| full || m.is_none()).map(|(_, k, p)| (k.as_str(), p.as_path())).collect();
    dirty |= read_files(&mut file, &asked, full);

    // ---- the asset a loadable loads: its presentation, for loadables no product gives a content
    // type, and its surfaces for every one
    let mut used_dsf: HashSet<String> = HashSet::new();
    let mut dsf_of: Vec<Vec<String>> = vec![Vec::new(); found.len()];
    if full {
        for (i, (_, k, _)) in found.iter().enumerate() {
            let Some(e) = file.duf.get(k) else { continue };
            if !e.facts.ty.as_deref().is_some_and(|t| LOADABLE.contains(&t)) {
                continue;
            }
            dsf_of[i] = asset_candidates(&e.facts.refs).into_iter().map(|r| key(&root.join(r).to_string_lossy())).collect();
            used_dsf.extend(dsf_of[i].iter().cloned());
        }
        let wanted: Vec<(String, PathBuf, Stamp)> = used_dsf
            .iter()
            .filter_map(|k| {
                let p = PathBuf::from(k);
                let s = stamp(&p)?;
                file.dsf.get(k).is_none_or(|e| e.stamp != s).then_some((k.clone(), p, s))
            })
            .collect();
        let fresh: Vec<(String, DsfEntry)> =
            wanted.par_iter().map(|(k, p, s)| (k.clone(), DsfEntry { stamp: *s, facts: read_body(p).and_then(|t| dsf_facts(&t)) })).collect();
        dirty |= !fresh.is_empty();
        file.dsf.extend(fresh);
        let before = file.dsf.len();
        file.dsf.retain(|k, _| !k.starts_with(&root_key) || used_dsf.contains(k));
        dirty |= file.dsf.len() != before;
    }

    let out = found
        .iter()
        .zip(&dsf_of)
        .map(|((m, k, _), dsf)| {
            let entry = file.duf.get(k);
            let facts = entry.filter(|e| e.full).map(|e| e.facts.clone());
            let dsf = combined(dsf.iter().filter_map(|d| file.dsf.get(d).and_then(|e| e.facts.as_ref())));
            match m {
                Some(m) => Described { meta: Some(m.clone()), duf_type: None, duf: facts, dsf },
                None => Described { meta: None, duf_type: entry.and_then(|e| e.facts.ty.clone()), duf: facts, dsf },
            }
        })
        .collect();

    // .duf entries under this root that weren't asked about are files that are gone; the
    // installed library and a DAZ library are always described whole, so they can go
    let asked: HashSet<&str> = asked.iter().map(|(k, _)| *k).collect();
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

/// Body facts of `rels` under `root`, from the cache where their stamps match, read otherwise.
/// Unlike `describe` it keeps every other entry: the dependency check asks about package files the
/// Library never lists (the .duf files under `data/`).
pub fn body_facts(root: &Path, rels: &[String], cache: Option<&Path>) -> Vec<Option<DufFacts>> {
    let _guard = CACHE_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut file = load(cache);
    let paths: Vec<(String, PathBuf)> = rels.iter().map(|r| root.join(r)).map(|p| (key(&p.to_string_lossy()), p)).collect();
    let asked: Vec<(&str, &Path)> = paths.iter().map(|(k, p)| (k.as_str(), p.as_path())).collect();
    if read_files(&mut file, &asked, true) {
        if let Some(p) = cache {
            save(p, &file);
        }
    }
    paths.iter().map(|(k, _)| file.duf.get(k).filter(|e| e.full).map(|e| e.facts.clone())).collect()
}

/// Reads the files in `asked` (cache key, path) whose entry is missing, stale, or only a head read
/// when `full` is asked for. Returns whether anything was read.
fn read_files(file: &mut CacheFile, asked: &[(&str, &Path)], full: bool) -> bool {
    let read: Vec<(String, DufEntry)> = asked
        .par_iter()
        .filter_map(|(k, p)| {
            let s = stamp(p)?;
            let current = file.duf.get(*k).is_some_and(|e| e.stamp == s && (e.full || !full));
            if current {
                return None;
            }
            let entry = if full {
                // a file too big to read whole still says what it is
                let facts = if is_dsa(p) {
                    read_body(p).map(|t| dsa_facts(&t)).unwrap_or_default()
                } else {
                    read_body(p).map(|t| duf_facts(&t)).unwrap_or_else(|| DufFacts { ty: read_duf_type(p), ..Default::default() })
                };
                DufEntry { stamp: s, full: true, facts }
            } else {
                DufEntry { stamp: s, full: false, facts: DufFacts { ty: read_duf_type(p), ..Default::default() } }
            };
            Some((k.to_string(), entry))
        })
        .collect();
    let dirty = !read.is_empty();
    file.duf.extend(read);
    dirty
}

/// The referenced files that may be the asset a loadable loads: `.dsf` files outside the base
/// figure, UV sets, morphs and tools, the most referred to first, at most three.
fn asset_candidates(refs: &[String]) -> Vec<&str> {
    refs.iter()
        .map(String::as_str)
        .filter(|r| {
            let l = r.to_lowercase();
            l.ends_with(".dsf") && !figure_folder(&l) && !["/uv sets/", "/morphs/", "/tools/", "/projection templates/"].iter().any(|s| l.contains(s))
        })
        .take(3)
        .collect()
}

/// A lowercase library path in the base figure's own folders: `data/daz 3d/genesis 9/base/`,
/// `genesis 8/female 8_1/`, `genesis 9/genesis 9 eyes/` (libraryTargets.ts `figurePart`). DAZ's
/// Starter Essentials clothing lives beside them (`data/daz 3d/genesis 9 starter essentials/`)
/// and is not the figure.
fn figure_folder(l: &str) -> bool {
    let p: Vec<&str> = l.split('/').collect();
    if p.len() < 5 || p[0] != "data" || p[1] != "daz 3d" {
        return false;
    }
    let genesis = p[2] == "genesis" || p[2].strip_prefix("genesis ").is_some_and(|n| !n.is_empty() && n.chars().all(|c| c.is_ascii_digit() || c == '.'));
    let folder = p[3];
    let base = ["base", "female", "male", "female 8_1", "male 8_1"].contains(&folder);
    let part = ["eyes", "eyelashes", "mouth", "tear"].iter().any(|x| folder.ends_with(&format!(" {x}")))
        && (folder.starts_with("genesis ") || folder.starts_with("female ") || folder.starts_with("male "));
    genesis && (base || part)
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

/// The most of a file read whole, inflated. The largest .duf in a big library is under 50 MB.
const BODY: u64 = 64 * 1024 * 1024;

/// `asset_info.type` of a .duf, gzipped or not; `None` when it can't be read or doesn't say. A
/// script material preset (.dsa) is a `preset_material`.
fn read_duf_type(path: &Path) -> Option<String> {
    if is_dsa(path) {
        return is_script_material_preset(path).then(|| PRESET_MATERIAL.to_string());
    }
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

/// A whole DSON file (.duf or .dsf), gzipped or not; `None` when it can't be read or is over `BODY`.
fn read_body(path: &Path) -> Option<String> {
    let mut r = BufReader::new(fs::File::open(path).ok()?);
    let gz = r.fill_buf().ok()?.starts_with(&[0x1f, 0x8b]);
    let mut out = Vec::new();
    if gz {
        flate2::read::GzDecoder::new(r).take(BODY + 1).read_to_end(&mut out).ok()?;
    } else {
        r.take(BODY + 1).read_to_end(&mut out).ok()?;
    }
    (out.len() as u64 <= BODY).then(|| String::from_utf8_lossy(&out).into_owned())
}

/// The type a script material preset is listed as: the .duf type it is read as (the renderer's
/// figure/dson/script_preset.hpp).
const PRESET_MATERIAL: &str = "preset_material";

fn is_dsa(path: &Path) -> bool {
    path.extension().is_some_and(|x| x.eq_ignore_ascii_case("dsa"))
}

/// Whether `text` starts as DAZ Studio's preset saver starts a script material preset:
/// "// DAZ Studio version 4.x filetype Materials Preset".
fn script_material_preset_head(text: &str) -> bool {
    let first = text.lines().next().unwrap_or("");
    first.contains("DAZ Studio") && first.contains("filetype Materials Preset")
}

/// Whether the .dsa at `path` is a script material preset, from its first line. Other scripts are
/// not listed: nothing of a script is run, and only these are read, as data.
pub fn is_script_material_preset(path: &Path) -> bool {
    let Ok(f) = fs::File::open(path) else { return false };
    let mut head = Vec::new();
    if f.take(512).read_to_end(&mut head).is_err() {
        return false;
    }
    script_material_preset_head(&String::from_utf8_lossy(&head))
}

/// What a script material preset says: its type, and the surfaces its cases name (lowercase, in
/// first-seen order), the cases of the switch in its `setMaterialProperties`. Nothing for another
/// script.
fn dsa_facts(text: &str) -> DufFacts {
    if !script_material_preset_head(text) {
        return DufFacts::default();
    }
    let mut surfaces: Vec<String> = Vec::new();
    if let Some(at) = text.find("prototype.setMaterialProperties") {
        let body = &text[at..];
        for (i, _) in body.match_indices("case") {
            // a whole word: not the end of "showcase"
            if i > 0 && body.as_bytes()[i - 1].is_ascii_alphanumeric() {
                continue;
            }
            let rest = body[i + 4..].trim_start();
            let Some(q) = rest.chars().next().filter(|c| *c == '"' || *c == '\'') else { continue };
            let Some(end) = rest[1..].find(q) else { continue };
            let s = rest[1..1 + end].trim().to_lowercase();
            if !s.is_empty() && !surfaces.contains(&s) {
                surfaces.push(s);
            }
        }
    }
    DufFacts { ty: Some(PRESET_MATERIAL.to_string()), surfaces, ..Default::default() }
}

/// What a .duf's body says (see `DufFacts`).
fn duf_facts(text: &str) -> DufFacts {
    let (ty, author) = asset_info(text);
    let (surfaces, nodes) = selections(text);
    DufFacts { ty, author, refs: data_refs(text), surfaces, nodes }
}

/// Every "/data/..." file a DSON document refers to, library-relative ("data/..."), percent-decoded,
/// the most referred to first and then by name.
pub(crate) fn data_refs(text: &str) -> Vec<String> {
    let mut counts: HashMap<String, usize> = HashMap::new();
    // asset URIs look like "/data/DAZ%203D/Genesis%208/Female/Genesis8Female.dsf#Genesis8Female"
    for (i, _) in text.match_indices("\"/data/") {
        let rest = &text[i + 2..];
        let end = rest.find(['"', '#', '?']).unwrap_or(rest.len());
        *counts.entry(percent_encoding::percent_decode_str(&rest[..end]).decode_utf8_lossy().into_owned()).or_default() += 1;
    }
    let mut refs: Vec<(String, usize)> = counts.into_iter().collect();
    refs.sort_by(|a, b| b.1.cmp(&a.1).then_with(|| a.0.cmp(&b.0)));
    refs.into_iter().map(|(r, _)| r).collect()
}

/// The material surfaces and the nodes a preset addresses through `name://@selection` URLs:
/// `name://@selection#materials/Fingernails:` and `name://@selection/Top_3491:#materials/Top:`.
/// Lowercase, percent-decoded, in first-seen order without repeats.
fn selections(text: &str) -> (Vec<String>, Vec<String>) {
    const MARK: &str = "name://@selection";
    let (mut surfaces, mut nodes) = (Vec::<String>::new(), Vec::<String>::new());
    let push = |list: &mut Vec<String>, raw: &str| {
        let v = percent_encoding::percent_decode_str(raw).decode_utf8_lossy().trim().to_lowercase();
        if !v.is_empty() && !list.contains(&v) {
            list.push(v);
        }
    };
    for (i, _) in text.match_indices(MARK) {
        let rest = &text[i + MARK.len()..];
        let url = &rest[..rest.find(['"', '?']).unwrap_or(rest.len())];
        if let Some(node) = url.strip_prefix('/') {
            push(&mut nodes, &node[..node.find([':', '#']).unwrap_or(node.len())]);
        }
        if let Some(at) = url.find("#materials/") {
            let s = &url[at + "#materials/".len()..];
            push(&mut surfaces, &s[..s.find(':').unwrap_or(s.len())]);
        }
    }
    (surfaces, nodes)
}

/// A JSON string whose opening quote is at `i`: its contents, with escaped quotes undone, and the
/// index after it.
fn json_string(b: &[u8], i: usize) -> Option<(String, usize)> {
    let start = i + 1;
    let mut j = start;
    while j < b.len() {
        match b[j] {
            b'\\' => j += 2,
            b'"' => return Some((String::from_utf8_lossy(&b[start..j]).replace("\\\"", "\""), j + 1)),
            _ => j += 1,
        }
    }
    None
}

fn skip_ws(b: &[u8], mut i: usize) -> usize {
    while i < b.len() && b[i].is_ascii_whitespace() {
        i += 1;
    }
    i
}

/// The `{` of the object that is the value of the first member named `name`.
fn object_named(text: &str, name: &str) -> Option<usize> {
    let b = text.as_bytes();
    let quoted = format!("\"{name}\"");
    let at = text.find(&quoted)? + quoted.len();
    let colon = skip_ws(b, at);
    if b.get(colon) != Some(&b':') {
        return None;
    }
    let open = skip_ws(b, colon + 1);
    (b.get(open) == Some(&b'{')).then_some(open)
}

/// The members of the object whose `{` is at `open`: (name, index of the value). Stops at the
/// object's end, or at the end of a truncated text.
fn members(text: &str, open: usize) -> Vec<(String, usize)> {
    let b = text.as_bytes();
    let mut out = Vec::new();
    let mut depth = 0;
    let mut i = open;
    while i < b.len() {
        match b[i] {
            b'"' => {
                let Some((s, next)) = json_string(b, i) else { break };
                let after = skip_ws(b, next);
                if depth == 1 && b.get(after) == Some(&b':') {
                    out.push((s, skip_ws(b, after + 1)));
                    i = after + 1;
                } else {
                    i = next;
                }
            }
            b'{' | b'[' => {
                depth += 1;
                i += 1;
            }
            b'}' | b']' => {
                depth -= 1;
                if depth == 0 {
                    break;
                }
                i += 1;
            }
            _ => i += 1,
        }
    }
    out
}

/// The string value of member `name` in a member list; `None` when absent, empty or not a string.
fn member_string(text: &str, list: &[(String, usize)], name: &str) -> Option<String> {
    let (_, at) = list.iter().find(|(k, _)| k == name)?;
    let b = text.as_bytes();
    if b.get(*at) != Some(&b'"') {
        return None;
    }
    json_string(b, *at).map(|(s, _)| s).filter(|s| !s.is_empty())
}

/// The strings in the array that is member `name` of a member list; empty when absent or not an array.
fn member_strings(text: &str, list: &[(String, usize)], name: &str) -> Vec<String> {
    let Some((_, at)) = list.iter().find(|(k, _)| k == name) else { return Vec::new() };
    let b = text.as_bytes();
    if b.get(*at) != Some(&b'[') {
        return Vec::new();
    }
    let mut out = Vec::new();
    let mut i = skip_ws(b, at + 1);
    while i < b.len() {
        match b[i] {
            b'"' => {
                let Some((s, next)) = json_string(b, i) else { break };
                out.push(s);
                i = skip_ws(b, next);
            }
            b',' => i = skip_ws(b, i + 1),
            _ => break,
        }
    }
    out
}

/// `asset_info.type` and `asset_info.contributor.author` of (the start of) a DSON document.
fn asset_info(text: &str) -> (Option<String>, String) {
    let Some(open) = object_named(text, "asset_info") else { return (None, String::new()) };
    let list = members(text, open);
    let ty = member_string(text, &list, "type");
    let author = list
        .iter()
        .find(|(k, at)| k == "contributor" && text.as_bytes().get(*at) == Some(&b'{'))
        .and_then(|(_, at)| member_string(text, &members(text, *at), "author"))
        .unwrap_or_default();
    (ty, author)
}

/// The `type` member of the top-level `asset_info` object in (the start of) a DSON document.
fn asset_type(text: &str) -> Option<String> {
    asset_info(text).0
}

/// The first `presentation` block of a .dsf (what its vendor says the asset is) and the surfaces
/// of its geometry; `None` when it has neither.
fn dsf_facts(text: &str) -> Option<DsfFacts> {
    let mut facts = presentation(text).unwrap_or_default();
    facts.surfaces = surfaces(text);
    (!facts.ty.is_empty() || !facts.surfaces.is_empty()).then_some(facts)
}

/// The first `presentation` block of a .dsf: what its vendor says the asset is.
fn presentation(text: &str) -> Option<DsfFacts> {
    let open = object_named(text, "presentation")?;
    let list = members(text, open);
    let get = |n: &str| member_string(text, &list, n).unwrap_or_default();
    Some(DsfFacts { ty: get("type"), label: get("label"), preferred_base: get("preferred_base"), surfaces: Vec::new() })
}

/// The material surfaces of every geometry in a .dsf (`polygon_material_groups.values`),
/// lowercase, in order, without repeats.
fn surfaces(text: &str) -> Vec<String> {
    const NAME: &str = "\"polygon_material_groups\"";
    let mut out = Vec::new();
    let b = text.as_bytes();
    for (i, _) in text.match_indices(NAME) {
        let colon = skip_ws(b, i + NAME.len());
        if b.get(colon) != Some(&b':') {
            continue;
        }
        let open = skip_ws(b, colon + 1);
        if b.get(open) != Some(&b'{') {
            continue;
        }
        for v in member_strings(text, &members(text, open), "values") {
            let v = v.trim().to_lowercase();
            if !v.is_empty() && !out.contains(&v) {
                out.push(v);
            }
        }
    }
    out
}

/// What is described by several candidate assets: the presentation of the first that has one,
/// the surfaces of all of them (an outfit preset loads several items).
fn combined<'a>(facts: impl Iterator<Item = &'a DsfFacts>) -> Option<DsfFacts> {
    let mut out: Option<DsfFacts> = None;
    for f in facts {
        let o = out.get_or_insert_with(DsfFacts::default);
        if o.ty.is_empty() && !f.ty.is_empty() {
            o.ty = f.ty.clone();
            o.label = f.label.clone();
            o.preferred_base = f.preferred_base.clone();
        }
        for s in &f.surfaces {
            if !o.surfaces.contains(s) {
                o.surfaces.push(s.clone());
            }
        }
    }
    out.filter(|o| !o.ty.is_empty() || !o.surfaces.is_empty())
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
        let d = describe(&root, &rels, Some(&cache), Depth::Head);
        assert_eq!(d[0].meta.as_ref().unwrap().content_type, "Follower/Wardrobe/Outerwear/Top");
        assert_eq!(d[0].duf_type, None);
        assert_eq!((d[1].meta.as_ref(), d[1].duf_type.as_deref()), (None, Some("prop")));
        assert_eq!(d[2].duf_type.as_deref(), Some("preset_pose"));
        assert_eq!(d[3], Described::default());
        assert!(cache.is_file());

        // answered from the cache: a file whose stamp didn't change isn't read again
        let saved = fs::read(&cache).unwrap();
        let again = describe(&root, &rels, Some(&cache), Depth::Head);
        assert_eq!(again, d);
        assert_eq!(fs::read(&cache).unwrap(), saved, "nothing changed, so nothing is written");

        // a changed file is read again
        fs::write(root.join("Props/Loose/Chair.duf"), r#"{"asset_info":{"type":"scene_subset"}}  "#).unwrap();
        assert_eq!(describe(&root, &rels, Some(&cache), Depth::Head)[1].duf_type.as_deref(), Some("scene_subset"));

        // a removed metadata file takes its descriptions with it
        fs::remove_file(root.join("Runtime/Support/DAZ_3D_1_Bow.dsx")).unwrap();
        let d = describe(&root, &rels, Some(&cache), Depth::Head);
        assert_eq!(d[0].meta, None);
        assert_eq!(d[0].duf_type, None, "the coat has no asset_info");
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn reads_body_facts() {
        let duf = r#"{"asset_info":{"id":"/x.duf","type":"preset_hierarchical_material","contributor":{"author":"V8 \"Inf\"","email":""}},
          "scene":{"materials":[
            {"url":"name://@selection/Top_3491:#materials/Fingernails:?extra/x/value","v":"/data/Vendor/Top/UV%20Sets/Vendor/Base/default.dsf"},
            {"url":"name://@selection#materials/Lips%20Gloss:?a"},
            {"url":"name://@selection#materials/Fingernails:?b"},
            {"url":"name://@selection#geometries/geometry:"},
            {"url":"/data/Vendor/Top/Top.dsf#Top"},{"url":"/data/Vendor/Top/Top.dsf#hip"},
            {"url":"/data/DAZ%203D/Genesis%209/Base/Genesis9.dsf#hip"}]}}"#;
        let f = duf_facts(duf);
        assert_eq!(f.ty.as_deref(), Some("preset_hierarchical_material"));
        assert_eq!(f.author, "V8 \"Inf\"");
        // the geometry every bone names comes first, then by name
        assert_eq!(f.refs, vec!["data/Vendor/Top/Top.dsf", "data/DAZ 3D/Genesis 9/Base/Genesis9.dsf", "data/Vendor/Top/UV Sets/Vendor/Base/default.dsf"]);
        assert_eq!(f.surfaces, vec!["fingernails", "lips gloss"]);
        assert_eq!(f.nodes, vec!["top_3491"]);
        assert_eq!(duf_facts("{}"), DufFacts::default());
    }

    #[test]
    fn reads_the_presentation_of_an_asset() {
        let dsf = r#"{"asset_info":{"type":"figure"},"node_library":[{"id":"Boot","presentation":{"type":"Follower/Wardrobe/Footwear","label":"","icon_large":"","colors":[[0.3,0.3,0.3],[1,1,1]],"preferred_base":"/Genesis 9/Base"}}]}"#;
        let p = presentation(dsf).unwrap();
        assert_eq!((p.ty.as_str(), p.label.as_str(), p.preferred_base.as_str()), ("Follower/Wardrobe/Footwear", "", "/Genesis 9/Base"));
        assert_eq!(presentation(r#"{"node_library":[]}"#), None);
        // the geometry's surfaces, in order, lowercase; a file with neither says nothing
        let geo = r#"{"geometry_library":[{"id":"Dress","polygon_material_groups":{"count":3,"values":["Cloth 1","Cloth 2","Belt"]},"polygon_groups":{"values":["x"]}}]}"#;
        assert_eq!(dsf_facts(geo).unwrap().surfaces, vec!["cloth 1", "cloth 2", "belt"]);
        assert_eq!(dsf_facts(geo).unwrap().ty, "");
        assert_eq!(dsf_facts(r#"{"node_library":[]}"#), None);
        let both = combined([dsf_facts(geo).unwrap(), p].iter());
        assert_eq!(both.as_ref().map(|b| (b.ty.as_str(), b.surfaces.len())), Some(("Follower/Wardrobe/Footwear", 3)));
    }

    #[test]
    fn the_asset_a_loadable_loads_is_not_a_figure_uv_set_or_morph() {
        let refs: Vec<String> = [
            "data/DAZ 3D/Genesis 9/Base/Genesis9.dsf",
            "data/Vendor/Boot/UV Sets/Vendor/Base/default.dsf",
            "data/Vendor/Boot/Morphs/Vendor/Base/Fit.dsf",
            "data/Vendor/Boot/Boot.dsf",
            "data/Vendor/Boot/Boot.png",
            "data/DAZ 3D/Genesis 9/Genesis 9 Eyes/Genesis9Eyes.dsf",
            "data/DAZ 3D/Genesis 9 Starter Essentials/G9 Base Shirt/G9BaseShirt.dsf",
        ]
        .map(String::from)
        .to_vec();
        assert_eq!(asset_candidates(&refs), vec!["data/Vendor/Boot/Boot.dsf", "data/DAZ 3D/Genesis 9 Starter Essentials/G9 Base Shirt/G9BaseShirt.dsf"]);
    }

    #[test]
    fn a_body_read_finds_what_a_loose_wearable_is_and_what_a_color_sets() {
        let root = std::env::temp_dir().join(format!("fv metadata body {}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        fs::create_dir_all(root.join("People/Genesis 9/Clothing/V/Boot")).unwrap();
        fs::create_dir_all(root.join("data/V/Boot/UV Sets/V/Base")).unwrap();
        fs::write(
            root.join("People/Genesis 9/Clothing/V/Boot/Boot.duf"),
            r#"{"asset_info":{"type":"wearable","contributor":{"author":"V"}},"scene":{"nodes":[{"url":"/data/V/Boot/Boot.dsf#Boot"},{"url":"/data/V/Boot/Boot.dsf#foot"}],"uv":"/data/V/Boot/UV%20Sets/V/Base/default.dsf"}}"#,
        )
        .unwrap();
        write_gz(&root.join("data/V/Boot/Boot.dsf"), r#"{"node_library":[{"presentation":{"type":"Follower/Wardrobe/Footwear","preferred_base":"/Genesis 9/Base"}}]}"#);
        fs::write(root.join("data/V/Boot/UV Sets/V/Base/default.dsf"), r#"{"presentation":{"type":"wrong"}}"#).unwrap();
        fs::write(
            root.join("People/Genesis 9/Clothing/V/Boot/Red.duf"),
            r#"{"asset_info":{"type":"preset_material"},"scene":{"materials":[{"url":"name://@selection#materials/Sole:?d","uv":"/data/V/Boot/UV%20Sets/V/Base/default.dsf"}]}}"#,
        )
        .unwrap();
        let cache = root.join(".cache/library-meta.json");
        let rels: Vec<String> = ["People/Genesis 9/Clothing/V/Boot/Boot.duf", "People/Genesis 9/Clothing/V/Boot/Red.duf"].map(String::from).to_vec();

        // a head read knows only the type
        let head = describe(&root, &rels, Some(&cache), Depth::Head);
        assert_eq!((head[0].duf_type.as_deref(), head[0].duf.as_ref(), head[0].dsf.as_ref()), (Some("wearable"), None, None));

        // a body read of the same files reads them again, whole
        let d = describe(&root, &rels, Some(&cache), Depth::Body);
        let boot = d[0].duf.as_ref().unwrap();
        assert_eq!(boot.author, "V");
        assert_eq!(boot.refs[0], "data/V/Boot/Boot.dsf");
        let dsf = d[0].dsf.as_ref().unwrap();
        assert_eq!((dsf.ty.as_str(), dsf.preferred_base.as_str()), ("Follower/Wardrobe/Footwear", "/Genesis 9/Base"));
        let red = d[1].duf.as_ref().unwrap();
        assert_eq!(red.surfaces, vec!["sole"]);
        assert_eq!(d[1].dsf, None, "a color loads nothing");

        // nothing changed: answered from the cache without a write
        let saved = fs::read(&cache).unwrap();
        assert_eq!(describe(&root, &rels, Some(&cache), Depth::Body), d);
        assert_eq!(fs::read(&cache).unwrap(), saved);
        // the dependency check gets the same facts, including for files the Library doesn't list
        let facts = body_facts(&root, &["People/Genesis 9/Clothing/V/Boot/Boot.duf".to_string(), "missing.duf".to_string()], Some(&cache));
        assert_eq!(facts[0].as_ref(), Some(boot));
        assert_eq!(facts[1], None);
        let _ = fs::remove_dir_all(&root);
    }

    /// A script material preset is a `preset_material` setting the surfaces its cases name; any
    /// other script is nothing
    #[test]
    fn script_material_presets_say_their_surfaces() {
        let preset = "// DAZ Studio version 4.12.0.86 filetype Materials Preset
            DsActions.prototype.begin = function(){ switch( x ){ case \"not a surface\": break; } }
            DsActions.prototype.setMaterialProperties = function( oMaterial, oShape ){
            	switch( sID ){
		case \"Gauges\":
			break;
		case 'lamp left':
		case \"lamp right\":
			break;
            		case \"Gauges\":
		default:
			break;
	}
}
";
        let f = dsa_facts(preset);
        assert_eq!(f.ty.as_deref(), Some("preset_material"));
        assert_eq!(f.surfaces, vec!["gauges", "lamp left", "lamp right"]);
        assert_eq!(dsa_facts("// DAZ Studio version 4.12 filetype DAZ Script
switch(a){ case \"x\": }"), DufFacts::default());

        let dir = std::env::temp_dir().join("fv metadata dsa test");
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        fs::write(dir.join("On.dsa"), preset).unwrap();
        fs::write(dir.join("Tool.dsa"), "// DAZ Studio version 4.12 filetype DAZ Script
").unwrap();
        assert_eq!(read_duf_type(&dir.join("On.dsa")).as_deref(), Some("preset_material"));
        assert_eq!(read_duf_type(&dir.join("Tool.dsa")), None);
        let d = describe(&dir, &["On.dsa".to_string(), "Tool.dsa".to_string()], None, Depth::Body);
        assert_eq!(d[0].duf.as_ref().map(|f| f.surfaces.clone()), Some(vec!["gauges".to_string(), "lamp left".to_string(), "lamp right".to_string()]));
        assert_eq!(d[1].duf.as_ref().and_then(|f| f.ty.clone()), None);
        let _ = fs::remove_dir_all(&dir);
    }
}
