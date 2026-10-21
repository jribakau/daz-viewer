// The heavy part of turning a DSON mesh into drawable buffers, run in the mesh worker: splitting
// vertices along UV seams, subdividing SubD meshes, welding normals, refining skin weights and
// morph deltas from the cage onto the drawn vertices. Pure data in and out (no three.js), so it
// runs anywhere. The worker keeps each mesh's subdivision and splits, keyed by the mesh, so later
// jobs (skin, morphs) send only their own data.

import { refine, refineDense, refineSparse, type BoundaryInterpolation, type Refinement } from '../subdiv/catmark'
import { weldNormals } from './normals'
import { bindToSurface, type SurfaceBinding } from '../loaders/dson/bind'

export interface MeshInput {
  key: number
  /** Cage (DSON) vertex positions, xyz. */
  positions: Float32Array
  /** Each polygon's corners in `polyVerts`, plus the end. */
  polyStart: Int32Array
  polyVerts: Int32Array
  polyMaterial: Int32Array
  materialCount: number
  /** UVs, two floats per UV index; null without a UV set. */
  uvs: Float32Array | null
  /** UV seam overrides as (polygon, vertex, uv index) triplets. */
  overrides: Int32Array | null
  level: number
  boundary: BoundaryInterpolation
}

export interface MeshOutput {
  position: Float32Array
  uv: Float32Array
  normal: Float32Array
  index: Uint32Array | Uint16Array
  groups: { start: number; count: number; materialIndex: number }[]
  /** three.js vertex -> render vertex. */
  renderIndex: Uint32Array
  firstSplit: Int32Array
  nextSplit: Int32Array
  renderVertexCount: number
  renderTris: Uint32Array
  dsonTris: Uint32Array
  triPoly: Uint32Array
  fullIndex: Uint32Array
  refined: boolean
  /** Bounds of the drawn positions: box min and max, and a sphere around the box's centre (as three computes them). */
  bounds: { min: [number, number, number]; max: [number, number, number]; radius: number }
}

interface MeshState {
  /** The cage: positions and triangles, for binding worn items to it. */
  positions: Float32Array
  dsonTris: Uint32Array
  refinement: Refinement | null
  renderIndex: Uint32Array
  firstSplit: Int32Array
  nextSplit: Int32Array
  dsonVertexCount: number
}

const meshes = new Map<number, MeshState>()

