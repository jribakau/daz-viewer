//! DAZ content installer. Unpacks product archives into `<assets>/daz`, a content library the
//! viewer loads from. Handles what store downloads and bundles look like: archives nested in
//! archives (.rar, .zip, .7z), DAZ Install Manager packages (`Content/` plus `Manifest.dsx`),
//! and loose library folders (`data/`, `People/`, `Runtime/` ...). UV template zips, promo
//! images and readmes are skipped.
//!
//! Every installed package gets a record in `<assets>/.installer/packages/` listing its files,
//! so uninstalling removes exactly those (unless another package also installed them).
//! Extraction runs bsdtar (Windows ships it as `System32\tar.exe`) or 7-Zip.

use crate::compress::{self, Compacted};
use crate::placement::{prune_empty, Placement};
use crate::refcache::RefCache;
use crate::skyrim;
use rayon::prelude::*;
use serde::{Deserialize, Serialize};
use std::collections::{BTreeSet, HashMap, HashSet};
use std::fs;
use std::io::Read;
use std::path::{Component, Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, OnceLock};
use std::time::{Duration, SystemTime, UNIX_EPOCH};

const ARCHIVE_EXT: &[&str] = &["zip", "rar", "7z", "tar", "tgz", "gz", "bz2", "xz"];
/// Top-level folders that mark the root of a DAZ library. Any one of these is enough.
const LIBRARY_MARKERS: &[&str] = &["data", "runtime", "people"];
/// Free space an archive needs to be unpacked, as a multiple of its size: nested archives stage
/// beside what they unpack, two to three times a bundle.
const STAGING_FACTOR: u64 = 3;
/// What a cancelled extraction or install fails with.
pub(crate) const CANCELLED: &str = "cancelled";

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
    /// Bytes its files take on disk, as placed or last compacted. 0 for a record from before this was kept.
    #[serde(default)]
    pub bytes: u64,
}

#[derive(Clone, Copy, Default)]
pub struct Options {
    /// Reinstall packages that are already installed.
    pub force: bool,
    /// Extract and report, but leave the library untouched.
    pub dry_run: bool,
    /// Gzip plain `.dsf`/`.duf` files as they are placed (compress.rs).
    pub compress: bool,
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
    /// The inputs those were found in, for a reinstall with `force`.
    pub already_installed_paths: Vec<String>,
    /// Packages installed over another version of themselves (a different set of files).
    pub updated: Vec<String>,
    pub warnings: Vec<String>,
    pub failed: Vec<String>,
    /// The install was stopped (`Store::install_cancellable`): what was placed before stays.
    pub cancelled: bool,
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

    pub fn records_dir(&self) -> PathBuf {
        self.root.join(".installer").join("packages")
    }

    /// What the user changed about where library items go (moved, attached, hidden, favourite).
    /// User data, so it sits with the package records rather than in the cache.
    pub fn overrides_file(&self) -> PathBuf {
        self.root.join(".installer").join("library-overrides.json")
    }

    /// This process's: two apps installing at once (a parallel session's, a test exe's) would each
    /// empty the other's at their start and end.
    fn staging_dir(&self) -> PathBuf {
        self.root.join(".installer").join("staging").join(std::process::id().to_string())
    }

