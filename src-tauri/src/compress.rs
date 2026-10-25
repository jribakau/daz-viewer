//! Making the installed library smaller without changing a file's name or what reads it. DAZ
//! geometry and presets (`.dsf`, `.duf`) are JSON that DAZ Studio, and this app, read gzipped or
//! plain; vendors ship about half of them plain, at four times the size. A plain one is gzipped in
//! place, through a temporary sibling renamed over it, so a crash leaves the old file or the new
//! one and never half of either. Byte-identical files (the same morphs shipped for two figures)
//! become hard links to one copy.

use rayon::prelude::*;
use std::collections::HashMap;
use std::fs;
use std::io::{self, BufReader, BufWriter, Read, Write};
use std::path::{Path, PathBuf};

const GZIP_MAGIC: [u8; 2] = [0x1f, 0x8b];

/// Files DAZ Studio reads gzipped: geometry, morphs and UV sets (`.dsf`) and presets (`.duf`).
/// Not `.dhdm` (binary, already dense), `.obj`, images or `.dsx`.
pub fn compressible(rel: &str) -> bool {
    let l = rel.to_lowercase();
    l.ends_with(".dsf") || l.ends_with(".duf")
}

/// Whether the file starts with the gzip magic. A file too short to tell is not gzip.
pub fn is_gzip(path: &Path) -> io::Result<bool> {
    let mut f = fs::File::open(path)?;
    let mut head = [0u8; 2];
    let n = f.read(&mut head)?;
    Ok(n == 2 && head == GZIP_MAGIC)
}

/// The temporary beside `dest` a write goes to before the rename.
fn temp_for(dest: &Path) -> PathBuf {
    let name = dest.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
    dest.with_file_name(format!("{name}.fvtmp"))
}

/// Gzips `src` to `dest` (which may be `src` itself), level 6: level 9 saves about one percent
/// more for three times the work. Returns the compressed size. On any error the temporary is
/// removed and `dest` is as it was.
pub fn gzip_to(src: &Path, dest: &Path) -> io::Result<u64> {
    let tmp = temp_for(dest);
    let write = || -> io::Result<u64> {
        let mut reader = BufReader::with_capacity(1 << 20, fs::File::open(src)?);
        let out = fs::File::create(&tmp)?;
        let mut enc = flate2::write::GzEncoder::new(BufWriter::with_capacity(1 << 20, out), flate2::Compression::new(6));
        io::copy(&mut reader, &mut enc)?;
        let mut out = enc.finish()?;
        out.flush()?;
        let file = out.into_inner().map_err(|e| e.into_error())?;
        file.sync_data()?;
        Ok(file.metadata()?.len())
    };
    match write() {
        Ok(size) => {
            if let Err(e) = fs::rename(&tmp, dest) {
                let _ = fs::remove_file(&tmp);
                return Err(e);
            }
            Ok(size)
        }
        Err(e) => {
            let _ = fs::remove_file(&tmp);
            Err(e)
        }
    }
}

/// Gzips a plain `.dsf`/`.duf` where it is. `Some((before, after))` when it did; `None` when the
/// file is not one to compress or is gzipped already.
pub fn compress_in_place(path: &Path) -> io::Result<Option<(u64, u64)>> {
    if !compressible(&path.to_string_lossy()) || is_gzip(path)? {
        return Ok(None);
    }
    let before = fs::metadata(path)?.len();
    let after = gzip_to(path, path)?;
    Ok(Some((before, after)))
}

/// What one compaction did.
#[derive(Clone, Debug, Default, PartialEq, serde::Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Compacted {
    /// Files gzipped, and their bytes before and after.
    pub compressed: usize,
    pub before: u64,
    pub after: u64,
    /// Duplicate copies replaced by hard links, and the bytes that freed.
    pub linked: usize,
    pub linked_bytes: u64,
    /// Files that could not be changed (open in another program, unreadable), with why.
    pub skipped: Vec<String>,
}

/// Gzips every plain `.dsf`/`.duf` in `paths`, in parallel, calling `progress(done, total)` after
/// each batch.
pub fn compress_all(paths: &[PathBuf], progress: &mut dyn FnMut(usize, usize)) -> Compacted {
    let candidates: Vec<&PathBuf> = paths.iter().filter(|p| compressible(&p.to_string_lossy())).collect();
    let mut out = Compacted::default();
    let total = candidates.len();
    let mut done = 0;
    for chunk in candidates.chunks(256) {
        let results: Vec<(&PathBuf, io::Result<Option<(u64, u64)>>)> = chunk.par_iter().map(|p| (*p, compress_in_place(p))).collect();
        for (p, r) in results {
            match r {
                Ok(Some((before, after))) => {
                    out.compressed += 1;
                    out.before += before;
                    out.after += after;
                }
                Ok(None) => {}
                Err(e) => out.skipped.push(format!("{}: {e}", p.display())),
            }
        }
        done += chunk.len();
        progress(done, total);
    }
    out
}

