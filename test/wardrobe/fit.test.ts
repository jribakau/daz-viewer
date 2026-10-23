// Cross-generation fitting: bone aliases, generation detection, the bone-by-bone rest transfer,
// the shape correction, and the collision push. Joint centres are the real Genesis 8 Female and
// Genesis 9 ones, so the suite does not need a DAZ library.

import { afterEach, describe, expect, it, vi } from 'vitest'
import * as THREE from 'three/webgpu'
import { MorphSet } from '../../src/lib/morphs/MorphSet'
import { fitCenters, type DsonFigure, type DsonItem } from '../../src/lib/loaders/dson/figure'
import type { DsonMesh } from '../../src/lib/loaders/dson/geometry'
import type { Rig, JointData } from '../../src/lib/loaders/dson/skin'
import { PoseRig } from '../../src/lib/pose/PoseRig'
import { bindToSurface, type BindSurface, type SurfaceBinding } from '../../src/lib/loaders/dson/bind'
import * as bindMod from '../../src/lib/loaders/dson/bind'
import { matchBone, planLeaders } from '../../src/lib/wardrobe/fit/bones'
import { pushOut } from '../../src/lib/wardrobe/fit/collide'
import { generationFromBones, generationFromPath, identifyGeneration, sameRig } from '../../src/lib/wardrobe/fit/generation'
import { retargetFootPose } from '../../src/lib/wardrobe/fit/heel'
import { LIMB, limbFilter, limbOfBone, regionOf } from '../../src/lib/wardrobe/fit/regions'
import { applyLimbBox, laplacian, limbBox, rigidPlan, rigidPositions, shapeCorrection, SHAPE_DEFAULTS, type SkelBone } from '../../src/lib/wardrobe/fit/transfer'
import { baseToTargetBinding, fitItem, type FitEnv } from '../../src/lib/wardrobe/fit/fit'
import * as bases from '../../src/lib/wardrobe/fit/bases'
import { meshJobs } from '../../src/lib/workers/meshJobs'
import { newMeshKey } from '../../src/lib/workers/mesh'

const G9 = [
  'hip', 'pelvis', 'l_thigh', 'l_shin', 'l_foot', 'l_toes', 'l_bigtoe1', 'l_bigtoe2', 'l_indextoe1', 'l_pinkytoe1', 'l_metatarsal',
  'l_thightwist1', 'l_thightwist2', 'spine1', 'spine2', 'spine3', 'spine4', 'l_shoulder', 'l_upperarm', 'l_forearm', 'l_hand',
  'l_indexmetacarpal', 'l_index1', 'l_forearmtwist1', 'l_upperarmtwist1', 'neck1', 'neck2', 'head', 'r_foot', 'r_toes',
]

// left leg, foot and toes of each base figure (cm)
const G8F_LEG: SkelBone[] = [
  { name: 'hip', parent: null, center: [0, 99.4, 0.6] },
  { name: 'lThighBend', parent: 'hip', center: [8.2, 91.4, 0.4] },
  { name: 'lThighTwist', parent: 'lThighBend', center: [8.2, 91.4, 0.4] },
  { name: 'lShin', parent: 'lThighTwist', center: [14.3, 50.63, -1.76] },
  { name: 'lFoot', parent: 'lShin', center: [20.51, 8.32, -4.65] },
  { name: 'lMetatarsals', parent: 'lFoot', center: [20.62, 7.78, -5.42] },
  { name: 'lToe', parent: 'lMetatarsals', center: [24.63, 3.09, 7.04] },
  { name: 'lSmallToe4', parent: 'lToe', center: [26.93, -3.75, -1.62] },
  { name: 'lSmallToe2', parent: 'lToe', center: [24.5, -3.48, 0.19] },
]
const G9_LEG: SkelBone[] = [
  { name: 'hip', parent: null, center: [0, 97, 0.5] },
  { name: 'l_thigh', parent: 'hip', center: [8.1, 89.9, 0.3] },
  { name: 'l_thightwist1', parent: 'l_thigh', center: [8.5, 75, 0] },
  { name: 'l_shin', parent: 'l_thigh', center: [9.34, 48.19, -1.78] },
  { name: 'l_foot', parent: 'l_shin', center: [11.01, 6.45, -4.65] },
  { name: 'l_toes', parent: 'l_foot', center: [14.37, 1.67, 8.25] },
  { name: 'l_metatarsal', parent: 'l_foot', center: [11.07, 6.36, -4.39] },
  { name: 'l_pinkytoe1', parent: 'l_toes', center: [16.5, 1.8, 6.5] },
]

