// Progressive path tracing on top of three-gpu-pathtracer's WebGPU backend. This is the only
// module that imports the package, so upstream API churn stays contained here.
//
// The tracer gets a proxy scene rather than the live one: skinned and morphed meshes are baked
// into static world-space geometry at their current pose (upstream skinned support ignores
// morph targets), helpers are left out, and materials are shared by reference so material
// edits only need `updateMaterials()`. A bake, with its BVH, is kept for the next capture while
// its mesh's pose, shape and place stay the same: hiding an item or moving a prop rebuilds
// only what moved.
//
// Textures from the compressed cache go into the tracer's atlas at the detail the view needs
// (TextureStreamer.atlasTexture), not all that the real-time view has loaded: the atlas is
// uncompressed, four times their size.

import * as THREE from 'three/webgpu'
import { WebGPUPathTracer, OIDNDenoiser, FSRUpscaler } from 'three-gpu-pathtracer/webgpu'
import { AtlasTexture } from 'three-gpu-pathtracer/src/webgpu/AtlasTexture.js'
import { atlasTexture, releaseAtlasTextures, setHeldElsewhere } from './TextureStreamer'
import { withPhysicalEmission } from '../loaders/dson/emission'
import { buildBvhs, bakeMesh, bakeKey, sameKey } from '../workers/bvh'
import { initUNetFromURL } from 'oidn-web'
import { Upscaler } from '@pmndrs/upscaler'

export interface PathTraceStats {
  samples: number
  target: number
  seconds: number
  samplesPerSecond: number
  denoising: boolean
  denoised: boolean
}

export interface PathTraceOptions {
  maxBounces: number
  targetSamples: number
  renderScale: number
  denoise: boolean
}


// every atlas the tracer packs (scene textures, IES profiles) gets cached textures at view size
const packTextures = AtlasTexture.prototype.setTextures
AtlasTexture.prototype.setTextures = function (renderer, textures) {
  packTextures.call(this, renderer, textures.map(atlasTexture))
}

function hasActiveMorphs(mesh: THREE.Mesh): boolean {
  const inf = mesh.morphTargetInfluences
  return !!inf && inf.some((v) => v !== 0)
}

/**
 * The position version and index a live geometry's BVH was built for. Kept here rather than in
 * userData, which exporters serialize.
 */
const bvhBuiltFor = new WeakMap<THREE.BufferGeometry, { version: number; index: THREE.BufferAttribute | null }>()

/** A deformed mesh baked for the tracer, and what it was baked from. */
interface Bake {
  geometry: THREE.BufferGeometry
  source: THREE.BufferGeometry
  index: THREE.BufferAttribute | null
  key: Float64Array
}

export class PathTrace {
  private pt: WebGPUPathTracer
  private denoiser: OIDNDenoiser
  private upscaler: FSRUpscaler
  private proxy = new THREE.Scene()
  /** The current capture's bakes, by the mesh they came from. */
  private bakes = new Map<THREE.Mesh, Bake>()
  private source: THREE.Scene | null = null
  private camera: THREE.Camera | null = null
  private opts: PathTraceOptions
  private stats: PathTraceStats = { samples: 0, target: 0, seconds: 0, samplesPerSecond: 0, denoising: false, denoised: false }
  private measuring = false
  private lastMeasure = 0
  private materialTimer: ReturnType<typeof setTimeout> | null = null
  private lastFrame = 0
  private lastRateTime = 0
  private frameAvg = 16
  /** Bumped whenever accumulation restarts, so a sample count measured before it is dropped. */
  private generation = 0
  /**
   * The scene lights itself (Iray "Scene Only", a night interior): no environment or sun, only
   * its emitters. Takes effect on the next build or environment update.
   */
  sceneLightsOnly = false

  /**
   * Tracer iterations per displayed frame. The wavefront backend advances every path by one
   * bounce per iteration, and the display caps us at its refresh rate, so a single iteration per
   * frame leaves an RTX-class GPU mostly idle (~10 spp/s at 1080p). This grows while frames stay
   * fast and backs off when they slow, keeping the UI around 30 fps or better.
   */
  private iterations = 2
  static readonly MAX_ITERATIONS = 64

