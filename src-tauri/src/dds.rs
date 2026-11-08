//! DirectDraw Surface images (`.dds`), as game assets ship them (Skyrim's outfits): the first mip of
//! a 2D texture in BC1, BC2, BC3, BC4, BC5 or BC7, or uncompressed at 8, 24 or 32 bits a texel,
//! decoded to RGBA8 for the cooker, which compresses it again for the renderer. A BC5 map is taken
//! for a normal map, as it nearly always is: its blue is rebuilt from red and green. Cube maps,
//! arrays, volumes and HDR formats (BC6H, floats) are refused with the reason.

use std::fs;
use std::path::Path;

/// "DDS " and the 124-byte header after it.
const HEADER: usize = 128;
/// The DX10 extension header that follows when the FourCC is "DX10".
const DX10_HEADER: usize = 20;

const DDPF_ALPHAPIXELS: u32 = 0x1;
const DDPF_FOURCC: u32 = 0x4;
const DDPF_RGB: u32 = 0x40;
const DDPF_LUMINANCE: u32 = 0x20000;
const DDSCAPS2_CUBEMAP: u32 = 0x200;
const DDSCAPS2_VOLUME: u32 = 0x20_0000;

/// Whether `path` names a DDS file, by its extension.
pub fn is_dds(path: &Path) -> bool {
    path.extension().is_some_and(|e| e.eq_ignore_ascii_case("dds"))
}

#[derive(Clone, Copy, Debug, PartialEq)]
enum Format {
    Bc1,
    Bc2,
    Bc3,
    Bc4,
    Bc5,
    Bc7,
    /// Uncompressed: bytes a texel, then the red, green, blue and alpha masks (0: none).
    Plain { bytes: usize, masks: [u32; 4], luminance: bool },
}

impl Format {
    fn block_bytes(self) -> Option<usize> {
        match self {
            Format::Bc1 | Format::Bc4 => Some(8),
            Format::Bc2 | Format::Bc3 | Format::Bc5 | Format::Bc7 => Some(16),
            Format::Plain { .. } => None,
        }
    }
}

struct Header {
    width: u32,
    height: u32,
    format: Format,
    /// where the first mip's texels start
    data: usize,
}

fn u32_at(b: &[u8], at: usize) -> u32 {
    u32::from_le_bytes([b[at], b[at + 1], b[at + 2], b[at + 3]])
}

fn header(b: &[u8]) -> Result<Header, String> {
    if b.len() < HEADER || &b[..4] != b"DDS " || u32_at(b, 4) != 124 {
        return Err("not a DDS image".into());
    }
    let height = u32_at(b, 12);
    let width = u32_at(b, 16);
    if width == 0 || height == 0 || width > 32768 || height > 32768 {
        return Err(format!("a DDS image of {width} x {height} texels"));
    }
    let caps2 = u32_at(b, 112);
    if caps2 & DDSCAPS2_CUBEMAP != 0 {
        return Err("a DDS cube map, not a flat texture".into());
    }
    if caps2 & DDSCAPS2_VOLUME != 0 {
        return Err("a DDS volume texture, not a flat one".into());
    }
    // the pixel format, at 76
    let pf_flags = u32_at(b, 80);
    let four_cc = &b[84..88];
    let bit_count = u32_at(b, 88);
    let masks = [u32_at(b, 92), u32_at(b, 96), u32_at(b, 100), u32_at(b, 104)];
    if pf_flags & DDPF_FOURCC != 0 {
        let format = match four_cc {
            b"DXT1" => Format::Bc1,
            b"DXT2" | b"DXT3" => Format::Bc2,
            b"DXT4" | b"DXT5" => Format::Bc3,
            b"ATI1" | b"BC4U" => Format::Bc4,
            b"ATI2" | b"BC5U" => Format::Bc5,
            b"DX10" => return dx10(b, width, height),
            other => return Err(format!("a DDS image in {}, which isn't read", String::from_utf8_lossy(other).trim_end_matches('\0'))),
        };
        return Ok(Header { width, height, format, data: HEADER });
    }
    let bytes = (bit_count / 8) as usize;
    if pf_flags & (DDPF_RGB | DDPF_LUMINANCE) != 0 && matches!(bytes, 1..=4) && bit_count % 8 == 0 {
        let alpha = if pf_flags & DDPF_ALPHAPIXELS != 0 { masks[3] } else { 0 };
        let format = Format::Plain { bytes, masks: [masks[0], masks[1], masks[2], alpha], luminance: pf_flags & DDPF_LUMINANCE != 0 };
        return Ok(Header { width, height, format, data: HEADER });
    }
    Err(format!("a DDS image of {bit_count} bits a texel with format flags {pf_flags:#x}, which isn't read"))
}

