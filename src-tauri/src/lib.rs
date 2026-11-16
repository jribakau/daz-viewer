mod backdrop_kit;
pub mod bsa;
mod compress;
mod dds;
pub mod fabrics;
mod images;
pub mod installer;
mod install_picker;
pub mod library;
pub mod library_index;
mod metadata;
mod native;
mod placement;
pub mod protocol;
mod skyrim;
mod refcache;
mod renderer;
mod settings_file;
pub mod texcache;
pub mod thumbs;
mod texserve;
#[cfg(windows)]
mod viewport;

use protocol::Roots;
use texcache::TexCache;
use serde::{Deserialize, Serialize};
use std::collections::HashMap;
use std::fs;
use std::path::{Path, PathBuf};
use std::sync::Mutex;
use tauri::ipc::Channel;
use tauri::{AppHandle, Manager};

/// The frontend's settings (src/lib/ipc.ts), stored as they come. Only the fields Rust reads are
/// typed; everything else is kept as it is in `extra`. The frontend owns every default: a typed
/// field with a Rust default of its own would fill in a missing key with that default, and the
/// frontend's would never apply (the RTX resolution cap used to come back as 2.3 MP that way).
#[derive(Clone, Debug, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", default)]
struct Settings {
    daz_library_root: Option<String>,
    last_dir: Option<String>,
    hdri: Option<String>,
    /// Fields this build has no name for, kept as they are.
    #[serde(flatten)]
    extra: serde_json::Map<String, serde_json::Value>,
}

impl Default for Settings {
    fn default() -> Self {
        Self { daz_library_root: None, last_dir: None, hdri: None, extra: serde_json::Map::new() }
    }
}

/// Whether installs gzip plain geometry (`compressInstalls`, src/lib/ipc.ts). The frontend owns
/// the default (true); a settings file from before the field, or none, means yes.
fn compress_installs(app: &AppHandle) -> bool {
    stored_setting(app, "compressInstalls").and_then(|v| v.as_bool()).unwrap_or(true)
}

/// A field of the stored settings that only the frontend writes, read as it is.
fn stored_setting(app: &AppHandle, key: &str) -> Option<serde_json::Value> {
    let settings: Settings = fs::read_to_string(settings_path(app)).ok().and_then(|t| serde_json::from_str(&t).ok()).unwrap_or_default();
    settings.extra.get(key).cloned()
}

fn settings_path(app: &AppHandle) -> PathBuf {
    app.path().app_config_dir().unwrap_or_else(|_| PathBuf::from(".")).join("settings.json")
}

// Commands that touch the disk are async and run on a blocking thread: a sync command runs on the
// main thread, and a slow or sleeping drive (or a network share) would freeze the window.

#[tauri::command]
async fn get_settings(app: AppHandle) -> Settings {
    tauri::async_runtime::spawn_blocking(move || {
        let path = settings_path(&app);
        let Ok(text) = fs::read_to_string(&path) else { return Settings::default() };
        serde_json::from_str(&text).unwrap_or_else(|e| {
            // the defaults would be written over it by the next save: keep what it held
            let kept = settings_file::set_aside(&path);
            eprintln!("settings.json is unreadable ({e}); {}, starting from the defaults", kept.map_or_else(|| "it could not be kept".into(), |p| format!("kept as {}", p.display())));
            Settings::default()
        })
    })
    .await
    .unwrap_or_default()
}

#[tauri::command]
async fn set_settings(app: AppHandle, settings: Settings) -> Result<(), String> {
    tauri::async_runtime::spawn_blocking(move || {
        let path = settings_path(&app);
        if let Some(parent) = path.parent() {
            fs::create_dir_all(parent).map_err(|e| e.to_string())?;
        }
        settings_file::write_atomic(&path, &serde_json::to_vec_pretty(&settings).map_err(|e| e.to_string())?).map_err(|e| e.to_string())
    })
    .await
    .map_err(|e| e.to_string())?
}

#[tauri::command]
async fn mount_root(app: AppHandle, path: String) -> Result<String, String> {
    tauri::async_runtime::spawn_blocking(move || app.state::<Roots>().mount(Path::new(&path))).await.map_err(|e| e.to_string())?
}

