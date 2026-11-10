//! Skyrim's packed archives (.bsa), read as far as installing a mod needs: the list of what is
//! packed, and one file's bytes. Version 105 (Special Edition, LZ4 frames) and 104 (the original
//! game, zlib), as UESP's "Archive File Format" lays them out: a header, a record per folder, then
//! each folder's name and its files' records, the file names, and the data the records point at.
//!
//! An archive is a download and is treated as one: every count and offset is checked against the
//! file's length, a file's unpacked size is capped, and nothing in it is run. Its names are returned
//! as they are; the caller keeps them inside the folder it writes to (skyrim.rs).

use std::fs::File;
use std::io::{Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};

/// The most one unpacked file may be: a 16K texture with its mips is under half of this.
const MAX_FILE: usize = 1 << 30;
/// The most the folder and file records may take, read whole.
const MAX_DIRECTORY: u64 = 256 << 20;

/// One packed file.
#[derive(Debug, Clone)]
pub struct Entry {
    /// Its path in the game's Data folder, as the archive spells it, with forward slashes.
    pub rel: String,
    offset: u64,
    size: u32,
    compressed: bool,
}

impl Entry {
    /// The bytes it takes in the archive, packed.
    pub fn stored(&self) -> u64 {
        self.size as u64
    }
}

#[derive(Debug)]
pub struct Archive {
    path: PathBuf,
    length: u64,
    version: u32,
    embedded_names: bool,
    pub entries: Vec<Entry>,
}

fn damaged() -> String {
    "it is cut short or damaged".to_string()
}

struct Cursor<'a> {
    data: &'a [u8],
    at: usize,
}

impl<'a> Cursor<'a> {
    fn take(&mut self, n: usize) -> Result<&'a [u8], String> {
        let end = self.at.checked_add(n).filter(|&e| e <= self.data.len()).ok_or_else(damaged)?;
        let out = &self.data[self.at..end];
        self.at = end;
        Ok(out)
    }
    fn u8(&mut self) -> Result<u8, String> {
        Ok(self.take(1)?[0])
    }
    fn u32(&mut self) -> Result<u32, String> {
        Ok(u32::from_le_bytes(self.take(4)?.try_into().unwrap()))
    }
}

/// The archive's names are single bytes (Windows-1252 in practice): each as the character of its number.
fn text(bytes: &[u8]) -> String {
    bytes.iter().map(|&b| b as char).collect()
}

/// Opens an archive and reads its list of files.
pub fn open(path: &Path) -> Result<Archive, String> {
    let mut file = File::open(path).map_err(|e| e.to_string())?;
    let length = file.metadata().map_err(|e| e.to_string())?.len();
    let mut head = [0u8; 36];
    file.read_exact(&mut head).map_err(|_| "it isn't a Skyrim archive".to_string())?;
    if &head[0..4] != b"BSA\0" {
        return Err("it isn't a Skyrim archive".into());
    }
    let word = |i: usize| u32::from_le_bytes(head[i..i + 4].try_into().unwrap());
    let (version, records_at, flags, folders, files) = (word(4), word(8) as u64, word(12), word(16) as usize, word(20) as usize);
    if version != 104 && version != 105 {
        return Err(format!("it is an archive of another game (version {version})"));
    }
    if flags & 0x40 != 0 {
        return Err("it is an Xbox 360 archive".into());
    }
    if flags & 0x3 != 0x3 {
        return Err("it keeps no names for its files".into());
    }
    let (folder_names, file_names) = (word(24) as u64, word(28) as u64);
    let record = if version == 105 { 24u64 } else { 16 };
    // folder records, each folder's name (a length before it) and file records, the file names
    let directory = (folders as u64) * record + folder_names + folders as u64 + (files as u64) * 16 + file_names;
    if directory > MAX_DIRECTORY || records_at.checked_add(directory).is_none_or(|end| end > length) {
        return Err(damaged());
    }
    let mut buf = vec![0u8; directory as usize];
    file.seek(SeekFrom::Start(records_at)).map_err(|e| e.to_string())?;
    file.read_exact(&mut buf).map_err(|_| damaged())?;
    let mut c = Cursor { data: &buf, at: 0 };

    let mut counts = Vec::with_capacity(folders);
    for _ in 0..folders {
        let r = c.take(record as usize)?;
        counts.push(u32::from_le_bytes(r[8..12].try_into().unwrap()) as usize);
    }
    if counts.iter().sum::<usize>() != files {
        return Err(damaged());
    }
    let default_compressed = flags & 0x4 != 0;
    let mut entries: Vec<Entry> = Vec::with_capacity(files);
    let mut folder_of = Vec::with_capacity(files);
    for count in counts {
        let len = c.u8()? as usize;
        let name = c.take(len)?;
        let folder = text(name.strip_suffix(&[0]).unwrap_or(name)).replace('\\', "/");
        for _ in 0..count {
            c.take(8)?; // the name's hash
            let size = c.u32()?;
            let offset = c.u32()? as u64;
            entries.push(Entry { rel: String::new(), offset, size: size & 0x3FFF_FFFF, compressed: default_compressed != (size & 0x4000_0000 != 0) });
            folder_of.push(folder.clone());
        }
    }
    let names = c.take(file_names as usize)?;
    let mut names = names.split(|&b| b == 0);
    for (e, folder) in entries.iter_mut().zip(folder_of) {
        let name = text(names.next().ok_or_else(damaged)?);
        if name.is_empty() {
            return Err(damaged());
        }
        e.rel = if folder.is_empty() { name } else { format!("{folder}/{name}") };
    }
    Ok(Archive { path: path.to_path_buf(), length, version, embedded_names: flags & 0x100 != 0, entries })
}

