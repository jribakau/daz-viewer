// The benchmark page: the app's own viewer and loaders, without the Svelte UI or Tauri. bench/run.mjs
// copies this folder into the tree under test (the working tree, or a worktree of another ref), so
// the imports below resolve to that tree's code, then calls window.bench() in headless Chromium.
//
// Only APIs both old and new trees share are used, and every measure is taken the same way in
// both: from the start of the load to `loadModel` returning, to the first frame drawn with the
// model (two animation frames after setModel, as the app's own load timer marks it), and to the
// textures having arrived (no request to the texture server or the library for QUIET_MS).

import * as THREE from 'three/webgpu'
import { Viewer } from '../src/lib/viewer/Viewer'
import { loadModel } from '../src/lib/loaders/index'
import { FolderSource } from '../src/lib/ipc'
import { frameBatch } from '../src/lib/frameBatch'
import { Wardrobe } from '../src/lib/wardrobe/Wardrobe'
import { LoadTimer } from '../src/lib/perf'
import { streamedTextures } from '../src/lib/viewer/TextureStreamer'
import * as rtxExport from '../src/lib/rtx/export'

/** No asset request for this long: the textures are in (and, where they stream, raised). */
const QUIET_MS = 1500

export interface BenchConfig {
  /** Library root, served over http, ending in '/'. */
  library: string
  /** The texture server's base URL (`http://127.0.0.1:<port>/<token>`). */
  textureCache: string | null
  figure: string
  wear: string | null
  subdivision: number
  maxTextureSize: number
  width: number
  height: number
  /** Whether the runner screenshots the viewport at the end. */
  screenshot: boolean
  /**
   * The screenshot shows each surface's base colour map unlit: with the texture server's pure
   * level tints, a pixel's colour is the mip level the GPU sampled there.
   */
  mipView?: boolean
  /**
   * After the load, the camera moves this share of the way in towards its target (a close-up that
   * needs more detail than textures start with) and the textures are waited for again; 0 for none.
   */
  zoom?: number
  /**
   * RTX: where the scene exports for the RTX renderer go (`PUT <upload><name>`): `base.glb` (the
   * figure), `full.glb` (with the shirt) and, where the tree can export a part, `part.glb` (the
   * shirt alone). The ids the runner needs to edit the renderer's copy come back in `rtx`.
   */
  upload?: string
  /** Slider drags: morph and pose sliders moved at mouse rate, timed per input and per frame. */
  sliders?: boolean
  /** The viewer left alone after the load: how often its frame loop runs and draws. */
  idle?: boolean
}

// this Chromium predates texture view swizzles, which three r186 always sets
const createView = GPUTexture.prototype.createView
GPUTexture.prototype.createView = function (d?: GPUTextureViewDescriptor) {
  if (d && 'swizzle' in d) {
    const { swizzle: _s, ...rest } = d as GPUTextureViewDescriptor & { swizzle?: unknown }
    d = rest
  }
  return createView.call(this, d)
}

/** Requests to the texture server and the library in flight, and when the last one ended. */
const net = { inFlight: 0, lastEnd: 0, origins: [] as string[] }
const realFetch = window.fetch.bind(window)
window.fetch = async (input: RequestInfo | URL, init?: RequestInit) => {
  const url = typeof input === 'string' ? input : input instanceof URL ? input.href : input.url
  const ours = net.origins.some((o) => url.startsWith(o))
  if (ours) net.inFlight++
  try {
    const res = await realFetch(input, init)
    if (!ours) return res
    // the body is what takes the time: count the request until it has been read
    const body = await res.arrayBuffer()
    return new Response(body, { status: res.status, statusText: res.statusText, headers: res.headers })
  } finally {
    if (ours) {
      net.inFlight--
      net.lastEnd = performance.now()
    }
  }
}

const frames = () => new Promise<void>((r) => requestAnimationFrame(() => requestAnimationFrame(() => r())))

/** The texture streamer's own answer, in trees that have one (TextureStreamer.ready). */
let streamerReady: (since: number) => boolean = () => true

/**
 * Resolves when no asset request has run for QUIET_MS and the streamer, where it can say, has
 * nothing left to raise; the time the last request ended. The streamer's word matters: on a CPU
 * rasterizer a raise's upload and the next frame can take longer than QUIET_MS between requests.
 */