#[tauri::command]
async fn list_dir(path: String) -> Result<Vec<library::DirEntry>, String> {
    tauri::async_runtime::spawn_blocking(move || library::list_dir(Path::new(&path))).await.map_err(|e| e.to_string())?
}

#[tauri::command]
async fn scan_library(app: AppHandle, path: String) -> Result<Vec<library::LibraryItem>, String> {
    let cache = meta_cache(&app);
    let exclude = assets_root(&app);
    let store = asset_store(&app);
    tauri::async_runtime::spawn_blocking(move || {
        let items = library::scan_library(Path::new(&path), Some(&cache), Some(exclude.as_path()));
        let _ = library_index::write(&library_index::daz_path(&store.cache()), &path, Some(&path), &items);
        items
    })
    .await
    .map_err(|e| e.to_string())
}

/// The saved index, with any part that no longer matches left out. `installed` is stale when the
/// package records changed; `daz` is stale when it was scanned from a different folder.
#[tauri::command]
async fn library_cached(app: AppHandle, daz_root: Option<String>) -> Result<LibraryCached, String> {
    let store = asset_store(&app);
    tauri::async_runtime::spawn_blocking(move || {
        let sig = library_index::directory_signature(&store.records_dir());
        let cache = store.cache();
        Ok(LibraryCached {
            installed: library_index::read(&library_index::installed_path(&cache), &sig, None),
            daz: daz_root.as_deref().and_then(|root| library_index::read(&library_index::daz_path(&cache), root, Some(root))),
        })
    })
    .await
    .map_err(|e| e.to_string())?
}

/// The Library's overrides as read: `value` is `null` when none were saved, and `setAside` says
/// where a file that wasn't JSON was kept (as `.bak`), so the window starts afresh without saving
/// over it.
#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
struct OverridesRead {
    value: Option<serde_json::Value>,
    set_aside: Option<String>,
}

/// The Library's overrides (src/lib/libraryOverrides.ts). The shape is the window's; this side only
/// keeps the file. An error leaves the file where it is, and the window saves nothing over it
/// (library.svelte.ts).
#[tauri::command]
async fn library_overrides(app: AppHandle) -> Result<OverridesRead, String> {
    let path = asset_store(&app).overrides_file();
    tauri::async_runtime::spawn_blocking(move || match fs::read(&path) {
        Ok(bytes) => match serde_json::from_slice(&bytes) {
            Ok(value) => Ok(OverridesRead { value: Some(value), set_aside: None }),
            Err(e) => match settings_file::set_aside(&path) {
                Some(bak) => Ok(OverridesRead { value: None, set_aside: Some(format!("{} could not be read ({e}) and was kept as {}", path.display(), bak.display())) }),
                None => Err(format!("{}: {e}", path.display())),
            },
        },
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(OverridesRead { value: None, set_aside: None }),
        Err(e) => Err(format!("{}: {e}", path.display())),
    })
    .await
    .map_err(|e| e.to_string())?
}

#[tauri::command]
async fn set_library_overrides(app: AppHandle, value: serde_json::Value) -> Result<(), String> {
    let path = asset_store(&app).overrides_file();
    tauri::async_runtime::spawn_blocking(move || {
        if let Some(dir) = path.parent() {
            fs::create_dir_all(dir).map_err(|e| e.to_string())?;
        }
        let bytes = serde_json::to_vec_pretty(&value).map_err(|e| e.to_string())?;
        settings_file::write_atomic(&path, &bytes).map_err(|e| format!("{}: {e}", path.display()))
    })
    .await
    .map_err(|e| e.to_string())?
}

/// Writes a raw request body to the path in the percent-encoded `path` header (the path comes from
/// the native save dialog). Used to save scene files: written on a blocking worker, since a sync
/// command runs on the main thread and would stall the window for the length of the write.
#[tauri::command]
async fn write_file(request: tauri::ipc::Request<'_>) -> Result<(), String> {
    let tauri::ipc::InvokeBody::Raw(bytes) = request.body() else {
        return Err("expected raw bytes".into());
    };
    let header = request.headers().get("path").ok_or("missing path header")?.to_str().map_err(|e| e.to_string())?;
    let path = percent_encoding::percent_decode_str(header).decode_utf8().map_err(|e| e.to_string())?.into_owned();
    let bytes = bytes.clone();
    tauri::async_runtime::spawn_blocking(move || {
        // the autosave goes next to the settings, whose folder may not exist yet
        if let Some(parent) = Path::new(&path).parent() {
            let _ = fs::create_dir_all(parent);
        }
        // whole or not at all: a full disk or a crash mid-save mustn't cost the file it was saving over
        settings_file::write_atomic(Path::new(&path), &bytes).map_err(|e| format!("{path}: {e}"))
    })
        .await
        .map_err(|e| e.to_string())?
}