describe('generation', () => {
  it('reads the figure out of a library path, with 8.1 before 8', () => {
    expect(generationFromPath('People/Genesis 8.1/Clothing/Shoes/Heel.duf')).toBe('g8.1')
    expect(generationFromPath('People/Genesis 8 Female/Clothing/Angel Secrets/Angels Secrets HighHeels.duf')).toBe('g8')
    expect(generationFromPath('data/DAZ 3D/Genesis 9/Base/Genesis9.dsf')).toBe('g9')
    expect(generationFromPath('data/DAZ 3D/Genesis 3/Female/Genesis3Female.dsf')).toBe('g3')
  })

  it('reads the figure out of real skeletons, Genesis 9 twist helpers included', () => {
    expect(generationFromBones(G9)).toBe('g9')
    expect(generationFromBones(['hip', 'lThighBend', 'lThighTwist', 'lShin', 'lFoot'])).toBe('g8')
    expect(generationFromBones(['hip', 'lThighBend', 'lThighTwist', 'lHeel'])).toBe('g3')
    expect(generationFromBones(['hip', 'lThigh', 'lShin', 'abdomen'])).toBe('g2')
    expect(identifyGeneration({ path: 'Clothes/Dress.duf', conformTarget: '/data/DAZ%203D/Genesis%208/Female/Genesis8Female.dsf' })).toBe('g8')
  })

  it('fits nothing between Genesis 8 and 8.1', () => {
    expect(sameRig('g8', 'g8.1')).toBe(true)
    expect(sameRig('g8', 'g9')).toBe(false)
  })
})

describe('bone alias', () => {
  it('maps Genesis 8 onto Genesis 9 by anatomy, never across the body', () => {
    expect(matchBone('lThighBend', G9)).toBe('l_thigh')
    expect(matchBone('lThighTwist', G9)).toBe('l_thigh')
    expect(matchBone('lMetatarsals', G9)).toBe('l_metatarsal')
    expect(matchBone('lToe', G9)).toBe('l_toes')
    expect(matchBone('lBigToe', G9)).toBe('l_bigtoe1')
    expect(matchBone('lBigToe_2', G9)).toBe('l_bigtoe2')
    expect(matchBone('lSmallToe4', G9)).toBe('l_pinkytoe1')
    expect(matchBone('lSmallToe2', G9)).toBe('l_toes')
    expect(matchBone('lCollar', G9)).toBe('l_shoulder')
    expect(matchBone('lShldrBend', G9)).toBe('l_upperarm')
    expect(matchBone('lForearmTwist', G9)).toBe('l_forearm')
    expect(matchBone('lCarpal1', G9)).toBe('l_indexmetacarpal')
    expect(matchBone('abdomenLower', G9)).toBe('spine1')
    expect(matchBone('chestUpper', G9)).toBe('spine4')
    expect(matchBone('neckUpper', G9)).toBe('neck2')
    expect(matchBone('lFoot', ['r_foot'])).toBeUndefined()
    expect(matchBone('l_thigh', G9)).toBe('l_thigh')
  })

  it('maps Genesis 9 back onto Genesis 8, preferring the bend bone over its twist', () => {
    const g8 = ['hip', 'lThighBend', 'lThighTwist', 'lShin', 'lShldrBend', 'lShldrTwist', 'lCollar', 'lMetatarsals', 'lToe']
    expect(matchBone('l_thigh', g8)).toBe('lThighBend')
    expect(matchBone('l_thightwist1', g8)).toBe('lThighBend')
    expect(matchBone('l_upperarm', g8)).toBe('lShldrBend')
    expect(matchBone('l_shoulder', g8)).toBe('lCollar')
    expect(matchBone('l_metatarsal', g8)).toBe('lMetatarsals')
  })

  it('lets a twist bone inherit the bend instead of copying the leader twice', () => {
    const plan = planLeaders(
      [
        { name: 'Shirt', parent: null },
        { name: 'lThighBend', parent: 'Shirt' },
        { name: 'lThighTwist', parent: 'lThighBend' },
        { name: 'lShin', parent: 'lThighTwist' },
      ],
      G9,
    )
    expect(plan.follow.get('lThighBend')).toBe('l_thigh')
    expect(plan.follow.has('lThighTwist')).toBe(false)
    expect(plan.inherit.has('lThighTwist')).toBe(true)
    expect(plan.follow.get('lShin')).toBe('l_shin')
  })

  it('follows the aliased bone and takes its joint centre', () => {
    const hip = bone('hip', [0, 0, 0])
    const thigh = bone('l_thigh', [4, 5, 6])
    hip.add(thigh)
    const main: Rig = { root: hip, bones: new Map([['hip', hip], ['l_thigh', thigh]]) }
    const centers = fitCenters([{ id: 'bend', type: 'bone', name: 'lThighBend' }], undefined, main, true)
    expect(centers.get('bend')).toEqual([4, 5, 6])

    const shirt = bone('Shirt', [0, 0, 0])
    const bend = bone('lThighBend', [0, 1, 0])
    const twist = bone('lThighTwist', [0, 2, 0])
    shirt.add(bend)
    bend.add(twist)
    const item: Rig = { root: shirt, bones: new Map([['Shirt', shirt], ['lThighBend', bend], ['lThighTwist', twist]]) }
    const rig = new PoseRig(main, [], new MorphSet())
    const plan = planLeaders(
      [
        { name: 'Shirt', parent: null },
        { name: 'lThighBend', parent: 'Shirt' },
        { name: 'lThighTwist', parent: 'lThighBend' },
      ],
      ['hip', 'l_thigh'],
    )
    const fit = rig.addFollowers([item], plan)
    const leader = rig['bones'].find((p) => p.name === 'l_thigh')
    expect(fit).toBe(1)
    expect(leader?.followers.map((b) => b.name)).toEqual(['lThighBend'])
  })
})

