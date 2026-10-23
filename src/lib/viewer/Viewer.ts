// Owns the WebGPU renderer, scene, camera and frame loop. Two render modes share one scene:
//
//   raster     PBR + shadows + GTAO + TRAA through a TSL RenderPipeline. Interactive.
//   pathtrace  three-gpu-pathtracer accumulating into the canvas, denoised by OIDN at the
//              target sample count. Camera moves restart accumulation at low resolution.
//
// Drawing stops once nothing has changed for a moment (TRAA has converged, or the path tracer
// has reached its target), so a still viewer costs almost no GPU time. Anything that changes the
// image calls requestRender(); edits on the edit bus and camera moves do so automatically. The
// sun's shadow map is redrawn only for changes to the scene, not for camera moves.

import * as THREE from 'three/webgpu'
import { pass, mrt, output, normalView, velocity, sample, screenUV, packNormalToRGB, unpackRGBToNormal, builtinAOContext } from 'three/tsl'
import { ao } from 'three/addons/tsl/display/GTAONode.js'
import { traa } from 'three/addons/tsl/display/TRAANode.js'
import { SmoothOrbitControls } from './controls'
import { PhysicalCamera } from 'three-gpu-pathtracer'
import { Lighting, SUN_KEYS, type LightingState } from './Lighting'
import { PathTrace, type PathTraceOptions, type PathTraceStats } from './PathTrace'
import { pick } from './pick'
import { Animator } from '../anim/Animator'
import { disposeObject, setTextureNotifier, texturesSettled } from './Textures'
import { TextureStreamer, atlasNeedsMoreDetail, type StreamStats } from './TextureStreamer'
import { edits, type Edit } from '../state/edits'
import { isAlphaMap, movesShadows, redrawsShadows } from './shadows'
import { FrameLoop } from './frameLoop'
import { defaultView, defaultCamera, VIEW_DIRECTIONS, type ViewOptions, type CameraOptions, type ViewName, type DisplayMode, type CameraBookmark } from './view'
import type { LoadedModel } from '../loaders'

export type RenderMode = 'raster' | 'pathtrace'
export type ToneMap = 'aces' | 'agx' | 'neutral' | 'filmic'

export interface FrameStats {
  /** Frames drawn per second: capped by vsync, and low while nothing changes. */
  fps: number
  /**
   * The page's time per drawn frame: scene updates, culling, recording the GPU's commands, and
   * waiting when the GPU has fallen behind (then it reads about the same as `gpuMs`).
   */
  cpuMs: number
  /**
   * The GPU's time for the last frame drawn, from timestamp queries, while the stats overlay is
   * showing; null without timestamp-query support (or with the overlay hidden).
   */
  gpuMs: number | null
  /** Drawing has stopped because nothing changed. */
  idle: boolean
  /** Streamed textures from the compressed cache. */
  textures: StreamStats
}

export interface RasterOptions {
  ao: boolean
  aoRadius: number
  aoIntensity: number
  taa: boolean
  shadows: boolean
  floor: boolean
  /** The native renderer's ground: a lit floor, a shadow catcher over the background, or none. */
  ground: 'floor' | 'catcher' | 'off'
  /** The native renderer's sun shadow map, in texels. */
  shadowSize: number
  /** The native renderer's shadow penumbrae widen away from the occluder. */
  contactHardening: boolean
  toneMap: ToneMap
  exposure: number
}

export const defaultRaster: RasterOptions = {
  ao: true,
  aoRadius: 0.35,
  aoIntensity: 1,
  taa: true,
  shadows: true,
  floor: true,
  ground: 'floor',
  shadowSize: 4096,
  contactHardening: true,
  toneMap: 'aces',
  exposure: 1,
}

export interface ViewerCallbacks {
  onFrame?(stats: FrameStats): void
  onPathTrace?(stats: PathTraceStats): void
  onBuilding?(building: boolean): void
  onSelect?(mesh: THREE.Mesh | null): void
  onModeForced?(mode: RenderMode, reason: string): void
  onDeviceLost?(message: string): void
}

/** An image rendered at its own resolution, independent of the viewport. */
export interface ImageRequest {
  width: number
  height: number
  type: 'image/png' | 'image/jpeg' | 'image/webp'
  /** 0..1 for JPEG and WebP. */
  quality?: number
  onProgress?(fraction: number, label: string): void
  signal?: AbortSignal
}

interface ImageJob {
  req: ImageRequest
  /**
   * A real-time image first lets the texture streamer raise textures to what the image's own size
   * needs (they start at a quick 1K and are raised for the view): from this time until it is ready.
   */
  streamingSince: number | null
  frames: number
  /** When the path tracer reached its target (and denoised); the capture waits for the fade. */
  doneAt: number
  capturing: boolean
  resolve(b: Blob): void
  reject(e: unknown): void
}

const TONE_MAPS: Record<ToneMap, THREE.ToneMapping> = {
  aces: THREE.ACESFilmicToneMapping,
  agx: THREE.AgXToneMapping,
  neutral: THREE.NeutralToneMapping,
  filmic: THREE.CineonToneMapping,
}

/** Still time before drawing stops, when idle rendering is on. Long enough for TRAA to converge. */
const IDLE_DELAY_MS = 1200
/**
 * An idle view's frame loop wakes this often (frameLoop.ts), and not on every animation frame.
 * It retries a failed texture fetch, keeps the idle stats moving, and notices the path-tracer atlas.
 */
const IDLE_WAKE_MS = 250
/** Raster frames rendered before an exported image is captured, so TRAA has converged. */
const EXPORT_RASTER_FRAMES = 48
/** The path tracer's denoised result fades in over 250 ms; captures wait for it. */
const EXPORT_DENOISE_SETTLE_MS = 400
/** Still time before the path tracer's atlas is repacked for a view that needs more texture detail. */
const ATLAS_SETTLE_MS = 600
/** f-stop that gives a pinhole camera: the aperture is a few nanometres wide. */
const PINHOLE_FSTOP = 1e9

function radialAlpha(size = 256): THREE.Texture {
  const c = document.createElement('canvas')
  c.width = c.height = size
  const g = c.getContext('2d')!
  const grad = g.createRadialGradient(size / 2, size / 2, 0, size / 2, size / 2, size / 2)
  grad.addColorStop(0, '#fff')
  grad.addColorStop(0.55, '#fff')
  grad.addColorStop(1, '#000')
  g.fillStyle = grad
  g.fillRect(0, 0, size, size)
  const t = new THREE.CanvasTexture(c)
  t.colorSpace = THREE.NoColorSpace
  return t
}

