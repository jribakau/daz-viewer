//! DAZ content installer. Unpacks product archives into `<assets>/daz`, a content library the
//! viewer loads from. Handles what store downloads and bundles look like: archives nested in
//! archives (.rar, .zip, .7z), DAZ Install Manager packages (`Content/` plus `Manifest.dsx`),
//! and loose library folders (`data/`, `People/`, `Runtime/` ...). UV template zips, promo
//! images and readmes are skipped.
//!
//! Every installed package gets a record in `<assets>/.installer/packages/` listing its files,
//! so uninstalling removes exactly those (unless another package also installed them).
//! Extraction runs bsdtar (Windows ships it as `System32\tar.exe`) or 7-Zip.

use crate::placement::{prune_empty, Placement};
use crate::refcache::RefCache;
use rayon::prelude::*;
use serde::{Deserialize, Serialize};
use std::collections::{BTreeSet, HashMap, HashSet};
use std::fs;
use std::io::Read;
use std::path::{Component, Path, PathBuf};
use std::process::Command;
use std::sync::{Arc, OnceLock};
use std::time::{SystemTime, UNIX_EPOCH};

const ARCHIVE_EXT: &[&str] = &["zip", "rar", "7z", "tar", "tgz", "gz", "bz2", "xz"];
/// Top-level folders that mark the root of a DAZ library. Any one of these is enough.
const LIBRARY_MARKERS: &[&str] = &["data", "runtime", "people"];

#[derive(Clone, Debug, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Package {
    pub id: String,
    pub name: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub sku: Option<String>,
    /// Archive chain the package came from, e.g. "Bundle.rar/Victoria 8.rar/IM00043673-01_Victoria8.zip".
    pub source: String,
    /// "dim" for Install Manager packages, "loose" for plain library folders.
    pub kind: String,
    #[serde(default)]
    pub installed_at: String,
    /// Library-relative paths, forward slashes.
    pub files: Vec<String>,
}

#[derive(Clone, Copy, Default)]
pub struct Options {
    /// Reinstall packages that are already installed.
    pub force: bool,
    /// Extract and report, but leave the library untouched.
    pub dry_run: bool,
}

#[derive(Clone, Debug, Default, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Installed {
    pub id: String,
    pub name: String,
    pub files: usize,
}

#[derive(Clone, Debug, Default, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Summary {
    pub installed: Vec<Installed>,
    /// Files that aren't content (promo images, templates, readmes).
    pub skipped: Vec<String>,
    /// Packages left alone because they are already installed.
    pub already_installed: Vec<String>,
    pub warnings: Vec<String>,
    pub failed: Vec<String>,
}

pub struct Store {
    root: PathBuf,
}

impl Store {
    pub fn new(root: impl Into<PathBuf>) -> Self {
        Self { root: root.into() }
    }

    /// The content library packages install into.
    pub fn library(&self) -> PathBuf {
        self.root.join("daz")
    }

    /// Derived data kept next to the library (the compressed texture cache), safe to delete.
    pub fn cache(&self) -> PathBuf {
        self.root.join(".cache")
    }

    pub(crate) fn records_dir(&self) -> PathBuf {
        self.root.join(".installer").join("packages")
    }

    fn staging_dir(&self) -> PathBuf {
        self.root.join(".installer").join("staging")
    }

    fn record_file(&self, id: &str) -> PathBuf {
        let safe: String = id.chars().map(|c| if c.is_ascii_alphanumeric() || "_.-".contains(c) { c } else { '_' }).collect();
        self.records_dir().join(format!("{safe}.json"))
    }

    /// Installed packages, sorted by name.
    pub fn list(&self) -> Vec<Package> {
        let mut out: Vec<Package> = fs::read_dir(self.records_dir())
            .into_iter()
            .flatten()
            .filter_map(Result::ok)
            .filter(|e| e.path().extension().is_some_and(|x| x == "json"))
            .filter_map(|e| serde_json::from_slice(&fs::read(e.path()).ok()?).ok())
            .collect();
        out.sort_by_key(|p| p.name.to_lowercase());
        out
    }

    /// Installs every archive or folder in `inputs`. `report` receives one line per step.
    pub fn install(&self, inputs: &[PathBuf], opts: Options, report: &mut dyn FnMut(&str)) -> Summary {
        let mut run = Run { store: self, opts, records: self.list(), summary: Summary::default(), report, staging_count: 0 };
        let _ = fs::remove_dir_all(self.staging_dir());
        for input in inputs {
            let label = file_name(input);
            if input.is_dir() {
                (run.report)(&format!("Scanning {label}"));
                if let Err(e) = run.scan(input, &label, false) {
                    run.summary.failed.push(format!("{label}: {e}"));
                }
            } else if input.is_file() && is_archive(&label) {
                run.install_archive(input, &label);
            } else if input.exists() {
                run.summary.failed.push(format!("{label}: not an archive or folder"));
            } else {
                run.summary.failed.push(format!("{}: not found", input.display()));
            }
        }
        let _ = fs::remove_dir_all(self.staging_dir());
        run.summary
    }