/// Which file on disk a path is: two hard links to one file share it.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
struct Identity(u64, u64, u64);

#[cfg(windows)]
fn identity(path: &Path) -> io::Result<Identity> {
    use std::os::windows::io::AsRawHandle;
    use windows_sys::Win32::Storage::FileSystem::{GetFileInformationByHandle, BY_HANDLE_FILE_INFORMATION};
    let f = fs::File::open(path)?;
    let mut info: BY_HANDLE_FILE_INFORMATION = unsafe { std::mem::zeroed() };
    // SAFETY: a valid open handle and a struct of the size the call expects
    if unsafe { GetFileInformationByHandle(f.as_raw_handle() as _, &mut info) } == 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(Identity(u64::from(info.dwVolumeSerialNumber), u64::from(info.nFileIndexHigh), u64::from(info.nFileIndexLow)))
}

#[cfg(not(windows))]
fn identity(path: &Path) -> io::Result<Identity> {
    use std::os::unix::fs::MetadataExt;
    let m = fs::metadata(path)?;
    Ok(Identity(m.dev(), m.ino(), 0))
}

/// FNV-1a over a whole file.
fn content_hash(path: &Path) -> io::Result<u64> {
    let mut r = BufReader::with_capacity(1 << 20, fs::File::open(path)?);
    let mut buf = vec![0u8; 1 << 20];
    let mut hash = 0xcbf29ce484222325u64;
    loop {
        let n = r.read(&mut buf)?;
        if n == 0 {
            break;
        }
        for b in &buf[..n] {
            hash ^= u64::from(*b);
            hash = hash.wrapping_mul(0x100000001b3);
        }
    }
    Ok(hash)
}

fn same_bytes(a: &Path, b: &Path) -> io::Result<bool> {
    let mut ra = BufReader::with_capacity(1 << 20, fs::File::open(a)?);
    let mut rb = BufReader::with_capacity(1 << 20, fs::File::open(b)?);
    let (mut ba, mut bb) = (vec![0u8; 1 << 20], vec![0u8; 1 << 20]);
    loop {
        let na = ra.read(&mut ba)?;
        let nb = rb.read(&mut bb)?;
        if na != nb || ba[..na] != bb[..nb] {
            return Ok(false);
        }
        if na == 0 {
            return Ok(true);
        }
    }
}

/// Replaces `dup` with a hard link to `keep`, through a temporary renamed over it.
fn link_over(keep: &Path, dup: &Path) -> io::Result<()> {
    let tmp = temp_for(dup);
    fs::hard_link(keep, &tmp)?;
    if let Err(e) = fs::rename(&tmp, dup) {
        let _ = fs::remove_file(&tmp);
        return Err(e);
    }
    Ok(())
}