/** 1, 2 or 5 times a power of ten, at least `x`. */
function niceStep(x: number): number {
  const p = 10 ** Math.floor(Math.log10(x))
  const m = x / p
  return (m <= 1 ? 1 : m <= 2 ? 2 : m <= 5 ? 5 : 10) * p
}

/** Vertices of a skinned mesh read to fit the selection box: about 2 ms, so dragging and playback stay smooth. */
const SELECTION_BOX_SAMPLES = 8192
/**
 * Vertices of a skinned mesh read to frame the camera or the scene: skinning every vertex of a
 * subdivided figure on the CPU takes a few hundred milliseconds, and an even subset this size
 * lands within a hair of the true bounds.
 */
const FRAMING_SAMPLES = 32768

const _local = new THREE.Box3()
const _part = new THREE.Box3()
const _vertex = new THREE.Vector3()

/** three caches a skinned mesh's bounds on first use and never refreshes them; this makes the next use recompute at the current pose. */
function dropBounds(mesh: THREE.SkinnedMesh) {
  const m = mesh as { boundingBox: THREE.Box3 | null; boundingSphere: THREE.Sphere | null }
  m.boundingBox = null
  m.boundingSphere = null
}

/**
 * World box of `mesh` at its current pose and morphs; bone world matrices must be current.
 * Without a cached box, a skinned mesh with more than `samples` vertices is fitted to an even
 * subset of them and the cache is left empty.
 */
function meshBox(mesh: THREE.Mesh, target: THREE.Box3, samples = Infinity): THREE.Box3 {
  const skinned = mesh as THREE.SkinnedMesh
  if (!skinned.isSkinnedMesh) {
    if (!mesh.geometry.boundingBox) mesh.geometry.computeBoundingBox()
    _local.copy(mesh.geometry.boundingBox!)
  } else if (skinned.boundingBox !== null) {
    _local.copy(skinned.boundingBox)
  } else {
    const count = mesh.geometry.attributes.position.count
    if (count > samples) {
      const stride = Math.ceil(count / samples)
      _local.makeEmpty()
      for (let i = 0; i < count; i += stride) _local.expandByPoint(skinned.getVertexPosition(i, _vertex))
    } else {
      skinned.computeBoundingBox()
      _local.copy(skinned.boundingBox)
    }
  }
  return target.copy(_local).applyMatrix4(mesh.matrixWorld)
}

/** World box of the meshes under `root` that are actually shown, at their current pose. */
function visibleBox(root: THREE.Object3D): THREE.Box3 {
  root.updateMatrixWorld()
  const box = new THREE.Box3()
  root.traverseVisible((o) => {
    const mesh = o as THREE.Mesh
    if (mesh.isMesh && mesh.geometry?.attributes.position) box.union(meshBox(mesh, _part, FRAMING_SAMPLES))
  })
  return box
}

export class Viewer {
  readonly renderer: THREE.WebGPURenderer
  readonly scene = new THREE.Scene()
  /** A PhysicalCamera so the path tracer can render depth of field; raster treats it as a plain perspective camera. */
  readonly camera = new PhysicalCamera(35, 1, 0.01, 1000)
  readonly controls: SmoothOrbitControls
  readonly lighting: Lighting
  readonly animator = new Animator()
  readonly modelRoot = new THREE.Group()
  readonly adapterInfo: string
  readonly streamer: TextureStreamer

  mode: RenderMode = 'raster'
  /** Set while the native RTX renderer covers the viewport: the controls run, nothing is drawn. */
  suspended = false
  raster: RasterOptions = { ...defaultRaster }
  view: ViewOptions = { ...defaultView }
  cameraOptions: CameraOptions = { ...defaultCamera }
  model: LoadedModel | null = null
  /** Set by the View tab: the next click in the viewport focuses there instead of selecting. */
  pickFocus: ((distance: number) => void) | null = null

  private pipeline!: THREE.RenderPipeline
  private scenePass!: ReturnType<typeof pass>
  private aoPass!: ReturnType<typeof ao>
  private traaPass!: ReturnType<typeof traa>
  /** The scene pass that also writes velocity, and TRAA over its own depth: the graph without AO. */
  private velocityPass!: ReturnType<typeof pass>
  private traaDirect!: ReturnType<typeof traa>
  private aoContext!: ReturnType<typeof builtinAOContext>
  private floor: THREE.Mesh
  private grid: THREE.GridHelper
  private overrides = new Map<DisplayMode, THREE.Material>()
  /** Toon outline shells: hidden in the override display modes, which would draw them solid. */
  private hulls: THREE.Object3D[] = []
  /** The model's skinned meshes, whose cached bounds go stale whenever the pose or morphs change. */
  private skinned: THREE.SkinnedMesh[] = []
  private modelRadius = 1
  private selection: THREE.Box3Helper | null = null
  private selectionBox = new THREE.Box3()
  private selected: THREE.Mesh | null = null
  private pathTrace: PathTrace | null = null
  private ptOptions: PathTraceOptions
  private ptDirty = true
  /** Bumped on every geometry change, so a path tracer build knows whether it captured the latest. */
  private geometryVersion = 0
  private ptRebuildTimer: ReturnType<typeof setTimeout> | null = null
  private dforceUnsub: (() => void) | null = null
  private lastPt: PathTraceStats | null = null
  private building = false
  private resizeObserver: ResizeObserver
  private sizeLocked = false
  private timer = new THREE.Timer()
  private frames = 0
  private cpuAccum = 0
  private gpuMs: number | null = null
  private gpuResolving = false
  private lastStats = performance.now()
  private lastChange = performance.now()
  private lastAtlasCheck = 0
  private idleNow = false
  private tween: { from: THREE.Vector3; to: THREE.Vector3; fromTarget: THREE.Vector3; toTarget: THREE.Vector3; start: number; ms: number } | null = null
  private job: ImageJob | null = null
  private pendingCapture: ((blob: Blob | null) => void) | null = null
  private pointerDown: { x: number; y: number } | null = null
  private raycaster = new THREE.Raycaster()
  private unsubscribeEdits: () => void
  private disposed = false

