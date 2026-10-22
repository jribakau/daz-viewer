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
//
// The heavy work (splitting, subdivision, normals, skin weights, morph refinement) runs in the
// mesh worker (workers/meshJobs.ts), which keeps each mesh's subdivision for later jobs.

import * as THREE from 'three/webgpu'
import type { Json } from './parse'
import type { CpuMorphTarget } from '../../morphs/MorphSet'
import { meshWorker, newMeshKey, holdMesh } from '../../workers/mesh'
import { NormalWelder } from '../../workers/normals'
import { uploadRange } from '../../morphs/upload'
import type { CageDeltas, Ribbon } from '../../workers/meshJobs'
import { cell, rows } from './rows'

export interface DsonMesh {
  geometry: THREE.BufferGeometry
  /** The mesh worker's state for this mesh (its subdivision and UV splits); copies share it. */
  meshKey: number
  /** Drawn subdivided: render vertices are refined ones, not the cage's. */
  refined: boolean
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
  /**
   * Cage skin influences, before subdivision. `start` is a prefix sum of length vertexCount + 1;
   * `bone` and `weight` are the influences it indexes. Null when the mesh is not skinned.
   */
  cageSkin: { start: Int32Array; bone: Int32Array; weight: Float32Array; bones: THREE.Bone[] } | null
  /** The cage polygon each triangle of the full index came from, in index order. */
  triPoly: Uint32Array
  polyCount: number
  /** The index and material groups with every polygon shown; hiding polygons filters these. */
  fullIndex: Uint32Array
  fullGroups: { start: number; count: number; materialIndex: number }[]
  /** Polygons hidden by geografts, per graft. */
  hidden: Map<string, ArrayLike<number>>
  /** Strand hair drawn as ribbons: how to open them to width (widenRibbons). Null for polygon meshes. */
  ribbon: Ribbon | null
  /**
   * Recomputes normals smoothly across UV seams from the current positions: all of them, or the
   * ones around the three.js vertices `moved`. Returns the range of three.js vertices written.
   */
  recomputeNormals(moved?: ArrayLike<number>): [number, number] | null
}

export interface UvSet {
  /** Two floats per UV index. */
  uvs: Float32Array
  /** Seam overrides as (polygon, vertex, uv index) triplets. */
  overrides: Int32Array
}

export function parseUvSet(entry: Json): UvSet {
  const values = rows(entry?.uvs?.values)
  const uvs = new Float32Array(values.count * 2)
  for (let i = 0; i < values.count; i++) {
    uvs[i * 2] = cell(values, i, 0)
    uvs[i * 2 + 1] = cell(values, i, 1)
  }
  const triplets = rows(entry?.polygon_vertex_indices)
  const overrides = new Int32Array(triplets.count * 3)
  for (let i = 0; i < triplets.count; i++) for (let k = 0; k < 3; k++) overrides[i * 3 + k] = cell(triplets, i, k)
  return { uvs, overrides }
}

/**
 * Builds the mesh, subdivided `level` times when level > 0 (a SubD geometry drawn at that level).
 * The work runs in the mesh worker; this thread only reads the DSON arrays into typed arrays and
 * wraps the result in a BufferGeometry.
 */