    /// Removes a package by id, name or SKU.
    pub fn uninstall(&self, key: &str) -> Result<Package, String> {
        let records = self.list();
        let k = key.to_lowercase();
        let matches: Vec<&Package> = records
            .iter()
            .filter(|r| r.id.to_lowercase() == k || r.name.to_lowercase() == k || r.sku.as_deref() == Some(key))
            .collect();
        match matches.as_slice() {
            [one] => {
                remove_package(self, &records, one)?;
                Ok((*one).clone())
            }
            [] => Err(format!("{key}: no such package")),
            _ => Err(format!("{key}: matches several packages, use the id")),
        }
    }
}

struct Run<'a> {
    store: &'a Store,
    opts: Options,
    records: Vec<Package>,
    summary: Summary,
    report: &'a mut dyn FnMut(&str),
    staging_count: usize,
}

impl Run<'_> {
    /// Extracts an archive into a fresh staging folder, then scans it.
    fn install_archive(&mut self, archive: &Path, label: &str) {
        (self.report)(&format!("Extracting {}", file_name(archive)));
        // numbered folders: archive names often end in spaces or dots, which Windows can't create
        self.staging_count += 1;
        let dir = self.store.staging_dir().join(self.staging_count.to_string());
        let result = fs::create_dir_all(&dir).map_err(|e| e.to_string()).and_then(|_| extract(archive, &dir)).and_then(|_| self.scan(&dir, label, true));
        if let Err(e) = result {
            self.summary.failed.push(format!("{label}: {e}"));
        }
        let _ = fs::remove_dir_all(&dir);
    }

    /// Works out what `dir` holds and installs it. `staged` means the files are our own
    /// extraction and can be moved; otherwise they are the user's and get copied.
    fn scan(&mut self, dir: &Path, label: &str, staged: bool) -> Result<(), String> {
        let mut entries: Vec<fs::DirEntry> = fs::read_dir(dir).map_err(|e| e.to_string())?.filter_map(Result::ok).collect();
        entries.sort_by_key(|e| e.file_name().to_string_lossy().to_lowercase());
        let is_file = |e: &fs::DirEntry| e.file_type().is_ok_and(|t| t.is_file());
        let is_dir = |e: &fs::DirEntry| e.file_type().is_ok_and(|t| t.is_dir());

        if let Some(m) = entries.iter().find(|e| is_file(e) && e.file_name().to_string_lossy().eq_ignore_ascii_case("manifest.dsx")) {
            return self.install_dim(dir, &m.path(), label, staged);
        }
        if entries.iter().any(|e| is_dir(e) && LIBRARY_MARKERS.contains(&e.file_name().to_string_lossy().to_lowercase().as_str())) {
            return self.install_loose(dir, label, staged);
        }
        for e in &entries {
            let name = e.file_name().to_string_lossy().into_owned();
            let child = format!("{label}/{name}");
            if is_dir(e) {
                self.scan(&e.path(), &child, staged)?;
            } else if is_file(e) && is_archive(&name) {
                self.install_archive(&e.path(), &child);
                // free the space now rather than when the parent folder goes
                if staged {
                    let _ = fs::remove_file(e.path());
                }
            } else if is_file(e) {
                self.summary.skipped.push(child);
            }
        }
        Ok(())
    }

    fn install_dim(&mut self, dir: &Path, manifest: &Path, label: &str, staged: bool) -> Result<(), String> {
        let text = decode_text(&fs::read(manifest).map_err(|e| e.to_string())?);
        let base = label.rsplit('/').next().unwrap_or(label);
        let supplement = fs::read_dir(dir)
            .ok()
            .and_then(|rd| rd.filter_map(Result::ok).find(|e| e.file_name().to_string_lossy().eq_ignore_ascii_case("supplement.dsx")))
            .and_then(|e| fs::read(e.path()).ok())
            .map(|b| decode_text(&b));
        let name = supplement
            .as_deref()
            .and_then(|s| elements(s, "ProductName").into_iter().next())
            .and_then(|mut a| a.remove("VALUE"))
            .unwrap_or_else(|| pretty_name(strip_ext(base)));

        let mut files = Vec::new();
        let mut ignored = BTreeSet::new();
        let mut missing = 0;
        for a in elements(&text, "File") {
            let Some(value) = a.get("VALUE") else { continue };
            let target = a.get("TARGET").map_or("Content", String::as_str);
            let action = a.get("ACTION").map_or("Install", String::as_str);
            if !target.eq_ignore_ascii_case("content") || !action.eq_ignore_ascii_case("install") {
                ignored.insert(format!("{target}/{action}"));
                continue;
            }
            let value = value.replace('\\', "/");
            // entries look like "Content/data/DAZ 3D/..."; the library root is the Content folder
            let rel = value.get(..8).filter(|p| p.eq_ignore_ascii_case("content/")).map(|_| &value[8..]);
            let (Some(rel), Some(src)) = (rel.and_then(safe_rel), safe_rel(&value)) else {
                self.summary.warnings.push(format!("{name}: skipped unexpected manifest path {value}"));
                continue;
            };
            let src = dir.join(src);
            // symlink_metadata so a link in the archive is never followed out of the package
            if !fs::symlink_metadata(&src).is_ok_and(|m| m.is_file()) {
                missing += 1;
                continue;
            }
            files.push((src, rel));
        }
        if !ignored.is_empty() {
            self.summary.warnings.push(format!("{name}: ignored manifest entries for {}", ignored.into_iter().collect::<Vec<_>>().join(", ")));
        }
        if missing > 0 {
            self.summary.warnings.push(format!("{name}: {missing} files listed in the manifest are missing from the package"));
        }
        let id = elements(&text, "GlobalID").into_iter().next().and_then(|mut a| a.remove("VALUE")).unwrap_or_else(|| format!("dim-{}", hash(label)));
        let sku = base
            .get(..2)
            .filter(|p| p.eq_ignore_ascii_case("im"))
            .map(|_| base[2..].chars().take_while(char::is_ascii_digit).collect::<String>())
            .filter(|d| !d.is_empty() && base[2 + d.len()..].starts_with('-'))
            .map(|d| d.trim_start_matches('0').to_string());
        let pkg = Package { id, name, sku, source: label.to_string(), kind: "dim".into(), installed_at: String::new(), files: Vec::new() };
        self.commit(pkg, files, staged)
    }

    fn install_loose(&mut self, root: &Path, label: &str, staged: bool) -> Result<(), String> {
        let mut files = Vec::new();
        // links aren't followed, and aren't files: nothing in the package points outside it
        for e in walkdir::WalkDir::new(root).into_iter().filter_map(Result::ok).filter(|e| e.file_type().is_file()) {
            let p = e.path();
            let Some(rel) = p.strip_prefix(root).ok().map(|r| r.to_string_lossy().replace('\\', "/")) else { continue };
            // files sitting at the library root are readmes and promo images, not content
            if rel.contains('/') {
                files.push((p.to_path_buf(), rel));
            } else {
                self.summary.skipped.push(format!("{label}/{rel}"));
            }
        }
        // name it after the innermost archive, not a wrapper folder like "My Library"
        let parts: Vec<&str> = label.split('/').collect();
        let name = strip_ext(parts.iter().rev().find(|p| is_archive(p)).unwrap_or(&parts[0])).trim().to_string();
        let pkg = Package { id: format!("loose-{}", hash(label)), name, sku: None, source: label.to_string(), kind: "loose".into(), installed_at: String::new(), files: Vec::new() };
        self.commit(pkg, files, staged)
    }

    /// Copies or moves `files` (source, library-relative path) into the library and records the package.
    fn commit(&mut self, mut pkg: Package, files: Vec<(PathBuf, String)>, staged: bool) -> Result<(), String> {
        let existing = self.records.iter().find(|r| r.id == pkg.id).cloned();
        if existing.is_some() && !self.opts.force {
            self.summary.already_installed.push(pkg.name);
            return Ok(());
        }
        if self.opts.dry_run {
            (self.report)(&format!("Would install {} ({} files)", pkg.name, files.len()));
            self.summary.installed.push(Installed { id: pkg.id, name: pkg.name, files: files.len() });
            return Ok(());
        }
        if let Some(old) = existing {
            remove_package(self.store, &self.records, &old)?;
            self.records.retain(|r| r.id != old.id);
        }
        let library = self.store.library();
        // a failure from here to the record leaves the library as it was: files without a record
        // are ones Uninstall cannot find
        let mut placement = Placement::new(&library);
        for (src, rel) in files {
            if let Err(e) = placement.place(&src, &rel, staged) {
                placement.undo();
                return Err(format!("{rel}: {e}"));
            }
            pkg.files.push(rel);
        }
        pkg.installed_at = iso_now();
        if let Err(e) = write_record(self.store, &pkg) {
            placement.undo();
            return Err(e);
        }
        (self.report)(&format!("Installed {} ({} files)", pkg.name, pkg.files.len()));
        self.summary.installed.push(Installed { id: pkg.id.clone(), name: pkg.name.clone(), files: pkg.files.len() });
        self.records.push(pkg);
        Ok(())
    }
}