  private constructor(
    readonly canvas: HTMLCanvasElement,
    renderer: THREE.WebGPURenderer,
    adapterInfo: string,
    private cb: ViewerCallbacks,
    ptOptions: PathTraceOptions,
  ) {
    this.renderer = renderer
    this.adapterInfo = adapterInfo
    this.ptOptions = { ...ptOptions }

    renderer.toneMapping = TONE_MAPS[this.raster.toneMap]
    renderer.toneMappingExposure = this.raster.exposure
    renderer.shadowMap.enabled = true
    renderer.shadowMap.type = THREE.PCFShadowMap
    renderer.setPixelRatio(this.pixelRatio())

    this.scene.add(this.modelRoot)
    this.modelRoot.name = 'Model'
    // swaps redraw through this callback. A swap or a budget change is not a new walk: a texture
    // that just started streaming shows up as a change to the tracked set.
    this.streamer = new TextureStreamer(renderer, this.camera, this.modelRoot, (t) =>
      this.requestRender({ shadows: !t || isAlphaMap(this.modelRoot, t), scene: false }),
    )
    // a source image (no cache, or a cache miss) and a downsize replace pixels the same way
    setTextureNotifier(() => this.requestRender({ scene: false }))
    this.lighting = new Lighting(this.scene)

    this.floor = new THREE.Mesh(
      new THREE.CircleGeometry(1, 96),
      // blended rather than hashed: a dithered fade over this much screen area shimmers
      new THREE.MeshStandardMaterial({ color: 0x5a5d62, roughness: 0.9, metalness: 0, alphaMap: radialAlpha(), transparent: true, depthWrite: false }),
    )
    this.floor.name = 'Floor'
    this.floor.rotation.x = -Math.PI / 2
    this.floor.receiveShadow = true
    this.floor.userData.helper = true
    this.floor.scale.setScalar(3)
    // the floor keeps its look in the clay, wireframe and normals display modes
    ;(this.floor.material as THREE.Material).allowOverride = false
    this.scene.add(this.floor)

    // 20 cells across, scaled to a round cell size in frame0()
    this.grid = new THREE.GridHelper(2, 20, 0x6b7380, 0x3d424b)
    this.grid.name = 'Grid'
    const gm = this.grid.material as THREE.Material
    gm.transparent = true
    gm.opacity = 0.7
    gm.depthWrite = false
    gm.allowOverride = false
    this.grid.userData.helper = true
    this.grid.userData.noTrace = true
    this.grid.visible = false
    this.scene.add(this.grid)

    this.camera.position.set(0, 1.4, 4)
    this.controls = new SmoothOrbitControls(this.camera, canvas)
    this.controls.enableDamping = true
    this.controls.target.set(0, 1, 0)
    this.controls.addEventListener('change', () => {
      if (this.cameraOptions.focusMode === 'target') this.camera.focusDistance = this.camera.position.distanceTo(this.controls.target)
      if (this.mode === 'pathtrace') this.pathTrace?.updateCamera()
      this.requestRender({ cameraOnly: true })
    })
    // grabbing the view cancels a view transition
    this.controls.addEventListener('start', () => (this.tween = null))
    this.applyCamera()
    this.controls.update()

    this.buildPipeline()

    this.resizeObserver = new ResizeObserver(() => this.resize())
    this.resizeObserver.observe(canvas.parentElement ?? canvas)
    this.resize()

    this.unsubscribeEdits = edits.on((e) => this.requestRender({
      shadows: movesShadows(e),
      // bone poses and clip seeks move joints, not which textures the streamer measures
      scene: e.type === 'pose' || e.type === 'animation' ? false : undefined,
    }))
    canvas.addEventListener('pointerdown', this.onPointerDown)
    canvas.addEventListener('pointerup', this.onPointerUp)
    this.loop = new FrameLoop(this.frame, { start: (run) => renderer.setAnimationLoop(run), stop: () => renderer.setAnimationLoop(null) }, IDLE_WAKE_MS)
    this.loop.start()
  }

  private loop: FrameLoop | undefined

  /** Creates the renderer. Throws a readable error when WebGPU isn't available. */
  static async create(canvas: HTMLCanvasElement, cb: ViewerCallbacks, pt: PathTraceOptions): Promise<Viewer> {
    if (!('gpu' in navigator) || !navigator.gpu) {
      throw new Error('WebGPU is not available in this webview. Update the Microsoft Edge WebView2 Runtime and your GPU driver.')
    }
    const adapter = await navigator.gpu.requestAdapter({ powerPreference: 'high-performance' })
    if (!adapter) throw new Error('No WebGPU adapter found. The GPU may be blocklisted or the driver too old.')
    const info = adapter.info
    const adapterInfo = [info?.vendor, info?.architecture, info?.description].filter(Boolean).join(' ') || 'unknown adapter'
    if (info?.isFallbackAdapter) console.warn('Running on a software (fallback) WebGPU adapter: performance will be poor.')

    // the path tracer's geometry and BVH buffers outgrow the 128 MB default binding size on large
    // scenes (the Office Lady set needs 161 MB); take what the adapter offers
    const requiredLimits = {
      maxStorageBufferBindingSize: adapter.limits.maxStorageBufferBindingSize,
      maxBufferSize: adapter.limits.maxBufferSize,
    }
    // GPU timestamps for the stats overlay: written per pass, read back only while it shows
    const renderer = new THREE.WebGPURenderer({ canvas, antialias: false, powerPreference: 'high-performance', alpha: false, requiredLimits, trackTimestamp: true })
    await renderer.init()
    const backend = (renderer.backend as { isWebGPUBackend?: boolean }).isWebGPUBackend ? 'WebGPU' : 'WebGL2 fallback'
    console.info(`[viewer] ${backend} on ${adapterInfo}`)
    const device = (renderer.backend as { device?: GPUDevice }).device
    const viewer = new Viewer(canvas, renderer, `${backend} · ${adapterInfo}`, cb, pt)
    device?.lost.then((l) => {
      if (!viewer.disposed) cb.onDeviceLost?.(`GPU device lost (${l.reason}): ${l.message}`)
    })
    return viewer
  }

  /**
   * Something changed the image: keep drawing until it settles again. Anything but a camera move
   * may have moved what casts shadows, so the shadow map is redrawn too, unless the caller says
   * the change can't (`shadows: false`; Lighting flags the map itself when the sun moves).
   * `scene: false` keeps the streamer's last walk: a bone pose, a texture swap, an image arriving.
   * Anything else (visibility, wear, materials) makes the next tick walk the scene again.
   */
  requestRender(opts: { cameraOnly?: boolean; shadows?: boolean; scene?: boolean } = {}) {
    this.lastChange = performance.now()
    // an idle view's loop is asleep between slow wake-ups: this change is drawn on the next frame
    this.loop?.wake()
    if (redrawsShadows(opts) && this.lighting) this.lighting.sun.shadow.needsUpdate = true
    if (!opts.cameraOnly && opts.scene !== false) this.streamer.noteSceneChange()
  }

  // ---------------------------------------------------------------- pipeline

