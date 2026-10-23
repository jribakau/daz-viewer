// Texture streaming for textures from the compressed cache. Each one is kept at the quality its
// on-screen size needs, within a GPU memory budget shared by every loaded model.
//
// A cached texture is a BC7 mip chain, so a quality level is just where the chain starts: the
// server trims the top levels on request (`max=`). Every 250 ms the streamer fits the targets to
// the budget. It recounts texels — for every visible surface, the texels per pixel at its nearest
// point, from the surface's world-to-UV area ratio — only when the camera, the projection, the
// drawing buffer, the tracked textures or the scene changed. Textures nothing visible uses keep a
// 512 px floor so turning around doesn't show mush for long.
//
// While everything fits, textures are only ever raised, never lowered: with room to spare there's
// no reason to give detail back. Textures give detail back when memory is over budget or when
// textures on screen need the room, those holding the most detail beyond their target first. When
// even the targets don't fit, one global bias lowers every target by a level at a time until they
// do (Unreal's approach). Lowering drops top levels already in memory;
// raising fetches the longer chain, a few at a time.
//
// The path tracer's atlas and the RTX renderer's copies of these textures count against the same
// budget (setHeldElsewhere). The atlas gets each texture at the detail the view needs
// (atlasTexture); the RTX export references the cooked files (cachedKtx2).

import * as THREE from 'three/webgpu'
import { parseCachedKtx2, materialTextures } from './Textures'
import { makeupParam } from '../ipc'

const TICK_MS = 250
/** Long edge kept for textures nothing on screen uses. */
const FLOOR_EDGE = 512
/** The bias never takes a texture below this. */
const MIN_EDGE = 128
/** Fetches for raised textures in flight at once. */
const MAX_FETCHES = 3
/** Long edge new textures load at (initialTextureSize). */
const QUICK_EDGE = 1024
/** Targets are fitted to this share of the budget, so small camera moves don't flip the bias. */
const FIT = 0.92
/** After a failed fetch, the texture keeps what it has this long before it is tried again. */
const RETRY_MS = 30_000

type Level = { data: Uint8Array; width: number; height: number }
type Streamed = THREE.Texture & { mipmaps: Level[] }

interface Entry {
  texture: Streamed
  /** The texture's cache URL with levels above `max` px left out. */
  url: (max: number) => string
  /** Base level of the full cooked chain. */
  fullW: number
  fullH: number
  /** Most detailed level allowed: the load's max texture size. */
  capLevel: number
  /** Level wanted on screen, from the last tick. */
  wantLevel: number
  /** Level after the budget bias, from the last tick. */
  targetLevel: number
  busy: boolean
  /** Set while the streamer disposes the GPU copy to swap levels, so it isn't untracked. */
  swapping: boolean
  /** Not raised again before this time (ms): its last fetch failed. */
  retryAt: number
}

export interface StreamStats {
  /** Bytes of streamed textures on the GPU. */
  resident: number
  budget: number
  /** Textures held below the quality their screen size wants. */
  below: number
  /** Textures being fetched at a higher quality. */
  loading: number
  /** Copies of the textures the path tracer and the RTX renderer hold, counted against the budget. */
  elsewhere: number
}

const entries = new Map<THREE.Texture, Entry>()
let budget = 4 * 2 ** 30
/** Told when streaming changed what is drawn; `texture` is the one whose levels were swapped. */
let changed: ((texture?: THREE.Texture) => void) | null = null
/** Bytes other renderers hold for the same textures, by renderer. */
const held = new Map<string, number>()

export function setTextureBudget(bytes: number) {
  budget = Math.max(32 * 2 ** 20, bytes)
  changed?.()
}

export function textureBudget() {
  return budget
}

/**
 * Memory another renderer holds for these textures (the path tracer's atlas, the RTX renderer's
 * copies); the real-time view gets what is left of the budget. 0 when it lets go.
 */
export function setHeldElsewhere(renderer: string, bytes: number) {
  if (bytes > 0) held.set(renderer, bytes)
  else held.delete(renderer)
  changed?.()
}

function heldElsewhere() {
  let n = 0
  for (const v of held.values()) n += v
  return n
}

/** What the real-time view's textures may use. */
const available = () => Math.max(32 * 2 ** 20, budget - heldElsewhere())

// ------------------------------------------------------------------ levels

