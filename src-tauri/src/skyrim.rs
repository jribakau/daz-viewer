//! Skyrim Special Edition mods, as the installer meets them: an archive or folder laid out as the
//! game's Data folder (`meshes/`, `textures/`, perhaps under a `Data/` of their own), or one with a
//! FOMOD installer (`fomod/ModuleConfig.xml`). A FOMOD's choices are made here without asking: what
//! it requires or recommends, else the first option of a group that must have one, and the summary
//! says which. Only what the viewer reads is installed, the meshes (.nif) and the textures, those
//! packed in the mod's `.bsa` archives too (bsa.rs); plugins, scripts and BodySlide projects are left
//! out. Each mod gets a folder of its
//! own under the library's `Skyrim/`, so two versions of one outfit (CBBE and UNP) sit side by side
//! and uninstall alone; the renderer looks for a texture in the mesh's own mod first, then in the
//! others installed there (figure/nif/nif_wear.cpp), as the game's one Data folder would have it.
//!
//! The game's own Data folder installs the same way, as a mod named after the game, with only what a
//! figure can wear and what that needs: its armour and clothes, the characters' bodies and skeletons,
//! and their textures. Everything else in it (the world, creatures, sounds) is passed over unlisted.

use quick_xml::events::Event;
use std::collections::{BTreeMap, HashMap};
use std::fs;
use std::path::{Component, Path, PathBuf};

/// The library folder Skyrim mods install into, each in a folder of its own.
pub const ROOT: &str = "Skyrim";

/// What the game's own Data folder installs as.
pub const GAME: &str = "Skyrim Special Edition";

/// How a folder holds a Skyrim mod.
#[derive(Debug, PartialEq)]
pub enum Layout {
    /// A FOMOD installer: its ModuleConfig.xml, and the folder its paths start from.
    Fomod { config: PathBuf, root: PathBuf },
    /// The mod's Data folder.
    Data(PathBuf),
}

/// What installing a mod places, by path under its Data folder ("meshes/…", "textures/…").
#[derive(Debug, Default)]
pub struct Plan {
    pub files: Vec<(PathBuf, String)>,
    /// The mod's other files, Data-relative (plugins, scripts, BodySlide projects).
    pub skipped: Vec<String>,
    /// Lines for the summary: the installer's choices, what was unpacked.
    pub notes: Vec<String>,
    /// The mod's packed archives (.bsa in its Data folder), which `unpack` reads.
    pub archives: Vec<PathBuf>,
    /// The game's own Data folder: only what `game_wanted` names is installed.
    pub game: bool,
    /// The name its FOMOD gives it.
    pub name: Option<String>,
    /// One source is placed at two paths, so it is copied rather than moved.
    pub shared_sources: bool,
}

fn child(dir: &Path, name: &str) -> Option<PathBuf> {
    fs::read_dir(dir).ok()?.filter_map(Result::ok).find(|e| e.file_name().to_string_lossy().eq_ignore_ascii_case(name)).map(|e| e.path())
}

fn has_ext(p: &Path, exts: &[&str]) -> bool {
    p.extension().is_some_and(|x| exts.iter().any(|e| x.eq_ignore_ascii_case(e)))
}

/// Files under `dir`, links not followed, a Mac's archive extras left out.
fn files_under(dir: &Path) -> impl Iterator<Item = walkdir::DirEntry> {
    walkdir::WalkDir::new(dir)
        .into_iter()
        .filter_entry(|e| !crate::installer::mac_junk(&e.file_name().to_string_lossy()))
        .filter_map(Result::ok)
        .filter(|e| e.file_type().is_file())
}

/// A folder laid out as the game's Data folder: `meshes/` holding a .nif, `textures/` holding a .dds,
/// or a packed archive beside its plugin.
fn is_data(dir: &Path) -> bool {
    let holds = |name: &str, ext: &str| child(dir, name).filter(|p| p.is_dir()).is_some_and(|p| files_under(&p).any(|e| has_ext(e.path(), &[ext])));
    let level: Vec<PathBuf> = fs::read_dir(dir).into_iter().flatten().filter_map(Result::ok).map(|e| e.path()).filter(|p| p.is_file()).collect();
    let packed = level.iter().any(|p| has_ext(p, &["bsa"])) && level.iter().any(|p| has_ext(p, &["esp", "esm", "esl"]));
    holds("meshes", "nif") || holds("textures", "dds") || packed
}

/// Whether `dir` holds a Skyrim mod, and how. None for anything else, a DAZ library among them.
pub fn detect(dir: &Path) -> Option<Layout> {
    if let Some(config) = child(dir, "fomod").filter(|p| p.is_dir()).and_then(|f| child(&f, "ModuleConfig.xml")).filter(|p| p.is_file()) {
        return Some(Layout::Fomod { config, root: dir.to_path_buf() });
    }
    if is_data(dir) {
        return Some(Layout::Data(dir.to_path_buf()));
    }
    child(dir, "data").filter(|p| p.is_dir() && is_data(p)).map(Layout::Data)
}

/// What installing the mod places, or why nothing can be.
pub fn plan(layout: &Layout) -> Result<Plan, String> {
    match layout {
        Layout::Data(data) => {
            // the game's own: its master file is there
            let game = child(data, "Skyrim.esm").is_some_and(|p| p.is_file());
            let mut plan = Plan { game, name: game.then(|| GAME.to_string()), ..Plan::default() };
            for e in files_under(data) {
                let Some(rel) = e.path().strip_prefix(data).ok().map(|r| r.to_string_lossy().replace('\\', "/")) else { continue };
                if game && rel.contains('/') && !game_wanted(&rel) {
                    continue;
                }
                keep(&mut plan, e.path().to_path_buf(), &rel);
            }
            if game {
                // the rest of a game isn't a list anyone reads
                plan.skipped.clear();
            }
            Ok(plan)
        }
        Layout::Fomod { config, root } => fomod(config, root),
    }
}

/// Where a file at `rel` (Data-relative) installs, when the viewer reads it: a mesh's .nif, a texture.
fn wanted(rel: &str) -> Option<String> {
    let (top, rest) = rel.split_once('/')?;
    let top = top.to_lowercase();
    let wanted = match top.as_str() {
        "meshes" => rest.to_lowercase().ends_with(".nif"),
        "textures" => true,
        _ => false,
    };
    wanted.then(|| format!("{top}/{rest}"))
}