  /**
   * Two graphs over the same scene. With AO, a pre-pass draws normals, depth and velocity first:
   * GTAO needs them before the lit pass, which reads the AO as it shades. Without AO, the lit pass
   * writes velocity itself and TRAA reads its depth, so the geometry is drawn once per frame.
   */
  private buildPipeline() {
    const { scene, camera, renderer } = this
    this.pipeline = new THREE.RenderPipeline(renderer)

    this.velocityPass = pass(scene, camera)
    this.velocityPass.setMRT(mrt({ output, velocity }))
    this.traaDirect = traa(this.velocityPass.getTextureNode('output'), this.velocityPass.getTextureNode('depth'), this.velocityPass.getTextureNode('velocity'), camera)
    this.traaDirect.useSubpixelCorrection = false

    const prePass = pass(scene, camera)
    prePass.name = 'Pre-Pass'
    prePass.transparent = false
    prePass.setMRT(mrt({ output: packNormalToRGB(normalView), velocity }))
    prePass.getTexture('output').type = THREE.UnsignedByteType
    const prePassNormal = sample((uv) => unpackRGBToNormal(prePass.getTextureNode().sample(uv)))
    const prePassDepth = prePass.getTextureNode('depth')
    const prePassVelocity = prePass.getTextureNode('velocity')

    this.scenePass = pass(scene, camera)
    this.aoPass = ao(prePassDepth, prePassNormal, camera)
    this.aoPass.resolutionScale = 0.5
    this.aoPass.samples.value = 16
    this.aoPass.thickness.value = 1
    this.aoContext = builtinAOContext(this.aoPass.getTextureNode().sample(screenUV).r)
    this.traaPass = traa(this.scenePass, prePassDepth, prePassVelocity, camera)
    this.traaPass.useSubpixelCorrection = false
    this.applyRaster()
  }

  private applyRaster() {
    const r = this.raster
    // AO darkens creases of lit surfaces; wireframe and normals have none
    const aoOn = r.ao && (this.view.display === 'shaded' || this.view.display === 'clay')
    this.scenePass.contextNode = aoOn ? this.aoContext : null
    this.scenePass.needsUpdate = true
    this.aoPass.radius.value = r.aoRadius * this.modelScale()
    this.aoPass.scale.value = r.aoIntensity
    this.scenePass.options.samples = r.taa ? 0 : 4
    // the pre-pass graph only when AO needs it; TRAA alone reads the lit pass's depth and velocity
    this.pipeline.outputNode = r.taa ? (aoOn ? this.traaPass : this.traaDirect) : this.scenePass
    this.pipeline.needsUpdate = true
    this.renderer.toneMapping = TONE_MAPS[r.toneMap]
    this.renderer.toneMappingExposure = r.exposure
    this.lighting.sun.castShadow = r.shadows
    this.floor.visible = r.floor
    this.requestRender()
  }

  setRaster(patch: Partial<RasterOptions>) {
    const floorChanged = patch.floor !== undefined && patch.floor !== this.raster.floor
    Object.assign(this.raster, patch)
    this.applyRaster()
    if (floorChanged) this.invalidateGeometry()
    // exposure and tone mapping are applied by the renderer in both modes
    if (this.mode === 'pathtrace' && (patch.toneMap || patch.exposure !== undefined)) this.pathTrace?.reset()
  }

  /** Model bounding radius relative to a 1.7 m figure; scales AO radius for tiny or huge models. */
  private modelScale(): number {
    return this.model ? Math.max(0.05, this.modelRadius / 0.9) : 1
  }

  // ---------------------------------------------------------------- viewport display

  private pixelRatio(): number {
    return this.view.pixelRatio > 0 ? this.view.pixelRatio : Math.min(window.devicePixelRatio, 2)
  }

  setView(patch: Partial<ViewOptions>) {
    Object.assign(this.view, patch)
    this.applyView()
  }

  private applyView() {
    const v = this.view
    this.scene.overrideMaterial = v.display === 'shaded' ? null : this.overrideMaterial(v.display)
    this.grid.visible = v.grid
    if (this.selection) this.selection.visible = this.mode === 'raster' && v.selectionBox
    if (this.pixelRatio() !== this.renderer.getPixelRatio()) {
      this.renderer.setPixelRatio(this.pixelRatio())
      this.resize()
    }
    this.applyRaster()
  }

  private overrideMaterial(mode: DisplayMode): THREE.Material {
    let m = this.overrides.get(mode)
    if (!m) {
      // double-sided: figures have open meshes and single-sided hair cards
      if (mode === 'clay') m = new THREE.MeshStandardNodeMaterial({ color: 0xbab5ae, roughness: 0.6, metalness: 0, side: THREE.DoubleSide })
      else if (mode === 'wireframe') m = new THREE.MeshBasicNodeMaterial({ color: 0xa8bdd6, wireframe: true })
      else m = new THREE.MeshNormalNodeMaterial({ side: THREE.DoubleSide })
      this.overrides.set(mode, m)
    }
    return m
  }

  // ---------------------------------------------------------------- camera

  setCamera(patch: Partial<CameraOptions>) {
    Object.assign(this.cameraOptions, patch)
    this.applyCamera()
    // listeners (path tracer, RTX) pick up lens and focus changes from the change event
    this.controls.dispatchEvent({ type: 'change' })
  }

  private applyCamera() {
    const c = this.cameraOptions
    const ctl = this.controls
    ctl.rotateSpeed = c.rotateSpeed
    ctl.zoomSpeed = c.zoomSpeed
    ctl.panSpeed = c.panSpeed
    ctl.enableDamping = c.damping
    ctl.zoomToCursor = c.zoomToCursor
    ctl.autoRotate = c.autoRotate
    ctl.autoRotateSpeed = c.autoRotateSpeed
    const cam = this.camera
    cam.setFocalLength(c.focalLength)
    cam.fStop = c.dof ? c.fStop : PINHOLE_FSTOP
    cam.apertureBlades = c.apertureBlades
    cam.focusDistance = c.focusMode === 'target' ? cam.position.distanceTo(ctl.target) : c.focusDistance
  }

  /** Distance from the camera to the orbit target. */
  get targetDistance(): number {
    return this.camera.position.distanceTo(this.controls.target)
  }

  /** Smoothly moves the camera to a named view around the current target, keeping the distance. */
  viewFrom(name: ViewName) {
    const dir = new THREE.Vector3(...VIEW_DIRECTIONS[name]).normalize()
    const target = this.controls.target.clone()
    this.animateTo(target.clone().addScaledVector(dir, this.targetDistance), target)
  }

  /** Smoothly moves the camera to `position`, looking at `target`. */
  animateTo(position: THREE.Vector3, target: THREE.Vector3, ms = 300) {
    // drop any leftover damping motion, which would otherwise carry on after the move
    const damping = this.controls.enableDamping
    this.controls.enableDamping = false
    this.controls.update()
    this.controls.enableDamping = damping
    this.tween = { from: this.camera.position.clone(), to: position.clone(), fromTarget: this.controls.target.clone(), toTarget: target.clone(), start: performance.now(), ms }
    this.requestRender({ cameraOnly: true })
  }

