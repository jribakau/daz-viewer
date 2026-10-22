// Headless check that a full RTX reload adopts file-backed images and misses one whose mtime changed.
// Not part of the timed bench: it rewrites a cooked file's mtime, and restores it before exiting.
//
//   node bench/rtx-image-reuse.mjs --exe <vk_gltf_renderer> --dir <folder with base.glb>
//   node bench/rtx-image-reuse.mjs --vvl          # pass --vvl 1 and fail on validation errors
//
// The renderer log line is `reused N of M image(s), <bytes> image bytes` on stdout.

import { spawn } from 'node:child_process'
import { existsSync, mkdtempSync, readFileSync, rmSync, statSync, utimesSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { dirname, join, resolve } from 'node:path'
import { fileURLToPath } from 'node:url'
import { crc32, deflateSync } from 'node:zlib'
import { Mcp } from './rtx.mjs'

const repo = resolve(dirname(fileURLToPath(import.meta.url)), '..')
const args = process.argv.slice(2)
const opt = (name) => {
  const i = args.indexOf(`--${name}`)
  return i < 0 ? undefined : args[i + 1]
}

const sleep = (ms) => new Promise((r) => setTimeout(r, ms))

/** glTF JSON from a .glb or a .gltf. */
function readGltf(file) {
  const buf = readFileSync(file)
  if (file.endsWith('.gltf')) return JSON.parse(buf.toString('utf8'))
  if (buf.readUInt32LE(0) !== 0x46546c67) throw new Error(`${file} is not a glb`)
  const len = buf.readUInt32LE(12)
  return JSON.parse(buf.subarray(20, 20 + len).toString('utf8'))
}

/** The image index a texture samples, matching tinygltf::utils::getTextureImageIndex. */
function textureImageIndex(texture) {
  let source = texture.source
  const ext = texture.extensions ?? {}
  for (const name of ['EXT_texture_webp', 'MSFT_texture_dds', 'KHR_texture_basisu']) {
    if (ext[name] && ext[name].source != null) source = ext[name].source
  }
  return source
}

/** Absolute paths of the files the scene's used images name, and how many name `target`. */
function fileImages(gltf, sceneFile) {
  const used = new Set()
  for (const texture of gltf.textures ?? []) {
    const index = textureImageIndex(texture)
    if (typeof index === 'number' && index >= 0) used.add(index)
  }
  const base = dirname(sceneFile)
  const paths = []
  for (const index of used) {
    const image = gltf.images?.[index]
    if (!image?.uri || image.uri.startsWith('data:') || image.bufferView != null) continue
    const decoded = decodeURI(image.uri)
    paths.push(resolve(base, decoded))
  }
  return paths
}

function sameFile(a, b) {
  if (process.platform === 'win32') return resolve(a).toLowerCase() === resolve(b).toLowerCase()
  return resolve(a) === resolve(b)
}

/** A triangle and no images, so the reload has nothing to adopt and the pool is released. */
function writeImageless(dir) {
  const bin = Buffer.from(new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0]).buffer)
  const gltf = {
    asset: { version: '2.0' },
    scene: 0,
    scenes: [{ nodes: [0] }],
    nodes: [{ mesh: 0 }],
    meshes: [{ primitives: [{ attributes: { POSITION: 0 } }] }],
    accessors: [{ bufferView: 0, componentType: 5126, count: 3, type: 'VEC3', min: [0, 0, 0], max: [1, 1, 0] }],
    bufferViews: [{ buffer: 0, byteLength: 36 }],
    buffers: [{ byteLength: 36, uri: `data:application/octet-stream;base64,${bin.toString('base64')}` }],
  }
  const file = join(dir, 'imageless.gltf')
  writeFileSync(file, JSON.stringify(gltf))
  return file
}

function defaultExe() {
  const named = process.env.FIGURE_VIEWER_RTX
  if (named) return named
  const built = join(repo, 'native/vk_gltf_renderer/_bin/Release/vk_gltf_renderer.exe')
  if (existsSync(built)) return built
  const sibling = resolve(repo, '../vk_gltf_renderer/_bin/Release/vk_gltf_renderer')
  return process.platform === 'win32' && existsSync(`${sibling}.exe`) ? `${sibling}.exe` : sibling
}

function defaultDir() {
  return join(repo, 'bench/.out/rtx')
}

