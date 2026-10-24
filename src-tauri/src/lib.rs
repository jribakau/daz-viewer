pub mod installer;
mod library;
mod library_index;
mod metadata;
mod native;
mod placement;
mod protocol;
mod refcache;
mod renderer;
mod settings_file;
pub mod texcache;
mod texserve;

use protocol::Roots;
use rayon::prelude::*;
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
        fs::write(&path, bytes).map_err(|e| format!("{path}: {e}"))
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

#[derive(Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
struct AssetItem {
    rel: String,
    name: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    thumb: Option<String>,
    /// What its product's metadata says it is, or the type the file declares (metadata.rs).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    meta: Option<metadata::AssetMeta>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    duf_type: Option<String>,
}

#[derive(Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
struct PackageView {
    id: String,
    name: String,
    sku: Option<String>,
    source: String,
    installed_at: String,
    file_count: usize,
    /// Product image DAZ packages ship in Runtime/Support.
    #[serde(default)]
    image: Option<String>,
    /// The package's .duf files: what a user can load.
    items: Vec<AssetItem>,
}

fn package_view(p: installer::Package) -> PackageView {
    let by_lower: HashMap<String, &String> = p.files.iter().map(|f| (f.to_lowercase(), f)).collect();
    let find = |rel: String| by_lower.get(&rel.to_lowercase()).map(|s| (*s).clone());
    let items = p
        .files
        .iter()
        // .duf files under data/ and Runtime/ are support files, not things to load (same as scan_library)
        .filter(|f| {
            let l = f.to_lowercase();
            l.ends_with(".duf") && !l.starts_with("data/") && !l.starts_with("runtime/")
        })
        .map(|rel| {
            let stem = &rel[..rel.len() - 4];
            let thumb = find(format!("{rel}.png")).or_else(|| find(format!("{stem}.png"))).or_else(|| find(format!("{stem}.tip.png")));
            let name = stem.rsplit('/').next().unwrap_or(stem).to_string();
            AssetItem { rel: rel.clone(), name, thumb, meta: None, duf_type: None }
        })
        .collect();
    let image = p.files.iter().find(|f| {
        let l = f.to_lowercase();
        l.starts_with("runtime/support/") && (l.ends_with(".jpg") || l.ends_with(".png"))
    });
    PackageView {
        image: image.cloned(),
        items,
        file_count: p.files.len(),
        id: p.id,
        name: p.name,
        sku: p.sku,
        source: p.source,
        installed_at: p.installed_at,
    }
}

#[tauri::command]
async fn assets_packages(app: AppHandle) -> Result<Vec<PackageView>, String> {
    let store = asset_store(&app);
    let cache = meta_cache(&app);
    tauri::async_runtime::spawn_blocking(move || {
        let mut views: Vec<PackageView> = store.list().into_iter().map(package_view).collect();
        // every package installs into the one library, whose Runtime/Support holds all their metadata
        let rels: Vec<String> = views.iter().flat_map(|v| v.items.iter().map(|i| i.rel.clone())).collect();
        let mut described = metadata::describe(&store.library(), &rels, Some(&cache)).into_iter();
        for item in views.iter_mut().flat_map(|v| v.items.iter_mut()) {
            let d = described.next().unwrap_or_default();
            item.meta = d.meta;
            item.duf_type = d.duf_type;
        }
        let sig = library_index::directory_signature(&store.records_dir());
        let _ = library_index::write(&library_index::installed_path(&store.cache()), &sig, None, &views);
        views
    })
    .await
    .map_err(|e| e.to_string())
}

#[derive(Serialize)]
struct LibraryCached {
    installed: Option<Vec<PackageView>>,
    daz: Option<Vec<library::LibraryItem>>,
}

/// Installs archives or folders, streaming progress lines to `on_progress`.
#[tauri::command]
async fn assets_install(app: AppHandle, paths: Vec<String>, force: bool, on_progress: Channel<String>) -> Result<installer::Summary, String> {
    let store = asset_store(&app);
    tauri::async_runtime::spawn_blocking(move || {
        let lock = app.state::<InstallLock>();
        let _guard = lock.0.try_lock().map_err(|_| "Another install is still running".to_string())?;
        let inputs: Vec<PathBuf> = paths.iter().map(PathBuf::from).collect();
        let opts = installer::Options { force, dry_run: false };
        Ok(store.install(&inputs, opts, &mut |line| {
            let _ = on_progress.send(line.to_string());
        }))
    })
    .await
    .map_err(|e| e.to_string())?
}

#[tauri::command]
async fn assets_uninstall(app: AppHandle, id: String) -> Result<(), String> {
    let store = asset_store(&app);
    tauri::async_runtime::spawn_blocking(move || {
        let lock = app.state::<InstallLock>();
        let _guard = lock.0.try_lock().map_err(|_| "An install is still running".to_string())?;
        store.uninstall(&id).map(|_| ())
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
        let library = store.library();
        let dirs: Vec<PathBuf> = dirs.iter().map(PathBuf::from).collect();
        let packages = store.list();
        installer::forget_uninstalled(&packages);
        packages
            .par_iter()
            .map(|p| (p.id.clone(), installer::missing_dependencies(p, &library, &dirs)))
            .filter(|(_, m)| !m.is_empty())
            .collect()
    })
    .await
    .map_err(|e| e.to_string())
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
pub fn run() {
    tauri::Builder::default()
        .plugin(tauri_plugin_dialog::init())
        .manage(Roots::default())
        .manage(InstallLock::default())
        .manage(native::Native::default())
        .setup(|app| {
            // the cache lives with the library it's cooked from, so it grows on that drive
            let dir = asset_store(app.handle()).cache().join("textures");
            if let Ok(old) = app.path().app_cache_dir().map(|d| d.join("textures")) {
                move_old_cache(old, &dir);
            }
            app.manage(TexCache::new(dir));
            match texserve::start(app.handle().clone()) {
                Ok(server) => {
                    app.manage(server);
                }
                Err(e) => eprintln!("texture server: {e}"),
            }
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
            samples_dir,
            write_file,
            assets_dir,
            assets_packages,
            assets_install,
            assets_uninstall,
            assets_missing,
            texture_cache_info,
            texture_cache_clear,
            renderer::shader_cache_info,
            renderer::shader_cache_clear,
            native::native_start,
            native::native_status,
            native::native_stop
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
}
