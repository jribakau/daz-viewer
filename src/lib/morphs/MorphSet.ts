// One morph API over two backends.
//
// GPU: three's native morph targets, used when a mesh has few of them. Every target lives in a
// GPU texture, so this does not scale to DAZ figures that carry hundreds.
//
// CPU: sparse deltas applied into the position (and normal) buffers. Used for meshes with many
// targets and for the native DSON loader. Cost is proportional to the vertices actually moved by
// non-zero morphs, and the path tracer gets the deformed geometry for free.

import * as THREE from 'three/webgpu'
import { uploadAll, uploadRange } from './upload'

/**
 * Meshes whose morph data would exceed this on the GPU (vertices x targets x position+normal x
 * 16 bytes) use the CPU path. A Genesis 9 FBX with a few hundred morphs lands well above it; a
 * face-capture rig with 52 ARKit shapes stays on the GPU.
 */
export const GPU_MORPH_BUDGET_BYTES = 192 * 1024 * 1024

export interface CpuMorphTarget {
  /** Vertex indices into the three.js geometry. */
  indices: Uint32Array
  /** xyz per index. */
  deltas: Float32Array
  normalDeltas?: Float32Array
  /** DSON targets: the same morph as deltas on the cage's vertices, before subdivision and UV splits. */
  cage?: { indices: Uint32Array; deltas: Float32Array }
}

export interface MorphChannel {
  name: string
  label: string
  group: string
  value: number
  min: number
  max: number
  /** Not parsed yet: deltas load on first use (DSON morph files). */
  lazy?: boolean
  /** Driven by something else (joint correctives follow bone rotations); not shown as a dial. */
  hidden?: boolean
}

export interface LazyMorphPart {
  mesh: THREE.Mesh
  target: CpuMorphTarget
  label?: string
  min?: number
  max?: number
}

/**
 * Loads a lazy channel's targets. A channel whose file has none is removed, unless the loader says
 * to keep it (a controller: a dial that drives other morphs or bones through formulas).
 */
/** How long a lazy file waits for others before the driver runs for it. */
const DRIVER_DELAY_MS = 100

export type LazyMorphLoader = () => Promise<LazyMorphPart[] | { parts: LazyMorphPart[]; keep: boolean; label?: string; min?: number; max?: number }>

/**
 * Turns dial values into the weights the morphs are applied at: DAZ's formulas (pose/erc.ts), by
 * which controllers drive morphs and bones drive correctives. A MorphSet with a driver asks it after
 * every dial change; the driver answers through applyWeights().
 */
export interface MorphDriver {
  update(): void
}

/**
 * A mesh that takes on the morphs of another, such as clothing worn over a figure's body: a
 * channel that moves `source` moves `mesh` too, with the follower's version of each target.
 */
export interface MorphFollower {
  mesh: THREE.Mesh
  source: THREE.Mesh
  /** The follower's version of one of the source's targets, or null when it moves nothing; a promise when it is made elsewhere (a worker). */
  project(target: CpuMorphTarget): CpuMorphTarget | null | Promise<CpuMorphTarget | null>
  /** The follower's own targets for a channel, used instead of projecting; null when it has none. */
  own?(channel: string): Promise<CpuMorphTarget[]> | null
}

interface FollowerState {
  f: MorphFollower
  projected: Map<CpuMorphTarget, CpuMorphTarget | null | 'pending'>
  own: Map<string, CpuMorphTarget[] | 'pending' | 'none'>
  /** Targets currently applied to the follower, per channel. */
  applied: Map<string, CpuMorphTarget[]>
}

interface GpuBinding {
  kind: 'gpu'
  mesh: THREE.Mesh
  index: number
}

interface CpuBinding {
  kind: 'cpu'
  mesh: THREE.Mesh
  target: CpuMorphTarget
}

type Binding = GpuBinding | CpuBinding

interface CpuMeshState {
  basePos: Float32Array
  baseNrm: Float32Array | null
  active: Map<CpuMorphTarget, number>
  /** The weights the position buffer holds now; a flush adds the difference to `active`. */
  applied: Map<CpuMorphTarget, number>
  /** Incremental flushes since the buffer was rebuilt from the base; float error is reset now and then. */
  sinceRebuild: number
  /**
   * Vertices no morph moves already hold normalized base normals. Set when a normal-delta flush or
   * a rebuild writes them; cleared when a rebuild copies the un-normalized base back.
   */
  baseNormalWritten: boolean
  /** This mesh has a glTF / FBX target with normal deltas, found once and kept. */
  authoredNormals?: boolean
  dirty: boolean
}

/** Incremental flushes before the buffer is rebuilt from the base positions, so rounding can't build up. */
const REBUILD_EVERY = 400

type AnyAttribute = THREE.BufferAttribute | THREE.InterleavedBufferAttribute

/**
 * Plain Float32 copy of an attribute. Meshopt/quantized glTF gives interleaved or normalized
 * integer attributes; getX/Y/Z handle both, so the CPU path can treat everything as xyz floats.
 */