  private stepTween() {
    const t = this.tween
    if (!t) return
    const k = Math.min(1, (performance.now() - t.start) / t.ms)
    const e = 1 - (1 - k) ** 3
    // orbit around the target rather than cutting through the model
    const target = t.fromTarget.clone().lerp(t.toTarget, e)
    const a = t.from.clone().sub(t.fromTarget)
    const b = t.to.clone().sub(t.toTarget)
    const dist = THREE.MathUtils.lerp(a.length(), b.length(), e)
    const q = new THREE.Quaternion().setFromUnitVectors(a.normalize(), b.normalize())
    const dir = a.applyQuaternion(new THREE.Quaternion().slerp(q, e))
    this.controls.target.copy(target)
    this.camera.position.copy(target).addScaledVector(dir, dist)
    if (k >= 1) this.tween = null
  }

  getCameraState(): Omit<CameraBookmark, 'name'> {
    return {
      position: this.camera.position.toArray() as [number, number, number],
      target: this.controls.target.toArray() as [number, number, number],
      focalLength: this.cameraOptions.focalLength,
    }
  }

  /** Restores a bookmark; the lens changes at once, the position animates. */
  setCameraState(s: Omit<CameraBookmark, 'name'>) {
    if (s.focalLength !== this.cameraOptions.focalLength) this.setCamera({ focalLength: s.focalLength })
    this.animateTo(new THREE.Vector3(...s.position), new THREE.Vector3(...s.target))
  }

  /** Distance along the view axis to the centre of the selected mesh, or null with nothing selected. */
  selectionDistance(): number | null {
    if (!this.selected) return null
    this.modelRoot.updateMatrixWorld()
    const c = meshBox(this.selected, new THREE.Box3(), FRAMING_SAMPLES).getCenter(new THREE.Vector3())
    const fwd = this.camera.getWorldDirection(new THREE.Vector3())
    return Math.max(0.01, c.sub(this.camera.position).dot(fwd))
  }

  // ---------------------------------------------------------------- model

  /** The model is a DAZ scene that lights itself (Iray "Scene Only"): the path tracers drop the environment and sun. */
  get sceneLightsOnly(): boolean {
    return this.model?.lighting?.environmentMode === 3
  }

  setModel(model: LoadedModel | null) {
    this.select(null)
    this.dforceUnsub?.()
    this.dforceUnsub = null
    this.model?.wardrobe?.dforce.cancel()
    if (this.model) {
      this.modelRoot.remove(this.model.root)
      this.animator.setModel(null, [])
      disposeObject(this.model.root)
    }
    this.model = model
    this.releasePathTrace()
    this.collectParts()
    if (model) {
      this.modelRoot.add(model.root)
      this.animator.setModel(model.root, model.animations)
      model.morphs.onChange = (meshes) => {
        this.invalidateGeometry()
        edits.emit({ type: 'morph', meshes })
      }
      // seek and stop move the pose without a frame of playback
      this.animator.onCommand = () => {
        this.poseChanged()
        edits.emit({ type: 'animation' })
      }
      if (model.rig) {
        const rig = model.rig
        rig.onChange = (bones) => {
          this.invalidateGeometry({ scene: false })
          edits.emit({ type: 'pose', bones })
        }
        // a body shape moved the joint centres: every skin re-binds there, worn items' too, and
        // the RTX copy gets the new inverse bind matrices (its bones follow as a pose edit)
        rig.onRest = () => {
          rig.rebind(this.skinned)
          this.invalidateGeometry()
          edits.emit({ type: 'skins', meshes: [...this.skinned] })
        }
      }
      if (model.wardrobe) {
        const dforce = model.wardrobe.dforce
        dforce.playing = () => this.animator.state.playing
        this.dforceUnsub = edits.on((e) => {
          if (e.type === 'pose' || e.type === 'morph' || e.type === 'added' || e.type === 'skins') dforce.poke()
          else if (e.type === 'animation') {
            if (this.animator.state.playing) dforce.cancel()
            else dforce.poke()
          }
        })
        dforce.poke()
      }
      this.frame0()
    }
    this.invalidateGeometry()
  }

  /**
   * Objects were added to or removed from the model (worn items) or got new materials. `changes`
   * are what listeners are told: a fresh export by default, or just which objects came and went.
   */
  sceneChanged(changes: Edit[] = [{ type: 'structure' }]) {
    let top: THREE.Object3D | null = this.selected
    while (top?.parent) top = top.parent
    if (top && top !== this.scene) this.select(null)
    this.collectParts()
    this.invalidateGeometry()
    for (const e of changes) edits.emit(e)
  }

  private collectParts() {
    this.hulls = []
    this.skinned = []
    this.model?.root.traverse((o) => {
      if (o.userData.outlineHull) this.hulls.push(o)
      if ((o as THREE.SkinnedMesh).isSkinnedMesh) this.skinned.push(o as THREE.SkinnedMesh)
    })
    for (const m of this.skinned) dropBounds(m)
  }

  /** The pose or the vertices moved: drops the skinned meshes' cached bounds and refits the selection box. */
  private poseChanged() {
    for (const m of this.skinned) dropBounds(m)
    // a slider drag changes the pose several times a frame (the morph, the formulas it drives,
    // the bones): the box is fitted once, before the frame is drawn
    this.selectionStale = true
  }

  private selectionStale = false

  /** Frames the camera, floor, grid, sun and AO radius to the visible part of the current model. */
  frame0() {
    const box = visibleBox(this.modelRoot)
    if (box.isEmpty()) box.set(new THREE.Vector3(-0.5, 0, -0.5), new THREE.Vector3(0.5, 1, 0.5))
    const sphere = box.getBoundingSphere(new THREE.Sphere())
    const r = Math.max(sphere.radius, 0.01)
    this.modelRadius = r
    this.floor.position.set(sphere.center.x, box.min.y, sphere.center.z)
    this.floor.scale.setScalar(r * 3)
    // round cells, lines through the world origin, a hair above the floor so they don't z-fight
    const cell = niceStep((r * 3) / 10)
    this.grid.scale.setScalar(cell * 10)
    this.grid.position.set(Math.round(sphere.center.x / cell) * cell, box.min.y + r * 1e-3, Math.round(sphere.center.z / cell) * cell)
    // shadows can land anywhere on the floor
    this.lighting.fitTo(box, r * 3)
    this.fitCamera(box)
    this.applyRaster()
  }

