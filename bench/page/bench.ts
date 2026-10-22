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
import { Wardrobe } from '../src/lib/wardrobe/Wardrobe'
import { LoadTimer } from '../src/lib/perf'
import { streamedTextures } from '../src/lib/viewer/TextureStreamer'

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