fn write_record(store: &Store, pkg: &Package) -> Result<(), String> {
    fs::create_dir_all(store.records_dir()).map_err(|e| e.to_string())?;
    let json = serde_json::to_vec_pretty(pkg).map_err(|e| e.to_string())?;
    fs::write(store.record_file(&pkg.id), json).map_err(|e| e.to_string())
}

/// Deletes a package's files, keeping any that another installed package also lists.
fn remove_package(store: &Store, records: &[Package], pkg: &Package) -> Result<(), String> {
    let library = store.library();
    let others: HashSet<String> = records.iter().filter(|r| r.id != pkg.id).flat_map(|r| r.files.iter().map(|f| f.to_lowercase())).collect();
    let mut dirs = BTreeSet::new();
    for rel in &pkg.files {
        let Some(rel) = safe_rel(rel) else { continue };
        if others.contains(&rel.to_lowercase()) {
            continue;
        }
        let path = library.join(&rel);
        match fs::remove_file(&path) {
            Ok(()) => {}
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => {}
            Err(e) => return Err(format!("{rel}: {e}")),
        }
        let mut d = path.parent();
        while let Some(dir) = d.filter(|d| d.starts_with(&library) && *d != library) {
            dirs.insert(dir.to_path_buf());
            d = dir.parent();
        }
    }
    prune_empty(&dirs.into_iter().collect::<Vec<_>>());
    let _ = fs::remove_file(store.record_file(&pkg.id));
    Ok(())
}