  /** Points the camera at `box` from the three-quarter view, close enough to fill the frame. */
  fitCamera(box = visibleBox(this.modelRoot), animate = false) {
    const { target, position, dist, r } = this.fitPose(box, new THREE.Vector3(...VIEW_DIRECTIONS.threeQuarter).normalize())
    this.camera.near = Math.max(dist / 500, 0.001)
    this.camera.far = dist * 50
    this.camera.updateProjectionMatrix()
    this.controls.minDistance = r * 0.05
    this.controls.maxDistance = dist * 10
    if (animate) return this.animateTo(position, target)
    this.tween = null
    this.controls.target.copy(target)
    this.camera.position.copy(position)
    this.controls.update()
  }

  /** Frames the selected mesh from the current viewing direction; false with nothing selected. */
  frameSelection(): boolean {
    if (!this.selected) return false
    this.modelRoot.updateMatrixWorld()
    const box = meshBox(this.selected, new THREE.Box3(), FRAMING_SAMPLES)
    if (box.isEmpty()) return false
    const dir = this.camera.position.clone().sub(this.controls.target).normalize()
    const { target, position } = this.fitPose(box, dir)
    this.animateTo(position, target)
    return true
  }

  private fitPose(box: THREE.Box3, dir: THREE.Vector3) {
    const sphere = box.getBoundingSphere(new THREE.Sphere())
    const r = Math.max(sphere.radius, 0.01)
    // the narrower of the two fields of view, so tall figures fit portrait viewports too
    const vfov = THREE.MathUtils.degToRad(this.camera.fov)
    const hfov = 2 * Math.atan(Math.tan(vfov / 2) * this.camera.aspect)
    const dist = (r / Math.sin(Math.min(vfov, hfov) / 2)) * 1.05
    return { target: sphere.center.clone(), position: sphere.center.clone().addScaledVector(dir, dist), dist, r }
  }

  /** Geometry, pose, visibility or morphs changed: the path tracer must rebuild its BVHs. */
  invalidateGeometry(opts: { scene?: boolean } = {}) {
    this.ptDirty = true
    this.geometryVersion++
    this.poseChanged()
    this.requestRender({ scene: opts.scene })
    if (this.mode !== 'pathtrace') return
    if (this.ptRebuildTimer) clearTimeout(this.ptRebuildTimer)
    this.ptRebuildTimer = setTimeout(() => {
      this.ptRebuildTimer = null
      this.buildPathTrace()
    }, 250)
  }

  /** `shadows: false` when the edit can't reach the shadow pass (not opacity, cutout or sidedness). */
  materialsChanged(opts: { shadows?: boolean } = {}) {
    this.requestRender(opts)
    if (this.mode === 'pathtrace') this.pathTrace?.updateMaterials()
  }

  setLighting(patch: Partial<LightingState>) {
    this.lighting.set(patch)
    const keys = Object.keys(patch) as (keyof LightingState)[]
    const sun = keys.some((k) => SUN_KEYS.includes(k))
    this.lightingChanged({ environment: keys.some((k) => !SUN_KEYS.includes(k)), sun })
  }

  /**
   * The lighting changed: the environment, the sun, or (by default) both. The path tracer re-reads
   * only what changed: re-reading the environment rebuilds its sampling tables, which takes a
   * moment for a large HDRI, and a sun slider shouldn't pay for that on every step.
   */
  lightingChanged(what: { environment?: boolean; sun?: boolean } = { environment: true, sun: true }) {
    // a moved sun flags its own shadow map (Lighting.apply)
    this.requestRender({ shadows: false })
    if (this.mode !== 'pathtrace' || !this.pathTrace) return
    if (what.environment) this.pathTrace.updateEnvironment()
    if (what.sun) this.pathTrace.updateLights()
  }

  // ---------------------------------------------------------------- render modes

  setMode(mode: RenderMode) {
    if (mode === this.mode) return
    this.mode = mode
    this.requestRender()
    if (mode === 'pathtrace') {
      if (this.animator.state.playing) this.animator.pause()
      if (this.selection) this.selection.visible = false
      if (!this.pathTrace) this.pathTrace = new PathTrace(this.renderer, this.ptOptions)
      this.pathTrace.sceneLightsOnly = this.sceneLightsOnly
      if (this.ptDirty || !this.pathTrace.hasScene) this.buildPathTrace()
      else {
        this.pathTrace.updateEnvironment()
        this.pathTrace.updateLights()
        this.pathTrace.updateMaterials(true)
        this.pathTrace.updateCamera()
      }
    } else {
      if (this.selection) this.selection.visible = this.view.selectionBox
    }
  }

  setPathTraceOptions(patch: Partial<PathTraceOptions>) {
    const clean = Object.fromEntries(Object.entries(patch).filter(([, v]) => v !== undefined)) as Partial<PathTraceOptions>
    Object.assign(this.ptOptions, clean)
    this.pathTrace?.setOptions(clean)
    this.requestRender()
  }

  set ptPaused(v: boolean) {
    if (this.pathTrace) this.pathTrace.paused = v
    this.requestRender()
  }

  /**
   * Captures the scene for the path tracer. BVHs build in workers while the raster view keeps
   * drawing; geometry that changes meanwhile is captured again once the build is done.
   */
  private buildPathTrace() {
    if (!this.pathTrace) return
    if (this.building) return
    this.building = true
    this.cb.onBuilding?.(true)
    const version = this.geometryVersion
    // one frame so the "building" overlay paints before the baking
    requestAnimationFrame(async () => {
      try {
        if (this.disposed) return
        // the atlas takes the textures' pixels: a model shown before they arrived waits for them
        await texturesSettled()
        if (this.disposed) return
        this.pathTrace!.sceneLightsOnly = this.sceneLightsOnly
        if (await this.pathTrace!.setScene(this.scene, this.camera, () => !this.disposed)) this.ptDirty = this.geometryVersion !== version
      } catch (e) {
        console.error(e)
        this.mode = 'raster'
        this.cb.onModeForced?.('raster', `Path tracer failed: ${(e as Error).message}`)
      } finally {
        this.building = false
        this.requestRender()
        this.cb.onBuilding?.(false)
        // the pose or shape changed during the build: capture it again
        if (!this.disposed && this.ptDirty && this.mode === 'pathtrace') this.buildPathTrace()
      }
    })
  }

  /**
   * Lets go of the path tracer's capture of the model that just left: its baked meshes, BVHs and
   * atlas (which also counts against the texture budget). Switching to path tracing makes a new
   * one. Not while path tracing, which re-captures on its own, nor during a build, which holds it.
   */
  private releasePathTrace() {
    if (!this.pathTrace || this.building || this.mode === 'pathtrace') return
    this.pathTrace.dispose()
    this.pathTrace = null
    this.lastPt = null
    this.ptDirty = true
  }

