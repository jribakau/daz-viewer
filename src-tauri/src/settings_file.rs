//! The settings file's safety: written through a temporary file and renamed into place, so a
//! crash or a full disk during a save leaves the old file, not half of a new one; and an
//! unreadable file is kept aside as `.bak` before the defaults take its place, so the next save
//! doesn't write over the only copy of what the user had set.

use std::fs;
use std::io::{self, Write};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};

/// Writes `bytes` to `path` all or nothing: to a sibling temporary file, flushed to disk, then renamed over it.
pub fn write_atomic(path: &Path, bytes: &[u8]) -> io::Result<()> {
    // its own name: two saves of one file at once are two temporaries, and the last rename wins
    static NEXT: AtomicU64 = AtomicU64::new(0);
    let tmp = sibling(path, &format!("tmp{}", NEXT.fetch_add(1, Ordering::Relaxed)));
    let write = || -> io::Result<()> {
        let mut f = fs::File::create(&tmp)?;
        f.write_all(bytes)?;
        f.sync_all()
    };
    write().and_then(|()| fs::rename(&tmp, path)).inspect_err(|_| {
        let _ = fs::remove_file(&tmp);
    })
}

/// Keeps a file that couldn't be read as settings: renamed to `<name>.bak`, replacing an older
/// one (the newest unreadable copy is the one worth having). Returns where it went.
pub fn set_aside(path: &Path) -> Option<PathBuf> {
    let bak = sibling(path, "bak");
    fs::rename(path, &bak).ok().map(|()| bak)
}

/// `settings.json` -> `settings.json.<ext>`, in the same folder (a rename can't cross volumes).
fn sibling(path: &Path, ext: &str) -> PathBuf {
    let mut name = path.file_name().map(|n| n.to_os_string()).unwrap_or_default();
    name.push(".");
    name.push(ext);
    path.with_file_name(name)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn dir(name: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("fv settings {name} {}", std::process::id()));
        let _ = fs::remove_dir_all(&d);
        fs::create_dir_all(&d).unwrap();
        d
    }

    #[test]
    fn replaces_the_file_whole_and_leaves_no_temporary() {
        let d = dir("atomic");
        let p = d.join("settings.json");
        write_atomic(&p, b"{\"a\":1}").unwrap();
        write_atomic(&p, b"{\"a\":2}").unwrap();
        assert_eq!(fs::read_to_string(&p).unwrap(), "{\"a\":2}");
        let names: Vec<_> = fs::read_dir(&d).unwrap().map(|e| e.unwrap().file_name().to_string_lossy().into_owned()).collect();
        assert_eq!(names, vec!["settings.json"], "no .tmp left behind");
        let _ = fs::remove_dir_all(&d);
    }

    #[test]
    fn a_failed_write_keeps_the_old_file_and_cleans_up() {
        let d = dir("failed");
        let p = d.join("settings.json");
        fs::write(&p, b"old").unwrap();
        // the destination is a folder: the rename fails after the temporary was written
        let blocked = d.join("blocked");
        fs::create_dir(&blocked).unwrap();
        assert!(write_atomic(&blocked, b"new").is_err());
        let mut names: Vec<_> = fs::read_dir(&d).unwrap().map(|e| e.unwrap().file_name().to_string_lossy().into_owned()).collect();
        names.sort();
        assert_eq!(names, vec!["blocked", "settings.json"], "the temporary is removed");
        assert_eq!(fs::read_to_string(&p).unwrap(), "old");
        let _ = fs::remove_dir_all(&d);
    }

    #[test]
    fn sets_an_unreadable_file_aside_and_replaces_an_older_backup() {
        let d = dir("aside");
        let p = d.join("settings.json");
        fs::write(&p, b"first, not json").unwrap();
        let bak = set_aside(&p).unwrap();
        assert_eq!(bak, d.join("settings.json.bak"));
        assert!(!p.exists());
        assert_eq!(fs::read_to_string(&bak).unwrap(), "first, not json");
        fs::write(&p, b"second, not json").unwrap();
        set_aside(&p).unwrap();
        assert_eq!(fs::read_to_string(&bak).unwrap(), "second, not json");
        assert!(set_aside(&p).is_none(), "nothing to set aside");
        let _ = fs::remove_dir_all(&d);
    }
}
