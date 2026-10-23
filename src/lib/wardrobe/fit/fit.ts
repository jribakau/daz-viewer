// Cross-generation fitting of one worn item: alias the skeleton, carry the rest cage onto the
// target figure bone by bone, correct it toward the target body's shape, and push it out of the
// body. An item made for the figure's own generation is left exactly as authored.

import * as THREE from 'three/webgpu'
import type { AssetSource } from '../../ipc'
import type { DsonFigure, DsonItem } from '../../loaders/dson/figure'
import type { DsonMesh } from '../../loaders/dson/geometry'
import type { JointData, Rig } from '../../loaders/dson/skin'
import { bindToSurface, type BindSurface, type SurfaceBinding } from '../../loaders/dson/bind'
import { meshWorker } from '../../workers/mesh'
import type { MorphSet } from '../../morphs/MorphSet'
import { isSimulated } from '../../loaders/dson/dforce'
import { loadBaseCage } from './bases'
import { planLeaders, type BoneRef } from './bones'
import { pushOut, smoothCorrection } from './collide'
import { genderHint, GENERATION_LABEL, identifyGeneration, sameRig, sameTopology, type Generation } from './generation'
import { LIMB, limbFilter, limbOfBone, regionOf, vertexLimbs } from './regions'
import { applyLimbBox, findSlot, limbBox, rigidPlan, rigidPositions, shapeCorrection, type LimbBox, type SkelBone } from './transfer'

export interface FitDetail {
  source: Generation
  target: Generation
  /** Whether the base mesh of the source generation was found, so the shape was corrected too. */
  shaped: boolean
  /** Item bone name → figure bone name, for the pose rig. */
  follow: Map<string, string>
  /** Item bones that inherit a followed ancestor. */
  inherit: Set<string>
  /** "Genesis 8 outfit on Genesis 9, refitted to its skeleton and shape." */
  note: string
}

export interface FitEnv {
  rel: string
  figureFolder: string
  figure: DsonFigure
  library: AssetSource | undefined
  /** The figure's morphs, so a fit that lands after they were captured updates their base. */
  morphs?: MorphSet
}

function boneRefs(item: DsonItem): BoneRef[] {
  const refs: BoneRef[] = []
  for (const rig of item.rigs)
    for (const bone of rig.bones.values()) refs.push({ name: bone.name, parent: bone.parent?.type === 'Bone' ? bone.parent.name : null })
  return refs
}

/** A rig's bones at the centres their files give: the space the unmorphed meshes are in. */
function skeletonOf(rigs: Rig[]): SkelBone[] {
  const out: SkelBone[] = []
  for (const rig of rigs)
    for (const bone of rig.bones.values()) {
      const d = bone.userData.dson as JointData | undefined
      const c = d?.centerAuthored ?? d?.center
      if (!c) continue
      out.push({ name: bone.name, parent: bone.parent?.type === 'Bone' ? bone.parent.name : null, center: [c[0], c[1], c[2]] })
    }
  return out
}

function meshOf(mesh: THREE.Mesh): DsonMesh | null {
  return (mesh.userData.dsonMesh as DsonMesh | undefined) ?? null
}

async function writeCage(mesh: THREE.Mesh, positions: Float32Array, morphs?: MorphSet) {
  const dm = meshOf(mesh)
  if (!dm || positions.length !== dm.basePositions.length) return
  // a new array: copyDsonMesh shares basePositions with the cached cage, and this must not
  const kept = positions.slice()
  const copy = positions.slice()
  const out = await meshWorker.call('shiftCage', { key: dm.meshKey, positions: copy }, [copy.buffer])
  const pos = dm.geometry.attributes.position as THREE.BufferAttribute
  const arr = pos.array as Float32Array
  if (arr.length !== out.delta.length) return
  // The base-to-target cache is keyed by this array. shiftCage only updates the worker copy in
  // place, and shiftBase only updates the morph replay base, so this is the identity that changes.
  dropBaseTarget(dm.basePositions)
  dm.basePositions = kept
  for (let i = 0; i < arr.length; i++) arr[i] += out.delta[i]
  pos.needsUpdate = true
  dm.geometry.computeBoundingBox()
  dm.geometry.computeBoundingSphere()
  dm.recomputeNormals()
  // absorb() may already have snapshotted this buffer. The same delta has to land in that base,
  // or the next morph rebuild puts the pre-fit shape back.
  morphs?.shiftBase(mesh, out.delta)
}

