// Tangents made for the path tracer in the BVH workers are the ones three's computeTangents()
// makes, which the tracer would otherwise run on the page: bit for bit for the same triangles,
// for a posed mesh's bake and for a static mesh's BVH job. And a static mesh's geometry as the
// tracer gets it leaves the live one alone: no tangents, no reordered index.

import { describe, expect, it } from 'vitest'
import * as THREE from 'three/webgpu'
import { computeTangents } from '../../src/lib/workers/tangents'
import { bakeMesh, buildBvhs, staticGeometry } from '../../src/lib/workers/bvh'

const floats = (g: THREE.BufferGeometry, name: string) => g.attributes[name].array as Float32Array

/** three's tangents for `g`'s attributes and index (one made 0..n-1 when it has none). */
function threeTangents(g: THREE.BufferGeometry): Float32Array {
  const c = new THREE.BufferGeometry()
  for (const name of ['position', 'normal', 'uv']) c.setAttribute(name, g.attributes[name])
  const n = g.attributes.position.count
  c.setIndex(g.index ? g.index.clone() : new THREE.BufferAttribute(Uint32Array.from({ length: n }, (_, i) => i), 1))
  for (const gr of g.groups) c.addGroup(gr.start, gr.count, gr.materialIndex)
  c.computeTangents()
  return c.attributes.tangent.array as Float32Array
}

/** A sphere with the awkward cases: mirrored UVs on one side, a degenerate UV triangle, an unused vertex. */
function awkward() {
  const g = new THREE.SphereGeometry(1, 24, 16)
  const uv = g.attributes.uv as THREE.BufferAttribute
  for (let i = 0; i < uv.count; i++) if (g.attributes.position.getX(i) < 0) uv.setX(i, 1 - uv.getX(i))
  const index = g.index!.array as Uint32Array | Uint16Array
  // collapse one triangle's UVs to a point
  for (const v of [index[300], index[301], index[302]]) uv.setXY(v, 0.25, 0.5)
  // and leave the last vertex out of every triangle
  const last = g.attributes.position.count - 1
  for (let i = 0; i < index.length; i++) if (index[i] === last) index[i] = last - 1
  return g
}

describe('tangents', () => {
  it('match three’s, bit for bit, with and without groups and an index', () => {
    const plain = awkward()
    const grouped = awkward()
    const n = grouped.index!.count
    // a gap the middle third, and an overlap: triangles in two groups count twice, as in three
    grouped.addGroup(0, Math.floor(n / 3 / 3) * 3, 0)
    grouped.addGroup(Math.floor((2 * n) / 3 / 3) * 3, n - Math.floor((2 * n) / 3 / 3) * 3, 1)
    grouped.addGroup(n - 30, 30, 0)
    const flat = awkward().toNonIndexed()
    for (const g of [plain, grouped, flat]) {
      const got = computeTangents(floats(g, 'position'), floats(g, 'normal'), floats(g, 'uv'), g.index ? (g.index.array as Uint32Array) : null, g.groups)
      const want = threeTangents(g)
      expect(got).toEqual(want)
    }
    // the cases are there: both handednesses, and an unused vertex left at zero
    const t = computeTangents(floats(plain, 'position'), floats(plain, 'normal'), floats(plain, 'uv'), plain.index!.array as Uint32Array, [])
    const w = new Set(Array.from({ length: t.length / 4 }, (_, i) => t[i * 4 + 3]))
    expect(w).toEqual(new Set([1, -1, 0]))
  })

  it('are made for a posed mesh in its bake', async () => {
    const g = new THREE.CylinderGeometry(0.3, 0.3, 2, 16, 8)
    const mesh = new THREE.Mesh(g, new THREE.MeshStandardMaterial())
    mesh.morphTargetInfluences = []
    mesh.rotation.set(0.3, 1.2, -0.4)
    mesh.scale.set(1, 2, -1)
    mesh.updateMatrixWorld()
    const baked = await bakeMesh(mesh)
    expect(baked.attributes.tangent).toBeDefined()
    // the build reordered the bake's index, so its sums ran in another order than three's on it would
    const want = threeTangents(baked)
    const got = floats(baked, 'tangent')
    for (let i = 0; i < got.length; i++) expect(Math.abs(got[i] - want[i])).toBeLessThan(1e-5)
    // a mesh with tangents of its own keeps them, posed
    g.computeTangents()
    const own = await bakeMesh(mesh)
    const t = new THREE.Vector3().fromBufferAttribute(g.attributes.tangent as THREE.BufferAttribute, 5).transformDirection(mesh.matrixWorld)
    const b = new THREE.Vector3().fromBufferAttribute(own.attributes.tangent as THREE.BufferAttribute, 5)
    expect(b.distanceTo(t)).toBeLessThan(1e-5)
  })

  it('are made for a static mesh on a geometry of the tracer’s own', async () => {
    const live = new THREE.TorusKnotGeometry(1, 0.3, 64, 12)
    const index = (live.index!.array as Uint32Array).slice()
    const attrs = { ...live.attributes }
    const proxy = staticGeometry(live)
    await buildBvhs([proxy])
    expect((proxy as { boundsTree?: unknown }).boundsTree).toBeDefined()
    const got = floats(proxy, 'tangent')
    const want = threeTangents(live)
    for (let i = 0; i < got.length; i++) expect(Math.abs(got[i] - want[i])).toBeLessThan(1e-5)
    // the live geometry: no tangents, its own index untouched, the same attributes
    expect(live.attributes.tangent).toBeUndefined()
    expect(live.index!.array).toEqual(index)
    expect(live.attributes).toEqual(attrs)
    expect(proxy.attributes.position).toBe(live.attributes.position)
    // kept while nothing changed, made again when a CPU morph moves it or polygons are hidden
    expect(staticGeometry(live)).toBe(proxy)
    live.attributes.position.needsUpdate = true
    const moved = staticGeometry(live)
    expect(moved).not.toBe(proxy)
    expect(staticGeometry(live)).toBe(moved)
    live.setIndex(new THREE.BufferAttribute(index.slice(0, index.length - 30), 1))
    expect(staticGeometry(live)).not.toBe(moved)
    // tangents a mesh brings are left as they are
    const own = new THREE.TorusKnotGeometry(1, 0.3, 16, 6)
    own.computeTangents()
    const ownProxy = staticGeometry(own)
    await buildBvhs([ownProxy])
    expect(ownProxy.attributes.tangent).toBe(own.attributes.tangent)
  })
})
