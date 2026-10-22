// Radiance .hdr writer (RGBE, new-style run-length encoded scanlines), as Poly Haven and DAZ ship.

function rgbe([r, g, b]) {
  const m = Math.max(r, g, b)
  if (m < 1e-32) return [0, 0, 0, 0]
  const e = Math.ceil(Math.log2(m) + 1e-9)
  const s = 256 / 2 ** e
  return [Math.min(255, Math.floor(r * s)), Math.min(255, Math.floor(g * s)), Math.min(255, Math.floor(b * s)), e + 128]
}

/** Run-length encodes one channel of a scanline: runs of 3+ equal bytes, literals otherwise. */
function rle(bytes) {
  const out = []
  let i = 0
  while (i < bytes.length) {
    let run = 1
    while (i + run < bytes.length && run < 127 && bytes[i + run] === bytes[i]) run++
    if (run >= 3) {
      out.push(128 + run, bytes[i])
      i += run
      continue
    }
    let lit = 0
    while (i + lit < bytes.length && lit < 128) {
      if (i + lit + 2 < bytes.length && bytes[i + lit] === bytes[i + lit + 1] && bytes[i + lit] === bytes[i + lit + 2]) break
      lit++
    }
    out.push(lit, ...bytes.slice(i, i + lit))
    i += lit
  }
  return out
}

/** `pixel(x, y)` returns linear RGB radiance (any positive value). */
export function hdr({ width, height, pixel, comment = 'fixture' }) {
  const head = Buffer.from(`#?RADIANCE\n# ${comment}\nFORMAT=32-bit_rle_rgbe\nEXPOSURE=1.0\n\n-Y ${height} +X ${width}\n`, 'latin1')
  const body = []
  for (let y = 0; y < height; y++) {
    const px = Array.from({ length: width }, (_, x) => rgbe(pixel(x, y)))
    body.push(2, 2, width >> 8, width & 0xff)
    for (let c = 0; c < 4; c++) body.push(...rle(px.map((p) => p[c])))
  }
  return Buffer.concat([head, Buffer.from(body)])
}
