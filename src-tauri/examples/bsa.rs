//! Looks into a Skyrim archive (.bsa), for checking the reader against real files.
//!
//!   cargo run --example bsa -- list <archive> [prefix]            its files under `prefix`, and how many
//!   cargo run --example bsa -- unpack <archive> <prefix> <folder> those files, unpacked under `folder`
//!
//! `prefix` is matched against the lowercased path with forward slashes ("meshes/armor/").

use figure_viewer_lib::bsa;
use std::path::{Component, Path, PathBuf};
use std::process::ExitCode;

/// `rel` under `folder`, or none when it would lead out of it.
fn inside(folder: &Path, rel: &str) -> Option<PathBuf> {
    let mut out = folder.to_path_buf();
    for c in Path::new(rel).components() {
        match c {
            Component::Normal(s) => out.push(s),
            Component::CurDir => {}
            _ => return None,
        }
    }
    Some(out)
}

fn main() -> ExitCode {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let (Some(verb), Some(archive)) = (args.first(), args.get(1)) else {
        println!("Usage:\n  bsa list <archive> [prefix]\n  bsa unpack <archive> <prefix> <folder>");
        return ExitCode::FAILURE;
    };
    let a = match bsa::open(Path::new(archive)) {
        Ok(a) => a,
        Err(e) => {
            println!("{archive}: {e}");
            return ExitCode::FAILURE;
        }
    };
    let prefix = args.get(2).map(|p| p.to_lowercase()).unwrap_or_default();
    let chosen: Vec<&bsa::Entry> = a.entries.iter().filter(|e| e.rel.to_lowercase().starts_with(&prefix)).collect();
    match (verb.as_str(), args.get(3)) {
        ("list", _) => {
            for e in &chosen {
                println!("{}", e.rel);
            }
            println!("{} of {} files, {} bytes packed", chosen.len(), a.entries.len(), chosen.iter().map(|e| e.stored()).sum::<u64>());
        }
        ("unpack", Some(folder)) => {
            let (mut done, mut failed, mut bytes) = (0, 0, 0usize);
            for e in &chosen {
                let written = inside(Path::new(folder), &e.rel).ok_or_else(|| "its name leads out of the folder".to_string()).and_then(|dest| {
                    let data = a.read(e)?;
                    std::fs::create_dir_all(dest.parent().unwrap_or(Path::new(folder))).map_err(|e| e.to_string())?;
                    bytes += data.len();
                    std::fs::write(dest, data).map_err(|e| e.to_string())
                });
                match written {
                    Ok(()) => done += 1,
                    Err(why) => {
                        failed += 1;
                        println!("{}: {why}", e.rel);
                    }
                }
            }
            println!("{done} files unpacked ({bytes} bytes), {failed} failed");
        }
        _ => return ExitCode::FAILURE,
    }
    ExitCode::SUCCESS
}
