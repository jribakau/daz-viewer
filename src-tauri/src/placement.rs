//! Putting a package's files into the library so that a failure leaves it as it was. Files are
//! placed one by one and the package record is written last; a failure between (a full disk, a
//! locked file, an unreadable source) used to leave files that no record lists, which Uninstall
//! cannot find. A `Placement` remembers what it created, and `undo` takes it away again.

use crate::compress;
use std::fs;
use std::io;
use std::path::{Path, PathBuf};

pub struct Placement {
    library: PathBuf,
    /// Files this placement created. One that was already there is not listed: its content is
    /// replaced (it cannot be restored) but it is not ours to delete.
    fresh: Vec<PathBuf>,
}

impl Placement {
    pub fn new(library: &Path) -> Self {
        Self { library: library.to_path_buf(), fresh: Vec::new() }
    }

    /// Copies (or, for staged files, moves) `src` to `rel` under the library. With `compress`, a
    /// plain `.dsf`/`.duf` is gzipped on the way (compress.rs). Returns the placed file's size.
    pub fn place(&mut self, src: &Path, rel: &str, move_file: bool, compress: bool) -> io::Result<u64> {
        let dest = self.library.join(rel);
        if let Some(parent) = dest.parent() {
            fs::create_dir_all(parent)?;
        }
        let existed = dest.is_file();
        let size = if compress && compress::compressible(rel) && !compress::is_gzip(src)? {
            // written through a temporary beside `dest`, so a failure leaves what was there
            let size = compress::gzip_to(src, &dest)?;
            if move_file {
                let _ = fs::remove_file(src);
            }
            size
        } else {
            let moved = move_file && fs::rename(src, &dest).is_ok();
            if !moved {
                if let Err(e) = fs::copy(src, &dest) {
                    // a copy that stopped halfway leaves a partial file
                    if !existed {
                        let _ = fs::remove_file(&dest);
                    }
                    return Err(e);
                }
            }
            fs::metadata(&dest)?.len()
        };
        if !existed {
            self.fresh.push(dest);
        }
        Ok(size)
    }

    /// Removes what was created, and the folders that leaves empty.
    pub fn undo(self) {
        let mut dirs = std::collections::BTreeSet::new();
        for file in &self.fresh {
            let _ = fs::remove_file(file);
            let mut d = file.parent();
            while let Some(dir) = d.filter(|d| d.starts_with(&self.library) && *d != self.library) {
                dirs.insert(dir.to_path_buf());
                d = dir.parent();
            }
        }
        prune_empty(&dirs.into_iter().collect::<Vec<_>>());
    }

    #[cfg(test)]
    pub fn created(&self) -> usize {
        self.fresh.len()
    }
}