  /** The path tracer has nothing left to do: target reached and denoised, or paused. */
  private ptSettled(): boolean {
    const s = this.lastPt
    if (!s || !this.pathTrace) return false
    if (this.pathTrace.paused) return true
    const target = this.ptOptions.targetSamples
    return target > 0 && s.samples >= target && (!this.ptOptions.denoise || s.denoised)
  }

  // ---------------------------------------------------------------- frame loop

  /**
   * Whether to draw this frame. `settled` says the current mode has converged on its own.
   * Once the view is idle, nothing is drawn until `requestRender`: texture arrivals announce
   * themselves, so there is no heartbeat frame.
   */
  private shouldDraw(now: number, settled: boolean): boolean {
    if (this.job || this.pendingCapture || this.tween || !this.view.idle || !settled || now - this.lastChange < IDLE_DELAY_MS) {
      this.idleNow = false
      return true
    }
    this.idleNow = true
    return false
  }

  private renderRaster() {
    // the override materials would draw outline shells as solid shells around the model
    const hidden = this.scene.overrideMaterial ? this.hulls.filter((h) => h.visible) : []
    for (const h of hidden) h.visible = false
    try {
      this.pipeline.render()
    } finally {
      for (const h of hidden) h.visible = true
    }
  }

  /** One frame. Returns whether the view is idle, so the loop can step aside (frameLoop.ts). */
  private frame = (): boolean => {
    if (this.disposed) return true
    // shouldDraw says so again when this frame finds the view still
    this.idleNow = false
    this.timer.update()
    const dt = Math.min(this.timer.getDelta(), 0.1)
    this.stepTween()
    this.controls.update(dt)
    const now = performance.now()
    // texture levels follow the shared camera in every mode; a real-time image export first has
    // them raised for its own size, then renders with them held still
    if (!this.job || this.job.streamingSince !== null) this.streamer.tick(now)
    if (this.selectionStale) {
      this.selectionStale = false
      this.updateSelectionBox()
    }
    // under the RTX view nothing is drawn here, but the animation clock keeps the timeline live
    if (this.suspended) {
      if (this.animator.update(dt)) this.poseChanged()
      return false
    }

    const drawStart = performance.now()
    let drawn = false
    if (this.mode === 'pathtrace' && this.pathTrace?.hasScene && !this.building) {
      // the camera settled where the atlas lacks detail the view needs (a close-up): repack it
      if (!this.job && now - this.lastChange > ATLAS_SETTLE_MS && now - this.lastAtlasCheck > 250) {
        this.lastAtlasCheck = now
        if (atlasNeedsMoreDetail()) this.pathTrace.updateMaterials(true)
      }
      if (this.animator.state.playing) {
        this.mode = 'raster'
        this.ptDirty = true
        this.requestRender()
        this.cb.onModeForced?.('raster', 'Animation playback uses the raster renderer')
      } else if (this.shouldDraw(now, this.ptSettled())) {
        const s = this.pathTrace.render()
        this.lastPt = s
        this.cb.onPathTrace?.(s)
        drawn = true
      }
    }
    if (this.mode === 'raster' || this.building || !this.pathTrace?.hasScene) {
      if (this.animator.update(dt)) {
        this.ptDirty = true
        this.poseChanged()
        // playback is a bone pose: the picture changes, the texture targets do not
        this.requestRender({ scene: false })
      }
      if (this.shouldDraw(now, true)) {
        this.renderRaster()
        drawn = true
      }
    }

    // same task as the render, so the WebGPU canvas texture is still readable
    if (drawn && this.job) this.tickJob(now)
    if (drawn && this.pendingCapture) {
      const done = this.pendingCapture
      this.pendingCapture = null
      this.canvas.toBlob((b) => done(b), 'image/png')
    }

    if (drawn) {
      this.frames++
      this.cpuAccum += performance.now() - drawStart
    }
    if (now - this.lastStats > 500) {
      const fps = (this.frames * 1000) / (now - this.lastStats)
      const cpuMs = this.frames ? this.cpuAccum / this.frames : 0
      this.cb.onFrame?.({ fps, cpuMs, gpuMs: this.view.stats ? this.gpuMs : null, idle: this.idleNow, textures: this.streamer.stats() })
      if (this.view.stats) this.resolveGpuTime()
      this.frames = 0
      this.cpuAccum = 0
      this.lastStats = now
    }
    return this.idleNow
  }

  /**
   * Reads back the GPU time of the last frame drawn, for the next stats report: its render passes
   * (the raster pipeline's, the path tracer's display) plus its compute passes (path tracing). A
   * read-back waits for the GPU to finish what was queued before it; until it does, the report
   * keeps the last value.
   */
  private resolveGpuTime() {
    if (this.gpuResolving || !(this.renderer.backend as { trackTimestamp?: boolean }).trackTimestamp) return
    this.gpuResolving = true
    Promise.all([this.renderer.resolveTimestampsAsync(THREE.TimestampQuery.RENDER), this.renderer.resolveTimestampsAsync(THREE.TimestampQuery.COMPUTE)])
      .then(([render, compute]) => {
        if (render !== undefined || compute !== undefined) this.gpuMs = (render ?? 0) + (compute ?? 0)
      })
      .catch(() => {})
      .finally(() => (this.gpuResolving = false))
  }

  /** PNG of the next frame, at canvas resolution. */
  capture(): Promise<Blob | null> {
    this.loop?.wake()
    return new Promise((resolve) => (this.pendingCapture = resolve))
  }

  // ---------------------------------------------------------------- image export

  /** Largest image side the GPU can render. */
  get maxImageSize(): number {
    const device = (this.renderer.backend as { device?: GPUDevice }).device
    return Math.min(device?.limits.maxTextureDimension2D ?? 8192, 16384)
  }

