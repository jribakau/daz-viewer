// Posing for DAZ figures: per-bone rotation (degrees), translation (cm) and scale channels with
// the figure's own limits, applied the DAZ way: about each joint's orientation, in its rotation
// order. Conforming clothing has its own skeleton with the same bone names; those bones follow.
//
// The figure's formulas (pose/erc.ts, run by FigureDriver) add to what the user poses: controllers
// rotate bones (hand poses, a jaw opening for an expression), and shape morphs move the joint
// centres. Joint corrective morphs follow the pose through the same formulas.

import * as THREE from 'three/webgpu'
import type { JointChannel, JointData, Rig } from '../loaders/dson/skin'
import type { MorphSet } from '../morphs/MorphSet'

export type PoseChannelKind = 'rotation' | 'translation' | 'scale'

export interface PoseAxis extends JointChannel {
  kind: PoseChannelKind
  /** The value it loads with; "Reset" returns here. */
  initial: number
}

export interface PoseBone {
  id: string
  name: string
  label: string
  group: string
  bone: THREE.Bone
  /** Same-named bones of conforming clothing, which move with this one. */
  followers: THREE.Bone[]
  axes: PoseAxis[]
  orient: THREE.Quaternion
  order: THREE.EulerOrder
  rest: Map<THREE.Bone, THREE.Vector3>
}

export interface PosePresetResult {
  applied: number
  /** Addresses the viewer can't apply: dials this figure doesn't have, other figures' bones. */
  skipped: string[]
}

const ORDERS = new Set(['XYZ', 'XZY', 'YXZ', 'YZX', 'ZXY', 'ZYX'])
const ZERO = new THREE.Vector3()
const DEG = THREE.MathUtils.DEG2RAD
/** A DAZ figure faces +Z, and the eyeballs are skinned with the bone at rest, so this is the gaze. */
const GAZE = new THREE.Vector3(0, 0, 1)
const _eye = new THREE.Vector3()
const _dir = new THREE.Vector3()
const _q = new THREE.Quaternion()
const _aim = new THREE.Quaternion()
const _euler = new THREE.Euler()

/** Eyeball bones: Genesis `lEye`/`rEye`, and the "Left Eye" names older figures use. Not lids or lashes. */
export function isEyeBone(name: string): boolean {
  return /^(l|r|left|right)[\s_-]?eye(ball)?$/i.test(name)
}

/**
 * Euler order three.js composes for a DAZ rotation_order. DAZ applies the first (twist) axis
 * innermost, i.e. "XYZ" rotates about X, then Y, then Z in the bone's frame: R = Rz·Ry·Rx, which
 * three calls 'ZYX'.
 */
export function threeOrder(dazOrder: string): THREE.EulerOrder {
  const o = ORDERS.has(dazOrder) ? dazOrder : 'XYZ'
  return o.split('').reverse().join('') as THREE.EulerOrder
}

function groupOf(name: string): string {
  const n = name.toLowerCase()
  if (/^(l|r)?(eye|ear)|brow|lid|lip|cheek|nose|nostril|jaw|tongue|teeth|mouth|chin|squint|nasolabial|face|forehead|temple|upperfacerig|lowerfacerig|belowjaw|center|lash/.test(n)) return 'Face'
  if (/^(head|neck|necklower|neckupper)/.test(n)) return 'Head & neck'
  if (/^(hip|pelvis|abdomen|chest|spine|lpectoral|rpectoral|pectoral)/.test(n)) return 'Torso'
  const side = n.startsWith('l') ? 'Left' : n.startsWith('r') ? 'Right' : ''
  if (side && /(collar|shldr|forearm|hand|carpal|thumb|index|mid|ring|pinky)/.test(n)) return `${side} arm`
  if (side && /(thigh|shin|foot|toe|metatarsal|heel)/.test(n)) return `${side} leg`
  return 'Other'
}