function build(m: MeshInput): MeshOutput {
  const nv = m.positions.length / 3
  const np = m.polyStart.length - 1
  const overrides = new Map<number, number>()
  if (m.overrides) for (let i = 0; i < m.overrides.length; i += 3) overrides.set(m.overrides[i] * nv + m.overrides[i + 1], m.overrides[i + 2])
  const cornerUv = (pi: number, v: number) => overrides.get(pi * nv + v) ?? v
  const dsonTris: number[] = []
  for (let pi = 0; pi < np; pi++) {
    const s = m.polyStart[pi], e = m.polyStart[pi + 1]
    for (let k = s + 2; k < e; k++) dsonTris.push(m.polyVerts[s], m.polyVerts[k - 1], m.polyVerts[k])
  }

  // render faces: the cage's polygons, or the refined quads with the cage polygon each came from
  let faceCount: number
  let faceStartAt: (f: number) => number
  let faceSize: (f: number) => number
  let faceVert: (at: number) => number
  let faceUv: (f: number, at: number) => number
  let facePoly: (f: number) => number
  let renderPositions: Float32Array
  let renderCount: number
  let uvValues: Float32Array
  let refinement: Refinement | null = null
  if (m.level > 0 && np) {
    const faceValues = new Int32Array(m.polyVerts.length)
    let maxUv = (m.uvs ? m.uvs.length / 2 : 0) - 1
    for (let pi = 0; pi < np; pi++) {
      for (let k = m.polyStart[pi]; k < m.polyStart[pi + 1]; k++) {
        faceValues[k] = cornerUv(pi, m.polyVerts[k])
        if (faceValues[k] > maxUv) maxUv = faceValues[k]
      }
    }
    const values = new Float32Array((maxUv + 1) * 2)
    if (m.uvs) values.set(m.uvs.subarray(0, Math.min(m.uvs.length, values.length)))
    const r = refine({ vertexCount: nv, faceStart: m.polyStart, faceVerts: m.polyVerts, faceValues, values }, m.level, m.boundary)
    refinement = r
    renderPositions = refineDense(r, m.positions, 3)
    renderCount = r.vertexCount
    faceCount = r.quadParent.length
    faceStartAt = (f) => f * 4
    faceSize = () => 4
    faceVert = (at) => r.quads[at]
    faceUv = (_f, at) => r.quadValues[at]
    facePoly = (f) => r.quadParent[f]
    uvValues = r.values
  } else {
    renderPositions = m.positions
    renderCount = nv
    faceCount = np
    faceStartAt = (f) => m.polyStart[f]
    faceSize = (f) => m.polyStart[f + 1] - m.polyStart[f]
    faceVert = (at) => m.polyVerts[at]
    faceUv = (f, at) => cornerUv(f, m.polyVerts[at])
    facePoly = (f) => f
    uvValues = m.uvs ?? new Float32Array(0)
  }

  // split render vertices by uv
  const key = new Map<number, number>()
  const uvCount = uvValues.length / 2 + 1
  let posOut = new Float32Array(Math.max(16, renderCount * 3 * 1.1) | 0)
  let uvOut = new Float32Array((posOut.length / 3) * 2)
  let renderOut = new Uint32Array(posOut.length / 3)
  let count = 0
  const vertexFor = (v: number, uvIndex: number): number => {
    const k = v * uvCount + uvIndex
    let idx = key.get(k)
    if (idx === undefined) {
      idx = count++
      if (idx >= renderOut.length) {
        const grow = renderOut.length * 2
        const p2 = new Float32Array(grow * 3), u2 = new Float32Array(grow * 2), r2 = new Uint32Array(grow)
        p2.set(posOut)
        u2.set(uvOut)
        r2.set(renderOut)
        posOut = p2
        uvOut = u2
        renderOut = r2
      }
      key.set(k, idx)
      posOut[idx * 3] = renderPositions[v * 3]
      posOut[idx * 3 + 1] = renderPositions[v * 3 + 1]
      posOut[idx * 3 + 2] = renderPositions[v * 3 + 2]
      const valid = uvIndex >= 0 && uvIndex * 2 + 1 < uvValues.length
      uvOut[idx * 2] = valid ? uvValues[uvIndex * 2] : 0
      uvOut[idx * 2 + 1] = valid ? uvValues[uvIndex * 2 + 1] : 0
      renderOut[idx] = v
    }
    return idx
  }

  const perMaterial: number[][] = Array.from({ length: m.materialCount }, () => [])
  const polysPerMaterial: number[][] = Array.from({ length: m.materialCount }, () => [])
  const renderTris: number[] = []
  const idx: number[] = []
  const corners: number[] = []
  for (let f = 0; f < faceCount; f++) {
    const pi = facePoly(f)
    const mat = m.polyMaterial[pi]
    const n = faceSize(f), s = faceStartAt(f)
    idx.length = corners.length = 0
    for (let k = 0; k < n; k++) {
      corners.push(faceVert(s + k))
      idx.push(vertexFor(corners[k], faceUv(f, s + k)))
    }
    const list = perMaterial[mat] ?? (perMaterial[mat] = [])
    const owners = polysPerMaterial[mat] ?? (polysPerMaterial[mat] = [])
    for (let k = 1; k + 1 < n; k++) {
      list.push(idx[0], idx[k], idx[k + 1])
      owners.push(pi)
      renderTris.push(corners[0], corners[k], corners[k + 1])
    }
  }

  const fullIndex: number[] = []
  const triPoly: number[] = []
  const groups: MeshOutput['groups'] = []
  perMaterial.forEach((tris, mi) => {
    if (!tris.length) return
    groups.push({ start: fullIndex.length, count: tris.length, materialIndex: mi })
    for (const i of tris) fullIndex.push(i)
    for (const p of polysPerMaterial[mi]) triPoly.push(p)
  })

  const renderIndex = renderOut.slice(0, count)
  const firstSplit = new Int32Array(renderCount).fill(-1)
  const nextSplit = new Int32Array(count).fill(-1)
  for (let i = count - 1; i >= 0; i--) {
    const d = renderIndex[i]
    nextSplit[i] = firstSplit[d]
    firstSplit[d] = i
  }
  const position = posOut.slice(0, count * 3)
  const normal = new Float32Array(count * 3)
  const tris = Uint32Array.from(renderTris)
  weldNormals(position, renderIndex, firstSplit, tris, renderCount, normal)
  const cageTris = Uint32Array.from(dsonTris)

  meshes.set(m.key, { positions: m.positions, dsonTris: cageTris, refinement, renderIndex, firstSplit, nextSplit, dsonVertexCount: nv })
  const min: [number, number, number] = [Infinity, Infinity, Infinity], max: [number, number, number] = [-Infinity, -Infinity, -Infinity]
  for (let i = 0; i < position.length; i += 3) {
    for (let c = 0; c < 3; c++) {
      const x = position[i + c]
      if (x < min[c]) min[c] = x
      if (x > max[c]) max[c] = x
    }
  }
  const cx = (min[0] + max[0]) / 2, cy = (min[1] + max[1]) / 2, cz = (min[2] + max[2]) / 2
  let r2 = 0
  for (let i = 0; i < position.length; i += 3) r2 = Math.max(r2, (position[i] - cx) ** 2 + (position[i + 1] - cy) ** 2 + (position[i + 2] - cz) ** 2)
  return {
    bounds: { min, max, radius: Math.sqrt(r2) },
    position,
    uv: uvOut.slice(0, count * 2),
    normal,
    index: count > 65535 ? Uint32Array.from(fullIndex) : Uint16Array.from(fullIndex),
    groups,
    renderIndex: renderIndex.slice(),
    firstSplit: firstSplit.slice(),
    nextSplit: nextSplit.slice(),
    renderVertexCount: renderCount,
    renderTris: tris,
    dsonTris: cageTris.slice(),
    triPoly: Uint32Array.from(triPoly),
    fullIndex: Uint32Array.from(fullIndex),
    refined: !!refinement,
  }
}

