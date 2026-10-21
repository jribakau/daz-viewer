// DSON polygon meshes to three.js BufferGeometry. DSON stores one position per vertex and UVs
// separately, with per-polygon-corner overrides where a vertex sits on a UV seam. three.js needs
// one UV per vertex, so vertices are split by (position, uv) pair.
//
// A SubD geometry can be drawn subdivided (subdiv/catmark.ts). Everything DSON addresses by vertex
// (morph deltas, skin weights, fitting clothing, rigidity, grafts) stays in the cage's DSON vertex
// space and is refined on the way into the geometry, so two vertex spaces exist:
//   - cage vertices: the DSON file's, `dsonVertexCount` of them;
//   - render vertices: the cage's without subdivision, the refined ones with it. three.js vertices
//     are render vertices split along UV seams, and normals are welded over render vertices.

import * as THREE from 'three/webgpu'
import type { Json } from './parse'
import type { CpuMorphTarget } from '../../morphs/MorphSet'
import { refine, refineDense, refineSparse, type Refinement } from '../../subdiv/catmark'

export interface DsonMesh {
  geometry: THREE.BufferGeometry
  /** three.js vertex -> render vertex. */
  renderIndex: Uint32Array
  /** Render vertex -> first three.js vertex, then chained through `nextSplit`. */
  firstSplit: Int32Array
  nextSplit: Int32Array
  renderVertexCount: number
  /** Triangles as render vertex indices, for welded normal computation. */
  renderTris: Uint32Array
  /** Material group names in order of geometry groups. */
  materialGroups: string[]
  /** Triangles of the cage as DSON vertex indices, for fitting clothing to this mesh. */
  dsonTris: Uint32Array
  dsonVertexCount: number
  /** Unmorphed position of every DSON vertex (xyz), for fitting clothing to this mesh. */
  basePositions: Float32Array
  /** The subdivision from cage to render vertices; null when drawn as the cage. */
  refinement: Refinement | null
  /** The cage polygon each triangle of the full index came from, in index order. */
  triPoly: Uint32Array
  polyCount: number
  /** The index and material groups with every polygon shown; hiding polygons filters these. */
  fullIndex: Uint32Array
  fullGroups: { start: number; count: number; materialIndex: number }[]
  /** Polygons hidden by geografts, per graft. */
  hidden: Map<string, ArrayLike<number>>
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

/**
 * Builds the mesh, subdivided `level` times when level > 0 (a SubD geometry drawn at that level).
 * `boundary` is DAZ's edge interpolation: sharp boundary edges, and optionally sharp corners.
 */
export function buildGeometry(geo: Json, uvSet: UvSet | null, level = 0): DsonMesh {
  const verts = geo.vertices.values as [number, number, number][]
  const polys = geo.polylist.values as number[][]
  const materialGroups = (geo.polygon_material_groups?.values ?? ['Default']) as string[]
  const nv = verts.length
  const basePositions = new Float32Array(nv * 3)
  for (let v = 0; v < nv; v++) {
    const p = verts[v]
    basePositions[v * 3] = p[0]
    basePositions[v * 3 + 1] = p[1]
    basePositions[v * 3 + 2] = p[2]
  }
  // the UV index of every polygon corner: the vertex's own, or the polygon's override on a seam
  const cornerUv = (pi: number, v: number) => uvSet?.overrides.get(pi)?.get(v) ?? v
  const dsonTris: number[] = []
  for (const poly of polys) for (let k = 3; k < poly.length; k++) dsonTris.push(poly[2], poly[k - 1], poly[k])

  // render faces: the cage's polygons, or the refined quads with the cage polygon each came from
  let faces: { count: number; verts: (f: number, k: number) => number; uv: (f: number, k: number) => number; poly: (f: number) => number; size: (f: number) => number }
  let renderPositions: Float32Array
  let renderCount: number
  let uvAt: (uvIndex: number) => [number, number]
  let refinement: Refinement | null = null
  if (level > 0 && polys.length) {
    const faceStart = new Int32Array(polys.length + 1)
    for (let pi = 0; pi < polys.length; pi++) faceStart[pi + 1] = faceStart[pi] + polys[pi].length - 2
    const faceVerts = new Int32Array(faceStart[polys.length])
    const faceValues = new Int32Array(faceVerts.length)
    let maxUv = (uvSet?.uvs.length ?? 0) - 1
    for (let pi = 0; pi < polys.length; pi++) {
      const poly = polys[pi]
      for (let k = 2; k < poly.length; k++) {
        const at = faceStart[pi] + k - 2
        faceVerts[at] = poly[k]
        faceValues[at] = cornerUv(pi, poly[k])
        if (faceValues[at] > maxUv) maxUv = faceValues[at]
      }
    }
    const values = new Float32Array((maxUv + 1) * 2)
    uvSet?.uvs.forEach((uv, i) => {
      values[i * 2] = uv[0]
      values[i * 2 + 1] = uv[1]
    })
    const boundary = geo.edge_interpolation_mode === 'edges_and_corners' ? 'edges-and-corners' : 'edges'
    const r = refine({ vertexCount: nv, faceStart, faceVerts, faceValues, values }, level, boundary)
    refinement = r
    renderPositions = refineDense(r, basePositions, 3)
    renderCount = r.vertexCount
    faces = {
      count: r.quadParent.length,
      verts: (f, k) => r.quads[f * 4 + k],
      uv: (f, k) => r.quadValues[f * 4 + k],
      poly: (f) => r.quadParent[f],
      size: () => 4,
    }
    uvAt = (i) => [r.values[i * 2], r.values[i * 2 + 1]]
  } else {
    renderPositions = basePositions
    renderCount = nv
    faces = {
      count: polys.length,
      verts: (f, k) => polys[f][k + 2],
      uv: (f, k) => cornerUv(f, polys[f][k + 2]),
      poly: (f) => f,
      size: (f) => polys[f].length - 2,
    }
    uvAt = (i) => {
      const uv = uvSet?.uvs[i]
      return uv ? [uv[0], uv[1]] : [0, 0]
    }
  }

  // split render vertices by uv
  const key = new Map<number, number>()
  const posOut: number[] = []
  const uvOut: number[] = []
  const renderOut: number[] = []
  const vertexFor = (v: number, uvIndex: number): number => {
    const k = v * 4194304 + uvIndex // fits in 2^53 for meshes up to ~2M vertices
    let idx = key.get(k)
    if (idx === undefined) {
      idx = renderOut.length
      key.set(k, idx)
      posOut.push(renderPositions[v * 3], renderPositions[v * 3 + 1], renderPositions[v * 3 + 2])
      const [u, w] = uvAt(uvIndex)
      uvOut.push(u, w)
      renderOut.push(v)
    }
    return idx
  }

  const perMaterial: number[][] = materialGroups.map(() => [])
  const polysPerMaterial: number[][] = materialGroups.map(() => [])
  const renderTris: number[] = []
  const idx: number[] = []
  const corners: number[] = []
  for (let f = 0; f < faces.count; f++) {
    const pi = faces.poly(f)
    const mat = polys[pi][1]
    const n = faces.size(f)
    idx.length = corners.length = 0
    for (let k = 0; k < n; k++) {
      corners.push(faces.verts(f, k))
      idx.push(vertexFor(corners[k], faces.uv(f, k)))
    }
    const list = perMaterial[mat] ?? (perMaterial[mat] = [])
    const owners = polysPerMaterial[mat] ?? (polysPerMaterial[mat] = [])
    for (let k = 1; k + 1 < n; k++) {
      list.push(idx[0], idx[k], idx[k + 1])
      owners.push(pi)
      renderTris.push(corners[0], corners[k], corners[k + 1])
    }
  }

  const geometry = new THREE.BufferGeometry()
  const index: number[] = []
  const triPoly: number[] = []
  const fullGroups: DsonMesh['fullGroups'] = []
  perMaterial.forEach((tris, m) => {
    if (!tris.length) return
    fullGroups.push({ start: index.length, count: tris.length, materialIndex: m })
    geometry.addGroup(index.length, tris.length, m)
    for (const i of tris) index.push(i)
    for (const p of polysPerMaterial[m]) triPoly.push(p)
  })
  const count = renderOut.length
  geometry.setIndex(count > 65535 ? new THREE.Uint32BufferAttribute(index, 1) : new THREE.Uint16BufferAttribute(index, 1))
  geometry.setAttribute('position', new THREE.Float32BufferAttribute(posOut, 3))
  geometry.setAttribute('uv', new THREE.Float32BufferAttribute(uvOut, 2))
  geometry.setAttribute('normal', new THREE.Float32BufferAttribute(new Float32Array(count * 3), 3))

  const renderIndex = Uint32Array.from(renderOut)
  const firstSplit = new Int32Array(renderCount).fill(-1)
  const nextSplit = new Int32Array(count).fill(-1)
  for (let i = count - 1; i >= 0; i--) {
    const d = renderIndex[i]
    nextSplit[i] = firstSplit[d]
    firstSplit[d] = i
  }
  const mesh: DsonMesh = {
    geometry,
    renderIndex,
    firstSplit,
    nextSplit,
    renderVertexCount: renderCount,
    renderTris: Uint32Array.from(renderTris),
    materialGroups,
    dsonTris: Uint32Array.from(dsonTris),
    dsonVertexCount: nv,
    basePositions,
    refinement,
    triPoly: Uint32Array.from(triPoly),
    polyCount: polys.length,
    fullIndex: Uint32Array.from(index),
    fullGroups,
    hidden: new Map(),
    recomputeNormals: () => {},
  }
  mesh.recomputeNormals = normalsUpdater(mesh)
  mesh.recomputeNormals()
  geometry.computeBoundingBox()
  geometry.computeBoundingSphere()
  return mesh
}

/** A copy with its own vertex buffers, for an instance that morphs (CPU morphs edit them in place). */
export function copyDsonMesh(src: DsonMesh): DsonMesh {
  const mesh: DsonMesh = { ...src, geometry: src.geometry.clone(), hidden: new Map(src.hidden) }
  mesh.recomputeNormals = normalsUpdater(mesh)
  return mesh
}

function normalsUpdater(mesh: DsonMesh): () => void {
  const { geometry, renderIndex, firstSplit, renderTris: tris, renderVertexCount: nv } = mesh
  const count = renderIndex.length
  const welded = new Float32Array(nv * 3)
  return () => {
    const pos = geometry.attributes.position.array as Float32Array
    const nrm = geometry.attributes.normal.array as Float32Array
    // gather current positions per render vertex (all splits share one position)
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
      const d = renderIndex[i] * 3
      const l = Math.hypot(welded[d], welded[d + 1], welded[d + 2]) || 1
      nrm[i * 3] = welded[d] / l
      nrm[i * 3 + 1] = welded[d + 1] / l
      nrm[i * 3 + 2] = welded[d + 2] / l
    }
    geometry.attributes.normal.needsUpdate = true
  }
}

