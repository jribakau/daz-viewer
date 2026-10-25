//! Command-line front end for the asset installer, run through `pnpm assets`. Installs into the
//! repo's `assets/` folder, the same place the app uses when running from source.
//!
//!   pnpm assets install <archive or folder>...   [--force] [--dry-run] [--no-compress]
//!   pnpm assets list
//!   pnpm assets uninstall <id, name or sku>...
//!   pnpm assets compact [--no-link]

use figure_viewer_lib::installer::{Options, Store};
use std::path::{Path, PathBuf};
use std::process::ExitCode;

fn usage() -> ExitCode {
    println!(
        "Usage:
  pnpm assets install <archive or folder>... [--force] [--dry-run] [--no-compress]
  pnpm assets list
  pnpm assets uninstall <id, name or sku>...
  pnpm assets compact [--no-link]      gzip plain geometry in place, link duplicate files"
    );
    ExitCode::FAILURE
}

fn main() -> ExitCode {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let (flags, rest): (Vec<&String>, Vec<&String>) = args.iter().partition(|a| a.starts_with("--"));
    let has = |f: &str| flags.iter().any(|a| *a == f);
    let repo = Path::new(env!("CARGO_MANIFEST_DIR")).parent().expect("src-tauri has a parent");
    let store = Store::new(repo.join("assets"));
    let Some((cmd, rest)) = rest.split_first() else {
        usage();
        return ExitCode::SUCCESS;
    };

    match cmd.as_str() {
        "install" if !rest.is_empty() => {
            let opts = Options { force: has("--force"), dry_run: has("--dry-run"), compress: !has("--no-compress") };
            // pnpm runs us from the repo root but cargo from src-tauri; resolve against the caller's dir
            let base = std::env::var_os("INIT_CWD").map_or_else(|| std::env::current_dir().unwrap_or_default(), PathBuf::from);
            let inputs: Vec<PathBuf> = rest.iter().map(|p| base.join(p)).collect();
            let s = store.install(&inputs, opts, &mut |line| println!("  {line}"));
            let files: usize = s.installed.iter().map(|i| i.files).sum();
            let verb = if opts.dry_run { "Would install" } else { "Installed" };
            println!("\n{verb} {} packages, {files} files, into {}", s.installed.len(), store.library().display());
            if !s.already_installed.is_empty() {
                println!("Already installed ({}), use --force to reinstall: {}", s.already_installed.len(), s.already_installed.join(", "));
            }
            if !s.skipped.is_empty() {
                println!("Skipped {} files that aren't content (promo images, UV templates, readmes)", s.skipped.len());
            }
            for w in &s.warnings {
                println!("Warning: {w}");
            }
            for f in &s.failed {
                eprintln!("Failed: {f}");
            }
            if s.failed.is_empty() { ExitCode::SUCCESS } else { ExitCode::FAILURE }
        }
        "list" => {
            let pkgs = store.list();
            if pkgs.is_empty() {
                println!("No packages installed.");
            }
            for p in pkgs {
                let sku = p.sku.map(|s| format!(", sku {s}")).unwrap_or_default();
                let size = if p.bytes > 0 { format!(", {} MB", p.bytes / 1_000_000) } else { String::new() };
                println!("{}  ({} files{size})\n  id {}{sku}\n  from {}", p.name, p.files.len(), p.id, p.source);
            }
            ExitCode::SUCCESS
        }
        "compact" => {
            let started = std::time::Instant::now();
            let done = store.compact(!has("--no-link"), &mut |line| println!("  {line}"));
            let mb = |b: u64| format!("{:.2} GB", b as f64 / 1e9);
            println!(
                "\nCompressed {} files: {} -> {}. Linked {} duplicate copies, {}. Saved {} in {:.0} s.",
                done.compressed,
                mb(done.before),
                mb(done.after),
                done.linked,
                mb(done.linked_bytes),
                mb(done.before.saturating_sub(done.after) + done.linked_bytes),
                started.elapsed().as_secs_f64()
            );
            for s in &done.skipped {
                eprintln!("Skipped: {s}");
            }
            ExitCode::SUCCESS
        }
        "uninstall" | "remove" if !rest.is_empty() => {
            let mut code = ExitCode::SUCCESS;
            for key in rest {
                match store.uninstall(key) {
                    Ok(p) => println!("Removed {}", p.name),
                    Err(e) => {
                        eprintln!("{e}");
                        code = ExitCode::FAILURE;
                    }
                }
            }
            code
        }
        _ => usage(),
    }
}