function limbsOf(dm: DsonMesh): Int16Array {
  const skin = dm.cageSkin
  return vertexLimbs(dm.dsonVertexCount, skin, skin ? skin.bones.map((b) => limbOfBone(b.name)) : [])
}

/** Pushes what ended just under the skin back out, smoothing the push over the garment. */
function collide(positions: Float32Array, tris: ArrayLike<number>, body: BindSurface): Float32Array {
  const binding = bindToSurface(body, { positions })
  return smoothCorrection(positions, pushOut(positions, body, binding, 0.15), tris)
}

interface BaseTargetEntry {
  source: Generation
  gender: 'female' | 'male' | null
  figureTris: Uint32Array
  /** Loaded source cage, before the bone transfer. A replaced array misses. */
  sourcePositions: Float32Array
  /** Source cage after the bone transfer. Content that differs replaces the entry. */
  transferred: Float32Array
  bodyLimbs: Int16Array
  baseLimbs: Int16Array
  binding: SurfaceBinding
}

/** Keyed by the figure cage positions. writeCage replaces that array and drops the entry. */
const baseTargetCache = new WeakMap<Float32Array, BaseTargetEntry[]>()

function dropBaseTarget(figurePositions: Float32Array) {
  baseTargetCache.delete(figurePositions)
}

function sameNums(a: ArrayLike<number>, b: ArrayLike<number>): boolean {
  if (a === b) return true
  if (a.length !== b.length) return false
  for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) return false
  return true
}

/**
 * Binds the transferred source base to the figure cage once per figure pair. A later mesh, and a
 * later wear of the same generation and gender, reuse it. A different source generation, gender,
 * figure cage or transferred base misses. The garment-to-base bind and the collide bind do not.
 */
export function baseToTargetBinding(
  source: Generation,
  gender: 'female' | 'male' | null,
  figure: BindSurface,
  transferred: Float32Array,
  sourcePositions: Float32Array,
  bodyLimbs: Int16Array,
  baseLimbs: Int16Array,
): SurfaceBinding {
  const list = baseTargetCache.get(figure.positions) ?? []
  const hit = list.find(
    (e) =>
      e.source === source &&
      e.gender === gender &&
      e.figureTris === figure.tris &&
      e.sourcePositions === sourcePositions &&
      sameNums(e.transferred, transferred) &&
      sameNums(e.bodyLimbs, bodyLimbs) &&
      sameNums(e.baseLimbs, baseLimbs),
  )
  if (hit) return hit.binding
  const binding = bindToSurface(figure, { positions: transferred }, undefined, limbFilter(bodyLimbs, baseLimbs))
  const entry: BaseTargetEntry = { source, gender, figureTris: figure.tris, sourcePositions, transferred, bodyLimbs, baseLimbs, binding }
  const next = list.filter((e) => !(e.source === source && e.gender === gender && e.sourcePositions === sourcePositions))
  next.push(entry)
  baseTargetCache.set(figure.positions, next)
  return binding
}

/** The source and target generations when `item` was made for another one, else null. */
export function generationsOf(item: DsonItem, env: Pick<FitEnv, 'rel' | 'figureFolder' | 'figure'>): { source: Generation; target: Generation } | null {
  const names = [...env.figure.rig.bones.values()].map((b) => b.name)
  const source = identifyGeneration({ path: env.rel, bones: boneRefs(item).map((b) => b.name), conformTarget: item.conformTarget })
  const target = identifyGeneration({ path: env.figureFolder, bones: names })
  return source && target && !sameRig(source, target) ? { source, target } : null
}

/**
 * Fits `item` onto `env.figure` when it was made for another generation, and returns how; null
 * leaves it untouched. The caller hands `follow` and `inherit` to the pose rig.
 */