// ---------------------------------------------------------------------------------------------
// dependency check

/// Library files that the package's `.duf` files reference but no content folder in `dirs`
/// has, e.g. the base figure from a Starter Essentials pack. Sorted, library-relative.
pub fn missing_dependencies(pkg: &Package, library: &Path, dirs: &[PathBuf]) -> Vec<String> {
    let refs = package_references(pkg, library);
    let own: HashSet<String> = pkg.files.iter().map(|f| f.to_lowercase()).collect();
    refs.par_iter()
        .cloned()
        .filter(|r| !own.contains(&r.to_lowercase()))
        .filter(|r| safe_rel(r).is_some_and(|r| !dirs.iter().any(|d| d.join(&r).is_file())))
        .collect()
}

fn refs_cache() -> &'static RefCache {
    static REFS: OnceLock<RefCache> = OnceLock::new();
    REFS.get_or_init(RefCache::default)
}

/// What the package's `.duf` files refer to, read once per package and kept (refcache.rs): the
/// check runs for every package after each install and uninstall, and reading is what it costs.
/// A package installed again has a new `installed_at`, so its files are read again; another
/// library folder is another key.
fn package_references(pkg: &Package, library: &Path) -> Arc<BTreeSet<String>> {
    refs_cache().get_or_compute(&pkg.id, &format!("{}|{}|{}", library.display(), pkg.installed_at, pkg.files.len()), || {
        // every .duf is read and most are gunzipped: spread over the cores
        pkg.files
            .par_iter()
            .filter(|f| f.to_lowercase().ends_with(".duf"))
            .map(|rel| duf_references(&library.join(rel)))
            .reduce(BTreeSet::new, |mut a, b| {
                a.extend(b);
                a
            })
    })
}

/// Drops what was kept for packages that are no longer installed.
pub fn forget_uninstalled(installed: &[Package]) {
    let ids: HashSet<String> = installed.iter().map(|p| p.id.clone()).collect();
    refs_cache().retain(&ids);
}

/// The library files a .duf (gzipped or not) refers to, as library paths; none when it can't be read.
fn duf_references(path: &Path) -> BTreeSet<String> {
    let mut refs = BTreeSet::new();
    let Ok(bytes) = fs::read(path) else { return refs };
    let text = if bytes.starts_with(&[0x1f, 0x8b]) {
        let mut out = Vec::new();
        if flate2::read::GzDecoder::new(bytes.as_slice()).read_to_end(&mut out).is_err() {
            return refs;
        }
        String::from_utf8_lossy(&out).into_owned()
    } else {
        String::from_utf8_lossy(&bytes).into_owned()
    };
    // asset URIs look like "/data/DAZ%203D/Genesis%208/Female/Genesis8Female.dsf#Genesis8Female"
    for (i, _) in text.match_indices("\"/data/") {
        let rest = &text[i + 2..];
        let end = rest.find(['"', '#', '?']).unwrap_or(rest.len());
        refs.insert(percent_encoding::percent_decode_str(&rest[..end]).decode_utf8_lossy().into_owned());
    }
    refs
}

