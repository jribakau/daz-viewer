// Baseline TIFF writer (little endian, one strip): grey, RGB or RGBA, 8 or 16 bits, uncompressed,
// LZW (with or without the horizontal predictor) or Adobe deflate, the variants texture TIFFs use.

import { deflateSync } from 'node:zlib'

/** TIFF LZW (MSB first, early change), as libtiff writes it. */
function lzw(data) {
  const out = []
  let acc = 0, nbits = 0
  const emit = (code, width) => {
    acc = (acc << width) | code
    nbits += width
    while (nbits >= 8) {
      out.push((acc >>> (nbits - 8)) & 0xff)
      nbits -= 8
    }
    acc &= (1 << nbits) - 1
  }
  const CLEAR = 256, EOI = 257
  let dict = new Map(), next = 258, width = 9
  const reset = () => {
    dict = new Map()
    next = 258
    width = 9
  }
  // libtiff's encoder: one entry ahead of the decoder, so it widens at 512 where the decoder
  // widens at 511 ("early change"), and clears the table when it reaches 4094
  const grow = () => {
    next++
    if (next === 4094) {
      emit(CLEAR, width)
      reset()
    } else if (next >= 1 << width) width++
  }
  emit(CLEAR, 9)
  let w = -1
  for (const k of data) {
    if (w < 0) {
      w = k
      continue
    }
    const key = w * 256 + k
    const hit = dict.get(key)
    if (hit !== undefined) {
      w = hit
      continue
    }
    emit(w, width)
    dict.set(key, next)
    grow()
    w = k
  }
  // as libtiff: the last code counts as a table entry too, which can widen the EOI code
  if (w >= 0) {
    emit(w, width)
    grow()
  }
  emit(EOI, width)
  if (nbits) out.push((acc << (8 - nbits)) & 0xff)
  return Buffer.from(out)
}

/**
 * @param {{ width: number, height: number, channels?: 1|3|4, bits?: 8|16, compression?: 'none'|'lzw'|'deflate', predictor?: boolean, pixel: (x: number, y: number) => number[] }} o
 */
export function tiff({ width, height, channels = 3, bits = 8, compression = 'none', predictor = false, pixel }) {
  const bpc = bits / 8
  const stride = width * channels * bpc
  let data = Buffer.alloc(stride * height)
  const max = bits === 16 ? 65535 : 255
  for (let y = 0; y < height; y++)
    for (let x = 0; x < width; x++) {
      const px = pixel(x, y)
      for (let c = 0; c < channels; c++) {
        const v = Math.round(Math.min(1, Math.max(0, px[c] ?? 1)) * max)
        const o = y * stride + (x * channels + c) * bpc
        if (bits === 16) data.writeUInt16LE(v, o)
        else data[o] = v
      }
    }
  if (predictor) {
    // horizontal differencing per sample, right to left so each difference uses the original
    for (let y = 0; y < height; y++)
      for (let x = width - 1; x > 0; x--)
        for (let c = 0; c < channels; c++) {
          const o = y * stride + (x * channels + c) * bpc, p = o - channels * bpc
          if (bits === 16) data.writeUInt16LE((data.readUInt16LE(o) - data.readUInt16LE(p)) & 0xffff, o)
          else data[o] = (data[o] - data[p]) & 0xff
        }
  }
  const comp = { none: 1, lzw: 5, deflate: 8 }[compression]
  if (compression === 'lzw') data = lzw(data)
  if (compression === 'deflate') data = deflateSync(data, { level: 9 })

  // IFD entries, sorted by tag: [tag, type, values]; type 3 = SHORT, 4 = LONG
  const entries = [
    [256, 4, [width]],
    [257, 4, [height]],
    [258, 3, Array(channels).fill(bits)],
    [259, 3, [comp]],
    [262, 3, [channels === 1 ? 1 : 2]],
    [273, 4, [0]], // strip offset, patched below
    [277, 3, [channels]],
    [278, 4, [height]],
    [279, 4, [data.length]],
    [284, 3, [1]],
    ...(predictor ? [[317, 3, [2]]] : []),
    ...(channels === 4 ? [[338, 3, [2]]] : []), // unassociated alpha
  ]
  const ifdOffset = 8
  const ifdSize = 2 + entries.length * 12 + 4
  let extra = ifdOffset + ifdSize
  const extras = []
  const ifd = Buffer.alloc(ifdSize)
  ifd.writeUInt16LE(entries.length, 0)
  entries.forEach(([tag, type, values], i) => {
    const o = 2 + i * 12
    ifd.writeUInt16LE(tag, o)
    ifd.writeUInt16LE(type, o + 2)
    ifd.writeUInt32LE(values.length, o + 4)
    const size = type === 3 ? 2 : 4
    const write = (buf, off) => values.forEach((v, j) => (size === 2 ? buf.writeUInt16LE(v, off + j * 2) : buf.writeUInt32LE(v, off + j * 4)))
    if (values.length * size <= 4) write(ifd, o + 8)
    else {
      const b = Buffer.alloc(values.length * size)
      write(b, 0)
      ifd.writeUInt32LE(extra, o + 8)
      extras.push(b)
      extra += b.length
    }
  })
  const stripOffset = extra
  ifd.writeUInt32LE(stripOffset, 2 + entries.findIndex((e) => e[0] === 273) * 12 + 8)
  const header = Buffer.from([0x49, 0x49, 42, 0, ifdOffset, 0, 0, 0])
  return Buffer.concat([header, ifd, ...extras, data])
}
