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
  /** Polylines (strand hair), drawn as ribbons when the mesh has no polygons: `start`/`verts` like the polygons', a material per line. */
  lines?: { start: Int32Array; verts: Int32Array; material: Int32Array } | null
}

/**
 * Strand ribbons, per three.js vertex: the unit direction its edge of the ribbon lies in from the
 * strand (the two edges are opposite), where along the strand it is (0 root, 1 tip) and its line's
 * material. Built at zero width; the page widens them once the materials give the widths.
 */
export interface Ribbon {
  side: Float32Array
  along: Float32Array
  material: Int32Array
  /** Median distance between neighbouring roots, cm. */
  spacing: number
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
  ribbon: Ribbon | null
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
  renderTris: Uint32Array
  renderVertexCount: number
  dsonVertexCount: number
}

const meshes = new Map<number, MeshState>()

/** Triangles fanned from each polygon's first corner, as vertex triplets. */
function fan(start: ArrayLike<number>, verts: ArrayLike<number>, count: number): Uint32Array {
  let n = 0
  for (let f = 0; f < count; f++) n += Math.max(0, start[f + 1] - start[f] - 2)
  const out = new Uint32Array(n * 3)
  let t = 0
  for (let f = 0; f < count; f++)
    for (let k = start[f] + 2; k < start[f + 1]; k++) {
      out[t++] = verts[start[f]]
      out[t++] = verts[k - 1]
      out[t++] = verts[k]
    }
  return out
}

/** The UV index of every polygon corner: the vertex's own, unless a seam override gives the corner another. */
function cornerUvs(m: MeshInput): Int32Array {
  const out = Int32Array.from(m.polyVerts)
  const o = m.overrides
  if (o)
    for (let i = 0; i < o.length; i += 3) {
      const pi = o[i]
      for (let k = m.polyStart[pi]; k < m.polyStart[pi + 1]; k++) if (m.polyVerts[k] === o[i + 1]) out[k] = o[i + 2]
    }
  return out
}

/** Box min and max, and the sphere around the box's centre (as three computes them). */
function boundsOf(position: Float32Array): MeshOutput['bounds'] {
  const min: [number, number, number] = [Infinity, Infinity, Infinity]
  const max: [number, number, number] = [-Infinity, -Infinity, -Infinity]
  for (let i = 0; i < position.length; i += 3)
    for (let c = 0; c < 3; c++) {
      const x = position[i + c]
      if (x < min[c]) min[c] = x
      if (x > max[c]) max[c] = x
    }
  const cx = (min[0] + max[0]) / 2, cy = (min[1] + max[1]) / 2, cz = (min[2] + max[2]) / 2
  let r2 = 0
  for (let i = 0; i < position.length; i += 3) r2 = Math.max(r2, (position[i] - cx) ** 2 + (position[i + 1] - cy) ** 2 + (position[i + 2] - cz) ** 2)
  return { min, max, radius: Math.sqrt(r2) }
}