impl Archive {
    /// One file's bytes, unpacked.
    pub fn read(&self, e: &Entry) -> Result<Vec<u8>, String> {
        if e.offset.checked_add(e.size as u64).is_none_or(|end| end > self.length) {
            return Err(damaged());
        }
        let mut file = File::open(&self.path).map_err(|e| e.to_string())?;
        file.seek(SeekFrom::Start(e.offset)).map_err(|e| e.to_string())?;
        let mut raw = vec![0u8; e.size as usize];
        file.read_exact(&mut raw).map_err(|_| damaged())?;
        let mut c = Cursor { data: &raw, at: 0 };
        if self.embedded_names {
            // the file's own path before its data, a length and that many letters
            let len = c.u8()? as usize;
            c.take(len)?;
        }
        if !e.compressed {
            return Ok(raw[c.at..].to_vec());
        }
        let unpacked = c.u32()? as usize;
        if unpacked > MAX_FILE {
            return Err("a file in it is larger than this unpacks".into());
        }
        let packed = &raw[c.at..];
        let out = if self.version == 105 { lz4_frame(packed, unpacked)? } else { zlib(packed, unpacked)? };
        if out.len() != unpacked {
            return Err(damaged());
        }
        Ok(out)
    }
}

fn zlib(packed: &[u8], unpacked: usize) -> Result<Vec<u8>, String> {
    let mut out = Vec::with_capacity(unpacked.min(1 << 24));
    flate2::read::ZlibDecoder::new(packed).take(unpacked as u64 + 1).read_to_end(&mut out).map_err(|_| damaged())?;
    Ok(out)
}

/// An LZ4 frame unpacked, to no more than `limit` bytes. Blocks may refer back into the ones before
/// them, so all go into one buffer. Checksums aren't checked: the length is, by the caller.
fn lz4_frame(src: &[u8], limit: usize) -> Result<Vec<u8>, String> {
    let mut c = Cursor { data: src, at: 0 };
    if c.u32()? != 0x184D_2204 {
        return Err(damaged());
    }
    let flags = c.u8()?;
    c.u8()?; // the largest block's size
    if flags >> 6 != 1 || flags & 0x01 != 0 {
        return Err("a file in it is packed in a way this doesn't unpack".into());
    }
    if flags & 0x08 != 0 {
        c.take(8)?; // the unpacked size
    }
    c.u8()?; // the header's checksum
    let mut out = Vec::with_capacity(limit.min(1 << 24));
    loop {
        let size = c.u32()?;
        if size == 0 {
            break;
        }
        let block = c.take((size & 0x7FFF_FFFF) as usize)?;
        if flags & 0x10 != 0 {
            c.take(4)?; // the block's checksum
        }
        if size & 0x8000_0000 != 0 {
            if out.len() + block.len() > limit {
                return Err(damaged());
            }
            out.extend_from_slice(block);
        } else {
            lz4_block(block, &mut out, limit)?;
        }
    }
    Ok(out)
}

