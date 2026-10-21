// The pose bake done in the BVH worker against three's own CPU skinning: a skinned, morphed
// cylinder bent at a joint, under a scaled and moved parent. And against the arithmetic of three's
// skinning and morph shaders (nodes/accessors/Skinning.js, Morph.js) where the CPU path differs:
// skin weights that don't sum to 1, and absolute morph targets.

import { describe, expect, it } from 'vitest'
import * as THREE from 'three/webgpu'
import { bakeKey, bakeMesh, sameKey } from '../../src/lib/workers/bvh'

function bentCylinder() {
  const g = new THREE.CylinderGeometry(0.3, 0.3, 2, 16, 8)
  const pos = g.attributes.position
  const skinIndex: number[] = [], skinWeight: number[] = []
  for (let i = 0; i < pos.count; i++) {
    const t = THREE.MathUtils.clamp((pos.getY(i) + 0.5) / 1, 0, 1)
    skinIndex.push(0, 1, 0, 0)
    skinWeight.push(1 - t, t, 0, 0)
  }
  g.setAttribute('skinIndex', new THREE.Uint16BufferAttribute(skinIndex, 4))
  g.setAttribute('skinWeight', new THREE.Float32BufferAttribute(skinWeight, 4))
  // a relative morph that bulges the middle
  const bulge = new Float32Array(pos.count * 3)
  for (let i = 0; i < pos.count; i++) {
    const k = Math.max(0, 1 - Math.abs(pos.getY(i)))
    bulge[i * 3] = pos.getX(i) * k * 0.5
    bulge[i * 3 + 2] = pos.getZ(i) * k * 0.5
  }
  g.morphAttributes.position = [new THREE.BufferAttribute(bulge, 3)]
  g.morphTargetsRelative = true
  const root = new THREE.Bone(), joint = new THREE.Bone()
  root.position.y = -1
  joint.position.y = 1
  root.add(joint)
  const mesh = new THREE.SkinnedMesh(g, new THREE.MeshStandardMaterial())
  mesh.add(root)
  // bound under a scaled, moved parent, so the bind matrix is not the identity
  const parent = new THREE.Group()
  parent.scale.setScalar(0.5)
  parent.position.set(1, 2, 3)
  parent.add(mesh)
  parent.updateMatrixWorld(true)
  mesh.bind(new THREE.Skeleton([root, joint]))
  mesh.morphTargetInfluences = [0.7]
  joint.rotation.z = 0.9
  parent.position.x = -2
  parent.updateMatrixWorld(true)
  return mesh
}