describe('rest transfer', () => {
  const plan = rigidPlan(G8F_LEG, G9_LEG)
  const order = G8F_LEG.map((b) => plan.get(b.name))
  const at = (bone: string, p: [number, number, number]) => {
    const i = G8F_LEG.findIndex((b) => b.name === bone)
    const skin = { start: [0, 1], bone: [i], weight: [1] }
    return [...rigidPositions(Float32Array.from(p), skin, order)]
  }

  it('lands each joint on its Genesis 9 counterpart', () => {
    for (const [s, t] of [['lShin', 'l_shin'], ['lFoot', 'l_foot'], ['lMetatarsals', 'l_metatarsal'], ['lToe', 'l_toes']] as const) {
      const src = G8F_LEG.find((b) => b.name === s)!.center
      const dst = G9_LEG.find((b) => b.name === t)!.center
      at(s, src).forEach((c, k) => expect(c).toBeCloseTo(dst[k], 4))
    }
  })

  it('turns the shin with the leg, so the ankle lands on the Genesis 9 ankle', () => {
    // the Genesis 8 ankle, carried by the shin, ends at the Genesis 9 ankle, not 9 cm outside it
    const ankle = at('lShin', [20.51, 8.32, -4.65])
    expect(ankle[0]).toBeCloseTo(11.01, 0)
    expect(ankle[1]).toBeCloseTo(6.45, 0)
  })

  it('gives a foot the length, width and height of the target foot', () => {
    // a 10 × 4 × 6 source foot box onto a 12 × 4 × 5 target one, along +z
    const box = (sx: number, sy: number, sz: number, y0: number) => {
      const out: number[] = []
      for (let i = 0; i <= 10; i++) for (const x of [-sx / 2, sx / 2]) for (const y of [y0, y0 + sy]) out.push(x, y, (i / 10) * sz)
      return Float32Array.from(out)
    }
    const source = box(4, 6, 10, -2)
    const target = box(4, 5, 12, 0)
    const fit = limbBox([0, 0, 1], [0, 0, 0], source, () => true, target, () => true)!
    // the source sole (y = -2) lands on the target sole (y = 0), the source toe tip on the target's
    const moved = applyLimbBox(fit, Float32Array.from([0, -2, 10]), () => 1)
    expect(moved[1]).toBeCloseTo(0, 0)
    expect(moved[2]).toBeCloseTo(12, 0)
    const half = applyLimbBox(fit, Float32Array.from([0, -2, 10]), () => 0.5)
    expect(half[1]).toBeCloseTo(-1, 0)
  })

  it('moves a bone the figure lacks with its nearest led ancestor', () => {
    // Genesis 9 here has no middle toe: the G8 one rides on the toes
    expect(plan.get('lSmallToe2')).toBe(plan.get('lToe'))
    expect(plan.get('lThighTwist')).toBe(plan.get('lThighBend'))
    expect(plan.get('lSmallToe4')!.to).toEqual([16.5, 1.8, 6.5])
  })
})