export class PoseRig {
  readonly bones: PoseBone[] = []
  /** Called with every bone whose transform changed (followers included). */
  onChange: ((bones: THREE.Bone[]) => void) | null = null
  /** Called while correctives load ("Loading joint correctives") and when done (null). */
  onBusy: ((message: string | null) => void) | null = null

  /** Re-evaluates the figure's formulas after a pose change (FigureDriver). */
  driver: { update(): void } | null = null
  /** Called with every bone whose rest position moved (joint centres): skins bound to them need re-binding. */
  onRest: ((bones: THREE.Bone[]) => void) | null = null

  private byName = new Map<string, PoseBone>()
  private byId = new Map<string, PoseBone>()
  private byBone = new Map<THREE.Bone, PoseBone>()
  /** Formula contributions on top of the posed values, by "bone id|kind|axis". */
  private driven = new Map<string, number>()
  /** Joint centre offsets from formulas (cm, figure space), by bone id, relative to the load. */
  private centerOffsets = new Map<string, THREE.Vector3>()
  /** Each bone's rest position with no centre offsets: the main bones' and their followers'. */
  private restBase = new Map<THREE.Bone, THREE.Vector3>()
  private correctivesLoading: Promise<void> | null = null

  constructor(
    private main: Rig,
    followers: Rig[],
    private morphs: MorphSet,
    private loadCorrectives?: () => Promise<void>,
  ) {
    for (const [id, bone] of main.bones) {
      const d = bone.userData.dson as JointData | undefined
      if (!d) continue
      const axes: PoseAxis[] = []
      const add = (kind: PoseChannelKind, list: JointChannel[]) => {
        for (const c of list) if (!c.locked && c.max > c.min) axes.push({ ...c, kind, initial: c.value })
      }
      add('rotation', d.rotation)
      add('translation', d.translation)
      add('scale', d.scale)
      const order = threeOrder(d.rotationOrder)
      const [ox, oy, oz] = d.orientation
      const pb: PoseBone = {
        id,
        name: bone.name,
        label: d.label ?? bone.name,
        group: bone === main.root ? 'Figure' : groupOf(bone.name),
        bone,
        followers: [],
        axes,
        // the joint frame: orientation is an Euler in the bone's own order, as authored
        orient: new THREE.Quaternion().setFromEuler(new THREE.Euler(ox * DEG, oy * DEG, oz * DEG, (ORDERS.has(d.rotationOrder) ? d.rotationOrder : 'XYZ') as THREE.EulerOrder)),
        order,
        rest: new Map(),
      }
      pb.rest.set(bone, bone.position.clone())
      this.restBase.set(bone, bone.position.clone())
      this.bones.push(pb)
      this.byName.set(bone.name, pb)
      this.byId.set(id, pb)
      this.byBone.set(bone, pb)
    }
    this.addFollowers(followers)
  }

  /** The figure bone a follower bone moves with: same name, then the cross-generation alias, or the figure itself for its root. */
  private leaderOf(rig: Rig, b: THREE.Bone, plan?: { follow: Map<string, string> }): PoseBone | undefined {
    if (b === rig.root) return this.byName.get(this.main.root.name)
    const exact = this.byName.get(b.name)
    if (exact) return exact
    const alias = plan?.follow.get(b.name)
    return alias ? this.byName.get(alias) : undefined
  }

