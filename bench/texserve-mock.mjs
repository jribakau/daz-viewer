// A stand-in for the app's texture cache server (src-tauri/src/texserve.rs + texcache.rs) with the
// same URL contract, for benchmarks outside Tauri:
//
//   GET /<token>/<rootId>/<path>?srgb=1&flip=1&max=4096[&nm=1][&mk=…][&path=1]
//
// It answers with a BC7 KTX2 chain, trimmed to `max`, of a texture whose full size is `full`
// (default 4096: what a Genesis map is) and `X-Texture-Size`, or with `&path=1` a made-up file
// path. The pixels are one colour per path, so the bytes and the transfer are real while nothing
// is decoded: normal maps are flat, roughness and bump maps grey, other maps one colour per file,
// and each mip level is tinted with a colour of its own (`tintMips`), so a screenshot shows which
// resolution each surface samples: two loads that end with the same detail give the same image.
// What makes a load slow is modelled on the real server:
//
// - workers: requests served at once; each one blocks for the whole of a cook, as texserve's do;
// - cook slots: cooks running at once (the cooker's memory-weighted slots, about the core count);
// - cook time per map on a cache miss, longer for normal maps (BC7's slow preset);
// - bandwidth: the loopback transfer (texserve.rs measures about 900 MB/s).
//
// The cache starts empty (cold) or full (warm); POST /__reset empties or fills it again. GET
// /__stats returns what was served.

import { createHash } from 'node:crypto'
import { mkdirSync, writeFileSync } from 'node:fs'
import { createServer } from 'node:http'
import { join } from 'node:path'

/** Starts the mock; resolves with its base URL (`http://127.0.0.1:<port>/<token>`) and controls. */
export async function startTexserve(opts = {}) {
  const o = {
    full: 4096,
    workers: 16,
    cookSlots: 4,
    cookMs: 600,
    cookNormalMs: 2400,
    mbPerS: 900,
    warm: false,
    tintMips: true,
    /** Each level its tint alone, for the mip view: a pixel's colour is the level it sampled. */
    pureTint: false,
    token: 'bench',
    /** Where `&path=1` writes the chains it names, for the RTX renderer to read; null: a made-up path. */
    cacheDir: null,
    ...opts,
  }
  const cooked = new Set()
  /** Built chains, so the server's own work doesn't count as transfer time. */
  const bodies = new Map()
  const written = new Set()
  const cooking = new Map()
  let slotsFree = o.cookSlots
  const slotWaiters = []
  let busyWorkers = 0
  const workerWaiters = []
  let stats = { requests: 0, bytes: 0, cooks: 0, hits: 0, firstAt: 0, lastAt: 0 }
  const t0 = Date.now()

  const take = async (free, waiters) => {
    if (free() > 0) return
    await new Promise((r) => waiters.push(r))
  }
  const sleep = (ms) => new Promise((r) => setTimeout(r, ms))

  /** The cook of one variant: once per key until reset, at most cookSlots at once. */
  const cook = async (key, normal) => {
    if (o.warm || cooked.has(key)) return false
    let p = cooking.get(key)
    if (!p) {
      p = (async () => {
        await take(() => slotsFree, slotWaiters)
        slotsFree--
        try {
          await sleep(normal ? o.cookNormalMs : o.cookMs)
          cooked.add(key)
          stats.cooks++
        } finally {
          slotsFree++
          slotWaiters.shift()?.()
        }
      })()
      cooking.set(key, p)
      p.finally(() => cooking.delete(key))
    }
    await p
    return true
  }

  const server = createServer(async (req, res) => {
    const url = new URL(req.url, 'http://x')
    if (url.pathname === '/__stats') return send(res, 200, JSON.stringify({ ...stats, sinceStartMs: Date.now() - t0 }), 'application/json')
    if (url.pathname === '/__reset') {
      const body = await new Promise((r) => {
        let b = ''
        req.on('data', (c) => (b += c))
        req.on('end', () => r(b))
      })
      const next = body ? JSON.parse(body) : {}
      Object.assign(o, next)
      cooked.clear()
      stats = { requests: 0, bytes: 0, cooks: 0, hits: 0, firstAt: 0, lastAt: 0 }
      return send(res, 200, '{}', 'application/json')
    }
    const parts = url.pathname.split('/').filter(Boolean)
    if (parts[0] !== o.token || parts.length < 3) return send(res, 403, 'forbidden')

    // a worker per request, as tiny_http's thread pool: a cook holds one for its whole length
    await take(() => o.workers - busyWorkers, workerWaiters)
    busyWorkers++
    try {
      const q = url.searchParams
      const rel = parts.slice(2).map(decodeURIComponent).join('/')
      const normal = q.get('nm') === '1' || q.get('ch') === 'ng' || q.get('ch') === 'bn'
      const key = `${rel.toLowerCase()}|${q.get('srgb')}|${q.get('nm') ?? ''}|${q.get('mk') ?? ''}|${q.get('ch') ?? ''}|${q.get('alpha') ?? ''}|${q.get('bump') ?? ''}`
      if (!(await cook(key, normal))) stats.hits++
      stats.requests++
      stats.firstAt ||= Date.now() - t0
      const max = Number(q.get('max') ?? o.full) || o.full
      const bodyKey = `${rel}|${normal}|${o.full}|${max}|${o.tintMips}|${o.pureTint}`
      let body = bodies.get(bodyKey)
      if (!body) bodies.set(bodyKey, (body = ktx2(o.full, max, colorOf(rel, normal), o.tintMips, o.pureTint)))
      // the cooked file's path, as the RTX export asks for: the chain written where the renderer reads it
      if (q.get('path') === '1') {
        if (!o.cacheDir) return send(res, 200, `/bench-cache/${encodeURIComponent(key)}.ktx2`)
        const file = join(o.cacheDir, `${createHash('sha1').update(bodyKey).digest('hex')}.ktx2`)
        if (!written.has(file)) {
          mkdirSync(o.cacheDir, { recursive: true })
          writeFileSync(file, body)
          written.add(file)
        }
        return send(res, 200, file)
      }
      // the loopback transfer
      await sleep((body.length / (o.mbPerS * 1e6)) * 1000)
      stats.bytes += body.length
      stats.lastAt = Date.now() - t0
      res.writeHead(200, {
        'Content-Type': 'image/ktx2',
        'X-Texture-Size': `${o.full}x${o.full}`,
        'Access-Control-Allow-Origin': '*',
        'Access-Control-Expose-Headers': 'X-Texture-Size',
        'Cache-Control': 'no-cache',
      })
      res.end(body)
    } finally {
      busyWorkers--
      workerWaiters.shift()?.()
    }
  })
  await new Promise((r) => server.listen(0, '127.0.0.1', r))
  const { port } = server.address()
  return {
    base: `http://127.0.0.1:${port}/${o.token}`,
    origin: `http://127.0.0.1:${port}`,
    close: () => new Promise((r) => server.close(r)),
  }
}