describe('shape correction', () => {
  // a 2 × 2 cm floor quad of the source base, and the target 1 cm lower
  const base = { positions: Float32Array.from([0, 0, 0, 2, 0, 0, 0, 0, 2, 2, 0, 2]), tris: Uint32Array.from([0, 2, 1, 1, 2, 3]) }
  const target = { positions: Float32Array.from([0, -1, 0, 2, -1, 0, 0, -1, 2, 2, -1, 2]), tris: base.tris }

  it('moves a hugging garment by the gap between the bases, and leaves a far one', () => {
    const item = Float32Array.from([1, 0.5, 1, 1.2, 0.5, 1, 1, 0.5, 1.2, 1, 9, 1])
    const tris = Uint32Array.from([0, 1, 2])
    const out = shapeCorrection(item, tris, base, target, { sameTopology: true, shape: { near: 1.5, far: 5, cap: 6, smooth: 0 } })
    expect(out[1]).toBeCloseTo(-0.5)
    expect(out[10]).toBeCloseTo(9)
  })

  it('smooths a field toward its neighbours', () => {
    const field = Float32Array.from([0, 0, 0, 3, 0, 0, 0, 0, 0])
    const out = laplacian(field, [0, 1, 2], 3, 1)
    expect(out[3]).toBeLessThan(3)
    expect(out[0]).toBeGreaterThan(0)
  })
})

describe('regions', () => {
  it('classifies footwear and gives every bone its limb', () => {
    expect(regionOf('People/Genesis 8 Female/Clothing/Angel Secrets/Angels Secrets HighHeels.duf', [])).toBe('shoe')
    expect(regionOf('People/Genesis 8/Clothing/Boots/Thigh High.duf', [])).toBe('boot-thigh')
    expect(regionOf('People/Genesis 9/Clothing/Gloves/Long.duf', [])).toBe('glove')
    expect(limbOfBone('lMetatarsals')).toBe(LIMB.lfoot)
    expect(limbOfBone('r_pinkytoe2')).toBe(LIMB.rfoot)
    expect(limbOfBone('lThighTwist')).toBe(LIMB.lthigh)
    expect(limbOfBone('l_shoulder')).toBe(LIMB.larm)
    expect(limbOfBone('lIndex2')).toBe(LIMB.lhand)
  })

  it('keeps a left vertex off the right foot', () => {
    const body = {
      positions: Float32Array.from([0, 0, 0, 0, 1, 0, 0, 0, 1, 5, 0, 0, 5, 1, 0, 5, 0, 1]),
      tris: Uint32Array.from([0, 1, 2, 3, 4, 5]),
    }
    const filter = limbFilter(Int16Array.from([LIMB.lfoot, LIMB.lfoot, LIMB.lfoot, LIMB.rfoot, LIMB.rfoot, LIMB.rfoot]), Int16Array.from([LIMB.lfoot]))
    const binding = bindToSurface(body, { positions: Float32Array.from([4.9, 0.1, 0.1]) }, undefined, filter)
    expect(binding.verts[0]).toBeLessThan(3)
  })
})

describe('heel', () => {
  it('retargets a heel foot pose and ignores a zero one', () => {
    const pose = [
      { bone: 'lFoot', axis: 'x', value: 47 },
      { bone: 'lToe', axis: 'x', value: -46 },
    ]
    expect(retargetFootPose(pose, G9)).toEqual([
      { bone: 'l_foot', kind: 'rotation', axis: 'x', value: 47 },
      { bone: 'l_toes', kind: 'rotation', axis: 'x', value: -46 },
    ])
    expect(retargetFootPose([{ bone: 'lFoot', axis: 'x', value: 0 }], G9)).toEqual([])
  })
})

describe('collision', () => {
  const body = { positions: Float32Array.from([0, 0, 0, 1, 0, 0, 0, 1, 0]), tris: Uint32Array.from([0, 1, 2]) }

  it('moves a vertex just under the skin out of the body', () => {
    const inside = Float32Array.from([0.2, 0.2, -1])
    const pushed = pushOut(inside, body, bindToSurface(body, { positions: inside }), 0.15)
    expect(pushed[2]).toBeGreaterThan(0)
  })

  it('leaves a vertex deep below or off to the side, like a heel stem', () => {
    const far = Float32Array.from([0.2, 0.2, -8, 3, 0.2, -0.5])
    const pushed = pushOut(far, body, bindToSurface(body, { positions: far }), 0.15)
    expect(pushed[2]).toBeCloseTo(-8)
    expect(pushed[5]).toBeCloseTo(-0.5)
  })
})