  /**
   * Renders the current view at `width` × `height`, independent of the viewport, and encodes it.
   * Raster renders until TRAA has converged; path tracing renders to the target sample count and
   * waits for the denoiser. Helpers (grid, selection box) are left out. The canvas shows the
   * render stretched while it runs.
   */
  async renderImage(req: ImageRequest): Promise<Blob> {
    if (this.suspended) throw new Error('The RTX renderer is showing; save its frame instead')
    if (this.job) throw new Error('An image is already being rendered')
    const max = this.maxImageSize
    const w = THREE.MathUtils.clamp(Math.round(req.width), 16, max)
    const h = THREE.MathUtils.clamp(Math.round(req.height), 16, max)
    // a model is shown before its textures arrive; the image waits for them
    req.onProgress?.(0, 'Loading textures')
    await texturesSettled()
    if (this.job) throw new Error('An image is already being rendered')
    const prevRatio = this.renderer.getPixelRatio()
    const helpers = [this.grid, this.selection].filter((o): o is NonNullable<typeof o> => !!o && o.visible)
    this.sizeLocked = true
    try {
      for (const o of helpers) o.visible = false
      this.renderer.setPixelRatio(1)
      this.renderer.setSize(w, h, false)
      this.setAspect(w / h)
      this.requestRender()
      return await new Promise<Blob>((resolve, reject) => {
        if (req.signal?.aborted) return reject(new DOMException('Export cancelled', 'AbortError'))
        req.signal?.addEventListener('abort', () => reject(new DOMException('Export cancelled', 'AbortError')), { once: true })
        this.job = { req, streamingSince: this.mode === 'pathtrace' ? null : performance.now(), frames: 0, doneAt: 0, capturing: false, resolve, reject }
      })
    } finally {
      this.job = null
      for (const o of helpers) o.visible = true
      this.sizeLocked = false
      this.renderer.setPixelRatio(prevRatio)
      this.resize()
    }
  }

  private tickJob(now: number) {
    const job = this.job!
    if (job.capturing) return
    let ready = false
    if (this.mode === 'pathtrace') {
      // the raster fallback draws while the tracer builds its scene; that's not the image
      if (this.building || !this.pathTrace?.hasScene || !this.lastPt) return
      const s = this.lastPt
      const target = this.ptOptions.targetSamples
      if (target <= 0) {
        job.req.onProgress?.(0, `${s.samples} samples (no target set)`)
        return
      }
      const converged = s.samples >= target && (!this.ptOptions.denoise || s.denoised)
      if (converged && !job.doneAt) job.doneAt = now
      ready = converged && now - job.doneAt >= EXPORT_DENOISE_SETTLE_MS
      job.req.onProgress?.(Math.min(1, s.samples / target), s.denoising ? 'Denoising' : `${s.samples} / ${target} samples`)
    } else {
      if (job.streamingSince !== null) {
        if (!this.streamer.ready(job.streamingSince)) {
          job.req.onProgress?.(0, 'Loading textures')
          return
        }
        job.streamingSince = null
      }
      job.frames++
      ready = job.frames >= EXPORT_RASTER_FRAMES
      job.req.onProgress?.(job.frames / EXPORT_RASTER_FRAMES, 'Rendering')
    }
    if (!ready) return
    job.capturing = true
    this.canvas.toBlob((b) => (b ? job.resolve(b) : job.reject(new Error('Could not encode the image'))), job.req.type, job.req.quality)
  }

  private setAspect(aspect: number) {
    this.camera.aspect = aspect
    // the lens stays the same; the field of view follows the frame's long edge
    this.camera.setFocalLength(this.cameraOptions.focalLength)
    if (this.mode === 'pathtrace') this.pathTrace?.updateCamera()
    this.requestRender({ cameraOnly: true })
  }

  private resize() {
    if (this.sizeLocked) return
    const host = this.canvas.parentElement ?? this.canvas
    const w = Math.max(1, host.clientWidth)
    const h = Math.max(1, host.clientHeight)
    this.renderer.setSize(w, h, false)
    this.setAspect(w / h)
  }

  // ---------------------------------------------------------------- selection

  private onPointerDown = (e: PointerEvent) => {
    this.pointerDown = { x: e.clientX, y: e.clientY }
  }

  private onPointerUp = (e: PointerEvent) => {
    const d = this.pointerDown
    this.pointerDown = null
    if (!d || e.button !== 0 || Math.hypot(e.clientX - d.x, e.clientY - d.y) > 4) return
    const rect = this.canvas.getBoundingClientRect()
    const ndc = new THREE.Vector2(((e.clientX - rect.left) / rect.width) * 2 - 1, -((e.clientY - rect.top) / rect.height) * 2 + 1)
    this.raycaster.setFromCamera(ndc, this.camera)
    // a hidden group hides everything under it, though its meshes keep visible = true
    const shown: THREE.Mesh[] = []
    this.modelRoot.traverseVisible((o) => {
      if ((o as THREE.Mesh).isMesh) shown.push(o as THREE.Mesh)
    })
    // posed figures are tested at their pose without skinning every vertex per triangle (pick.ts)
    const hit = pick(this.raycaster, shown)
    if (this.pickFocus) {
      const done = this.pickFocus
      this.pickFocus = null
      // depth along the view axis: both path tracers focus on a plane
      if (hit) done(Math.max(0.01, hit.point.clone().sub(this.camera.position).dot(this.camera.getWorldDirection(new THREE.Vector3()))))
      return
    }
    const mesh = (hit?.object as THREE.Mesh) ?? null
    this.select(mesh)
    this.cb.onSelect?.(mesh)
  }

  select(mesh: THREE.Mesh | null) {
    this.selected = mesh
    if (this.selection) {
      this.scene.remove(this.selection)
      this.selection.dispose()
      this.selection = null
    }
    if (mesh) {
      this.selection = new THREE.Box3Helper(this.selectionBox, 0x4da3ff)
      this.selection.userData.noTrace = true
      ;(this.selection.material as THREE.Material).allowOverride = false
      this.selection.visible = this.mode === 'raster' && this.view.selectionBox
      this.scene.add(this.selection)
      this.updateSelectionBox()
    }
    // the outline casts no shadow
    this.requestRender({ shadows: false })
  }

  /** Fits the selection box to the selected mesh's current pose, from a vertex sample when the pose is new. */
  private updateSelectionBox() {
    if (!this.selection || !this.selected) return
    this.modelRoot.updateMatrixWorld()
    meshBox(this.selected, this.selectionBox, SELECTION_BOX_SAMPLES)
  }

  get selectedMesh() {
    return this.selected
  }

  dispose() {
    this.disposed = true
    this.loop?.stop()
    this.resizeObserver.disconnect()
    this.unsubscribeEdits()
    this.canvas.removeEventListener('pointerdown', this.onPointerDown)
    this.canvas.removeEventListener('pointerup', this.onPointerUp)
    if (this.ptRebuildTimer) clearTimeout(this.ptRebuildTimer)
    this.job?.reject(new Error('Viewer closed'))
    this.setModel(null)
    setTextureNotifier(null)
    this.streamer.dispose()
    this.pathTrace?.dispose()
    this.controls.dispose()
    this.lighting.dispose()
    for (const m of this.overrides.values()) m.dispose()
    this.grid.geometry.dispose()
    ;(this.grid.material as THREE.Material).dispose()
    this.pipeline.dispose()
    this.renderer.dispose()
  }
}