fn dx10(b: &[u8], width: u32, height: u32) -> Result<Header, String> {
    if b.len() < HEADER + DX10_HEADER {
        return Err("a DDS image cut short in its DX10 header".into());
    }
    let dxgi = u32_at(b, HEADER);
    let dimension = u32_at(b, HEADER + 4);
    let array = u32_at(b, HEADER + 12);
    // D3D10_RESOURCE_DIMENSION_TEXTURE2D
    if dimension != 3 {
        return Err("a DDS image that isn't a 2D texture".into());
    }
    if array > 1 || u32_at(b, HEADER + 8) & 0x4 != 0 {
        return Err("a DDS texture array or cube map, not a flat texture".into());
    }
    const RGBA: [u32; 4] = [0xFF, 0xFF00, 0xFF_0000, 0xFF00_0000];
    const BGRA: [u32; 4] = [0xFF_0000, 0xFF00, 0xFF, 0xFF00_0000];
    const BGRX: [u32; 4] = [0xFF_0000, 0xFF00, 0xFF, 0];
    let format = match dxgi {
        70..=72 => Format::Bc1,
        73..=75 => Format::Bc2,
        76..=78 => Format::Bc3,
        79..=81 => Format::Bc4,
        82..=84 => Format::Bc5,
        97..=99 => Format::Bc7,
        27..=29 => Format::Plain { bytes: 4, masks: RGBA, luminance: false },
        87 | 90 | 91 => Format::Plain { bytes: 4, masks: BGRA, luminance: false },
        88 | 92 | 93 => Format::Plain { bytes: 4, masks: BGRX, luminance: false },
        61 | 65 => Format::Plain { bytes: 1, masks: [0xFF, 0, 0, 0], luminance: true },
        94..=96 => return Err("a DDS image in BC6H (HDR), which isn't read".into()),
        other => return Err(format!("a DDS image in DXGI format {other}, which isn't read")),
    };
    Ok(Header { width, height, format, data: HEADER + DX10_HEADER })
}

/// A DDS file's size in texels, from its header.
pub fn dimensions(path: &Path) -> Option<(u32, u32)> {
    use std::io::Read;
    let mut head = [0u8; HEADER + DX10_HEADER];
    let mut file = fs::File::open(path).ok()?;
    let n = file.read(&mut head).ok()?;
    header(&head[..n]).ok().map(|h| (h.width, h.height))
}

/// A DDS file's first mip as RGBA8.
pub fn decode_file(path: &Path) -> Result<image::RgbaImage, String> {
    let bytes = fs::read(path).map_err(|e| format!("{}: {e}", path.display()))?;
    decode(&bytes).map_err(|e| format!("{}: {e}", path.display()))
}