const levelW = (e: Entry, k: number) => Math.max(1, e.fullW >> k)
const levelH = (e: Entry, k: number) => Math.max(1, e.fullH >> k)
const levelEdge = (e: Entry, k: number) => Math.max(levelW(e, k), levelH(e, k))
const levelCount = (e: Entry) => Math.floor(Math.log2(Math.max(e.fullW, e.fullH))) + 1
/** WebGPU wants a compressed base level in whole 4x4 blocks; texcache.rs trims by the same rule. */
const canStartAt = (e: Entry, k: number) => k === 0 || (k < levelCount(e) && levelW(e, k) % 4 === 0 && levelH(e, k) % 4 === 0)

/** The level the server returns for `max`: top levels are dropped while larger than it. */
function levelForMax(e: Entry, max: number): number {
  let k = 0
  while (levelEdge(e, k) > max && canStartAt(e, k + 1)) k++
  return k
}

/** The smallest level whose long edge still has `edge` texels, or the closest to it. */
function levelWithAtLeast(e: Entry, edge: number): number {
  let k = 0
  while (canStartAt(e, k + 1) && levelEdge(e, k + 1) >= edge) k++
  return k
}

function chainBytes(e: Entry, k: number): number {
  let bytes = 0
  for (let i = k; i < levelCount(e); i++) bytes += Math.ceil(levelW(e, i) / 4) * Math.ceil(levelH(e, i) / 4) * 16
  return bytes
}

const residentLevel = (e: Entry) => Math.max(0, Math.round(Math.log2(e.fullW / Math.max(1, (e.texture.image as { width: number }).width))))
const residentBytes = (e: Entry) => e.texture.mipmaps.reduce((n, m) => n + m.data.byteLength, 0)

// ------------------------------------------------------------------ registry

/**
 * Hands a texture just loaded from the cache to the streamer. `url(max)` fetches its chain
 * without the levels above `max` px; `full` is the cooked chain's base size; `cap` is the most
 * detail it may ever have.
 */
export function trackTexture(texture: THREE.Texture, url: (max: number) => string, full: { width: number; height: number }, cap: number) {
  if (entries.has(texture)) return
  const e: Entry = { texture: texture as Streamed, url, fullW: full.width, fullH: full.height, capLevel: 0, wantLevel: 0, targetLevel: 0, busy: false, swapping: false, retryAt: 0 }
  e.capLevel = levelForMax(e, cap)
  e.wantLevel = e.targetLevel = residentLevel(e)
  entries.set(texture, e)
  const onDispose = () => {
    if (e.swapping) return
    entries.delete(texture)
    releaseProxy(e)
    packed.delete(e)
    texture.removeEventListener('dispose', onDispose)
  }
  texture.addEventListener('dispose', onDispose)
  changed?.()
}

/** Every streamed texture's long edge: full chain, resident, wanted on screen and after the bias. */
export function streamedTextures() {
  return [...entries.values()].map((e) => ({
    name: e.texture.name,
    full: Math.max(e.fullW, e.fullH),
    resident: levelEdge(e, residentLevel(e)),
    want: levelEdge(e, e.wantLevel),
    target: levelEdge(e, e.targetLevel),
  }))
}

/**
 * Long edge to load a new texture at: a quick 1K, which the streamer raises to what the view
 * needs once the model is showing. Loading every map at the cap first held a figure off screen
 * for the whole transfer (tens of MB a 4K chain) and kept detail nothing on screen used.
 */
export function initialTextureSize(cap: number): number {
  return Math.min(cap, QUICK_EDGE)
}

// ------------------------------------------------------------------ other renderers

/** Level each texture went into the path tracer's atlas at. */
const packed = new Map<Entry, number>()
/**
 * The textures handed to the atlas in place of the real ones. The atlas draws them onto its pages,
 * which gives each a GPU copy: a proxy no longer handed out is disposed, or every repack at a new
 * level would leave its old copies behind.
 */
const proxies = new Map<Entry, { level: number; texture: THREE.CompressedTexture }>()

function releaseProxy(e: Entry) {
  proxies.get(e)?.texture.dispose()
  proxies.delete(e)
}

/** Lets go of everything the path tracer's atlas was given: it is gone. */
export function releaseAtlasTextures() {
  for (const p of proxies.values()) p.texture.dispose()
  proxies.clear()
  packed.clear()
}

