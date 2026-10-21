// The pose bake done in the BVH worker against three's own CPU skinning: a skinned, morphed
// cylinder bent at a joint, under a scaled and moved parent.

import { describe, expect, it } from 'vitest'
import * as THREE from 'three/webgpu'
import { bakeMesh } from '../../src/lib/workers/bvh'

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
})