describe('base-to-target cache', () => {
  afterEach(() => vi.restoreAllMocks())

  const figure = (): BindSurface => ({
    positions: Float32Array.from([0, 0, 0, 2, 0, 0, 0, 0, 2]),
    tris: Uint32Array.from([0, 1, 2]),
  })
  const limbs = (n: number) => new Int16Array(n)

  it('reuses one binding, including weights and used, and misses when the pair changes', () => {
    const body = figure()
    const source = Float32Array.from([0, 1, 0, 2, 1, 0, 0, 1, 2])
    const transferred = source.slice()
    transferred[1] = 0.4
    const spy = vi.spyOn(bindMod, 'bindToSurface')
    const first = baseToTargetBinding('g8', 'female', body, transferred, source, limbs(3), limbs(3))
    const again = baseToTargetBinding('g8', 'female', body, transferred.slice(), source, limbs(3), limbs(3))
    expect(again).toBe(first)
    expect(again.weights).toBe(first.weights)
    expect(again.used).toBe(first.used)
    expect(spy).toHaveBeenCalledTimes(1)

    const male = baseToTargetBinding('g8', 'male', body, transferred.slice(), source, limbs(3), limbs(3))
    const older = baseToTargetBinding('g2', 'female', body, transferred.slice(), source, limbs(3), limbs(3))
    const otherSource = baseToTargetBinding('g8', 'female', body, transferred.slice(), source.slice(), limbs(3), limbs(3))
    const otherCage = baseToTargetBinding('g8', 'female', { positions: body.positions.slice(), tris: body.tris }, transferred.slice(), source, limbs(3), limbs(3))
    expect(male).not.toBe(first)
    expect(older).not.toBe(first)
    expect(otherSource).not.toBe(first)
    expect(otherCage).not.toBe(first)
    // same triangles, so a new figure-cage array recomputes the same weights
    expect(Array.from(otherCage.verts)).toEqual(Array.from(first.verts))
    expect(Array.from(otherCage.weights)).toEqual(Array.from(first.weights))
    expect(Array.from(otherCage.used)).toEqual(Array.from(first.used))
    const back = baseToTargetBinding('g8', 'female', body, transferred.slice(), source, limbs(3), limbs(3))
    expect(back).toBe(first)

    const moved = transferred.slice()
    moved[0] += 4
    const otherBase = baseToTargetBinding('g8', 'female', body, moved, source, limbs(3), limbs(3))
    expect(otherBase).not.toBe(first)
    const restored = baseToTargetBinding('g8', 'female', body, transferred.slice(), source, limbs(3), limbs(3))
    expect(restored).not.toBe(first)
    expect(Array.from(restored.weights)).toEqual(Array.from(first.weights))
    expect(Array.from(restored.used)).toEqual(Array.from(first.used))
  })

  it('keeps a limb change from reusing the unfiltered binding', () => {
    const body = figure()
    const source = Float32Array.from([1, 0.2, 1])
    const plain = baseToTargetBinding('g8', 'female', body, source, source, limbs(3), limbs(1))
    const bodyLimbs = limbs(3)
    bodyLimbs[0] = LIMB.rfoot
    bodyLimbs[1] = LIMB.rfoot
    bodyLimbs[2] = LIMB.rfoot
    const baseLimbs = Int16Array.from([LIMB.lfoot])
    const filtered = baseToTargetBinding('g8', 'female', body, source.slice(), source, bodyLimbs, baseLimbs)
    expect(filtered).not.toBe(plain)
    expect(filtered.weights[0] + filtered.weights[1] + filtered.weights[2]).toBe(0)
  })
})