function toFloat32(attr: AnyAttribute): THREE.BufferAttribute {
  const out = new Float32Array(attr.count * 3)
  for (let i = 0; i < attr.count; i++) {
    out[i * 3] = attr.getX(i)
    out[i * 3 + 1] = attr.getY(i)
    out[i * 3 + 2] = attr.getZ(i)
  }
  return new THREE.BufferAttribute(out, 3)
}

function isPlainFloat(attr: AnyAttribute | undefined): boolean {
  return !!attr && !(attr as THREE.InterleavedBufferAttribute).isInterleavedBufferAttribute && attr.array instanceof Float32Array && attr.itemSize === 3 && !attr.normalized
}

function prettyLabel(name: string): string {
  return name
    .replace(/^(blendShape\d*\.|morph_|Genesis\d*(Female|Male)?__?)/i, '')
    .replace(/[_]+/g, ' ')
    .replace(/([a-z])([A-Z])/g, '$1 $2')
    .trim()
}

function groupOf(name: string): string {
  const n = name.toLowerCase()
  if (/^(phm|pjcm|pbm|pcm|jcm|mcm)|correct/i.test(name)) return 'Correctives'
  if (/eye|brow|lid|lash/.test(n)) return 'Eyes'
  if (/mouth|lip|jaw|tongue|teeth|smile|frown|viseme|^aa$|^ee$|^oo$/.test(n)) return 'Mouth'
  if (/head|face|nose|cheek|chin|ear|forehead|expression|emotion/.test(n)) return 'Head'
  if (/body|breast|glute|waist|hip|thigh|arm|leg|shoulder|chest|belly|weight|muscle|height/.test(n)) return 'Body'
  return 'Other'
}

export class MorphSet {
  channels: MorphChannel[] = []
  /** Computes the applied weights from the dials; without one, a channel is applied at its dial value. */
  driver: MorphDriver | null = null
  /** The weight each channel is applied at, when a driver set one other than its dial. */
  private weights = new Map<string, number>()
  private bindings = new Map<string, Binding[]>()
  private cpu = new Map<THREE.Mesh, CpuMeshState>()
  private lazy = new Map<string, LazyMorphLoader>()
  private loading = new Map<string, Promise<void>>()
  private followers: FollowerState[] = []
  /** Called after values change, with the meshes whose shape changed. */
  onChange: ((meshes: THREE.Mesh[]) => void) | null = null
  /** Called when channels are added, removed or relabelled (lazy loads). */
  onListChange: (() => void) | null = null
  /** Reports lazy morph files that failed to load. */
  onError: ((name: string, err: unknown) => void) | null = null

  /** Number of user-facing morphs (hidden, formula-driven ones excluded). */
  get size() {
    return this.channels.reduce((n, c) => n + (c.hidden ? 0 : 1), 0)
  }

  /**
   * Discovers glTF/FBX morph targets under `root`. Meshes whose targets would be too large for
   * the GPU move to the CPU backend, unless an animation clip drives their weights.
   */
  static fromObject(root: THREE.Object3D, clips: THREE.AnimationClip[] = []): MorphSet {
    const set = new MorphSet()
    const animated = new Set<string>()
    for (const clip of clips) {
      for (const t of clip.tracks) {
        const i = t.name.indexOf('.morphTargetInfluences')
        if (i > 0) animated.add(t.name.slice(0, i))
      }
    }
    root.traverse((o) => {
      const mesh = o as THREE.Mesh
      const dict = mesh.morphTargetDictionary
      if (!mesh.isMesh || !dict || !mesh.morphTargetInfluences) return
      const count = mesh.morphTargetInfluences.length
      const attrs = mesh.geometry.morphAttributes.normal ? 2 : 1
      const bytes = mesh.geometry.attributes.position.count * count * attrs * 16
      const isAnimated = animated.has(mesh.name) || animated.has(mesh.uuid)
      if (bytes > GPU_MORPH_BUDGET_BYTES && !isAnimated) {
        set.moveToCpu(mesh)
        return
      }
      for (const [name, index] of Object.entries(dict)) {
        set.bind(name, { kind: 'gpu', mesh, index }, mesh.morphTargetInfluences[index] ?? 0)
      }
    })
    set.sort()
    return set
  }

  /** Adds a CPU morph from an external source such as a DSON modifier. */
  addCpuTarget(name: string, mesh: THREE.Mesh, target: CpuMorphTarget, opts: Partial<MorphChannel> = {}) {
    this.ensureCpu(mesh)
    this.bind(name, { kind: 'cpu', mesh, target }, opts.value ?? 0, opts)
    const v = this.weightOf(name)
    if (v !== 0) {
      const st = this.cpu.get(mesh)!
      st.active.set(target, v)
      st.dirty = true
    }
  }