    /// Staging folders a process left behind when it stopped mid-install, a day old: by then no
    /// install is still extracting there.
    fn sweep_staging(&self) {
        let Ok(entries) = fs::read_dir(self.root.join(".installer").join("staging")) else { return };
        let old = |e: &fs::DirEntry| e.metadata().and_then(|m| m.modified()).is_ok_and(|t| t.elapsed().is_ok_and(|age| age > Duration::from_secs(24 * 3600)));
        for e in entries.filter_map(Result::ok).filter(old) {
            let _ = if e.path().is_dir() { fs::remove_dir_all(e.path()) } else { fs::remove_file(e.path()) };
        }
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

    /// Installs every archive or folder in `inputs`. `report` receives one line per step. An
    /// archive whose package is already installed is told apart from its listing and left
    /// unextracted, unless `force` reinstalls it or it holds another version (other files).
    pub fn install(&self, inputs: &[PathBuf], opts: Options, report: &mut dyn FnMut(&str)) -> Summary {
        self.install_cancellable(inputs, opts, &AtomicBool::new(false), report)
    }

    /// `install`, stopping soon after `cancel` is set: a running extraction is killed and no
    /// further package starts. A package being placed is finished or rolled back, never half placed.
    pub fn install_cancellable(&self, inputs: &[PathBuf], opts: Options, cancel: &AtomicBool, report: &mut dyn FnMut(&str)) -> Summary {
        let mut run = Run {
            store: self,
            opts,
            records: self.list(),
            summary: Summary::default(),
            report,
            cancel,
            staging_count: 0,
            promo: None,
            promo_used: false,
            prefix: String::new(),
            input: PathBuf::new(),
        };
        let _ = fs::remove_dir_all(self.staging_dir());
        self.sweep_staging();
        // the archives' sizes, for "1.2 of 4.5 GB" in each step (a folder's size isn't walked for this)
        let size_of = |p: &PathBuf| if p.is_file() { fs::metadata(p).map_or(0, |m| m.len()) } else { 0 };
        let total: u64 = inputs.iter().map(size_of).sum();
        let mut done = 0u64;
        for (i, input) in inputs.iter().enumerate() {
            if run.cancelled() {
                break;
            }
            let label = file_name(input);
            let bytes = if total > 0 { format!(" ({} of {})", human_bytes(done), human_bytes(total)) } else { String::new() };
            run.prefix = if inputs.len() > 1 { format!("{} of {}{bytes}: ", i + 1, inputs.len()) } else { String::new() };
            run.input = input.clone();
            if input.is_dir() {
                (run.report)(&format!("{}Scanning {label}", run.prefix));
                if let Err(e) = run.scan(input, &label, false) {
                    run.fail(&label, e);
                }
            } else if input.is_file() && is_archive(&label) {
                if !opts.force {
                    if let Some(existing) = peek(input, &label, Some(cancel)).and_then(|p| p.installed(&run.records).filter(|r| !p.updates(r))) {
                        (run.report)(&format!("{}Already installed: {} (skipped)", run.prefix, existing.name));
                        run.summary.already_installed.push(existing.name.clone());
                        run.summary.already_installed_paths.push(input.to_string_lossy().into_owned());
                        done += size_of(input);
                        continue;
                    }
                }
                run.install_archive(input, &label);
            } else if input.exists() {
                run.summary.failed.push(format!("{label}: not an archive or folder"));
            } else {
                run.summary.failed.push(format!("{}: not found", input.display()));
            }
            done += size_of(input);
        }
        if run.cancelled() {
            run.summary.cancelled = true;
            (run.report)("Cancelled");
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

    /// Makes the installed packages smaller where nothing that reads them can tell: gzips their
    /// plain `.dsf`/`.duf` files in place and, with `link`, makes byte-identical files of 100 KB or
    /// more hard links to one copy (compress.rs). Only files the records list are touched. Each
    /// record's `bytes` is brought up to date. `report` receives one line per step.
    pub fn compact(&self, link: bool, report: &mut dyn FnMut(&str)) -> Compacted {
        let library = self.library();
        let records = self.list();
        let mut seen = HashSet::new();
        let paths: Vec<PathBuf> = records
            .iter()
            .flat_map(|r| r.files.iter())
            .filter_map(|rel| safe_rel(rel))
            .filter(|rel| seen.insert(rel.to_lowercase()))
            .map(|rel| library.join(rel))
            .collect();
        let mut last = 0;
        let mut out = compress::compress_all(&paths, &mut |done, total| {
            if done == total || done - last >= 1024 {
                last = done;
                report(&format!("Compressed {done} of {total} geometry and preset files"));
            }
        });
        if link {
            report("Looking for duplicate files");
            compress::link_duplicates(&paths, 100 * 1024, &mut out, &mut |_, _| {});
            report(&format!("Linked {} duplicate copies", out.linked));
        }
        // what each package takes now; a hard link counts for every package that lists it
        let mut sizes: HashMap<String, u64> = HashMap::new();
        for p in &paths {
            if let Ok(m) = fs::metadata(p) {
                sizes.insert(p.to_string_lossy().to_lowercase(), m.len());
            }
        }
        for mut r in records {
            let bytes = r.files.iter().filter_map(|rel| safe_rel(rel)).map(|rel| sizes.get(&library.join(rel).to_string_lossy().to_lowercase()).copied().unwrap_or(0)).sum();
            if bytes != r.bytes {
                r.bytes = bytes;
                if let Err(e) = write_record(self, &r) {
                    out.skipped.push(format!("{}: {e}", r.name));
                }
            }
        }
        report(&format!("Saved {} MB", (out.before.saturating_sub(out.after) + out.linked_bytes) / 1_000_000));
        out
    }
}

struct Run<'a> {
    store: &'a Store,
    opts: Options,
    records: Vec<Package>,
    summary: Summary,
    report: &'a mut dyn FnMut(&str),
    cancel: &'a AtomicBool,
    staging_count: usize,
    /// A picture beside the archives being installed (a download's promo image): the product
    /// image of the packages found here that ship none of their own.
    promo: Option<PathBuf>,
    /// The promo was given to a package, so it isn't reported as skipped.
    promo_used: bool,
    /// "2 of 5: " while several inputs install, before each progress line.
    prefix: String,
    /// The input being installed, which a reinstall would be given again.
    input: PathBuf,
}

impl Run<'_> {
    fn cancelled(&self) -> bool {
        self.cancel.load(Ordering::Relaxed)
    }

    /// A step that failed; one stopped by Cancel is not a failure of its own.
    fn fail(&mut self, label: &str, e: String) {
        if e != CANCELLED {
            self.summary.failed.push(format!("{label}: {e}"));
        }
    }

    /// Extracts an archive into a fresh staging folder, then scans it.
    fn install_archive(&mut self, archive: &Path, label: &str) {
        if self.cancelled() {
            return;
        }
        let size = fs::metadata(archive).map_or(0, |m| m.len());
        (self.report)(&format!("{}Extracting {} ({})", self.prefix, file_name(archive), human_bytes(size)));
        // numbered folders: archive names often end in spaces or dots, which Windows can't create
        self.staging_count += 1;
        let dir = self.store.staging_dir().join(self.staging_count.to_string());
        let result = fs::create_dir_all(&dir)
            .map_err(|e| e.to_string())
            .and_then(|_| room_for(size, free_bytes(&dir), &file_name(archive)))
            .and_then(|_| extract_some(archive, &dir, None, Some(self.cancel)))
            .and_then(|_| self.scan(&dir, label, true));
        if let Err(e) = result {
            self.fail(label, e);
        }
        let _ = fs::remove_dir_all(&dir);
    }

    /// Works out what `dir` holds and installs it. `staged` means the files are our own
    /// extraction and can be moved; otherwise they are the user's and get copied.
    fn scan(&mut self, dir: &Path, label: &str, staged: bool) -> Result<(), String> {
        let mut entries: Vec<fs::DirEntry> = fs::read_dir(dir).map_err(|e| e.to_string())?.filter_map(Result::ok).filter(|e| !mac_junk(&e.file_name().to_string_lossy())).collect();
        entries.sort_by_key(|e| e.file_name().to_string_lossy().to_lowercase());
        let is_file = |e: &fs::DirEntry| e.file_type().is_ok_and(|t| t.is_file());
        let is_dir = |e: &fs::DirEntry| e.file_type().is_ok_and(|t| t.is_dir());

        if let Some(m) = entries.iter().find(|e| is_file(e) && e.file_name().to_string_lossy().eq_ignore_ascii_case("manifest.dsx")) {
            return self.install_dim(dir, &m.path(), label, staged);
        }
        // before a DAZ library's folders: a Skyrim mod's Data/ is one of their names (skyrim.rs)
        if let Some(layout) = skyrim::detect(dir) {
            return self.install_skyrim(&layout, label, staged);
        }
        if entries.iter().any(|e| is_dir(e) && LIBRARY_MARKERS.contains(&e.file_name().to_string_lossy().to_lowercase().as_str())) {
            return self.install_loose(dir, label, staged);
        }
        // a picture beside the archives is the download's promo image
        let image = entries.iter().find(|e| is_file(e) && is_image(&e.file_name().to_string_lossy())).map(|e| e.path());
        let outer = (self.promo.take(), self.promo_used);
        self.promo = image.clone().or_else(|| outer.0.clone());
        self.promo_used = false;
        let mut result = Ok(());
        for e in &entries {
            if self.cancelled() {
                result = Err(CANCELLED.to_string());
                break;
            }
            let name = e.file_name().to_string_lossy().into_owned();
            let child = format!("{label}/{name}");
            if is_dir(e) {
                result = self.scan(&e.path(), &child, staged);
                if result.is_err() {
                    break;
                }
            } else if is_file(e) && is_archive(&name) {
                self.install_archive(&e.path(), &child);
                // free the space now rather than when the parent folder goes
                if staged {
                    let _ = fs::remove_file(e.path());
                }
            }
        }
        let used = self.promo_used;
        for e in &entries {
            let name = e.file_name().to_string_lossy().into_owned();
            if is_file(e) && !is_archive(&name) && !(used && image.as_deref() == Some(e.path().as_path())) {
                self.summary.skipped.push(format!("{label}/{name}"));
            }
        }
        // a promo from further out stays used if a package here took it
        self.promo_used = outer.1 || (used && image.is_none());
        self.promo = outer.0;
        result
    }

    /// Gives a package that ships no product image the promo image found beside it, as
    /// `Runtime/Support/<id>.<ext>`, where DAZ keeps product images; it is uninstalled with the package.
    fn attach_promo(&mut self, files: &mut Vec<(PathBuf, String)>, id: &str) {
        let Some(promo) = self.promo.clone() else { return };
        let has_image = files.iter().any(|(_, rel)| {
            let l = rel.to_lowercase();
            l.starts_with("runtime/support/") && (l.ends_with(".jpg") || l.ends_with(".png"))
        });
        if has_image || self.opts.dry_run {
            return;
        }
        let ext = promo.extension().map(|x| x.to_string_lossy().to_lowercase()).filter(|x| x == "png").unwrap_or_else(|| "jpg".into());
        // a copy per package: one picture can serve every package in a bundle, and commit may move it
        self.staging_count += 1;
        let dir = self.store.staging_dir();
        let copy = dir.join(format!("promo {}.{ext}", self.staging_count));
        if fs::create_dir_all(&dir).is_err() || fs::copy(&promo, &copy).is_err() {
            return;
        }
        let safe: String = id.chars().map(|c| if c.is_ascii_alphanumeric() || "_.-".contains(c) { c } else { '_' }).collect();
        files.push((copy, format!("Runtime/Support/{safe}.{ext}")));
        self.promo_used = true;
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
        // a file listed twice goes once: from an archive the first placing moves it, and the second
        // would find nothing to move and fail the package (paths differ in case alone on Windows)
        let mut listed = HashSet::new();
        // the folders on the way to a file that are known not to be links, each looked at once
        let mut plain = HashSet::new();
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
            if through_link(dir, &src, &mut plain) {
                self.summary.warnings.push(format!("{name}: skipped {value}, which leads out of the package"));
                continue;
            }
            if !listed.insert(rel.to_lowercase()) {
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
        self.attach_promo(&mut files, &id);
        let pkg = Package { id, name, sku, source: label.to_string(), kind: "dim".into(), installed_at: String::new(), files: Vec::new(), bytes: 0 };
        self.commit(pkg, files, staged)
    }

    fn install_loose(&mut self, root: &Path, label: &str, staged: bool) -> Result<(), String> {
        let mut files = Vec::new();
        let mut root_image = None;
        // links aren't followed, and aren't files: nothing in the package points outside it. A Mac's
        // archive extras (__MACOSX, ._ files) aren't content.
        let walk = walkdir::WalkDir::new(root).into_iter().filter_entry(|e| !mac_junk(&e.file_name().to_string_lossy()));
        for e in walk.filter_map(Result::ok).filter(|e| e.file_type().is_file()) {
            let p = e.path();
            let Some(rel) = p.strip_prefix(root).ok().map(|r| r.to_string_lossy().replace('\\', "/")) else { continue };
            // files sitting at the library root are readmes and promo images, not content
            if rel.contains('/') {
                files.push((p.to_path_buf(), rel));
            } else {
                if root_image.is_none() && is_image(&rel) {
                    root_image = Some(p.to_path_buf());
                }
                self.summary.skipped.push(format!("{label}/{rel}"));
            }
        }
        // name it after the innermost archive, not a wrapper folder like "My Library"
        let parts: Vec<&str> = label.split('/').collect();
        let name = loose_name(strip_ext(parts.iter().rev().find(|p| is_archive(p)).unwrap_or(&parts[0])));
        // named after what it holds, so the same product under another archive name is the same
        // package; one installed before that keeps the name-based id it was recorded under, and
        // another version of one installed (some files added or dropped) keeps that one's id
        let legacy = format!("loose-{}", hash(label));
        let exact = loose_id(files.iter().map(|(_, rel)| rel.as_str()));
        let similar = same_loose(&self.records, &content_set(files.iter().map(|(_, rel)| rel.as_str()), ""));
        let id = [legacy, exact.clone()]
            .into_iter()
            .find(|id| self.records.iter().any(|r| r.id == *id))
            // a version replaces the one installed, deleting what only that one had: only when the
            // names agree too, as a G8 and a G9 version of an outfit share their textures
            .or_else(|| similar.filter(|r| same_product_name(&r.name, &name)).map(|r| r.id.clone()))
            .unwrap_or(exact);
        if let Some(other) = similar.filter(|r| r.id != id) {
            let warning = format!("{name}: shares most of its files with {}, installed already; installed beside it, so uninstall that one if this replaces it", other.name);
            self.summary.warnings.push(warning);
        }
        let outer = self.promo.clone();
        if let Some(image) = root_image {
            self.promo = Some(image);
        }
        self.attach_promo(&mut files, &id);
        self.promo = outer;
        let pkg = Package { id, name, sku: None, source: label.to_string(), kind: "loose".into(), installed_at: String::new(), files: Vec::new(), bytes: 0 };
        self.commit(pkg, files, staged)
    }

    /// A Skyrim mod (skyrim.rs): its meshes and textures in a folder of its own under `Skyrim/`, named
    /// after the mod. Its id is its files, as a plain archive's is, so the same mod again is the one
    /// installed, and another version of it (in the same folder, so the same name) replaces it.
    fn install_skyrim(&mut self, layout: &skyrim::Layout, label: &str, staged: bool) -> Result<(), String> {
        let mut plan = skyrim::plan(layout)?;
        if plan.archives.is_empty() {
            return self.install_skyrim_plan(plan, label, staged);
        }
        // its packed archives' meshes and textures, unpacked into a staging folder of their own
        self.staging_count += 1;
        let dir = self.store.staging_dir().join(self.staging_count.to_string());
        let cancel = self.cancel;
        let (report, prefix) = (&mut *self.report, &self.prefix);
        let unpacked = skyrim::unpack(&mut plan, &dir, self.opts.dry_run, &|| cancel.load(Ordering::Relaxed), &mut |name| report(&format!("{prefix}Unpacking {name}")));
        let result = unpacked.and_then(|_| self.install_skyrim_plan(plan, label, staged));
        let _ = fs::remove_dir_all(&dir);
        result
    }

    fn install_skyrim_plan(&mut self, plan: skyrim::Plan, label: &str, staged: bool) -> Result<(), String> {
        let mut name = plan.name.clone().unwrap_or_else(|| skyrim::mod_name(label));
        // a folder another product already holds (a FOMOD's CBBE and UNP builds share their name, and
        // often their wrapper folder): this one takes what it came in instead, numbered if need be. The
        // same product again (a reinstall, another version) keeps its folder
        let origin = skyrim::origin_name(label);
        let held_by_another = |folder: &str, records: &[Package]| {
            let prefix = format!("{}/{}/", skyrim::ROOT, folder).to_lowercase();
            records
                .iter()
                .any(|r| r.kind == "skyrim" && r.files.iter().any(|f| f.to_lowercase().starts_with(&prefix)) && !same_product_name(&skyrim::origin_name(&r.source), &origin))
        };
        if held_by_another(&skyrim::folder_name(&name), &self.records) {
            name = origin.clone();
            let mut n = 2;
            while held_by_another(&skyrim::folder_name(&name), &self.records) {
                name = format!("{origin} ({n})");
                n += 1;
            }
        }
        let folder = skyrim::folder_name(&name);
        for s in &plan.skipped {
            self.summary.skipped.push(format!("{label}/{s}"));
        }
        for n in &plan.notes {
            self.summary.warnings.push(format!("{name}: {n}"));
        }
        if plan.files.is_empty() {
            return Err("a Skyrim mod with no meshes or textures to install".into());
        }
        if !plan.files.iter().any(|(_, rel)| rel.to_lowercase().ends_with(".nif")) {
            self.summary.warnings.push(format!("{name}: no meshes, only textures: the outfits installed beside it use them where theirs are missing"));
        }
        let mut files: Vec<(PathBuf, String)> = plan.files.into_iter().map(|(src, rel)| (src, format!("{}/{folder}/{rel}", skyrim::ROOT))).collect();
        let mut all: Vec<String> = files.iter().map(|(_, rel)| rel.to_lowercase()).collect();
        all.sort();
        let exact = format!("skyrim-{}", hash(&all.join("\n")));
        let similar = same_kind(&self.records, &content_set(files.iter().map(|(_, rel)| rel.as_str()), ""), "skyrim");
        let id = if self.records.iter().any(|r| r.id == exact) {
            exact
        } else {
            similar.filter(|r| same_product_name(&r.name, &name)).map_or(exact, |r| r.id.clone())
        };
        self.attach_promo(&mut files, &id);
        let pkg = Package { id, name, sku: None, source: label.to_string(), kind: "skyrim".into(), installed_at: String::new(), files: Vec::new(), bytes: 0 };
        self.commit(pkg, files, staged && !plan.shared_sources)
    }

    /// Copies or moves `files` (source, library-relative path) into the library and records the package.
    fn commit(&mut self, mut pkg: Package, files: Vec<(PathBuf, String)>, staged: bool) -> Result<(), String> {
        let existing = self.records.iter().find(|r| r.id == pkg.id).cloned();
        // an id alone doesn't make it the same product (a copied manifest, a repack): replacing would
        // delete the other product's files, and they come back only from its archive
        let incoming = || Package { files: files.iter().map(|(_, rel)| rel.clone()).collect(), ..pkg.clone() };
        if let Some(old) = existing.as_ref().filter(|old| pkg.kind == "dim" && !is_another_version(old, &incoming())) {
            return Err(format!(
                "{} has the id of {}, installed already, but is not another version of it: not installed, so that product keeps its files",
                pkg.name, old.name
            ));
        }
        // the same package with other files is another version of it: it replaces the one installed
        let update = existing.as_ref().is_some_and(|old| content_set(old.files.iter().map(String::as_str), &old.id) != content_set(files.iter().map(|(_, rel)| rel.as_str()), &pkg.id));
        if existing.is_some() && !self.opts.force && !update {
            self.summary.already_installed.push(pkg.name);
            let input = self.input.to_string_lossy().into_owned();
            if !self.summary.already_installed_paths.contains(&input) {
                self.summary.already_installed_paths.push(input);
            }
            return Ok(());
        }
        if self.opts.dry_run {
            (self.report)(&format!("Would install {} ({} files)", pkg.name, files.len()));
            self.summary.installed.push(Installed { id: pkg.id, name: pkg.name, files: files.len() });
            return Ok(());
        }
        if let Some(old) = existing.as_ref().filter(|_| update) {
            (self.report)(&format!("{}Updating {} (another version is installed)", self.prefix, old.name));
        }
        let library = self.store.library();
        // a failure from here to the record leaves the library as it was, the version installed
        // included: the files it shares with this one are set aside, not written over, until the
        // record is written (files without a record are ones Uninstall cannot find)
        let mut placement = Placement::new(&library);
        for (src, rel) in files {
            match placement.place(&src, &rel, staged, self.opts.compress) {
                Ok(size) => pkg.bytes += size,
                Err(e) => {
                    placement.undo();
                    return Err(format!("{rel}: {e}"));
                }
            }
            pkg.files.push(rel);
        }
        pkg.installed_at = iso_now();
        if let Err(e) = write_record(self.store, &pkg) {
            placement.undo();
            return Err(e);
        }
        placement.finish();
        // the record now lists this version: what only the old one had goes
        if let Some(old) = existing {
            self.records.retain(|r| r.id != old.id);
            let now: HashSet<String> = pkg.files.iter().map(|f| f.to_lowercase()).collect();
            let gone: Vec<String> = old.files.into_iter().filter(|f| !now.contains(&f.to_lowercase())).collect();
            if let Err(e) = remove_files(self.store, self.records.iter(), &gone) {
                self.summary.warnings.push(format!("{}: a file of the version it replaced was left: {e}", pkg.name));
            }
        }
        (self.report)(&format!("{}Installed {} ({} files)", self.prefix, pkg.name, pkg.files.len()));
        if update {
            self.summary.updated.push(pkg.name.clone());
        }
        self.summary.installed.push(Installed { id: pkg.id.clone(), name: pkg.name.clone(), files: pkg.files.len() });
        self.records.push(pkg);
        Ok(())
    }
}

/// Writes a package's record through a temporary, so one written over (another version's) is never
/// left half written.
fn write_record(store: &Store, pkg: &Package) -> Result<(), String> {
    fs::create_dir_all(store.records_dir()).map_err(|e| e.to_string())?;
    let json = serde_json::to_vec_pretty(pkg).map_err(|e| e.to_string())?;
    let path = store.record_file(&pkg.id);
    let tmp = path.with_extension("json.tmp");
    fs::write(&tmp, json).and_then(|_| fs::rename(&tmp, &path)).map_err(|e| {
        let _ = fs::remove_file(&tmp);
        e.to_string()
    })
}

/// Deletes a package's files and its record, keeping any file that another installed package also lists.
fn remove_package(store: &Store, records: &[Package], pkg: &Package) -> Result<(), String> {
    remove_files(store, records.iter().filter(|r| r.id != pkg.id), &pkg.files)?;
    let _ = fs::remove_file(store.record_file(&pkg.id));
    Ok(())
}

/// Deletes library files (library-relative) that none of `records` lists, and the folders that leaves empty.
fn remove_files<'a>(store: &Store, records: impl Iterator<Item = &'a Package>, files: &[String]) -> Result<(), String> {
    let library = store.library();
    let others: HashSet<String> = records.flat_map(|r| r.files.iter().map(|f| f.to_lowercase())).collect();
    let mut dirs = BTreeSet::new();
    for rel in files {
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
    Ok(())
}

// ---------------------------------------------------------------------------------------------
// dependency check

/// Library files that the package's `.duf` files reference but no content folder in `dirs`
/// has, e.g. the base figure from a Starter Essentials pack. Sorted, library-relative.
pub fn missing_dependencies(pkg: &Package, library: &Path, dirs: &[PathBuf]) -> Vec<String> {
    missing_given(pkg, &package_references(pkg, library), dirs)
}

/// `missing_dependencies` for every package, by id, leaving out the ones with nothing missing.
/// The references come from the metadata cache (`metadata::body_facts`), read in one go for the
/// packages this session hasn't asked about yet; `cache` of `None` reads the files.
pub fn missing_all(packages: &[Package], library: &Path, dirs: &[PathBuf], cache: Option<&Path>) -> HashMap<String, Vec<String>> {
    let version = |p: &Package| format!("{}|{}|{}", library.display(), p.installed_at, p.files.len());
    let todo: Vec<&Package> = packages.iter().filter(|p| refs_cache().get(&p.id, &version(p)).is_none()).collect();
    if cache.is_some() && !todo.is_empty() {
        let rels: Vec<String> = todo.iter().flat_map(|p| p.files.iter().filter(|f| f.to_lowercase().ends_with(".duf")).cloned()).collect();
        let mut facts = crate::metadata::body_facts(library, &rels, cache).into_iter();
        for p in &todo {
            let mut refs = BTreeSet::new();
            for _ in p.files.iter().filter(|f| f.to_lowercase().ends_with(".duf")) {
                if let Some(f) = facts.next().flatten() {
                    refs.extend(f.refs);
                }
            }
            refs_cache().get_or_compute(&p.id, &version(p), || refs);
        }
    }
    packages
        .par_iter()
        .map(|p| (p.id.clone(), missing_given(p, &package_references(p, library), dirs)))
        .filter(|(_, m)| !m.is_empty())
        .collect()
}

fn missing_given(pkg: &Package, refs: &BTreeSet<String>, dirs: &[PathBuf]) -> Vec<String> {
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

/// Extracts `archive` into `dest`; with `only`, that one entry (named as `list` gives it). With
/// `cancel`, the extractor is killed as soon as it is set.
fn extract_some(archive: &Path, dest: &Path, only: Option<&str>, cancel: Option<&AtomicBool>) -> Result<(), String> {
    let cmd = match extractor() {
        Some(Extractor::Bsdtar(t)) => {
            let mut c = command(t);
            c.arg("-xf").arg(archive).arg("-C").arg(dest);
            if let Some(entry) = only {
                c.arg(entry);
            }
            c
        }
        Some(Extractor::SevenZip(z)) => {
            let mut c = command(z);
            c.arg(if only.is_some() { "e" } else { "x" }).arg(archive).arg(format!("-o{}", dest.display())).args(["-y", "-bso0", "-bsp0"]);
            if let Some(entry) = only {
                c.arg(entry);
            }
            c
        }
        None => return Err("no archive extractor found: install 7-Zip".into()),
    };
    let (ok, stdout, stderr) = run_command(cmd, cancel)?;
    if ok {
        return Ok(());
    }
    let msg = String::from_utf8_lossy(if stderr.is_empty() { &stdout } else { &stderr }).trim().to_string();
    Err(if msg.is_empty() { "extraction failed".into() } else { msg })
}

/// Runs a command to its end, its output collected; with `cancel`, killed once that is set
/// (Err(CANCELLED)). The pipes are read while it runs, so a chatty extractor never blocks on them.
fn run_command(mut cmd: Command, cancel: Option<&AtomicBool>) -> Result<(bool, Vec<u8>, Vec<u8>), String> {
    let Some(cancel) = cancel else {
        let out = cmd.output().map_err(|e| e.to_string())?;
        return Ok((out.status.success(), out.stdout, out.stderr));
    };
    let mut child = cmd.stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::piped()).spawn().map_err(|e| e.to_string())?;
    let drain = |pipe: Option<Box<dyn Read + Send>>| {
        std::thread::spawn(move || {
            let mut buf = Vec::new();
            if let Some(mut p) = pipe {
                let _ = p.read_to_end(&mut buf);
            }
            buf
        })
    };
    let out = drain(child.stdout.take().map(|p| Box::new(p) as Box<dyn Read + Send>));
    let err = drain(child.stderr.take().map(|p| Box::new(p) as Box<dyn Read + Send>));
    let status = loop {
        if cancel.load(Ordering::Relaxed) {
            let _ = child.kill();
            let _ = child.wait();
            let _ = (out.join(), err.join());
            return Err(CANCELLED.into());
        }
        match child.try_wait() {
            Ok(Some(status)) => break status,
            Ok(None) => std::thread::sleep(std::time::Duration::from_millis(50)),
            Err(e) => return Err(e.to_string()),
        }
    };
    Ok((status.success(), out.join().unwrap_or_default(), err.join().unwrap_or_default()))
}

/// The files in an archive, as the extractor names them (folders left out). With `cancel`, the
/// extractor is killed as soon as it is set.
fn list(archive: &Path, cancel: Option<&AtomicBool>) -> Result<Vec<String>, String> {
    let cmd = match extractor() {
        Some(Extractor::Bsdtar(t)) => {
            let mut c = command(t);
            c.arg("-tf").arg(archive);
            c
        }
        Some(Extractor::SevenZip(z)) => {
            let mut c = command(z);
            c.arg("l").arg("-ba").arg("-slt").arg(archive);
            c
        }
        None => return Err("no archive extractor found: install 7-Zip".into()),
    };
    let (ok, stdout, stderr) = run_command(cmd, cancel)?;
    if !ok {
        let msg = String::from_utf8_lossy(if stderr.is_empty() { &stdout } else { &stderr }).trim().to_string();
        return Err(if msg.is_empty() { "could not list the archive".into() } else { msg });
    }
    let text = String::from_utf8_lossy(&stdout);
    if matches!(extractor(), Some(Extractor::SevenZip(_))) {
        // -slt prints a block per entry: its "Path = " line, and "Folder = +" for a folder
        let mut files: Vec<String> = Vec::new();
        let mut last_is_path = false;
        for line in text.lines().map(|l| l.trim_end_matches(['\r', '\n'])) {
            if let Some(p) = line.strip_prefix("Path = ") {
                files.push(p.replace('\\', "/"));
                last_is_path = true;
            } else if line == "Folder = +" && last_is_path {
                files.pop();
                last_is_path = false;
            }
        }
        return Ok(files.into_iter().filter(|l| !l.is_empty()).collect());
    }
    // bsdtar names a folder with a trailing slash
    Ok(text.lines().map(|l| l.trim_end_matches(['\r', '\n']).replace('\\', "/")).filter(|l| !l.is_empty() && !l.ends_with('/')).collect())
}

/// What an archive's listing tells of the package in it, without extracting it.
struct Peek {
    id: String,
    /// The package's files (lowercase, library-relative): a DAZ Install Manager package's as the
    /// manifest lists them and the archive has them, a plain library's as the archive has them
    /// below its root. Another set than a record's is another version.
    files: BTreeSet<String>,
    /// A plain library, whose id is its files: another version of it is found by what it shares.
    loose: bool,
}

impl Peek {
    /// The installed package it is: the one recorded under its id or, for a plain library,
    /// another version of one (`same_loose`).
    fn installed<'r>(&self, records: &'r [Package]) -> Option<&'r Package> {
        records.iter().find(|r| r.id == self.id).or_else(|| if self.loose { same_loose(records, &self.files) } else { None })
    }