  /**
   * Conforming items (clothing, hair) bring skeletons of their own. A bone follows the figure bone
   * of the same name, or `plan.follow` when the outfit was made for another generation. Bones in
   * `plan.inherit` already move with a parent that follows, so they count as matched and are not
   * given the leader's rotation a second time. Returns the share of bones that follow.
   */
  addFollowers(rigs: Rig[], plan?: { follow: Map<string, string>; inherit: Set<string> }): number {
    let matched = 0
    let total = 0
    const touched = new Set<PoseBone>()
    for (const r of rigs)
      for (const b of r.bones.values()) {
        total++
        const pb = this.leaderOf(r, b, plan)
        if (pb) {
          matched++
          pb.followers.push(b)
          // an item fitted after the joints moved was built at the moved centres: its base is without them
          pb.rest.set(b, b.position.clone())
          this.restBase.set(b, b.position.clone().sub(this.localOffset(pb)))
          touched.add(pb)
          continue
        }
        if (plan?.inherit.has(b.name)) matched++
      }
    const moved: THREE.Bone[] = []
    for (const pb of touched) moved.push(...this.apply(pb))
    if (moved.length) this.onChange?.(moved)
    return total ? matched / total : 1
  }

  removeFollowers(rigs: Rig[]) {
    const drop = new Set<THREE.Bone>()
    for (const r of rigs) for (const b of r.bones.values()) drop.add(b)
    if (!drop.size) return
    for (const pb of this.bones) {
      if (!pb.followers.some((b) => drop.has(b))) continue
      pb.followers = pb.followers.filter((b) => {
        if (!drop.has(b)) return true
        pb.rest.delete(b)
        this.restBase.delete(b)
        return false
      })
    }
  }

  get(name: string): PoseBone | undefined {
    return this.byName.get(name) ?? this.byId.get(name)
  }

  axis(pb: PoseBone, kind: PoseChannelKind, axis: string): PoseAxis | undefined {
    return pb.axes.find((a) => a.kind === kind && a.axis === axis)
  }

  /** Sets one channel (clamped to its limits) and updates the figure. */
  set(bone: string, kind: PoseChannelKind, axis: string, value: number) {
    this.setMany([{ bone, kind, axis, value }])
  }

  setMany(values: { bone: string; kind: PoseChannelKind; axis: string; value: number }[]) {
    const touched = new Set<PoseBone>()
    for (const v of values) {
      const pb = this.get(v.bone)
      const a = pb && this.axis(pb, v.kind, v.axis)
      if (!pb || !a) continue
      a.value = a.clamped ? THREE.MathUtils.clamp(v.value, a.min, a.max) : v.value
      touched.add(pb)
    }
    this.commit(touched)
  }

  /** Every channel back to the value it loaded with. */
  reset() {
    const touched = new Set<PoseBone>()
    for (const pb of this.bones)
      for (const a of pb.axes)
        if (a.value !== a.initial) {
          a.value = a.initial
          touched.add(pb)
        }
    this.commit(touched)
  }

  get changed(): number {
    return this.bones.filter((pb) => pb.axes.some((a) => a.value !== a.initial)).length
  }

  /** Whether the figure has eyeball bones with a rotation channel to aim. */
  get hasEyes(): boolean {
    return this.bones.some((pb) => isEyeBone(pb.name) && pb.axes.some((a) => a.kind === 'rotation'))
  }

  /**
   * Points the eyeballs at a world-space point, such as the camera. The rotation channels become
   * the joint-frame Euler that turns each bone's rest gaze (+Z) onto that point. A formula already
   * bending an eye is left in place: the channel is set so the two together still land on the aim.
   * Returns how many eyes were aimed.
   */
  aimEyes(worldPoint: THREE.Vector3): number {
    const values: { bone: string; kind: PoseChannelKind; axis: string; value: number }[] = []
    let n = 0
    for (const pb of this.bones) {
      if (!isEyeBone(pb.name)) continue
      const angles = this.aimAngles(pb, worldPoint)
      if (!angles) continue
      let wrote = false
      for (const axis of ['x', 'y', 'z'] as const) {
        const a = this.axis(pb, 'rotation', axis)
        if (!a) continue
        const driven = this.driven.get(`${pb.id}|rotation|${axis}`) ?? 0
        const total = a.clamped ? THREE.MathUtils.clamp(angles[axis], a.min, a.max) : angles[axis]
        values.push({ bone: pb.name, kind: 'rotation', axis, value: total - driven })
        wrote = true
      }
      if (wrote) n++
    }
    this.setMany(values)
    return n
  }