/**
 * The path tracer's atlas stores textures uncompressed, four times their size here, so it gets
 * each one at the detail the view needs rather than all that is loaded: a texture sharing the
 * loaded levels from the wanted one down. Textures the streamer doesn't manage come back as is.
 */
export function atlasTexture(t: THREE.Texture): THREE.Texture {
  const e = entries.get(t)
  if (!e) return t
  const res = residentLevel(e)
  const k = Math.max(e.wantLevel, res)
  packed.set(e, k)
  if (k === res) {
    releaseProxy(e)
    return t
  }
  const hit = proxies.get(e)
  if (hit?.level === k) return hit.texture
  releaseProxy(e)
  const mips = (t.mipmaps as Level[]).slice(k - res)
  const p = new THREE.CompressedTexture(mips as never, mips[0].width, mips[0].height, THREE.RGBA_BPTC_Format)
  p.name = t.name
  p.colorSpace = t.colorSpace
  p.wrapS = t.wrapS
  p.wrapT = t.wrapT
  p.channel = t.channel
  p.minFilter = THREE.LinearMipmapLinearFilter
  p.generateMipmaps = false
  p.flipY = false
  p.needsUpdate = true
  proxies.set(e, { level: k, texture: p })
  return p
}

/** True when the view now needs, and memory holds, more detail than went into the atlas. */
export function atlasNeedsMoreDetail(): boolean {
  for (const [e, k] of packed) {
    if (entries.get(e.texture) !== e) {
      packed.delete(e)
      releaseProxy(e)
    } else if (Math.max(e.wantLevel, residentLevel(e)) < k) return true
  }
  return false
}

/** Whether the streamer manages `t`, i.e. it came from the compressed cache. */
export const isStreamed = (t: THREE.Texture) => entries.has(t)

/** The cooker's single-image conversions (texcache.rs `Channels`): `ng` a normal map with green
 * inverted, `mr` a roughness map as metallic-roughness, `bn` a bump map as a normal map. */
export type CookedVariant = 'ng' | 'mr' | 'bn'

/**
 * What the cooker makes of a streamed texture for the export, beyond the texture as loaded.
 * Other textures named here must be streamed too: the cooker reads them from the same roots.
 */
export interface CookOps {
  ch?: CookedVariant
  /** A bump map blended onto this normal map. Both must be streamed. Strength is baked into the cook. */
  bump?: THREE.Texture
  bumpStrength?: number
  /** Colour data, whatever the texture was loaded as (a makeup mask standing in for a base map). */
  srgb?: boolean
  /** Cutout map whose green becomes the alpha. */
  alpha?: THREE.Texture
  /** PBRSkin makeup over the base colour (texcache.rs `Makeup`): the texture itself is the base when `baseIsSource`, else the flat `factor`. */
  makeup?: { baseIsSource: boolean; factor: [number, number, number]; color: THREE.Texture | null; tint: [number, number, number]; weight: THREE.Texture | null; weightFactor: number }
}

/** `<rootId>/<path>` of a streamed texture's source, as the cooker resolves it; null for other textures. */
export function cookPath(t: THREE.Texture): string | null {
  const e = entries.get(t)
  if (!e) return null
  // the URL is <server>/<token>/<rootId>/<encoded path>?...
  const segments = new URL(e.url(0)).pathname.split('/').filter(Boolean)
  return segments.length > 2 ? [segments[1], ...segments.slice(2).map(decodeURIComponent)].join('/') : null
}

/** The query that asks the cooker for `ops`; null when a source isn't streamed. */
function cookQuery(ops: CookOps): string | null {
  let q = ops.ch ? `&ch=${ops.ch}` : ''
  if (ops.bump) {
    const b = cookPath(ops.bump)
    if (b === null) return null
    q += `&bump=${encodeURIComponent(b)}&bs=${ops.bumpStrength ?? 1}`
  }
  if (ops.alpha) {
    const a = cookPath(ops.alpha)
    if (a === null) return null
    q += `&alpha=${encodeURIComponent(a)}`
  }
  if (ops.makeup) {
    const mk = ops.makeup
    const path = (t: THREE.Texture | null) => (t ? cookPath(t) : null)
    const color = path(mk.color), weight = path(mk.weight)
    if ((mk.color && color === null) || (mk.weight && weight === null)) return null
    q += `&mk=${makeupParam({ ...mk, color, weight })}`
  }
  return q
}

