//! The Library's saved index: the installed packages and one DAZ library scan, written after each
//! compute and read back on the next launch. A part whose signature or root no longer matches is
//! left out, so the window never shows a list for a different folder.

use crate::settings_file;
use serde::de::DeserializeOwned;
use serde::{Deserialize, Serialize};
use std::fs;
use std::io;
use std::path::{Path, PathBuf};
use std::time::UNIX_EPOCH;

pub const INDEX_VERSION: u32 = 3;

#[derive(Serialize, Deserialize)]
struct IndexFile<T> {
    version: u32,
    signature: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    root: Option<String>,
    value: T,
}

/// Hash of the names, sizes and modification times of the `*.json` files in `dir`.
pub fn directory_signature(dir: &Path) -> String {
    let mut rows: Vec<(String, u64, u64)> = Vec::new();
    if let Ok(read) = fs::read_dir(dir) {
        for entry in read.flatten() {
            let name = entry.file_name().to_string_lossy().into_owned();
            if !name.to_lowercase().ends_with(".json") {
                continue;
            }
            let meta = entry.metadata().ok();
            let size = meta.as_ref().map(|m| m.len()).unwrap_or(0);
            let mtime = meta
                .and_then(|m| m.modified().ok())
                .and_then(|t| t.duration_since(UNIX_EPOCH).ok())
                .map(|d| d.as_nanos() as u64)
                .unwrap_or(0);
            rows.push((name, size, mtime));
        }
    }
    rows.sort();
    let mut hash = 0xcbf29ce484222325u64;
    for (name, size, mtime) in rows {
        hash = fnv(name.as_bytes(), hash);
        hash = fnv(&size.to_le_bytes(), hash);
        hash = fnv(&mtime.to_le_bytes(), hash);
    }
    format!("{hash:016x}")
}

/// The saved value when the version, signature and root all match. `root` of `None` ignores the stored root.
pub fn read<T: DeserializeOwned>(path: &Path, signature: &str, root: Option<&str>) -> Option<T> {
    let bytes = fs::read(path).ok()?;
    let file: IndexFile<T> = serde_json::from_slice(&bytes).ok()?;
    if file.version != INDEX_VERSION || file.signature != signature {
        return None;
    }
    if let Some(root) = root {
        if file.root.as_deref() != Some(root) {
            return None;
        }
    }
    Some(file.value)
}

/// Writes the index, unless the file already holds these bytes. Returns whether it wrote.
pub fn write<T: Serialize>(path: &Path, signature: &str, root: Option<&str>, value: &T) -> io::Result<bool> {
    #[derive(Serialize)]
    struct Out<'a, T> {
        version: u32,
        signature: &'a str,
        #[serde(skip_serializing_if = "Option::is_none")]
        root: Option<&'a str>,
        value: &'a T,
    }
    let file = Out { version: INDEX_VERSION, signature, root, value };
    let bytes = serde_json::to_vec(&file).map_err(|e| io::Error::new(io::ErrorKind::InvalidData, e))?;
    if fs::read(path).ok().as_deref() == Some(bytes.as_slice()) {
        return Ok(false);
    }
    if let Some(parent) = path.parent() {
        fs::create_dir_all(parent)?;
    }
    settings_file::write_atomic(path, &bytes)?;
    Ok(true)
}

pub fn installed_path(cache: &Path) -> PathBuf {
    cache.join("library-installed.json")
}

pub fn daz_path(cache: &Path) -> PathBuf {
    cache.join("library-daz.json")
}

fn fnv(bytes: &[u8], mut hash: u64) -> u64 {
    for byte in bytes {
        hash ^= *byte as u64;
        hash = hash.wrapping_mul(0x100000001b3);
    }
    hash
}

#[cfg(test)]
mod tests {
    use super::*;

    fn dir(name: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("fv index {name} {}", std::process::id()));
        let _ = fs::remove_dir_all(&d);
        fs::create_dir_all(&d).unwrap();
        d
    }

    #[test]
    fn round_trip_and_a_second_write_is_skipped() {
        let d = dir("round");
        let path = d.join("library-installed.json");
        assert!(write(&path, "sig", None, &vec!["a".to_string()]).unwrap());
        assert_eq!(read::<Vec<String>>(&path, "sig", None).unwrap(), vec!["a".to_string()]);
        assert!(!write(&path, "sig", None, &vec!["a".to_string()]).unwrap(), "unchanged bytes are not written again");
        let _ = fs::remove_dir_all(&d);
    }

    #[test]
    fn a_different_signature_is_not_the_saved_list() {
        let d = dir("sig");
        let path = d.join("library-installed.json");
        write(&path, "one", None, &vec![1]).unwrap();
        assert!(read::<Vec<i32>>(&path, "two", None).is_none());
        let _ = fs::remove_dir_all(&d);
    }

    #[test]
    fn a_different_root_is_not_the_saved_scan() {
        let d = dir("root");
        let path = d.join("library-daz.json");
        write(&path, "sig", Some("F:/daz"), &vec!["People/Genesis 9/Genesis 9.duf"]).unwrap();
        assert!(read::<Vec<String>>(&path, "sig", Some("D:/other")).is_none());
        assert_eq!(read::<Vec<String>>(&path, "sig", Some("F:/daz")).unwrap().len(), 1);
        let _ = fs::remove_dir_all(&d);
    }

    #[test]
    fn the_signature_changes_when_a_record_does() {
        let d = dir("records");
        fs::write(d.join("a.json"), b"{}").unwrap();
        let first = directory_signature(&d);
        fs::write(d.join("a.json"), b"{ }").unwrap();
        assert_ne!(directory_signature(&d), first);
        let _ = fs::remove_dir_all(&d);
    }
}