/// Absolute path of the project's `samples/` folder when running from the repo, so the app
/// can offer the downloaded test models.
#[tauri::command]
async fn samples_dir() -> Option<String> {
    tauri::async_runtime::spawn_blocking(|| {
        let cwd = std::env::current_dir().ok()?;
        [cwd.join("samples"), cwd.join("../samples")]
            .into_iter()
            .find(|p| p.is_dir())
            .and_then(|p| dunce::canonicalize(p).ok())
            .map(|p| p.to_string_lossy().into_owned())
    })
    .await
    .ok()
    .flatten()
}

/// Absolute path of a vehicle the app ships (`resources/vehicles/<name>`: play mode's ship), from the
/// bundled app's resources, else from the repo when running from it.
#[tauri::command]
async fn vehicle_path(app: AppHandle, name: String) -> Option<String> {
    if name.is_empty() || name.contains(['/', '\\']) || name.contains("..") {
        return None;
    }
    let bundled = app.path().resource_dir().ok();
    tauri::async_runtime::spawn_blocking(move || {
        let mut places: Vec<PathBuf> = bundled.into_iter().map(|d| d.join("resources")).collect();
        if let Ok(cwd) = std::env::current_dir() {
            places.push(cwd.join("resources"));
            places.push(cwd.join("../resources"));
        }
        places
            .into_iter()
            .map(|d| d.join("vehicles").join(&name))
            .find(|p| p.is_file())
            .and_then(|p| dunce::canonicalize(p).ok())
            .map(|p| p.to_string_lossy().into_owned())
    })
    .await
    .ok()
    .flatten()
}

/// The cars play mode's N puts down when the scene has none: those `scripts/blender/blenderkit_cars.py`
/// converted on this machine, listed in `<assets>/vehicles/vehicles.local.json` (`{"cars": [{"file"}]}`,
/// files relative to it). Local only: BlenderKit's royalty-free models may not be passed on unpacked.
#[tauri::command]
async fn car_paths(app: AppHandle) -> Vec<String> {
    let dir = assets_root(&app).join("vehicles");
    tauri::async_runtime::spawn_blocking(move || car_paths_in(&dir)).await.unwrap_or_default()
}

/// The cars a vehicles folder's list names that are there, as absolute paths
fn car_paths_in(dir: &Path) -> Vec<String> {
    let Ok(text) = fs::read_to_string(dir.join("vehicles.local.json")) else {
        return Vec::new();
    };
    let Ok(list) = serde_json::from_str::<serde_json::Value>(&text) else {
        return Vec::new();
    };
    list["cars"]
        .as_array()
        .into_iter()
        .flatten()
        .filter_map(|car| car["file"].as_str())
        .filter(|file| !file.is_empty() && !Path::new(file).is_absolute() && !file.split(['/', '\\']).any(|part| part == ".."))
        .map(|file| dir.join(file))
        .filter(|path| path.is_file())
        .filter_map(|path| dunce::canonicalize(path).ok())
        .map(|path| path.to_string_lossy().into_owned())
        .collect()
}

/// Where the catalogue a planet settles itself from is (`resources/structures/places`, written by
/// `scripts/blender/derelict_place.py --packs`: its places.json, and the models it names from there),
/// when it is there: from the bundled app's resources, else from the repo when running from it.
#[tauri::command]
async fn places_dir(app: AppHandle) -> Option<String> {
    let bundled = app.path().resource_dir().ok();
    tauri::async_runtime::spawn_blocking(move || {
        let mut places: Vec<PathBuf> = bundled.into_iter().map(|d| d.join("resources")).collect();
        if let Ok(cwd) = std::env::current_dir() {
            places.push(cwd.join("resources"));
            places.push(cwd.join("../resources"));
        }
        places
            .into_iter()
            .map(|d| d.join("structures").join("places"))
            .find(|p| p.join("places.json").is_file())
            .and_then(|p| dunce::canonicalize(p).ok())
            .map(|p| p.to_string_lossy().into_owned())
    })
    .await
    .ok()
    .flatten()
}