function stateOf(key: number): MeshState {
  const s = meshes.get(key)
  if (!s) throw new Error(`mesh ${key} is not in the worker`)
  return s
}

export interface SkinInput {
  key: number
  /** Influences per cage vertex as compressed rows: vertex v's are [start[v], start[v + 1]). */
  start: Int32Array
  bone: Int32Array
  weight: Float32Array
  /** Bone that takes vertices with no weights. */
  rootBone: number
}

/**
 * skinIndex / skinWeight per three.js vertex: the four strongest influences, renormalised. On a
 * subdivided mesh the influences are refined like positions first (eight kept per level). DAZ
 * subdivides the posed cage instead; for linear blend skinning the two differ only slightly where
 * weights change fast.
 */
function skin(s: SkinInput): { skinIndex: Uint16Array; skinWeight: Float32Array } {
  const st = stateOf(s.key)
  let lists: [number, number][][] = []
  for (let v = 0; v < s.start.length - 1; v++) {
    const l: [number, number][] = []
    for (let k = s.start[v]; k < s.start[v + 1]; k++) if (s.weight[k] > 0) l.push([s.bone[k], s.weight[k]])
    lists.push(l)
  }
  if (st.refinement) {
    const acc = new Map<number, number>()
    for (const lv of st.refinement.levels) {
      const n = lv.rowStart.length - 1
      const dst: [number, number][][] = new Array(n)
      for (let row = 0; row < n; row++) {
        acc.clear()
        for (let k = lv.rowStart[row]; k < lv.rowStart[row + 1]; k++) {
          const w = lv.weight[k]
          for (const [bone, bw] of lists[lv.col[k]]) acc.set(bone, (acc.get(bone) ?? 0) + bw * w)
        }
        const list: [number, number][] = []
        for (const e of acc) if (e[1] > 1e-6) list.push(e)
        if (list.length > 8) list.sort((a, b) => b[1] - a[1]).length = 8
        dst[row] = list
      }
      lists = dst
    }
  }
  const count = st.renderIndex.length
  const skinIndex = new Uint16Array(count * 4)
  const skinWeight = new Float32Array(count * 4)
  for (let i = 0; i < count; i++) {
    const c = lists[st.renderIndex[i]] ?? []
    if (c.length > 4) c.sort((a, b) => b[1] - a[1])
    let sum = 0
    for (let k = 0; k < 4 && k < c.length; k++) sum += c[k][1]
    if (sum <= 0) {
      skinIndex[i * 4] = s.rootBone
      skinWeight[i * 4] = 1
      continue
    }
    for (let k = 0; k < 4 && k < c.length; k++) {
      skinIndex[i * 4 + k] = c[k][0]
      skinWeight[i * 4 + k] = c[k][1] / sum
    }
  }
  return { skinIndex, skinWeight }
}