export async function buildGeometry(geo: Json, uvSet: UvSet | null, level = 0): Promise<DsonMesh> {
  const verts = rows(geo.vertices?.values)
  // polygon rows: [group, material, v0, v1, ...]
  const polys = rows(geo.polylist?.values)
  const materialGroups = (geo.polygon_material_groups?.values ?? ['Default']) as string[]
  const nv = verts.count
  const basePositions = new Float32Array(nv * 3)
  for (let v = 0; v < nv; v++) for (let c = 0; c < 3; c++) basePositions[v * 3 + c] = cell(verts, v, c)
  const np = polys.count
  const polyStart = new Int32Array(np + 1)
  for (let pi = 0; pi < np; pi++) polyStart[pi + 1] = polyStart[pi] + polys.start[pi + 1] - polys.start[pi] - 2
  const polyVerts = new Int32Array(polyStart[np])
  const polyMaterial = new Int32Array(np)
  for (let pi = 0; pi < np; pi++) {
    polyMaterial[pi] = cell(polys, pi, 1)
    polyVerts.set(polys.data.subarray(polys.start[pi] + 2, polys.start[pi + 1]), polyStart[pi])
  }
  // strand hair: polylines in the same row layout, drawn as ribbons when there are no polygons
  const lines = np ? null : linesOf(rows(geo.polyline_list?.values))
  const key = newMeshKey()
  const out = await meshWorker.call(
    'build',
    {
      key,
      positions: basePositions.slice(),
      polyStart,
      polyVerts,
      polyMaterial,
      materialCount: materialGroups.length,
      uvs: uvSet ? uvSet.uvs.slice() : null,
      overrides: uvSet ? uvSet.overrides.slice() : null,
      level,
      boundary: geo.edge_interpolation_mode === 'edges_and_corners' ? 'edges-and-corners' : 'edges',
      lines,
    },
    // the typed arrays made here move to the worker; the UV set may be shared, so it is copied
    [polyStart.buffer, polyVerts.buffer, polyMaterial.buffer, ...(lines ? [lines.start.buffer, lines.verts.buffer, lines.material.buffer] : [])],
  )

  const geometry = new THREE.BufferGeometry()
  for (const g of out.groups) geometry.addGroup(g.start, g.count, g.materialIndex)
  geometry.setIndex(new THREE.BufferAttribute(out.index, 1))
  geometry.setAttribute('position', new THREE.BufferAttribute(out.position, 3))
  geometry.setAttribute('uv', new THREE.BufferAttribute(out.uv, 2))
  geometry.setAttribute('normal', new THREE.BufferAttribute(out.normal, 3))
  const mesh: DsonMesh = {
    geometry,
    meshKey: key,
    refined: out.refined,
    renderIndex: out.renderIndex,
    firstSplit: out.firstSplit,
    nextSplit: out.nextSplit,
    renderVertexCount: out.renderVertexCount,
    renderTris: out.renderTris,
    materialGroups,
    dsonTris: out.dsonTris,
    dsonVertexCount: nv,
    basePositions,
    cageSkin: null,
    triPoly: out.triPoly,
    polyCount: np,
    fullIndex: out.fullIndex,
    fullGroups: out.groups,
    hidden: new Map(),
    ribbon: out.ribbon,
    recomputeNormals: () => null,
  }
  holdMesh(mesh, key)
  mesh.recomputeNormals = normalsUpdater(mesh)
  // bounds as three would compute them, measured in the worker
  if (out.position.length) {
    geometry.boundingBox = new THREE.Box3(new THREE.Vector3(...out.bounds.min), new THREE.Vector3(...out.bounds.max))
    geometry.boundingSphere = new THREE.Sphere(geometry.boundingBox.getCenter(new THREE.Vector3()), out.bounds.radius)
  }
  return mesh
}

function linesOf(t: ReturnType<typeof rows>): { start: Int32Array; verts: Int32Array; material: Int32Array } | null {
  if (!t.count) return null
  const start = new Int32Array(t.count + 1)
  for (let l = 0; l < t.count; l++) start[l + 1] = start[l] + Math.max(0, t.start[l + 1] - t.start[l] - 2)
  const verts = new Int32Array(start[t.count])
  const material = new Int32Array(t.count)
  for (let l = 0; l < t.count; l++) {
    material[l] = cell(t, l, 1)
    if (start[l + 1] > start[l]) verts.set(t.data.subarray(t.start[l] + 2, t.start[l + 1]), start[l])
  }
  return { start, verts, material }
}

/**
 * A strand ribbon's root and tip width, cm. Line Start and End Width are DAZ's strand widths in
 * mm, a real hair's 0.05 or so, and DAZ renders the file's strands at those widths as round
 * tubes. A flat ribbon seen from all round covers 2/π of its width on average, so it is drawn π/2
 * wider to cover what the tube does. Without an authored width, the median gap between
 * neighbouring roots stands in.
 */
export function ribbonWidths(start: number | null, end: number | null, spacing: number): [number, number] {
  const authored = start && start > 0 ? (start / 10) * (Math.PI / 2) : 0
  const taper = start && start > 0 && end !== null && end >= 0 ? Math.min(1, end / start) : 0.5
  const root = authored || spacing
  return [root, root * taper]
}

/**
 * Opens the zero-width ribbons the worker built to `widths[material]` (root, tip in cm), then
 * welds normals across them. The cage, and everything refined from it, is untouched: the width
 * lives only in the drawn positions, which morphs and fits move by deltas.
 */
export function widenRibbons(mesh: DsonMesh, widths: [number, number][]) {
  const r = mesh.ribbon
  if (!r) return
  const pos = mesh.geometry.attributes.position as THREE.BufferAttribute
  const arr = pos.array as Float32Array
  for (let i = 0; i < r.along.length; i++) {
    const [root, tip] = widths[r.material[i]] ?? widths[0] ?? [0.1, 0.05]
    const half = (root + (tip - root) * r.along[i]) / 2
    arr[i * 3] += r.side[i * 3] * half
    arr[i * 3 + 1] += r.side[i * 3 + 1] * half
    arr[i * 3 + 2] += r.side[i * 3 + 2] * half
  }
  pos.needsUpdate = true
  mesh.recomputeNormals()
  mesh.geometry.computeBoundingBox()
  mesh.geometry.computeBoundingSphere()
}

/** A copy with its own vertex buffers, for an instance that morphs (CPU morphs edit them in place). */
export function copyDsonMesh(src: DsonMesh): DsonMesh {
  const mesh: DsonMesh = { ...src, geometry: src.geometry.clone(), hidden: new Map(src.hidden) }
  holdMesh(mesh, src.meshKey)
  mesh.recomputeNormals = normalsUpdater(mesh)
  return mesh
}