#[derive(Serialize)]
struct PlanetName {
    id: String,
    name: String,
}

#[derive(Serialize)]
struct PlanetFiles {
    dir: String,
    planets: Vec<PlanetName>,
}

/// The planets an author made (`resources/planets`: a planet file each, `<id>.json`, the renderer's
/// `fv_world_features.hpp` says what is in one), with the name each gives itself: from the bundled
/// app's resources, else from the repo when running from it. None when there is no such folder.
#[tauri::command]
async fn planet_files(app: AppHandle) -> Option<PlanetFiles> {
    let bundled = app.path().resource_dir().ok();
    tauri::async_runtime::spawn_blocking(move || {
        let mut roots: Vec<PathBuf> = bundled.into_iter().map(|d| d.join("resources")).collect();
        if let Ok(cwd) = std::env::current_dir() {
            roots.push(cwd.join("resources"));
            roots.push(cwd.join("../resources"));
        }
        let dir = roots.into_iter().map(|d| d.join("planets")).find(|p| p.is_dir()).and_then(|p| dunce::canonicalize(p).ok())?;
        let mut planets: Vec<PlanetName> = fs::read_dir(&dir)
            .ok()?
            .flatten()
            .filter_map(|entry| {
                let path = entry.path();
                if path.extension().and_then(|e| e.to_str()) != Some("json") {
                    return None;
                }
                let id = path.file_stem()?.to_str()?.to_string();
                // (the renderer takes an id of letters, digits, - and _ only)
                if id.is_empty() || id.len() > 64 || !id.chars().all(|c| c.is_ascii_alphanumeric() || c == '-' || c == '_') {
                    return None;
                }
                let name = fs::read_to_string(&path)
                    .ok()
                    .and_then(|t| serde_json::from_str::<serde_json::Value>(&t).ok())
                    .and_then(|v| v.get("name").and_then(|n| n.as_str()).map(str::to_string))
                    .filter(|n| !n.is_empty())
                    .unwrap_or_else(|| id.clone());
                Some(PlanetName { id, name })
            })
            .collect();
        planets.sort_by(|a, b| a.name.to_lowercase().cmp(&b.name.to_lowercase()));
        Some(PlanetFiles { dir: dir.to_string_lossy().into_owned(), planets })
    })
    .await
    .ok()
    .flatten()
}

#[tauri::command]
async fn mount_roots(app: AppHandle, paths: Vec<String>) -> Result<String, String> {
    tauri::async_runtime::spawn_blocking(move || app.state::<Roots>().mount_all(&paths.iter().map(PathBuf::from).collect::<Vec<_>>()))
        .await
        .map_err(|e| e.to_string())?
}

// ------------------------------------------------------------ installed assets

/// Where `pnpm assets` and the Assets window install to: the repo's `assets/` when running
/// from source, the app's data folder in a packaged build.
fn assets_root(app: &AppHandle) -> PathBuf {
    let path = if cfg!(debug_assertions) {
        Path::new(env!("CARGO_MANIFEST_DIR")).join("..").join("assets")
    } else {
        app.path().app_local_data_dir().unwrap_or_else(|_| PathBuf::from(".")).join("assets")
    };
    // one spelling of the path, so the metadata cache isn't keyed twice (src-tauri/../assets and assets)
    let _ = fs::create_dir_all(&path);
    dunce::canonicalize(&path).unwrap_or(path)
}

fn asset_store(app: &AppHandle) -> installer::Store {
    installer::Store::new(assets_root(app))
}

/// Where what each library file is (metadata.rs) is kept between scans.
fn meta_cache(app: &AppHandle) -> PathBuf {
    asset_store(app).cache().join("library-meta.json")
}

/// Held while an install or uninstall runs, so two can't interleave.
#[derive(Default)]
struct InstallLock(Mutex<()>);