  /** Rotation channels, in degrees, that turn this bone's local +Z toward `worldPoint`. */
  private aimAngles(pb: PoseBone, worldPoint: THREE.Vector3): { x: number; y: number; z: number } | null {
    const parent = pb.bone.parent
    if (!parent) return null
    pb.bone.updateWorldMatrix(true, false)
    pb.bone.getWorldPosition(_eye)
    _dir.copy(worldPoint).sub(_eye)
    if (_dir.lengthSq() < 1e-12) return null
    _dir.normalize()
    // the bone quaternion rotates in the parent's frame
    parent.getWorldQuaternion(_q)
    _dir.applyQuaternion(_q.invert())
    _aim.setFromUnitVectors(GAZE, _dir)
    // q = orient · R · orient⁻¹, so the channel Euler is R
    _q.copy(pb.orient).invert().multiply(_aim).multiply(pb.orient)
    _euler.setFromQuaternion(_q, pb.order)
    const deg = THREE.MathUtils.radToDeg
    return { x: deg(_euler.x), y: deg(_euler.y), z: deg(_euler.z) }
  }

  private commit(touched: Set<PoseBone>) {
    if (!touched.size) return
    const moved: THREE.Bone[] = []
    for (const pb of touched) moved.push(...this.apply(pb))
    this.onChange?.(moved)
    // the pose drives correctives (and possibly more): the formulas run again
    this.driver?.update()
    void this.loadCorrectivesOnce()
  }

  /** The value a bone channel is posed at, before formulas add to it. */
  posed(boneId: string, kind: string, axis: string): number | undefined {
    const pb = this.byId.get(boneId) ?? this.byName.get(boneId)
    if (!pb || (kind !== 'rotation' && kind !== 'translation' && kind !== 'scale')) return undefined
    return this.axis(pb, kind, axis)?.value ?? (kind === 'scale' ? 1 : 0)
  }

  /** Whether the rig has this bone (by id or name). */
  hasBone(boneId: string): boolean {
    return this.byId.has(boneId) || this.byName.has(boneId)
  }

  /**
   * Sets what formulas add to bone channels ("bone id|kind|axis" -> amount), and moves the bones
   * whose total changed.
   */
  setDriven(values: Map<string, number>) {
    const touched = new Set<PoseBone>()
    const mark = (key: string) => {
      const pb = this.byId.get(key.slice(0, key.indexOf('|')))
      if (pb) touched.add(pb)
    }
    for (const [key, v] of values) {
      if (Math.abs((this.driven.get(key) ?? 0) - v) < 1e-6) continue
      if (v === 0) this.driven.delete(key)
      else this.driven.set(key, v)
      mark(key)
    }
    for (const key of [...this.driven.keys()]) {
      if (values.has(key)) continue
      this.driven.delete(key)
      mark(key)
    }
    if (!touched.size) return
    const moved: THREE.Bone[] = []
    for (const pb of touched) moved.push(...this.apply(pb))
    this.onChange?.(moved)
  }

  /** The joint centre offset of a bone relative to its parent's: how far its rest position moves. */
  private localOffset(pb: PoseBone): THREE.Vector3 {
    const own = this.centerOffsets.get(pb.id) ?? ZERO
    const parent = pb.bone.parent ? this.byBone.get(pb.bone.parent as THREE.Bone) : undefined
    const up = parent ? (this.centerOffsets.get(parent.id) ?? ZERO) : ZERO
    return own.clone().sub(up)
  }