  constructor(
    private renderer: THREE.WebGPURenderer,
    opts: PathTraceOptions,
  ) {
    this.opts = { ...opts }
    this.pt = this.createTracer()

    const base = document.baseURI
    this.denoiser = new OIDNDenoiser({
      initUNetFromURL,
      auxWeightsUrl: new URL('oidn/rt_hdr_alb_nrm.tza', base).href,
      colorWeightsUrl: new URL('oidn/rt_hdr.tza', base).href,
    })
    this.upscaler = new FSRUpscaler({ Upscaler })
    this.upscaler.sharpness = 0.8
  }

  private createTracer(): WebGPUPathTracer {
    const pt = new WebGPUPathTracer(this.renderer)
    pt.filterGlossyFactor = 0.5
    pt.clampIndirect = 10
    pt.minSamples = 1
    pt.renderDelay = 100
    pt.fadeDuration = 250
    pt.dynamicLowRes = true
    pt.lowResScale = 0.25
    // one path slot per pixel: throughput is scaled with iterations instead
    pt.frameBudget = 1 << 23
    return pt
  }

  get hasScene() {
    return this.source !== null
  }

  setOptions(patch: Partial<PathTraceOptions>) {
    const o = Object.assign(this.opts, patch)
    if (patch.maxBounces !== undefined) {
      this.pt.maxBounces = o.maxBounces
      this.pt.maxTransparentBounces = Math.max(8, o.maxBounces)
    }
    if (patch.targetSamples !== undefined) this.pt.maxSamples = o.targetSamples
    if (patch.renderScale !== undefined) {
      this.pt.renderScale = o.renderScale
      if (this.source) this.pt.setUpscaler(o.renderScale < 0.999 ? this.upscaler : null)
    }
    if (patch.denoise !== undefined && this.source) this.pt.setDenoiser(o.denoise ? this.denoiser : null)
  }

  /**
   * Captures the scene. Skinned and morphed meshes are baked at their current pose here; the BVHs
   * build in workers meanwhile the page keeps drawing, and the tracer swaps over when they are
   * done. Resolves false when `current` says the result is no longer wanted.
   */
  async setScene(scene: THREE.Scene, camera: THREE.Camera, current: () => boolean = () => true): Promise<boolean> {
    scene.updateMatrixWorld(true)
    const proxy = new THREE.Scene()
    const bakes = new Map<THREE.Mesh, Bake>()
    const fresh: THREE.BufferGeometry[] = []
    await this.buildProxy(scene, proxy, bakes, fresh)
    const geometries: THREE.BufferGeometry[] = []
    proxy.traverse((o) => {
      if ((o as THREE.Mesh).isMesh) geometries.push((o as THREE.Mesh).geometry)
    })
    // a kept bake has its BVH already
    await buildBvhs(geometries)
    if (!current()) {
      fresh.forEach((g) => g.dispose())
      return false
    }
    if (this.source) {
      // Upstream setScene() is meant to be called once; calling it again after the mesh set
      // changes overruns its storage buffers ("offset is out of bounds"). Start from a fresh
      // tracer, detaching the denoiser and upscaler first so dispose() doesn't free them.
      this.pt.setDenoiser(null)
      this.pt.setUpscaler(null)
      this.pt.dispose()
      this.pt = this.createTracer()
    }
    // the previous capture's bakes this one doesn't keep
    for (const [mesh, b] of this.bakes) if (bakes.get(mesh) !== b) b.geometry.dispose()
    this.bakes = bakes
    this.proxy = proxy
    this.source = scene
    this.camera = camera
    this.copyLights()
    this.copyEnvironment()
    // emitters at their physical brightness while the tracer reads the materials
    withPhysicalEmission(scene, () => this.pt.setScene(this.proxy, camera))
    const o = this.opts
    this.pt.maxBounces = o.maxBounces
    this.pt.maxTransparentBounces = Math.max(8, o.maxBounces)
    this.pt.maxSamples = o.targetSamples
    this.pt.renderScale = o.renderScale
    this.pt.setDenoiser(o.denoise ? this.denoiser : null)
    this.pt.setUpscaler(o.renderScale < 0.999 ? this.upscaler : null)
    this.stats = { ...this.stats, samples: 0, seconds: 0, denoised: false }
    this.generation++
    this.reportAtlas()
    return true
  }