/**
 * The cooked KTX2 of a streamed texture, for the export: the cache file's path when its full
 * chain is within `cap` (unless `bytesOnly`), so the RTX renderer reads it from disk, else the
 * chain trimmed to `cap`. Null for textures the streamer doesn't manage, or when `ops` names a
 * source it doesn't.
 */
export async function cachedKtx2(t: THREE.Texture, cap: number, ops: CookOps = {}, bytesOnly = false): Promise<{ path: string } | { bytes: ArrayBuffer } | null> {
  const e = entries.get(t)
  if (!e) return null
  const q = cookQuery(ops)
  if (q === null) return null
  let url = e.url(cap) + q
  if (ops.srgb !== undefined) url = url.replace(/([?&])srgb=\d/, `$1srgb=${+ops.srgb}`)
  const asPath = !bytesOnly && levelEdge(e, 0) <= cap
  const res = await fetch(asPath ? `${url}&path=1` : url)
  if (!res.ok) throw new Error(`${t.name}: ${res.status} ${await res.text()}`)
  return asPath ? { path: await res.text() } : { bytes: await res.arrayBuffer() }
}

/** Bytes of the full cooked chains within `cap`: what the RTX renderer loads for these textures. */
export function cookedBytes(textures: Iterable<THREE.Texture>, cap: number): number {
  let n = 0
  for (const t of textures) {
    const e = entries.get(t)
    if (e) n += chainBytes(e, levelForMax(e, cap))
  }
  return n
}

// ------------------------------------------------------------------ screen coverage

interface GroupInfo {
  /** Bounding sphere of the group's vertices, in the geometry's space. */
  center: THREE.Vector3
  radius: number
  /** sqrt(world area / UV area): world units per unit of UV, i.e. per texture width. */
  density: number
}

const groupInfos = new WeakMap<THREE.BufferGeometry, GroupInfo[]>()
const ALL = [{ start: 0, count: Infinity, materialIndex: 0 }]

function groupsOf(g: THREE.BufferGeometry) {
  return g.groups.length ? g.groups : ALL
}

function groupInfo(g: THREE.BufferGeometry): GroupInfo[] {
  let infos = groupInfos.get(g)
  if (infos && infos.length === groupsOf(g).length) return infos
  const pos = g.attributes.position as THREE.BufferAttribute | undefined
  const uv = g.attributes.uv as THREE.BufferAttribute | undefined
  const index = g.index
  const total = index ? index.count : (pos?.count ?? 0)
  const a = new THREE.Vector3(), b = new THREE.Vector3(), c = new THREE.Vector3()
  const box = new THREE.Box3()
  // plain float attributes and the index are read as arrays: a subdivided figure has a million
  // triangles, and per-vertex accessors made this a few hundred milliseconds on the page
  const plain = (a: THREE.BufferAttribute | undefined, size: number) =>
    !!a && !(a as unknown as THREE.InterleavedBufferAttribute).isInterleavedBufferAttribute && a.array instanceof Float32Array && a.itemSize === size && !a.normalized
  const fast = plain(pos, 3) && (!uv || plain(uv, 2))
  infos = groupsOf(g).map((grp) => {
    const start = Math.max(0, grp.start)
    const end = Math.min(total, start + grp.count)
    box.makeEmpty()
    let worldArea = 0
    let uvArea = 0
    if (pos && fast) {
      const p = pos.array as Float32Array, t = uv ? (uv.array as Float32Array) : null, ix = index ? index.array : null
      let minX = Infinity, minY = Infinity, minZ = Infinity, maxX = -Infinity, maxY = -Infinity, maxZ = -Infinity
      for (let i = start; i + 2 < end; i += 3) {
        const ia = ix ? ix[i] : i, ib = ix ? ix[i + 1] : i + 1, ic = ix ? ix[i + 2] : i + 2
        const ax = p[ia * 3], ay = p[ia * 3 + 1], az = p[ia * 3 + 2]
        const bx = p[ib * 3], by = p[ib * 3 + 1], bz = p[ib * 3 + 2]
        const cx = p[ic * 3], cy = p[ic * 3 + 1], cz = p[ic * 3 + 2]
        minX = Math.min(minX, ax, bx, cx), maxX = Math.max(maxX, ax, bx, cx)
        minY = Math.min(minY, ay, by, cy), maxY = Math.max(maxY, ay, by, cy)
        minZ = Math.min(minZ, az, bz, cz), maxZ = Math.max(maxZ, az, bz, cz)
        if (!t) continue
        const e1x = bx - ax, e1y = by - ay, e1z = bz - az, e2x = cx - ax, e2y = cy - ay, e2z = cz - az
        const nx = e1y * e2z - e1z * e2y, ny = e1z * e2x - e1x * e2z, nz = e1x * e2y - e1y * e2x
        worldArea += Math.sqrt(nx * nx + ny * ny + nz * nz) / 2
        const au = t[ia * 2], av = t[ia * 2 + 1]
        uvArea += Math.abs((t[ib * 2] - au) * (t[ic * 2 + 1] - av) - (t[ic * 2] - au) * (t[ib * 2 + 1] - av)) / 2
      }
      if (maxX >= minX) box.set(new THREE.Vector3(minX, minY, minZ), new THREE.Vector3(maxX, maxY, maxZ))
    } else if (pos) {
      for (let i = start; i + 2 < end; i += 3) {
        const ia = index ? index.getX(i) : i, ib = index ? index.getX(i + 1) : i + 1, ic = index ? index.getX(i + 2) : i + 2
        a.fromBufferAttribute(pos, ia)
        b.fromBufferAttribute(pos, ib)
        c.fromBufferAttribute(pos, ic)
        box.expandByPoint(a).expandByPoint(b).expandByPoint(c)
        if (!uv) continue
        worldArea += b.sub(a).cross(c.sub(a)).length() / 2
        const au = uv.getX(ia), av = uv.getY(ia)
        uvArea += Math.abs((uv.getX(ib) - au) * (uv.getY(ic) - av) - (uv.getX(ic) - au) * (uv.getY(ib) - av)) / 2
      }
    }
    const sphere = box.isEmpty() ? new THREE.Sphere() : box.getBoundingSphere(new THREE.Sphere())
    return { center: sphere.center, radius: sphere.radius, density: uvArea > 1e-12 ? Math.sqrt(worldArea / uvArea) : 0 }
  })
  groupInfos.set(g, infos)
  return infos
}