  /**
   * Replaces one CPU target and rebuilds the buffer from the base. flush()'s usual path only adds
   * weight differences, so writing new deltas into a live target would leave the old shape in place
   * and a second apply would stack. The drape uses this.
   */
  replaceCpuTarget(name: string, mesh: THREE.Mesh, target: CpuMorphTarget, opts: Partial<MorphChannel> = {}) {
    this.ensureCpu(mesh)
    const st = this.cpu.get(mesh)!
    const list = this.bindings.get(name)
    const found = list?.find((b): b is CpuBinding => b.kind === 'cpu' && b.mesh === mesh)
    if (!found) {
      this.addCpuTarget(name, mesh, target, opts)
    } else {
      st.active.delete(found.target)
      st.applied.delete(found.target)
      found.target = target
      const w = this.weightOf(name)
      if (w !== 0) st.active.set(target, w)
    }
    st.sinceRebuild = REBUILD_EVERY
    st.dirty = true
    this.flush()
    this.onChange?.([mesh])
  }

  /** Active CPU targets on `mesh`. `except` is skipped (the drape, while a new one is measured). */
  cpuTargets(mesh: THREE.Mesh, except?: CpuMorphTarget | null): { target: CpuMorphTarget; weight: number }[] {
    const st = this.cpu.get(mesh)
    if (!st) return []
    const out: { target: CpuMorphTarget; weight: number }[] = []
    for (const [target, weight] of st.active) if (target !== except && weight !== 0) out.push({ target, weight })
    return out
  }

  /** The CPU target bound to `name` on `mesh`, if that binding exists. */
  cpuTarget(name: string, mesh: THREE.Mesh): CpuMorphTarget | null {
    const found = this.bindings.get(name)?.find((b): b is CpuBinding => b.kind === 'cpu' && b.mesh === mesh)
    return found?.target ?? null
  }

  /**
   * Adds a render-space delta to the base a rebuild copies from. A fit writes the same delta into
   * the position buffer; without this, the next rebuild puts the pre-fit base back.
   */
  shiftBase(mesh: THREE.Mesh, delta: Float32Array) {
    const st = this.cpu.get(mesh)
    if (!st || delta.length !== st.basePos.length) return
    for (let i = 0; i < delta.length; i++) st.basePos[i] += delta[i]
  }

  /** Registers a morph whose deltas are only read the first time it is set to a non-zero value. */
  addLazy(name: string, loader: LazyMorphLoader, opts: Partial<MorphChannel> = {}) {
    if (this.bindings.has(name) || this.lazy.has(name)) return
    this.lazy.set(name, loader)
    this.channels.push({
      name,
      label: opts.label ?? prettyLabel(name),
      group: opts.group ?? groupOf(name),
      value: 0,
      min: opts.min ?? 0,
      max: opts.max ?? 1,
      lazy: true,
      hidden: opts.hidden,
    })
  }

  /** Loads a lazy morph's deltas. Channels whose file has no geometry (controllers) are removed. */
  ensureLoaded(name: string): Promise<void> {
    const loader = this.lazy.get(name)
    if (!loader) return Promise.resolve()
    let p = this.loading.get(name)
    if (!p) {
      p = loader()
        .then((result) => {
          this.lazy.delete(name)
          const ch = this.channel(name)
          // removed while it loaded (the item it belonged to was taken off)
          if (!ch) return
          const parts = Array.isArray(result) ? result : result.parts
          const keep = !Array.isArray(result) && result.keep
          if (!parts.length && !keep) {
            this.channels = this.channels.filter((c) => c.name !== name)
          } else {
            ch.lazy = false
            const info = Array.isArray(result) ? parts[0] : { label: result.label ?? parts[0]?.label, min: result.min ?? parts[0]?.min, max: result.max ?? parts[0]?.max }
            if (info?.label) ch.label = info.label
            if (info?.min !== undefined) ch.min = info.min
            if (info?.max !== undefined) ch.max = info.max
            let list = this.bindings.get(name)
            if (!list) this.bindings.set(name, (list = []))
            for (const part of parts) {
              this.ensureCpu(part.mesh)
              list.push({ kind: 'cpu', mesh: part.mesh, target: part.target })
            }
            const w = this.weightOf(name)
            if (w !== 0) this.applyWeights([[name, w]])
          }
          // the file may have brought formulas: the driver re-evaluates with them
          this.driverDirty = true
          this.onListChange?.()
        })
        .catch((e) => {
          this.lazy.delete(name)
          this.channels = this.channels.filter((c) => c.name !== name)
          this.onError?.(name, e)
          this.onListChange?.()
        })
        .finally(() => {
          this.loading.delete(name)
          if (!this.loading.size) this.runDriver()
          else this.driverTimer ??= setTimeout(() => this.runDriver(), DRIVER_DELAY_MS)
        })
      this.loading.set(name, p)
    }
    return p
  }

  /**
   * Files that arrive during a character load (hundreds of them) would each run every formula.
   * They mark the driver dirty instead; it runs once the last of them is in, or after a short
   * delay if more keep arriving, since what it finds may start further loads.
   */
  private driverDirty = false
  private driverTimer: ReturnType<typeof setTimeout> | null = null

  private runDriver() {
    if (this.driverTimer) clearTimeout(this.driverTimer)
    this.driverTimer = null
    if (!this.driverDirty) return
    this.driverDirty = false
    this.driver?.update()
  }

