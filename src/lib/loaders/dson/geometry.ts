// DSON polygon meshes to three.js BufferGeometry. DSON stores one position per vertex and UVs
// separately, with per-polygon-corner overrides where a vertex sits on a UV seam. three.js needs
// one UV per vertex, so vertices are split by (position, uv) pair. `dsonIndex` maps every
// three.js vertex back to its DSON vertex for skin weights, morph deltas and seam-free normals.

import * as THREE from 'three/webgpu'
import type { Json } from './parse'

export interface DsonMesh {
  geometry: THREE.BufferGeometry
  /** three.js vertex -> DSON vertex. */
  dsonIndex: Uint32Array
  /** DSON vertex -> first three.js vertex, then chained through `nextSplit`. */
  firstSplit: Int32Array
  nextSplit: Int32Array
  /** Material group names in order of geometry groups. */
  materialGroups: string[]
  /** Triangles as DSON vertex indices, for welded normal computation. */
  dsonTris: Uint32Array
  dsonVertexCount: number
  /** Recomputes normals smoothly across UV seams from the current positions. */
  recomputeNormals(): void
}

export interface UvSet {
  uvs: [number, number][]
  /** "poly:vertex" -> uv index overrides. */
  overrides: Map<number, Map<number, number>>
}

export function parseUvSet(entry: Json): UvSet {
  const uvs = (entry?.uvs?.values ?? []) as [number, number][]
  const overrides = new Map<number, Map<number, number>>()
  for (const [poly, vert, uv] of (entry?.polygon_vertex_indices ?? []) as [number, number, number][]) {
    let m = overrides.get(poly)
    if (!m) overrides.set(poly, (m = new Map()))
    m.set(vert, uv)
  }
  return { uvs, overrides }
}

export function buildGeometry(geo: Json, uvSet: UvSet | null): DsonMesh {
  const verts = geo.vertices.values as [number, number, number][]
  const polys = geo.polylist.values as number[][]
  const materialGroups = (geo.polygon_material_groups?.values ?? ['Default']) as string[]
  const nv = verts.length

  // split vertices by uv
  const key = new Map<number, number>()
  const posOut: number[] = []
  const uvOut: number[] = []
  const dsonOut: number[] = []
  const vertexFor = (v: number, uvIndex: number): number => {
    const k = v * 4194304 + uvIndex // fits in 2^53 for meshes up to ~2M vertices
    let idx = key.get(k)
    if (idx === undefined) {
      idx = dsonOut.length
      key.set(k, idx)
      const p = verts[v]
      posOut.push(p[0], p[1], p[2])
      const uv = uvSet?.uvs[uvIndex]
      uvOut.push(uv ? uv[0] : 0, uv ? uv[1] : 0)
      dsonOut.push(v)
    }
    return idx
  }

  const perMaterial: number[][] = materialGroups.map(() => [])
  const dsonTris: number[] = []
  for (let pi = 0; pi < polys.length; pi++) {
    const poly = polys[pi]
    const mat = poly[1]
    const corners = poly.slice(2)
    const ov = uvSet?.overrides.get(pi)
    const idx = corners.map((v) => vertexFor(v, ov?.get(v) ?? v))
    const list = perMaterial[mat] ?? (perMaterial[mat] = [])
    for (let k = 1; k + 1 < idx.length; k++) {
      list.push(idx[0], idx[k], idx[k + 1])
      dsonTris.push(corners[0], corners[k], corners[k + 1])
    }
  }

  const geometry = new THREE.BufferGeometry()
  const index: number[] = []
  perMaterial.forEach((tris, m) => {
    if (!tris.length) return
    geometry.addGroup(index.length, tris.length, m)
    for (const i of tris) index.push(i)
  })
  const count = dsonOut.length
  geometry.setIndex(count > 65535 ? new THREE.Uint32BufferAttribute(index, 1) : new THREE.Uint16BufferAttribute(index, 1))
  geometry.setAttribute('position', new THREE.Float32BufferAttribute(posOut, 3))
  geometry.setAttribute('uv', new THREE.Float32BufferAttribute(uvOut, 2))
  geometry.setAttribute('normal', new THREE.Float32BufferAttribute(new Float32Array(count * 3), 3))

  const dsonIndex = Uint32Array.from(dsonOut)
  const firstSplit = new Int32Array(nv).fill(-1)
  const nextSplit = new Int32Array(count).fill(-1)
  for (let i = count - 1; i >= 0; i--) {
    const d = dsonIndex[i]
    nextSplit[i] = firstSplit[d]
    firstSplit[d] = i
  }
  const tris = Uint32Array.from(dsonTris)
  const mesh: DsonMesh = { geometry, dsonIndex, firstSplit, nextSplit, materialGroups, dsonTris: tris, dsonVertexCount: nv, recomputeNormals: () => {} }
  mesh.recomputeNormals = normalsUpdater(mesh)
  mesh.recomputeNormals()
  geometry.computeBoundingBox()
  geometry.computeBoundingSphere()
  return mesh
}