impl InstallLock {
    /// The lock if no install holds it. One that panicked (a bug) gave it up: the lock guards no
    /// data, so that leaves nothing half-changed in it, and the next install may run.
    fn try_hold(&self) -> Option<std::sync::MutexGuard<'_, ()>> {
        match self.0.try_lock() {
            Ok(guard) => Some(guard),
            Err(std::sync::TryLockError::Poisoned(e)) => Some(e.into_inner()),
            Err(std::sync::TryLockError::WouldBlock) => None,
        }
    }
}

/// Set by Cancel while an install runs (installer::Store::install_cancellable); cleared as an
/// install is asked for (assets_install).
#[derive(Default)]
struct InstallCancel(std::sync::atomic::AtomicBool);

/// The installed-content library folder, created if missing.
#[tauri::command]
async fn assets_dir(app: AppHandle) -> Result<String, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let dir = asset_store(&app).library();
        fs::create_dir_all(&dir).map_err(|e| e.to_string())?;
        let canon = dunce::canonicalize(&dir).map_err(|e| e.to_string())?;
        Ok(canon.to_string_lossy().replace('\\', "/"))
    })
    .await
    .map_err(|e| e.to_string())?
}

#[tauri::command]
async fn assets_packages(app: AppHandle) -> Result<Vec<library::PackageView>, String> {
    let store = asset_store(&app);
    let cache = meta_cache(&app);
    tauri::async_runtime::spawn_blocking(move || {
        let views = library::installed_views(&store, &cache);
        let sig = library_index::directory_signature(&store.records_dir());
        let _ = library_index::write(&library_index::installed_path(&store.cache()), &sig, None, &views);
        views
    })
    .await
    .map_err(|e| e.to_string())
}

#[derive(Serialize)]
struct LibraryCached {
    installed: Option<Vec<library::PackageView>>,
    daz: Option<Vec<library::LibraryItem>>,
}

/// Installs archives or folders, streaming progress lines to `on_progress`.
#[tauri::command]
async fn assets_install(app: AppHandle, paths: Vec<String>, force: bool, on_progress: Channel<String>) -> Result<installer::Summary, String> {
    let store = asset_store(&app);
    // cleared here, not in the blocking task, which may start after a Cancel the user clicked; and
    // only while no other install holds the lock, whose Cancel it would undo (this one is refused)
    if app.state::<InstallLock>().try_hold().is_some() {
        app.state::<InstallCancel>().0.store(false, std::sync::atomic::Ordering::Relaxed);
    }
    tauri::async_runtime::spawn_blocking(move || {
        let lock = app.state::<InstallLock>();
        let _guard = lock.try_hold().ok_or("Another install is still running")?;
        let inputs: Vec<PathBuf> = paths.iter().map(PathBuf::from).collect();
        let opts = installer::Options { force, dry_run: false, compress: compress_installs(&app) };
        let cancel = app.state::<InstallCancel>();
        Ok(store.install_cancellable(&inputs, opts, &cancel.0, &mut |line| {
            let _ = on_progress.send(line.to_string());
        }))
    })
    .await
    .map_err(|e| e.to_string())?
}

/// Stops the install that is running: its extraction is killed and no further package starts.
#[tauri::command]
fn assets_install_cancel(app: AppHandle) {
    app.state::<InstallCancel>().0.store(true, std::sync::atomic::Ordering::Relaxed);
}

#[tauri::command]
async fn assets_uninstall(app: AppHandle, id: String) -> Result<(), String> {
    let store = asset_store(&app);
    tauri::async_runtime::spawn_blocking(move || {
        let lock = app.state::<InstallLock>();
        let _guard = lock.try_hold().ok_or("An install is still running")?;
        store.uninstall(&id).map(|_| ())
    })
    .await
    .map_err(|e| e.to_string())?
}

/// Gzips the installed packages' plain geometry and presets in place and, with `link`, makes
/// duplicate files one; progress lines go to `on_progress`.
#[tauri::command]
async fn assets_compact(app: AppHandle, link: bool, on_progress: Channel<String>) -> Result<compress::Compacted, String> {
    let store = asset_store(&app);
    tauri::async_runtime::spawn_blocking(move || {
        let lock = app.state::<InstallLock>();
        let _guard = lock.try_hold().ok_or("An install is still running")?;
        Ok(store.compact(link, &mut |line| {
            let _ = on_progress.send(line.to_string());
        }))
    })
    .await
    .map_err(|e| e.to_string())?
}