// ---------------------------------------------------------------------------------------------
// extraction

enum Extractor {
    Bsdtar(PathBuf),
    SevenZip(PathBuf),
}

fn command(program: &Path) -> Command {
    let mut cmd = Command::new(program);
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        const CREATE_NO_WINDOW: u32 = 0x0800_0000;
        cmd.creation_flags(CREATE_NO_WINDOW);
    }
    cmd
}

fn extractor() -> Option<&'static Extractor> {
    static FOUND: OnceLock<Option<Extractor>> = OnceLock::new();
    FOUND
        .get_or_init(|| {
            let mut tars = Vec::new();
            if cfg!(windows) {
                let sys = std::env::var_os("SystemRoot").map_or_else(|| PathBuf::from(r"C:\Windows"), PathBuf::from);
                tars.push(sys.join("System32").join("tar.exe"));
            }
            tars.extend([PathBuf::from("bsdtar"), PathBuf::from("tar")]);
            for t in tars {
                // GNU tar can't read zip or rar; only libarchive's bsdtar will do
                let ok = command(&t).arg("--version").output().is_ok_and(|o| {
                    let v = String::from_utf8_lossy(&o.stdout);
                    o.status.success() && (v.contains("bsdtar") || v.contains("libarchive"))
                });
                if ok {
                    return Some(Extractor::Bsdtar(t));
                }
            }
            for z in ["7z", "7za", r"C:\Program Files\7-Zip\7z.exe"] {
                if command(Path::new(z)).arg("i").output().is_ok_and(|o| o.status.success()) {
                    return Some(Extractor::SevenZip(z.into()));
                }
            }
            None
        })
        .as_ref()
}

fn extract(archive: &Path, dest: &Path) -> Result<(), String> {
    let mut cmd = match extractor() {
        Some(Extractor::Bsdtar(t)) => {
            let mut c = command(t);
            c.arg("-xf").arg(archive).arg("-C").arg(dest);
            c
        }
        Some(Extractor::SevenZip(z)) => {
            let mut c = command(z);
            c.arg("x").arg(archive).arg(format!("-o{}", dest.display())).args(["-y", "-bso0", "-bsp0"]);
            c
        }
        None => return Err("no archive extractor found: install 7-Zip".into()),
    };
    let out = cmd.output().map_err(|e| e.to_string())?;
    if out.status.success() {
        return Ok(());
    }
    let msg = String::from_utf8_lossy(if out.stderr.is_empty() { &out.stdout } else { &out.stderr }).trim().to_string();
    Err(if msg.is_empty() { "extraction failed".into() } else { msg })
}

pub fn is_archive(name: &str) -> bool {
    let lower = name.to_lowercase();
    // later volumes of a split rar are read through the first one
    if let Some(stem) = lower.strip_suffix(".rar") {
        if let Some((_, n)) = stem.rsplit_once(".part") {
            if n.parse::<u32>().is_ok_and(|n| n > 1) {
                return false;
            }
        }
    }
    Path::new(&lower).extension().and_then(|x| x.to_str()).is_some_and(|x| ARCHIVE_EXT.contains(&x))
}

// ---------------------------------------------------------------------------------------------
// helpers

/// `rel` with forward slashes if it stays inside whatever it is joined to, else None.
fn safe_rel(rel: &str) -> Option<String> {
    let mut parts = Vec::new();
    for c in Path::new(rel).components() {
        match c {
            Component::Normal(s) => parts.push(s.to_string_lossy().into_owned()),
            Component::CurDir => {}
            _ => return None,
        }
    }
    (!parts.is_empty()).then(|| parts.join("/"))
}

fn file_name(p: &Path) -> String {
    p.file_name().map_or_else(|| p.display().to_string(), |n| n.to_string_lossy().into_owned())
}

fn strip_ext(name: &str) -> &str {
    name.rsplit_once('.').filter(|(_, x)| !x.is_empty() && !x.contains(' ')).map_or(name, |(s, _)| s)
}

/// A readable product name from a store file name, for packages without a Supplement.dsx:
/// "IM00015429-02_SantaBabyPoserCF" -> "Santa Baby Poser CF".
fn pretty_name(stem: &str) -> String {
    let s = match stem.split_once('_') {
        Some((pre, rest)) if pre.len() > 2 && pre[..2].eq_ignore_ascii_case("im") && pre[2..].chars().all(|c| c.is_ascii_digit() || c == '-') => rest,
        _ => stem,
    };
    let chars: Vec<char> = s.chars().collect();
    let mut out = String::new();
    for (i, &c) in chars.iter().enumerate() {
        if c == '_' {
            out.push(' ');
            continue;
        }
        if let Some(&p) = i.checked_sub(1).and_then(|j| chars.get(j)) {
            let next_lower = chars.get(i + 1).is_some_and(|n| n.is_lowercase());
            // word starts: "aB", "8B", the "Pa" in "CFPack", and "s8" in "Genesis8"
            let starts_word = (c.is_uppercase() && (p.is_lowercase() || p.is_ascii_digit() || (p.is_uppercase() && next_lower))) || (c.is_ascii_digit() && p.is_lowercase());
            if starts_word && !out.ends_with(' ') {
                out.push(' ');
            }
        }
        out.push(c);
    }
    out.split_whitespace().collect::<Vec<_>>().join(" ")
}

