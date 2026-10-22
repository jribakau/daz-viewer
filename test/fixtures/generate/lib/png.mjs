// PNG writer: grey, grey + alpha, RGB and RGBA at 8 or 16 bits per channel, deflated with zlib.
// Output is deterministic, so regenerating a fixture leaves an unchanged file untouched.

import { deflateSync } from 'node:zlib'

const CRC_TABLE = Array.from({ length: 256 }, (_, n) => {
  let c = n
  for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1
  return c >>> 0
})

export function crc32(buf, crc = 0) {
  let c = ~crc >>> 0
  for (const b of buf) c = CRC_TABLE[(c ^ b) & 0xff] ^ (c >>> 8)
  return ~c >>> 0
}

function chunk(type, data) {
  const len = Buffer.alloc(4)
  len.writeUInt32BE(data.length)
  const td = Buffer.concat([Buffer.from(type, 'latin1'), data])
  const c = Buffer.alloc(4)
  c.writeUInt32BE(crc32(td))
  return Buffer.concat([len, td, c])
}

const COLOR_TYPE = { 1: 0, 2: 4, 3: 2, 4: 6 }

/**
 * `pixel(x, y)` returns `channels` values in 0..1. `text` adds tEXt chunks (key -> value).
 * @param {{ width: number, height: number, channels?: 1|2|3|4, bits?: 8|16, pixel: (x: number, y: number) => number[], text?: Record<string,string> }} o
 */
export function png({ width, height, channels = 3, bits = 8, pixel, text = {} }) {
  const bpc = bits / 8
  const stride = width * channels * bpc
  const raw = Buffer.alloc((stride + 1) * height)
  const max = bits === 16 ? 65535 : 255
  for (let y = 0; y < height; y++) {
    const row = y * (stride + 1)
    raw[row] = 0
    for (let x = 0; x < width; x++) {
      const px = pixel(x, y)
      for (let c = 0; c < channels; c++) {
        const v = Math.round(Math.min(1, Math.max(0, px[c] ?? 1)) * max)
        const o = row + 1 + (x * channels + c) * bpc
        if (bits === 16) raw.writeUInt16BE(v, o)
        else raw[o] = v
      }
    }
  }
  const ihdr = Buffer.alloc(13)
  ihdr.writeUInt32BE(width, 0)
  ihdr.writeUInt32BE(height, 4)
  ihdr[8] = bits
  ihdr[9] = COLOR_TYPE[channels]
  const texts = Object.entries(text).map(([k, v]) => chunk('tEXt', Buffer.from(`${k}\0${v}`, 'latin1')))
  return Buffer.concat([
    Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]),
    chunk('IHDR', ihdr),
    ...texts,
    chunk('IDAT', deflateSync(raw, { level: 9 })),
    chunk('IEND', Buffer.alloc(0)),
  ])
}