const materialTex = new WeakMap<THREE.Material, { version: number; list: THREE.Texture[] }>()

/** `materialTextures`, cached for the per-tick walk. The list is invalidated when the material's version changes. */
function texturesOf(m: THREE.Material): THREE.Texture[] {
  const hit = materialTex.get(m)
  if (hit && hit.version === m.version) return hit.list
  const list = materialTextures(m)
  materialTex.set(m, { version: m.version, list })
  return list
}

// ------------------------------------------------------------------ the streamer

export class TextureStreamer {
  private last = 0
  private inFlight = 0
  /** The last plan raised textures or would have but for MAX_FETCHES: there is more to fetch. */
  private wanting = false
  private frustum = new THREE.Frustum()
  private m4 = new THREE.Matrix4()
  private center = new THREE.Vector3()
  private size = new THREE.Vector2()
  private wantEdge = new Map<Entry, number>()
  /** True once a walk has stored the inputs below. The first tick always walks. */
  private measured = false
  private seenWorld = new THREE.Matrix4()
  private seenProj = new THREE.Matrix4()
  private seenSize = new THREE.Vector2()
  private seenTextures = new Set<THREE.Texture>()
  private seenScene = 0
  /** Bumped for visibility, wear and materials. A bone pose does not. */
  private sceneRev = 0

  constructor(
    private renderer: THREE.WebGPURenderer,
    private camera: THREE.PerspectiveCamera,
    private root: THREE.Object3D,
    onChange: (texture?: THREE.Texture) => void,
  ) {
    changed = onChange
  }

  /**
   * Visibility, wear or materials changed which surfaces are measured. The next tick walks.
   * Camera moves are read from the matrices, so a view tween needs no call. A bone pose does
   * not change streaming targets and does not call this.
   */
  noteSceneChange() {
    this.sceneRev++
  }