export interface CageDeltas {
  /** Cage vertices, and xyz deltas for each. */
  verts: Int32Array | Uint32Array
  deltas: Float32Array
}

export interface RenderTarget {
  /** three.js vertices and their xyz deltas. */
  indices: Uint32Array
  deltas: Float32Array
  /** The cage deltas the target was made from, out-of-range vertices dropped. */
  cage: { indices: Uint32Array; deltas: Float32Array }
}

/** Morph targets from cage deltas: refined onto the render vertices, then spread to every UV split. */
function targets(t: { key: number; items: CageDeltas[] }): RenderTarget[] {
  const st = stateOf(t.key)
  return t.items.map(({ verts, deltas }) => {
    const cageIdx: number[] = []
    const cageVals: number[] = []
    for (let i = 0; i < verts.length; i++) {
      const d = verts[i]
      if (d < 0 || d >= st.dsonVertexCount) continue
      cageIdx.push(d)
      cageVals.push(deltas[i * 3], deltas[i * 3 + 1], deltas[i * 3 + 2])
    }
    const cage = { indices: Uint32Array.from(cageIdx), deltas: Float32Array.from(cageVals) }
    const render = st.refinement ? refineSparse(st.refinement, cage.indices, cage.deltas, 3) : { indices: cage.indices, data: cage.deltas }
    const idx: number[] = []
    const vals: number[] = []
    for (let i = 0; i < render.indices.length; i++) {
      const x = render.data[i * 3], y = render.data[i * 3 + 1], z = render.data[i * 3 + 2]
      if (x === 0 && y === 0 && z === 0) continue
      for (let s = st.firstSplit[render.indices[i]]; s >= 0; s = st.nextSplit[s]) {
        idx.push(s)
        vals.push(x, y, z)
      }
    }
    return { indices: Uint32Array.from(idx), deltas: Float32Array.from(vals), cage }
  })
}

/** Binds worn item `item` to body `body` for auto-follow (bind.ts); `pairs` are geograft seam (item, body) vertex pairs, flattened. */
function bind({ body, item, pairs }: { body: number; item: number; pairs: Int32Array | null }): SurfaceBinding {
  const b = stateOf(body), i = stateOf(item)
  return bindToSurface({ positions: b.positions, tris: b.dsonTris }, { positions: i.positions }, pairs ?? undefined)
}

export const meshJobs = {
  build,
  skin,
  targets,
  bind,
  release: ({ key }: { key: number }) => {
    meshes.delete(key)
    return true
  },
}

export type MeshJobs = typeof meshJobs