/// Makes every set of byte-identical files of at least `min` bytes in `paths` hard links to one of
/// them. Files that are already one file are left alone. Returns what it linked into `out`.
pub fn link_duplicates(paths: &[PathBuf], min: u64, out: &mut Compacted, progress: &mut dyn FnMut(usize, usize)) {
    // by size first: files of different sizes can't be the same
    let mut by_size: HashMap<u64, Vec<&PathBuf>> = HashMap::new();
    for p in paths {
        if let Ok(m) = fs::metadata(p) {
            if m.is_file() && m.len() >= min {
                by_size.entry(m.len()).or_default().push(p);
            }
        }
    }
    let groups: Vec<(u64, Vec<&PathBuf>)> = by_size.into_iter().filter(|(_, l)| l.len() > 1).collect();
    let total = groups.len();
    for (done, (size, list)) in groups.into_iter().enumerate() {
        // one entry per file on disk, with the paths that are already it
        let mut ids: Vec<(Identity, &PathBuf)> = Vec::new();
        for p in list {
            match identity(p) {
                Ok(id) => {
                    if !ids.iter().any(|(i, _)| *i == id) {
                        ids.push((id, p));
                    }
                }
                Err(e) => out.skipped.push(format!("{}: {e}", p.display())),
            }
        }
        if ids.len() < 2 {
            progress(done + 1, total);
            continue;
        }
        let hashed: Vec<(&PathBuf, io::Result<u64>)> = ids.par_iter().map(|(_, p)| (*p, content_hash(p))).collect();
        let mut by_hash: HashMap<u64, Vec<&PathBuf>> = HashMap::new();
        for (p, h) in hashed {
            match h {
                Ok(h) => by_hash.entry(h).or_default().push(p),
                Err(e) => out.skipped.push(format!("{}: {e}", p.display())),
            }
        }
        for same in by_hash.into_values().filter(|l| l.len() > 1) {
            let keep = same[0];
            for dup in &same[1..] {
                // a hash agrees; the bytes must too before a file is replaced
                match same_bytes(keep, dup) {
                    Ok(true) => match link_over(keep, dup) {
                        Ok(()) => {
                            out.linked += 1;
                            out.linked_bytes += size;
                        }
                        Err(e) => out.skipped.push(format!("{}: {e}", dup.display())),
                    },
                    Ok(false) => {}
                    Err(e) => out.skipped.push(format!("{}: {e}", dup.display())),
                }
            }
        }
        progress(done + 1, total);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn scratch(name: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!("fv compress {name} {}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        dir
    }

    fn inflate(path: &Path) -> String {
        let mut out = String::new();
        flate2::read::GzDecoder::new(fs::File::open(path).unwrap()).read_to_string(&mut out).unwrap();
        out
    }

    #[test]
    fn gzips_a_plain_file_in_place_and_leaves_gzipped_and_other_files_alone() {
        let dir = scratch("inplace");
        let json = format!("{{\"asset_info\":{{\"type\":\"figure\"}},\"pad\":\"{}\"}}", "x".repeat(20_000));
        let dsf = dir.join("Item.dsf");
        fs::write(&dsf, &json).unwrap();
        let (before, after) = compress_in_place(&dsf).unwrap().unwrap();
        assert_eq!(before, json.len() as u64);
        assert!(after < before / 4, "{after} of {before}");
        assert!(is_gzip(&dsf).unwrap());
        assert_eq!(inflate(&dsf), json);
        assert_eq!(fs::read_dir(&dir).unwrap().count(), 1, "no temporary left");
        // the second pass finds it done
        assert_eq!(compress_in_place(&dsf).unwrap(), None);
        // not ours to compress
        let obj = dir.join("Thing.obj");
        fs::write(&obj, "v 0 0 0").unwrap();
        assert_eq!(compress_in_place(&obj).unwrap(), None);
        assert_eq!(fs::read_to_string(&obj).unwrap(), "v 0 0 0");
        assert!(!is_gzip(&obj).unwrap());
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn a_failed_write_leaves_the_destination_and_no_temporary() {
        let dir = scratch("fail");
        let dest = dir.join("Keep.duf");
        fs::write(&dest, "{}").unwrap();
        assert!(gzip_to(&dir.join("missing.duf"), &dest).is_err());
        assert_eq!(fs::read_to_string(&dest).unwrap(), "{}");
        assert_eq!(fs::read_dir(&dir).unwrap().count(), 1);
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn compresses_a_list_and_reports_what_it_did() {
        let dir = scratch("all");
        let text = format!("{{\"a\":\"{}\"}}", "y".repeat(5_000));
        let a = dir.join("a.dsf");
        let b = dir.join("b.duf");
        let c = dir.join("c.png");
        fs::write(&a, &text).unwrap();
        fs::write(&b, &text).unwrap();
        fs::write(&c, &text).unwrap();
        let mut calls = 0;
        let done = compress_all(&[a.clone(), b.clone(), c.clone(), dir.join("gone.dsf")], &mut |_, _| calls += 1);
        assert_eq!(done.compressed, 2);
        assert_eq!(done.before, 2 * text.len() as u64);
        assert!(done.after < done.before);
        assert_eq!(done.skipped.len(), 1, "{:?}", done.skipped);
        assert!(calls >= 1);
        assert_eq!(fs::read_to_string(&c).unwrap(), text);
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn links_identical_files_once_and_keeps_different_ones_apart() {
        let dir = scratch("link");
        let big = "z".repeat(4_000);
        let a = dir.join("g8/Morph.dhdm");
        let b = dir.join("g9/Morph.dhdm");
        let c = dir.join("g9/Other.dhdm");
        let small = dir.join("tiny.dhdm");
        for p in [&a, &b, &c] {
            fs::create_dir_all(p.parent().unwrap()).unwrap();
        }
        fs::write(&a, &big).unwrap();
        fs::write(&b, &big).unwrap();
        fs::write(&c, big.replace('z', "w")).unwrap();
        fs::write(&small, "zz").unwrap();
        let paths = vec![a.clone(), b.clone(), c.clone(), small.clone()];
        let mut out = Compacted::default();
        link_duplicates(&paths, 1_000, &mut out, &mut |_, _| {});
        assert_eq!((out.linked, out.linked_bytes), (1, big.len() as u64), "{:?}", out.skipped);
        assert_eq!(identity(&a).unwrap(), identity(&b).unwrap());
        assert_ne!(identity(&a).unwrap(), identity(&c).unwrap());
        assert_eq!(fs::read_to_string(&b).unwrap(), big);
        // already one file: nothing more to link
        let mut again = Compacted::default();
        link_duplicates(&paths, 1_000, &mut again, &mut |_, _| {});
        assert_eq!(again.linked, 0);
        // removing one name leaves the other, as uninstall relies on
        fs::remove_file(&a).unwrap();
        assert_eq!(fs::read_to_string(&b).unwrap(), big);
        let _ = fs::remove_dir_all(&dir);
    }
}