/// One LZ4 block onto `out`: runs of literal bytes, each followed by a copy of bytes already out.
fn lz4_block(src: &[u8], out: &mut Vec<u8>, limit: usize) -> Result<(), String> {
    let mut c = Cursor { data: src, at: 0 };
    // a count of 15 goes on in the bytes after it, each adding up to 255
    fn more(c: &mut Cursor, mut n: usize) -> Result<usize, String> {
        if n == 15 {
            loop {
                let b = c.u8()?;
                n = n.checked_add(b as usize).ok_or_else(damaged)?;
                if b != 255 {
                    break;
                }
            }
        }
        Ok(n)
    }
    while c.at < src.len() {
        let token = c.u8()?;
        let literals = more(&mut c, (token >> 4) as usize)?;
        let run = c.take(literals)?;
        if out.len() + run.len() > limit {
            return Err(damaged());
        }
        out.extend_from_slice(run);
        if c.at == src.len() {
            break; // the last run has no copy after it
        }
        let back = u16::from_le_bytes(c.take(2)?.try_into().unwrap()) as usize;
        let count = more(&mut c, (token & 15) as usize)?.checked_add(4).ok_or_else(damaged)?;
        if back == 0 || back > out.len() || out.len() + count > limit {
            return Err(damaged());
        }
        // byte by byte: a copy may run into what it is writing
        let from = out.len() - back;
        for k in 0..count {
            out.push(out[from + k]);
        }
    }
    Ok(())
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    use std::io::Write;

    /// A file to pack: its folder and name, its bytes unpacked, and those as stored when it is packed
    /// (an LZ4 frame for version 105, a zlib stream for 104).
    pub(crate) struct Packed<'a> {
        pub folder: &'a str,
        pub name: &'a str,
        pub data: &'a [u8],
        pub stored: Option<Vec<u8>>,
    }

    /// An LZ4 frame holding `data` as one block left unpacked.
    pub(crate) fn stored_frame(data: &[u8]) -> Vec<u8> {
        let mut f = vec![0x04, 0x22, 0x4D, 0x18, 0x60, 0x40, 0x82];
        f.extend_from_slice(&(data.len() as u32 | 0x8000_0000).to_le_bytes());
        f.extend_from_slice(data);
        f.extend_from_slice(&0u32.to_le_bytes());
        f
    }

    /// An archive of `files`, grouped by folder in the order given. `embed`: each file's path before
    /// its data, as Special Edition's texture archives have it.
    pub(crate) fn archive(version: u32, embed: bool, files: &[Packed]) -> Vec<u8> {
        let mut folders: Vec<&str> = Vec::new();
        for f in files {
            if !folders.contains(&f.folder) {
                folders.push(f.folder);
            }
        }
        let record = if version == 105 { 24 } else { 16 };
        let folder_names: usize = folders.iter().map(|f| f.len() + 1).sum();
        let file_names: usize = files.iter().map(|f| f.name.len() + 1).sum();
        let mut out = Vec::new();
        out.extend_from_slice(b"BSA\0");
        for v in [version, 36, 0x3 | if embed { 0x100 } else { 0 }, folders.len() as u32, files.len() as u32, folder_names as u32, file_names as u32, 0] {
            out.extend_from_slice(&v.to_le_bytes());
        }
        let data_at = 36 + folders.len() * record + folder_names + folders.len() + files.len() * 16 + file_names;
        for folder in &folders {
            out.extend_from_slice(&0u64.to_le_bytes());
            out.extend_from_slice(&(files.iter().filter(|f| f.folder == *folder).count() as u32).to_le_bytes());
            out.extend_from_slice(&vec![0u8; record - 12]);
        }
        let mut blobs: Vec<u8> = Vec::new();
        let mut names: Vec<u8> = Vec::new();
        for folder in &folders {
            out.push(folder.len() as u8 + 1);
            out.extend_from_slice(folder.as_bytes());
            out.push(0);
            for f in files.iter().filter(|f| f.folder == *folder) {
                let mut blob = Vec::new();
                if embed {
                    let path = format!("{}\\{}", f.folder, f.name);
                    blob.push(path.len() as u8);
                    blob.extend_from_slice(path.as_bytes());
                }
                match &f.stored {
                    Some(stored) => {
                        blob.extend_from_slice(&(f.data.len() as u32).to_le_bytes());
                        blob.extend_from_slice(stored);
                    }
                    None => blob.extend_from_slice(f.data),
                }
                out.extend_from_slice(&0u64.to_le_bytes());
                // the archive isn't packed by default: the size's bit 30 marks a file that is
                out.extend_from_slice(&(blob.len() as u32 | if f.stored.is_some() { 0x4000_0000 } else { 0 }).to_le_bytes());
                out.extend_from_slice(&((data_at + blobs.len()) as u32).to_le_bytes());
                blobs.extend_from_slice(&blob);
                names.extend_from_slice(f.name.as_bytes());
                names.push(0);
            }
        }
        out.extend_from_slice(&names);
        assert_eq!(out.len(), data_at);
        out.extend_from_slice(&blobs);
        out
    }

    fn written(name: &str, bytes: &[u8]) -> PathBuf {
        let path = std::env::temp_dir().join(format!("fv bsa {} {name}", std::process::id()));
        File::create(&path).unwrap().write_all(bytes).unwrap();
        path
    }

    #[test]
    fn lz4_blocks_unpack() {
        // four letters, then twelve copied from four back (a copy that runs into itself), then three more
        let mut out = Vec::new();
        lz4_block(&[0x48, b'a', b'b', b'c', b'd', 4, 0, 0x30, b'X', b'Y', b'Z'], &mut out, 64).unwrap();
        assert_eq!(out, b"abcdabcdabcdabcdXYZ");
        // counts that go on past 15: twenty letters, then 300 copied from one back
        let mut src = vec![0xFF, 5];
        src.extend_from_slice(&[b'q'; 20]);
        src.extend_from_slice(&[1, 0, 255, 26]);
        let mut out = Vec::new();
        lz4_block(&src, &mut out, 4096).unwrap();
        assert_eq!(out, vec![b'q'; 320]);
        // more than it may unpack to, a copy from before the start, a block cut short: errors, no panic
        assert!(lz4_block(&src, &mut Vec::new(), 100).is_err());
        assert!(lz4_block(&[0x10, b'a', 9, 0], &mut Vec::new(), 64).is_err());
        assert!(lz4_block(&[0x40, b'a'], &mut Vec::new(), 64).is_err());
        assert!(lz4_block(&[0x1F, b'a', 1, 0, 255], &mut Vec::new(), 64).is_err());
    }

    #[test]
    fn an_archive_lists_and_unpacks_its_files() {
        // a frame of one packed block and one stored after it
        let mut frame = vec![0x04, 0x22, 0x4D, 0x18, 0x60, 0x40, 0x82];
        let block = [0x48, b'a', b'b', b'c', b'd', 4, 0, 0x30, b'X', b'Y', b'Z'];
        frame.extend_from_slice(&(block.len() as u32).to_le_bytes());
        frame.extend_from_slice(&block);
        frame.extend_from_slice(&(2u32 | 0x8000_0000).to_le_bytes());
        frame.extend_from_slice(b"!!");
        frame.extend_from_slice(&0u32.to_le_bytes());
        for embed in [false, true] {
            let bytes = archive(
                105,
                embed,
                &[
                    Packed { folder: "meshes\\armor\\test", name: "dress_1.nif", data: b"abcdabcdabcdabcdXYZ!!", stored: Some(frame.clone()) },
                    Packed { folder: "meshes\\armor\\test", name: "dress_0.nif", data: b"plain", stored: None },
                    Packed { folder: "textures\\armor\\test", name: "dress_d.dds", data: b"texture", stored: Some(stored_frame(b"texture")) },
                ],
            );
            let path = written(if embed { "embed.bsa" } else { "plain.bsa" }, &bytes);
            let a = open(&path).unwrap();
            let rels: Vec<&str> = a.entries.iter().map(|e| e.rel.as_str()).collect();
            assert_eq!(rels, vec!["meshes/armor/test/dress_1.nif", "meshes/armor/test/dress_0.nif", "textures/armor/test/dress_d.dds"]);
            assert_eq!(a.read(&a.entries[0]).unwrap(), b"abcdabcdabcdabcdXYZ!!");
            assert_eq!(a.read(&a.entries[1]).unwrap(), b"plain");
            assert_eq!(a.read(&a.entries[2]).unwrap(), b"texture");
            let _ = std::fs::remove_file(&path);
        }
    }

    #[test]
    fn the_original_games_archives_unpack_with_zlib() {
        let mut z = flate2::write::ZlibEncoder::new(Vec::new(), flate2::Compression::default());
        z.write_all(b"an older mesh, an older mesh").unwrap();
        let bytes = archive(104, false, &[Packed { folder: "meshes", name: "old.nif", data: b"an older mesh, an older mesh", stored: Some(z.finish().unwrap()) }]);
        let path = written("old.bsa", &bytes);
        let a = open(&path).unwrap();
        assert_eq!(a.read(&a.entries[0]).unwrap(), b"an older mesh, an older mesh");
        let _ = std::fs::remove_file(&path);
    }

    /// A real archive, named by FV_BSA: every tenth file unpacks, its meshes as NIF files and its
    /// textures as DDS ones. Run with: cargo test --lib -- --ignored reads_a_real_archive --nocapture
    #[test]
    #[ignore]
    fn reads_a_real_archive() {
        let Some(path) = std::env::var_os("FV_BSA") else { return };
        let a = open(Path::new(&path)).unwrap();
        let (mut meshes, mut textures, mut other, mut bytes) = (0, 0, 0, 0usize);
        for e in a.entries.iter().step_by(10) {
            let data = a.read(e).unwrap_or_else(|why| panic!("{}: {why}", e.rel));
            bytes += data.len();
            let lower = e.rel.to_lowercase();
            if lower.ends_with(".nif") {
                assert!(data.starts_with(b"Gamebryo File Format"), "{}", e.rel);
                meshes += 1;
            } else if lower.ends_with(".dds") {
                assert!(data.starts_with(b"DDS "), "{}", e.rel);
                textures += 1;
            } else {
                other += 1;
            }
        }
        println!("version {}, {} files; read {meshes} meshes, {textures} textures, {other} others, {bytes} bytes; first {}", a.version, a.entries.len(), a.entries[0].rel);
        assert!(meshes + textures + other > 0);
    }

    #[test]
    fn a_damaged_archive_is_an_error_not_a_crash() {
        let good = archive(105, false, &[Packed { folder: "meshes", name: "a.nif", data: b"abcdef", stored: Some(stored_frame(b"abcdef")) }]);
        // cut anywhere in its records
        for n in [0, 3, 20, 36, 50, good.len() - 30] {
            let path = written("cut.bsa", &good[..n.min(good.len())]);
            assert!(open(&path).is_err(), "cut at {n}");
            let _ = std::fs::remove_file(&path);
        }
        // cut in its data: listed, and the file is an error
        let path = written("short.bsa", &good[..good.len() - 4]);
        let a = open(&path).unwrap();
        assert!(a.read(&a.entries[0]).is_err());
        // more folders and files than it has room for
        let mut wild = good.clone();
        wild[16..24].copy_from_slice(&[0xFF; 8]);
        std::fs::write(&path, &wild).unwrap();
        assert!(open(&path).is_err());
        // a file said to unpack to more than it does, and to less
        for claim in [7u32, 5, u32::MAX] {
            let mut lying = good.clone();
            let at = lying.len() - stored_frame(b"abcdef").len() - 4;
            lying[at..at + 4].copy_from_slice(&claim.to_le_bytes());
            std::fs::write(&path, &lying).unwrap();
            let a = open(&path).unwrap();
            assert!(a.read(&a.entries[0]).is_err(), "claims {claim}");
        }
        // another game's, and not an archive
        let mut other = good.clone();
        other[4] = 103;
        std::fs::write(&path, &other).unwrap();
        assert!(open(&path).unwrap_err().contains("another game"));
        std::fs::write(&path, b"Mod/Mod.bsa").unwrap();
        assert!(open(&path).is_err());
        let _ = std::fs::remove_file(&path);
    }
}
