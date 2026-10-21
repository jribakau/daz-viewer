// FigureDriver against a real MorphSet and PoseRig: a controller dial drives a morph through a
// spline and nods a bone, a bone drives a corrective, a shape moves a joint centre and the skin is
// re-bound there, and morphs a formula names load on their own.

import { describe, expect, it } from 'vitest'
import * as THREE from 'three/webgpu'
import { MorphSet, type CpuMorphTarget } from '../../src/lib/morphs/MorphSet'
import { PoseRig } from '../../src/lib/pose/PoseRig'
import { FigureDriver, type FigureSource } from '../../src/lib/pose/FigureDriver'
import { buildRig } from '../../src/lib/loaders/dson/skin'

const FIG = '/data/Fig/Fig.dsf'
const push = (url: string) => ({ op: 'push', url })
const val = (v: unknown) => ({ op: 'push', val: v })
const knot = (x: number, y: number) => val([x, y, 0, 0, 0])
const delta = (v: number, dy: number) => ({ vertex_count: 4, deltas: { values: [[v, 0, dy, 0]] } })

/** Every file of a small figure library, by path. */
const DOCS: Record<string, unknown> = {
  'data/Fig/Morphs/Shape.dsf': {
    modifier_library: [
      {
        id: 'Shape',
        channel: { value: 0, min: 0, max: 1 },
        morph: delta(3, 10),
        formulas: [{ output: `head:${FIG}#head?center_point/y`, operations: [push('Fig:#Shape?value'), val(5), { op: 'mult' }] }],
      },
    ],
  },
  'data/Fig/Morphs/CTRL.dsf': {
    modifier_library: [
      {
        id: 'CTRL',
        channel: { value: 0, min: 0, max: 1, label: 'Control' },
        formulas: [
          { output: `head:${FIG}#head?rotation/x`, operations: [push('Fig:#CTRL?value'), val(30), { op: 'mult' }] },
          { output: 'Fig:/data/Fig/Morphs/Tail.dsf#Tail?value', operations: [push('Fig:#CTRL?value'), knot(0, 0), knot(0.5, 0.1), knot(1, 1), val(3), { op: 'spline_linear' }] },
        ],
      },
    ],
  },
  'data/Fig/Morphs/Tail.dsf': { modifier_library: [{ id: 'Tail', channel: { value: 0 }, morph: delta(2, 1) }] },
  'data/Fig/Morphs/Correctives/JCM.dsf': {
    modifier_library: [
      { id: 'JCMs On', channel: { type: 'bool', value: true } },
      {
        id: 'JCM',
        channel: { value: 0, min: 0, max: 1, clamped: true },
        morph: delta(1, 1),
        formulas: [
          { output: 'Fig:#JCM?value', operations: [push(`head:${FIG}#head?rotation/x`), val(1 / 30), { op: 'mult' }] },
          { output: 'Fig:#JCM?value', stage: 'mult', operations: [push('Fig:#JCMs On?value')] },
        ],
      },
    ],
  },
}

function setup() {
  // a 4-vertex mesh; vertex i's morphs move it up
  const geometry = new THREE.BufferGeometry()
  geometry.setAttribute('position', new THREE.BufferAttribute(new Float32Array([0, 0, 0, 0, 10, 0, 0, 20, 0, 0, 30, 0]), 3))
  geometry.setAttribute('skinIndex', new THREE.BufferAttribute(new Uint16Array([0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0]), 4))
  geometry.setAttribute('skinWeight', new THREE.BufferAttribute(new Float32Array([1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0]), 4))
  const rig = buildRig([
    { id: 'hip', type: 'figure', center_point: [{ id: 'y', value: 0 }] },
    { id: 'head', type: 'bone', parent: '#hip', center_point: [{ id: 'y', value: 15 }], rotation: ['x', 'y', 'z'].map((id) => ({ id, min: -90, max: 90 })) },
    { id: 'eye', type: 'bone', parent: '#head', center_point: [{ id: 'y', value: 25 }] },
  ])!
  const mesh = new THREE.SkinnedMesh(geometry)
  mesh.add(rig.root)
  mesh.updateMatrixWorld(true)
  const bones = [rig.bones.get('hip')!, rig.bones.get('head')!]
  mesh.bind(new THREE.Skeleton(bones), mesh.matrixWorld)

  const morphs = new MorphSet()
  const target = (mod: { morph?: { deltas: { values: number[][] } } }): CpuMorphTarget | null => {
    const d = mod.morph?.deltas.values
    return d ? { indices: Uint32Array.from(d.map((x) => x[0])), deltas: Float32Array.from(d.flatMap((x) => x.slice(1))) } : null
  }
  const loaded: string[] = []
  const source: FigureSource = {
    doc: async (f) => {
      loaded.push(f)
      return DOCS[f]
    },
    targets: async (doc) =>
      ((doc as { modifier_library: { id: string; morph?: { deltas: { values: number[][] } } }[] }).modifier_library ?? []).flatMap((m) => {
        const t = target(m)
        return t ? [{ id: m.id, parts: [{ mesh, target: t }] }] : []
      }),
    find: (id) => Object.keys(DOCS).find((f) => f.endsWith(`/${id}.dsf`)),
  }
  const driver = new FigureDriver(morphs, source)
  morphs.driver = driver
  for (const name of ['Shape', 'CTRL']) morphs.addLazy(name, driver.loader(`data/Fig/Morphs/${name}.dsf`, name))
  let asked = 0
  const correctives = async () => {
    asked++
    const f = 'data/Fig/Morphs/Correctives/JCM.dsf'
    const doc = DOCS[f] as { modifier_library: { id: string }[] }
    driver.graph.addDoc(doc, f)
    for (const t of await source.targets(doc, f)) for (const p of t.parts) morphs.addCpuTarget(t.id, p.mesh, p.target, { hidden: true })
  }
  const pose = new PoseRig(rig, [], morphs, correctives)
  driver.rig = pose
  pose.driver = driver
  pose.onRest = () => pose.rebind([mesh])
  const y = (i: number) => mesh.geometry.attributes.position.getY(i)
  return { morphs, pose, driver, mesh, rig, y, loaded, asked: () => asked }
}