/// Of the game's own files (Data-relative), what a figure can wear and what that needs: meshes and
/// textures under a folder named armor or clothes (the add-ons keep theirs under folders of their own
/// first), the characters' bodies, heads and skeletons, and the characters' textures. Not the copy of a
/// piece for the first person's view or the one lying on the ground, nor the faces baked for each of the
/// game's people.
fn game_wanted(rel: &str) -> bool {
    let l = rel.to_lowercase();
    let (dirs, file) = l.rsplit_once('/').unwrap_or(("", &l));
    let worn = dirs.split('/').any(|s| s == "armor" || s == "clothes");
    if l.starts_with("meshes/") {
        let stem = file.strip_suffix(".nif").unwrap_or(file);
        let other_view = stem.starts_with("1stperson") || stem.ends_with("gnd") || stem.ends_with("go");
        return (worn && !other_view) || l.starts_with("meshes/actors/character/character assets/");
    }
    l.starts_with("textures/") && (worn || (l.starts_with("textures/actors/character/") && !dirs.split('/').any(|s| s == "facegendata")))
}

/// Keeps a file at `rel` (Data-relative) when the viewer reads it; a packed archive in the Data folder
/// itself is kept for `unpack`.
fn keep(plan: &mut Plan, src: PathBuf, rel: &str) {
    if let Some(to) = wanted(rel) {
        plan.files.push((src, to));
        return;
    }
    if !rel.contains('/') && rel.to_lowercase().ends_with(".bsa") {
        plan.archives.push(src);
    }
    plan.skipped.push(rel.to_string());
}

/// Adds what the viewer reads of the plan's packed archives: each such file unpacked under `into`
/// (a folder of ours, made here) and planned as a loose one. A loose file wins over a packed one, as
/// in the game, and of two archives the first by name. `dry` lists them without unpacking. An archive
/// that can't be read, or a file in one, is a line in the notes and not an error. `cancelled` is asked
/// between files; Err(`crate::installer::CANCELLED`) when it says yes. `report` is told each archive
/// as its files start to unpack.
pub fn unpack(plan: &mut Plan, into: &Path, dry: bool, cancelled: &dyn Fn() -> bool, report: &mut dyn FnMut(&str)) -> Result<(), String> {
    let mut archives = std::mem::take(&mut plan.archives);
    archives.sort_by_key(|p| p.file_name().map(|n| n.to_string_lossy().to_lowercase()));
    let mut have: std::collections::HashSet<String> = plan.files.iter().map(|(_, rel)| rel.to_lowercase()).collect();
    let (mut all_placed, mut from) = (0usize, 0usize);
    for (i, path) in archives.iter().enumerate() {
        let name = path.file_name().map_or_else(String::new, |n| n.to_string_lossy().into_owned());
        let archive = match crate::bsa::open(path) {
            Ok(a) => a,
            Err(e) => {
                plan.notes.push(format!("{name} couldn't be unpacked ({e}): what is in it isn't installed"));
                continue;
            }
        };
        let (mut placed, mut failed, mut first) = (0usize, 0usize, String::new());
        for entry in &archive.entries {
            // a name can't lead out of the folder it is written under
            let Some(to) = clean_rel(&entry.rel).and_then(|rel| wanted(&rel)) else { continue };
            if plan.game && !game_wanted(&to) {
                continue;
            }
            if !have.insert(to.to_lowercase()) {
                continue;
            }
            if placed + failed == 0 {
                report(&name);
            }
            if cancelled() {
                return Err(crate::installer::CANCELLED.to_string());
            }
            let dest = into.join(i.to_string()).join(&to);
            if !dry {
                let written = archive
                    .read(entry)
                    .and_then(|bytes| fs::create_dir_all(dest.parent().unwrap_or(into)).and_then(|_| fs::write(&dest, bytes)).map_err(|e| e.to_string()));
                if let Err(e) = written {
                    have.remove(&to.to_lowercase());
                    failed += 1;
                    if first.is_empty() {
                        first = format!("{to}: {e}");
                    }
                    continue;
                }
            }
            plan.files.push((dest, to));
            placed += 1;
        }
        if failed > 0 {
            plan.notes.push(format!("{failed} of the files packed in {name} couldn't be unpacked ({first})"));
        }
        all_placed += placed;
        from += usize::from(placed > 0);
        // the game has a hundred archives and more: one line for them all, below
        if plan.game {
            continue;
        }
        if placed > 0 {
            plan.notes.push(format!("{placed} of its files came packed in {name}"));
        } else if failed == 0 {
            plan.notes.push(format!("{name} holds no meshes or textures the mod doesn't have loose"));
        }
    }
    if plan.game {
        plan.notes.push(format!(
            "what a figure can wear of the game's own: {all_placed} files from {from} of its {} archives (armour, clothes, the characters' bodies and their textures)",
            archives.len()
        ));
    }
    Ok(())
}

/// The mod's name from where it was found: the innermost folder that isn't its Data folder, else
/// the archive's name with Nexus's numbers taken off ("Helga-180825-1-1779643359.7z" is "Helga").
pub fn mod_name(label: &str) -> String {
    let parts: Vec<&str> = label.split('/').filter(|p| !p.is_empty()).collect();
    let folder = parts.iter().rev().take_while(|p| !crate::installer::is_archive(p)).find(|p| !p.eq_ignore_ascii_case("data") && !p.eq_ignore_ascii_case("fomod"));
    if let Some(f) = folder {
        return f.trim().to_string();
    }
    let archive = parts.iter().rev().find(|p| crate::installer::is_archive(p)).copied().unwrap_or(label);
    let stem = archive.rsplit_once('.').map_or(archive, |(s, _)| s);
    nexus_stem(stem).to_string()
}

/// What the mod came in, to tell two of one name apart: the innermost archive's name with Nexus's
/// numbers taken off, else the folder it was installed from.
pub fn origin_name(label: &str) -> String {
    let parts: Vec<&str> = label.split('/').filter(|p| !p.is_empty()).collect();
    match parts.iter().rev().find(|p| crate::installer::is_archive(p)) {
        Some(a) => nexus_stem(a.rsplit_once('.').map_or(a, |(s, _)| s)).to_string(),
        None => parts.first().map_or(label, |p| p).trim().to_string(),
    }
}

/// A Nexus download's name without its mod id, version and upload time:
/// "Outfit SE-180825-1-2-1779643359" is "Outfit SE". A name without the upload time is left alone.
fn nexus_stem(stem: &str) -> &str {
    let mut parts: Vec<&str> = stem.split('-').collect();
    let stamp = parts.last().is_some_and(|p| p.len() >= 9 && p.chars().all(|c| c.is_ascii_digit()));
    if !stamp || parts.len() < 3 {
        return stem.trim();
    }
    parts.pop();
    // the mod id and the version's numbers, back to the name
    while parts.len() > 1 && parts.last().is_some_and(|p| !p.is_empty() && p.chars().all(|c| c.is_ascii_digit())) {
        parts.pop();
    }
    let kept: usize = parts.iter().map(|p| p.len() + 1).sum::<usize>() - 1;
    stem[..kept].trim()
}

