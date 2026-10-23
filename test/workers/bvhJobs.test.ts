// BVHs built by the worker job and attached to the page's geometry answer rays exactly as a BVH
// built in place would.

import { describe, expect, it, vi } from 'vitest'
import * as THREE from 'three'
import { MeshBVH, acceleratedRaycast } from 'three-mesh-bvh'
import { bvhJobs, BVH_OPTIONS, type BvhOutput } from '../../src/lib/workers/bvhJobs'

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

type Group = { start: number; count: number; materialIndex?: number }

/** An unskinned mesh at the identity, so the baked positions are the ones passed in. */
function bakeAt(position: Float32Array, index: Uint16Array | Uint32Array | null, groups: Group[]) {
  const world = new Float32Array(16)
  world[0] = world[5] = world[10] = world[15] = 1
  const normalMatrix = new Float32Array(9)
  normalMatrix[0] = normalMatrix[4] = normalMatrix[8] = 1
  return bvhJobs.bakeAndBuild({
    position,
    normal: null,
    tangent: null,
    morphPositions: [],
    morphNormals: [],
    influences: [],
    relative: true,
    skinIndex: null,
    skinWeight: null,
    boneMatrices: null,
    bindMatrix: null,
    bindMatrixInverse: null,
    world,
    normalMatrix,
    index: index ? index.slice() : null,
    groups: groups.map((g) => ({ ...g })),
    flip: false,
    uv: null,
  })
}

function withTree(position: Float32Array, index: Uint16Array | Uint32Array, groups: Group[], bvh: BvhOutput) {
  const g = new THREE.BufferGeometry()
  g.setAttribute('position', new THREE.BufferAttribute(position.slice(), 3))
  g.setIndex(new THREE.BufferAttribute(index.slice(), 1))
  for (const group of groups) g.addGroup(group.start, group.count, group.materialIndex)
  ;(g as unknown as { boundsTree: MeshBVH }).boundsTree = MeshBVH.deserialize(bvh as never, g, { setIndex: true })
  return g
}

function freshTree(position: Float32Array, index: Uint16Array | Uint32Array, groups: Group[]) {
  const g = new THREE.BufferGeometry()
  g.setAttribute('position', new THREE.BufferAttribute(position.slice(), 3))
  g.setIndex(new THREE.BufferAttribute(index.slice(), 1))
  for (const group of groups) g.addGroup(group.start, group.count, group.materialIndex)
  ;(g as unknown as { boundsTree: MeshBVH }).boundsTree = new MeshBVH(g, BVH_OPTIONS)
  return g
}

describe('bakeAndBuild pose refit', () => {
  function sphereParts(groups: boolean) {
    const g = sphere(groups)
    return {
      index: (g.index!.array as Uint16Array).slice(),
      groups: g.groups.map((x) => ({ start: x.start, count: x.count, materialIndex: x.materialIndex })),
      position: (g.attributes.position.array as Float32Array).slice(),
    }
  }

  it('refits a second bake with the same index and groups', () => {
    const refit = vi.spyOn(MeshBVH.prototype, 'refit')
    try {
      const { index, groups, position } = sphereParts(true)
      const posed = position.slice()
      for (let i = 1; i < posed.length; i += 3) posed[i] += 0.35

      const first = bakeAt(position, index, groups)
      const restBaked = first.position.slice()
      refit.mockClear()
      const second = bakeAt(posed, index, groups)
      expect(refit).toHaveBeenCalledTimes(1)
      // refit keeps the first build's triangle order
      expect(Array.from(second.bvh.index)).toEqual(Array.from(first.bvh.index))
      // the positions already returned stay the rest pose
      expect(Array.from(first.position)).toEqual(Array.from(restBaked))

      const restHits = hits(withTree(first.position, first.bvh.index, groups, first.bvh))
      const posedGeo = withTree(second.position, second.bvh.index, groups, second.bvh)
      expect(hits(posedGeo)).toEqual(hits(freshTree(second.position, index, groups)))
      expect(hits(posedGeo).filter((d) => d > 0).length).toBeGreaterThan(40)
      expect(hits(posedGeo)).not.toEqual(restHits)
      // refit copied its bounds out; the first result still answers the rest pose
      expect(hits(withTree(first.position, first.bvh.index, groups, first.bvh))).toEqual(restHits)
    } finally {
      refit.mockRestore()
    }
  })

  it('builds a new tree when the index or the groups change', () => {
    const refit = vi.spyOn(MeshBVH.prototype, 'refit')
    try {
      const { index, groups, position } = sphereParts(false)
      bakeAt(position, index, groups)

      const changed = index.slice()
      const swap = changed[0]
      changed[0] = changed[1]
      changed[1] = swap
      refit.mockClear()
      const reindexed = bakeAt(position, changed, groups)
      expect(refit).not.toHaveBeenCalled()
      expect(hits(withTree(reindexed.position, reindexed.bvh.index, groups, reindexed.bvh))).toEqual(hits(freshTree(reindexed.position, changed, groups)))

      const partial: Group[] = [{ start: 0, count: index.length / 2 - ((index.length / 2) % 3), materialIndex: 0 }]
      refit.mockClear()
      const regrouped = bakeAt(position, index, partial)
      expect(refit).not.toHaveBeenCalled()
      expect(hits(withTree(regrouped.position, regrouped.bvh.index, partial, regrouped.bvh))).toEqual(hits(freshTree(regrouped.position, index, partial)))
    } finally {
      refit.mockRestore()
    }
  })
})
