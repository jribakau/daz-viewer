// OpenEXR scanline writer: half or float RGB(A), uncompressed, ZIPS (one line per block) or ZIP
// (16 lines per block), the compressions environment maps are usually saved with.

import { deflateSync } from 'node:zlib'

/** float32 -> IEEE half bits, round to nearest. */
export function toHalf(v) {
  const f = new Float32Array([v])
  const x = new Uint32Array(f.buffer)[0]
  const sign = (x >>> 16) & 0x8000
  let e = ((x >>> 23) & 0xff) - 127 + 15
  let m = x & 0x7fffff
  if (e >= 31) return sign | 0x7c00
  if (e <= 0) {
    if (e < -10) return sign
    m = (m | 0x800000) >> (1 - e)
    return sign | ((m + 0x1000) >> 13)
  }
  const h = sign | (e << 10) | (m >> 13)
  return m & 0x1000 ? h + 1 : h
}

const attr = (name, type, data) => Buffer.concat([Buffer.from(`${name}\0${type}\0`, 'latin1'), u32(data.length), data])
const u32 = (v) => {
  const b = Buffer.alloc(4)
  b.writeUInt32LE(v)
  return b
}
const i32s = (...v) => {
  const b = Buffer.alloc(v.length * 4)
  v.forEach((x, i) => b.writeInt32LE(x, i * 4))
  return b
}
const f32s = (...v) => {
  const b = Buffer.alloc(v.length * 4)
  v.forEach((x, i) => b.writeFloatLE(x, i * 4))
  return b
}

/**
 * @param {{ width: number, height: number, alpha?: boolean, type?: 'half'|'float', compression?: 'none'|'zips'|'zip', pixel: (x: number, y: number) => number[] }} o
 */
export function exr({ width, height, alpha = false, type = 'half', compression = 'zip', pixel }) {
  const names = alpha ? ['A', 'B', 'G', 'R'] : ['B', 'G', 'R'] // channels are stored sorted by name
  const pt = type === 'half' ? 1 : 2
  const size = type === 'half' ? 2 : 4
  const chlist = Buffer.concat([...names.map((n) => Buffer.concat([Buffer.from(`${n}\0`, 'latin1'), i32s(pt), Buffer.from([0, 0, 0, 0]), i32s(1, 1)])), Buffer.from([0])])
  const compCode = { none: 0, zips: 2, zip: 3 }[compression]
  const header = Buffer.concat([
    Buffer.from([0x76, 0x2f, 0x31, 0x01, 2, 0, 0, 0]),
    attr('channels', 'chlist', chlist),
    attr('compression', 'compression', Buffer.from([compCode])),
    attr('dataWindow', 'box2i', i32s(0, 0, width - 1, height - 1)),
    attr('displayWindow', 'box2i', i32s(0, 0, width - 1, height - 1)),
    attr('lineOrder', 'lineOrder', Buffer.from([0])),
    attr('pixelAspectRatio', 'float', f32s(1)),
    attr('screenWindowCenter', 'v2f', f32s(0, 0)),
    attr('screenWindowWidth', 'float', f32s(1)),
    Buffer.from([0]),
  ])
  const linesPerBlock = compression === 'zip' ? 16 : 1
  const order = alpha ? [3, 2, 1, 0] : [2, 1, 0] // R,G,B,A index for each stored channel
  const blocks = []
  for (let y0 = 0; y0 < height; y0 += linesPerBlock) {
    const lines = Math.min(linesPerBlock, height - y0)
    const raw = Buffer.alloc(lines * names.length * width * size)
    let o = 0
    for (let y = y0; y < y0 + lines; y++) {
      const row = Array.from({ length: width }, (_, x) => pixel(x, y))
      for (const c of order)
        for (let x = 0; x < width; x++) {
          const v = row[x][c] ?? 1
          if (type === 'half') raw.writeUInt16LE(toHalf(v), o)
          else raw.writeFloatLE(v, o)
          o += size
        }
    }
    let data = raw
    if (compression !== 'none') {
      // split even and odd bytes, then delta-encode, then zlib
      const t = Buffer.alloc(raw.length)
      const half = (raw.length + 1) >> 1
      for (let i = 0; i < raw.length; i++) t[(i & 1 ? half : 0) + (i >> 1)] = raw[i]
      for (let i = t.length - 1; i > 0; i--) t[i] = (t[i] - t[i - 1] + 128 + 256) & 0xff
      const z = deflateSync(t, { level: 9 })
      data = z.length < raw.length ? z : raw
    }
    blocks.push(Buffer.concat([i32s(y0), u32(data.length), data]))
  }
  const tableStart = header.length
  const table = Buffer.alloc(blocks.length * 8)
  let at = tableStart + table.length
  blocks.forEach((b, i) => {
    table.writeBigUInt64LE(BigInt(at), i * 8)
    at += b.length
  })
  return Buffer.concat([header, table, ...blocks])
}