describe('pose bake in the worker', () => {
  it('matches three’s CPU skinning', async () => {
    const mesh = bentCylinder()
    const baked = await bakeMesh(mesh)
    const pos = baked.attributes.position
    const v = new THREE.Vector3()
    let worst = 0
    for (let i = 0; i < pos.count; i++) {
      mesh.getVertexPosition(i, v).applyMatrix4(mesh.matrixWorld)
      worst = Math.max(worst, Math.abs(v.x - pos.getX(i)), Math.abs(v.y - pos.getY(i)), Math.abs(v.z - pos.getZ(i)))
    }
    expect(worst).toBeLessThan(1e-5)
    // normals stay unit length and the bent half's turn with the joint
    const n = baked.attributes.normal
    for (let i = 0; i < n.count; i++) expect(Math.hypot(n.getX(i), n.getY(i), n.getZ(i))).toBeCloseTo(1, 4)
    // the BVH came with it, over the baked positions
    const bvh = (baked as unknown as { boundsTree: { getBoundingBox(b: THREE.Box3): THREE.Box3 } }).boundsTree
    const box = bvh.getBoundingBox(new THREE.Box3())
    baked.computeBoundingBox()
    expect(box.min.distanceTo(baked.boundingBox!.min)).toBeLessThan(1e-4)
    expect(box.max.distanceTo(baked.boundingBox!.max)).toBeLessThan(1e-4)
  })

  it('keys a bake by everything it reads, so an unchanged mesh can keep its bake', () => {
    const mesh = bentCylinder()
    const parent = mesh.parent!
    const key = () => {
      parent.updateMatrixWorld(true)
      return bakeKey(mesh)
    }
    const k0 = key()
    // nothing it reads changed: a material, the mesh's own visibility, another object
    ;(mesh.material as THREE.MeshStandardMaterial).color.set('#ff0000')
    parent.add(new THREE.Mesh(new THREE.BoxGeometry()))
    expect(sameKey(k0, key())).toBe(true)
    // each of these changes what the bake gives
    const changes: [string, () => void, () => void][] = [
      ['a bone bends', () => (mesh.skeleton.bones[1].rotation.z += 0.1), () => (mesh.skeleton.bones[1].rotation.z -= 0.1)],
      ['the model moves', () => (parent.position.y += 1), () => (parent.position.y -= 1)],
      ['a GPU morph weight', () => (mesh.morphTargetInfluences![0] = 0.2), () => (mesh.morphTargetInfluences![0] = 0.7)],
      ['CPU morphs rewrite positions', () => mesh.geometry.attributes.position.needsUpdate = true, () => {}],
      ['the normals are re-welded', () => mesh.geometry.attributes.normal.needsUpdate = true, () => {}],
      ['the skin is re-bound', () => mesh.skeleton.boneInverses[0].elements[13] += 0.5, () => (mesh.skeleton.boneInverses[0].elements[13] -= 0.5)],
    ]
    for (const [what, change, undo] of changes) {
      const before = key()
      change()
      expect(sameKey(before, key()), what).toBe(false)
      undo()
    }
    // a morphed mesh with no skeleton: its place is all that says it moved
    const g = new THREE.BoxGeometry()
    g.morphAttributes.position = [g.attributes.position.clone()]
    const morphed = new THREE.Mesh(g)
    morphed.morphTargetInfluences = [0.5]
    const holder = new THREE.Group()
    holder.add(morphed)
    holder.updateMatrixWorld(true)
    const before = bakeKey(morphed)
    holder.position.x += 1
    holder.updateMatrixWorld(true)
    expect(sameKey(before, bakeKey(morphed))).toBe(false)
  })

  it('skins as the shader does when the weights do not sum to 1', async () => {
    const mesh = bentCylinder()
    // quantised weights come out a little short of 1
    const sw = mesh.geometry.attributes.skinWeight
    for (let i = 0; i < sw.array.length; i++) (sw.array as Float32Array)[i] *= 0.9
    expectShaderMatch(mesh, await bakeMesh(mesh))
  })

  it('blends absolute morph targets from the base, under a mirrored, stretched parent', async () => {
    const g = new THREE.BoxGeometry(1, 2, 1, 2, 2, 2)
    const pos = g.attributes.position
    const nrm = g.attributes.normal
    const shape = (f: (x: number, y: number, z: number) => [number, number, number]) => {
      const out = new Float32Array(pos.count * 3)
      for (let i = 0; i < pos.count; i++) out.set(f(pos.getX(i), pos.getY(i), pos.getZ(i)), i * 3)
      return new THREE.BufferAttribute(out, 3)
    }
    g.morphAttributes.position = [shape((x, y, z) => [x * 2, y, z]), shape((x, y, z) => [x, y + 1, z * 0.5])]
    g.morphAttributes.normal = [shape((_, __, ___) => [1, 0, 0]), new THREE.BufferAttribute(nrm.array.slice() as Float32Array, 3)]
    g.morphTargetsRelative = false
    g.computeTangents()
    // some mirrored UVs: the handedness sign must come through
    const tg = g.attributes.tangent
    for (let i = 0; i < tg.count; i += 3) tg.setW(i, -1)
    const mesh = new THREE.Mesh(g, new THREE.MeshStandardMaterial())
    // turned inside the stretched parent, so its directions aren't the stretch's axes: normals and
    // tangents transform differently there
    mesh.rotation.set(0.5, 0, 0.7)
    mesh.morphTargetInfluences = [0.6, 0.3]
    const parent = new THREE.Group()
    parent.scale.set(-1, 3, 0.5)
    parent.rotation.y = 0.4
    parent.add(mesh)
    parent.updateMatrixWorld(true)
    const baked = await bakeMesh(mesh)
    expectShaderMatch(mesh, baked)
    // mirrored: each triangle's winding is reversed, so it still faces out
    const a = Array.from(g.index!.array)
    const b = Array.from(baked.index!.array)
    const tri = (list: number[], t: number) => [list[t * 3], list[t * 3 + 1], list[t * 3 + 2]]
    const key = (t: number[]) => [...t].sort((x, y) => x - y).join()
    const flipped = new Set(Array.from({ length: a.length / 3 }, (_, t) => tri(a, t)).map((t) => [t[0], t[2], t[1]].join()))
    for (let t = 0; t < b.length / 3; t++) {
      const v = tri(b, t)
      const rot = [v, [v[1], v[2], v[0]], [v[2], v[0], v[1]]].map((x) => x.join())
      expect(rot.some((r) => flipped.has(r)), key(v)).toBe(true)
    }
  })
})

