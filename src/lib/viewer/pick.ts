// Picking: the mesh under the pointer, and where. three's raycast skins a skinned mesh vertex by
// vertex for every triangle it tests, building each bone's matrix again for every vertex: over a
// second for a subdivided figure. Here a skinned (or GPU-morphed) mesh is posed once, with the
// pose bake's arithmetic (workers/bake.ts), into world-space positions kept until its pose or shape
// changes, and the ray is tested against those in a tight loop. Other meshes use three's raycast.
//
// The test is three's own (Ray.intersectTriangle), with the same material sides, groups and draw
// range, so a pick lands where three's would.

import * as THREE from 'three/webgpu'
import { bake } from '../workers/bake'
import { bakeInput, bakeKey, sameKey } from '../workers/bvh'

export interface Pick {
  object: THREE.Mesh
  point: THREE.Vector3
  distance: number
}

interface Posed {
  key: Float64Array
  geometry: THREE.BufferGeometry
  index: THREE.BufferAttribute | null
  /** World-space vertex positions at the pose the key describes. */
  position: Float32Array
}

const posed = new WeakMap<THREE.Mesh, Posed>()

function deformed(mesh: THREE.Mesh): boolean {
  return !!(mesh as THREE.SkinnedMesh).isSkinnedMesh || !!mesh.morphTargetInfluences?.some((w) => w !== 0)
}

/** The mesh's world-space positions at its current pose, from the last pick when nothing moved since. */
function positionsOf(mesh: THREE.Mesh): Float32Array {
  const key = bakeKey(mesh)
  const kept = posed.get(mesh)
  if (kept && kept.geometry === mesh.geometry && kept.index === mesh.geometry.index && sameKey(kept.key, key)) return kept.position
  const { position } = bake(bakeInput(mesh, { copy: false, shading: false }))
  posed.set(mesh, { key, geometry: mesh.geometry, index: mesh.geometry.index, position })
  return position
}

/**
 * Nearest hit of `ray` on triangle (a, b, c) of `p` within [near, far] (world distances), as
 * three's Ray.intersectTriangle and Mesh raycast compute it; Infinity when it misses.
 */
function hitTriangle(o: THREE.Vector3, d: THREE.Vector3, p: Float32Array, a: number, b: number, c: number, cullBack: boolean): number {
  const ax = p[a * 3], ay = p[a * 3 + 1], az = p[a * 3 + 2]
  const e1x = p[b * 3] - ax, e1y = p[b * 3 + 1] - ay, e1z = p[b * 3 + 2] - az
  const e2x = p[c * 3] - ax, e2y = p[c * 3 + 1] - ay, e2z = p[c * 3 + 2] - az
  const nx = e1y * e2z - e1z * e2y, ny = e1z * e2x - e1x * e2z, nz = e1x * e2y - e1y * e2x
  let DdN = d.x * nx + d.y * ny + d.z * nz
  let sign: number
  if (DdN > 0) {
    if (cullBack) return Infinity
    sign = 1
  } else if (DdN < 0) {
    sign = -1
    DdN = -DdN
  } else return Infinity
  const dx = o.x - ax, dy = o.y - ay, dz = o.z - az
  // d · (diff × edge2) and d · (edge1 × diff)
  const DdQxE2 = sign * (d.x * (dy * e2z - dz * e2y) + d.y * (dz * e2x - dx * e2z) + d.z * (dx * e2y - dy * e2x))
  if (DdQxE2 < 0) return Infinity
  const DdE1xQ = sign * (d.x * (e1y * dz - e1z * dy) + d.y * (e1z * dx - e1x * dz) + d.z * (e1x * dy - e1y * dx))
  if (DdE1xQ < 0 || DdQxE2 + DdE1xQ > DdN) return Infinity
  const QdN = -sign * (dx * nx + dy * ny + dz * nz)
  if (QdN < 0) return Infinity
  return QdN / DdN
}

/** The nearest hit on a deformed mesh, tested in world space against its posed positions. */
function pickDeformed(raycaster: THREE.Raycaster, mesh: THREE.Mesh): Pick | null {
  const g = mesh.geometry
  const p = positionsOf(mesh)
  const { origin, direction } = raycaster.ray
  const index = g.index ? (g.index.array as Uint32Array | Uint16Array) : null
  const count = g.index ? g.index.count : g.attributes.position.count
  const materials = Array.isArray(mesh.material) ? mesh.material : null
  // a mirrored world transform turns the winding around: the faces that count as front turn too
  const mirrored = mesh.matrixWorld.determinant() < 0
  const ranges = materials ? g.groups.map((gr) => ({ start: gr.start, end: gr.start + gr.count, material: materials[gr.materialIndex ?? 0] })) : [{ start: 0, end: count, material: mesh.material as THREE.Material }]
  const lo = Math.max(0, g.drawRange.start), hi = Math.min(count, g.drawRange.start + g.drawRange.count)
  let best = Infinity
  for (const r of ranges) {
    if (!r.material) continue
    const back = r.material.side === THREE.BackSide !== mirrored
    const cull = r.material.side !== THREE.DoubleSide
    for (let i = Math.max(r.start, lo), end = Math.min(r.end, hi); i < end; i += 3) {
      const a = index ? index[i] : i, b = index ? index[i + 1] : i + 1, c = index ? index[i + 2] : i + 2
      const t = back ? hitTriangle(origin, direction, p, c, b, a, cull) : hitTriangle(origin, direction, p, a, b, c, cull)
      if (t < best && t >= raycaster.near && t <= raycaster.far) best = t
    }
  }
  if (best === Infinity) return null
  return { object: mesh, point: origin.clone().addScaledVector(direction, best), distance: best }
}

/** The nearest of `meshes` along the raycaster's ray, or null. */
export function pick(raycaster: THREE.Raycaster, meshes: THREE.Mesh[]): Pick | null {
  let best: Pick | null = null
  for (const mesh of meshes) {
    if (!mesh.layers.test(raycaster.layers)) continue
    let hit: Pick | null
    if (deformed(mesh)) hit = pickDeformed(raycaster, mesh)
    else {
      const h = raycaster.intersectObject(mesh, false)[0]
      hit = h ? { object: mesh, point: h.point, distance: h.distance } : null
    }
    if (hit && (!best || hit.distance < best.distance)) best = hit
  }
  return best
}