/// For each installed package, the library files its .duf files need that none of `dirs`
/// (the content folders the viewer loads from) has. Packages with nothing missing are left out.
#[tauri::command]
async fn assets_missing(app: AppHandle, dirs: Vec<String>) -> Result<HashMap<String, Vec<String>>, String> {
    let store = asset_store(&app);
    tauri::async_runtime::spawn_blocking(move || {
        let dirs: Vec<PathBuf> = dirs.iter().map(PathBuf::from).collect();
        let packages = store.list();
        installer::forget_uninstalled(&packages);
        installer::missing_all(&packages, &store.library(), &dirs, Some(&meta_cache(&app)))
    })
    .await
    .map_err(|e| e.to_string())
}

/// A picture picked from disk as a library rel (images.rs): where it lies when the content folders
/// mount `root_id` names hold it, else a copy made once in the installed-content library.
#[tauri::command]
async fn import_texture(app: AppHandle, path: String, root_id: Option<String>) -> Result<String, String> {
    tauri::async_runtime::spawn_blocking(move || images::import(&asset_store(&app).library(), &app.state::<Roots>(), root_id.as_deref(), Path::new(&path)))
        .await
        .map_err(|e| e.to_string())?
}

/// The pixel size, size on disk and format of each map rel under mount `root_id`, read from the
/// headers; null for one that isn't there, isn't a picture or leaves the mount.
#[tauri::command]
async fn images_info(app: AppHandle, root_id: String, rels: Vec<String>) -> Result<Vec<Option<images::ImageInfo>>, String> {
    tauri::async_runtime::spawn_blocking(move || images::info(&app.state::<Roots>(), &root_id, &rels)).await.map_err(|e| e.to_string())
}

/// Makes the built-in fabric maps the library doesn't have yet (fabrics.rs).
#[tauri::command]
async fn ensure_fabrics(app: AppHandle) -> Result<(), String> {
    tauri::async_runtime::spawn_blocking(move || fabrics::ensure(&asset_store(&app).library()).map(|_| ())).await.map_err(|e| e.to_string())?
}

// ------------------------------------------------------------ the backdrop's plants

/// Where the backdrop's plants are kept (backdrop_kit.rs): beside the library, since they are a
/// download and not derived from it.
fn backdrop_kit_dir(app: &AppHandle) -> PathBuf {
    assets_root(app).join("backdrop")
}

/// Held while the kit downloads, and how a download is stopped.
#[derive(Default)]
struct BackdropKitJob {
    running: Mutex<()>,
    cancel: std::sync::atomic::AtomicBool,
}

#[tauri::command]
async fn backdrop_kit_status(app: AppHandle) -> backdrop_kit::Status {
    backdrop_kit::status(&backdrop_kit_dir(&app))
}

/// Downloads the plants, Mature woods' too with `mature`, saying how far it is to `on_progress`.
#[tauri::command]
async fn backdrop_kit_download(app: AppHandle, mature: bool, on_progress: Channel<backdrop_kit::Progress>) -> Result<backdrop_kit::Status, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let job = app.state::<BackdropKitJob>();
        // a poisoned lock is a download that panicked: the next one may run
        let _running = match job.running.try_lock() {
            Ok(guard) => guard,
            Err(std::sync::TryLockError::Poisoned(e)) => e.into_inner(),
            Err(std::sync::TryLockError::WouldBlock) => return Err("The plants are already downloading".to_string()),
        };
        job.cancel.store(false, std::sync::atomic::Ordering::Relaxed);
        let dir = backdrop_kit_dir(&app);
        backdrop_kit::download(&dir, mature, &job.cancel, &mut |p| {
            let _ = on_progress.send(p);
        })?;
        Ok(backdrop_kit::status(&dir))
    })
    .await
    .map_err(|e| e.to_string())?
}

#[tauri::command]
fn backdrop_kit_cancel(app: AppHandle) {
    app.state::<BackdropKitJob>().cancel.store(true, std::sync::atomic::Ordering::Relaxed);
}

#[derive(Serialize)]
struct TextureCacheInfo {
    files: usize,
    bytes: u64,
    dir: String,
}