function build(m: MeshInput): MeshOutput {
  const nv = m.positions.length / 3
  const np = m.polyStart.length - 1
  const dsonTris = fan(m.polyStart, m.polyVerts, np)
  const uvOfCorner = cornerUvs(m)

  // the faces drawn: the cage's polygons, or the refined quads with the cage polygon each came from
  let faceCount: number
  let faceStart: Int32Array | null // null: quads, four corners each
  let faceVerts: Int32Array
  let faceUvs: Int32Array
  let facePoly: Int32Array | null // null: face f is polygon f
  let renderPositions: Float32Array
  let renderCount: number
  let uvValues: Float32Array
  let refinement: Refinement | null = null
  const strands = !np && m.lines && m.lines.start.length > 1 ? strandRibbons(m) : null
  // a strand's material is its line's
  const faceMaterial = strands ? m.lines!.material : m.polyMaterial
  if (strands) {
    refinement = strands.refinement
    renderPositions = refineDense(refinement, m.positions, 3)
    renderCount = refinement.vertexCount
    faceCount = refinement.quadParent.length
    faceStart = null
    faceVerts = refinement.quads
    faceUvs = refinement.quadValues
    facePoly = refinement.quadParent
    uvValues = refinement.values
  } else if (m.level > 0 && np) {
    let maxUv = (m.uvs ? m.uvs.length / 2 : 0) - 1
    for (let k = 0; k < uvOfCorner.length; k++) if (uvOfCorner[k] > maxUv) maxUv = uvOfCorner[k]
    const values = new Float32Array((maxUv + 1) * 2)
    if (m.uvs) values.set(m.uvs.subarray(0, Math.min(m.uvs.length, values.length)))
    const r = refine({ vertexCount: nv, faceStart: m.polyStart, faceVerts: m.polyVerts, faceValues: uvOfCorner, values }, m.level, m.boundary)
    refinement = r
    renderPositions = refineDense(r, m.positions, 3)
    renderCount = r.vertexCount
    faceCount = r.quadParent.length
    faceStart = null
    faceVerts = r.quads
    faceUvs = r.quadValues
    facePoly = r.quadParent
    uvValues = r.values
  } else {
    renderPositions = m.positions
    renderCount = nv
    faceCount = np
    faceStart = m.polyStart
    faceVerts = m.polyVerts
    faceUvs = uvOfCorner
    facePoly = null
    uvValues = m.uvs ?? new Float32Array(0)
  }

  // Split the render vertices by UV: each corner takes the split of its vertex with its UV, made
  // when first seen. A vertex's splits form a list in the order they were made (firstSplit, nextSplit).
  const corners = faceStart ? faceStart[faceCount] : faceCount * 4
  const firstSplit = new Int32Array(renderCount).fill(-1)
  const nextSplitAll = new Int32Array(corners)
  const splitVertex = new Uint32Array(corners)
  const splitUv = new Int32Array(corners)
  const cornerSplit = new Uint32Array(corners)
  let count = 0
  for (let c = 0; c < corners; c++) {
    const v = faceVerts[c], uv = faceUvs[c]
    let sp = firstSplit[v]
    let last = -1
    while (sp >= 0 && splitUv[sp] !== uv) {
      last = sp
      sp = nextSplitAll[sp]
    }
    if (sp < 0) {
      sp = count++
      splitVertex[sp] = v
      splitUv[sp] = uv
      nextSplitAll[sp] = -1
      if (last < 0) firstSplit[v] = sp
      else nextSplitAll[last] = sp
    }
    cornerSplit[c] = sp
  }
  const renderIndex = splitVertex.slice(0, count)
  const nextSplit = nextSplitAll.slice(0, count)
  const position = new Float32Array(count * 3)
  const uv = new Float32Array(count * 2)
  for (let i = 0; i < count; i++) {
    const v = renderIndex[i] * 3
    position[i * 3] = renderPositions[v]
    position[i * 3 + 1] = renderPositions[v + 1]
    position[i * 3 + 2] = renderPositions[v + 2]
    const u = splitUv[i]
    if (u >= 0 && u * 2 + 1 < uvValues.length) {
      uv[i * 2] = uvValues[u * 2]
      uv[i * 2 + 1] = uvValues[u * 2 + 1]
    }
  }

  // Triangles: fanned per face, in face order (renderTris, on render vertices), and grouped by
  // material for drawing (fullIndex, on the splits, with the polygon of each in triPoly). A face
  // whose material index is negative is drawn by no group.
  const startOf = (f: number) => (faceStart ? faceStart[f] : f * 4)
  const sizeOf = (f: number) => (faceStart ? faceStart[f + 1] - faceStart[f] : 4)
  let materials = m.materialCount
  for (let pi = 0; pi < faceMaterial.length; pi++) if (faceMaterial[pi] >= materials) materials = faceMaterial[pi] + 1
  const perMaterial = new Int32Array(materials)
  let triCount = 0
  for (let f = 0; f < faceCount; f++) {
    const n = Math.max(0, sizeOf(f) - 2)
    const mat = faceMaterial[facePoly ? facePoly[f] : f]
    triCount += n
    if (mat >= 0) perMaterial[mat] += n
  }
  const groups: MeshOutput['groups'] = []
  const next = new Int32Array(materials)
  let drawn = 0
  for (let mi = 0; mi < materials; mi++) {
    next[mi] = drawn
    if (perMaterial[mi]) groups.push({ start: drawn * 3, count: perMaterial[mi] * 3, materialIndex: mi })
    drawn += perMaterial[mi]
  }
  const renderTris = new Uint32Array(triCount * 3)
  const fullIndex = new Uint32Array(drawn * 3)
  const triPoly = new Uint32Array(drawn)
  let rt = 0
  for (let f = 0; f < faceCount; f++) {
    const pi = facePoly ? facePoly[f] : f
    const mat = faceMaterial[pi]
    const s = startOf(f), n = sizeOf(f)
    for (let k = 1; k + 1 < n; k++) {
      renderTris[rt++] = faceVerts[s]
      renderTris[rt++] = faceVerts[s + k]
      renderTris[rt++] = faceVerts[s + k + 1]
      if (!(mat >= 0)) continue
      const t = next[mat]++
      fullIndex[t * 3] = cornerSplit[s]
      fullIndex[t * 3 + 1] = cornerSplit[s + k]
      fullIndex[t * 3 + 2] = cornerSplit[s + k + 1]
      triPoly[t] = pi
    }
  }

  const normal = new Float32Array(count * 3)
  weldNormals(position, renderIndex, firstSplit, renderTris, renderCount, normal)

  // drawn vertex 2c is point c's edge on the -side, 2c + 1 on the +side
  let ribbon: Ribbon | null = null
  if (strands) {
    const side = new Float32Array(count * 3)
    const along = new Float32Array(count)
    const material = new Int32Array(count)
    for (let i = 0; i < count; i++) {
      const rv = renderIndex[i]
      const c = rv >> 1
      const sign = rv & 1 ? 1 : -1
      side[i * 3] = strands.side[c * 3] * sign
      side[i * 3 + 1] = strands.side[c * 3 + 1] * sign
      side[i * 3 + 2] = strands.side[c * 3 + 2] * sign
      along[i] = strands.along[c]
      material[i] = m.lines!.material[strands.line[c]]
    }
    ribbon = { side, along, material, spacing: strands.spacing }
  }

  meshes.set(m.key, { positions: m.positions, dsonTris, refinement, renderIndex, firstSplit, nextSplit, renderTris, renderVertexCount: renderCount, dsonVertexCount: nv })
  // what the worker keeps is copied: the rest moves to the page
  return {
    bounds: boundsOf(position),
    position,
    uv,
    normal,
    index: count > 65535 ? fullIndex.slice() : Uint16Array.from(fullIndex),
    groups,
    renderIndex: renderIndex.slice(),
    firstSplit: firstSplit.slice(),
    nextSplit: nextSplit.slice(),
    renderVertexCount: renderCount,
    renderTris,
    dsonTris: dsonTris.slice(),
    triPoly,
    fullIndex,
    refined: !!refinement,
    ribbon,
  }
}