    /// Whether installing it would replace `record` with another version of the package.
    fn updates(&self, record: &Package) -> bool {
        self.files != content_set(record.files.iter().map(String::as_str), &record.id)
    }
}

/// The package in `archive`, from its listing alone: a DAZ Install Manager package's `GlobalID` and
/// files (its manifest is extracted on its own), or the id a plain library archive gets from the
/// files it holds. `None` for a bundle of archives or a wrapper folder, which needs extracting, or
/// when `cancel` is set while the extractor runs.
fn peek(archive: &Path, label: &str, cancel: Option<&AtomicBool>) -> Option<Peek> {
    let entries = list(archive, cancel).ok()?;
    let root = |e: &str| e.trim_start_matches("./").trim_start_matches('/').to_string();
    let manifest = entries.iter().find(|e| root(e).eq_ignore_ascii_case("manifest.dsx"));
    if let Some(entry) = manifest {
        let dir = std::env::temp_dir().join(format!("fv peek {} {}", std::process::id(), hash(label)));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).ok()?;
        let text = extract_some(archive, &dir, Some(entry), cancel).ok().and_then(|_| fs::read(dir.join("Manifest.dsx")).ok()).map(|b| decode_text(&b));
        let _ = fs::remove_dir_all(&dir);
        let text = text?;
        let id = elements(&text, "GlobalID").into_iter().next().and_then(|mut a| a.remove("VALUE")).unwrap_or_else(|| format!("dim-{}", hash(label)));
        let present: HashSet<String> = entries.iter().map(|e| root(e).to_lowercase()).collect();
        let files = manifest_content(&text).into_iter().filter(|(src, _)| present.contains(&src.to_lowercase())).map(|(_, rel)| rel.to_lowercase()).collect();
        return Some(Peek { id, files, loose: false });
    }
    let loose = entries.iter().any(|e| {
        let r = root(e).to_lowercase();
        LIBRARY_MARKERS.iter().any(|m| r == *m || r.starts_with(&format!("{m}/")))
    });
    // a file at the archive's root is a readme or a picture, not content (install_loose)
    let content: Vec<String> = entries.iter().map(|e| root(e)).filter(|r| r.contains('/') && !r.split('/').any(mac_junk)).collect();
    loose.then(|| Peek { id: loose_id(content.iter().map(String::as_str)), files: content_set(content.iter().map(String::as_str), ""), loose: true })
}