  /** Resolves once no lazy channel is loading, including the ones those loads start. */
  async settled(): Promise<void> {
    while (this.loading.size) await Promise.allSettled([...this.loading.values()])
  }

  sort() {
    const order = ['Head', 'Eyes', 'Mouth', 'Body', 'Other', 'Correctives']
    const rank = (g: string) => {
      const i = order.indexOf(g)
      return i < 0 ? order.length : i
    }
    // active channels first so a loaded character's shape is visible at the top
    this.channels.sort(
      (a, b) =>
        Number(b.value !== 0) - Number(a.value !== 0) ||
        rank(a.group) - rank(b.group) ||
        a.group.localeCompare(b.group) ||
        a.label.localeCompare(b.label),
    )
  }

  /** A channel's dial value: what its slider shows. */
  get(name: string): number {
    return this.channel(name)?.value ?? 0
  }

  /** The weight a channel is applied at: its dial, or what the driver made of it. */
  weightOf(name: string): number {
    return this.weights.get(name) ?? this.get(name)
  }

  private channelIndex: { list: MorphChannel[]; length: number; map: Map<string, MorphChannel> } | null = null

  /** A channel by name; the index follows the channel list as it is replaced or grows. */
  channel(name: string): MorphChannel | undefined {
    const ix = this.channelIndex
    if (!ix || ix.list !== this.channels || ix.length !== this.channels.length) {
      const map = new Map<string, MorphChannel>()
      for (const c of this.channels) map.set(c.name, c)
      this.channelIndex = { list: this.channels, length: this.channels.length, map }
      return map.get(name)
    }
    return ix.map.get(name)
  }

  set(name: string, value: number) {
    this.setMany([[name, value]])
  }

  /** Sets several dials and reports them as one change. */
  setMany(values: Iterable<[string, number]>) {
    const changed: [string, number][] = []
    for (const [name, value] of values) {
      const ch = this.channel(name)
      if (!ch) continue
      // the buffers still hold the old weight until the driver says otherwise
      if (this.driver && !this.weights.has(name)) this.weights.set(name, ch.value)
      ch.value = value
      changed.push([name, value])
    }
    if (!changed.length) return
    if (this.driver) this.driver.update()
    else this.applyWeights(changed)
  }

  /**
   * Applies channels at the given weights, to their bindings and to followers, and reports the
   * change. The driver calls this; without a driver the weights are the dials.
   */
  applyWeights(values: Iterable<[string, number]>) {
    const all = new Set<THREE.Mesh>()
    for (const [name, weight] of values) for (const m of this.apply(name, weight) ?? []) all.add(m)
    this.flush()
    if (all.size) this.onChange?.([...all])
  }

  resetAll() {
    this.setMany(this.channels.filter((ch) => ch.value !== 0).map((ch) => [ch.name, 0] as [string, number]))
  }

  /** Writes a channel's weight into its bindings; returns the meshes affected (null: unknown). */
  private apply(name: string, value: number): Set<THREE.Mesh> | null {
    const ch = this.channel(name)
    if (!ch) return null
    if (value === ch.value) this.weights.delete(name)
    else this.weights.set(name, value)
    const touched = new Set<THREE.Mesh>()
    if (this.lazy.has(name)) {
      if (value !== 0) this.ensureLoaded(name)
      return touched
    }
    for (const b of this.bindings.get(name) ?? []) {
      if (b.kind === 'gpu') {
        b.mesh.morphTargetInfluences![b.index] = value
      } else {
        const st = this.cpu.get(b.mesh)!
        if (value === 0) st.active.delete(b.target)
        else st.active.set(b.target, value)
        st.dirty = true
      }
      touched.add(b.mesh)
    }
    for (const f of this.followers) if (this.follow(f, name, value)) touched.add(f.f.mesh)
    return touched
  }

  // ---------------------------------------------------------------- followers

  /** Registers a follower and fits it to every morph already dialled in. */
  addFollower(f: MorphFollower) {
    this.ensureCpu(f.mesh)
    const st: FollowerState = { f, projected: new Map(), own: new Map(), applied: new Map() }
    this.followers.push(st)
    let moved = false
    for (const ch of this.channels) {
      const w = this.weightOf(ch.name)
      if (w !== 0 && this.follow(st, ch.name, w)) moved = true
    }
    if (moved) this.flush()
  }

  /**
   * Applies channel `name` at `value` to one follower; returns whether its shape may have changed.
   * A follower with its own binding for the channel (a scene file set the item's copy) is left to it.
   */
  private follow(st: FollowerState, name: string, value: number): boolean {
    const cpu = this.cpu.get(st.f.mesh)
    if (!cpu) return false
    const list = this.bindings.get(name) ?? []
    const prev = st.applied.get(name)
    const sources = list.filter((b): b is CpuBinding => b.kind === 'cpu' && b.mesh === st.f.source)
    if (!sources.length && !prev) return false
    for (const t of prev ?? []) cpu.active.delete(t)
    st.applied.delete(name)
    cpu.dirty = true
    if (value === 0 || !sources.length || list.some((b) => b.mesh === st.f.mesh)) return true
    const targets = this.followerTargets(st, name, sources)
    for (const t of targets) cpu.active.set(t, value)
    st.applied.set(name, targets)
    return true
  }

