// Schedules one settle for the worn dynamic surfaces and writes it back as a hidden morph.
// A newer pose, morph or wear bumps the generation, and a finished job applies only if it is
// still that generation. Nothing here runs on the raster frame.

import * as THREE from 'three/webgpu'
import type { DsonFigure } from '../loaders/dson/figure'
import type { DsonMesh } from '../loaders/dson/geometry'
import { cageTargets } from '../loaders/dson/geometry'
import { hasPolygons, isSimulated, type DforceData } from '../loaders/dson/dforce'
import type { CpuMorphTarget, MorphSet } from '../morphs/MorphSet'
import { dforceWorker } from '../workers/dforce'
import { BODY_LAYER, type SettleMesh } from './solver'
import { drapeDelta, skinLocal, top4 } from './skin'

const DEBOUNCE_MS = 400
const AIR = 0.15

export interface DforceHost {
  morphs: MorphSet
  figure: DsonFigure
  items: { meshes: THREE.Mesh[] }[]
}

/** The hidden channel a mesh's drape is stored as. Weight 1 shows it, 0 restores the conforming shape. */
export function dforceChannel(mesh: THREE.Mesh): string {
  return `dforce:${mesh.uuid}`
}

function dforceOf(mesh: THREE.Mesh): DforceData | null {
  return (mesh.userData.dforce as DforceData | undefined) ?? null
}

function meshOf(mesh: THREE.Mesh): DsonMesh | null {
  return (mesh.userData.dsonMesh as DsonMesh | undefined) ?? null
}

function transformPoints(m: THREE.Matrix4, src: Float32Array): Float32Array {
  const e = m.elements
  const out = new Float32Array(src.length)
  for (let i = 0; i < src.length; i += 3) {
    const x = src[i], y = src[i + 1], z = src[i + 2]
    out[i] = e[0] * x + e[4] * y + e[8] * z + e[12]
    out[i + 1] = e[1] * x + e[5] * y + e[9] * z + e[13]
    out[i + 2] = e[2] * x + e[6] * y + e[10] * z + e[14]
  }
  return out
}

/** Morphed cage: the fitted base plus every active morph's cage deltas, except the drape itself. */
function morphedCage(morphs: MorphSet, mesh: THREE.Mesh, base: Float32Array, except: CpuMorphTarget | null): Float32Array {
  const out = base.slice()
  for (const { target, weight } of morphs.cpuTargets(mesh, except)) {
    const cage = target.cage
    if (!cage) continue
    const { indices, deltas } = cage
    for (let i = 0; i < indices.length; i++) {
      const v = indices[i]
      if (v < 0 || v * 3 + 2 >= out.length) continue
      out[v * 3] += deltas[i * 3] * weight
      out[v * 3 + 1] += deltas[i * 3 + 1] * weight
      out[v * 3 + 2] += deltas[i * 3 + 2] * weight
    }
  }
  return out
}

interface Skinned {
  rest: Float32Array
  posed: Float32Array
  index: Uint16Array
  weight: Float32Array
  bones: ArrayLike<number>
  bind: ArrayLike<number>
  bindInv: ArrayLike<number>
}

const IDENTITY = new Float32Array([1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1])

/** Rest cage and its skinned pose, both still in the mesh's local centimetres. */
function skinCage(morphs: MorphSet, mesh: THREE.Mesh, except: CpuMorphTarget | null): Skinned | null {
  const dm = meshOf(mesh)
  if (!dm) return null
  const rest = morphedCage(morphs, mesh, dm.basePositions, except)
  const skinned = mesh as THREE.SkinnedMesh
  if (!skinned.isSkinnedMesh || !skinned.skeleton || !dm.cageSkin) {
    const index = new Uint16Array(rest.length / 3 * 4)
    const weight = new Float32Array(rest.length / 3 * 4)
    for (let v = 0; v < rest.length / 3; v++) weight[v * 4] = 1
    return { rest, posed: rest.slice(), index, weight, bones: IDENTITY, bind: IDENTITY, bindInv: IDENTITY }
  }
  skinned.skeleton.update()
  const bones = skinned.skeleton.boneMatrices
  const bind = skinned.bindMatrix?.elements
  const bindInv = skinned.bindMatrixInverse?.elements
  if (!bones || !bind || !bindInv || !dm.cageSkin) {
    const index = new Uint16Array((rest.length / 3) * 4)
    const weight = new Float32Array((rest.length / 3) * 4)
    for (let v = 0; v < rest.length / 3; v++) weight[v * 4] = 1
    return { rest, posed: rest.slice(), index, weight, bones: IDENTITY, bind: IDENTITY, bindInv: IDENTITY }
  }
  const skin = top4(dm.cageSkin.start, dm.cageSkin.bone, dm.cageSkin.weight)
  const posed = skinLocal(rest, skin.index, skin.weight, bones, bind, bindInv)
  return { rest, posed, index: skin.index, weight: skin.weight, bones, bind, bindInv }
}

