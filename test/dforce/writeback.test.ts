// A cross-generation fit writes the cage after the item's morphs have already snapshotted the
// position buffer. The same delta has to land in that base, or the next rebuild undoes the fit.
// Replacing the drape target rebuilds from the base rather than adding the delta twice.

import { describe, expect, it } from 'vitest'
import * as THREE from 'three/webgpu'
import { MorphSet } from '../../src/lib/morphs/MorphSet'

function meshOf(positions: number[]) {
  const geo = new THREE.BufferGeometry()
  geo.setAttribute('position', new THREE.BufferAttribute(Float32Array.from(positions), 3))
  geo.setAttribute('normal', new THREE.BufferAttribute(new Float32Array(positions.length), 3))
  return new THREE.Mesh(geo)
}

describe('dForce writeback', () => {
  it('keeps a fit delta across a rebuild', () => {
    const mesh = meshOf([0, 0, 0, 1, 0, 0])
    const morphs = new MorphSet()
    morphs.addCpuTarget('shape', mesh, { indices: new Uint32Array([0]), deltas: new Float32Array([0, 2, 0]) }, { value: 1 })
    morphs.flush()
    const pos = mesh.geometry.attributes.position.array as Float32Array
    // the fit moves the second vertex, in the buffer and in the base the rebuild copies
    pos[3] += 3
    morphs.shiftBase(mesh, new Float32Array([0, 0, 0, 3, 0, 0]))
    morphs.replaceCpuTarget('dforce', mesh, { indices: new Uint32Array([1]), deltas: new Float32Array([0, 0, 1]), cage: { indices: new Uint32Array([1]), deltas: new Float32Array([0, 0, 1]) } }, { hidden: true, value: 1 })
    const out = mesh.geometry.attributes.position.array as Float32Array
    expect(out[1]).toBeCloseTo(2)
    expect(out[3]).toBeCloseTo(4)
    expect(out[5]).toBeCloseTo(1)
  })

  it('replacing the drape does not stack it', () => {
    const mesh = meshOf([0, 0, 0])
    const morphs = new MorphSet()
    const target = () => ({ indices: new Uint32Array([0]), deltas: new Float32Array([0, 1, 0]) })
    morphs.replaceCpuTarget('dforce', mesh, target(), { hidden: true, value: 1 })
    morphs.replaceCpuTarget('dforce', mesh, target(), { hidden: true, value: 1 })
    const out = mesh.geometry.attributes.position.array as Float32Array
    expect(out[1]).toBeCloseTo(1)
  })
})