/// FNV-1a: stable across builds, unlike `DefaultHasher`, so ids survive upgrades.
fn hash(s: &str) -> String {
    let h = s.bytes().fold(0xcbf2_9ce4_8422_2325u64, |h, b| (h ^ u64::from(b)).wrapping_mul(0x100_0000_01b3));
    format!("{h:016x}")
}

fn decode_text(bytes: &[u8]) -> String {
    if let Some(rest) = bytes.strip_prefix(&[0xff, 0xfe]) {
        let units: Vec<u16> = rest.chunks_exact(2).map(|c| u16::from_le_bytes([c[0], c[1]])).collect();
        return String::from_utf16_lossy(&units);
    }
    String::from_utf8_lossy(bytes.strip_prefix(&[0xef, 0xbb, 0xbf]).unwrap_or(bytes)).into_owned()
}

/// The attributes of every `<name ...>` element in `xml` (name in any case), keys uppercased and
/// values unescaped. quick-xml reads comments, CDATA and a `>` inside a quoted value as XML has
/// them, so none of those is taken for an element. A malformed manifest gives the elements before
/// the fault; a value with an entity XML doesn't define is kept as written.
fn elements(xml: &str, name: &str) -> Vec<HashMap<String, String>> {
    use quick_xml::events::Event;
    let mut reader = quick_xml::Reader::from_str(xml);
    reader.config_mut().check_end_names = false;
    let mut out = Vec::new();
    loop {
        match reader.read_event() {
            Ok(Event::Start(e) | Event::Empty(e)) if e.name().as_ref().eq_ignore_ascii_case(name) => {
                let mut attrs = e.attributes();
                let attrs = attrs.with_checks(false).filter_map(Result::ok).map(|a| {
                    let key = a.key.as_ref().to_ascii_uppercase();
                    let value = a.normalized_value(quick_xml::XmlVersion::Implicit1_0).map_or_else(|_| a.value.to_string(), |v| v.into_owned());
                    (key, value)
                });
                out.push(attrs.collect());
            }
            Ok(Event::Eof) | Err(_) => break,
            _ => {}
        }
    }
    out
}