  /** The atlas is uncompressed RGBA8 pages; its memory counts against the texture budget. */
  private reportAtlas() {
    const a = this.pt.textureAtlas
    setHeldElsewhere('pathtracer', a ? a.width * a.height * a.pageCount * 4 : 0)
  }

  /** Accumulation restarted: the measured sample count no longer applies. */
  private restarted() {
    this.generation++
    this.stats.samples = 0
    this.stats.samplesPerSecond = 0
  }

  updateCamera() {
    if (!this.source) return
    this.pt.updateCamera()
    this.restarted()
    // camera moves want snappy low-res previews, not deep queues of work
    this.iterations = Math.min(this.iterations, 4)
  }

  /** Debounced: material sliders fire continuously, and each update re-uploads the atlas. */
  updateMaterials(immediate = false) {
    if (!this.source) return
    if (this.materialTimer) clearTimeout(this.materialTimer)
    const run = () => {
      this.materialTimer = null
      withPhysicalEmission(this.source!, () => this.pt.updateMaterials())
      this.reportAtlas()
      this.restarted()
    }
    if (immediate) run()
    else this.materialTimer = setTimeout(run, 80)
  }

  updateEnvironment() {
    if (!this.source) return
    this.copyEnvironment()
    this.pt.updateEnvironment()
    this.restarted()
  }

  updateLights() {
    if (!this.source) return
    this.copyLights()
    this.pt.updateLights()
    this.restarted()
  }

  reset() {
    this.pt.reset()
    this.restarted()
  }

  set paused(v: boolean) {
    this.pt.pause = v
  }

  get paused() {
    return this.pt.pause
  }

  render(): PathTraceStats {
    const now = performance.now()
    if (this.lastFrame) {
      const dt = Math.min(now - this.lastFrame, 200)
      this.frameAvg = this.frameAvg * 0.8 + dt * 0.2
      if (this.frameAvg < 22) this.iterations = Math.min(PathTrace.MAX_ITERATIONS, this.iterations + 1)
      else if (this.frameAvg > 34) this.iterations = Math.max(1, Math.floor(this.iterations * 0.75))
    }
    this.lastFrame = now
    const busy = !this.pt.pause && !(this.opts.targetSamples > 0 && this.stats.samples >= this.opts.targetSamples)
    const n = busy ? this.iterations : 1
    for (let i = 0; i < n; i++) this.pt.renderSample()
    if (!this.measuring && now - this.lastMeasure > 400) {
      this.measuring = true
      this.lastMeasure = now
      const generation = this.generation
      this.pt
        .getSampleCountsAsync()
        .then((c) => {
          // accumulation restarted while the count was read back: it describes the old image
          if (generation !== this.generation) return
          // live rate from successive measurements; upstream's figure averages in idle time
          const t = performance.now()
          const ds = c.min - this.stats.samples
          if (ds > 0 && this.lastRateTime) this.stats.samplesPerSecond = (ds * 1000) / (t - this.lastRateTime)
          else if (ds < 0 || c.min >= this.opts.targetSamples) this.stats.samplesPerSecond = 0
          this.lastRateTime = t
          this.stats.samples = c.min
        })
        .catch(() => {})
        .finally(() => (this.measuring = false))
    }
    const d = this.denoiser
    this.stats.target = this.opts.targetSamples
    this.stats.seconds = this.pt.getRenderTime() / 1000
    this.stats.denoising = this.opts.denoise && d.running
    this.stats.denoised = this.opts.denoise && d.complete
    return this.stats
  }

  dispose() {
    if (this.materialTimer) clearTimeout(this.materialTimer)
    setHeldElsewhere('pathtracer', 0)
    releaseAtlasTextures()
    // the tracer frees only what is attached to it: the denoiser and upscaler go separately
    this.pt.setDenoiser(null)
    this.pt.setUpscaler(null)
    this.pt.dispose()
    this.denoiser.dispose()
    this.upscaler.dispose()
    for (const b of this.bakes.values()) b.geometry.dispose()
    this.bakes.clear()
  }