interface Strands {
  /** Point c of the lines (`lines.verts[c]`) becomes drawn vertices 2c and 2c + 1. */
  refinement: Refinement
  /** Per point: the unit direction across the ribbon, root-to-tip position, and its line. */
  side: Float32Array
  along: Float32Array
  line: Int32Array
  spacing: number
}

/**
 * Flat ribbons along polylines, as a one-level "refinement" that copies each line point into two
 * drawn vertices. Everything refined from the cage (skin weights, morphs, fits) reaches both
 * copies through it unchanged. A ribbon lies across the strand and the direction out from the
 * roots' centre, so it lies flat on the hair's volume and faces outward like a card would. Its UVs
 * are its own (across, along), so a texture on the file's UV set does not reach it.
 */
function strandRibbons(m: MeshInput): Strands {
  const { start, verts } = m.lines!
  const p = m.positions
  const nv = p.length / 3
  const nl = start.length - 1
  const points = start[nl]
  const ok = (c: number) => verts[c] >= 0 && verts[c] < nv
  const rowStart = new Int32Array(points * 2 + 1)
  const col = new Int32Array(points * 2)
  for (let c = 0; c < points; c++) {
    const v = ok(c) ? verts[c] : 0
    col[c * 2] = col[c * 2 + 1] = v
    rowStart[c * 2 + 1] = c * 2 + 1
    rowStart[c * 2 + 2] = c * 2 + 2
  }
  const stencil = { rowStart, col, weight: new Float32Array(points * 2).fill(1), parentCount: nv }

  let quadCount = 0
  for (let l = 0; l < nl; l++) for (let c = start[l]; c + 1 < start[l + 1]; c++) if (ok(c) && ok(c + 1)) quadCount++
  const quads = new Int32Array(quadCount * 4)
  const quadParent = new Int32Array(quadCount)
  const quadValues = new Int32Array(quadCount * 4)
  let q = 0
  for (let l = 0; l < nl; l++)
    for (let c = start[l]; c + 1 < start[l + 1]; c++) {
      if (!ok(c) || !ok(c + 1)) continue
      const d = c + 1
      quads.set([c * 2, c * 2 + 1, d * 2 + 1, d * 2], q * 4)
      // one UV per drawn vertex (below), so the tangent frame runs along the strand
      quadValues.set([c * 2, c * 2 + 1, d * 2 + 1, d * 2], q * 4)
      quadParent[q++] = l
    }

  // the roots' centre, which a ribbon faces away from
  let cx = 0, cy = 0, cz = 0, roots = 0
  for (let l = 0; l < nl; l++) {
    const c = start[l]
    if (c >= start[l + 1] || !ok(c)) continue
    cx += p[verts[c] * 3]
    cy += p[verts[c] * 3 + 1]
    cz += p[verts[c] * 3 + 2]
    roots++
  }
  if (roots) {
    cx /= roots
    cy /= roots
    cz /= roots
  }

  const side = new Float32Array(points * 3)
  const along = new Float32Array(points)
  const line = new Int32Array(points)
  for (let l = 0; l < nl; l++) {
    const s = start[l], e = start[l + 1]
    let px = 0, py = 0, pz = 0, have = false
    for (let c = s; c < e; c++) {
      line[c] = l
      along[c] = e - s > 1 ? (c - s) / (e - s - 1) : 0
      if (!ok(c)) continue
      const a = c > s && ok(c - 1) ? verts[c - 1] : verts[c]
      const b = c + 1 < e && ok(c + 1) ? verts[c + 1] : verts[c]
      const tx = p[b * 3] - p[a * 3], ty = p[b * 3 + 1] - p[a * 3 + 1], tz = p[b * 3 + 2] - p[a * 3 + 2]
      const v = verts[c]
      const rx = p[v * 3] - cx, ry = p[v * 3 + 1] - cy, rz = p[v * 3 + 2] - cz
      let sx = ty * rz - tz * ry, sy = tz * rx - tx * rz, sz = tx * ry - ty * rx
      let len = Math.hypot(sx, sy, sz)
      const tl = Math.hypot(tx, ty, tz)
      if (len < 1e-6 * tl * Math.hypot(rx, ry, rz) || len === 0) {
        // the strand runs straight out from the centre here: keep the last direction, or take any across it
        if (have) {
          sx = px
          sy = py
          sz = pz
        } else if (Math.abs(ty) < 0.9 * tl) {
          sx = tz
          sy = 0
          sz = -tx
        } else {
          sx = 0
          sy = -tz
          sz = ty
        }
        len = Math.hypot(sx, sy, sz) || 1
      }
      sx /= len
      sy /= len
      sz /= len
      side[c * 3] = px = sx
      side[c * 3 + 1] = py = sy
      side[c * 3 + 2] = pz = sz
      have = true
    }
  }

  // UVs across (0 on the -side edge, 1 on the +side) and along (0 root, 1 tip) the ribbon, not the
  // file's: those are each strand's root on the scalp, the same all along it, which leaves no
  // strand direction for an anisotropic highlight to follow
  const values = new Float32Array(points * 4)
  for (let c = 0; c < points; c++) {
    values[c * 4 + 1] = along[c]
    values[c * 4 + 2] = 1
    values[c * 4 + 3] = along[c]
  }

  return {
    refinement: { levels: [stencil], vertexCount: points * 2, quads, quadParent, quadValues, values },
    side,
    along,
    line,
    spacing: rootSpacing(p, verts, start, ok),
  }
}