  /** Runs one streaming step when it's due. Call every frame the real-time view is showing. */
  tick(now: number) {
    if (now - this.last < TICK_MS) return
    // nothing streamed (a glTF, the cache off): nothing to fetch, and ready() says so.
    // drop the last walk too, so the next texture is measured instead of matching a stale set
    if (entries.size === 0) {
      this.last = now
      this.wanting = false
      this.measured = false
      this.seenTextures.clear()
      return
    }
    // plan even when the walk can be skipped: a fetch may be in flight, a failure may be due
    // for retry, or another renderer may have taken budget. last is the time of a plan, so
    // ready() stays false through a raster export until the new buffer has been measured.
    if (!this.sameView()) this.measure()
    this.plan(now)
    this.last = now
  }

  /**
   * True when a walk now would see the same surfaces as the last one. The snapshot is written
   * only at the end of a walk, so a tick that skips the walk cannot stamp a view it did not measure.
   */
  private sameView(): boolean {
    if (!this.measured) return false
    const cam = this.camera
    cam.updateMatrixWorld()
    if (!this.seenWorld.equals(cam.matrixWorld)) return false
    if (!this.seenProj.equals(cam.projectionMatrix)) return false
    const size = this.renderer.getDrawingBufferSize(this.size)
    if (!this.seenSize.equals(size)) return false
    if (this.sceneRev !== this.seenScene) return false
    if (this.seenTextures.size !== entries.size) return false
    for (const t of entries.keys()) if (!this.seenTextures.has(t)) return false
    return true
  }

  /** Stores the inputs sameView compares. Called only at the end of a walk. */
  private rememberView() {
    this.seenWorld.copy(this.camera.matrixWorld)
    this.seenProj.copy(this.camera.projectionMatrix)
    this.seenSize.copy(this.size)
    this.seenTextures = new Set(entries.keys())
    this.seenScene = this.sceneRev
    this.measured = true
  }

  /**
   * True once a plan made after `since` found nothing left to raise and nothing is in flight:
   * the textures hold what the view (or an image being rendered at its own size) needs, as far
   * as the budget allows.
   */
  ready(since: number): boolean {
    return this.last >= since && this.inFlight === 0 && !this.wanting
  }

  stats(): StreamStats {
    let resident = 0
    let below = 0
    for (const e of entries.values()) {
      resident += residentBytes(e)
      if (residentLevel(e) > e.wantLevel) below++
    }
    return { resident, budget, below, loading: this.inFlight, elsewhere: heldElsewhere() }
  }

  /** Each texture's wanted level, from how large the surfaces using it are on screen. */
  private measure() {
    // local edits (a moved prop) are in the objects already; fold them in before reading bounds
    this.root.updateMatrixWorld()
    const cam = this.camera
    cam.updateMatrixWorld()
    this.m4.multiplyMatrices(cam.projectionMatrix, cam.matrixWorldInverse)
    this.frustum.setFromProjectionMatrix(this.m4, cam.coordinateSystem)
    const height = this.renderer.getDrawingBufferSize(this.size).y
    const focal = height / (2 * Math.tan(THREE.MathUtils.degToRad(cam.getEffectiveFOV()) / 2))
    const camPos = cam.getWorldPosition(new THREE.Vector3())
    const sphere = new THREE.Sphere()
    const want = this.wantEdge
    want.clear()

    this.root.traverseVisible((o) => {
      const mesh = o as THREE.Mesh
      if (!mesh.isMesh || !mesh.geometry) return
      const mats = Array.isArray(mesh.material) ? mesh.material : [mesh.material]
      const groups = groupsOf(mesh.geometry)
      let infos: GroupInfo[] | null = null
      const scale = mesh.matrixWorld.getMaxScaleOnAxis()
      for (let i = 0; i < groups.length; i++) {
        const mat = Array.isArray(mesh.material) ? mats[groups[i].materialIndex ?? 0] : mats[0]
        if (!mat || !mat.visible) continue
        const texs = texturesOf(mat)
        if (!texs.some((t) => entries.has(t))) continue
        infos ??= groupInfo(mesh.geometry)
        const info = infos[i]
        if (!info || info.density === 0) continue
        sphere.center.copy(info.center).applyMatrix4(mesh.matrixWorld)
        sphere.radius = info.radius * scale
        if (!this.frustum.intersectsSphere(sphere)) continue
        const dist = Math.max(sphere.center.distanceTo(camPos) - sphere.radius, cam.near)
        // texels across the texture for one texel per pixel at the surface's nearest point
        const need = (info.density * scale * focal) / dist
        for (const t of texs) {
          const e = entries.get(t)
          if (!e) continue
          // uvTiling: a layer that tiles the texture in its shader node (PBRSkin detail)
          const edge = need * Math.max(t.repeat.x, t.repeat.y, t.userData.uvTiling ?? 1, 1)
          if (edge > (want.get(e) ?? 0)) want.set(e, edge)
        }
      }
    })

    for (const e of entries.values()) {
      e.wantLevel = Math.max(e.capLevel, levelWithAtLeast(e, Math.max(FLOOR_EDGE, want.get(e) ?? 0)))
    }
    this.rememberView()
  }