/**
 * A morph target from deltas on cage (DSON) vertices: refined onto the render vertices when the
 * mesh is subdivided, then spread to every three.js vertex split from them. The cage deltas ride
 * along, for fitting worn items to the morph (follow.ts).
 */
export function cageTarget(mesh: DsonMesh, verts: ArrayLike<number>, deltas: ArrayLike<number>): CpuMorphTarget {
  const cageIdx: number[] = []
  const cageVals: number[] = []
  for (let i = 0; i < verts.length; i++) {
    const d = verts[i]
    if (d < 0 || d >= mesh.dsonVertexCount) continue
    cageIdx.push(d)
    cageVals.push(deltas[i * 3], deltas[i * 3 + 1], deltas[i * 3 + 2])
  }
  const cage = { indices: Uint32Array.from(cageIdx), deltas: Float32Array.from(cageVals) }
  const render = mesh.refinement ? refineSparse(mesh.refinement, cage.indices, cage.deltas, 3) : { indices: cage.indices, data: cage.deltas }
  const idx: number[] = []
  const vals: number[] = []
  for (let i = 0; i < render.indices.length; i++) {
    const x = render.data[i * 3], y = render.data[i * 3 + 1], z = render.data[i * 3 + 2]
    if (x === 0 && y === 0 && z === 0) continue
    for (let s = mesh.firstSplit[render.indices[i]]; s >= 0; s = mesh.nextSplit[s]) {
      idx.push(s)
      vals.push(x, y, z)
    }
  }
  return { indices: Uint32Array.from(idx), deltas: Float32Array.from(vals), cage }
}