/** An 8×8 RGBA PNG. Solid colour, so the bytes are only there for the renderer to decode. */
function png8(rgb) {
  const width = 8
  const height = 8
  const raw = Buffer.alloc(height * (1 + width * 4))
  for (let y = 0; y < height; y++) {
    const row = y * (1 + width * 4)
    for (let x = 0; x < width; x++) {
      const i = row + 1 + x * 4
      raw[i] = rgb[0]
      raw[i + 1] = rgb[1]
      raw[i + 2] = rgb[2]
      raw[i + 3] = 255
    }
  }
  const ihdr = Buffer.alloc(13)
  ihdr.writeUInt32BE(width, 0)
  ihdr.writeUInt32BE(height, 4)
  ihdr[8] = 8
  ihdr[9] = 6
  const chunk = (type, data) => {
    const body = Buffer.concat([Buffer.from(type), data])
    const out = Buffer.alloc(12 + data.length)
    out.writeUInt32BE(data.length, 0)
    body.copy(out, 4)
    out.writeUInt32BE(crc32(body) >>> 0, 8 + data.length)
    return out
  }
  return Buffer.concat([
    Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]),
    chunk('IHDR', ihdr),
    chunk('IDAT', deflateSync(raw)),
    chunk('IEND', Buffer.alloc(0)),
  ])
}

/** A GLB whose images are files on disk, for when the page bench has not exported base.glb. */
function synthesizeScene(dir) {
  const writeMap = (name, rgb) => {
    const file = join(dir, name)
    writeFileSync(file, png8(rgb))
    return file.replaceAll('\\', '/')
  }
  const a = writeMap('map-a.png', [255, 0, 0])
  const b = writeMap('map-b.png', [0, 255, 0])
  const bin = Buffer.from(new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0]).buffer)
  const json = {
    asset: { version: '2.0' },
    scene: 0,
    scenes: [{ nodes: [0] }],
    nodes: [{ mesh: 0 }],
    meshes: [{ primitives: [{ attributes: { POSITION: 0 }, material: 0 }] }],
    materials: [{ pbrMetallicRoughness: { baseColorTexture: { index: 0 }, metallicRoughnessTexture: { index: 1 } } }],
    textures: [{ source: 0 }, { source: 1 }],
    images: [{ uri: a, mimeType: 'image/png' }, { uri: b, mimeType: 'image/png' }],
    accessors: [{ bufferView: 0, componentType: 5126, count: 3, type: 'VEC3', min: [0, 0, 0], max: [1, 1, 0] }],
    bufferViews: [{ buffer: 0, byteLength: 36 }],
    buffers: [{ byteLength: 36 }],
  }
  const jsonBuf = Buffer.concat([Buffer.from(JSON.stringify(json)), Buffer.alloc((4 - (JSON.stringify(json).length % 4)) % 4, 0x20)])
  const binBuf = Buffer.concat([bin, Buffer.alloc((4 - (bin.length % 4)) % 4, 0)])
  const total = 12 + 8 + jsonBuf.length + 8 + binBuf.length
  const header = Buffer.alloc(12)
  header.writeUInt32LE(0x46546c67, 0)
  header.writeUInt32LE(2, 4)
  header.writeUInt32LE(total, 8)
  const jh = Buffer.alloc(8)
  jh.writeUInt32LE(jsonBuf.length, 0)
  jh.writeUInt32LE(0x4e4f534a, 4)
  const bh = Buffer.alloc(8)
  bh.writeUInt32LE(binBuf.length, 0)
  bh.writeUInt32LE(0x004e4942, 4)
  writeFileSync(join(dir, 'base.glb'), Buffer.concat([header, jh, jsonBuf, bh, binBuf]))
}