  private followerTargets(st: FollowerState, name: string, sources: CpuBinding[]): CpuMorphTarget[] {
    let own = st.own.get(name)
    if (own === undefined) {
      const p = st.f.own?.(name) ?? null
      own = p ? 'pending' : 'none'
      st.own.set(name, own)
      p?.then(
        (targets) => {
          st.own.set(name, targets.length ? targets : 'none')
          if (!targets.length || !this.followers.includes(st)) return
          // swap the projection for the item's own shape
          const v = this.weightOf(name)
          if (v !== 0 && this.follow(st, name, v)) {
            this.flush()
            this.onChange?.([st.f.mesh])
          }
        },
        () => st.own.set(name, 'none'),
      )
    }
    if (Array.isArray(own)) return own
    // projected meanwhile; a projection made in a worker joins when it arrives
    const out: CpuMorphTarget[] = []
    for (const b of sources) {
      let t = st.projected.get(b.target)
      if (t === undefined) {
        const made = st.f.project(b.target)
        if (made instanceof Promise) {
          st.projected.set(b.target, 'pending')
          made.then(
            (r) => {
              st.projected.set(b.target, r)
              if (r) this.refollow(st, name)
            },
            () => st.projected.set(b.target, null),
          )
          continue
        }
        st.projected.set(b.target, (t = made))
      }
      if (t && t !== 'pending') out.push(t)
    }
    return out
  }

  private refollowing = new Map<FollowerState, Set<string>>()
  private refollowTimer: ReturnType<typeof setTimeout> | null = null

  /** Re-applies a channel to a follower once a late projection arrives; arrivals within a frame share one flush. */
  private refollow(st: FollowerState, name: string) {
    let names = this.refollowing.get(st)
    if (!names) this.refollowing.set(st, (names = new Set()))
    names.add(name)
    this.refollowTimer ??= setTimeout(() => {
      this.refollowTimer = null
      const touched: THREE.Mesh[] = []
      for (const [f, list] of this.refollowing) {
        if (!this.followers.includes(f)) continue
        let moved = false
        for (const n of list) {
          const v = this.weightOf(n)
          if (v !== 0 && this.follow(f, n, v)) moved = true
        }
        if (moved) touched.push(f.f.mesh)
      }
      this.refollowing.clear()
      if (!touched.length) return
      this.flush()
      this.onChange?.(touched)
    }, 16)
  }

  /**
   * Forgets meshes that left the scene: their followers, CPU state and bindings. Channels left
   * with nothing to move and nothing to load are removed.
   */
  removeMeshes(meshes: Iterable<THREE.Mesh>) {
    const gone = new Set(meshes)
    this.followers = this.followers.filter((st) => !gone.has(st.f.mesh) && !gone.has(st.f.source))
    for (const m of gone) this.cpu.delete(m)
    for (const [name, list] of this.bindings) {
      const kept = list.filter((b) => !gone.has(b.mesh))
      if (kept.length === list.length) continue
      if (kept.length) this.bindings.set(name, kept)
      else {
        this.bindings.delete(name)
        if (!this.lazy.has(name)) this.channels = this.channels.filter((c) => c.name !== name)
      }
    }
    this.onListChange?.()
  }

  /** Removes channels outright, loaded or not. */
  removeChannels(names: Iterable<string>) {
    const gone = new Set(names)
    for (const n of gone) {
      this.bindings.delete(n)
      this.lazy.delete(n)
      this.weights.delete(n)
    }
    this.channels = this.channels.filter((c) => !gone.has(c.name))
    this.onListChange?.()
  }

  /**
   * Takes over another set's channels, bindings and CPU state, e.g. a worn item's own morphs. A
   * channel both have becomes one: an item's copy of a figure morph moves with the figure's dial.
   */
  absorb(other: MorphSet) {
    const merged: string[] = []
    for (const [mesh, st] of other.cpu) if (!this.cpu.has(mesh)) this.cpu.set(mesh, st)
    for (const ch of other.channels) {
      const binds = other.bindings.get(ch.name) ?? []
      const mine = this.channels.find((c) => c.name === ch.name)
      if (mine) {
        if (!binds.length) continue
        const list = this.bindings.get(ch.name) ?? []
        list.push(...binds)
        // a figure morph not loaded yet keeps its loader; loading it applies both
        this.bindings.set(ch.name, list)
        merged.push(ch.name)
        continue
      }
      this.channels.push(ch)
      if (binds.length) this.bindings.set(ch.name, [...binds])
      const lazy = other.lazy.get(ch.name)
      if (lazy) this.lazy.set(ch.name, lazy)
    }
    // the figure's current value drives the copies it just gained
    for (const name of merged) {
      const v = this.weightOf(name)
      if (v !== 0) this.apply(name, v)
    }
    this.flush()
    this.onListChange?.()
  }