/// The Install entries a manifest lists for the content library: (path in the package, library-relative path).
fn manifest_content(text: &str) -> Vec<(String, String)> {
    elements(text, "File")
        .into_iter()
        .filter(|a| a.get("TARGET").map_or("Content", String::as_str).eq_ignore_ascii_case("content") && a.get("ACTION").map_or("Install", String::as_str).eq_ignore_ascii_case("install"))
        .filter_map(|a| {
            let value = a.get("VALUE")?.replace('\\', "/");
            let rel = value.get(..8).filter(|p| p.eq_ignore_ascii_case("content/")).map(|_| &value[8..]).and_then(safe_rel)?;
            Some((safe_rel(&value)?, rel))
        })
        .collect()
}

/// A plain library package's id, from the files it holds: the same product under another archive
/// name is the same package.
fn loose_id<'a>(rels: impl Iterator<Item = &'a str>) -> String {
    let mut all: Vec<String> = rels.map(|r| r.replace('\\', "/").to_lowercase()).collect();
    all.sort();
    all.dedup();
    format!("loose-{}", hash(&all.join("\n")))
}

/// Whether two packages under one id are one product: by name, by SKU, or as `same_loose` tells it, with
/// half of what is installed among the new one's files. A big update keeps its name or its SKU.
fn is_another_version(old: &Package, new: &Package) -> bool {
    if old.name.eq_ignore_ascii_case(&new.name) || (old.sku.is_some() && old.sku == new.sku) {
        return true;
    }
    let theirs = content_set(old.files.iter().map(String::as_str), &old.id);
    let ours = content_set(new.files.iter().map(String::as_str), &new.id);
    theirs.is_empty() || theirs.intersection(&ours).count() * 2 >= theirs.len()
}

/// The plain library package installed that is another version of the one holding `files`
/// (`content_set`): at least half of its files are among these and half of these among its, the
/// most shared winning. An archive with no manifest carries nothing else that names its product,
/// and a version adds, drops or renames some files but keeps most; two products rarely share
/// half their files, and an add-on that ships a few of its base product's falls short.
fn same_loose<'r>(records: &'r [Package], files: &BTreeSet<String>) -> Option<&'r Package> {
    same_kind(records, files, "loose")
}

/// `same_loose` among the packages of `kind`.
fn same_kind<'r>(records: &'r [Package], files: &BTreeSet<String>, kind: &str) -> Option<&'r Package> {
    records
        .iter()
        .filter(|r| r.kind == kind)
        .filter_map(|r| {
            let theirs = content_set(r.files.iter().map(String::as_str), &r.id);
            let shared = theirs.intersection(files).count();
            (shared > 0 && shared * 2 >= theirs.len() && shared * 2 >= files.len()).then_some((shared, r))
        })
        .max_by_key(|(shared, _)| *shared)
        .map(|(_, r)| r)
}

/// What a Mac adds to an archive it makes: the `__MACOSX` folder of resource forks, and a `._name`
/// beside each file. Not content, though they sit in the content's folders.
pub fn mac_junk(name: &str) -> bool {
    name.eq_ignore_ascii_case("__MACOSX") || name.starts_with("._") || name == ".DS_Store"
}

/// Whether a folder between `root` and its `file` is a link (a symlink or a junction), which an archive
/// can carry to lead a manifest's file out of its package. The file itself is its caller's to check.
/// `plain` keeps the folders seen not to be links, so a package's thousands of files look at each
/// folder once. Read from the path's own entries, not a resolved path's, which differs in form past
/// 260 characters (`\?\`) and would turn files away for that alone.
fn through_link(root: &Path, file: &Path, plain: &mut HashSet<PathBuf>) -> bool {
    let Some(folder) = file.parent() else { return true };
    let Ok(rel) = folder.strip_prefix(root) else { return true };
    let mut at = root.to_path_buf();
    for part in rel.components() {
        at.push(part);
        if plain.contains(&at) {
            continue;
        }
        // a link's own entry is not a folder: is_dir is false for symlinks and junctions alike
        if !fs::symlink_metadata(&at).is_ok_and(|m| m.is_dir()) {
            return true;
        }
        plain.insert(at.clone());
    }
    false
}

/// Whether two plain archives' names are one product's: the same words, version numbers aside.
/// A version is written as one: "v2", "1.1"; a bare number is part of the name, as in "Genesis 8".
/// "Nice Hair 1.1" and "Nice Hair v2" are one; "X Dress G8F" and "X Dress G9" are not, nor "X Dress
/// for Genesis 8" and "X Dress for Genesis 9".
fn same_product_name(a: &str, b: &str) -> bool {
    let words = |name: &str| -> Vec<String> {
        let version = |w: &str| {
            let digits = |s: &str| s.starts_with(|c: char| c.is_ascii_digit()) && s.chars().all(|c| c.is_ascii_digit() || c == '.');
            w.strip_prefix('v').is_some_and(digits) || (w.contains('.') && digits(w))
        };
        name.split(|c: char| c.is_whitespace() || c == '_' || c == '-').map(str::to_lowercase).filter(|w| !w.is_empty() && !version(w)).collect()
    };
    words(a) == words(b)
}

/// A package's content files, lowercase, without the product image the installer gives one that
/// ships none (`attach_promo`): what tells two versions of a package apart.
fn content_set<'a>(rels: impl Iterator<Item = &'a str>, id: &str) -> BTreeSet<String> {
    let safe: String = id.chars().map(|c| if c.is_ascii_alphanumeric() || "_.-".contains(c) { c } else { '_' }).collect::<String>().to_lowercase();
    let promo = [format!("runtime/support/{safe}.jpg"), format!("runtime/support/{safe}.png")];
    rels.map(|r| r.replace('\\', "/").to_lowercase()).filter(|r| !promo.contains(r)).collect()
}

/// Whether unpacking an archive of `size` bytes fits in `free` bytes (`None`: unknown, so it is tried).
fn room_for(size: u64, free: Option<u64>, name: &str) -> Result<(), String> {
    let need = size.saturating_mul(STAGING_FACTOR);
    match free {
        Some(free) if free < need => Err(format!("not enough free space to unpack {name}: {} free, about {} needed", human_bytes(free), human_bytes(need))),
        _ => Ok(()),
    }
}