  /** Fits the targets to the budget, then lowers or raises textures towards them. */
  private plan(now: number) {
    const all = [...entries.values()]
    const floorOf = (e: Entry) => Math.max(e.wantLevel, levelWithAtLeast(e, MIN_EDGE))
    const target = (e: Entry, bias: number) => {
      let k = Math.min(e.wantLevel + bias, floorOf(e))
      while (k > e.wantLevel && !canStartAt(e, k)) k--
      return k
    }
    const room = available()
    let bias = 0
    for (; bias < 12; bias++) {
      let sum = 0
      for (const e of all) sum += chainBytes(e, target(e, bias))
      if (sum <= room * FIT) break
    }
    for (const e of all) e.targetLevel = target(e, bias)

    let resident = 0
    for (const e of all) resident += residentBytes(e)
    const short = all
      .filter((e) => !e.busy && now >= e.retryAt && residentLevel(e) > e.targetLevel)
      .sort((x, y) => residentLevel(y) - y.targetLevel - (residentLevel(x) - x.targetLevel))
    let needed = 0
    for (const e of short) needed += chainBytes(e, e.targetLevel) - residentBytes(e)

    // over budget, or textures on screen need the room: those with the most detail beyond their
    // target give it back first
    if (resident + needed > room) {
      const extra = all
        .filter((e) => !e.busy && residentLevel(e) < e.targetLevel)
        .map((e) => ({ e, saved: residentBytes(e) - chainBytes(e, e.targetLevel) }))
        .sort((x, y) => y.saved - x.saved)
      for (const { e, saved } of extra) {
        if (resident + needed <= room * FIT) break
        this.lower(e, e.targetLevel)
        resident -= saved
      }
    }

    // raise the textures furthest below their target first
    this.wanting = false
    for (const e of short) {
      const grow = chainBytes(e, e.targetLevel) - residentBytes(e)
      if (resident + grow > room) continue
      this.wanting = true
      if (this.inFlight >= MAX_FETCHES) break
      resident += grow
      this.raise(e, e.targetLevel, now)
    }
  }

  /** Drops the levels above `k`; they are already in memory, so no fetch. */
  private lower(e: Entry, k: number) {
    const drop = k - residentLevel(e)
    if (drop <= 0 || drop >= e.texture.mipmaps.length) return
    this.swap(e, (e.texture.mipmaps as Level[]).slice(drop))
  }

  private raise(e: Entry, k: number, now: number) {
    e.busy = true
    this.inFlight++
    fetch(e.url(levelEdge(e, k)))
      .then(async (res) => {
        if (!res.ok) throw new Error(`${res.status} ${await res.text()}`)
        const levels = parseCachedKtx2(await res.arrayBuffer())
        // unloaded while it was fetched
        if (entries.get(e.texture) === e) this.swap(e, levels.mipmaps)
      })
      .catch((err) => {
        // it keeps what it has for a while, rather than being fetched again every tick
        e.retryAt = now + RETRY_MS
        console.warn(`[texstream] ${e.texture.name}: ${(err as Error).message ?? err}; trying again in ${RETRY_MS / 1000} s`)
      })
      .finally(() => {
        e.busy = false
        this.inFlight--
        // plan again on the next frame rather than the next tick, so a model's textures climb
        // from their quick start to full detail without a pause between fetches
        this.last = 0
      })
  }

  /** Replaces the texture's chain. The GPU texture changes size, so it is created again. */
  private swap(e: Entry, mipmaps: Level[]) {
    const t = e.texture
    e.swapping = true
    try {
      t.dispose()
    } finally {
      e.swapping = false
    }
    t.mipmaps = mipmaps
    t.image = { width: mipmaps[0].width, height: mipmaps[0].height }
    t.needsUpdate = true
    changed?.(t)
  }

  dispose() {
    changed = null
  }
}