async function quiet(since: number): Promise<number> {
  for (;;) {
    await new Promise((r) => setTimeout(r, 100))
    const last = Math.max(net.lastEnd, since)
    if (net.inFlight === 0 && performance.now() - last >= QUIET_MS && streamerReady(since)) return last
  }
}

/** The library as the app's folder source, served over http instead of model://. */
function source(base: string): FolderSource {
  const s = Object.create(FolderSource.prototype) as FolderSource & { dirs: string[]; rootId: string; names: Map<string, string>; known: Set<string> }
  Object.assign(s, { dirs: ['/bench-library'], rootId: 'lib', names: new Map(), known: new Set() })
  s.url = (rel: string) => new URL(rel.replace(/\\/g, '/').replace(/^\/+/, '').split('/').map(encodeURIComponent).join('/'), base).href
  return s
}

function streamStats(viewer: Viewer) {
  const s = (viewer as unknown as { streamer: { stats(): { resident: number } } }).streamer.stats()
  return { residentMB: +(s.resident / 2 ** 20).toFixed(1) }
}

function stages(timer: LoadTimer) {
  return Object.fromEntries((timer as unknown as { stages: [string, number][] }).stages.map(([k, v]) => [k, Math.round(v)]))
}

/** Every texture the scene's materials use, as three and the GPU hold it: mip levels, filters, size. */
function gpuTextures(viewer: Viewer) {
  const v = viewer as unknown as { scene: THREE.Scene; renderer: { backend: { get(o: object): { texture?: GPUTexture } } } }
  const seen = new Map<THREE.Texture, string[]>()
  v.scene.traverse((o) => {
    const mesh = o as THREE.Mesh
    if (!mesh.isMesh) return
    for (const m of Array.isArray(mesh.material) ? mesh.material : [mesh.material])
      for (const [k, val] of Object.entries(m))
        if ((val as THREE.Texture)?.isTexture) (seen.get(val) ?? seen.set(val, []).get(val)!).push(`${mesh.name}.${k}`)
  })
  return [...seen].map(([t, uses]) => {
    const gpu = v.renderer.backend.get(t).texture
    return {
      name: t.name,
      uses: [...new Set(uses)].slice(0, 3),
      compressed: !!(t as THREE.CompressedTexture).isCompressedTexture,
      mips: t.mipmaps?.length ?? 0,
      image: [(t.image as { width?: number })?.width, (t.image as { height?: number })?.height],
      minFilter: t.minFilter,
      gpuLevels: gpu?.mipLevelCount ?? null,
      gpuSize: gpu ? [gpu.width, gpu.height] : null,
      gpuFormat: gpu?.format ?? null,
    }
  })
}

/** Every surface drawn with its base colour map alone, unlit (the mip view). */
function unlit(viewer: Viewer) {
  const v = viewer as unknown as { scene: THREE.Scene }
  v.scene.traverse((o) => {
    const mesh = o as THREE.Mesh
    if (!mesh.isMesh) return
    const swap = (m: THREE.Material) => {
      const map = (m as THREE.MeshStandardMaterial).map
      return map ? new THREE.MeshBasicNodeMaterial({ map }) : new THREE.MeshBasicNodeMaterial({ color: 0x000000 })
    }
    mesh.material = Array.isArray(mesh.material) ? mesh.material.map(swap) : swap(mesh.material)
  })
}

/** The scene through the viewer's camera, as a PNG (base64): materials and textures, no post-processing. */
async function capture(viewer: Viewer, width: number, height: number): Promise<string> {
  const v = viewer as unknown as { scene: THREE.Scene; camera: THREE.Camera; renderer: THREE.WebGPURenderer }
  const rt = new THREE.RenderTarget(width, height)
  v.renderer.setRenderTarget(rt)
  v.renderer.render(v.scene, v.camera)
  v.renderer.setRenderTarget(null)
  const data = (await v.renderer.readRenderTargetPixelsAsync(rt, 0, 0, width, height)) as Uint8Array
  rt.dispose()
  // rows come padded to 256 bytes
  const stride = height > 1 ? (data.length - width * 4) / (height - 1) : width * 4
  const img = new ImageData(width, height)
  for (let y = 0; y < height; y++) img.data.set(data.subarray(y * stride, y * stride + width * 4), y * width * 4)
  const c = new OffscreenCanvas(width, height)
  c.getContext('2d')!.putImageData(img, 0, 0)
  const bytes = new Uint8Array(await (await c.convertToBlob({ type: 'image/png' })).arrayBuffer())
  let bin = ''
  for (let i = 0; i < bytes.length; i += 0x8000) bin += String.fromCharCode(...bytes.subarray(i, i + 0x8000))
  return btoa(bin)
}

