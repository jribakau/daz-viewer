// Posing for DAZ figures: per-bone rotation (degrees), translation (cm) and scale channels with
// the figure's own limits, applied the DAZ way: about each joint's orientation, in its rotation
// order. Conforming clothing has its own skeleton with the same bone names; those bones follow.
// Joint corrective morphs (formula-driven by bone rotations) are evaluated after every change.

import * as THREE from 'three/webgpu'
import type { JointChannel, JointData, Rig } from '../loaders/dson/skin'
import type { MorphSet } from '../morphs/MorphSet'
import { evaluate, parseInput, type Formula } from './formulas'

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

/** Joint correctives for one figure: their formulas and the morph channels they drive. */
export interface Correctives {
  formulas: Formula[]
  /** Modifier id -> [min, max] when the channel is clamped. */
  clamps: Map<string, [number, number]>
  /** Base value of a modifier that no sum formula writes (e.g. "JCMs On" = 1). */
  bases: Map<string, number>
  /** Modifier ids that have a morph registered in the MorphSet. */
  morphs: Set<string>
  file: string
}

export interface PosePresetResult {
  applied: number
  /** Addresses the viewer can't apply yet (pose controller dials, other figures). */
  skipped: string[]
}

const ORDERS = new Set(['XYZ', 'XZY', 'YXZ', 'YZX', 'ZXY', 'ZYX'])
const DEG = THREE.MathUtils.DEG2RAD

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

  private byName = new Map<string, PoseBone>()
  private byId = new Map<string, PoseBone>()
  private correctives: Correctives | null = null
  private correctivesLoading: Promise<void> | null = null
  private lastCorrective = new Map<string, number>()

  constructor(
    private main: Rig,
    followers: Rig[],
    private morphs: MorphSet,
    private loadCorrectives?: () => Promise<Correctives | null>,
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
      this.bones.push(pb)
      this.byName.set(bone.name, pb)
      this.byId.set(id, pb)
    }
    this.addFollowers(followers)
  }

  /** The figure bone a follower bone moves with: same name, or the figure itself for its root. */
  private leaderOf(rig: Rig, b: THREE.Bone): PoseBone | undefined {
    return b === rig.root ? this.byName.get(this.main.root.name) : this.byName.get(b.name)
  }

  /**
   * Conforming items (clothing, hair) bring skeletons of their own with the figure's bone names;
   * those bones take on the current pose and follow from then on. Returns the share of the items'
   * bones that found a figure bone: low when an item was made for another figure.
   */
  addFollowers(rigs: Rig[]): number {
    let matched = 0
    let total = 0
    const touched = new Set<PoseBone>()
    for (const r of rigs)
      for (const b of r.bones.values()) {
        total++
        const pb = this.leaderOf(r, b)
        if (!pb) continue
        matched++
        pb.followers.push(b)
        pb.rest.set(b, b.position.clone())
        touched.add(pb)
      }
    const moved: THREE.Bone[] = []
    for (const pb of touched) moved.push(...this.apply(pb))
    if (moved.length) this.onChange?.(moved)
    return total ? matched / total : 1
  }

  removeFollowers(rigs: Rig[]) {
    for (const r of rigs)
      for (const b of r.bones.values()) {
        const pb = this.leaderOf(r, b)
        if (!pb) continue
        pb.followers = pb.followers.filter((x) => x !== b)
        pb.rest.delete(b)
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

  private commit(touched: Set<PoseBone>) {
    if (!touched.size) return
    const moved: THREE.Bone[] = []
    for (const pb of touched) moved.push(...this.apply(pb))
    this.onChange?.(moved)
    void this.updateCorrectives()
  }

  /** Writes a bone's channels into it and its followers; returns the bones moved. */
  private apply(pb: PoseBone): THREE.Bone[] {
    const v = (kind: PoseChannelKind, axis: string, fallback: number) => this.axis(pb, kind, axis)?.value ?? fallback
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

  private async updateCorrectives() {
    if (!this.correctives) {
      if (!this.loadCorrectives) return
      this.correctivesLoading ??= (async () => {
        this.onBusy?.('Loading joint correctives')
        try {
          this.correctives = await this.loadCorrectives!()
        } catch (e) {
          console.warn('joint correctives unavailable', e)
        } finally {
          this.onBusy?.(null)
        }
      })()
      await this.correctivesLoading
      if (!this.correctives) return
    }
    const c = this.correctives
    const values = new Map<string, number>()
    const read = (url: string): number | undefined => {
      const input = parseInput(url, c.file)
      if (!input) return undefined
      if (input.kind === 'bone') {
        const pb = this.byId.get(input.id) ?? this.byName.get(input.id)
        if (!pb) return undefined
        const a = this.axis(pb, input.channel, input.axis)
        return a?.value ?? (input.channel === 'scale' ? 1 : 0)
      }
      return values.get(input.id) ?? c.bases.get(input.id) ?? this.morphs.channels.find((ch) => ch.name === input.id)?.value
    }
    // a few passes settle chains (controller -> corrective); correctives are shallow
    for (let pass = 0; pass < 3; pass++) {
      const sums = new Map<string, number>()
      const mults = new Map<string, number>()
      for (const f of c.formulas) {
        const r = evaluate(f.ops, read)
        if (r === undefined) continue
        if (f.stage === 'sum') sums.set(f.output, (sums.get(f.output) ?? 0) + r)
        else mults.set(f.output, (mults.get(f.output) ?? 1) * r)
      }
      for (const [id, sum] of sums) {
        let v = sum * (mults.get(id) ?? 1)
        const clamp = c.clamps.get(id)
        if (clamp) v = THREE.MathUtils.clamp(v, clamp[0], clamp[1])
        values.set(id, v)
      }
    }
    const changes: [string, number][] = []
    for (const id of c.morphs) {
      const v = values.get(id) ?? 0
      if (Math.abs((this.lastCorrective.get(id) ?? 0) - v) > 1e-4) {
        this.lastCorrective.set(id, v)
        changes.push([id, v])
      }
    }
    if (changes.length) this.morphs.setMany(changes)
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
    if (morphValues.length) for (const [n, v] of morphValues) this.morphs.set(n, v)
    return { applied: values.length + morphValues.length, skipped }
  }
}