function send(res, status, body, type = 'text/plain') {
  res.writeHead(status, { 'Content-Type': type, 'Access-Control-Allow-Origin': '*' })
  res.end(body)
}

/**
 * What a map holds: flat for normal maps, a grey for roughness and bump maps (by the fixture's
 * `_R` / `_B` names), a colour per path for the rest, so surfaces can be told apart.
 */
function colorOf(rel, normal) {
  if (normal || /_NM\.\w+$/i.test(rel)) return [128, 128, 255]
  let h = 2166136261
  for (const c of rel) h = Math.imul(h ^ c.charCodeAt(0), 16777619)
  h >>>= 0
  if (/_[RB]\.\w+$/i.test(rel)) {
    const g = 96 + (h % 96)
    return [g, g, g]
  }
  return [h & 255, (h >>> 8) & 255, (h >>> 16) & 255]
}

/** Each mip level's tint, by its level in the full chain (0 = the full size). */
const TINTS = [
  [255, 64, 64],
  [255, 160, 32],
  [255, 255, 64],
  [64, 220, 64],
  [64, 200, 255],
  [96, 96, 255],
  [200, 96, 255],
]
const tint = (rgb, level) => {
  const t = TINTS[Math.min(level, TINTS.length - 1)]
  return rgb.map((c, i) => Math.round((c + t[i]) / 2))
}

/** One BC7 mode-6 block of a solid colour (7-bit endpoints and p-bit: the colour exactly). */
function block([r, g, b]) {
  const bits = []
  const put = (v, n) => {
    for (let i = 0; i < n; i++) bits.push((v >> i) & 1)
  }
  put(1 << 6, 7)
  for (const c of [r, g, b, 255]) {
    put(c >> 1, 7)
    put(c >> 1, 7)
  }
  put(1, 1)
  put(1, 1)
  while (bits.length < 128) bits.push(0)
  const out = new Uint8Array(16)
  bits.forEach((v, i) => (out[i >> 3] |= v << (i & 7)))
  return out
}

/**
 * A KTX2 (BC7, no supercompression) of a `full`-px square texture's mip chain from the first
 * level no larger than `max`, as texcache trims it (base levels in whole 4x4 blocks).
 */
function ktx2(full, max, rgb, tintMips, pureTint) {
  const levels = []
  for (let s = full; s >= 1; s >>= 1) levels.push(s)
  let k = 0
  while (levels[k] > max && k + 1 < levels.length && levels[k + 1] % 4 === 0) k++
  const chain = levels.slice(k)
  const sizes = chain.map((s) => Math.ceil(s / 4) ** 2 * 16)
  const head = 80 + chain.length * 24
  const buf = Buffer.alloc(head + sizes.reduce((a, b) => a + b, 0))
  buf.set([0xab, 0x4b, 0x54, 0x58, 0x20, 0x32, 0x30, 0xbb, 0x0d, 0x0a, 0x1a, 0x0a])
  buf.writeUInt32LE(145, 12) // VK_FORMAT_BC7_UNORM_BLOCK
  buf.writeUInt32LE(chain[0], 20)
  buf.writeUInt32LE(chain[0], 24)
  buf.writeUInt32LE(chain.length, 40)
  buf.writeUInt32LE(0, 44)
  // normal maps stay flat: a tint would bend the normals rather than mark the level
  const flat = rgb[0] === 128 && rgb[1] === 128 && rgb[2] === 255
  let at = head
  chain.forEach((_, i) => {
    const level = TINTS[Math.min(k + i, TINTS.length - 1)]
    const one = Buffer.from(block(pureTint && !flat ? level : tintMips && !flat ? tint(rgb, k + i) : rgb))
    buf.writeBigUInt64LE(BigInt(at), 80 + i * 24)
    buf.writeBigUInt64LE(BigInt(sizes[i]), 88 + i * 24)
    buf.writeBigUInt64LE(BigInt(sizes[i]), 96 + i * 24)
    buf.fill(one, at, at + sizes[i])
    at += sizes[i]
  })
  return buf
}
