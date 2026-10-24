//! Rebuilds the installed library's saved index (`assets/.cache/library-installed.json`) and the
//! metadata cache beside it, the way the app's `assets_packages` does, without starting the app.
//! `pnpm library:audit` reads that index.
//!
//!   pnpm library:index

use figure_viewer_lib::installer::{self, Store};
use figure_viewer_lib::{library, library_index};
use std::path::Path;
use std::time::Instant;

fn main() {
    let repo = Path::new(env!("CARGO_MANIFEST_DIR")).parent().expect("src-tauri has a parent");
    // the spelling the app uses (lib.rs `assets_root`), so the cache isn't keyed twice
    let root = dunce::canonicalize(repo.join("assets")).unwrap_or_else(|_| repo.join("assets"));
    let store = Store::new(&root);
    let cache = store.cache().join("library-meta.json");

    let started = Instant::now();
    let views = library::installed_views(&store, &cache);
    println!("described {} packages in {:.1} s", views.len(), started.elapsed().as_secs_f64());
    let sig = library_index::directory_signature(&store.records_dir());
    let path = library_index::installed_path(&store.cache());
    match library_index::write(&path, &sig, None, &views) {
        Ok(wrote) => println!("{} {}", if wrote { "wrote" } else { "unchanged" }, path.display()),
        Err(e) => eprintln!("writing {}: {e}", path.display()),
    }

    let started = Instant::now();
    let packages = store.list();
    let missing = installer::missing_all(&packages, &store.library(), &[store.library()], Some(&cache));
    println!("dependency check of {} packages in {:.2} s: {} with missing files", packages.len(), started.elapsed().as_secs_f64(), missing.len());
}