/// A DDS image's first mip as RGBA8.
pub fn decode(b: &[u8]) -> Result<image::RgbaImage, String> {
    let h = header(b)?;
    let (w, ht) = (h.width as usize, h.height as usize);
    let mut out = image::RgbaImage::new(h.width, h.height);
    match h.format.block_bytes() {
        Some(block) => {
            let need = w.div_ceil(4) * ht.div_ceil(4) * block;
            let data = b.get(h.data..h.data + need).ok_or("a DDS image cut short in its texels")?;
            let mut px = vec![0u32; w * ht];
            let decoded = match h.format {
                // with BC1's one-bit alpha: a cutout's holes stay holes
                Format::Bc1 => texture2ddecoder::decode_bc1a(data, w, ht, &mut px),
                Format::Bc2 => texture2ddecoder::decode_bc2(data, w, ht, &mut px),
                Format::Bc3 => texture2ddecoder::decode_bc3(data, w, ht, &mut px),
                Format::Bc4 => texture2ddecoder::decode_bc4(data, w, ht, &mut px),
                Format::Bc5 => texture2ddecoder::decode_bc5(data, w, ht, &mut px),
                Format::Bc7 => texture2ddecoder::decode_bc7(data, w, ht, &mut px),
                Format::Plain { .. } => unreachable!(),
            };
            decoded.map_err(|e| format!("its blocks don't decode: {e}"))?;
            // the decoder packs a texel as 0xAARRGGBB
            for (dst, &p) in out.pixels_mut().zip(px.iter()) {
                dst.0 = [(p >> 16) as u8, (p >> 8) as u8, p as u8, (p >> 24) as u8];
            }
            match h.format {
                Format::Bc4 => out.pixels_mut().for_each(|p| p.0 = [p.0[0], p.0[0], p.0[0], 255]),
                Format::Bc5 => out.pixels_mut().for_each(|p| p.0 = rebuilt_normal(p.0[0], p.0[1])),
                _ => {}
            }
        }
        None => {
            let Format::Plain { bytes, masks, luminance } = h.format else { unreachable!() };
            let pitch = w * bytes;
            let data = b.get(h.data..h.data + pitch * ht).ok_or("a DDS image cut short in its texels")?;
            let channel = |texel: u32, mask: u32| -> Option<u8> {
                if mask == 0 {
                    return None;
                }
                let shift = mask.trailing_zeros();
                let max = mask >> shift;
                Some((((texel & mask) >> shift) as u64 * 255 / max.max(1) as u64) as u8)
            };
            for (i, dst) in out.pixels_mut().enumerate() {
                let at = i * bytes;
                let mut texel = 0u32;
                for k in 0..bytes {
                    texel |= (data[at + k] as u32) << (8 * k);
                }
                let r = channel(texel, masks[0]).unwrap_or(0);
                dst.0 = if luminance {
                    [r, r, r, channel(texel, masks[3]).unwrap_or(255)]
                } else {
                    [r, channel(texel, masks[1]).unwrap_or(0), channel(texel, masks[2]).unwrap_or(0), channel(texel, masks[3]).unwrap_or(255)]
                };
            }
        }
    }
    Ok(out)
}