/// A folder name Windows takes for `name`: no reserved characters, no trailing dot or space.
pub fn folder_name(name: &str) -> String {
    let mut s: String = name.chars().map(|c| if c.is_control() || "<>:\"/\\|?*".contains(c) { '_' } else { c }).collect();
    s = s.chars().take(80).collect::<String>().trim().trim_end_matches(['.', ' ']).to_string();
    let reserved = ["con", "prn", "aux", "nul", "com1", "com2", "com3", "com4", "lpt1", "lpt2", "lpt3"];
    if s.is_empty() || reserved.contains(&s.to_lowercase().as_str()) {
        s = format!("Mod {s}").trim().to_string();
    }
    s
}

/// The meshes of installed mods (library paths among `files`) a figure can wear, each with a name:
/// one of each `_0`/`_1` pair (the `_1`, the fuller body BodySlide builds, as the game shows at weight
/// 100), not the first-person arms (`_fp`, `1stperson`) nor the piece lying on the ground (`go_`,
/// `_gnd`), and nothing of the actors' own (`meshes/actors/`: bodies, skeletons, creatures).
pub fn wearables(files: &[String]) -> Vec<(String, String)> {
    let lower: std::collections::HashSet<String> = files.iter().map(|f| f.to_lowercase()).collect();
    let out = files
        .iter()
        .filter_map(|f| {
            // cut from `f` itself: lowercasing changes some characters' lengths ('İ'), so offsets in a
            // lowercase copy don't fall on `f`'s characters
            let l = f.to_lowercase();
            let inner = l.strip_prefix(&format!("{}/", ROOT.to_lowercase()))?.split_once('/')?.1;
            let nif = f.len() > 4 && f.is_char_boundary(f.len() - 4) && f[f.len() - 4..].eq_ignore_ascii_case(".nif");
            if !nif || !inner.starts_with("meshes/") || inner.starts_with("meshes/actors/") {
                return None;
            }
            let slash = f.rfind('/')? + 1;
            let stem_l = f[slash..f.len() - 4].to_lowercase();
            let dir_l = f[..slash].to_lowercase();
            let other_view = stem_l.starts_with("1stperson") || stem_l.split(['_', ' ', '-']).any(|t| matches!(t, "fp" | "1st" | "1stperson" | "go" | "gnd" | "ground"));
            if other_view {
                return None;
            }
            if stem_l.strip_suffix("_0").is_some_and(|base| lower.contains(&format!("{dir_l}{base}_1.nif"))) {
                return None;
            }
            let stem = &f[slash..f.len() - 4];
            let name = stem.strip_suffix("_1").or_else(|| stem.strip_suffix("_0")).unwrap_or(stem).replace('_', " ");
            Some((f.clone(), name.split_whitespace().collect::<Vec<_>>().join(" ")))
        })
        .collect::<Vec<_>>();
    // names alike within one mod (the game's own "cuirass" in every set's folder) are told apart by the
    // folders they are in: "iron f cuirass"
    let key = |rel: &str, name: &str| (rel.split('/').nth(1).unwrap_or("").to_lowercase(), name.to_lowercase());
    let mut count: HashMap<(String, String), usize> = HashMap::new();
    for (rel, name) in &out {
        *count.entry(key(rel, name)).or_default() += 1;
    }
    let mut out = out;
    for (rel, name) in out.iter_mut() {
        if count[&key(rel, name)] < 2 {
            continue;
        }
        let parts: Vec<&str> = rel.split('/').collect();
        let set: Vec<&str> = parts[3.min(parts.len())..parts.len() - 1].iter().copied().filter(|s| !s.eq_ignore_ascii_case("armor") && !s.eq_ignore_ascii_case("clothes")).collect();
        if !set.is_empty() {
            *name = format!("{} {name}", set.join(" "));
        }
    }
    out
}

// ---------------------------------------------------------------------------------------------
// FOMOD

/// An element of the installer's XML: lowercase names, attributes by lowercase key.
#[derive(Debug, Default)]
struct El {
    name: String,
    attrs: HashMap<String, String>,
    children: Vec<El>,
    text: String,
}

impl El {
    fn child(&self, name: &str) -> Option<&El> {
        self.children.iter().find(|c| c.name == name)
    }
    fn all<'a>(&'a self, name: &'a str) -> impl Iterator<Item = &'a El> + 'a {
        self.children.iter().filter(move |c| c.name == name)
    }
    fn attr(&self, key: &str) -> Option<&str> {
        self.attrs.get(key).map(String::as_str)
    }
    /// `children` in the order the installer shows them: by name unless the `order` says otherwise.
    fn ordered<'a>(&'a self, name: &'a str) -> Vec<&'a El> {
        let mut out: Vec<&El> = self.all(name).collect();
        match self.attr("order").map(str::to_lowercase).as_deref() {
            Some("explicit") => {}
            Some("descending") => out.sort_by_key(|e| std::cmp::Reverse(e.attr("name").unwrap_or("").to_lowercase())),
            _ => out.sort_by_key(|e| e.attr("name").unwrap_or("").to_lowercase()),
        }
        out
    }
}