  /** Whether a channel with this name exists, loaded or not. */
  has(name: string): boolean {
    return this.bindings.has(name) || this.lazy.has(name)
  }

  /**
   * Applies pending CPU morph changes to the vertex buffers. Only what changed is redone: each
   * target whose weight changed adds the difference, normals are re-welded around the vertices
   * that moved, and only the vertex range that changed is uploaded. Targets that carry their own
   * normal deltas (glTF, FBX) rewrite the moved vertices from the base, so the normals match a
   * full rebuild without uploading the whole mesh.
   */
  flush() {
    for (const [mesh, st] of this.cpu) {
      if (!st.dirty) continue
      st.dirty = false
      const geo = mesh.geometry
      const pos = geo.attributes.position as THREE.BufferAttribute
      const nrmAttr = geo.attributes.normal as THREE.BufferAttribute | undefined
      const recompute = mesh.userData.recomputeNormals as ((moved?: ArrayLike<number>) => [number, number] | null) | undefined
      const normalDeltas = this.usesNormalDeltas(st)
      // A welder (DSON) ignores authored normal deltas: rebuild applies them and then welds over
      // the result. glTF / FBX have no welder, so those deltas are the normals. Rewriting the
      // moved vertices matches that rebuild; doing it for the whole mesh every tick, and again
      // every REBUILD_EVERY flushes, re-uploads the mesh mid-drag. A position-only dial on the
      // same mesh stays on that path too, including while the normal-delta dials are at zero.
      if (!recompute && this.hasAuthoredNormals(mesh, st)) {
        if (st.sinceRebuild >= REBUILD_EVERY) this.rebuild(mesh, st)
        else this.updateAuthored(st, pos, nrmAttr)
      } else if (normalDeltas || !recompute || ++st.sinceRebuild > REBUILD_EVERY) this.rebuild(mesh, st)
      else this.update(st, pos, nrmAttr, recompute)
      st.applied = new Map(st.active)
      // bounds are recomputed when something asks for them; these meshes are never frustum culled
      geo.boundingBox = null
      geo.boundingSphere = null
    }
  }

  /** A target in play carries glTF / FBX normal deltas. Checked on the way out too, so clearing one still restores the base. */
  private usesNormalDeltas(st: CpuMeshState): boolean {
    for (const t of st.active.keys()) if (t.normalDeltas) return true
    for (const t of st.applied.keys()) if (t.normalDeltas) return true
    return false
  }

  /**
   * The mesh has a target with normal deltas, even if that dial is currently zero. Follower
   * targets are not bindings; they show up in the active and applied maps.
   */
  private hasAuthoredNormals(mesh: THREE.Mesh, st: CpuMeshState): boolean {
    if (st.authoredNormals) return true
    for (const list of this.bindings.values()) {
      for (const b of list) {
        if (b.kind === 'cpu' && b.mesh === mesh && b.target.normalDeltas) return (st.authoredNormals = true)
      }
    }
    if (this.usesNormalDeltas(st)) return (st.authoredNormals = true)
    return false
  }

  /**
   * The vertices whose weight changed, rewritten as a rebuild would: base plus every active
   * target, normals normalized from that sum. Adding the difference onto an already-normalized
   * normal does not equal that, and a weight-difference of positions would drift until
   * REBUILD_EVERY uploaded the whole mesh. Positions outside the moved range are not uploaded.
   */
  private updateAuthored(st: CpuMeshState, pos: THREE.BufferAttribute, nrmAttr: THREE.BufferAttribute | undefined) {
    const parr = pos.array as Float32Array
    const base = st.basePos
    const baseN = st.baseNrm
    const narr = nrmAttr && baseN ? (nrmAttr.array as Float32Array) : null
    const moved: number[] = []
    const seen = (this.seen ??= new Map<CpuMeshState, Uint8Array>())
    let mark = seen.get(st)
    if (!mark || mark.length !== pos.count) seen.set(st, (mark = new Uint8Array(pos.count)))
    let lo = Infinity, hi = -1
    const touch = (t: CpuMorphTarget) => {
      const { indices } = t
      for (let i = 0, n = indices.length; i < n; i++) {
        const v = indices[i]
        if (mark[v]) continue
        mark[v] = 1
        moved.push(v)
        if (v < lo) lo = v
        if (v > hi) hi = v
      }
    }
    for (const [t, w] of st.active) if (w !== (st.applied.get(t) ?? 0)) touch(t)
    for (const [t, prev] of st.applied) if (!st.active.has(t) && prev !== 0) touch(t)
    if (!moved.length) return
    for (const v of moved) {
      const o = v * 3
      parr[o] = base[o]
      parr[o + 1] = base[o + 1]
      parr[o + 2] = base[o + 2]
      if (narr && baseN) {
        narr[o] = baseN[o]
        narr[o + 1] = baseN[o + 1]
        narr[o + 2] = baseN[o + 2]
      }
    }
    for (const [t, w] of st.active) {
      const { indices, deltas, normalDeltas } = t
      for (let i = 0, n = indices.length; i < n; i++) {
        const v = indices[i]
        if (!mark[v]) continue
        const o = v * 3
        const d = i * 3
        parr[o] += deltas[d] * w
        parr[o + 1] += deltas[d + 1] * w
        parr[o + 2] += deltas[d + 2] * w
        if (normalDeltas && narr) {
          narr[o] += normalDeltas[d] * w
          narr[o + 1] += normalDeltas[d + 1] * w
          narr[o + 2] += normalDeltas[d + 2] * w
        }
      }
    }
    // A rebuild normalizes every vertex while any normal delta is applied, and copies the base
    // normals back when the last of those targets drops out. Untouched vertices are written only
    // on that change of state; the position upload stays the moved range either way.
    let nlo = lo, nhi = hi
    if (narr && baseN) {
      let authoredActive = false
      for (const t of st.active.keys()) if (t.normalDeltas) authoredActive = true
      if (authoredActive) {
        for (const v of moved) {
          const o = v * 3
          const l = Math.hypot(narr[o], narr[o + 1], narr[o + 2]) || 1
          narr[o] /= l
          narr[o + 1] /= l
          narr[o + 2] /= l
        }
      }
      const fillUntouched = authoredActive !== st.baseNormalWritten
      if (fillUntouched) {
        st.baseNormalWritten = authoredActive
        for (let v = 0, n = pos.count; v < n; v++) {
          if (mark[v]) continue
          const o = v * 3
          let x = baseN[o], y = baseN[o + 1], z = baseN[o + 2]
          if (authoredActive) {
            const l = Math.hypot(x, y, z) || 1
            x /= l
            y /= l
            z /= l
          }
          if (narr[o] === x && narr[o + 1] === y && narr[o + 2] === z) continue
          narr[o] = x
          narr[o + 1] = y
          narr[o + 2] = z
          if (v < nlo) nlo = v
          if (v > nhi) nhi = v
        }
      }
    }
    for (const v of moved) mark[v] = 0
    uploadRange(pos, [lo, hi])
    if (narr && nrmAttr) uploadRange(nrmAttr, [nlo, nhi])
  }