  /**
   * Moves joint centres by formula offsets (bone id -> cm in figure space, relative to the load):
   * each bone's rest position and its followers' move, the bones are re-posed, and onRest asks for
   * the skins to be re-bound at the new centres.
   */
  setCenterOffsets(offsets: Map<string, THREE.Vector3>) {
    const changed = new Set<string>()
    for (const [id, v] of offsets) if (!(this.centerOffsets.get(id) ?? ZERO).equals(v)) changed.add(id)
    for (const id of this.centerOffsets.keys()) if (!offsets.has(id)) changed.add(id)
    if (!changed.size) return
    this.centerOffsets = new Map([...offsets].map(([id, v]) => [id, v.clone()]))
    // a bone's rest position depends on its own centre and its parent's
    const affected = new Set<PoseBone>()
    for (const id of changed) {
      const pb = this.byId.get(id)
      if (!pb) continue
      affected.add(pb)
      for (const c of pb.bone.children) {
        const child = this.byBone.get(c as THREE.Bone)
        if (child) affected.add(child)
      }
    }
    const moved: THREE.Bone[] = []
    for (const pb of affected) {
      const local = this.localOffset(pb)
      for (const b of pb.rest.keys()) pb.rest.set(b, (this.restBase.get(b) ?? pb.rest.get(b)!).clone().add(local))
      const d = pb.bone.userData.dson as JointData | undefined
      if (d) {
        d.centerBase ??= [...d.center] as [number, number, number]
        const o = this.centerOffsets.get(pb.id) ?? ZERO
        d.center = [d.centerBase[0] + o.x, d.centerBase[1] + o.y, d.centerBase[2] + o.z]
      }
      moved.push(...this.apply(pb))
    }
    this.onRest?.(moved)
    this.onChange?.(moved)
  }

  /**
   * Re-binds skinned meshes to their bones' current rest positions, after joint centres moved: each
   * bone's inverse bind matrix becomes the inverse of where it is at rest now, so the rest pose
   * deforms nothing and a bend pivots at the new centre.
   */
  rebind(meshes: THREE.SkinnedMesh[]) {
    const saved = new Map<THREE.Bone, [THREE.Vector3, THREE.Quaternion, THREE.Vector3]>()
    for (const pb of this.bones)
      for (const [b, rest] of pb.rest) {
        saved.set(b, [b.position.clone(), b.quaternion.clone(), b.scale.clone()])
        b.position.copy(rest)
        b.quaternion.identity()
        b.scale.set(1, 1, 1)
      }
    const top = (o: THREE.Object3D) => {
      while (o.parent) o = o.parent
      return o
    }
    const roots = new Set<THREE.Object3D>(meshes.map(top))
    for (const r of roots) r.updateMatrixWorld(true)
    const m = new THREE.Matrix4()
    for (const mesh of meshes) {
      const sk = mesh.skeleton
      if (!sk || !sk.bones.some((b) => saved.has(b))) continue
      // three skins as matrixWorld · bindMatrix⁻¹ · bone · inverse · bindMatrix ('attached' mode)
      m.copy(mesh.matrixWorld).multiply(mesh.bindMatrix.clone().invert())
      sk.bones.forEach((b, i) => sk.boneInverses[i].copy(b.matrixWorld).invert().multiply(m))
    }
    for (const [b, [p, q, s]] of saved) {
      b.position.copy(p)
      b.quaternion.copy(q)
      b.scale.copy(s)
    }
    for (const r of roots) r.updateMatrixWorld(true)
  }