fn parse_xml(xml: &str) -> Option<El> {
    let mut reader = quick_xml::Reader::from_str(xml);
    reader.config_mut().check_end_names = false;
    let element = |e: &quick_xml::events::BytesStart| El {
        name: e.local_name().as_ref().to_lowercase(),
        attrs: e
            .attributes()
            .with_checks(false)
            .filter_map(Result::ok)
            .map(|a| {
                let value = a.normalized_value(quick_xml::XmlVersion::Implicit1_0).map_or_else(|_| a.value.to_string(), |v| v.into_owned());
                (a.key.local_name().as_ref().to_lowercase(), value)
            })
            .collect(),
        ..El::default()
    };
    let mut stack: Vec<El> = vec![El::default()];
    loop {
        match reader.read_event() {
            Ok(Event::Start(e)) => stack.push(element(&e)),
            Ok(Event::Empty(e)) => {
                let el = element(&e);
                stack.last_mut()?.children.push(el);
            }
            Ok(Event::End(_)) if stack.len() > 1 => {
                let el = stack.pop()?;
                stack.last_mut()?.children.push(el);
            }
            Ok(Event::Text(t)) => {
                if let Some(top) = stack.last_mut() {
                    top.text.push_str(&t.xml_content(quick_xml::XmlVersion::Implicit1_0));
                }
            }
            Ok(Event::CData(t)) => {
                if let Some(top) = stack.last_mut() {
                    top.text.push_str(&t.xml_content(quick_xml::XmlVersion::Implicit1_0));
                }
            }
            // `&amp;` and its kind come apart from the text around them
            Ok(Event::GeneralRef(r)) => {
                let name = r.xml_content(quick_xml::XmlVersion::Implicit1_0);
                let c = r.resolve_char_ref().ok().flatten().or(match name.as_ref() {
                    "amp" => Some('&'),
                    "lt" => Some('<'),
                    "gt" => Some('>'),
                    "quot" => Some('"'),
                    "apos" => Some('\''),
                    _ => None,
                });
                if let Some(top) = stack.last_mut() {
                    match c {
                        Some(c) => top.text.push(c),
                        None => top.text.push_str(&format!("&{name};")),
                    }
                }
            }
            Ok(Event::Eof) | Err(_) => break,
            _ => {}
        }
    }
    // an element left open at a fault closes where the file stops
    while stack.len() > 1 {
        let el = stack.pop()?;
        stack.last_mut()?.children.push(el);
    }
    stack.pop()?.children.into_iter().next()
}

fn read_text(path: &Path) -> Option<String> {
    let bytes = fs::read(path).ok()?;
    if let Some(rest) = bytes.strip_prefix(&[0xfe, 0xff]) {
        let units: Vec<u16> = rest.chunks_exact(2).map(|c| u16::from_be_bytes([c[0], c[1]])).collect();
        return Some(String::from_utf16_lossy(&units));
    }
    Some(crate::installer::decode_text(&bytes))
}

/// The flags the choices set, by lowercase name, values lowercase.
type Flags = HashMap<String, String>;

/// Whether a `dependencies` (or `visible`) element holds. A plugin file the game would have isn't
/// here: one asked to be active or inactive isn't, one asked to be missing is.
fn holds(deps: &El, flags: &Flags) -> bool {
    let or = deps.attr("operator").is_some_and(|o| o.eq_ignore_ascii_case("or"));
    let mut results = deps.children.iter().filter_map(|c| match c.name.as_str() {
        "flagdependency" => {
            let have = flags.get(&c.attr("flag").unwrap_or("").to_lowercase()).map_or("", String::as_str);
            Some(have == c.attr("value").unwrap_or("").to_lowercase())
        }
        "filedependency" => Some(c.attr("state").is_some_and(|s| s.eq_ignore_ascii_case("missing"))),
        "dependencies" => Some(holds(c, flags)),
        "gamedependency" | "fommdependency" | "fomoddependency" | "fosedependency" => Some(true),
        _ => None,
    });
    if or {
        results.any(|r| r)
    } else {
        results.all(|r| r)
    }
}

/// A plugin's type for the flags set so far, lowercase: required, recommended, optional, couldbeusable, notusable.
fn plugin_type(plugin: &El, flags: &Flags) -> String {
    let Some(td) = plugin.child("typedescriptor") else { return "optional".into() };
    if let Some(t) = td.child("type").and_then(|t| t.attr("name")) {
        return t.to_lowercase();
    }
    if let Some(dt) = td.child("dependencytype") {
        for p in dt.child("patterns").into_iter().flat_map(|ps| ps.all("pattern")) {
            if p.child("dependencies").is_none_or(|d| holds(d, flags)) {
                if let Some(t) = p.child("type").and_then(|t| t.attr("name")) {
                    return t.to_lowercase();
                }
            }
        }
        if let Some(t) = dt.child("defaulttype").and_then(|t| t.attr("name")) {
            return t.to_lowercase();
        }
    }
    "optional".into()
}

/// A file or folder entry of the installer: what to copy where, in which order.
struct Op<'a> {
    el: &'a El,
    priority: i64,
}

fn ops<'a>(files: Option<&'a El>, out: &mut Vec<Op<'a>>) {
    for el in files.into_iter().flat_map(|f| f.children.iter()) {
        if el.name == "file" || el.name == "folder" {
            out.push(Op { el, priority: el.attr("priority").and_then(|p| p.trim().parse().ok()).unwrap_or(0) });
        }
    }
}

/// `rel` with forward slashes and no way out of the folder it is joined to; "" for the folder itself.
fn clean_rel(rel: &str) -> Option<String> {
    let mut parts = Vec::new();
    for c in Path::new(&rel.replace('\\', "/")).components() {
        match c {
            Component::Normal(s) => parts.push(s.to_string_lossy().into_owned()),
            Component::CurDir => {}
            _ => return None,
        }
    }
    Some(parts.join("/"))
}

fn join(dir: &str, rest: &str) -> String {
    match (dir.is_empty(), rest.is_empty()) {
        (true, _) => rest.to_string(),
        (_, true) => dir.to_string(),
        _ => format!("{dir}/{rest}"),
    }
}

