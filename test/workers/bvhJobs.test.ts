// BVHs built by the worker job and attached to the page's geometry answer rays exactly as a BVH
// built in place would.

import { describe, expect, it } from 'vitest'
import * as THREE from 'three'
import { MeshBVH, acceleratedRaycast } from 'three-mesh-bvh'
import { bvhJobs, BVH_OPTIONS } from '../../src/lib/workers/bvhJobs'

function sphere(groups: boolean) {
  const g = new THREE.SphereGeometry(1, 48, 32)
  if (groups) {
    const n = g.index!.count
    g.clearGroups()
    g.addGroup(0, n / 2 - ((n / 2) % 3), 0)
    g.addGroup(n / 2 - ((n / 2) % 3), n - (n / 2 - ((n / 2) % 3)), 1)
  }
  return g
}

function hits(g: THREE.BufferGeometry) {
  const mesh = new THREE.Mesh(g, g.groups.length ? [new THREE.MeshBasicMaterial(), new THREE.MeshBasicMaterial()] : new THREE.MeshBasicMaterial())
  mesh.raycast = acceleratedRaycast
  const ray = new THREE.Raycaster()
  const out: number[] = []
  for (let i = 0; i < 64; i++) {
    const a = (i / 64) * Math.PI * 2
    ray.set(new THREE.Vector3(Math.cos(a) * 3, Math.sin(i) * 0.7, Math.sin(a) * 3), new THREE.Vector3(-Math.cos(a), -Math.sin(i) * 0.2, -Math.sin(a)).normalize())
    const h = ray.intersectObject(mesh)[0]
    out.push(h ? +h.distance.toFixed(5) : -1)
  }
  return out
}

describe('BVH worker job', () => {
  for (const groups of [false, true]) {
    it(groups ? 'with material groups' : 'one group', () => {
      const local = sphere(groups)
      ;(local as unknown as { boundsTree: MeshBVH }).boundsTree = new MeshBVH(local, BVH_OPTIONS)

      const remote = sphere(groups)
      const out = bvhJobs.build({
        position: (remote.attributes.position.array as Float32Array).slice(),
        index: (remote.index!.array as Uint16Array).slice(),
        groups: remote.groups.map((x) => ({ start: x.start, count: x.count, materialIndex: x.materialIndex })),
      })
      ;(remote as unknown as { boundsTree: MeshBVH }).boundsTree = MeshBVH.deserialize(out as never, remote, { setIndex: true })

      // the same reordered index and the same answers
      expect(Array.from(remote.index!.array)).toEqual(Array.from(local.index!.array))
      expect(hits(remote)).toEqual(hits(local))
      expect(hits(remote).filter((d) => d > 0).length).toBeGreaterThan(40)
    })
  }
})