/// Free bytes on the drive that holds `path`, for the current user.
#[cfg(windows)]
fn free_bytes(path: &Path) -> Option<u64> {
    use std::os::windows::ffi::OsStrExt;
    use windows_sys::Win32::Storage::FileSystem::GetDiskFreeSpaceExW;
    let wide: Vec<u16> = path.as_os_str().encode_wide().chain(std::iter::once(0)).collect();
    let mut free = 0u64;
    // SAFETY: a NUL-terminated path, and out-pointers the call may leave null
    let ok = unsafe { GetDiskFreeSpaceExW(wide.as_ptr(), &mut free, std::ptr::null_mut(), std::ptr::null_mut()) };
    (ok != 0).then_some(free)
}

#[cfg(unix)]
fn free_bytes(path: &Path) -> Option<u64> {
    use std::os::unix::ffi::OsStrExt;
    let c = std::ffi::CString::new(path.as_os_str().as_bytes()).ok()?;
    let mut st: libc::statvfs = unsafe { std::mem::zeroed() };
    // SAFETY: a NUL-terminated path and a struct of the size the call expects
    if unsafe { libc::statvfs(c.as_ptr(), &mut st) } != 0 {
        return None;
    }
    Some(u64::from(st.f_bavail).saturating_mul(u64::from(st.f_frsize)))
}

#[cfg(not(any(windows, unix)))]
fn free_bytes(_: &Path) -> Option<u64> {
    None
}