function fill(n: number, v: number): Float32Array {
  return new Float32Array(n).fill(v)
}

function colliderMesh(rest: Float32Array, posed: Float32Array, tris: Uint32Array, layer: number, offset: number, friction: number, collide?: Uint8Array): SettleMesh {
  const n = rest.length / 3
  return {
    rest, posed, tris,
    polyStart: new Int32Array([0]),
    polyVerts: new Int32Array(),
    kind: 0,
    strength: fill(n, 0),
    stretch: fill(n, 0.8),
    shear: fill(n, 0.2),
    bend: fill(n, 0.5),
    buckling: fill(n, 0.05),
    bucklingRatio: fill(n, 0.7),
    density: fill(n, 180),
    contraction: fill(n, 1),
    damping: fill(n, 0.1),
    friction: fill(n, friction),
    offset: fill(n, offset),
    layer: new Int16Array(n).fill(layer),
    selfCollide: new Uint8Array(n),
    collide: collide && collide.length === n ? collide : new Uint8Array(n).fill(1),
    visible: new Uint8Array(n).fill(1),
    gravity: [0, 0, 0],
  }
}

function dynamicMesh(data: DforceData, rest: Float32Array, posed: Float32Array, tris: Uint32Array, gravity: [number, number, number]): SettleMesh {
  return {
    rest, posed, tris,
    polyStart: data.polyStart,
    polyVerts: data.polyVerts,
    kind: data.kind === 'addon' ? 2 : 1,
    strength: data.strength,
    stretch: data.stretch,
    shear: data.shear,
    bend: data.bend,
    buckling: data.buckling,
    bucklingRatio: data.bucklingRatio,
    density: data.density,
    contraction: data.contraction,
    damping: data.damping,
    friction: data.friction,
    offset: data.offset,
    layer: data.layer,
    selfCollide: data.selfCollide,
    collide: data.surfaceCollide,
    visible: data.surfaceVisible,
    gravity,
  }
}

/** One debounced settle for the figure's dynamic surfaces. */
export class Dforce {
  enabled = true
  /** True while a clip is playing: the last drape stays until playback stops. */
  playing: () => boolean = () => false
  private gen = 0
  private timer: ReturnType<typeof setTimeout> | null = null
  /** Set while the drape morph is written, so that write does not schedule another settle. */
  private applying = false

  constructor(private host: () => DforceHost) {}

  /** Whether anything worn would be draped. */
  get active(): boolean {
    return this.dynamics().length > 0
  }

  /** Schedule a settle after the pose or shape stops changing. Drops one that is already running. */
  poke() {
    if (this.applying || !this.enabled || this.playing()) return
    if (!this.active) return
    const gen = ++this.gen
    if (this.timer) clearTimeout(this.timer)
    this.timer = setTimeout(() => {
      this.timer = null
      void this.run(gen)
    }, DEBOUNCE_MS)
  }

  /** Drop a pending or in-flight settle. A newer pose calls this by bumping the generation via poke. */
  cancel() {
    this.gen++
    if (this.timer) clearTimeout(this.timer)
    this.timer = null
  }

  /** Run now, still dropping the result if a newer edit arrives while it runs. */
  resimulate() {
    this.enabled = true
    if (this.timer) clearTimeout(this.timer)
    this.timer = null
    const gen = ++this.gen
    void this.run(gen)
  }

  /** Weight 1 drapes, weight 0 restores the conforming mesh. Turning it on settles again. */
  setEnabled(on: boolean) {
    this.enabled = on
    const names: [string, number][] = []
    for (const mesh of this.dynamics()) names.push([dforceChannel(mesh), on ? 1 : 0])
    if (names.length) {
      this.applying = true
      try {
        this.host().morphs.setMany(names)
      } finally {
        this.applying = false
      }
    }
    if (on) this.poke()
    else this.cancel()
  }

  private dynamics(): THREE.Mesh[] {
    const { items, figure } = this.host()
    const out: THREE.Mesh[] = []
    const seen = new Set<THREE.Mesh>()
    const add = (mesh: THREE.Mesh) => {
      if (seen.has(mesh) || !mesh.visible || !isSimulated(dforceOf(mesh))) return
      seen.add(mesh)
      out.push(mesh)
    }
    for (const item of items) for (const mesh of item.meshes) add(mesh)
    figure.group.traverse((o) => {
      const mesh = o as THREE.Mesh
      if (mesh.isMesh) add(mesh)
    })
    return out
  }