  /**
   * The visible meshes of `source` into `proxy`, in scene order. Skinned and morphed ones are baked
   * at the current pose in the BVH workers, or keep the last capture's bake when nothing they read
   * changed; `bakes` gets them all, `fresh` the new ones. The pose is read now, synchronously.
   */
  private async buildProxy(source: THREE.Scene, proxy: THREE.Scene, bakes: Map<THREE.Mesh, Bake>, fresh: THREE.BufferGeometry[]) {
    const meshes: (THREE.Mesh | Promise<THREE.Mesh>)[] = []
    const visit = (o: THREE.Object3D) => {
      if (!o.visible || o.userData.noTrace) return
      const mesh = o as THREE.Mesh
      if (mesh.isMesh && mesh.geometry?.attributes.position) meshes.push(this.proxyMesh(mesh, bakes, fresh))
      o.children.forEach(visit)
    }
    source.children.forEach(visit)
    for (const m of await Promise.all(meshes)) proxy.add(m)
  }

  private proxyMesh(mesh: THREE.Mesh, bakes: Map<THREE.Mesh, Bake>, fresh: THREE.BufferGeometry[]): THREE.Mesh | Promise<THREE.Mesh> {
    const skinned = (mesh as THREE.SkinnedMesh).isSkinnedMesh
    if (skinned || hasActiveMorphs(mesh)) {
      const baked = (geometry: THREE.BufferGeometry) => {
        const out = new THREE.Mesh(geometry, mesh.material)
        out.name = mesh.name
        out.castShadow = mesh.castShadow
        return out
      }
      const key = bakeKey(mesh)
      const kept = this.bakes.get(mesh)
      if (kept && kept.source === mesh.geometry && kept.index === mesh.geometry.index && sameKey(kept.key, key)) {
        bakes.set(mesh, kept)
        return baked(kept.geometry)
      }
      const source = mesh.geometry, index = mesh.geometry.index
      return bakeMesh(mesh).then((geometry) => {
        bakes.set(mesh, { geometry, source, index, key })
        fresh.push(geometry)
        return baked(geometry)
      })
    }
    // The tracer caches a BVH on the geometry. CPU morphs rewrite positions in place, and hidden
    // polygons give it a new index, so drop the cache whenever either changed since it was built.
    const geo = mesh.geometry as THREE.BufferGeometry & { boundsTree?: unknown }
    const version = (geo.attributes.position as THREE.BufferAttribute).version
    const built = bvhBuiltFor.get(geo)
    if (!built || built.version !== version || built.index !== geo.index) {
      geo.boundsTree = undefined
      bvhBuiltFor.set(geo, { version, index: geo.index })
    }
    const out = new THREE.Mesh(mesh.geometry, mesh.material)
    out.name = mesh.name
    out.matrixAutoUpdate = false
    out.matrix.copy(mesh.matrixWorld)
    out.castShadow = mesh.castShadow
    return out
  }

  private copyLights() {
    const source = this.source!
    for (const child of [...this.proxy.children]) {
      if ((child as THREE.Light).isLight || child.userData.lightTarget) this.proxy.remove(child)
    }
    // a scene that lights itself has only its emitters, no sun
    if (this.sceneLightsOnly) return
    source.updateMatrixWorld(true)
    source.traverseVisible((o) => {
      const light = o as THREE.Light
      if (!light.isLight || (light as THREE.AmbientLight).isAmbientLight || (light as THREE.HemisphereLight).isHemisphereLight) return
      const copy = light.clone(false) as THREE.Light
      copy.position.setFromMatrixPosition(light.matrixWorld)
      copy.quaternion.setFromRotationMatrix(light.matrixWorld)
      const target = (light as THREE.DirectionalLight).target
      if (target) {
        const t = new THREE.Object3D()
        t.userData.lightTarget = true
        t.position.setFromMatrixPosition(target.matrixWorld)
        ;(copy as THREE.DirectionalLight).target = t
        this.proxy.add(t)
      }
      this.proxy.add(copy)
    })
  }

  private copyEnvironment() {
    const s = this.source!
    const p = this.proxy
    if (this.sceneLightsOnly) {
      p.environment = null
      p.environmentIntensity = 0
      p.background = new THREE.Color(0)
      return
    }
    p.environment = s.environment
    p.environmentIntensity = s.environmentIntensity
    p.environmentRotation.copy(s.environmentRotation)
    p.background = s.background
    p.backgroundIntensity = s.backgroundIntensity
    p.backgroundBlurriness = s.backgroundBlurriness
    p.backgroundRotation.copy(s.backgroundRotation)
  }
}