/// Current UTC time as ISO 8601, without pulling in a date crate.
fn iso_now() -> String {
    let secs = SystemTime::now().duration_since(UNIX_EPOCH).map_or(0, |d| d.as_secs());
    let (days, rem) = ((secs / 86_400) as i64, secs % 86_400);
    // civil-from-days, Howard Hinnant
    let z = days + 719_468;
    let era = z.div_euclid(146_097);
    let doe = z.rem_euclid(146_097);
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = doy - (153 * mp + 2) / 5 + 1;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    let y = yoe + era * 400 + i64::from(m <= 2);
    format!("{y:04}-{m:02}-{d:02}T{:02}:{:02}:{:02}Z", rem / 3600, rem / 60 % 60, rem % 60)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn zip_with(dir: &Path, name: &str, files: &[(&str, &str)]) -> PathBuf {
        let src = dir.join(format!("{name}-src"));
        for (rel, body) in files {
            let p = src.join(rel);
            fs::create_dir_all(p.parent().unwrap()).unwrap();
            fs::write(p, body).unwrap();
        }
        let zip = dir.join(format!("{name}.zip"));
        let Some(Extractor::Bsdtar(tar)) = extractor() else { panic!("tests need bsdtar") };
        let ok = command(tar).current_dir(&src).args(["-a", "-cf"]).arg(&zip).arg(".").status().unwrap().success();
        assert!(ok);
        zip
    }

    #[test]
    fn parses_manifest_bits() {
        let xml = r#"<DAZInstallManifest><GlobalID VALUE="abc"/><File TARGET="Content" ACTION="Install" VALUE="Content/People/A &amp; B/x.duf"/><Filex VALUE="no"/></DAZInstallManifest>"#;
        let files = elements(xml, "File");
        assert_eq!(files.len(), 1);
        assert_eq!(files[0]["VALUE"], "Content/People/A & B/x.duf");
        assert_eq!(elements(xml, "globalid")[0]["VALUE"], "abc");
        // what the old hand-written parser got wrong: a `>` in a value, single quotes, a commented-out
        // or CDATA entry; character references; an undefined entity kept as written
        let xml = r#"<DAZInstallManifest>
            <!-- <File TARGET="Content" ACTION="Install" VALUE="Content/commented.duf"/> -->
            <File TARGET='Content' ACTION="Install" VALUE="Content/People/a>b/x.duf"/>
            <![CDATA[<File VALUE="Content/cdata.duf"/>]]>
            <file value="Content/&#65;&#x42;.duf"/>
            <File VALUE="Content/&bogus; c.duf"/>
        </DAZInstallManifest>"#;
        let files = elements(xml, "File");
        let values: Vec<(Option<&str>, &str)> = files.iter().map(|a| (a.get("TARGET").map(String::as_str), a["VALUE"].as_str())).collect();
        assert_eq!(values, vec![(Some("Content"), "Content/People/a>b/x.duf"), (None, "Content/AB.duf"), (None, "Content/&bogus; c.duf")]);
        assert_eq!(safe_rel("Content/../../x"), None);
        assert_eq!(safe_rel("./a/b").as_deref(), Some("a/b"));
        assert!(is_archive("X .rar") && is_archive("a.part1.rar") && !is_archive("a.part2.rar") && !is_archive("a.jpg"));
        assert_eq!(iso_now().len(), 20);
        assert_eq!(pretty_name("IM00015429-01_SantaBaby"), "Santa Baby");
        assert_eq!(pretty_name("IM00015429-02_SantaBabyPoserCF"), "Santa Baby Poser CF");
        assert_eq!(pretty_name("IM00042071-01_Genesis8FemaleStarterEssentials"), "Genesis 8 Female Starter Essentials");
        assert_eq!(pretty_name("Plain name"), "Plain name");
    }

    /// A plain library folder: files under it install, a readme at its root doesn't, nor does a
    /// link; and the files its .duf files refer to (plain or gzipped) that nothing provides are
    /// reported, the package's own aside, in order.
    #[test]
    fn installs_loose_folder_and_finds_its_dependencies() {
        use std::io::Write;
        let dir = std::env::temp_dir().join("fv installer loose test");
        let _ = fs::remove_dir_all(&dir);
        let src = dir.join("My Hair");
        fs::create_dir_all(src.join("People/Genesis 9/Hair/Buns")).unwrap();
        fs::create_dir_all(src.join("data/Vendor/Buns")).unwrap();
        fs::write(src.join("ReadMe.txt"), "hi").unwrap();
        fs::write(src.join("data/Vendor/Buns/Buns.dsf"), "{}").unwrap();
        fs::write(src.join("People/Genesis 9/Hair/Buns/Buns.duf"), r#"{"a":"/data/Vendor/Buns/Buns.dsf#x","b":"/data/DAZ%203D/Genesis%209/Base/Genesis9.dsf#g"}"#).unwrap();
        let mut gz = flate2::write::GzEncoder::new(Vec::new(), flate2::Compression::default());
        gz.write_all(br#"{"m":"/data/Vendor/Shared/Morph.dsf?value","n":"/data/DAZ%203D/Genesis%209/Base/Genesis9.dsf"}"#).unwrap();
        fs::write(src.join("People/Genesis 9/Hair/Buns/Buns Color.duf"), gz.finish().unwrap()).unwrap();
        #[cfg(unix)]
        std::os::unix::fs::symlink(&dir, src.join("People/escape")).unwrap();

        let store = Store::new(dir.join("assets"));
        let s = store.install(std::slice::from_ref(&src), Options::default(), &mut |_| {});
        assert_eq!(s.installed.len(), 1, "{s:?}");
        assert_eq!(s.skipped, vec!["My Hair/ReadMe.txt".to_string()]);
        let pkgs = store.list();
        let mut files = pkgs[0].files.clone();
        files.sort();
        assert_eq!(files, vec!["People/Genesis 9/Hair/Buns/Buns Color.duf", "People/Genesis 9/Hair/Buns/Buns.duf", "data/Vendor/Buns/Buns.dsf"]);
        assert_eq!(
            missing_dependencies(&pkgs[0], &store.library(), &[store.library()]),
            vec!["data/DAZ 3D/Genesis 9/Base/Genesis9.dsf".to_string(), "data/Vendor/Shared/Morph.dsf".to_string()]
        );
        // with no content folders at all, what the package itself installs still doesn't count
        assert_eq!(missing_dependencies(&pkgs[0], &store.library(), &[]).len(), 2);
        // what the files refer to is kept: with one gone from disk the answer stands, and only the
        // folders are looked at again
        fs::remove_file(store.library().join("People/Genesis 9/Hair/Buns/Buns Color.duf")).unwrap();
        assert_eq!(missing_dependencies(&pkgs[0], &store.library(), &[]).len(), 2);
        let genesis = store.library().join("data/DAZ 3D/Genesis 9/Base");
        fs::create_dir_all(&genesis).unwrap();
        fs::write(genesis.join("Genesis9.dsf"), "{}").unwrap();
        assert_eq!(missing_dependencies(&pkgs[0], &store.library(), &[store.library()]), vec!["data/Vendor/Shared/Morph.dsf".to_string()]);
    }

    /// An install that cannot write its record leaves nothing behind: files without a record are
    /// ones Uninstall cannot find.
    #[test]
    fn a_failed_install_leaves_no_files_behind() {
        let dir = std::env::temp_dir().join("fv installer rollback test");
        let _ = fs::remove_dir_all(&dir);
        let src = dir.join("My Hair");
        fs::create_dir_all(src.join("People/Genesis 9/Hair")).unwrap();
        fs::write(src.join("People/Genesis 9/Hair/Buns.duf"), "{}").unwrap();
        fs::create_dir_all(src.join("data/Vendor")).unwrap();
        fs::write(src.join("data/Vendor/Buns.dsf"), "{}").unwrap();

        let store = Store::new(dir.join("assets"));
        // a file where the records folder belongs: the record cannot be written
        fs::create_dir_all(dir.join("assets")).unwrap();
        fs::write(dir.join("assets/.installer"), "in the way").unwrap();
        let s = store.install(std::slice::from_ref(&src), Options::default(), &mut |_| {});
        assert!(s.installed.is_empty(), "{s:?}");
        assert_eq!(s.failed.len(), 1, "{s:?}");
        let left: Vec<_> = walkdir::WalkDir::new(store.library()).into_iter().filter_map(Result::ok).filter(|e| e.file_type().is_file()).collect();
        assert!(left.is_empty(), "files left behind: {left:?}");
        assert!(!store.library().join("People").exists() && !store.library().join("data").exists());
    }

    #[test]
    fn installs_nested_dim_and_uninstalls() {
        let dir = std::env::temp_dir().join("fv installer test");
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let manifest = r#"<DAZInstallManifest VERSION="0.1"><GlobalID VALUE="g1"/>
 <File TARGET="Content" ACTION="Install" VALUE="Content/People/Fig/Thing.duf"/>
 <File TARGET="Content" ACTION="Install" VALUE="Content/../../evil.txt"/>
 <File TARGET="Application" ACTION="Install" VALUE="plugin.dll"/></DAZInstallManifest>"#;
        let duf = r#"{"url":"/data/DAZ%203D/Base/Base.dsf#Base"}"#;
        let inner = zip_with(&dir, "IM00012345-01_Thing", &[("Manifest.dsx", manifest), ("Supplement.dsx", r#"<ProductSupplement><ProductName VALUE="Thing &amp; Co"/></ProductSupplement>"#), ("Content/People/Fig/Thing.duf", duf), ("evil.txt", "x")]);
        let bundle_src = dir.join("bundle");
        fs::create_dir_all(&bundle_src).unwrap();
        fs::copy(&inner, bundle_src.join("IM00012345-01_Thing.zip")).unwrap();
        fs::write(bundle_src.join("promo.jpg"), "").unwrap();

        let store = Store::new(dir.join("assets"));
        let mut lines = Vec::new();
        let s = store.install(std::slice::from_ref(&bundle_src), Options::default(), &mut |l| lines.push(l.to_string()));
        assert_eq!(s.installed.len(), 1, "{s:?}");
        assert_eq!(s.installed[0].name, "Thing & Co");
        assert_eq!(s.skipped, vec!["bundle/promo.jpg".to_string()]);
        assert_eq!(s.warnings.len(), 2, "{:?}", s.warnings);
        assert!(store.library().join("People/Fig/Thing.duf").is_file());
        assert!(!dir.join("evil.txt").exists() && !dir.join("assets/evil.txt").exists());
        // folder inputs are copied, never moved
        assert!(bundle_src.join("IM00012345-01_Thing.zip").is_file());

        let pkgs = store.list();
        assert_eq!(pkgs[0].sku.as_deref(), Some("12345"));
        assert_eq!(missing_dependencies(&pkgs[0], &store.library(), &[store.library()]), vec!["data/DAZ 3D/Base/Base.dsf".to_string()]);

        let again = store.install(&[bundle_src], Options::default(), &mut |_| {});
        assert_eq!(again.already_installed, vec!["Thing & Co".to_string()]);

        store.uninstall("12345").unwrap();
        assert!(store.list().is_empty());
        assert!(!store.library().join("People").exists());
    }
}