export async function fitItem(item: DsonItem, env: FitEnv): Promise<FitDetail | null> {
  const gens = generationsOf(item, env)
  if (!gens) return null
  const { source, target } = gens
  const figureNames = [...env.figure.rig.bones.values()].map((b) => b.name)
  const leaders = planLeaders(boneRefs(item), figureNames)
  const figureSkeleton = skeletonOf([env.figure.rig])
  const rigid = rigidPlan(skeletonOf(item.rigs), figureSkeleton)
  const body = env.figure.body.dson
  const bodySurface: BindSurface = { positions: body.basePositions, tris: body.dsonTris }
  const region = regionOf(`${env.rel}/${item.label}`, boneRefs(item).map((b) => b.name))

  // the source base, carried through the same bone transfer, is what the garment was shaped around
  const cage = env.library ? await loadBaseCage(env.library, source, genderHint(env.rel)) : null
  let base: { surface: BindSurface; limbs: Int16Array } | null = null
  if (cage) {
    const plan = rigidPlan(cage.skeleton, figureSkeleton)
    const moved = rigidPositions(cage.positions, cage.skin, cage.skeleton.map((b) => plan.get(b.name)))
    base = { surface: { positions: moved, tris: cage.tris }, limbs: vertexLimbs(moved.length / 3, cage.skin, cage.skeleton.map((b) => limbOfBone(b.name))) }
  }
  const bodyLimbs = limbsOf(body)
  const footwear = region === 'shoe' || region === 'boot' || region === 'boot-thigh'
  // The base-to-target search does not depend on the garment. Footwear never asks for it.
  let pair: SurfaceBinding | undefined
  if (!footwear && base && cage && !sameTopology(source, target))
    pair = baseToTargetBinding(source, genderHint(env.rel), bodySurface, base.surface.positions, cage.positions, bodyLimbs, base.limbs)
  // footwear skips the shape correction, so the foot's proportions come from a box fit
  const feet: [number, LimbBox][] = []
  if (footwear && base)
    for (const [side, limb] of [['l', LIMB.lfoot], ['r', LIMB.rfoot]] as const) {
      const foot = findSlot(figureSkeleton, side, 'foot')
      const toes = findSlot(figureSkeleton, side, 'toes')
      if (!foot || !toes) continue
      const dir: [number, number, number] = [toes.center[0] - foot.center[0], toes.center[1] - foot.center[1], toes.center[2] - foot.center[2]]
      const box = limbBox(dir, foot.center, base.surface.positions, (v) => base.limbs[v] === limb, body.basePositions, (v) => bodyLimbs[v] === limb)
      if (box) feet.push([limb, box])
    }

  for (const mesh of item.meshes) {
    const dm = meshOf(mesh)
    if (!dm?.cageSkin) continue
    const skin = dm.cageSkin
    let positions = rigidPositions(dm.basePositions, skin, skin.bones.map((b) => rigid.get(b.name)))
    for (const [limb, box] of feet) {
      const on = skin.bones.map((b) => limbOfBone(b.name) === limb)
      positions = applyLimbBox(box, positions, (v) => {
        let w = 0
        for (let i = skin.start[v]; i < skin.start[v + 1]; i++) if (on[skin.bone[i]]) w += skin.weight[i]
        return Math.min(1, w)
      })
    }
    // footwear keeps the bone transfer and the foot box: a heel's rest is often its posed shape
    // (the foot already pointed), which a correction measured against the flat base would bend
    if (!footwear) {
      if (base) {
        const itemLimbs = limbsOf(dm)
        positions = shapeCorrection(positions, dm.dsonTris, base.surface, bodySurface, {
          sameTopology: sameTopology(source, target),
          baseFilter: limbFilter(bodyLimbs, base.limbs),
          itemFilter: limbFilter(base.limbs, itemLimbs),
          baseToTarget: pair,
        })
      }
      // a dynamic surface owns collision; baking the push into the cage would become its rest length
      if (!isSimulated(mesh.userData.dforce)) positions = collide(positions, dm.dsonTris, bodySurface)
    }
    await writeCage(mesh, positions, env.morphs)
  }

  const how = base ? 'refitted to its skeleton and shape' : `refitted to its skeleton (the ${GENERATION_LABEL[source]} base figure isn't installed, so its shape wasn't matched)`
  return {
    source,
    target,
    shaped: !!base,
    follow: leaders.follow,
    inherit: leaders.inherit,
    note: `${GENERATION_LABEL[source]} outfit on ${GENERATION_LABEL[target]}, ${how}.`,
  }
}
