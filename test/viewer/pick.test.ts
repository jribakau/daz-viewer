// Picking matches three's raycast: the same mesh and point for rays over a posed, morphed, skinned
// cylinder and a static box, with front-, back- and double-sided materials, under a plain and a
// mirrored parent; and a pick after a pose change sees the new pose.

import { describe, expect, it } from 'vitest'
import * as THREE from 'three/webgpu'
import { pick } from '../../src/lib/viewer/pick'

function scene(mirrored: boolean) {
  const g = new THREE.CylinderGeometry(0.3, 0.3, 2, 24, 8)
  const pos = g.attributes.position
  const skinIndex: number[] = [], skinWeight: number[] = []
  for (let i = 0; i < pos.count; i++) {
    const t = THREE.MathUtils.clamp(pos.getY(i) + 0.5, 0, 1)
    skinIndex.push(0, 1, 0, 0)
    skinWeight.push(1 - t, t, 0, 0)
  }
  g.setAttribute('skinIndex', new THREE.Uint16BufferAttribute(skinIndex, 4))
  g.setAttribute('skinWeight', new THREE.Float32BufferAttribute(skinWeight, 4))
  const bulge = new Float32Array(pos.count * 3)
  for (let i = 0; i < pos.count; i++) {
    const k = Math.max(0, 1 - Math.abs(pos.getY(i)))
    bulge[i * 3] = pos.getX(i) * k * 0.6
    bulge[i * 3 + 2] = pos.getZ(i) * k * 0.6
  }
  g.morphAttributes.position = [new THREE.BufferAttribute(bulge, 3)]
  g.morphTargetsRelative = true
  // two materials: the cylinder's side groups, front-sided and back-sided
  g.clearGroups()
  const half = Math.floor(g.index!.count / 6) * 3
  g.addGroup(0, half, 0)
  g.addGroup(half, g.index!.count - half, 1)
  const front = new THREE.MeshStandardMaterial({ side: THREE.FrontSide })
  const back = new THREE.MeshStandardMaterial({ side: THREE.BackSide })
  const root = new THREE.Bone(), joint = new THREE.Bone()
  root.position.y = -1
  joint.position.y = 1
  root.add(joint)
  const figure = new THREE.SkinnedMesh(g, [front, back])
  figure.add(root)
  const parent = new THREE.Group()
  parent.scale.set(mirrored ? -0.8 : 0.8, 0.8, 0.8)
  parent.position.set(0.2, 1, -0.3)
  parent.add(figure)
  const box = new THREE.Mesh(new THREE.BoxGeometry(0.6, 0.4, 0.6), new THREE.MeshStandardMaterial({ side: THREE.DoubleSide }))
  box.position.set(0.4, 0.2, 0.5)
  parent.add(box)
  parent.updateMatrixWorld(true)
  figure.bind(new THREE.Skeleton([root, joint]))
  figure.morphTargetInfluences = [0.7]
  joint.rotation.z = 0.8
  parent.updateMatrixWorld(true)
  return { figure, box, joint, parent, meshes: [figure, box] as THREE.Mesh[] }
}

/** Rays from a ring of eyes towards points scattered over the scene. */
function rays(): THREE.Ray[] {
  const out: THREE.Ray[] = []
  let seed = 9
  const rnd = () => ((seed = (seed * 16807) % 2147483647) / 2147483647)
  for (let k = 0; k < 400; k++) {
    const a = rnd() * Math.PI * 2
    const eye = new THREE.Vector3(Math.cos(a) * 4, 1 + (rnd() - 0.5) * 3, Math.sin(a) * 4)
    const at = new THREE.Vector3((rnd() - 0.5) * 1.6, 1 + (rnd() - 0.5) * 2, (rnd() - 0.5) * 1.6)
    out.push(new THREE.Ray(eye, at.sub(eye).normalize()))
  }
  return out
}

describe('picking', () => {
  for (const mirrored of [false, true])
    it(`lands where three's raycast does${mirrored ? ' (mirrored)' : ''}`, () => {
      const { meshes } = scene(mirrored)
      const raycaster = new THREE.Raycaster()
      let hits = 0, figureHits = 0
      for (const ray of rays()) {
        raycaster.ray.copy(ray)
        const ref = raycaster.intersectObjects(meshes, false)[0]
        const got = pick(raycaster, meshes)
        expect(!!got, `ray ${ray.origin.toArray()}`).toBe(!!ref)
        if (!ref || !got) continue
        hits++
        if (ref.object === meshes[0]) figureHits++
        expect(got.object).toBe(ref.object)
        expect(got.distance).toBeCloseTo(ref.distance, 4)
        expect(got.point.distanceTo(ref.point)).toBeLessThan(1e-4)
      }
      // the rays exercise both meshes
      expect(figureHits).toBeGreaterThan(40)
      expect(hits - figureHits).toBeGreaterThan(10)
    })

  it('sees a new pose on the next pick', () => {
    const { figure, joint, parent, meshes } = scene(false)
    const raycaster = new THREE.Raycaster()
    const all = rays()
    const before = all.map((r) => (raycaster.ray.copy(r), pick(raycaster, meshes)))
    joint.rotation.z = -0.8
    parent.updateMatrixWorld(true)
    let moved = 0
    all.forEach((r, i) => {
      raycaster.ray.copy(r)
      const ref = raycaster.intersectObjects(meshes, false)[0]
      const got = pick(raycaster, meshes)
      expect(!!got).toBe(!!ref)
      if (ref && got) expect(got.point.distanceTo(ref.point)).toBeLessThan(1e-4)
      const was = before[i]
      if (was?.object === figure && (!got || got.point.distanceTo(was.point) > 1e-3)) moved++
    })
    // the bend moved what many rays hit: a pick that kept the old pose would have failed above
    expect(moved).toBeGreaterThan(20)
  })
})