async function main() {
  const exe = resolve(opt('exe') ?? defaultExe())
  const port = Number(opt('port') ?? 7861)
  const vvl = args.includes('--vvl')
  if (!existsSync(exe)) throw new Error(`no RTX renderer at ${exe}`)

  // The synthetic scene lives in the temp dir this run already creates. Writing it under
  // bench/.out/rtx would leave a fake base.glb where the page bench looks for its export.
  const tmp = mkdtempSync(join(tmpdir(), 'rtx-reuse-'))
  // a failure before the renderer starts still removes the temp dir
  const bail = (message) => {
    rmSync(tmp, { recursive: true, force: true })
    throw new Error(message)
  }
  const requested = opt('dir')
  const exported = join(resolve(requested ?? defaultDir()), 'base.glb')
  let scene = exported
  if (!existsSync(exported)) {
    if (requested) bail(`no ${exported}`)
    synthesizeScene(tmp)
    scene = join(tmp, 'base.glb')
    console.log(`no exported base.glb; wrote a two-image scene in ${tmp}`)
  }

  const paths = fileImages(readGltf(scene), scene)
  if (paths.length === 0) bail(`${scene} has no file-backed images`)
  const target = paths.find((p) => existsSync(p))
  if (!target) bail(`none of the scene's image files exist (first: ${paths[0]})`)
  const touchedCount = paths.filter((p) => sameFile(p, target)).length
  const stamp = statSync(target)

  const procArgs = ['--headless', '--frames', '0', '--mcp', '--mcpPort', String(port), '--size', '64', '64', '--scenefile', scene]
  if (vvl) procArgs.push('--vvl', '1')
  // cwd is the executable's folder, not the scene. The scene path is absolute, and using the temp
  // scene folder as cwd leaves Windows holding that folder after exit.
  const proc = spawn(exe, procArgs, { cwd: dirname(exe), stdio: ['ignore', 'pipe', 'pipe'] })
  let stdout = ''
  let stderr = ''
  const reuse = []
  // A line can arrive in two chunks, so rescan the whole buffer. A fresh regex avoids lastIndex.
  const harvest = () => {
    const found = []
    for (const match of stdout.matchAll(/reused (\d+) of (\d+) image\(s\), (\d+) image bytes/g)) {
      found.push({ n: Number(match[1]), m: Number(match[2]), bytes: Number(match[3]) })
    }
    reuse.splice(0, reuse.length, ...found)
  }
  proc.stdout.on('data', (d) => {
    stdout += d.toString()
    harvest()
  })
  proc.stderr.on('data', (d) => {
    stderr += d.toString()
  })
  const exited = new Promise((r) => proc.on('exit', (code) => r(code)))
  const mcp = new Mcp(port)
  let failed = null
  try {
    const started = Date.now()
    for (;;) {
      if (proc.exitCode !== null) throw new Error(`the renderer exited (${proc.exitCode}):\n${stderr.slice(-2000)}`)
      try {
        if (!mcp.session) await mcp.connect()
        JSON.parse(await mcp.call('vk_gltf_scene_info'))
        break
      } catch {
        mcp.session = null
        await sleep(250)
      }
      if (Date.now() - started > 300_000) throw new Error('the renderer did not start within 5 minutes')
    }
    const reload = async (file) => {
      const before = reuse.length
      await mcp.set({ scenefile: file })
      const deadline = Date.now() + 180_000
      while (reuse.length <= before) {
        if (proc.exitCode !== null) throw new Error(`the renderer exited during load:\n${stderr.slice(-2000)}`)
        if (Date.now() > deadline) throw new Error(`no reuse line after loading ${file}\n${stdout.slice(-2000)}`)
        await sleep(50)
      }
      return reuse.at(-1)
    }

    // The process start loads base.glb with an empty pool (reused 0). The next load is the one that adopts.
    const adopted = await reload(scene)
    if (adopted.n < touchedCount) throw new Error(`expected at least ${touchedCount} reused image(s) before the touch, got ${adopted.n} of ${adopted.m}`)
    console.log(`adopted ${adopted.n} of ${adopted.m}, ${adopted.bytes} image bytes`)

    const bumped = new Date(stamp.mtimeMs + 1000)
    utimesSync(target, bumped, bumped)
    const missed = await reload(scene)
    if (missed.n !== adopted.n - touchedCount) {
      throw new Error(`touching ${target} should drop reuse by ${touchedCount} (${adopted.n} -> ${adopted.n - touchedCount}), got ${missed.n} of ${missed.m}`)
    }
    console.log(`after touch, reused ${missed.n} of ${missed.m}`)

    const empty = writeImageless(tmp)
    const drained = await reload(empty)
    if (!(drained.bytes < adopted.bytes)) {
      throw new Error(`image-less scene should release the pool (${adopted.bytes} image bytes -> ${drained.bytes})`)
    }
    console.log(`image-less scene: reused ${drained.n} of ${drained.m}, ${drained.bytes} image bytes`)
  } catch (err) {
    failed = err
  } finally {
    try {
      utimesSync(target, stamp.atime, stamp.mtime)
    } catch {
      /* the check already failed or the file is gone */
    }
    try {
      await mcp.call('nvpro_shutdown')
    } catch {
      /* gone already */
    }
    await Promise.race([exited, sleep(8000)])
    if (proc.exitCode === null) proc.kill('SIGKILL')
    // The renderer was started with this directory as its cwd. Windows keeps that lock for a
    // moment after the process exits, so the first delete can be EPERM.
    for (let attempt = 0; attempt < 10; attempt++) {
      try {
        rmSync(tmp, { recursive: true, force: true })
        break
      } catch (err) {
        if (attempt === 9) console.error(`left ${tmp} (${err.message})`)
        else await sleep(200)
      }
    }
  }

  const validation = `${stdout}\n${stderr}`
  if (/VUID-|Validation Error|UNASSIGNED-/.test(validation)) {
    const hit = validation.split('\n').filter((line) => /VUID-|Validation Error|UNASSIGNED-/.test(line)).slice(0, 8)
    const message = `validation errors:\n${hit.join('\n')}`
    if (failed) failed.message += `\n${message}`
    else failed = new Error(message)
  }
  if (failed) throw failed
  console.log('image reuse ok')
}

main().catch((err) => {
  console.error(err.message ?? err)
  process.exit(1)
})