/** Exports for the RTX renderer as the app does (rtx.svelte.ts) and uploads the GLB; its timings. */
async function exportFor(viewer: Viewer, cfg: BenchConfig, name: string, opts: Record<string, unknown> = {}) {
  const t = performance.now()
  const r = await rtxExport.exportScene(viewer, undefined, { maxTextureSize: cfg.maxTextureSize, ...opts })
  const exportMs = performance.now() - t
  // not counted as an asset request: the upload is the runner's, not the app's
  await realFetch(`${cfg.upload}${name}`, { method: 'PUT', body: r.glb })
  return { result: r, exportMs: Math.round(exportMs), MB: +(r.glb.byteLength / 2 ** 20).toFixed(1) }
}

const pct = (xs: number[], p: number) => {
  const s = [...xs].sort((a, b) => a - b)
  return s.length ? +s[Math.min(s.length - 1, Math.floor(p * (s.length - 1) + 0.5))].toFixed(2) : null
}

/**
 * A slider drag: `steps` input events `intervalMs` apart (a mouse reports at 125 Hz or more),
 * each calling `apply` as the panel's input handler does. Times what each input blocks the page
 * for, and the gaps between animation frames meanwhile: jank, and how late the drag finishes.
 */
async function drag(apply: (v: number) => void, from: number, to: number, steps = 60, intervalMs = 8) {
  const input: number[] = []
  const gaps: number[] = []
  let last = performance.now()
  let running = true
  const onFrame = () => {
    const now = performance.now()
    gaps.push(now - last)
    last = now
    if (running) requestAnimationFrame(onFrame)
  }
  requestAnimationFrame(onFrame)
  const t0 = performance.now()
  for (let i = 1; i <= steps; i++) {
    const due = t0 + i * intervalMs
    const wait = due - performance.now()
    if (wait > 0) await new Promise((r) => setTimeout(r, wait))
    const s = performance.now()
    apply(from + ((to - from) * i) / steps)
    input.push(performance.now() - s)
  }
  await frames()
  running = false
  return {
    inputMs: { median: pct(input, 0.5), p95: pct(input, 0.95), max: pct(input, 1) },
    frameGapMs: { median: pct(gaps, 0.5), p95: pct(gaps, 0.95), max: pct(gaps, 1) },
    frames: gaps.length,
    // how far behind the hand the drag ended: total time beyond the inputs' own schedule
    lateMs: Math.round(performance.now() - t0 - steps * intervalMs),
  }
}