#[tauri::command]
async fn texture_cache_info(app: AppHandle) -> Result<TextureCacheInfo, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let cache = app.state::<TexCache>();
        let (files, bytes) = cache.usage();
        TextureCacheInfo { files, bytes, dir: cache.dir().to_string_lossy().into_owned() }
    })
    .await
    .map_err(|e| e.to_string())
}

/// The cache's size cap, in GB (`textureCacheGb`): applied now, evicting down under it when lowered.
#[tauri::command]
async fn texture_cache_set_cap(app: AppHandle, gb: f64) -> Result<(), String> {
    tauri::async_runtime::spawn_blocking(move || {
        let cache = app.state::<TexCache>();
        cache.set_cap(texcache::cap_from_setting(Some(gb)));
        cache.trim();
    })
    .await
    .map_err(|e| e.to_string())
}

#[tauri::command]
async fn texture_cache_clear(app: AppHandle) -> Result<(), String> {
    tauri::async_runtime::spawn_blocking(move || app.state::<TexCache>().clear()).await.map_err(|e| e.to_string())?
}

/// Earlier builds kept the texture cache in the app's cache folder. Same drive: move it over;
/// another drive: delete it, since re-cooking is cheaper than copying gigabytes at startup.
fn move_old_cache(old: PathBuf, new: &Path) {
    if !old.is_dir() || old == new {
        return;
    }
    if !new.exists() {
        if let Some(parent) = new.parent() {
            let _ = fs::create_dir_all(parent);
        }
        if fs::rename(&old, new).is_ok() {
            return;
        }
    }
    std::thread::spawn(move || {
        let _ = fs::remove_dir_all(&old);
    });
}

#[cfg_attr(mobile, tauri::mobile_entry_point)]
/// The cooker's and the library's parallel work, which nobody sits waiting on as they do on the renderer:
/// half the threads there are, under what the renderer and the desktop run at, so a cold scene doesn't
/// take the machine.
fn background_threads() {
    let threads = std::thread::available_parallelism().map_or(2, |n| (n.get() / 2).max(2));
    let built = rayon::ThreadPoolBuilder::new()
        .num_threads(threads)
        .start_handler(|_| {
            #[cfg(windows)]
            // SAFETY: the pseudo handle of the calling thread; a failure leaves its priority as it was
            unsafe {
                use windows_sys::Win32::System::Threading::{GetCurrentThread, SetThreadPriority, THREAD_PRIORITY_BELOW_NORMAL};
                SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
            }
        })
        .build_global();
    if let Err(e) = built {
        eprintln!("[threads] {e}");
    }
}