  /** Writes a bone's channels into it and its followers; returns the bones moved. */
  private apply(pb: PoseBone): THREE.Bone[] {
    const v = (kind: PoseChannelKind, axis: string, fallback: number) => (this.axis(pb, kind, axis)?.value ?? fallback) + (this.driven.get(`${pb.id}|${kind}|${axis}`) ?? 0)
    const e = new THREE.Euler(v('rotation', 'x', 0) * DEG, v('rotation', 'y', 0) * DEG, v('rotation', 'z', 0) * DEG, pb.order)
    // rotate about the joint's own axes: orient · R · orient⁻¹
    const q = pb.orient.clone().multiply(new THREE.Quaternion().setFromEuler(e)).multiply(pb.orient.clone().invert())
    const t = new THREE.Vector3(v('translation', 'x', 0), v('translation', 'y', 0), v('translation', 'z', 0))
    const g = v('scale', 'general', 1)
    const s = new THREE.Vector3(v('scale', 'x', 1) * g, v('scale', 'y', 1) * g, v('scale', 'z', 1) * g)
    const moved: THREE.Bone[] = []
    for (const [b, rest] of pb.rest) {
      b.quaternion.copy(q)
      b.position.copy(rest).add(t)
      b.scale.copy(s)
      b.updateMatrixWorld(true)
      moved.push(b)
    }
    return moved
  }

  // ---------------------------------------------------------------- joint correctives

  /** Loads the figure's joint correctives on the first pose change; the driver evaluates them. */
  loadCorrectivesOnce(): Promise<void> {
    if (!this.loadCorrectives) return Promise.resolve()
    if (this.correctivesLoading) return this.correctivesLoading
    this.correctivesLoading = (async () => {
      this.onBusy?.('Loading joint correctives')
      try {
        await this.loadCorrectives!()
      } catch (e) {
        console.warn('joint correctives unavailable', e)
      } finally {
        this.onBusy?.(null)
      }
      this.driver?.update()
    })()
    return this.correctivesLoading
  }

  // ---------------------------------------------------------------- presets

  /** Applies a DAZ pose preset (.duf `scene.animations`). */
  applyPreset(doc: { scene?: { animations?: { url?: string; keys?: unknown[][] }[] } }): PosePresetResult {
    const values: { bone: string; kind: PoseChannelKind; axis: string; value: number }[] = []
    const morphValues: [string, number][] = []
    const skipped: string[] = []
    const root = this.bones.find((pb) => pb.group === 'Figure')
    for (const a of doc.scene?.animations ?? []) {
      const url = String(a.url ?? '')
      const key = a.keys?.[a.keys.length - 1]
      const value = Array.isArray(key) ? Number(key[1]) : NaN
      if (!Number.isFinite(value)) continue
      // name://@selection/<bone>:?rotation/x/value  |  name://@selection#<modifier>:?value/value
      let m = url.match(/^name:\/\/@selection(?:\/([^:#]*))?(?:#([^:]*))?:\?(.*)$/)
      let boneName: string | undefined
      let modifier: string | undefined
      let prop: string
      if (m) {
        boneName = m[1] ? decodeURIComponent(m[1]) : undefined
        modifier = m[2] ? decodeURIComponent(m[2]) : undefined
        prop = m[3]
      } else {
        // hierarchical: <sceneNode>:/data/...dsf#<boneId>?rotation/x/value
        m = url.match(/^[^:]*:[^#]*#([^?]+)\?(.*)$/)
        if (!m) {
          skipped.push(url)
          continue
        }
        boneName = decodeURIComponent(m[1])
        prop = m[2]
      }
      prop = prop.replace(/\/value$/, '')
      if (modifier) {
        if (prop !== 'value') continue
        const ch = this.morphs.channels.find((c) => c.name === modifier)
        if (ch) morphValues.push([modifier, value])
        else if (value !== 0) skipped.push(modifier)
        continue
      }
      const pb = boneName ? this.get(boneName) : root
      const pm = prop.match(/^(rotation|translation|scale)\/(x|y|z|general)$/)
      if (!pb || !pm) {
        if (value !== 0 && pm) skipped.push(`${boneName ?? 'figure'} ${prop}`)
        continue
      }
      if (this.axis(pb, pm[1] as PoseChannelKind, pm[2])) values.push({ bone: pb.name, kind: pm[1] as PoseChannelKind, axis: pm[2], value })
    }
    this.setMany(values)
    if (morphValues.length) this.morphs.setMany(morphValues)
    return { applied: values.length + morphValues.length, skipped }
  }
}