  /** Adds each changed target's weight difference; re-welds normals around the moved vertices. */
  private update(st: CpuMeshState, pos: THREE.BufferAttribute, nrmAttr: THREE.BufferAttribute | undefined, recompute: (moved?: ArrayLike<number>) => [number, number] | null) {
    const parr = pos.array as Float32Array
    const moved: number[] = []
    const seen = (this.seen ??= new Map<CpuMeshState, Uint8Array>())
    let mark = seen.get(st)
    if (!mark || mark.length !== pos.count) seen.set(st, (mark = new Uint8Array(pos.count)))
    let lo = Infinity, hi = -1
    const add = (t: CpuMorphTarget, dw: number) => {
      const { indices, deltas } = t
      for (let i = 0, n = indices.length; i < n; i++) {
        const v = indices[i]
        const o = v * 3, d = i * 3
        parr[o] += deltas[d] * dw
        parr[o + 1] += deltas[d + 1] * dw
        parr[o + 2] += deltas[d + 2] * dw
        if (!mark[v]) {
          mark[v] = 1
          moved.push(v)
          if (v < lo) lo = v
          if (v > hi) hi = v
        }
      }
    }
    for (const [t, w] of st.active) {
      const prev = st.applied.get(t) ?? 0
      if (w !== prev) add(t, w - prev)
    }
    for (const [t, prev] of st.applied) if (!st.active.has(t) && prev !== 0) add(t, -prev)
    for (const v of moved) mark[v] = 0
    if (!moved.length) return
    uploadRange(pos, [lo, hi])
    if (nrmAttr) recompute(moved)
  }

  /** Rebuilds the buffers from the base positions and normals plus every active target. */
  private rebuild(mesh: THREE.Mesh, st: CpuMeshState) {
    st.sinceRebuild = 0
    const geo = mesh.geometry
    const pos = geo.attributes.position as THREE.BufferAttribute
    const parr = pos.array as Float32Array
    parr.set(st.basePos)
    const nrmAttr = geo.attributes.normal as THREE.BufferAttribute | undefined
    const narr = nrmAttr ? (nrmAttr.array as Float32Array) : null
    let normalsMoved = false
    if (narr && st.baseNrm) narr.set(st.baseNrm)
    for (const [t, w] of st.active) {
      const { indices, deltas, normalDeltas } = t
      for (let i = 0, n = indices.length; i < n; i++) {
        const v = indices[i] * 3
        const d = i * 3
        parr[v] += deltas[d] * w
        parr[v + 1] += deltas[d + 1] * w
        parr[v + 2] += deltas[d + 2] * w
      }
      if (normalDeltas && narr) {
        normalsMoved = true
        for (let i = 0, n = indices.length; i < n; i++) {
          const v = indices[i] * 3
          const d = i * 3
          narr[v] += normalDeltas[d] * w
          narr[v + 1] += normalDeltas[d + 1] * w
          narr[v + 2] += normalDeltas[d + 2] * w
        }
      }
    }
    uploadAll(pos)
    if (nrmAttr && (normalsMoved || st.baseNrm)) {
      if (normalsMoved) {
        for (let i = 0; i < narr!.length; i += 3) {
          const l = Math.hypot(narr![i], narr![i + 1], narr![i + 2]) || 1
          narr![i] /= l
          narr![i + 1] /= l
          narr![i + 2] /= l
        }
        st.baseNormalWritten = true
      } else st.baseNormalWritten = false
      uploadAll(nrmAttr)
    }
    const recompute = mesh.userData.recomputeNormals as (() => unknown) | undefined
    if (recompute) recompute()
  }