function normalsUpdater(mesh: DsonMesh): DsonMesh['recomputeNormals'] {
  const welder = new NormalWelder(mesh.renderIndex, mesh.firstSplit, mesh.nextSplit, mesh.renderTris, mesh.renderVertexCount)
  return (moved) => {
    const { geometry } = mesh
    const position = geometry.attributes.position.array as Float32Array
    const normal = geometry.attributes.normal as THREE.BufferAttribute
    let range: [number, number] | null = [0, mesh.renderIndex.length - 1]
    if (moved) range = welder.partial(position, normal.array as Float32Array, moved)
    else welder.full(position, normal.array as Float32Array)
    if (range) uploadRange(normal, range)
    return range
  }
}


/**
 * Morph targets from deltas on cage (DSON) vertices, made in the mesh worker: refined onto the
 * render vertices when the mesh is subdivided, then spread to every three.js vertex split from
 * them. Each carries its cage deltas, for fitting worn items to the morph (follow.ts).
 */
export function cageTargets(mesh: DsonMesh, items: CageDeltas[]): Promise<CpuMorphTarget[]> {
  if (!items.length) return Promise.resolve([])
  return meshWorker.call('targets', { key: mesh.meshKey, items })
}

/** cageTargets for one target on an unsubdivided mesh, here and now: no subdivision to apply, only UV splits. */
export function cageTargetNow(mesh: DsonMesh, verts: ArrayLike<number>, deltas: ArrayLike<number>): CpuMorphTarget {
  const { dsonVertexCount, firstSplit, nextSplit } = mesh
  // counted first, so every array is made once at its size
  let nCage = 0, n = 0
  for (let i = 0; i < verts.length; i++) {
    const d = verts[i]
    if (d < 0 || d >= dsonVertexCount) continue
    nCage++
    if (deltas[i * 3] === 0 && deltas[i * 3 + 1] === 0 && deltas[i * 3 + 2] === 0) continue
    for (let s = firstSplit[d]; s >= 0; s = nextSplit[s]) n++
  }
  const cageIdx = new Uint32Array(nCage), cageVals = new Float32Array(nCage * 3)
  const idx = new Uint32Array(n), vals = new Float32Array(n * 3)
  let c = 0, k = 0
  for (let i = 0; i < verts.length; i++) {
    const d = verts[i]
    if (d < 0 || d >= dsonVertexCount) continue
    const x = deltas[i * 3], y = deltas[i * 3 + 1], z = deltas[i * 3 + 2]
    cageIdx[c] = d
    cageVals[c * 3] = x
    cageVals[c * 3 + 1] = y
    cageVals[c * 3 + 2] = z
    c++
    if (x === 0 && y === 0 && z === 0) continue
    for (let s = firstSplit[d]; s >= 0; s = nextSplit[s]) {
      idx[k] = s
      vals[k * 3] = x
      vals[k * 3 + 1] = y
      vals[k * 3 + 2] = z
      k++
    }
  }
  return { indices: idx, deltas: vals, cage: { indices: cageIdx, deltas: cageVals } }
}

/** A target's deltas on cage vertices: the ones it was made from, or read back through the splits of an unsubdivided mesh. */
export function cageDeltas(mesh: DsonMesh, t: CpuMorphTarget): { indices: Uint32Array; deltas: Float32Array } | null {
  if (t.cage) return t.cage
  if (mesh.refined) return null
  const most = Math.min(t.indices.length, mesh.dsonVertexCount)
  const idx = new Uint32Array(most)
  const vals = new Float32Array(most * 3)
  const seen = new Uint8Array(mesh.dsonVertexCount)
  let n = 0
  for (let i = 0; i < t.indices.length; i++) {
    const d = mesh.renderIndex[t.indices[i]]
    if (d === undefined || seen[d]) continue
    seen[d] = 1
    idx[n] = d
    vals[n * 3] = t.deltas[i * 3]
    vals[n * 3 + 1] = t.deltas[i * 3 + 1]
    vals[n * 3 + 2] = t.deltas[i * 3 + 2]
    n++
  }
  return { indices: idx.slice(0, n), deltas: vals.slice(0, n * 3) }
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
  // filled in place and trimmed: a subdivided body's index is millions of entries
  const index = geometry.attributes.position.count > 65535 ? new Uint32Array(fullIndex.length) : new Uint16Array(fullIndex.length)
  let n = 0
  geometry.clearGroups()
  for (const g of fullGroups) {
    const start = n
    for (let t = g.start / 3, end = (g.start + g.count) / 3; t < end; t++) {
      if (hide[triPoly[t]]) continue
      index[n++] = fullIndex[t * 3]
      index[n++] = fullIndex[t * 3 + 1]
      index[n++] = fullIndex[t * 3 + 2]
    }
    if (n > start) geometry.addGroup(start, n - start, g.materialIndex)
  }
  geometry.setIndex(new THREE.BufferAttribute(index.slice(0, n), 1))
}