async function bench(cfg: BenchConfig) {
  // with the cache off, textures are the library's own images
  net.origins = [new URL(cfg.library).origin, ...(cfg.textureCache ? [new URL(cfg.textureCache).origin] : [])]
  const canvas = document.createElement('canvas')
  canvas.style.width = `${cfg.width}px`
  canvas.style.height = `${cfg.height}px`
  document.body.style.margin = '0'
  document.body.appendChild(canvas)
  const tStart = performance.now()
  const out: Record<string, unknown> = {}
  const viewer = await Viewer.create(canvas, { onDeviceLost: (m) => (out.deviceLost ??= { atMs: Math.round(performance.now() - tStart), message: m }) }, { maxBounces: 4, targetSamples: 16, renderScale: 1, denoise: false })
  out.viewerMs = Math.round(performance.now() - tStart)
  const streamer = (viewer as unknown as { streamer: { ready?(since: number): boolean } }).streamer
  if (typeof streamer.ready === 'function') streamerReady = (since) => streamer.ready!(since)
  await frames()

  const lib = source(cfg.library)
  const env = {
    source: lib,
    fallbacks: [],
    maxTextureSize: cfg.maxTextureSize,
    subdivision: cfg.subdivision,
    textureCache: cfg.textureCache && viewer.renderer.hasFeature('texture-compression-bc') ? cfg.textureCache : undefined,
    renderer: viewer.renderer,
    library: lib,
  }
  out.textureCache = !!env.textureCache

  // ---- the figure
  const timer = new LoadTimer('figure')
  const t0 = performance.now()
  out.loadStartMs = Math.round(t0 - tStart)
  const model = await loadModel({ ...env, rel: cfg.figure, timer })
  const returned = performance.now() - t0
  if (model.dson?.figure) model.wardrobe = new Wardrobe(model, model.dson.figure, 'Heavy')
  viewer.setModel(model)
  await frames()
  const visible = performance.now() - t0
  out.figure = { returnedMs: Math.round(returned), visibleMs: Math.round(visible), ...streamStats(viewer) }
  const textured = (await quiet(t0)) - t0
  Object.assign(out.figure as object, { texturedMs: Math.round(Math.max(textured, visible)), stages: stages(timer), atEnd: streamStats(viewer) })

  // ---- RTX: the figure as the renderer gets it on start
  const rtx: Record<string, unknown> = {}
  if (cfg.upload) {
    const base = await exportFor(viewer, cfg, 'base.glb')
    rtx.base = { exportMs: base.exportMs, MB: base.MB }
    // ids for live edits on the renderer's copy: a bone, and the body's vertices as exported
    let hip: THREE.Object3D | undefined
    model.root.traverse((o) => {
      if (!hip && (o as THREE.Bone).isBone && o.name === 'hip' && base.result.identity.nodes.has(o.uuid)) hip = o
    })
    const [geometry, verts] = [...base.result.identity.vertices].sort((a, b) => b[1].positions.length - a[1].positions.length)[0] ?? []
    const b64 = (a: Float32Array | Uint32Array) => {
      const u = new Uint8Array(a.buffer, a.byteOffset, a.byteLength)
      let bin = ''
      for (let i = 0; i < u.length; i += 0x8000) bin += String.fromCharCode(...u.subarray(i, i + 0x8000))
      return btoa(bin)
    }
    if (verts) {
      // a slider's worth of change: a band of 2,000 vertices, as a local morph moves
      const n = Math.min(2000, verts.positions.length / 3)
      const from = Math.floor(verts.positions.length / 3 / 2)
      const idx = Uint32Array.from({ length: n }, (_, k) => from + k)
      const pos = new Float32Array(n * 3)
      idx.forEach((v, k) => pos.set(verts.positions.subarray(v * 3, v * 3 + 3), k * 3))
      rtx.edit = { hip: hip?.uuid ?? null, geometry, vertexCount: verts.positions.length / 3, allPositions: b64(verts.positions), indices: b64(idx), positions: b64(pos) }
    } else rtx.edit = { hip: hip?.uuid ?? null }
  }

  // ---- an item put on
  if (cfg.wear && model.wardrobe) {
    const t1 = performance.now()
    const r = await model.wardrobe.wear(cfg.wear, env)
    const returnedW = performance.now() - t1
    viewer.sceneChanged()
    await frames()
    const visibleW = performance.now() - t1
    const texturedW = (await quiet(t1)) - t1
    out.wear = { items: r.items.length, returnedMs: Math.round(returnedW), visibleMs: Math.round(visibleW), texturedMs: Math.round(Math.max(texturedW, visibleW)), ...streamStats(viewer) }

    // ---- RTX: putting it on, the way each tree does: everything again, or the item alone
    if (cfg.upload) {
      const full = await exportFor(viewer, cfg, 'full.glb')
      rtx.full = { exportMs: full.exportMs, MB: full.MB }
      const objects = r.items.flatMap((i) => i.objects.map((o) => o.object))
      const canPart = (rtxExport as unknown as { canExportPart?: unknown }).canExportPart
      if (canPart) {
        const part = await exportFor(viewer, cfg, 'part.glb', { objects })
        rtx.part = { exportMs: part.exportMs, MB: part.MB }
      }
      rtx.shirt = objects.map((o) => o.uuid)
    }
  }
  if (cfg.upload) out.rtx = rtx

  // ---- slider drags, as the morph and pose panels move them
  if (cfg.sliders) {
    const morphs = model.morphs
    const sliders: Record<string, unknown> = {}
    // a whole-body shape (the shirt follows it) and a local one
    for (const name of ['Body Weight', 'Band 20']) {
      if (!morphs.channels.some((c) => c.name === name)) continue
      const was = morphs.get(name)
      // through the batch the morph panel uses: the newest value of each frame
      const batch = frameBatch<number>((latest) => morphs.setMany(latest))
      sliders[`morph ${name}`] = await drag((v) => batch.push(name, v), 0, 1)
      batch.flush()
      morphs.set(name, was)
      await frames()
    }
    const rig = model.rig
    if (rig?.get('head')) {
      const batch = frameBatch<{ bone: string; kind: 'rotation'; axis: string; value: number }>((latest) => rig.setMany([...latest.values()]))
      sliders['pose head bend'] = await drag((v) => batch.push('head|rotation|x', { bone: 'head', kind: 'rotation', axis: 'x', value: v }), 0, 30)
      batch.flush()
      rig.set('head', 'rotation', 'x', 0)
      await frames()
    }
    out.sliders = sliders
  }

  // ---- idle: nothing changes, and the viewer should do next to nothing
  if (cfg.idle) {
    // a small canvas, so a software GPU's draws are cheap and the loop's own cost shows
    canvas.style.width = '96px'
    canvas.style.height = '72px'
    await new Promise((r) => setTimeout(r, 500))
    const v = viewer as unknown as { streamer: { tick(now: number): void }; renderRaster(): void }
    let frames = 0
    let draws = 0
    const tick = v.streamer.tick.bind(v.streamer)
    v.streamer.tick = (now: number) => {
      frames++
      tick(now)
    }
    const draw = v.renderRaster.bind(v)
    v.renderRaster = () => {
      draws++
      draw()
    }
    // the viewer stops drawing after a still second or so; then count
    await new Promise((r) => setTimeout(r, 4000))
    frames = 0
    draws = 0
    const t = performance.now()
    await new Promise((r) => setTimeout(r, 8000))
    const s = (performance.now() - t) / 1000
    // a change to an idle viewer: how long until it is drawn
    let woke = 0
    const t1 = performance.now()
    const idleDraw = v.renderRaster
    v.renderRaster = () => {
      woke ||= performance.now() - t1
      idleDraw()
    }
    viewer.requestRender()
    await new Promise((r) => setTimeout(r, 1500))
    out.idle = { seconds: +s.toFixed(1), framesPerS: +(frames / s).toFixed(1), drawsPerS: +(draws / s).toFixed(2), wakeMs: Math.round(woke) }
  }

  // what it looks like once everything is in: the scene drawn into a render target and read
  // back (headless Chromium neither composites the WebGPU canvas nor reads it back)
  if (cfg.screenshot && cfg.mipView) unlit(viewer)
  if (cfg.screenshot) out.screenshot = await capture(viewer, cfg.width, cfg.height)

  // ---- a close-up: the detail it needs is fetched after the camera gets there
  if (cfg.zoom) {
    const v = viewer as unknown as { camera: THREE.Camera; controls: { target: THREE.Vector3; update(): void } }
    const t2 = performance.now()
    v.camera.position.sub(v.controls.target).multiplyScalar(1 - cfg.zoom).add(v.controls.target)
    v.controls.update()
    viewer.requestRender()
    await frames()
    const texturedZ = (await quiet(t2)) - t2
    out.zoom = { texturedMs: Math.round(texturedZ), ...streamStats(viewer) }
    if (cfg.screenshot) out.screenshotZoom = await capture(viewer, cfg.width, cfg.height)
  }
  // per streamed texture, its full, resident and wanted long edge: what the streamer decided
  out.streamed = streamedTextures()
  out.textures = gpuTextures(viewer)
  out.adapter = (viewer as unknown as { adapterInfo: string }).adapterInfo
  return out
}

Object.assign(window, { bench, THREE, Viewer })
;(window as unknown as { benchReady: boolean }).benchReady = true