  private seen: Map<CpuMeshState, Uint8Array> | null = null

  private bind(name: string, b: Binding, value: number, opts: Partial<MorphChannel> = {}) {
    let list = this.bindings.get(name)
    if (!list) {
      list = []
      this.bindings.set(name, list)
      this.channels.push({
        name,
        label: opts.label ?? prettyLabel(name),
        group: opts.group ?? groupOf(name),
        value,
        min: opts.min ?? 0,
        max: opts.max ?? 1,
        hidden: opts.hidden,
      })
    }
    list.push(b)
  }

  private ensureCpu(mesh: THREE.Mesh) {
    if (this.cpu.has(mesh)) return
    // its vertex buffers change in place: the RTX export keeps a copy to send changes against
    mesh.userData.cpuMorphs = true
    const geo = mesh.geometry
    for (const name of ['position', 'normal'] as const) {
      const a = geo.attributes[name] as AnyAttribute | undefined
      if (a && !isPlainFloat(a)) geo.setAttribute(name, toFloat32(a))
    }
    // No DynamicDrawUsage: three's WebGPU backend re-uploads such buffers on every render call,
    // every pass of every frame. flush() bumps the version, which uploads once per change.
    const pos = geo.attributes.position as THREE.BufferAttribute
    const nrm = geo.attributes.normal as THREE.BufferAttribute | undefined
    this.cpu.set(mesh, {
      basePos: Float32Array.from(pos.array as Float32Array),
      baseNrm: nrm ? Float32Array.from(nrm.array as Float32Array) : null,
      active: new Map(),
      applied: new Map(),
      sinceRebuild: 0,
      baseNormalWritten: false,
      dirty: false,
    })
    mesh.frustumCulled = false
  }

  /** Converts a mesh's dense GPU morph attributes to sparse CPU targets and frees the GPU copies. */
  private moveToCpu(mesh: THREE.Mesh) {
    const geo = mesh.geometry
    const posMorphs = (geo.morphAttributes.position ?? []).map((a) => (isPlainFloat(a) ? a : toFloat32(a)))
    const nrmMorphs = (geo.morphAttributes.normal ?? []).map((a) => (isPlainFloat(a) ? a : toFloat32(a)))
    this.ensureCpu(mesh)
    const relative = geo.morphTargetsRelative
    const base = geo.attributes.position.array as Float32Array
    const baseN = geo.attributes.normal?.array as Float32Array | undefined
    const dict = mesh.morphTargetDictionary!
    const influences = mesh.morphTargetInfluences!
    const names: string[] = []
    for (const [n, i] of Object.entries(dict)) names[i] = n
    posMorphs.forEach((attr, ti) => {
      const arr = attr.array as Float32Array
      const narr = nrmMorphs[ti]?.array as Float32Array | undefined
      const idx: number[] = []
      const del: number[] = []
      const ndel: number[] = []
      const count = attr.count
      for (let v = 0; v < count; v++) {
        const o = v * 3
        let dx = arr[o]
        let dy = arr[o + 1]
        let dz = arr[o + 2]
        if (!relative) {
          dx -= base[o]
          dy -= base[o + 1]
          dz -= base[o + 2]
        }
        if (Math.abs(dx) + Math.abs(dy) + Math.abs(dz) < 1e-7) continue
        idx.push(v)
        del.push(dx, dy, dz)
        if (narr) {
          let nx = narr[o]
          let ny = narr[o + 1]
          let nz = narr[o + 2]
          if (!relative && baseN) {
            nx -= baseN[o]
            ny -= baseN[o + 1]
            nz -= baseN[o + 2]
          }
          ndel.push(nx, ny, nz)
        }
      }
      if (idx.length === 0) return
      const target: CpuMorphTarget = {
        indices: Uint32Array.from(idx),
        deltas: Float32Array.from(del),
        normalDeltas: narr ? Float32Array.from(ndel) : undefined,
      }
      this.bind(names[ti] ?? `morph ${ti}`, { kind: 'cpu', mesh, target }, 0)
      const w = influences[ti] ?? 0
      if (w !== 0) {
        this.cpu.get(mesh)!.active.set(target, w)
        this.cpu.get(mesh)!.dirty = true
      }
    })

    geo.morphAttributes = {}
    mesh.morphTargetInfluences = undefined
    mesh.morphTargetDictionary = undefined
    // channel values for already-active morphs
    for (const ch of this.channels) {
      const i = dict[ch.name]
      if (i !== undefined && influences[i]) ch.value = influences[i]
    }
    this.flush()
  }
}