/// "850 MB", "1.2 GB".
fn human_bytes(b: u64) -> String {
    if b >= 1_000_000_000 {
        format!("{:.1} GB", b as f64 / 1e9)
    } else if b >= 1_000_000 {
        format!("{} MB", b / 1_000_000)
    } else {
        format!("{} KB", b.div_ceil(1000))
    }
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
    // "IM00043673-01_Victoria8", and vendors that copy DAZ's naming ("DW00000017-01_DWGley")
    let s = match stem.split_once('_') {
        Some((pre, rest))
            if pre.len() > 2 && pre.as_bytes()[..2].iter().all(u8::is_ascii_alphabetic) && pre[2..].contains('-') && pre[2..].chars().all(|c| c.is_ascii_digit() || c == '-') =>
        {
            rest
        }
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

fn is_image(name: &str) -> bool {
    let l = name.to_lowercase();
    [".jpg", ".jpeg", ".png", ".webp"].iter().any(|x| l.ends_with(x))
}

/// The name of a package installed from a plain archive, from the archive's name: the store's
/// number, "-Detracked" and a part marker taken off, an underscore or dash slug made words.
/// "Cai-DenimShorts_G9_8.1_G8F_341865" is "Cai Denim Shorts G9 8.1 G8F";
/// "autumn-leather-pants-for-g8f-g8-1f" is "Autumn Leather Pants for G8F G8.1F".
pub fn loose_name(stem: &str) -> String {
    let mut s = stem.trim().to_string();
    loop {
        let before = s.len();
        let lower = s.to_lowercase();
        if lower.ends_with("-detracked") {
            s.truncate(s.len() - "-detracked".len());
        }
        // a trailing store number: "_336951", "-336951", " 336951"
        let digits = s.chars().rev().take_while(char::is_ascii_digit).count();
        if (5..=7).contains(&digits) && s.len() > digits {
            let cut = s.len() - digits;
            if s[..cut].ends_with(['_', '-', ' ']) {
                s.truncate(cut - 1);
            }
        }
        // a part marker: "Boots p1"
        let t = s.trim_end();
        let digits = t.chars().rev().take_while(char::is_ascii_digit).count();
        if (1..=2).contains(&digits) && t.len() > digits + 2 {
            let cut = t.len() - digits;
            if t[..cut].to_lowercase().ends_with(" p") || t[..cut].to_lowercase().ends_with("_p") {
                s.truncate(cut - 2);
            }
        }
        s = s.trim_end_matches([' ', '_', '-']).to_string();
        if s.len() == before {
            break;
        }
    }
    let slug = !s.contains(' ');
    // "back view pose pack for g9" was typed in lowercase; words get capitals
    let lower_slug = !s.chars().any(|c| c.is_uppercase());
    // "g8-1f" is Genesis 8.1 Female, not two words
    let chars: Vec<char> = s.chars().collect();
    let mut joined = String::new();
    for (i, &c) in chars.iter().enumerate() {
        let dot = c == '-' && i >= 2 && chars[i - 1] == '8' && chars[i - 2].eq_ignore_ascii_case(&'g') && chars.get(i + 1) == Some(&'1');
        joined.push(if dot { '.' } else if c == '_' || (slug && c == '-') { ' ' } else { c });
    }
    let words: Vec<String> = joined
        .split_whitespace()
        .map(|w| {
            let figure = w.len() <= 6 && w.chars().next().is_some_and(|c| c.eq_ignore_ascii_case(&'g')) && w.chars().nth(1).is_some_and(|c| c.is_ascii_digit());
            if figure {
                return w.to_uppercase();
            }
            if lower_slug {
                return if ["for", "and", "of", "the", "with"].contains(&w) { w.to_string() } else { capitalize(w) };
            }
            split_camel(w)
        })
        .collect();
    let name = words.join(" ");
    if name.is_empty() { stem.trim().to_string() } else { name }
}

fn capitalize(w: &str) -> String {
    let mut c = w.chars();
    c.next().map(|f| f.to_uppercase().chain(c).collect()).unwrap_or_default()
}

/// "DenimShorts" is "Denim Shorts"; "dForce", "3DLoki" and "G8FG8.1F" stay whole.
fn split_camel(w: &str) -> String {
    let chars: Vec<char> = w.chars().collect();
    if chars.len() < 8 {
        return w.to_string();
    }
    let mut out = String::new();
    let mut run = 0;
    for (i, &c) in chars.iter().enumerate() {
        if c.is_uppercase() && i > 0 && chars[i - 1].is_lowercase() && run >= 2 {
            out.push(' ');
        }
        run = if c.is_lowercase() { run + 1 } else { 0 };
        out.push(c);
    }
    out
}

/// FNV-1a: stable across builds, unlike `DefaultHasher`, so ids survive upgrades.
fn hash(s: &str) -> String {
    let h = s.bytes().fold(0xcbf2_9ce4_8422_2325u64, |h, b| (h ^ u64::from(b)).wrapping_mul(0x100_0000_01b3));
    format!("{h:016x}")
}

pub(crate) fn decode_text(bytes: &[u8]) -> String {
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
        // a name not in ASCII is a name, not a byte offset to cut at
        assert_eq!(pretty_name("Ré_Robe"), "Ré Robe");
        assert_eq!(pretty_name("服_x"), "服 x");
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
        let s = store.install(std::slice::from_ref(&bundle_src), Options { compress: true, ..Options::default() }, &mut |l| lines.push(l.to_string()));
        assert_eq!(s.installed.len(), 1, "{s:?}");
        assert_eq!(s.installed[0].name, "Thing & Co");
        // the promo image beside the archive is the product's image
        assert!(s.skipped.is_empty(), "{:?}", s.skipped);
        assert_eq!(s.warnings.len(), 2, "{:?}", s.warnings);
        assert!(store.library().join("People/Fig/Thing.duf").is_file());
        assert!(!dir.join("evil.txt").exists() && !dir.join("assets/evil.txt").exists());
        // folder inputs are copied, never moved
        assert!(bundle_src.join("IM00012345-01_Thing.zip").is_file());

        let pkgs = store.list();
        assert_eq!(pkgs[0].sku.as_deref(), Some("12345"));
        // the .duf went in gzipped, which the dependency check reads like a plain one
        assert!(compress::is_gzip(&store.library().join("People/Fig/Thing.duf")).unwrap());
        assert!(pkgs[0].bytes > 0 && pkgs[0].bytes < 200, "{}", pkgs[0].bytes);
        assert!(pkgs[0].files.contains(&"Runtime/Support/g1.jpg".to_string()), "{:?}", pkgs[0].files);
        assert!(store.library().join("Runtime/Support/g1.jpg").is_file());
        assert!(bundle_src.join("promo.jpg").is_file(), "the user's picture is copied, not moved");
        assert_eq!(missing_dependencies(&pkgs[0], &store.library(), &[store.library()]), vec!["data/DAZ 3D/Base/Base.dsf".to_string()]);

        let again = store.install(&[bundle_src.clone()], Options::default(), &mut |_| {});
        assert_eq!(again.already_installed, vec!["Thing & Co".to_string()]);
        assert_eq!(again.already_installed_paths, vec![bundle_src.to_string_lossy().into_owned()]);

        // the archive itself again: told apart from its listing, not extracted
        assert_eq!(peek(&inner, "IM00012345-01_Thing.zip", None).map(|p| p.id).as_deref(), Some("g1"));
        let mut lines = Vec::new();
        let direct = store.install(std::slice::from_ref(&inner), Options::default(), &mut |l| lines.push(l.to_string()));
        assert_eq!(direct.already_installed, vec!["Thing & Co".to_string()]);
        assert_eq!(direct.already_installed_paths, vec![inner.to_string_lossy().into_owned()]);
        assert!(lines.iter().all(|l| !l.contains("Extracting")), "{lines:?}");
        assert!(lines.iter().any(|l| l.contains("Already installed")), "{lines:?}");
        // force reinstalls it, and several inputs are counted
        let mut lines = Vec::new();
        let forced = store.install(&[inner.clone(), dir.join("missing.zip")], Options { force: true, ..Options::default() }, &mut |l| lines.push(l.to_string()));
        assert_eq!(forced.installed.len(), 1, "{forced:?}");
        // several inputs are counted, with how far through their bytes the install is
        assert!(lines.iter().any(|l| l.starts_with("1 of 2 (0 KB of ") && l.contains(": Extracting IM00012345-01_Thing.zip (")), "{lines:?}");
        assert_eq!(store.list().len(), 1);

        store.uninstall("12345").unwrap();
        assert!(store.list().is_empty());
        assert!(!store.library().join("People").exists());
        assert!(!store.library().join("Runtime/Support/g1.jpg").exists());
    }

    #[test]
    fn compacts_what_is_installed_and_counts_the_bytes() {
        let dir = std::env::temp_dir().join(format!("fv installer compact {}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        let store = Store::new(dir.join("assets"));
        let lib = store.library();
        let big = format!("{{\"geometry\":\"{}\"}}", "g".repeat(300_000));
        // the same texture shipped twice, too big to be left as two copies
        let texture: Vec<u8> = (0..150_000u32).map(|i| (i.wrapping_mul(2654435761) >> 24) as u8).collect();
        for (rel, bytes) in [("data/V/A/A.dsf", big.as_bytes()), ("data/V/B/B.dsf", big.as_bytes()), ("Runtime/Textures/V/t.jpg", &texture[..]), ("Runtime/Textures/V/u.jpg", &texture[..]), ("People/Fig/A.duf", b"{}")] {
            let p = lib.join(rel);
            fs::create_dir_all(p.parent().unwrap()).unwrap();
            fs::write(&p, bytes).unwrap();
        }
        // two records from before sizes were kept
        let rec = |id: &str, files: &[&str]| Package { id: id.into(), name: id.into(), sku: None, source: String::new(), kind: "loose".into(), installed_at: String::new(), files: files.iter().map(|f| f.to_string()).collect(), bytes: 0 };
        write_record(&store, &rec("a", &["data/V/A/A.dsf", "Runtime/Textures/V/t.jpg", "People/Fig/A.duf"])).unwrap();
        write_record(&store, &rec("b", &["data/V/B/B.dsf", "Runtime/Textures/V/u.jpg"])).unwrap();

        let mut lines = Vec::new();
        let done = store.compact(true, &mut |l| lines.push(l.to_string()));
        assert_eq!(done.compressed, 3, "{:?}", done.skipped);
        assert!(done.after < done.before / 4);
        // the textures become one file; the geometry pair is identical too but now too small to bother
        assert_eq!((done.linked, done.linked_bytes), (1, texture.len() as u64), "{:?}", done.skipped);
        assert!(compress::is_gzip(&lib.join("data/V/A/A.dsf")).unwrap());
        assert_eq!(fs::read(lib.join("Runtime/Textures/V/u.jpg")).unwrap(), texture);
        let pkgs = store.list();
        let a = pkgs.iter().find(|p| p.id == "a").unwrap();
        let b = pkgs.iter().find(|p| p.id == "b").unwrap();
        assert!(a.bytes > 0 && b.bytes > 0 && a.bytes > b.bytes, "{} {}", a.bytes, b.bytes);
        assert!(lines.iter().any(|l| l.starts_with("Saved")), "{lines:?}");
        // a second pass has nothing left to do
        let again = store.compact(true, &mut |_| {});
        assert_eq!((again.compressed, again.linked), (0, 0));
        // uninstalling one leaves the other's linked copy readable
        store.uninstall("a").unwrap();
        assert_eq!(fs::read(lib.join("Runtime/Textures/V/u.jpg")).unwrap(), texture);
        assert!(compress::is_gzip(&lib.join("data/V/B/B.dsf")).unwrap());
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn a_plain_archive_is_known_from_its_listing_and_a_bundle_is_not() {
        let dir = std::env::temp_dir().join(format!("fv installer peek {}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let loose = zip_with(&dir, "Nice Hair for G9", &[("People/Genesis 9/Hair/Nice.duf", "{}"), ("data/V/Nice/Nice.dsf", "{}")]);
        // its id is the files it holds, not its name
        assert_eq!(peek(&loose, "Nice Hair for G9.zip", None).map(|p| p.id), Some(loose_id(["People/Genesis 9/Hair/Nice.duf", "data/V/Nice/Nice.dsf"].into_iter())));
        let bundle = zip_with(&dir, "Bundle", &[("readme.txt", "x"), ("inner/Nice Hair.zip", "not really")]);
        assert!(peek(&bundle, "Bundle.zip", None).is_none());
        let listed = list(&loose, None).unwrap();
        assert!(listed.iter().any(|e| e.ends_with("People/Genesis 9/Hair/Nice.duf")), "{listed:?}");
        // the id matches what installing it records
        let store = Store::new(dir.join("assets"));
        let s = store.install(std::slice::from_ref(&loose), Options::default(), &mut |_| {});
        assert_eq!(s.installed.len(), 1, "{s:?}");
        assert_eq!(store.list()[0].id, peek(&loose, "Nice Hair for G9.zip", None).unwrap().id);
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn a_cancelled_install_installs_nothing_and_fails_nothing() {
        let dir = std::env::temp_dir().join(format!("fv installer cancel {}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let loose = zip_with(&dir, "Nice Hair", &[("People/Genesis 9/Hair/Nice.duf", "{}"), ("data/V/Nice/Nice.dsf", "{}")]);
        let store = Store::new(dir.join("assets"));
        let mut lines = Vec::new();
        let s = store.install_cancellable(std::slice::from_ref(&loose), Options::default(), &AtomicBool::new(true), &mut |l| lines.push(l.to_string()));
        assert!(s.cancelled && s.installed.is_empty() && s.failed.is_empty(), "{s:?}");
        assert_eq!(lines, vec!["Cancelled".to_string()]);
        assert!(store.list().is_empty());
        // the listing that tells an archive's package apart is stopped too
        assert!(peek(&loose, "Nice Hair.zip", None).is_some());
        assert!(peek(&loose, "Nice Hair.zip", Some(&AtomicBool::new(true))).is_none());
        let _ = fs::remove_dir_all(&dir);
    }

    #[cfg(unix)]
    #[test]
    fn a_running_extractor_is_killed_when_cancelled() {
        let cancel = Arc::new(AtomicBool::new(false));
        let flag = cancel.clone();
        let t = std::thread::spawn(move || {
            std::thread::sleep(std::time::Duration::from_millis(150));
            flag.store(true, Ordering::Relaxed);
        });
        let start = std::time::Instant::now();
        let mut cmd = Command::new("sleep");
        cmd.arg("10");
        assert_eq!(run_command(cmd, Some(&cancel)).unwrap_err(), CANCELLED);
        assert!(start.elapsed() < std::time::Duration::from_secs(3), "{:?}", start.elapsed());
        t.join().unwrap();
        // and one left alone runs to its end, its output read
        let mut echo = Command::new("echo");
        echo.arg("done");
        let (ok, out, _) = run_command(echo, Some(&AtomicBool::new(false))).unwrap();
        assert!(ok && String::from_utf8_lossy(&out).trim() == "done");
    }

    #[test]
    fn an_archive_needs_room_to_be_unpacked() {
        assert!(room_for(1_000_000_000, Some(3_000_000_000), "a.zip").is_ok());
        let err = room_for(1_000_000_000, Some(2_000_000_000), "a.zip").unwrap_err();
        assert!(err.contains("a.zip") && err.contains("2.0 GB free") && err.contains("3.0 GB needed"), "{err}");
        // unknown free space: it is tried
        assert!(room_for(u64::MAX, None, "a.zip").is_ok());
        assert!(free_bytes(&std::env::temp_dir()).is_some_and(|b| b > 0));
        assert_eq!((human_bytes(999), human_bytes(850_000_000), human_bytes(1_234_000_000)), ("1 KB".to_string(), "850 MB".to_string(), "1.2 GB".to_string()));
    }

    #[test]
    fn a_renamed_plain_archive_is_the_package_already_installed() {
        let dir = std::env::temp_dir().join(format!("fv installer rename {}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let files = [("People/Genesis 9/Hair/Nice.duf", "{}"), ("data/V/Nice/Nice.dsf", "{}"), ("ReadMe.txt", "hi")];
        let first = zip_with(&dir, "Nice Hair", &files);
        let renamed = zip_with(&dir, "Nice Hair (1)", &files);
        let store = Store::new(dir.join("assets"));
        assert_eq!(store.install(std::slice::from_ref(&first), Options::default(), &mut |_| {}).installed.len(), 1);
        let mut lines = Vec::new();
        let again = store.install(std::slice::from_ref(&renamed), Options::default(), &mut |l| lines.push(l.to_string()));
        assert_eq!(again.already_installed.len(), 1, "{again:?}");
        assert!(lines.iter().all(|l| !l.contains("Extracting")), "{lines:?}");
        assert_eq!(store.list().len(), 1);
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn a_package_recorded_by_its_old_name_based_id_is_still_known() {
        let dir = std::env::temp_dir().join(format!("fv installer legacy {}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        let src = dir.join("My Hair");
        fs::create_dir_all(src.join("People/Genesis 9/Hair")).unwrap();
        fs::write(src.join("People/Genesis 9/Hair/Buns.duf"), "{}").unwrap();
        let store = Store::new(dir.join("assets"));
        let legacy = format!("loose-{}", hash("My Hair"));
        let rec = Package { id: legacy.clone(), name: "My Hair".into(), sku: None, source: "My Hair".into(), kind: "loose".into(), installed_at: String::new(), files: vec!["People/Genesis 9/Hair/Buns.duf".into()], bytes: 0 };
        write_record(&store, &rec).unwrap();
        let s = store.install(std::slice::from_ref(&src), Options::default(), &mut |_| {});
        assert_eq!(s.already_installed, vec!["My Hair".to_string()], "{s:?}");
        assert_eq!(store.list().len(), 1);
        assert_eq!(store.list()[0].id, legacy);
        let _ = fs::remove_dir_all(&dir);
    }

    /// A manifest that lists a file twice (or twice in two cases) installs it once, from its archive.
    #[test]
    fn a_file_the_manifest_lists_twice_installs_once() {
        let dir = std::env::temp_dir().join(format!("fv installer listed twice {}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let entry = |f: &str| format!(r#"<File TARGET="Content" ACTION="Install" VALUE="Content/{f}"/>"#);
        let manifest = format!(r#"<DAZInstallManifest VERSION="0.1"><GlobalID VALUE="g2"/>{}{}{}</DAZInstallManifest>"#, entry("People/Fig/A.duf"), entry("People/Fig/A.duf"), entry("people/fig/a.duf"));
        let zip = zip_with(&dir, "IM00000333-01_Twice", &[("Manifest.dsx", &manifest), ("Content/People/Fig/A.duf", "{}")]);
        let store = Store::new(dir.join("assets"));
        let s = store.install(std::slice::from_ref(&zip), Options::default(), &mut |_| {});
        assert!(s.failed.is_empty() && s.installed.len() == 1, "{s:?}");
        assert_eq!(store.list()[0].files.len(), 1);
        let _ = fs::remove_dir_all(&dir);
    }

    /// A manifest's file behind a folder link (a junction on Windows) isn't installed: it is outside the
    /// package. One whose path runs past 260 characters is, as any other.
    #[test]
    fn a_manifests_file_behind_a_link_is_skipped_and_a_long_one_installed() {
        let dir = std::env::temp_dir().join(format!("fv installer link {}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        let pkg = dir.join("IM00000444-01_Linked");
        let outside = dir.join("outside");
        let deep = format!("People/Fig/{}/{}/{}/A.duf", "d".repeat(80), "e".repeat(80), "f".repeat(80));
        fs::create_dir_all(&outside).unwrap();
        fs::write(outside.join("Secret.duf"), "{}").unwrap();
        fs::create_dir_all(pkg.join("Content").join(&deep).parent().unwrap()).unwrap();
        fs::write(pkg.join("Content").join(&deep), "{}").unwrap();
        fs::write(pkg.join("Content/People/Fig/B.duf"), "{}").unwrap();
        let link = pkg.join("Content/People/escape");
        #[cfg(windows)]
        let made = std::process::Command::new("cmd").arg("/C").arg("mklink").arg("/J").arg(&link).arg(&outside).output().is_ok_and(|o| o.status.success());
        #[cfg(unix)]
        let made = std::os::unix::fs::symlink(&outside, &link).is_ok();
        assert!(made, "could not make a link to test with");
        let entry = |f: &str| format!(r#"<File TARGET="Content" ACTION="Install" VALUE="Content/{f}"/>"#);
        let manifest = format!(r#"<DAZInstallManifest VERSION="0.1"><GlobalID VALUE="g4"/>{}{}{}</DAZInstallManifest>"#, entry(&deep), entry("People/Fig/B.duf"), entry("People/escape/Secret.duf"));
        fs::write(pkg.join("Manifest.dsx"), manifest).unwrap();
        assert!(pkg.join("Content").join(&deep).to_string_lossy().len() > 260);

        let store = Store::new(dir.join("assets"));
        let s = store.install(std::slice::from_ref(&pkg), Options::default(), &mut |_| {});
        assert!(s.failed.is_empty() && s.installed.len() == 1, "{s:?}");
        assert!(s.warnings.iter().any(|w| w.contains("Secret.duf") && w.contains("leads out of the package")), "{s:?}");
        let mut files = store.list()[0].files.clone();
        files.sort();
        assert_eq!(files, vec!["People/Fig/B.duf".to_string(), deep.clone()]);
        assert!(store.library().join(&deep).exists() && !store.library().join("People/escape").exists());
        // the link goes, not what it leads to
        let _ = fs::remove_dir(&link);
        assert!(outside.join("Secret.duf").exists());
        let _ = fs::remove_dir_all(&dir);
    }

    /// A zip made on a Mac: its __MACOSX folder and ._ files aren't installed, nor a package of their own.
    #[test]
    fn a_macs_archive_extras_are_not_installed() {
        let dir = std::env::temp_dir().join(format!("fv installer mac {}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let zip = zip_with(&dir, "Hair", &[("Product/People/Fig/Hair.duf", "{}"), ("Product/People/Fig/._Hair.duf", "fork"), ("__MACOSX/Product/People/Fig/._Hair.duf", "fork")]);
        let store = Store::new(dir.join("assets"));
        let s = store.install(std::slice::from_ref(&zip), Options::default(), &mut |_| {});
        assert_eq!(s.installed.len(), 1, "{s:?}");
        let files = &store.list()[0].files;
        assert!(files.iter().all(|f| !f.contains("._") && !f.contains("__MACOSX")), "{files:?}");
        assert!(store.library().join("People/Fig/Hair.duf").exists());
        assert!(mac_junk("__MACOSX") && mac_junk("._x.duf") && !mac_junk("x.duf"));
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn another_product_with_a_copied_id_leaves_the_installed_one_alone() {
        let dir = std::env::temp_dir().join(format!("fv installer copied id {}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let manifest = |file: &str| format!(r#"<DAZInstallManifest VERSION="0.1"><GlobalID VALUE="g9"/><File TARGET="Content" ACTION="Install" VALUE="Content/{file}"/></DAZInstallManifest>"#);
        let m1 = manifest("People/Fig/Dress.duf");
        let first = zip_with(&dir, "IM00000111-01_Dress", &[("Manifest.dsx", &m1), ("Content/People/Fig/Dress.duf", "{}")]);
        let store = Store::new(dir.join("assets"));
        assert_eq!(store.install(std::slice::from_ref(&first), Options::default(), &mut |_| {}).installed.len(), 1);
        let m2 = manifest("People/Fig/Boots.duf");
        let second = zip_with(&dir, "IM00000222-01_Boots", &[("Manifest.dsx", &m2), ("Content/People/Fig/Boots.duf", "{}")]);
        let s = store.install(std::slice::from_ref(&second), Options::default(), &mut |_| {});
        assert!(s.installed.is_empty() && s.updated.is_empty(), "{s:?}");
        let lib = store.library();
        assert!(lib.join("People/Fig/Dress.duf").exists());
        assert!(!lib.join("People/Fig/Boots.duf").exists());
        assert_eq!(store.list().len(), 1);
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn another_version_of_an_install_manager_package_replaces_the_one_installed() {
        let dir = std::env::temp_dir().join(format!("fv installer update {}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let manifest = |files: &[&str]| {
            let entries: String = files.iter().map(|f| format!(r#"<File TARGET="Content" ACTION="Install" VALUE="Content/{f}"/>"#)).collect();
            format!(r#"<DAZInstallManifest VERSION="0.1"><GlobalID VALUE="g7"/>{entries}</DAZInstallManifest>"#)
        };
        let v1m = manifest(&["People/Fig/A.duf"]);
        let v1 = zip_with(&dir, "IM00000777-01_Thing", &[("Manifest.dsx", &v1m), ("Content/People/Fig/A.duf", "{}")]);
        let store = Store::new(dir.join("assets"));
        assert_eq!(store.install(std::slice::from_ref(&v1), Options::default(), &mut |_| {}).installed.len(), 1);
        // the same version again is already installed, told from its listing
        let same = store.install(std::slice::from_ref(&v1), Options::default(), &mut |_| {});
        assert_eq!(same.already_installed.len(), 1, "{same:?}");
        // a manifest file the archive lacks does not make it another version
        let gapm = manifest(&["People/Fig/A.duf", "People/Fig/Missing.duf"]);
        let gap = zip_with(&dir, "gap/IM00000777-01_Thing", &[("Manifest.dsx", &gapm), ("Content/People/Fig/A.duf", "{}")]);
        assert!(!peek(&gap, "IM00000777-01_Thing.zip", None).unwrap().updates(&store.list()[0]));
        // the next version, with another file, replaces it
        let v2m = manifest(&["People/Fig/A.duf", "People/Fig/B.duf"]);
        let v2 = zip_with(&dir, "v2/IM00000777-01_Thing", &[("Manifest.dsx", &v2m), ("Content/People/Fig/A.duf", "{}"), ("Content/People/Fig/B.duf", "{}")]);
        let mut lines = Vec::new();
        let up = store.install(std::slice::from_ref(&v2), Options::default(), &mut |l| lines.push(l.to_string()));
        assert_eq!(up.updated.len(), 1, "{up:?}");
        assert!(lines.iter().any(|l| l.contains("Updating")), "{lines:?}");
        let pkgs = store.list();
        assert_eq!(pkgs.len(), 1);
        assert!(pkgs[0].files.contains(&"People/Fig/B.duf".to_string()), "{:?}", pkgs[0].files);
        assert!(store.library().join("People/Fig/B.duf").is_file());
        let _ = fs::remove_dir_all(&dir);
    }

    /// A plain archive's next version (a file added, then one dropped) is the package installed,
    /// under its id, and replaces it; an update that fails partway leaves the version that was
    /// installed, files and record.
    #[test]
    fn another_version_of_a_plain_archive_replaces_the_one_installed_or_leaves_it() {
        let dir = std::env::temp_dir().join(format!("fv installer loose update {}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let v1 = zip_with(&dir, "Nice Hair 1.0", &[("People/Fig/A.duf", "v1"), ("data/V/x.dsf", "x")]);
        let v2 = zip_with(&dir, "Nice Hair 1.1", &[("People/Fig/A.duf", "v2"), ("data/V/x.dsf", "x"), ("People/Fig/B.duf", "b")]);
        let v3 = zip_with(&dir, "Nice Hair v2", &[("People/Fig/A.duf", "v3"), ("People/Fig/B.duf", "b"), ("People/Fig/C.duf", "c")]);
        let store = Store::new(dir.join("assets"));
        let lib = store.library();
        assert_eq!(store.install(std::slice::from_ref(&v1), Options::default(), &mut |_| {}).installed.len(), 1);
        let id = store.list()[0].id.clone();
        let read = |rel: &str| fs::read_to_string(lib.join(rel)).ok();

        // a folder where B goes: placing the new version fails, and the old one is as it was
        fs::create_dir_all(lib.join("People/Fig/B.duf/in the way")).unwrap();
        let failed = store.install(std::slice::from_ref(&v2), Options::default(), &mut |_| {});
        assert!(failed.updated.is_empty() && failed.failed.len() == 1, "{failed:?}");
        let pkgs = store.list();
        assert_eq!(pkgs.len(), 1);
        assert_eq!((pkgs[0].id.as_str(), pkgs[0].files.len()), (id.as_str(), 2));
        assert_eq!((read("People/Fig/A.duf").as_deref(), read("data/V/x.dsf").as_deref()), (Some("v1"), Some("x")));
        let strays: Vec<_> = walkdir::WalkDir::new(&lib).into_iter().filter_map(Result::ok).filter(|e| e.file_name().to_string_lossy().ends_with(".fvold")).collect();
        assert!(strays.is_empty(), "{strays:?}");
        fs::remove_dir_all(lib.join("People/Fig/B.duf")).unwrap();

        // a file added: the same package, updated in place
        let mut lines = Vec::new();
        let up = store.install(std::slice::from_ref(&v2), Options::default(), &mut |l| lines.push(l.to_string()));
        assert_eq!(up.updated.len(), 1, "{up:?}");
        assert!(lines.iter().any(|l| l.contains("Updating")), "{lines:?}");
        let pkgs = store.list();
        assert_eq!((pkgs.len(), pkgs[0].id.as_str(), pkgs[0].files.len()), (1, id.as_str(), 3));
        assert_eq!((read("People/Fig/A.duf").as_deref(), read("People/Fig/B.duf").as_deref()), (Some("v2"), Some("b")));

        // one dropped and one added: still the package, and the dropped file goes
        let up = store.install(std::slice::from_ref(&v3), Options::default(), &mut |_| {});
        assert_eq!(up.updated.len(), 1, "{up:?}");
        let pkgs = store.list();
        assert_eq!((pkgs.len(), pkgs[0].id.as_str()), (1, id.as_str()));
        assert!(!lib.join("data/V/x.dsf").exists() && !lib.join("data").exists());
        assert_eq!((read("People/Fig/A.duf").as_deref(), read("People/Fig/C.duf").as_deref()), (Some("v3"), Some("c")));
        // and that version again is installed already, told from its listing
        let mut lines = Vec::new();
        let again = store.install(std::slice::from_ref(&v3), Options::default(), &mut |l| lines.push(l.to_string()));
        assert_eq!(again.already_installed.len(), 1, "{again:?}");
        assert!(lines.iter().all(|l| !l.contains("Extracting")), "{lines:?}");

        // another product that shares a file or two is not this one
        let set = |files: &[&str]| files.iter().map(|f| f.to_lowercase()).collect::<BTreeSet<String>>();
        assert!(same_loose(&pkgs, &set(&["People/Fig/A.duf", "People/Other/1.duf", "People/Other/2.duf", "People/Other/3.duf"])).is_none());
        assert!(same_loose(&pkgs, &set(&["People/Fig/A.duf", "People/Fig/B.duf"])).is_some());
        let _ = fs::remove_dir_all(&dir);
    }

    /// A G9 version of an outfit sharing its G8F version's textures is another product: it installs
    /// beside that one, which keeps its files, and the summary says why it wasn't an update.
    #[test]
    fn a_plain_archive_sharing_most_files_under_another_name_installs_beside_it() {
        let dir = std::env::temp_dir().join(format!("fv installer loose beside {}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let shared = [("Runtime/Textures/X/a.jpg", "a"), ("Runtime/Textures/X/b.jpg", "b"), ("Runtime/Textures/X/c.jpg", "c")];
        let g8 = zip_with(&dir, "X Dress G8F", &[shared.as_slice(), &[("People/Genesis 8 Female/X.duf", "g8")]].concat());
        let g9 = zip_with(&dir, "X Dress G9", &[shared.as_slice(), &[("People/Genesis 9/X.duf", "g9")]].concat());
        let store = Store::new(dir.join("assets"));
        let lib = store.library();
        assert_eq!(store.install(std::slice::from_ref(&g8), Options::default(), &mut |_| {}).installed.len(), 1);
        let second = store.install(std::slice::from_ref(&g9), Options::default(), &mut |_| {});
        assert!(second.updated.is_empty() && second.installed.len() == 1, "{second:?}");
        assert!(second.warnings.iter().any(|w| w.contains("X Dress G8F")), "{second:?}");
        assert_eq!(store.list().len(), 2);
        assert!(lib.join("People/Genesis 8 Female/X.duf").exists() && lib.join("People/Genesis 9/X.duf").exists());

        assert!(same_product_name("Nice Hair 1.1", "Nice Hair v2") && same_product_name("Nice_Hair-v1.0", "nice hair") && same_product_name("Nice Hair 1.0.2", "Nice Hair"));
        assert!(!same_product_name("X Dress G8F", "X Dress G9") && !same_product_name("X Dress G8", "X Dress G9"));
        // a bare number is the name's: a generation, a sequel
        assert!(!same_product_name("X Dress for Genesis 8", "X Dress for Genesis 9") && !same_product_name("Nice Hair 2", "Nice Hair 3"));
        let _ = fs::remove_dir_all(&dir);
    }

    /// A Skyrim mod's meshes and textures go in a folder of their own, named after the mod, so the
    /// CBBE and UNP versions of an outfit, which name their files alike, sit side by side
    #[test]
    fn installs_what_a_skyrim_mod_keeps_packed() {
        use crate::bsa::tests::{archive, stored_frame, Packed};
        let dir = std::env::temp_dir().join(format!("fv installer packed {}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        let source = dir.join("Packed Outfit");
        fs::create_dir_all(&source).unwrap();
        fs::write(source.join("Packed.esp"), "p").unwrap();
        let packed = archive(
            105,
            false,
            &[
                Packed { folder: r"meshes\armor\packed", name: "robe_1.nif", data: b"robe", stored: Some(stored_frame(b"robe")) },
                Packed { folder: r"textures\armor\packed", name: "robe_d.dds", data: b"dds", stored: None },
            ],
        );
        fs::write(source.join("Packed.bsa"), packed).unwrap();
        let store = Store::new(dir.join("assets"));
        let s = store.install(std::slice::from_ref(&source), Options::default(), &mut |_| {});
        assert_eq!(s.installed.len(), 1, "{s:?}");
        assert!(s.failed.is_empty(), "{s:?}");
        let name = store.list().remove(0).name;
        let home = store.library().join("Skyrim").join(&name);
        assert_eq!(fs::read(home.join("meshes/armor/packed/robe_1.nif")).unwrap(), b"robe");
        assert_eq!(fs::read(home.join("textures/armor/packed/robe_d.dds")).unwrap(), b"dds");
        assert!(s.warnings.iter().any(|w| w.contains("2 of its files came packed in Packed.bsa")), "{:?}", s.warnings);
        // the mod's own folder is as it was, and nothing unpacked is left behind
        assert!(source.join("Packed.bsa").is_file());
        assert_eq!(fs::read_dir(store.staging_dir()).map_or(0, |d| d.count()), 0);
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn installs_a_skyrim_mod_in_a_folder_of_its_own() {
        let dir = std::env::temp_dir().join(format!("fv installer skyrim {}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let cbbe = zip_with(
            &dir,
            "Helga CBBE-180825-1-1779643359",
            &[
                ("Helga CBBE/Meshes/Fuse00/Helga/Helga_dress_0.nif", "a"),
                ("Helga CBBE/Meshes/Fuse00/Helga/Helga_dress_1.nif", "b"),
                ("Helga CBBE/Textures/Fuse00/Helga/Helga_d.dds", "c"),
                ("Helga CBBE/Helga.esp", "d"),
            ],
        );
        // under a Data folder, which is a DAZ library's folder name too
        let unp = zip_with(&dir, "Helga UNP-180826-1-1779643449", &[("Data/meshes/Fuse00/Helga/Helga_dress_1.nif", "e"), ("Data/textures/Fuse00/Helga/Helga_d.dds", "f")]);
        let store = Store::new(dir.join("assets"));
        let s = store.install(&[cbbe.clone(), unp], Options::default(), &mut |_| {});
        assert_eq!(s.installed.len(), 2, "{s:?}");
        assert!(s.failed.is_empty(), "{s:?}");
        let mut packages: Vec<(String, String)> = store.list().into_iter().map(|p| (p.name, p.kind)).collect();
        packages.sort();
        assert_eq!(packages, vec![("Helga CBBE".to_string(), "skyrim".to_string()), ("Helga UNP".to_string(), "skyrim".to_string())]);
        let lib = store.library();
        assert_eq!(fs::read_to_string(lib.join("Skyrim/Helga CBBE/meshes/Fuse00/Helga/Helga_dress_1.nif")).unwrap(), "b");
        assert_eq!(fs::read_to_string(lib.join("Skyrim/Helga UNP/meshes/Fuse00/Helga/Helga_dress_1.nif")).unwrap(), "e");
        assert!(lib.join("Skyrim/Helga CBBE/textures/Fuse00/Helga/Helga_d.dds").is_file());
        // the plugin isn't content here
        assert!(!lib.join("Skyrim/Helga CBBE/Helga.esp").exists());
        assert!(s.skipped.iter().any(|f| f.ends_with("Helga.esp")), "{:?}", s.skipped);
        // the same archive again is the package installed
        let again = store.install(std::slice::from_ref(&cbbe), Options::default(), &mut |_| {});
        assert_eq!(again.already_installed, vec!["Helga CBBE".to_string()], "{again:?}");
        // a second archive whose mod has the same name sits beside the first, under its own archive's name
        let other = zip_with(&dir, "Helga 3BA-180827-1-1779643500", &[("Helga CBBE/meshes/Fuse00/Helga/Helga_dress_1.nif", "g")]);
        let s = store.install(std::slice::from_ref(&other), Options::default(), &mut |_| {});
        assert_eq!(s.installed.iter().map(|i| i.name.as_str()).collect::<Vec<_>>(), vec!["Helga 3BA"], "{s:?}");
        assert_eq!(fs::read_to_string(lib.join("Skyrim/Helga 3BA/meshes/Fuse00/Helga/Helga_dress_1.nif")).unwrap(), "g");
        assert_eq!(fs::read_to_string(lib.join("Skyrim/Helga CBBE/meshes/Fuse00/Helga/Helga_dress_1.nif")).unwrap(), "b");
        // one version goes, the other stays
        let id = store.list().into_iter().find(|p| p.name == "Helga CBBE").unwrap().id;
        store.uninstall(&id).unwrap();
        assert!(!lib.join("Skyrim/Helga CBBE").exists());
        assert!(lib.join("Skyrim/Helga UNP/meshes/Fuse00/Helga/Helga_dress_1.nif").is_file());
        let _ = fs::remove_dir_all(&dir);
    }

    /// A real mod archive, installed into a throwaway library:
    /// `FV_SKYRIM_ARCHIVE=<file> cargo test --lib installs_a_real_skyrim_archive -- --ignored --nocapture`
    #[test]
    #[ignore]
    fn installs_a_real_skyrim_archive() {
        let Some(archive) = std::env::var_os("FV_SKYRIM_ARCHIVE").map(PathBuf::from) else { return };
        let dir = std::env::temp_dir().join(format!("fv installer real skyrim {}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        let store = Store::new(dir.join("assets"));
        let s = store.install(&[archive], Options::default(), &mut |line| println!("{line}"));
        println!("{s:#?}");
        for p in store.list() {
            println!("{} ({}): {} files", p.name, p.kind, p.files.len());
            for (rel, name) in skyrim::wearables(&p.files) {
                println!("  wear {name}: {rel}");
            }
        }
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn names_a_plain_archive_after_its_product() {
        assert_eq!(loose_name("Cai-DenimShorts_G9_8.1_G8F_341865"), "Cai Denim Shorts G9 8.1 G8F");
        assert_eq!(loose_name("autumn-leather-pants-for-g8f-g8-1f"), "Autumn Leather Pants for G8F G8.1F");
        assert_eq!(loose_name("dForce_TPRP_G8G8.1F_339068-Detracked"), "dForce TPRP G8G8.1F");
        assert_eq!(loose_name("3DLoki_Lots_O_Socks_G9_336951"), "3DLoki Lots O Socks G9");
        assert_eq!(loose_name("BasicLingerieSet_228155"), "Basic Lingerie Set");
        assert_eq!(loose_name("DTT Pointed Toe Extreme Platform Boots p1_337894"), "DTT Pointed Toe Extreme Platform Boots");
        assert_eq!(loose_name("Bunny Ultimate Suit for G9"), "Bunny Ultimate Suit for G9");
        assert_eq!(loose_name("2000 Legging for G8F and G8.1F"), "2000 Legging for G8F and G8.1F");
        assert_eq!(loose_name("back view pose pack for g9-Detracked"), "Back View Pose Pack for G9");
        assert_eq!(pretty_name("DW00000017-01_DWGleyforGenesis9"), "DW Gleyfor Genesis 9");
    }
}