describe('cross-generation fit cache', () => {
  afterEach(() => vi.restoreAllMocks())

  const quad = [0, 2, 1, 1, 2, 3]
  const garmentAt = () => Float32Array.from([1, 0.2, 1, 1.2, 0.2, 1, 1, 0.2, 1.2])

  function sourceCage(positions: Float32Array, tris: Uint32Array): Awaited<ReturnType<typeof bases.loadBaseCage>> {
    const n = positions.length / 3
    return {
      positions,
      tris,
      skeleton: [{ name: 'hip', parent: null, center: [0, 0, 0] }],
      skin: { start: Int32Array.from({ length: n + 1 }, (_, i) => i), bone: new Int32Array(n), weight: new Float32Array(n).fill(1) },
    }
  }

  function wearable(positions: Float32Array, polys: number[][]): THREE.Mesh {
    const key = newMeshKey()
    const polyStart = new Int32Array(polys.length + 1)
    const corners: number[] = []
    for (let i = 0; i < polys.length; i++) {
      corners.push(...polys[i])
      polyStart[i + 1] = corners.length
    }
    meshJobs.build({
      key,
      positions: positions.slice(),
      polyStart,
      polyVerts: Int32Array.from(corners),
      polyMaterial: Int32Array.from(polys.map(() => 0)),
      materialCount: 1,
      uvs: null,
      overrides: null,
      level: 0,
      boundary: 'edges',
    })
    const nv = positions.length / 3
    const geometry = new THREE.BufferGeometry()
    geometry.setAttribute('position', new THREE.BufferAttribute(positions.slice(), 3))
    const tris: number[] = []
    for (const p of polys) for (let k = 2; k < p.length; k++) tris.push(p[0], p[k - 1], p[k])
    const dm = {
      geometry,
      meshKey: key,
      basePositions: positions,
      dsonTris: Uint32Array.from(tris),
      dsonVertexCount: nv,
      cageSkin: {
        start: Int32Array.from({ length: nv + 1 }, (_, i) => i),
        bone: new Int32Array(nv),
        weight: new Float32Array(nv).fill(1),
        bones: [] as THREE.Bone[],
      },
      recomputeNormals: () => null,
    } as DsonMesh
    const mesh = new THREE.Mesh(geometry)
    mesh.userData.dsonMesh = dm
    return mesh
  }

  function world(rel: string, figurePositions: Float32Array, meshes: THREE.Mesh[]): { item: DsonItem; env: FitEnv } {
    const figureHip = bone('hip', [0, 0, 0])
    const itemHip = bone('hip', [0, 0, 0])
    for (const mesh of meshes) meshOf(mesh).cageSkin!.bones = [itemHip]
    const figure: DsonFigure = {
      library: {} as DsonFigure['library'],
      group: new THREE.Group(),
      rig: { root: figureHip, bones: new Map([['hip', figureHip]]) },
      body: {
        mesh: new THREE.Mesh(),
        geometryKey: 'figure',
        owners: [],
        dson: {
          basePositions: figurePositions,
          dsonTris: Uint32Array.from(quad),
          dsonVertexCount: figurePositions.length / 3,
          cageSkin: null,
          recomputeNormals: () => null,
        } as DsonMesh,
      },
    }
    const item: DsonItem = {
      key: rel,
      label: 'Top',
      objects: [],
      nodeNames: new Set(),
      sources: new Set(),
      rigs: [{ root: itemHip, bones: new Map([['hip', itemHip]]) }],
      meshes,
      followers: [],
      hiddenPolys: null,
      channels: [],
      morphIds: new Map(),
      conformTarget: null,
      footPose: [],
    }
    return { item, env: { rel, figureFolder: 'People/Genesis 9/Female/Genesis9.duf', figure, library: {} as FitEnv['library'] } }
  }

  function meshOf(mesh: THREE.Mesh): DsonMesh {
    return mesh.userData.dsonMesh as DsonMesh
  }

  function placed(mesh: THREE.Mesh): number[] {
    return [...(mesh.geometry.attributes.position.array as Float32Array)]
  }

  function tally(spy: { mock: { calls: unknown[][] } }, figurePositions: Float32Array, baseVerts: number, garmentVerts: number) {
    let pair = 0, garment = 0, collide = 0
    for (const call of spy.mock.calls) {
      const body = (call[0] as BindSurface).positions
      const item = (call[1] as { positions: Float32Array }).positions
      if (body === figurePositions && item.length / 3 === baseVerts) pair++
      else if (item.length / 3 === garmentVerts && body !== figurePositions) garment++
      else if (item.length / 3 === garmentVerts && body === figurePositions) collide++
    }
    return { pair, garment, collide }
  }

  it('binds the source base to the figure once, then reuses it for another mesh and another wear', async () => {
    const figurePositions = Float32Array.from([0, -1, 0, 2, -1, 0, 0, -1, 2, 2, -1, 2])
    const source = sourceCage(
      Float32Array.from([0, 0, 0, 2, 0, 0, 0, 0, 2, 2, 0, 2, 10, 0, 0, 12, 0, 0, 10, 0, 2, 12, 0, 2]),
      Uint32Array.from([...quad, 4, 6, 5, 5, 6, 7]),
    )!
    vi.spyOn(bases, 'loadBaseCage').mockResolvedValue(source)
    const spy = vi.spyOn(bindMod, 'bindToSurface')
    const a = wearable(garmentAt(), [[0, 1, 2]])
    const b = wearable(garmentAt(), [[0, 1, 2]])
    const first = world('People/Genesis 8 Female/Clothing/Top.duf', figurePositions, [a, b])
    const detail = await fitItem(first.item, first.env)
    expect(detail?.shaped).toBe(true)
    expect(detail?.source).toBe('g8')
    expect(detail?.target).toBe('g9')
    const pose = placed(a)
    expect(pose[1]).toBeLessThan(0)
    expect(placed(b)).toEqual(pose)
    expect(tally(spy, figurePositions, 8, 3)).toEqual({ pair: 1, garment: 2, collide: 2 })
    const firstPair = spy.mock.results.find((_, i) => {
      const call = spy.mock.calls[i]
      return (call[0] as BindSurface).positions === figurePositions && (call[1] as { positions: Float32Array }).positions.length / 3 === 8
    })!.value as SurfaceBinding

    const c = wearable(garmentAt(), [[0, 1, 2]])
    const second = world('People/Genesis 8 Female/Clothing/Skirt.duf', figurePositions, [c])
    second.env.figure = first.env.figure
    await fitItem(second.item, second.env)
    expect(placed(c)).toEqual(pose)
    expect(tally(spy, figurePositions, 8, 3)).toEqual({ pair: 1, garment: 3, collide: 3 })

    const maleMesh = wearable(garmentAt(), [[0, 1, 2]])
    const male = world('People/Genesis 8 Male/Clothing/Top.duf', figurePositions, [maleMesh])
    male.env.figure = first.env.figure
    await fitItem(male.item, male.env)
    expect(tally(spy, figurePositions, 8, 3).pair).toBe(2)
    const pairs = spy.mock.results.flatMap((result, i) => {
      const call = spy.mock.calls[i]
      const body = (call[0] as BindSurface).positions.length / 3
      const item = (call[1] as { positions: Float32Array }).positions.length / 3
      return body === 4 && item === 8 ? [result.value as SurfaceBinding] : []
    })
    expect(pairs[1]).not.toBe(firstPair)
    expect(Array.from(pairs[1].weights)).toEqual(Array.from(firstPair.weights))
    expect(Array.from(pairs[1].used)).toEqual(Array.from(firstPair.used))
    expect(placed(maleMesh)).toEqual(pose)
  })

  it('searches again when the figure cage is replaced, and when writeCage drops the shared array', async () => {
    const figurePositions = Float32Array.from([0, -1, 0, 2, -1, 0, 0, -1, 2, 2, -1, 2])
    const source = sourceCage(
      Float32Array.from([0, 0, 0, 2, 0, 0, 0, 0, 2, 2, 0, 2, 10, 0, 0, 12, 0, 0, 10, 0, 2, 12, 0, 2]),
      Uint32Array.from([...quad, 4, 6, 5, 5, 6, 7]),
    )!
    vi.spyOn(bases, 'loadBaseCage').mockResolvedValue(source)
    const spy = vi.spyOn(bindMod, 'bindToSurface')
    const { item, env } = world('People/Genesis 8 Female/Clothing/Top.duf', figurePositions, [wearable(garmentAt(), [[0, 1, 2]])])
    await fitItem(item, env)
    expect(tally(spy, figurePositions, 8, 3).pair).toBe(1)

    const replacedPositions = figurePositions.slice()
    env.figure.body.dson.basePositions = replacedPositions
    const replaced = world('People/Genesis 8 Female/Clothing/Top.duf', replacedPositions, [wearable(garmentAt(), [[0, 1, 2]])])
    replaced.env.figure = env.figure
    await fitItem(replaced.item, replaced.env)
    // the old array is not searched again; the new cage is
    expect(tally(spy, figurePositions, 8, 3).pair).toBe(1)
    expect(tally(spy, replacedPositions, 8, 3).pair).toBe(1)

    const shared = wearable(replacedPositions.slice(), [[0, 1, 2, 3]])
    meshOf(shared).basePositions = replacedPositions
    const drop = world('People/Genesis 8 Female/Clothing/Top.duf', replacedPositions, [shared])
    drop.env.figure = env.figure
    await fitItem(drop.item, drop.env)
    // the lookup happens before writeCage replaces the cage, so this wear still hits
    expect(tally(spy, replacedPositions, 8, 3).pair).toBe(1)

    const after = world('People/Genesis 8 Female/Clothing/Top.duf', replacedPositions, [wearable(garmentAt(), [[0, 1, 2]])])
    after.env.figure = env.figure
    await fitItem(after.item, after.env)
    expect(tally(spy, replacedPositions, 8, 3).pair).toBe(2)
  })

  it('does not bind Genesis 3 to Genesis 8 when the topology already matches', async () => {
    const figurePositions = Float32Array.from([0, -1, 0, 2, -1, 0, 0, -1, 2, 2, -1, 2])
    const source = sourceCage(Float32Array.from([0, 0, 0, 2, 0, 0, 0, 0, 2, 2, 0, 2]), Uint32Array.from(quad))!
    vi.spyOn(bases, 'loadBaseCage').mockResolvedValue(source)
    const spy = vi.spyOn(bindMod, 'bindToSurface')
    const mesh = wearable(garmentAt(), [[0, 1, 2]])
    const { item, env } = world('People/Genesis 3 Female/Clothing/Top.duf', figurePositions, [mesh])
    env.figureFolder = 'People/Genesis 8 Female/Genesis8Female.duf'
    const detail = await fitItem(item, env)
    expect(detail?.shaped).toBe(true)
    expect(detail?.source).toBe('g3')
    expect(detail?.target).toBe('g8')
    expect(tally(spy, figurePositions, 4, 3)).toEqual({ pair: 0, garment: 1, collide: 1 })
    expect(placed(mesh)[1]).toBeLessThan(0)
  })

  it('does not search for a shoe, which skips the shape correction', async () => {
    const figurePositions = Float32Array.from([0, -1, 0, 2, -1, 0, 0, -1, 2, 2, -1, 2])
    vi.spyOn(bases, 'loadBaseCage').mockResolvedValue(sourceCage(Float32Array.from([0, 0, 0, 1, 0, 0, 0, 0, 1]), Uint32Array.from([0, 1, 2]))!)
    const spy = vi.spyOn(bindMod, 'bindToSurface')
    const { item, env } = world('People/Genesis 8 Female/Clothing/Shoes/Heel.duf', figurePositions, [wearable(garmentAt(), [[0, 1, 2]])])
    const detail = await fitItem(item, env)
    expect(detail?.shaped).toBe(true)
    expect(spy).not.toHaveBeenCalled()
  })

  it('lets the caller hand shapeCorrection a binding it already has', () => {
    const base = { positions: Float32Array.from([0, 0, 0, 2, 0, 0, 0, 0, 2, 2, 0, 2]), tris: Uint32Array.from(quad) }
    const target = { positions: Float32Array.from([0, -1, 0, 2, -1, 0, 0, -1, 2, 2, -1, 2]), tris: base.tris }
    const shape = { ...SHAPE_DEFAULTS, smooth: 0 }
    const item = Float32Array.from([1, 0.2, 1])
    const binding = bindToSurface(target, { positions: base.positions })
    const fresh = shapeCorrection(item.slice(), [], base, target, { sameTopology: false, shape })
    const reused = shapeCorrection(item.slice(), [], base, target, { sameTopology: false, baseToTarget: binding, shape })
    expect(Array.from(reused)).toEqual(Array.from(fresh))
    const spy = vi.spyOn(bindMod, 'bindToSurface')
    shapeCorrection(item.slice(), [], base, target, { sameTopology: false, baseToTarget: binding, shape })
    expect(spy).toHaveBeenCalledTimes(1)
    expect((spy.mock.calls[0][0] as BindSurface).positions).toBe(base.positions)
  })
})

function bone(name: string, center: [number, number, number]): THREE.Bone {
  const b = new THREE.Bone()
  b.name = name
  const data: JointData = {
    id: name,
    orientation: [0, 0, 0],
    rotationOrder: 'XYZ',
    center,
    endPoint: [0, 1, 0],
    rotation: [],
    translation: [],
    scale: [],
  }
  b.userData.dson = data
  return b
}