/// Removes the given folders where they are empty, the deepest first so parents empty out before
/// they are reached.
pub fn prune_empty(dirs: &[PathBuf]) {
    let mut dirs = dirs.to_vec();
    dirs.sort_by_key(|d| std::cmp::Reverse(d.components().count()));
    for d in dirs {
        let _ = fs::remove_dir(d);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn scratch(name: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!("fv placement {name} {}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        dir
    }

    fn write(path: &Path, text: &str) -> PathBuf {
        fs::create_dir_all(path.parent().unwrap()).unwrap();
        fs::write(path, text).unwrap();
        path.to_path_buf()
    }

    #[test]
    fn places_files_and_undo_takes_them_away_with_their_folders() {
        let dir = scratch("undo");
        let src = write(&dir.join("src/a.duf"), "a");
        let lib = dir.join("lib");
        let mut p = Placement::new(&lib);
        p.place(&src, "People/Genesis 9/a.duf", false, false).unwrap();
        assert_eq!(fs::read_to_string(lib.join("People/Genesis 9/a.duf")).unwrap(), "a");
        assert_eq!(p.created(), 1);
        p.undo();
        assert!(!lib.join("People").exists(), "the folders it made are gone");
        assert!(lib.exists() && src.exists(), "the library and the source stay");
    }

    #[test]
    fn a_failure_midway_leaves_the_library_as_it_was() {
        let dir = scratch("midway");
        let lib = dir.join("lib");
        write(&lib.join("data/Keep/old.dsf"), "old");
        let a = write(&dir.join("src/a.dsf"), "a");
        let b = write(&dir.join("src/b.dsf"), "b");
        let missing = dir.join("src/gone.dsf");
        let files = [(a, "data/New/a.dsf"), (b, "data/Keep/b.dsf"), (missing, "data/New/c.dsf")];
        let mut p = Placement::new(&lib);
        let mut failed = None;
        for (src, rel) in &files {
            if let Err(e) = p.place(src, rel, false, false) {
                failed = Some(format!("{rel}: {e}"));
                break;
            }
        }
        assert!(failed.unwrap().starts_with("data/New/c.dsf"));
        assert_eq!(p.created(), 2);
        p.undo();
        assert!(!lib.join("data/New").exists());
        assert!(!lib.join("data/Keep/b.dsf").exists());
        // what was there before is untouched, folder included
        assert_eq!(fs::read_to_string(lib.join("data/Keep/old.dsf")).unwrap(), "old");
    }

    #[test]
    fn a_compressed_placement_is_gzip_that_reads_back_and_undo_removes_it() {
        let dir = scratch("compress");
        let lib = dir.join("lib");
        let json = format!("{{\"asset_info\":{{\"type\":\"wearable\"}},\"pad\":\"{}\"}}", "p".repeat(8_000));
        let staged = write(&dir.join("staging/Coat.duf"), &json);
        let png = write(&dir.join("staging/Coat.png"), "png");
        let mut p = Placement::new(&lib);
        let size = p.place(&staged, "People/Genesis 9/Coat.duf", true, true).unwrap();
        assert!(size < json.len() as u64 / 4);
        assert!(!staged.exists(), "a staged file is consumed");
        let placed = lib.join("People/Genesis 9/Coat.duf");
        assert!(compress::is_gzip(&placed).unwrap());
        let mut back = String::new();
        std::io::Read::read_to_string(&mut flate2::read::GzDecoder::new(fs::File::open(&placed).unwrap()), &mut back).unwrap();
        assert_eq!(back, json);
        // other files are placed as they are
        assert_eq!(p.place(&png, "People/Genesis 9/Coat.png", false, true).unwrap(), 3);
        assert_eq!(fs::read_to_string(lib.join("People/Genesis 9/Coat.png")).unwrap(), "png");
        assert_eq!(p.created(), 2);
        p.undo();
        assert!(!lib.join("People").exists());
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn a_file_that_was_already_there_is_not_deleted_by_undo() {
        let dir = scratch("existing");
        let lib = dir.join("lib");
        write(&lib.join("data/shared.dsf"), "someone else's");
        let src = write(&dir.join("src/shared.dsf"), "ours");
        let mut p = Placement::new(&lib);
        p.place(&src, "data/shared.dsf", false, false).unwrap();
        assert_eq!(p.created(), 0);
        p.undo();
        assert!(lib.join("data/shared.dsf").is_file());
    }

    #[test]
    fn staged_files_move_and_undo_still_removes_them() {
        let dir = scratch("staged");
        let src = write(&dir.join("stage/a.duf"), "a");
        let lib = dir.join("lib");
        let mut p = Placement::new(&lib);
        p.place(&src, "x/a.duf", true, false).unwrap();
        assert!(!src.exists(), "moved, not copied");
        p.undo();
        assert!(!lib.join("x").exists());
    }

    #[test]
    fn a_nested_folder_that_others_use_is_kept() {
        let dir = scratch("nested");
        let lib = dir.join("lib");
        write(&lib.join("data/Vendor/Other/o.dsf"), "o");
        let src = write(&dir.join("src/n.dsf"), "n");
        let mut p = Placement::new(&lib);
        p.place(&src, "data/Vendor/New/n.dsf", false, false).unwrap();
        p.undo();
        assert!(lib.join("data/Vendor/Other/o.dsf").is_file());
        assert!(!lib.join("data/Vendor/New").exists());
    }
}