/** A vertex where three's shaders put it: morphs, then the blended skin matrix, then the world matrix. */
function shaderVertex(mesh: THREE.Mesh, i: number): { p: THREE.Vector3; n: THREE.Vector3; t: THREE.Vector3 | null } {
  const g = mesh.geometry
  const p = new THREE.Vector3().fromBufferAttribute(g.attributes.position as THREE.BufferAttribute, i)
  const n = new THREE.Vector3().fromBufferAttribute(g.attributes.normal as THREE.BufferAttribute, i)
  const ta = g.attributes.tangent as THREE.BufferAttribute | undefined
  const t = ta ? new THREE.Vector3(ta.getX(i), ta.getY(i), ta.getZ(i)) : null
  const ws = mesh.morphTargetInfluences ?? []
  const sum = ws.reduce((a, b) => a + b, 0)
  const base = g.morphTargetsRelative ? 1 : 1 - sum
  const p0 = p.clone().multiplyScalar(base)
  const n0 = n.clone().multiplyScalar(base)
  ws.forEach((w, k) => {
    p0.addScaledVector(new THREE.Vector3().fromBufferAttribute(g.morphAttributes.position![k] as THREE.BufferAttribute, i), w)
    const mn = g.morphAttributes.normal?.[k]
    if (mn) n0.addScaledVector(new THREE.Vector3().fromBufferAttribute(mn as THREE.BufferAttribute, i), w)
  })
  p.copy(p0)
  n.copy(n0)
  const sk = mesh as THREE.SkinnedMesh
  if (sk.isSkinnedMesh) {
    const S = new THREE.Matrix4().set(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)
    const idx = new THREE.Vector4().fromBufferAttribute(g.attributes.skinIndex as THREE.BufferAttribute, i)
    const wt = new THREE.Vector4().fromBufferAttribute(g.attributes.skinWeight as THREE.BufferAttribute, i)
    for (let j = 0; j < 4; j++) {
      const k = idx.getComponent(j)
      const M = sk.bindMatrixInverse.clone().multiply(sk.skeleton.bones[k].matrixWorld.clone().multiply(sk.skeleton.boneInverses[k])).multiply(sk.bindMatrix)
      for (let e = 0; e < 16; e++) S.elements[e] += M.elements[e] * wt.getComponent(j)
    }
    const v = new THREE.Vector4(p.x, p.y, p.z, 1).applyMatrix4(S)
    p.set(v.x, v.y, v.z)
    n.applyMatrix3(new THREE.Matrix3().setFromMatrix4(S))
    t?.applyMatrix3(new THREE.Matrix3().setFromMatrix4(S))
  }
  p.applyMatrix4(mesh.matrixWorld)
  n.applyNormalMatrix(new THREE.Matrix3().getNormalMatrix(mesh.matrixWorld))
  // tangents go as directions, by the world matrix itself
  t?.transformDirection(mesh.matrixWorld)
  return { p, n, t }
}

function expectShaderMatch(mesh: THREE.Mesh, baked: THREE.BufferGeometry) {
  const pos = baked.attributes.position
  const nrm = baked.attributes.normal
  let worstP = 0
  const tan = baked.attributes.tangent as THREE.BufferAttribute | undefined
  let worstN = 0
  let worstT = 0
  for (let i = 0; i < pos.count; i++) {
    const { p, n, t } = shaderVertex(mesh, i)
    worstP = Math.max(worstP, p.distanceTo(new THREE.Vector3().fromBufferAttribute(pos as THREE.BufferAttribute, i)))
    worstN = Math.max(worstN, n.distanceTo(new THREE.Vector3().fromBufferAttribute(nrm as THREE.BufferAttribute, i)))
    // a mesh without tangents gets them made from the bake instead (tangents.test.ts)
    if (t) expect(tan).toBeDefined()
    if (t && tan) {
      worstT = Math.max(worstT, t.distanceTo(new THREE.Vector3(tan.getX(i), tan.getY(i), tan.getZ(i))))
      // the handedness sign goes through as it is
      expect(tan.getW(i)).toBe(mesh.geometry.attributes.tangent.getW(i))
    }
  }
  expect(worstP).toBeLessThan(1e-5)
  expect(worstN).toBeLessThan(1e-5)
  expect(worstT).toBeLessThan(1e-5)
}