  private async run(gen: number) {
    const { morphs, figure } = this.host()
    const dynamics = this.dynamics()
    if (!dynamics.length || gen !== this.gen) return
    figure.group.updateMatrixWorld(true)
    const space = figure.group.matrixWorld
    const p = new THREE.Vector3()
    const q = new THREE.Quaternion()
    const s = new THREE.Vector3()
    space.decompose(p, q, s)
    const g = new THREE.Vector3(0, -980, 0).applyQuaternion(q.invert())
    const gravity: [number, number, number] = [g.x, g.y, g.z]

    const jobs: { mesh: THREE.Mesh; skinned: Skinned; toSpace: THREE.Matrix4; back: THREE.Matrix4 }[] = []
    const bodies: SettleMesh[] = []

    const toGroup = (mesh: THREE.Mesh) => new THREE.Matrix4().copy(space).invert().multiply(mesh.matrixWorld)

    // the body is always a collider, in the same space as the cloth, and under every cloth layer
    const bodyMesh = figure.body.mesh
    const bodySkin = skinCage(morphs, bodyMesh, null)
    if (bodySkin) {
      const to = toGroup(bodyMesh)
      const dm = meshOf(bodyMesh)
      bodies.push(colliderMesh(transformPoints(to, bodySkin.rest), transformPoints(to, bodySkin.posed), dm?.dsonTris ?? new Uint32Array(), BODY_LAYER, 0.2, 0.4))
    }

    const seen = new Set<THREE.Mesh>([bodyMesh])
    const consider = (mesh: THREE.Mesh) => {
      if (seen.has(mesh) || !mesh.visible) return
      const data = dforceOf(mesh)
      if (!data || !hasPolygons(data)) return
      seen.add(mesh)
      const except = morphs.cpuTarget(dforceChannel(mesh), mesh)
      const skinned = skinCage(morphs, mesh, isSimulated(data) ? except : null)
      if (!skinned) return
      const to = toGroup(mesh)
      const rest = transformPoints(to, skinned.rest)
      const posed = transformPoints(to, skinned.posed)
      const tris = meshOf(mesh)?.dsonTris ?? new Uint32Array()
      if (isSimulated(data)) {
        bodies.push(dynamicMesh(data, rest, posed, tris, gravity))
        jobs.push({ mesh, skinned, toSpace: to, back: new THREE.Matrix4().copy(mesh.matrixWorld).invert().multiply(space) })
      } else if (data.visible) {
        bodies.push(colliderMesh(rest, posed, data.kind === 'addon' ? new Uint32Array() : tris, data.layer[0] ?? 0, data.offset[0] ?? 0.2, data.friction[0] ?? 0.4, data.surfaceCollide))
      }
    }
    for (const item of this.host().items) for (const mesh of item.meshes) consider(mesh)
    figure.group.traverse((o) => {
      const mesh = o as THREE.Mesh
      if (mesh.isMesh) consider(mesh)
    })
    if (!jobs.length || gen !== this.gen) return

    let positions: Float32Array[]
    try {
      const out = await dforceWorker.call('settle', { meshes: bodies, air: AIR })
      positions = out.positions
    } catch (err) {
      console.error('[dforce]', err)
      return
    }
    if (gen !== this.gen || !this.enabled) return

    // bodies were pushed as the figure collider (when it skinned), then each considered mesh.
    // jobs lists only the simulated ones, in that same order, so skip the collider slots.
    const offset = bodySkin ? 1 : 0
    let bi = offset
    for (const job of jobs) {
      // find this job's result: it was pushed when consider() saw it, after any colliders pushed before it
      while (bi < bodies.length && bodies[bi].kind === 0) bi++
      const sim = positions[bi++]
      if (!sim || gen !== this.gen) return
      const local = transformPoints(job.back, sim)
      const delta = drapeDelta(job.skinned.rest, local, job.skinned.index, job.skinned.weight, job.skinned.bones, job.skinned.bind, job.skinned.bindInv)
      const dm = meshOf(job.mesh)
      if (!dm) continue
      let n = 0
      for (let v = 0; v < delta.length; v += 3) if (Math.abs(delta[v]) + Math.abs(delta[v + 1]) + Math.abs(delta[v + 2]) > 1e-4) n++
      const verts = new Int32Array(n)
      const values = new Float32Array(n * 3)
      for (let v = 0, at = 0; v < delta.length / 3; v++) {
        const x = delta[v * 3], y = delta[v * 3 + 1], z = delta[v * 3 + 2]
        if (Math.abs(x) + Math.abs(y) + Math.abs(z) <= 1e-4) continue
        verts[at] = v
        values[at * 3] = x
        values[at * 3 + 1] = y
        values[at * 3 + 2] = z
        at++
      }
      const [target] = n ? await cageTargets(dm, [{ verts, deltas: values }]) : [{ indices: new Uint32Array(), deltas: new Float32Array(), cage: { indices: new Uint32Array(), deltas: new Float32Array() } }]
      if (gen !== this.gen) return
      // only the write itself: an edit while the worker made the target has to bump the generation
      this.applying = true
      try {
        morphs.replaceCpuTarget(dforceChannel(job.mesh), job.mesh, target, { hidden: true, label: 'dForce', value: 1, min: 0, max: 1 })
      } finally {
        this.applying = false
      }
    }
  }
}