/** A target's deltas on cage vertices: the ones it was made from, or read back through the splits of an unsubdivided mesh. */
export function cageDeltas(mesh: DsonMesh, t: CpuMorphTarget): { indices: Uint32Array; deltas: Float32Array } | null {
  if (t.cage) return t.cage
  if (mesh.refinement) return null
  const idx: number[] = []
  const vals: number[] = []
  const seen = new Uint8Array(mesh.dsonVertexCount)
  for (let i = 0; i < t.indices.length; i++) {
    const d = mesh.renderIndex[t.indices[i]]
    if (d === undefined || seen[d]) continue
    seen[d] = 1
    idx.push(d)
    vals.push(t.deltas[i * 3], t.deltas[i * 3 + 1], t.deltas[i * 3 + 2])
  }
  return { indices: Uint32Array.from(idx), deltas: Float32Array.from(vals) }
}

/**
 * Hides polygons for one geograft (`polys`), or shows them again (null), and rebuilds the index
 * from every graft's hidden set. Geografts replace a patch of the body with their own geometry.
 */
export function setHiddenPolygons(mesh: DsonMesh, owner: string, polys: ArrayLike<number> | null) {
  if (polys) mesh.hidden.set(owner, polys)
  else if (!mesh.hidden.delete(owner)) return
  const hide = new Uint8Array(mesh.polyCount)
  for (const list of mesh.hidden.values()) for (let i = 0; i < list.length; i++) if (list[i] < hide.length) hide[list[i]] = 1
  const { geometry, fullIndex, fullGroups, triPoly } = mesh
  const index: number[] = []
  geometry.clearGroups()
  for (const g of fullGroups) {
    const start = index.length
    for (let t = g.start / 3, end = (g.start + g.count) / 3; t < end; t++) {
      if (hide[triPoly[t]]) continue
      index.push(fullIndex[t * 3], fullIndex[t * 3 + 1], fullIndex[t * 3 + 2])
    }
    if (index.length > start) geometry.addGroup(start, index.length - start, g.materialIndex)
  }
  const big = geometry.attributes.position.count > 65535
  geometry.setIndex(big ? new THREE.Uint32BufferAttribute(index, 1) : new THREE.Uint16BufferAttribute(index, 1))
}
