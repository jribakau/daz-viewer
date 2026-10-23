// Closest-point binding. The grid tests pin a point to a known triangle: an 8 cm cube holding 64
// triangles has 3 cm cells, so a triangle can be placed in the centre cell or the one beside it.

import { describe, expect, it } from 'vitest'
import { bindToSurface } from '../../../src/lib/loaders/dson/bind'

function lattice() {
  const verts: number[] = []
  const tris: number[] = []
  const add = (a: number[], b: number[], c: number[]) => {
    const i = verts.length / 3
    verts.push(...a, ...b, ...c)
    tris.push(i, i + 1, i + 2)
    return i
  }
  for (let n = 0; n < 60; n++) add([0.125, 0.125, 0.125], [0.25, 0.125, 0.125], [0.125, 0.25, 0.125])
  add([0, 0, 0], [0.125, 0, 0], [0, 0.125, 0])
  add([8, 8, 8], [7.875, 8, 8], [8, 7.875, 8])
  // centre cell is [3, 6). This triangle sits just inside it.
  const decoy = add([3.25, 3.25, 3.25], [3.5, 3.25, 3.25], [3.25, 3.5, 3.25])
  // the cell to -x, closer to (4.5, 4.5, 4.5) than the decoy is, and farther than the cell wall
  const neighbor = add([2.75, 4.5, 4.375], [2.75, 4.5, 4.625], [2.875, 4.5, 4.5])
  return {
    body: { positions: Float32Array.from(verts), tris: Uint32Array.from(tris) },
    decoy,
    neighbor,
  }
}

describe('bindToSurface', () => {
  const mesh = lattice()

  it('keeps a point that sits on a centre-cell triangle on that triangle', () => {
    const binding = bindToSurface(mesh.body, { positions: Float32Array.from([3.25, 3.25, 3.25]) })
    expect([...binding.verts.subarray(0, 3)]).toEqual([mesh.decoy, mesh.decoy + 1, mesh.decoy + 2])
    expect([...binding.weights.subarray(0, 3)]).toEqual([1, 0, 0])
    expect(binding.used[mesh.decoy]).toBe(1)
    expect(binding.used[mesh.neighbor]).toBe(0)
  })

  it('still reaches a closer triangle outside the centre cell', () => {
    // (4.5, 4.5, 4.5) is inside the centre cell. The decoy there is farther than the neighbour
    // just past the wall, so stopping after the centre cell would pick the decoy.
    const binding = bindToSurface(mesh.body, { positions: Float32Array.from([4.5, 4.5, 4.5]) })
    expect([...binding.verts.subarray(0, 3)]).toEqual([mesh.neighbor, mesh.neighbor + 1, mesh.neighbor + 2])
    expect(binding.weights[0]).toBeCloseTo(0)
    expect(binding.weights[1]).toBeCloseTo(0)
    expect(binding.weights[2]).toBeCloseTo(1)
  })

  it('binds a point outside the grid to the nearest triangle', () => {
    const binding = bindToSurface(mesh.body, { positions: Float32Array.from([-0.5, 4.5, 4.5]) })
    expect([...binding.verts.subarray(0, 3)]).toEqual([mesh.neighbor, mesh.neighbor + 1, mesh.neighbor + 2])
    expect(binding.weights[0]).toBeCloseTo(0.5)
    expect(binding.weights[1]).toBeCloseTo(0.5)
    expect(binding.weights[2]).toBeCloseTo(0)
  })

  it('keeps an exact tie on the triangle visited first', () => {
    // both faces contain (1, 0, 0); the point is 1 cm along the normal. Distance is the same.
    const body = {
      positions: Float32Array.from([0, 0, 0, 2, 0, 0, 1, 2, 0, 1, -2, 0]),
      tris: Uint32Array.from([0, 1, 2, 0, 1, 3]),
    }
    const binding = bindToSurface(body, { positions: Float32Array.from([1, 0, 1]) })
    expect([...binding.verts.subarray(0, 3)]).toEqual([0, 1, 2])
    expect(binding.weights[0]).toBeCloseTo(0.5)
    expect(binding.weights[1]).toBeCloseTo(0.5)
    expect(binding.weights[2]).toBeCloseTo(0)
  })

  it('still lets a geograft pair replace the searched triangle', () => {
    const body = { positions: Float32Array.from([0, 0, 0, 1, 0, 0, 0, 1, 0]), tris: Uint32Array.from([0, 1, 2]) }
    const binding = bindToSurface(body, { positions: Float32Array.from([0, 0, 0]) }, [0, 2])
    expect([...binding.verts.subarray(0, 3)]).toEqual([2, 2, 2])
    expect([...binding.weights.subarray(0, 3)]).toEqual([1, 0, 0])
    expect(binding.used[2]).toBe(1)
    expect(binding.used[0]).toBe(0)
  })
})