fn fomod(config: &Path, root: &Path) -> Result<Plan, String> {
    let text = read_text(config).ok_or("its installer (fomod/ModuleConfig.xml) can't be read")?;
    let doc = parse_xml(&text).filter(|d| d.name == "config").ok_or("its installer (fomod/ModuleConfig.xml) isn't one this reads")?;
    let mut plan = Plan::default();
    let info = config.parent().and_then(|f| child(f, "info.xml")).and_then(|p| read_text(&p)).and_then(|t| parse_xml(&t));
    plan.name = info
        .as_ref()
        .and_then(|i| i.child("name"))
        .map(|n| n.text.trim().to_string())
        .or_else(|| doc.child("modulename").map(|n| n.text.trim().to_string()))
        .filter(|n| !n.is_empty());

    let mut flags = Flags::new();
    let mut chosen_ops: Vec<Op> = Vec::new();
    ops(doc.child("requiredinstallfiles"), &mut chosen_ops);
    for step in doc.child("installsteps").map(|s| s.ordered("installstep")).unwrap_or_default() {
        if let Some(visible) = step.child("visible") {
            let deps = visible.child("dependencies").unwrap_or(visible);
            if !holds(deps, &flags) {
                continue;
            }
        }
        for group in step.child("optionalfilegroups").map(|g| g.ordered("group")).unwrap_or_default() {
            let plugins = group.child("plugins").map(|p| p.ordered("plugin")).unwrap_or_default();
            let typed: Vec<(&El, String)> = plugins.iter().map(|p| (*p, plugin_type(p, &flags))).filter(|(_, t)| t != "notusable").collect();
            let kind = group.attr("type").unwrap_or("SelectAny").to_lowercase();
            let one = kind == "selectexactlyone" || kind == "selectatmostone";
            let mut chosen: Vec<&El> = if kind == "selectall" {
                typed.iter().map(|(p, _)| *p).collect()
            } else {
                let mut c: Vec<&El> = typed.iter().filter(|(_, t)| t == "required").map(|(p, _)| *p).collect();
                c.extend(typed.iter().filter(|(_, t)| t == "recommended").map(|(p, _)| *p));
                c
            };
            if one {
                chosen.truncate(1);
            }
            if chosen.is_empty() && (kind == "selectexactlyone" || kind == "selectatleastone") {
                chosen.extend(typed.first().map(|(p, _)| *p));
            }
            // a choice among several is told, with what else there was
            if typed.len() > 1 && kind != "selectall" {
                let name = |p: &El| p.attr("name").unwrap_or("?").trim().to_string();
                let took: Vec<String> = chosen.iter().map(|p| name(p)).collect();
                let others: Vec<String> = typed.iter().filter(|(p, _)| !chosen.iter().any(|c| std::ptr::eq(*c, *p))).map(|(p, _)| name(p)).collect();
                let group_name = group.attr("name").unwrap_or("").trim();
                let took = if took.is_empty() { "none".to_string() } else { took.join(", ") };
                plan.notes.push(format!("its installer's \"{group_name}\": installed {took} (not {})", others.join(", ")));
            }
            for p in chosen {
                for f in p.child("conditionflags").into_iter().flat_map(|c| c.all("flag")) {
                    flags.insert(f.attr("name").unwrap_or("").to_lowercase(), f.text.trim().to_lowercase());
                }
                ops(p.child("files"), &mut chosen_ops);
            }
        }
    }
    for pattern in doc.child("conditionalfileinstalls").and_then(|c| c.child("patterns")).into_iter().flat_map(|p| p.all("pattern")) {
        if pattern.child("dependencies").is_none_or(|d| holds(d, &flags)) {
            ops(pattern.child("files"), &mut chosen_ops);
        }
    }

    // what the archive has, by lowercase path: installers name their files in whatever case
    let mut present: Vec<(String, String, PathBuf)> = Vec::new();
    for e in files_under(root) {
        let Some(rel) = e.path().strip_prefix(root).ok().map(|r| r.to_string_lossy().replace('\\', "/")) else { continue };
        if rel.to_lowercase().starts_with("fomod/") {
            continue;
        }
        present.push((rel.to_lowercase(), rel, e.path().to_path_buf()));
    }
    let by_lower: HashMap<&str, usize> = present.iter().enumerate().map(|(i, (l, _, _))| (l.as_str(), i)).collect();

    // the higher priority goes last, written over what the lower placed at the same path
    chosen_ops.sort_by_key(|o| o.priority);
    let mut placed: BTreeMap<String, (usize, String)> = BTreeMap::new();
    let mut missing = 0;
    for op in &chosen_ops {
        let Some(source) = op.el.attr("source").and_then(clean_rel) else { continue };
        let destination = match op.el.attr("destination") {
            Some(d) => match clean_rel(d) {
                Some(d) => Some(d),
                None => continue,
            },
            None => None,
        };
        let source_l = source.to_lowercase();
        if op.el.name == "folder" {
            let dest = destination.unwrap_or_else(|| source.clone());
            let mut any = false;
            // what follows the source's folders, counted in folders: a lowercase copy's byte offsets
            // don't fall on the path's own characters
            let depth = source.split('/').count();
            for (i, (l, rel, _)) in present.iter().enumerate() {
                let rest = if source_l.is_empty() {
                    Some(rel.as_str())
                } else if l.starts_with(&format!("{source_l}/")) {
                    rel.splitn(depth + 1, '/').nth(depth)
                } else {
                    None
                };
                if let Some(rest) = rest {
                    let d = join(&dest, rest);
                    placed.insert(d.to_lowercase(), (i, d));
                    any = true;
                }
            }
            if !any {
                missing += 1;
            }
        } else {
            let Some(&i) = by_lower.get(source_l.as_str()) else {
                missing += 1;
                continue;
            };
            let file_name = source.rsplit('/').next().unwrap_or(&source).to_string();
            let d = match destination {
                None => source.clone(),
                Some(d) if d.is_empty() => file_name,
                Some(d) if op.el.attr("destination").is_some_and(|raw| raw.ends_with(['/', '\\'])) => join(&d, &file_name),
                Some(d) => d,
            };
            placed.insert(d.to_lowercase(), (i, d));
        }
    }
    if missing > 0 {
        plan.notes.push(format!("{missing} of the files its installer lists aren't in the archive"));
    }
    let mut uses: HashMap<usize, usize> = HashMap::new();
    for (i, dest) in placed.into_values() {
        *uses.entry(i).or_default() += 1;
        keep(&mut plan, present[i].2.clone(), &dest);
    }
    plan.shared_sources = uses.values().any(|&n| n > 1);
    if chosen_ops.is_empty() {
        return Err("its installer installs nothing without choices this can't make".into());
    }
    Ok(plan)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn tree(root: &Path, files: &[&str]) {
        let _ = fs::remove_dir_all(root);
        for f in files {
            let p = root.join(f);
            fs::create_dir_all(p.parent().unwrap()).unwrap();
            fs::write(p, f.as_bytes()).unwrap();
        }
    }

    fn rels(plan: &Plan) -> Vec<String> {
        let mut out: Vec<String> = plan.files.iter().map(|(_, r)| r.clone()).collect();
        out.sort();
        out
    }

    #[test]
    fn a_data_folder_is_its_meshes_and_textures() {
        let root = std::env::temp_dir().join(format!("fv skyrim data {}", std::process::id()));
        tree(&root, &["Mod/Meshes/Armor/Dress_1.nif", "Mod/Meshes/Armor/Dress.tri", "Mod/Textures/Armor/Dress_d.dds", "Mod/Mod.esp", "Mod/readme.txt"]);
        // a wrapper folder isn't the mod; the folder holding meshes/ is
        assert_eq!(detect(&root), None);
        let layout = detect(&root.join("Mod")).unwrap();
        assert_eq!(layout, Layout::Data(root.join("Mod")));
        let plan = plan(&layout).unwrap();
        assert_eq!(rels(&plan), vec!["meshes/Armor/Dress_1.nif", "textures/Armor/Dress_d.dds"]);
        let mut skipped = plan.skipped.clone();
        skipped.sort();
        assert_eq!(skipped, vec!["Meshes/Armor/Dress.tri", "Mod.esp", "readme.txt"]);

        // under a Data folder of its own; a DAZ library's data/ is not one
        tree(&root, &["Mod/Data/meshes/a.nif", "Daz/data/DAZ 3D/x.dsf", "Daz/People/x.duf"]);
        assert_eq!(detect(&root.join("Mod")), Some(Layout::Data(root.join("Mod/Data"))));
        assert_eq!(detect(&root.join("Daz")), None);

        // packed, with nothing loose: its archive is the plan's to unpack; one that isn't an archive is told
        tree(&root, &["Mod/Mod.esp", "Mod/Mod.bsa"]);
        let mut plan = super::plan(&detect(&root.join("Mod")).unwrap()).unwrap();
        assert!(plan.files.is_empty());
        assert_eq!(plan.archives, vec![root.join("Mod").join("Mod.bsa")]);
        unpack(&mut plan, &root.join("unpacked"), false, &|| false, &mut |_| {}).unwrap();
        assert!(plan.files.is_empty());
        assert!(plan.notes[0].contains("Mod.bsa") && plan.notes[0].contains("couldn't be unpacked"), "{:?}", plan.notes);
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn a_mods_packed_archives_are_unpacked_beside_its_loose_files() {
        use crate::bsa::tests::{archive, stored_frame, Packed};
        let root = std::env::temp_dir().join(format!("fv skyrim packed {}", std::process::id()));
        tree(&root, &["Mod/Mod.esp", "Mod/meshes/armor/test/dress_1.nif"]);
        let meshes = archive(
            105,
            false,
            &[
                Packed { folder: "meshes\\armor\\test", name: "dress_1.nif", data: b"packed", stored: None },
                Packed { folder: "meshes\\armor\\test", name: "boots_1.nif", data: b"boots", stored: Some(stored_frame(b"boots")) },
                Packed { folder: "meshes\\armor\\test", name: "boots.tri", data: b"tri", stored: None },
                Packed { folder: "scripts", name: "quest.pex", data: b"pex", stored: None },
                Packed { folder: "..\\..\\textures", name: "out.dds", data: b"out", stored: None },
            ],
        );
        let textures = archive(105, true, &[Packed { folder: "textures\\armor\\test", name: "dress_d.dds", data: b"dds", stored: Some(stored_frame(b"dds")) }]);
        fs::write(root.join("Mod/Mod.bsa"), meshes).unwrap();
        fs::write(root.join("Mod/Mod - Textures.bsa"), textures).unwrap();

        let layout = detect(&root.join("Mod")).unwrap();
        let mut dry = plan(&layout).unwrap();
        assert_eq!(dry.archives.len(), 2);
        unpack(&mut dry, &root.join("unpacked"), true, &|| false, &mut |_| {}).unwrap();
        assert_eq!(rels(&dry), vec!["meshes/armor/test/boots_1.nif", "meshes/armor/test/dress_1.nif", "textures/armor/test/dress_d.dds"]);
        assert!(!root.join("unpacked").exists(), "a dry run unpacks nothing");

        let mut plan = plan(&layout).unwrap();
        let mut told = Vec::new();
        unpack(&mut plan, &root.join("unpacked"), false, &|| false, &mut |name| told.push(name.to_string())).unwrap();
        assert_eq!(told, vec!["Mod - Textures.bsa", "Mod.bsa"]);
        assert_eq!(rels(&plan), vec!["meshes/armor/test/boots_1.nif", "meshes/armor/test/dress_1.nif", "textures/armor/test/dress_d.dds"]);
        let read = |rel: &str| fs::read(&plan.files.iter().find(|(_, r)| r == rel).unwrap().0).unwrap();
        // the loose dress, not the packed one; the packed boots and texture as they unpack
        assert_eq!(read("meshes/armor/test/dress_1.nif"), b"Mod/meshes/armor/test/dress_1.nif");
        assert_eq!(read("meshes/armor/test/boots_1.nif"), b"boots");
        assert_eq!(read("textures/armor/test/dress_d.dds"), b"dds");
        // every unpacked file is under the folder given, whatever the archive names it
        for (src, rel) in &plan.files {
            assert!(src.starts_with(root.join("unpacked")) || src.starts_with(root.join("Mod")), "{rel} at {src:?}");
        }
        assert!(!root.join("textures").exists());
        assert!(plan.notes.iter().any(|n| n.contains("1 of its files came packed in Mod.bsa")), "{:?}", plan.notes);
        assert!(plan.notes.iter().any(|n| n.contains("1 of its files came packed in Mod - Textures.bsa")), "{:?}", plan.notes);

        // stopped: an error the installer knows as Cancel
        let mut stopped = super::plan(&layout).unwrap();
        assert_eq!(unpack(&mut stopped, &root.join("unpacked 2"), false, &|| true, &mut |_| {}), Err(crate::installer::CANCELLED.to_string()));
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn the_games_own_data_installs_what_a_figure_can_wear() {
        use crate::bsa::tests::{archive, Packed};
        let root = std::env::temp_dir().join(format!("fv skyrim game {}", std::process::id()));
        tree(
            &root,
            &[
                "Game/Data/Skyrim.esm",
                "Game/Data/meshes/armor/iron/f/cuirass_1.nif",
                "Game/Data/meshes/architecture/whiterun/wall.nif",
                "Game/Data/textures/armor/iron/cuirass.dds",
                "Game/Data/textures/landscape/dirt.dds",
                "Game/Data/video/intro.bik",
            ],
        );
        let file = |folder: &'static str, name: &'static str| Packed { folder, name, data: b"x", stored: None };
        let packed = archive(
            105,
            false,
            &[
                file(r"meshes\armor\steel\f", "cuirass_1.nif"),
                file(r"meshes\armor\steel\f", "cuirass_0.nif"),
                file(r"meshes\armor\steel\f", "cuirassgnd.nif"),
                file(r"meshes\armor\steel\f", "1stpersoncuirass_1.nif"),
                file(r"meshes\clothes\farmclothes01", "bootsgo.nif"),
                file(r"meshes\clothes\farmclothes01", "torsof_1.nif"),
                file(r"meshes\dlc01\armor\dawnguard\f", "cuirass_1.nif"),
                file(r"meshes\actors\character\character assets", "femalebody_1.nif"),
                file(r"meshes\actors\character\facegendata\facegeom\skyrim.esm", "00013bb0.nif"),
                file(r"meshes\actors\draugr\character assets", "draugr.nif"),
                file(r"meshes\clutter\common", "bucket.nif"),
                file(r"textures\actors\character\female", "femalebody_1.dds"),
                file(r"textures\actors\character\facegendata\facetint\skyrim.esm", "00013bb0.dds"),
                file(r"textures\clothes\farmclothes01", "farmclothes.dds"),
                file(r"textures\dlc01\armor\dawnguard", "dawnguard.dds"),
                file(r"textures\sky", "clouds.dds"),
                file(r"sound\fx", "wind.wav"),
            ],
        );
        fs::write(root.join("Game/Data/Skyrim - Meshes0.bsa"), packed).unwrap();
        fs::write(root.join("Game/Data/Skyrim - Sounds.bsa"), archive(105, false, &[file(r"sound\voice", "hello.fuz")])).unwrap();

        // the game's folder, or its Data folder
        let layout = detect(&root.join("Game")).unwrap();
        assert_eq!(layout, Layout::Data(root.join("Game/Data")));
        let mut plan = plan(&layout).unwrap();
        assert_eq!(plan.name.as_deref(), Some(GAME));
        assert!(plan.skipped.is_empty(), "{:?}", plan.skipped);
        assert_eq!(rels(&plan), vec!["meshes/armor/iron/f/cuirass_1.nif", "textures/armor/iron/cuirass.dds"]);
        unpack(&mut plan, &root.join("unpacked"), false, &|| false, &mut |_| {}).unwrap();
        assert_eq!(
            rels(&plan),
            vec![
                "meshes/actors/character/character assets/femalebody_1.nif",
                "meshes/armor/iron/f/cuirass_1.nif",
                "meshes/armor/steel/f/cuirass_0.nif",
                "meshes/armor/steel/f/cuirass_1.nif",
                "meshes/clothes/farmclothes01/torsof_1.nif",
                "meshes/dlc01/armor/dawnguard/f/cuirass_1.nif",
                "textures/actors/character/female/femalebody_1.dds",
                "textures/armor/iron/cuirass.dds",
                "textures/clothes/farmclothes01/farmclothes.dds",
                "textures/dlc01/armor/dawnguard/dawnguard.dds",
            ]
        );
        assert_eq!(plan.notes.len(), 1, "{:?}", plan.notes);
        assert!(plan.notes[0].contains("8 files from 1 of its 2 archives"), "{:?}", plan.notes);

        // listed, each "cuirass" is told apart by its set
        let installed: Vec<String> = plan.files.iter().map(|(_, rel)| format!("Skyrim/{GAME}/{rel}")).collect();
        let mut names: Vec<String> = wearables(&installed).into_iter().map(|(_, n)| n).collect();
        names.sort();
        assert_eq!(names, vec!["dlc01 dawnguard f cuirass", "iron f cuirass", "steel f cuirass", "torsof"]);
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn names_come_from_the_folder_or_the_nexus_download() {
        assert_eq!(mod_name("LDD - Gothic Helga CBBE 4K-180825-1-1779643359.7z/LDD - Gothic Helga CBBE 4K"), "LDD - Gothic Helga CBBE 4K");
        assert_eq!(mod_name("Outfit SE-180825-1-2-1779643359.7z"), "Outfit SE");
        assert_eq!(mod_name("Outfit SE-180825-1-2-1779643359.7z/Data"), "Outfit SE");
        assert_eq!(mod_name("Bundle.zip/Outfit-3.7z"), "Outfit-3");
        assert_eq!(mod_name("My Mods/Helga"), "Helga");
        assert_eq!(origin_name("Helga UNP-180826-1-1779643449.7z/Helga"), "Helga UNP");
        assert_eq!(origin_name("My Mods/Helga"), "My Mods");
        assert_eq!(folder_name("A: B? <C>. "), "A_ B_ _C_");
        assert_eq!(folder_name("con"), "Mod con");
    }

    const CONFIG: &str = r#"<?xml version="1.0" encoding="UTF-16"?>
<config xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">
  <moduleName>Fancy Dress</moduleName>
  <requiredInstallFiles>
    <folder source="00 Core" destination="" />
  </requiredInstallFiles>
  <installSteps order="Explicit">
    <installStep name="Body">
      <optionalFileGroups order="Explicit">
        <group name="Body type" type="SelectExactlyOne">
          <plugins order="Explicit">
            <plugin name="3BA">
              <files><folder source="01 3BA\Meshes" destination="meshes" /></files>
              <conditionFlags><flag name="Body">3BA</flag></conditionFlags>
              <typeDescriptor><type name="Optional"/></typeDescriptor>
            </plugin>
            <plugin name="CBBE">
              <files><folder source="01 CBBE\meshes" destination="meshes" /></files>
              <conditionFlags><flag name="Body">CBBE</flag></conditionFlags>
              <typeDescriptor><type name="Optional"/></typeDescriptor>
            </plugin>
          </plugins>
        </group>
        <group name="Extras" type="SelectAny">
          <plugins>
            <plugin name="Zz Gloves"><files><file source="extras\gloves_1.nif" destination="meshes\fancy\gloves_1.nif"/></files><typeDescriptor><type name="Recommended"/></typeDescriptor></plugin>
            <plugin name="Aa Hat"><files><file source="extras\hat_1.nif" destination="meshes\fancy\"/></files><typeDescriptor><type name="Optional"/></typeDescriptor></plugin>
          </plugins>
        </group>
      </optionalFileGroups>
    </installStep>
    <installStep name="Only for CBBE">
      <visible><flagDependency flag="Body" value="CBBE"/></visible>
      <optionalFileGroups><group name="Never" type="SelectAll"><plugins><plugin name="x"><files><file source="extras/never.nif" destination="meshes/never.nif"/></files></plugin></plugins></group></optionalFileGroups>
    </installStep>
  </installSteps>
  <conditionalFileInstalls>
    <patterns>
      <pattern>
        <dependencies operator="And"><flagDependency flag="Body" value="3BA"/></dependencies>
        <files><folder source="02 3BA textures" destination="textures" priority="1"/></files>
      </pattern>
    </patterns>
  </conditionalFileInstalls>
</config>"#;

    #[test]
    fn a_fomod_installs_what_it_requires_recommends_or_offers_first() {
        let root = std::env::temp_dir().join(format!("fv skyrim fomod {}", std::process::id()));
        tree(
            &root,
            &[
                "00 Core/textures/fancy/dress_d.dds",
                "00 Core/Fancy.esp",
                "01 3BA/meshes/fancy/dress_1.nif",
                "01 CBBE/meshes/fancy/dress_1.nif",
                "02 3BA textures/fancy/dress_d.dds",
                "extras/gloves_1.nif",
                "extras/hat_1.nif",
                "extras/never.nif",
            ],
        );
        // UTF-16 with its byte order mark, as installers are often saved
        let mut bytes = vec![0xff, 0xfe];
        bytes.extend(CONFIG.encode_utf16().flat_map(u16::to_le_bytes));
        fs::create_dir_all(root.join("fomod")).unwrap();
        fs::write(root.join("fomod/ModuleConfig.xml"), bytes).unwrap();
        let layout = detect(&root).unwrap();
        assert!(matches!(layout, Layout::Fomod { .. }));
        let plan = plan(&layout).unwrap();
        assert_eq!(plan.name.as_deref(), Some("Fancy Dress"));
        assert_eq!(rels(&plan), vec!["meshes/fancy/dress_1.nif", "meshes/fancy/gloves_1.nif", "textures/fancy/dress_d.dds"]);
        // the first body offered, and its textures over the core's: the higher priority wins
        let by_rel: HashMap<&str, &PathBuf> = plan.files.iter().map(|(p, r)| (r.as_str(), p)).collect();
        assert!(by_rel["meshes/fancy/dress_1.nif"].to_string_lossy().contains("01 3BA"));
        assert!(by_rel["textures/fancy/dress_d.dds"].to_string_lossy().contains("02 3BA textures"));
        assert_eq!(plan.skipped, vec!["Fancy.esp"]);
        assert!(plan.notes.iter().any(|n| n.contains("\"Body type\": installed 3BA (not CBBE)")), "{:?}", plan.notes);
        assert!(plan.notes.iter().any(|n| n.contains("\"Extras\": installed Zz Gloves (not Aa Hat)")), "{:?}", plan.notes);
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn an_installed_mod_lists_one_piece_per_garment() {
        let files: Vec<String> = [
            "Skyrim/Helga/meshes/Fuse00/Armor/Helga/Helga_boots_0.nif",
            "Skyrim/Helga/meshes/Fuse00/Armor/Helga/Helga_boots_1.nif",
            "Skyrim/Helga/meshes/Fuse00/Armor/Helga/Helga_dress_fp_0.nif",
            "Skyrim/Helga/meshes/Fuse00/Armor/Helga/Helga_dress_fp_1.nif",
            "Skyrim/Helga/meshes/Fuse00/Armor/Helga/Helga_go_boots.nif",
            "Skyrim/Helga/meshes/Fuse00/Armor/Helga/1stPersonHelga_1.nif",
            "Skyrim/Helga/meshes/Fuse00/Armor/Helga/Ring_0.nif",
            "Skyrim/Helga/meshes/Fuse00/Armor/Helga/Belt.nif",
            "Skyrim/Helga/meshes/actors/character/character assets/femalebody_1.nif",
            "Skyrim/Helga/textures/Fuse00/Armor/Helga/Helga_Dress_d.dds",
            "People/Genesis 9/Helga.nif",
        ]
        .map(String::from)
        .to_vec();
        let got: Vec<(String, String)> = wearables(&files).into_iter().map(|(r, n)| (r[r.rfind('/').unwrap() + 1..].to_string(), n)).collect();
        let want: Vec<(String, String)> = [("Helga_boots_1.nif", "Helga boots"), ("Ring_0.nif", "Ring"), ("Belt.nif", "Belt")].map(|(r, n)| (r.to_string(), n.to_string())).to_vec();
        assert_eq!(got, want);
    }

    /// Lowercasing 'İ' makes it longer and the Kelvin sign shorter: names and paths are cut from the
    /// original, never at a lowercase copy's offsets
    #[test]
    fn names_with_letters_that_change_length_when_lowercased() {
        let files: Vec<String> = ["Skyrim/İstanbul/meshes/Dress_1.nif", "Skyrim/\u{212A}elvin/meshes/Boots_1.nif"].map(String::from).to_vec();
        let names: Vec<String> = wearables(&files).into_iter().map(|(_, n)| n).collect();
        assert_eq!(names, vec!["Dress".to_string(), "Boots".to_string()]);

        let root = std::env::temp_dir().join(format!("fv skyrim fomod letters {}", std::process::id()));
        tree(&root, &["İ Core/meshes/x/dress_1.nif"]);
        fs::create_dir_all(root.join("fomod")).unwrap();
        fs::write(root.join("fomod/ModuleConfig.xml"), r#"<config><requiredInstallFiles><folder source="İ Core" destination=""/></requiredInstallFiles></config>"#).unwrap();
        let plan = plan(&detect(&root).unwrap()).unwrap();
        assert_eq!(rels(&plan), vec!["meshes/x/dress_1.nif"]);
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn dependencies_and_orders() {
        let flags: Flags = [("body".to_string(), "cbbe".to_string())].into();
        let deps = parse_xml(r#"<dependencies operator="Or"><flagDependency flag="Body" value="UNP"/><flagDependency flag="body" value="CBBE"/></dependencies>"#).unwrap();
        assert!(holds(&deps, &flags));
        let deps = parse_xml(r#"<dependencies><flagDependency flag="Body" value="CBBE"/><fileDependency file="x.esp" state="Active"/></dependencies>"#).unwrap();
        assert!(!holds(&deps, &flags));
        let deps = parse_xml(r#"<dependencies><fileDependency file="x.esp" state="Missing"/><gameDependency version="1.5"/></dependencies>"#).unwrap();
        assert!(holds(&deps, &flags));
        let plugins = parse_xml(r#"<plugins><plugin name="b"/><plugin name="A"/><plugin name="c"/></plugins>"#).unwrap();
        let names: Vec<&str> = plugins.ordered("plugin").iter().map(|p| p.attr("name").unwrap()).collect();
        assert_eq!(names, vec!["A", "b", "c"]);
        let typed = parse_xml(
            r#"<plugin name="x"><typeDescriptor><dependencyType><defaultType name="NotUsable"/><patterns><pattern><dependencies><flagDependency flag="body" value="cbbe"/></dependencies><type name="Recommended"/></pattern></patterns></dependencyType></typeDescriptor></plugin>"#,
        )
        .unwrap();
        assert_eq!(plugin_type(&typed, &flags), "recommended");
        assert_eq!(plugin_type(&typed, &Flags::new()), "notusable");
        assert_eq!(clean_rel("..\\x"), None);
        assert_eq!(clean_rel("a\\b/").as_deref(), Some("a/b"));
    }
}