/// A two-channel normal's texel with its blue (z) rebuilt, opaque.
fn rebuilt_normal(r: u8, g: u8) -> [u8; 4] {
    let x = r as f32 / 255.0 * 2.0 - 1.0;
    let y = g as f32 / 255.0 * 2.0 - 1.0;
    let z = (1.0 - x * x - y * y).max(0.0).sqrt();
    [r, g, ((z * 0.5 + 0.5) * 255.0).round() as u8, 255]
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A DDS header for `w` x `h` with the given pixel format (flags, FourCC, bits, masks) and caps2.
    fn head(w: u32, h: u32, pf_flags: u32, four_cc: &[u8; 4], bits: u32, masks: [u32; 4], caps2: u32) -> Vec<u8> {
        let mut b = vec![0u8; HEADER];
        b[..4].copy_from_slice(b"DDS ");
        b[4..8].copy_from_slice(&124u32.to_le_bytes());
        b[12..16].copy_from_slice(&h.to_le_bytes());
        b[16..20].copy_from_slice(&w.to_le_bytes());
        b[76..80].copy_from_slice(&32u32.to_le_bytes());
        b[80..84].copy_from_slice(&pf_flags.to_le_bytes());
        b[84..88].copy_from_slice(four_cc);
        b[88..92].copy_from_slice(&bits.to_le_bytes());
        for (k, m) in masks.iter().enumerate() {
            b[92 + 4 * k..96 + 4 * k].copy_from_slice(&m.to_le_bytes());
        }
        b[112..116].copy_from_slice(&caps2.to_le_bytes());
        b
    }

    #[test]
    fn reads_uncompressed_bgra() {
        let mut b = head(2, 1, DDPF_RGB | DDPF_ALPHAPIXELS, b"\0\0\0\0", 32, [0xFF_0000, 0xFF00, 0xFF, 0xFF00_0000], 0);
        // B, G, R, A per texel
        b.extend_from_slice(&[10, 20, 30, 40, 50, 60, 70, 80]);
        let img = decode(&b).unwrap();
        assert_eq!(img.dimensions(), (2, 1));
        assert_eq!(img.get_pixel(0, 0).0, [30, 20, 10, 40]);
        assert_eq!(img.get_pixel(1, 0).0, [70, 60, 50, 80]);
    }

    #[test]
    fn reads_bc1_with_its_cutout() {
        // one block: colour 0 black, colour 1 white, c0 <= c1 is the punch-through mode, so index 3 is
        // transparent; every texel takes index 3 except the first, which takes colour 1
        let mut b = head(4, 4, DDPF_FOURCC, b"DXT1", 0, [0; 4], 0);
        b.extend_from_slice(&0x0000u16.to_le_bytes());
        b.extend_from_slice(&0xFFFFu16.to_le_bytes());
        b.extend_from_slice(&[0xFD, 0xFF, 0xFF, 0xFF]);
        let img = decode(&b).unwrap();
        assert_eq!(img.get_pixel(0, 0).0, [255, 255, 255, 255]);
        assert_eq!(img.get_pixel(1, 0).0[3], 0);
    }

    #[test]
    fn rebuilds_a_bc5_normals_blue() {
        // red and green both at their middle: a normal straight out
        let mut b = head(4, 4, DDPF_FOURCC, b"ATI2", 0, [0; 4], 0);
        for _ in 0..2 {
            // endpoints 128 and 128, every index 0
            b.extend_from_slice(&[128, 128, 0, 0, 0, 0, 0, 0]);
        }
        let img = decode(&b).unwrap();
        let p = img.get_pixel(2, 2).0;
        assert_eq!((p[0], p[1]), (128, 128));
        assert!(p[2] >= 254, "blue {}", p[2]);
    }

    #[test]
    fn refuses_cube_maps_and_short_files() {
        let cube = head(4, 4, DDPF_FOURCC, b"DXT5", 0, [0; 4], DDSCAPS2_CUBEMAP);
        assert!(decode(&cube).unwrap_err().contains("cube map"));
        let short = head(8, 8, DDPF_FOURCC, b"DXT5", 0, [0; 4], 0);
        assert!(decode(&short).unwrap_err().contains("cut short"));
        assert!(decode(b"not an image at all").is_err());
    }

    #[test]
    fn reads_the_dx10_header() {
        let mut b = head(4, 4, DDPF_FOURCC, b"DX10", 0, [0; 4], 0);
        let mut dx10 = vec![0u8; DX10_HEADER];
        dx10[..4].copy_from_slice(&98u32.to_le_bytes()); // BC7_UNORM
        dx10[4..8].copy_from_slice(&3u32.to_le_bytes());
        dx10[12..16].copy_from_slice(&1u32.to_le_bytes());
        b.extend_from_slice(&dx10);
        // mode 6 block, every bit else zero: decodes to something, which is all this checks
        let mut block = [0u8; 16];
        block[0] = 0x40;
        b.extend_from_slice(&block);
        let img = decode(&b).unwrap();
        assert_eq!(img.dimensions(), (4, 4));
    }

    /// The share of a normal map's curl under each green convention, for telling a DirectX map from an
    /// OpenGL one by eye on a real file: FV_DDS=<file> cargo test --lib dds::tests::curl -- --ignored --nocapture
    #[test]
    #[ignore]
    fn curl() {
        let src = std::env::var("FV_DDS").expect("FV_DDS");
        let img = decode_file(Path::new(&src)).unwrap();
        let (w, h) = img.dimensions();
        let slope = |x: u32, y: u32, flip: bool| -> (f64, f64) {
            let p = img.get_pixel(x, y).0;
            let nx = p[0] as f64 / 127.5 - 1.0;
            let mut ny = p[1] as f64 / 127.5 - 1.0;
            if flip {
                ny = -ny;
            }
            let nz = (p[2] as f64 / 127.5 - 1.0).max(0.05);
            // heights' gradient along +x and +y (image rows run down, y up is -row)
            (-nx / nz, -ny / nz)
        };
        for flip in [false, true] {
            let (mut curl, mut grad) = (0.0, 0.0);
            for y in 1..h - 1 {
                for x in 1..w - 1 {
                    let (_, gy_r) = slope(x + 1, y, flip);
                    let (_, gy_l) = slope(x - 1, y, flip);
                    let (gx_u, _) = slope(x, y - 1, flip);
                    let (gx_d, _) = slope(x, y + 1, flip);
                    // d(gy)/dx - d(gx)/dy with y up: rows run down, so d/dy = -(d/drow)
                    let c = (gy_r - gy_l) - (-(gx_d - gx_u));
                    curl += c.abs();
                    grad += (gy_r - gy_l).abs() + (gx_d - gx_u).abs();
                }
            }
            println!("green {}: curl / gradient {:.4}", if flip { "flipped (DirectX read as OpenGL)" } else { "as stored" }, curl / grad.max(1e-9));
        }
    }
}