/** A copy with its own vertex buffers, for an instance that morphs (CPU morphs edit them in place). */
export function copyDsonMesh(src: DsonMesh): DsonMesh {
  const mesh: DsonMesh = { ...src, geometry: src.geometry.clone() }
  mesh.recomputeNormals = normalsUpdater(mesh)
  return mesh
}

function normalsUpdater(mesh: DsonMesh): () => void {
  const { geometry, dsonIndex, firstSplit, dsonTris: tris, dsonVertexCount: nv } = mesh
  const count = dsonIndex.length
  const welded = new Float32Array(nv * 3)
  return () => {
    const pos = geometry.attributes.position.array as Float32Array
    const nrm = geometry.attributes.normal.array as Float32Array
    // gather current positions per DSON vertex (all splits share one position)
    const p = new Float32Array(nv * 3)
    for (let d = 0; d < nv; d++) {
      const s = firstSplit[d]
      if (s < 0) continue
      p[d * 3] = pos[s * 3]
      p[d * 3 + 1] = pos[s * 3 + 1]
      p[d * 3 + 2] = pos[s * 3 + 2]
    }
    welded.fill(0)
    for (let t = 0; t < tris.length; t += 3) {
      const a = tris[t] * 3
      const b = tris[t + 1] * 3
      const c = tris[t + 2] * 3
      const e1x = p[b] - p[a]
      const e1y = p[b + 1] - p[a + 1]
      const e1z = p[b + 2] - p[a + 2]
      const e2x = p[c] - p[a]
      const e2y = p[c + 1] - p[a + 1]
      const e2z = p[c + 2] - p[a + 2]
      // area-weighted face normal
      const nx = e1y * e2z - e1z * e2y
      const ny = e1z * e2x - e1x * e2z
      const nz = e1x * e2y - e1y * e2x
      for (const v of [a, b, c]) {
        welded[v] += nx
        welded[v + 1] += ny
        welded[v + 2] += nz
      }
    }
    for (let i = 0; i < count; i++) {
      const d = dsonIndex[i] * 3
      const l = Math.hypot(welded[d], welded[d + 1], welded[d + 2]) || 1
      nrm[i * 3] = welded[d] / l
      nrm[i * 3 + 1] = welded[d + 1] / l
      nrm[i * 3 + 2] = welded[d + 2] / l
    }
    geometry.attributes.normal.needsUpdate = true
  }
}

/** Expands DSON vertex indices to every three.js vertex split from them. */
export function expandIndices(mesh: DsonMesh, dsonVerts: ArrayLike<number>, perVertex: number[][]): { indices: Uint32Array; values: Float32Array } {
  const idx: number[] = []
  const vals: number[] = []
  for (let i = 0; i < dsonVerts.length; i++) {
    const d = dsonVerts[i]
    if (d < 0 || d >= mesh.dsonVertexCount) continue
    for (let s = mesh.firstSplit[d]; s >= 0; s = mesh.nextSplit[s]) {
      idx.push(s)
      vals.push(...perVertex[i])
    }
  }
  return { indices: Uint32Array.from(idx), values: Float32Array.from(vals) }
}