describe('FigureDriver', () => {
  it('drives a morph through a spline and a bone from a controller dial, and the corrective from the bone', async () => {
    const { morphs, pose, driver, rig, y, loaded, asked } = setup()
    morphs.set('CTRL', 0.75)
    await driver.settled()
    // Tail was never a dial: the formula named it, and it loaded hidden
    expect(loaded).toContain('data/Fig/Morphs/Tail.dsf')
    expect(morphs.channel('Tail')?.hidden).toBe(true)
    expect(morphs.weightOf('Tail')).toBeCloseTo(0.55)
    expect(y(2)).toBeCloseTo(20.55)
    // the controller stays as a dial, with its file's label, though it has no deltas
    expect(morphs.channel('CTRL')?.label).toBe('Control')
    expect(morphs.get('CTRL')).toBe(0.75)
    // the head nods 22.5° about x; its own dial still reads 0
    const head = rig.bones.get('head')!
    expect(pose.posed('head', 'rotation', 'x')).toBe(0)
    expect(new THREE.Euler().setFromQuaternion(head.quaternion, 'XYZ').x).toBeCloseTo(THREE.MathUtils.degToRad(22.5))
    // the driven bend loaded the correctives, which follow the bone with the user's posing on top
    expect(asked()).toBe(1)
    await pose.loadCorrectivesOnce()
    expect(asked()).toBe(1)
    expect(morphs.weightOf('JCM')).toBeCloseTo(0.75)
    pose.set('head', 'rotation', 'x', 7.5)
    expect(morphs.weightOf('JCM')).toBeCloseTo(1)
    pose.set('head', 'rotation', 'x', -30)
    expect(morphs.weightOf('JCM')).toBe(0)
    // the dial back to 0 undoes all of it
    pose.set('head', 'rotation', 'x', 0)
    morphs.set('CTRL', 0)
    expect(morphs.weightOf('Tail')).toBe(0)
    expect(y(2)).toBeCloseTo(20)
    expect(head.quaternion.angleTo(new THREE.Quaternion())).toBeCloseTo(0)
    expect(morphs.weightOf('JCM')).toBe(0)
  })

  it('moves a joint centre with a shape and re-binds the skin there', async () => {
    const { morphs, pose, driver, mesh, rig, y } = setup()
    const head = rig.bones.get('head')!
    morphs.set('Shape', 1)
    await driver.settled()
    expect(y(3)).toBeCloseTo(40)
    expect(head.position.y).toBeCloseTo(20)
    expect((head.userData.dson as { center: number[] }).center[1]).toBeCloseTo(20)
    // the eye's own centre didn't move: it stays where it was in the figure, though its parent moved
    const eye = rig.bones.get('eye')!
    expect(eye.getWorldPosition(new THREE.Vector3()).y).toBeCloseTo(25)
    // at rest the re-bound skin deforms nothing
    const at = (i: number) => mesh.applyBoneTransform(i, new THREE.Vector3().fromBufferAttribute(mesh.geometry.attributes.position, i))
    expect(at(3).y).toBeCloseTo(40)
    // a bend pivots at the moved centre: vertex 3, 20 above it, swings to z = 20
    pose.set('head', 'rotation', 'x', 90)
    mesh.skeleton.update()
    const p = at(3)
    expect(p.y).toBeCloseTo(20)
    expect(Math.abs(p.z)).toBeCloseTo(20)
    // the shape off: back where it loaded
    pose.set('head', 'rotation', 'x', 0)
    morphs.set('Shape', 0)
    expect(head.position.y).toBeCloseTo(15)
    expect(y(3)).toBeCloseTo(30)
  })

  it('counts joint offsets from a baseline when the skeleton loaded with them in place', async () => {
    const { morphs, pose, driver, rig } = setup()
    morphs.set('Shape', 1)
    await driver.settled()
    // as if the scene file had stored the moved centre: nothing moves now, and the shape off moves it back
    pose.setCenterOffsets(new Map())
    driver.captureBaseline()
    driver.update()
    const head = rig.bones.get('head')!
    expect(head.position.y).toBeCloseTo(15)
    morphs.set('Shape', 0)
    expect(head.position.y).toBeCloseTo(10)
  })
})