/** Median distance from each root to its nearest neighbour, on a grid of half-centimetre cells. */
function rootSpacing(p: Float32Array, verts: Int32Array, start: Int32Array, ok: (c: number) => boolean): number {
  const cell = 0.5
  const grid = new Map<string, number[]>()
  const roots: number[] = []
  for (let l = 0; l + 1 < start.length; l++) {
    const c = start[l]
    if (c >= start[l + 1] || !ok(c)) continue
    const v = verts[c]
    roots.push(v)
    const k = `${Math.floor(p[v * 3] / cell)},${Math.floor(p[v * 3 + 1] / cell)},${Math.floor(p[v * 3 + 2] / cell)}`
    const list = grid.get(k)
    if (list) list.push(v)
    else grid.set(k, [v])
  }
  const found: number[] = []
  for (const v of roots) {
    const ix = Math.floor(p[v * 3] / cell), iy = Math.floor(p[v * 3 + 1] / cell), iz = Math.floor(p[v * 3 + 2] / cell)
    let best = Infinity
    for (let dx = -1; dx <= 1; dx++)
      for (let dy = -1; dy <= 1; dy++)
        for (let dz = -1; dz <= 1; dz++) {
          for (const u of grid.get(`${ix + dx},${iy + dy},${iz + dz}`) ?? []) {
            if (u === v) continue
            const d = Math.hypot(p[u * 3] - p[v * 3], p[u * 3 + 1] - p[v * 3 + 1], p[u * 3 + 2] - p[v * 3 + 2])
            // roots that share a point are one root drawn twice
            if (d > 1e-5 && d < best) best = d
          }
        }
    if (best < Infinity) found.push(best)
  }
  if (!found.length) return 0
  found.sort((a, b) => a - b)
  return found[found.length >> 1]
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

/** Bone influences per vertex as compressed rows: vertex v's are [start[v], start[v + 1]). */
interface Influences {
  start: Int32Array
  bone: Int32Array
  weight: Float64Array
}

/** Sorts entries [from, to) of a row by weight, strongest first, keeping ties in order. */
function strongestFirst(inf: Influences, from: number, to: number) {
  const { bone, weight } = inf
  for (let i = from + 1; i < to; i++) {
    const b = bone[i], w = weight[i]
    let j = i - 1
    for (; j >= from && weight[j] < w; j--) {
      bone[j + 1] = bone[j]
      weight[j + 1] = weight[j]
    }
    bone[j + 1] = b
    weight[j + 1] = w
  }
}

/**
 * One subdivision level's influences: each child vertex sums its parents' by the stencil weights,
 * bones in the order first met. Under 1e-6 is dropped, and past eight only the strongest stay.
 */
function refineInfluences(src: Influences, lv: Refinement['levels'][number], bones: number): Influences {
  const rows = lv.rowStart.length - 1
  let cap = rows * 4
  let bone = new Int32Array(cap)
  let weight = new Float64Array(cap)
  const start = new Int32Array(rows + 1)
  // per bone: its sum in this row, and the row it was last met in
  const acc = new Float64Array(bones)
  const seen = new Int32Array(bones).fill(-1)
  const order = new Int32Array(bones)
  let at = 0
  for (let row = 0; row < rows; row++) {
    let met = 0
    for (let k = lv.rowStart[row]; k < lv.rowStart[row + 1]; k++) {
      const w = lv.weight[k]
      const p = lv.col[k]
      for (let j = src.start[p]; j < src.start[p + 1]; j++) {
        const b = src.bone[j]
        if (seen[b] !== row) {
          seen[b] = row
          acc[b] = 0
          order[met++] = b
        }
        acc[b] += src.weight[j] * w
      }
    }
    if (at + met > cap) {
      cap = Math.max(cap * 2, at + met)
      const b2 = new Int32Array(cap), w2 = new Float64Array(cap)
      b2.set(bone)
      w2.set(weight)
      bone = b2
      weight = w2
    }
    const from = at
    for (let i = 0; i < met; i++) {
      const b = order[i]
      if (acc[b] > 1e-6) {
        bone[at] = b
        weight[at++] = acc[b]
      }
    }
    if (at - from > 8) {
      const row = { start, bone, weight }
      strongestFirst(row, from, at)
      at = from + 8
    }
    start[row + 1] = at
  }
  return { start, bone, weight }
}

/**
 * skinIndex / skinWeight per three.js vertex: the four strongest influences, renormalised. On a
 * subdivided mesh the influences are refined like positions first (eight kept per level). DAZ
 * subdivides the posed cage instead; for linear blend skinning the two differ only slightly where
 * weights change fast.
 */
function skin(s: SkinInput): { skinIndex: Uint16Array; skinWeight: Float32Array } {
  const st = stateOf(s.key)
  // the cage's influences, without the zero ones
  const rows = s.start.length - 1
  let kept = 0
  for (let k = 0; k < s.weight.length; k++) if (s.weight[k] > 0) kept++
  let inf: Influences = { start: new Int32Array(rows + 1), bone: new Int32Array(kept), weight: new Float64Array(kept) }
  let bones = s.rootBone + 1
  for (let v = 0, at = 0; v < rows; v++) {
    for (let k = s.start[v]; k < s.start[v + 1]; k++)
      if (s.weight[k] > 0) {
        inf.bone[at] = s.bone[k]
        inf.weight[at++] = s.weight[k]
        if (s.bone[k] >= bones) bones = s.bone[k] + 1
      }
    inf.start[v + 1] = at
  }
  if (st.refinement) for (const lv of st.refinement.levels) inf = refineInfluences(inf, lv, bones)

  const count = st.renderIndex.length
  const skinIndex = new Uint16Array(count * 4)
  const skinWeight = new Float32Array(count * 4)
  const sorted = new Uint8Array(inf.start.length)
  for (let i = 0; i < count; i++) {
    const v = st.renderIndex[i]
    const from = v + 1 < inf.start.length ? inf.start[v] : 0
    const n = v + 1 < inf.start.length ? inf.start[v + 1] - from : 0
    // the splits of a vertex share its row: sorted once
    if (n > 4 && !sorted[v]) {
      strongestFirst(inf, from, from + n)
      sorted[v] = 1
    }
    const m = Math.min(4, n)
    let sum = 0
    for (let k = 0; k < m; k++) sum += inf.weight[from + k]
    if (sum <= 0) {
      skinIndex[i * 4] = s.rootBone
      skinWeight[i * 4] = 1
      continue
    }
    for (let k = 0; k < m; k++) {
      skinIndex[i * 4 + k] = inf.bone[from + k]
      skinWeight[i * 4 + k] = inf.weight[from + k] / sum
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
    let n = 0
    for (let i = 0; i < verts.length; i++) if (verts[i] >= 0 && verts[i] < st.dsonVertexCount) n++
    const cage = { indices: new Uint32Array(n), deltas: new Float32Array(n * 3) }
    for (let i = 0, at = 0; i < verts.length; i++) {
      const d = verts[i]
      if (d < 0 || d >= st.dsonVertexCount) continue
      cage.indices[at] = d
      cage.deltas.set(deltas.subarray(i * 3, i * 3 + 3), at * 3)
      at++
    }
    const render = st.refinement ? refineSparse(st.refinement, cage.indices, cage.deltas, 3) : { indices: cage.indices, data: cage.deltas }
    // every split of a vertex that moves takes its delta
    let splits = 0
    for (let i = 0; i < render.indices.length; i++) {
      if (render.data[i * 3] === 0 && render.data[i * 3 + 1] === 0 && render.data[i * 3 + 2] === 0) continue
      for (let s = st.firstSplit[render.indices[i]]; s >= 0; s = st.nextSplit[s]) splits++
    }
    const indices = new Uint32Array(splits)
    const out = new Float32Array(splits * 3)
    for (let i = 0, at = 0; i < render.indices.length; i++) {
      const x = render.data[i * 3], y = render.data[i * 3 + 1], z = render.data[i * 3 + 2]
      if (x === 0 && y === 0 && z === 0) continue
      for (let s = st.firstSplit[render.indices[i]]; s >= 0; s = st.nextSplit[s]) {
        indices[at] = s
        out[at * 3] = x
        out[at * 3 + 1] = y
        out[at * 3 + 2] = z
        at++
      }
    }
    return { indices, deltas: out, cage }
  })
}

/**
 * Replaces the cage positions and returns the delta of the drawn vertices, so a fit can move the
 * rest shape without discarding morphs already applied to the position buffer.
 */
function shiftCage({ key, positions }: { key: number; positions: Float32Array }): { delta: Float32Array } {
  const st = stateOf(key)
  if (positions.length !== st.positions.length) throw new Error(`mesh ${key} cage has ${st.positions.length / 3} vertices`)
  const cageDelta = new Float32Array(positions.length)
  for (let i = 0; i < positions.length; i++) cageDelta[i] = positions[i] - st.positions[i]
  st.positions.set(positions)
  const render = st.refinement ? refineDense(st.refinement, cageDelta, 3) : cageDelta
  const delta = new Float32Array(st.renderIndex.length * 3)
  for (let i = 0; i < st.renderIndex.length; i++) {
    const v = st.renderIndex[i] * 3
    delta[i * 3] = render[v]
    delta[i * 3 + 1] = render[v + 1]
    delta[i * 3 + 2] = render[v + 2]
  }
  return { delta }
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
  shiftCage,
  release: ({ key }: { key: number }) => {
    meshes.delete(key)
    return true
  },
}

export type MeshJobs = typeof meshJobs