pub fn run() {
    background_threads();
    tauri::Builder::default()
        .plugin(tauri_plugin_dialog::init())
        .manage(Roots::default())
        .manage(InstallLock::default())
        .manage(InstallCancel::default())
        .manage(BackdropKitJob::default())
        .manage(native::Native::default())
        .setup(|app| {
            // the cache lives with the library it's cooked from, so it grows on that drive, unless
            // the settings put it elsewhere (textureCacheDir; read at start, so a move waits for one)
            let beside = asset_store(app.handle()).cache().join("textures");
            let chosen = stored_setting(app.handle(), "textureCacheDir").and_then(|v| v.as_str().map(str::to_string));
            let dir = texcache::dir_from_setting(beside.clone(), chosen.as_deref());
            if let Ok(old) = app.path().app_cache_dir().map(|d| d.join("textures")) {
                move_old_cache(old, &dir);
            }
            if dir != beside {
                move_old_cache(beside, &dir);
            }
            // and from a folder chosen before, when it moved from one to another or back beside the
            // library: what was cooked there after the move was asked for would stay forever
            let marker = app.path().app_config_dir().map(|d| d.join("texture-cache-dir.txt"));
            if let Ok(marker) = &marker {
                if let Some(last) = texcache::previous_dir(marker, &dir) {
                    move_old_cache(last, &dir);
                }
                texcache::remember_dir(marker, &dir);
            }
            let cache = TexCache::new(dir);
            cache.set_cap(texcache::cap_from_setting(stored_setting(app.handle(), "textureCacheGb").and_then(|v| v.as_f64())));
            app.manage(cache);
            // small copies of the library's pictures for the Library window (thumbs.rs)
            app.manage(thumbs::Thumbs::new(asset_store(app.handle()).cache().join("thumbs")));
            // the built-in fabric details' maps, made into the library once, off the main thread
            let library = asset_store(app.handle()).library();
            tauri::async_runtime::spawn_blocking(move || {
                if let Err(e) = fabrics::ensure(&library) {
                    eprintln!("fabric maps: {e}");
                }
            });
            match texserve::start(app.handle().clone()) {
                Ok(server) => {
                    app.manage(server);
                }
                Err(e) => eprintln!("texture server: {e}"),
            }
            #[cfg(windows)]
            viewport::setup(app.handle());
            Ok(())
        })
        .register_asynchronous_uri_scheme_protocol("model", protocol::handle)
        .invoke_handler(tauri::generate_handler![
            get_settings,
            set_settings,
            mount_root,
            mount_roots,
            list_dir,
            scan_library,
            library_cached,
            library_overrides,
            set_library_overrides,
            samples_dir,
            vehicle_path,
            car_paths,
            places_dir,
            planet_files,
            write_file,
            assets_dir,
            assets_packages,
            assets_install,
            assets_install_cancel,
            assets_uninstall,
            assets_compact,
            assets_missing,
            texture_cache_info,
            texture_cache_set_cap,
            texture_cache_clear,
            import_texture,
            images_info,
            ensure_fabrics,
            backdrop_kit_status,
            backdrop_kit_download,
            backdrop_kit_cancel,
            renderer::shader_cache_info,
            renderer::shader_cache_clear,
            install_picker::pick_install_paths,
            native::native_start,
            native::native_status,
            native::native_stop,
            #[cfg(windows)]
            viewport::viewport_status,
            #[cfg(windows)]
            viewport::viewport_attach,
            #[cfg(windows)]
            viewport::viewport_layout,
            #[cfg(windows)]
            viewport::viewport_visible,
            #[cfg(windows)]
            viewport::viewport_detach
        ])
        .run(tauri::generate_context!())
        .expect("error while running tauri application");
}

#[cfg(test)]
mod tests {
    use super::Settings;

    #[test]
    fn settings_keep_unknown_fields() {
        let s: Settings = serde_json::from_str(r#"{"ptMaxBounces":3,"futureSetting":{"a":1}}"#).unwrap();
        assert_eq!(s.extra["ptMaxBounces"], 3);
        assert_eq!(s.last_dir, None);
        let back = serde_json::to_value(&s).unwrap();
        assert_eq!(back["futureSetting"]["a"], 1);
        assert_eq!(back["ptMaxBounces"], 3);
        // a key the file doesn't have is not invented, so the frontend's default applies
        assert!(back.get("rtxMaxPixels").is_none());
    }

    /// An install that panicked doesn't refuse every later one as "still running".
    #[test]
    fn install_lock_outlives_a_panic() {
        let lock = std::sync::Arc::new(super::InstallLock::default());
        let held = lock.clone();
        let _ = std::thread::spawn(move || {
            let _guard = held.try_hold();
            panic!("an install's bug");
        })
        .join();
        assert!(lock.0.is_poisoned());
        let guard = lock.try_hold();
        assert!(guard.is_some());
        // and one that runs still keeps the next out
        assert!(lock.try_hold().is_none());
    }

    /// The cars the local list names that are there; none outside the folder, none without a list.
    #[test]
    fn car_paths_are_the_listed_cars_that_are_there() {
        let dir = std::env::temp_dir().join(format!("fv-cars-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(dir.join("m1009")).unwrap();
        assert!(super::car_paths_in(&dir).is_empty());
        std::fs::write(dir.join("m1009").join("m1009.glb"), b"glTF").unwrap();
        std::fs::write(
            dir.join("vehicles.local.json"),
            r#"{"cars": [{"file": "m1009/m1009.glb"}, {"file": "gone.glb"}, {"file": "../outside.glb"}, {"name": "no file"}]}"#,
        )
        .unwrap();
        let found = super::car_paths_in(&dir);
        assert_eq!(found.len(), 1);
        assert!(found[0].replace('\\', "/").ends_with("m1009/m1009.glb"));
        let _ = std::fs::remove_dir_all(&dir);
    }
}
