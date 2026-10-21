// Catmull-Clark subdivision as DAZ Studio applies it to SubD figures: OpenSubdiv's Catmark scheme
// with boundary edges kept sharp, refined uniformly (refined points, not the limit surface), and
// UVs refined as face-varying data that stays linear only at UV corners. The result matches
// OpenSubdiv's Far::TopologyRefiner vertex for vertex: the same child ordering (children of
// vertices, then of faces, then of edges, at every level), so data addressed by refined vertex
// index, such as HD morphs, lines up. test/subdiv checks it against OpenSubdiv's own output.
//
// The refinement is kept as one sparse stencil per level (child vertex = weighted sum of parent
// vertices). Subdivision is linear, so the same stencils refine positions, morph deltas and skin
// weights alike.

export type BoundaryInterpolation = 'edges' | 'edges-and-corners'

export interface CageMesh {
  vertexCount: number
  /** Start of each face's corners in `faceVerts`, plus the end. */
  faceStart: Int32Array
  faceVerts: Int32Array
  /** UV value index per face corner, laid out as `faceVerts`; with `values`, optional. */
  faceValues?: Int32Array
  /** Two floats per UV value. */
  values?: Float32Array
}

/** One level's refinement: child vertex `r` is the sum over k in [rowStart[r], rowStart[r + 1]) of weight[k] * parent[col[k]]. */
export interface Stencils {
  rowStart: Int32Array
  col: Int32Array
  weight: Float32Array
  parentCount: number
  /** Parent vertex -> the child rows that read it, built on first sparse use. */
  transpose?: { start: Int32Array; row: Int32Array }
}

export interface Refinement {
  levels: Stencils[]
  vertexCount: number
  /** The finest level's faces: quads, four vertices each. */
  quads: Int32Array
  /** The cage face each quad came from. */
  quadParent: Int32Array
  /** UV value per quad corner, and the values (two floats each); empty without UVs. */
  quadValues: Int32Array
  values: Float32Array
}

// ------------------------------------------------------------------------------------------------
// topology of one level

interface Level {
  nv: number
  nf: number
  ne: number
  faceStart: Int32Array
  faceVerts: Int32Array
  faceEdges: Int32Array
  edgeVerts: Int32Array
  edgeFaceStart: Int32Array
  edgeFaces: Int32Array
  vertFaceStart: Int32Array
  vertFaces: Int32Array
  vertFaceCorner: Int32Array
  vertEdgeStart: Int32Array
  vertEdges: Int32Array
  /** Infinitely sharp: boundary or non-manifold edges. */
  edgeSharp: Uint8Array
  edgeNonManifold: Uint8Array
  /** Infinitely sharp vertices: sharpened corners and non-manifold vertices. */
  vertSharp: Uint8Array
  vertNonManifold: Uint8Array
  faceValues: Int32Array | null
  values: Float32Array | null
}

/** Prefix sums of per-key counts (in `start[k + 1]`), in place; returns a copy of the starts to fill from. */
function starts(start: Int32Array): Int32Array {
  for (let i = 1; i < start.length; i++) start[i] += start[i - 1]
  return start.slice(0, start.length - 1)
}

/**
 * Fills the derived relations (edge-faces, vertex-faces, vertex-edges) from faces, face-edges and
 * edge-vertices. Each list is in the order its items are met: faces in order, corners in order.
 */
function relate(l: Omit<Level, 'edgeFaceStart' | 'edgeFaces' | 'vertFaceStart' | 'vertFaces' | 'vertFaceCorner' | 'vertEdgeStart' | 'vertEdges'>): Level {
  const corners = l.faceVerts.length
  const { nf, nv, ne, faceStart, faceVerts, faceEdges, edgeVerts } = l
  const edgeFaceStart = new Int32Array(ne + 1)
  const vertFaceStart = new Int32Array(nv + 1)
  const vertEdgeStart = new Int32Array(nv + 1)
  for (let c = 0; c < corners; c++) {
    edgeFaceStart[faceEdges[c] + 1]++
    vertFaceStart[faceVerts[c] + 1]++
  }
  for (let i = 0; i < ne * 2; i++) vertEdgeStart[edgeVerts[i] + 1]++
  const ef = starts(edgeFaceStart), vf = starts(vertFaceStart), ve = starts(vertEdgeStart)
  const edgeFaces = new Int32Array(corners)
  const vertFaces = new Int32Array(corners)
  const vertFaceCorner = new Int32Array(corners)
  for (let f = 0; f < nf; f++)
    for (let c = faceStart[f]; c < faceStart[f + 1]; c++) {
      edgeFaces[ef[faceEdges[c]]++] = f
      const at = vf[faceVerts[c]]++
      vertFaces[at] = f
      vertFaceCorner[at] = c - faceStart[f]
    }
  const vertEdges = new Int32Array(ne * 2)
  for (let e = 0; e < ne; e++) {
    vertEdges[ve[edgeVerts[2 * e]]++] = e
    vertEdges[ve[edgeVerts[2 * e + 1]]++] = e
  }
  return { ...l, edgeFaceStart, edgeFaces, vertFaceStart, vertFaces, vertFaceCorner, vertEdgeStart, vertEdges }
}

/** The faces around a manifold vertex in order, each with its corner; null when they don't form one fan. */
function ringOf(l: Level, v: number): { faces: number[]; corners: number[]; boundary: boolean } | null {
  const s = l.vertFaceStart[v], n = l.vertFaceStart[v + 1] - s
  if (!n) return null
  const nextEdge = (k: number) => {
    const f = l.vertFaces[s + k], fs = l.faceStart[f]
    return l.faceEdges[fs + l.vertFaceCorner[s + k]]
  }
  const prevEdge = (k: number) => {
    const f = l.vertFaces[s + k], fs = l.faceStart[f], size = l.faceStart[f + 1] - fs
    const c = l.vertFaceCorner[s + k]
    return l.faceEdges[fs + (c ? c - 1 : size - 1)]
  }
  const faceCount = (e: number) => l.edgeFaceStart[e + 1] - l.edgeFaceStart[e]
  // a boundary vertex starts at the face whose leading edge (to its next corner) is a boundary
  let start = 0
  let boundary = false
  for (let k = 0; k < n; k++) {
    if (faceCount(nextEdge(k)) === 1) {
      if (boundary) return null
      boundary = true
      start = k
    }
  }
  const faces: number[] = [], corners: number[] = []
  const seen = new Uint8Array(n)
  let k = start
  for (;;) {
    if (seen[k]) return null
    seen[k] = 1
    faces.push(l.vertFaces[s + k])
    corners.push(l.vertFaceCorner[s + k])
    const e = prevEdge(k)
    if (faceCount(e) === 1) break
    if (faceCount(e) !== 2) return null
    // the other face across e, entered through its leading edge
    let next = -1
    for (let j = 0; j < n; j++) if (j !== k && nextEdge(j) === e) next = j
    if (next < 0) return null
    if (next === start) break
    k = next
  }
  return faces.length === n ? { faces, corners, boundary } : null
}

/** The cage as OpenSubdiv's base level: edges in order of first use, non-manifold features sharpened. */
function baseLevel(m: CageMesh, boundaryMode: BoundaryInterpolation): Level {
  const nf = m.faceStart.length - 1
  const nv = m.vertexCount
  const faceEdges = new Int32Array(m.faceVerts.length)
  const edgeVerts: number[] = []
  const edgeNm: number[] = []
  // per edge, how many faces use it and the last one: all the build needs to know of its faces
  const edgeFaceCount: number[] = []
  const edgeLastFace: number[] = []
  const firstEdge = new Map<number, number>()
  for (let f = 0; f < nf; f++) {
    const fs = m.faceStart[f], size = m.faceStart[f + 1] - fs
    for (let i = 0; i < size; i++) {
      const v0 = m.faceVerts[fs + i], v1 = m.faceVerts[fs + ((i + 1) % size)]
      const key = Math.min(v0, v1) * nv + Math.max(v0, v1)
      let e = v0 !== v1 ? (firstEdge.get(key) ?? -1) : -1
      let newIsNm = v0 === v1
      if (e >= 0) {
        if (edgeLastFace[e] === f) {
          edgeNm[e] = 1
          newIsNm = true
          e = -1
        } else if (edgeFaceCount[e] > 1 || v0 === edgeVerts[2 * e]) edgeNm[e] = 1
      }
      if (e < 0) {
        e = edgeFaceCount.length
        edgeVerts.push(v0, v1)
        edgeNm.push(newIsNm ? 1 : 0)
        edgeFaceCount.push(0)
        edgeLastFace.push(-1)
        if (v0 !== v1 && !firstEdge.has(key)) firstEdge.set(key, e)
      }
      edgeFaceCount[e]++
      edgeLastFace[e] = f
      faceEdges[fs + i] = e
    }
  }
  const ne = edgeFaceCount.length
  const l = relate({
    nv,
    nf,
    ne,
    faceStart: m.faceStart,
    faceVerts: m.faceVerts,
    faceEdges,
    edgeVerts: Int32Array.from(edgeVerts),
    edgeSharp: new Uint8Array(ne),
    edgeNonManifold: Uint8Array.from(edgeNm),
    vertSharp: new Uint8Array(nv),
    vertNonManifold: new Uint8Array(nv),
    faceValues: m.faceValues ?? null,
    values: m.values ?? null,
  })
  for (let e = 0; e < ne; e++) {
    if (l.edgeNonManifold[e]) l.vertNonManifold[l.edgeVerts[2 * e]] = l.vertNonManifold[l.edgeVerts[2 * e + 1]] = 1
    if (l.edgeFaceStart[e + 1] - l.edgeFaceStart[e] < 2 || l.edgeNonManifold[e]) l.edgeSharp[e] = 1
  }
  for (let v = 0; v < nv; v++) {
    const faces = l.vertFaceStart[v + 1] - l.vertFaceStart[v]
    const edges = l.vertEdgeStart[v + 1] - l.vertEdgeStart[v]
    if (!l.vertNonManifold[v] && faces && !ringOf(l, v)) l.vertNonManifold[v] = 1
    const corner = faces === 1 && edges === 2
    if ((corner && boundaryMode === 'edges-and-corners') || l.vertNonManifold[v]) l.vertSharp[v] = 1
  }
  return l
}

// ------------------------------------------------------------------------------------------------
// rules

/**
 * Accumulates one stencil row, merging repeated columns: a parent's slot is looked up, not
 * searched for. Columns keep the order they were first added in, and weights sum in doubles.
 */
class Row {
  cols: Int32Array
  weights = new Float64Array(64)
  n = 0
  /** Per parent vertex: its place in the row, valid while `stamp` holds this row's number. */
  private slot: Int32Array
  private stamp: Int32Array
  private id = 1

  constructor(parents: number) {
    this.cols = new Int32Array(64)
    this.slot = new Int32Array(parents)
    this.stamp = new Int32Array(parents)
  }

  add(col: number, w: number) {
    if (this.stamp[col] === this.id) {
      this.weights[this.slot[col]] += w
      return
    }
    if (this.n === this.cols.length) {
      const c = new Int32Array(this.n * 2), x = new Float64Array(this.n * 2)
      c.set(this.cols)
      x.set(this.weights)
      this.cols = c
      this.weights = x
    }
    this.stamp[col] = this.id
    this.slot[col] = this.n
    this.cols[this.n] = col
    this.weights[this.n++] = w
  }

  clear() {
    this.n = 0
    this.id++
  }
}

function addFaceCenter(l: Level, f: number, w: number, row: Row) {
  const fs = l.faceStart[f], size = l.faceStart[f + 1] - fs
  for (let c = fs; c < fs + size; c++) row.add(l.faceVerts[c], w / size)
}

function vertexRow(l: Level, v: number, row: Row) {
  if (l.vertSharp[v]) return row.add(v, 1)
  let sharp = 0, a = -1, b = -1
  for (let k = l.vertEdgeStart[v]; k < l.vertEdgeStart[v + 1]; k++) {
    const e = l.vertEdges[k]
    if (!l.edgeSharp[e]) continue
    const other = l.edgeVerts[2 * e] === v ? l.edgeVerts[2 * e + 1] : l.edgeVerts[2 * e]
    if (sharp === 0) a = other
    else b = other
    sharp++
  }
  if (sharp > 2) return row.add(v, 1)
  if (sharp === 2) {
    row.add(v, 0.75)
    row.add(a, 0.125)
    row.add(b, 0.125)
    return
  }
  const n = l.vertFaceStart[v + 1] - l.vertFaceStart[v]
  const w = 1 / (n * n)
  for (let k = l.vertEdgeStart[v]; k < l.vertEdgeStart[v + 1]; k++) {
    const e = l.vertEdges[k]
    row.add(l.edgeVerts[2 * e] === v ? l.edgeVerts[2 * e + 1] : l.edgeVerts[2 * e], w)
  }
  for (let k = l.vertFaceStart[v]; k < l.vertFaceStart[v + 1]; k++) addFaceCenter(l, l.vertFaces[k], w, row)
  row.add(v, (n - 2) / n)
}

function edgeRow(l: Level, e: number, row: Row) {
  const a = l.edgeVerts[2 * e], b = l.edgeVerts[2 * e + 1]
  if (l.edgeSharp[e]) {
    row.add(a, 0.5)
    row.add(b, 0.5)
    return
  }
  row.add(a, 0.25)
  row.add(b, 0.25)
  for (let k = l.edgeFaceStart[e]; k < l.edgeFaceStart[e + 1]; k++) addFaceCenter(l, l.edgeFaces[k], 0.25, row)
}

// ------------------------------------------------------------------------------------------------
// one refinement step

function refineLevel(p: Level): { child: Level; stencils: Stencils } {
  const { nv, nf, ne } = p
  const corners = p.faceVerts.length
  const vChild = (v: number) => v
  const fChild = (f: number) => nv + f
  const eChild = (e: number) => nv + nf + e
  const cnv = nv + nf + ne

  // stencils, rows in child vertex order, in typed arrays grown as needed (millions of entries at level 2)
  const rowStart = new Int32Array(cnv + 1)
  let cols = new Int32Array(cnv * 8)
  let weights = new Float32Array(cnv * 8)
  let used = 0
  const row = new Row(nv)
  const emit = (r: number) => {
    const n = row.n
    if (used + n > cols.length) {
      const grow = (cols.length + n) * 2
      const c2 = new Int32Array(grow), w2 = new Float32Array(grow)
      c2.set(cols)
      w2.set(weights)
      cols = c2
      weights = w2
    }
    for (let i = 0; i < n; i++) {
      cols[used] = row.cols[i]
      weights[used++] = row.weights[i]
    }
    rowStart[r + 1] = used
    row.clear()
  }
  for (let v = 0; v < nv; v++) {
    vertexRow(p, v, row)
    emit(vChild(v))
  }
  for (let f = 0; f < nf; f++) {
    addFaceCenter(p, f, 1, row)
    emit(fChild(f))
  }
  for (let e = 0; e < ne; e++) {
    edgeRow(p, e, row)
    emit(eChild(e))
  }

  // child edges: one per parent face corner (face centre to edge midpoint), then two per parent edge
  const cne = corners + 2 * ne
  const edgeVerts = new Int32Array(cne * 2)
  const edgeSharp = new Uint8Array(cne)
  const edgeNm = new Uint8Array(cne)
  const faceChildEdge = (f: number, j: number) => p.faceStart[f] + j
  const edgeChildEdge = (e: number, j: number) => corners + 2 * e + j
  for (let f = 0; f < nf; f++) {
    for (let c = p.faceStart[f], j = 0; c < p.faceStart[f + 1]; c++, j++) {
      const ce = faceChildEdge(f, j)
      edgeVerts[2 * ce] = fChild(f)
      edgeVerts[2 * ce + 1] = eChild(p.faceEdges[c])
    }
  }
  for (let e = 0; e < ne; e++) {
    for (let j = 0; j < 2; j++) {
      const ce = edgeChildEdge(e, j)
      edgeVerts[2 * ce] = eChild(e)
      edgeVerts[2 * ce + 1] = vChild(p.edgeVerts[2 * e + j])
      edgeSharp[ce] = p.edgeSharp[e]
      edgeNm[ce] = p.edgeNonManifold[e]
    }
  }

  // child faces: one quad per parent face corner, oriented as OpenSubdiv orients them
  const cnf = corners
  const faceStart = new Int32Array(cnf + 1)
  for (let i = 0; i <= cnf; i++) faceStart[i] = i * 4
  const faceVerts = new Int32Array(cnf * 4)
  const faceEdges = new Int32Array(cnf * 4)
  for (let f = 0; f < nf; f++) {
    const fs = p.faceStart[f], size = p.faceStart[f + 1] - fs
    for (let j = 0; j < size; j++) {
      const cf = fs + j
      const jPrev = j ? j - 1 : size - 1
      const corner = p.faceVerts[fs + j]
      const ePrev = p.faceEdges[fs + jPrev], eNext = p.faceEdges[fs + j]
      const p0 = p.edgeVerts[2 * ePrev], p1 = p.edgeVerts[2 * ePrev + 1]
      const n0 = p.edgeVerts[2 * eNext], n1 = p.edgeVerts[2 * eNext + 1]
      const cornerInPrev = p0 !== p1 ? (p0 !== corner ? 1 : 0) : 1
      const cornerInNext = n0 !== n1 ? (n0 !== corner ? 1 : 0) : 0
      // a quad's children are rotated so child j starts at corner j; other faces' all start at their corner
      const rot = size === 4 ? j : 0
      const o0 = cf * 4 + (rot & 3), o1 = cf * 4 + ((rot + 1) & 3), o2 = cf * 4 + ((rot + 2) & 3), o3 = cf * 4 + ((rot + 3) & 3)
      faceVerts[o0] = vChild(corner)
      faceVerts[o1] = eChild(eNext)
      faceVerts[o2] = fChild(f)
      faceVerts[o3] = eChild(ePrev)
      faceEdges[o0] = edgeChildEdge(eNext, cornerInNext)
      faceEdges[o1] = faceChildEdge(f, j)
      faceEdges[o2] = faceChildEdge(f, jPrev)
      faceEdges[o3] = edgeChildEdge(ePrev, cornerInPrev)
    }
  }

  const vertSharp = new Uint8Array(cnv)
  const vertNm = new Uint8Array(cnv)
  vertSharp.set(p.vertSharp)
  vertNm.set(p.vertNonManifold)
  for (let e = 0; e < ne; e++) vertNm[eChild(e)] = p.edgeNonManifold[e]

  const child = relate({
    nv: cnv,
    nf: cnf,
    ne: cne,
    faceStart,
    faceVerts,
    faceEdges,
    edgeVerts,
    edgeSharp,
    edgeNonManifold: edgeNm,
    vertSharp,
    vertNonManifold: vertNm,
    faceValues: null,
    values: null,
  })
  if (p.faceValues && p.values) refineValues(p, child)
  return { child, stencils: { rowStart, col: cols.slice(0, used), weight: weights.slice(0, used), parentCount: nv } }
}

// ------------------------------------------------------------------------------------------------
// face-varying values (UVs)

/**
 * Refines the parent's UVs onto the child, as OpenSubdiv does with FVAR_LINEAR_CORNERS_ONLY. Where
 * the UVs are continuous they follow the vertex rules. Along a UV seam each side refines as a
 * crease of its own, and a UV corner (a value on one face only) stays put.
 */
function refineValues(p: Level, c: Level) {
  const fv = p.faceValues!, pv = p.values!
  const { nv, nf, ne } = p

  // the value at each end of an edge, as one of its faces has them; an edge whose faces disagree is a seam
  const ends = new Int32Array(2)
  const edgeEndValues = (e: number, k: number) => {
    const f = p.edgeFaces[k], fs = p.faceStart[f], size = p.faceStart[f + 1] - fs
    let j = 0
    while (j < size && p.faceEdges[fs + j] !== e) j++
    const a = fv[fs + j], b = fv[fs + ((j + 1) % size)]
    const forward = p.faceVerts[fs + j] === p.edgeVerts[2 * e]
    ends[0] = forward ? a : b
    ends[1] = forward ? b : a
  }
  const seam = new Uint8Array(ne)
  const mismatch = new Uint8Array(nv)
  for (let e = 0; e < ne; e++) {
    const s = p.edgeFaceStart[e], n = p.edgeFaceStart[e + 1] - s
    if (n < 2) continue
    edgeEndValues(e, s)
    const a0 = ends[0], b0 = ends[1]
    for (let k = s + 1; k < s + n; k++) {
      edgeEndValues(e, k)
      if (ends[0] !== a0 || ends[1] !== b0) seam[e] = 1
    }
    if (seam[e]) mismatch[p.edgeVerts[2 * e]] = mismatch[p.edgeVerts[2 * e + 1]] = 1
  }
  // with smooth geometric corners, OpenSubdiv sharpens a UV corner of a one-face boundary vertex
  for (let v = 0; v < nv; v++) {
    const faces = p.vertFaceStart[v + 1] - p.vertFaceStart[v]
    const edges = p.vertEdgeStart[v + 1] - p.vertEdgeStart[v]
    if (!mismatch[v] && faces === 1 && edges > faces && !p.vertSharp[v]) mismatch[v] = 1
  }

  // the child values, two each, grown as needed
  let out = new Float64Array(Math.max(64, (nv + nf + ne) * 2))
  let count = 0
  const push = (u: number, v: number) => {
    if (count * 2 + 2 > out.length) {
      const grown = new Float64Array(out.length * 2)
      grown.set(out)
      out = grown
    }
    out[count * 2] = u
    out[count * 2 + 1] = v
    return count++
  }
  // every face's centre in UV space
  const centers = new Float32Array(nf * 2)
  for (let f = 0; f < nf; f++) {
    const fs = p.faceStart[f], size = p.faceStart[f + 1] - fs
    let u = 0, w = 0
    for (let c2 = fs; c2 < fs + size; c2++) {
      u += pv[2 * fv[c2]]
      w += pv[2 * fv[c2] + 1]
    }
    centers[2 * f] = u / size
    centers[2 * f + 1] = w / size
  }

  // children of vertices: one value per parent value at the vertex; most vertices have one
  const vertSingle = new Int32Array(nv).fill(-1)
  const vertValue = new Map<number, number>() // (seam vertex, parent value) -> child value
  const keyOf = (v: number, value: number) => v * 4294967296 + value
  // the value at the far end of an edge from v, along the edge
  const farValue = (v: number, e: number) => {
    edgeEndValues(e, p.edgeFaceStart[e])
    return p.edgeVerts[2 * e] === v ? ends[1] : ends[0]
  }
  for (let v = 0; v < nv; v++) {
    const s = p.vertFaceStart[v], n = p.vertFaceStart[v + 1] - s
    if (!n) continue
    if (!mismatch[v]) {
      const value = fv[p.faceStart[p.vertFaces[s]] + p.vertFaceCorner[s]]
      // the vertex's own rule on the UVs: a corner stays, a crease follows its two sharp edges
      let sharpEdges = 0
      for (let k = p.vertEdgeStart[v]; k < p.vertEdgeStart[v + 1]; k++) if (p.edgeSharp[p.vertEdges[k]]) sharpEdges++
      let u = 0, w = 0
      if (p.vertSharp[v] || sharpEdges > 2) {
        u += pv[2 * value]
        w += pv[2 * value + 1]
      } else if (sharpEdges === 2) {
        for (let k = p.vertEdgeStart[v]; k < p.vertEdgeStart[v + 1]; k++) {
          if (!p.edgeSharp[p.vertEdges[k]]) continue
          const x = farValue(v, p.vertEdges[k])
          u += pv[2 * x] * 0.125
          w += pv[2 * x + 1] * 0.125
        }
        u += pv[2 * value] * 0.75
        w += pv[2 * value + 1] * 0.75
      } else {
        const k2 = 1 / (n * n)
        for (let k = s; k < s + n; k++) {
          u += centers[2 * p.vertFaces[k]] * k2
          w += centers[2 * p.vertFaces[k] + 1] * k2
        }
        for (let k = p.vertEdgeStart[v]; k < p.vertEdgeStart[v + 1]; k++) {
          const x = farValue(v, p.vertEdges[k])
          u += pv[2 * x] * k2
          w += pv[2 * x + 1] * k2
        }
        u += pv[2 * value] * ((n - 2) / n)
        w += pv[2 * value + 1] * ((n - 2) / n)
      }
      vertSingle[v] = push(u, w)
      continue
    }
    for (const [value, uv] of seamVertexValues(p, v, seam)) vertValue.set(keyOf(v, value), push(uv[0], uv[1]))
  }
  // children of faces
  const faceValue = new Int32Array(nf)
  for (let f = 0; f < nf; f++) faceValue[f] = push(centers[2 * f], centers[2 * f + 1])
  // children of edges: one value, or one per side of a seam
  const edgeValue = new Map<number, number>() // (edge, face) -> child value, for seams
  const edgeSingle = new Int32Array(ne).fill(-1)
  for (let e = 0; e < ne; e++) {
    const s = p.edgeFaceStart[e], n = p.edgeFaceStart[e + 1] - s
    if (!n) continue
    if (seam[e]) {
      for (let k = s; k < s + n; k++) {
        edgeEndValues(e, k)
        const a = ends[0], b = ends[1]
        edgeValue.set(keyOf(e, p.edgeFaces[k]), push((pv[2 * a] + pv[2 * b]) / 2, (pv[2 * a + 1] + pv[2 * b + 1]) / 2))
      }
      continue
    }
    edgeEndValues(e, s)
    const a = ends[0], b = ends[1]
    let u = 0, w = 0
    if (p.edgeSharp[e]) {
      u = (pv[2 * a] + pv[2 * b]) / 2
      w = (pv[2 * a + 1] + pv[2 * b + 1]) / 2
    } else {
      u = (pv[2 * a] + pv[2 * b]) / 4
      w = (pv[2 * a + 1] + pv[2 * b + 1]) / 4
      for (let k = s; k < s + n; k++) {
        const fv2 = faceValue[p.edgeFaces[k]]
        u += out[2 * fv2] / 4
        w += out[2 * fv2 + 1] / 4
      }
    }
    edgeSingle[e] = push(u, w)
  }

  // the child faces' corners
  const cfv = new Int32Array(c.faceVerts.length)
  const valueOfEdge = (e: number, f: number) => (seam[e] ? edgeValue.get(keyOf(e, f))! : edgeSingle[e])
  for (let f = 0; f < nf; f++) {
    const fs = p.faceStart[f], size = p.faceStart[f + 1] - fs
    for (let j = 0; j < size; j++) {
      const cf = fs + j
      const jPrev = j ? j - 1 : size - 1
      const corner = p.faceVerts[fs + j]
      const rot = size === 4 ? j : 0
      cfv[cf * 4 + (rot & 3)] = vertSingle[corner] >= 0 ? vertSingle[corner] : vertValue.get(keyOf(corner, fv[fs + j]))!
      cfv[cf * 4 + ((rot + 1) & 3)] = valueOfEdge(p.faceEdges[fs + j], f)
      cfv[cf * 4 + ((rot + 2) & 3)] = faceValue[f]
      cfv[cf * 4 + ((rot + 3) & 3)] = valueOfEdge(p.faceEdges[fs + jPrev], f)
    }
  }
  c.faceValues = cfv
  c.values = Float32Array.from(out.subarray(0, count * 2))
}

/**
 * The child values of a vertex on a UV seam, per parent value. Each value's faces form a span
 * around the vertex: one face is a UV corner and stays put, a span split again by a seam or a sharp
 * edge is sharp too, and any other span refines as a crease between the values at its two ends.
 */
function seamVertexValues(p: Level, v: number, seam: Uint8Array): Map<number, [number, number]> {
  const fv = p.faceValues!, pv = p.values!
  const out = new Map<number, [number, number]>()
  const s = p.vertFaceStart[v], n = p.vertFaceStart[v + 1] - s
  const valueIn = (f: number, corner: number) => fv[p.faceStart[f] + corner]
  const keep = (value: number) => out.set(value, [pv[2 * value], pv[2 * value + 1]])
  const ring = p.vertNonManifold[v] ? null : ringOf(p, v)
  if (!ring || p.vertSharp[v]) {
    for (let k = s; k < s + n; k++) if (!out.has(valueIn(p.vertFaces[k], p.vertFaceCorner[k]))) keep(valueIn(p.vertFaces[k], p.vertFaceCorner[k]))
    return out
  }
  const { faces, corners, boundary } = ring
  const m = faces.length
  const value = (i: number) => valueIn(faces[i], corners[i])
  const size = (f: number) => p.faceStart[f + 1] - p.faceStart[f]
  const leading = (i: number) => p.faceEdges[p.faceStart[faces[i]] + corners[i]]
  const trailing = (i: number) => p.faceEdges[p.faceStart[faces[i]] + (corners[i] ? corners[i] - 1 : size(faces[i]) - 1)]
  const nextValue = (i: number) => valueIn(faces[i], (corners[i] + 1) % size(faces[i]))
  const prevValue = (i: number) => valueIn(faces[i], corners[i] ? corners[i] - 1 : size(faces[i]) - 1)
  const crease = (val: number, first: number, last: number) => {
    const a = nextValue(first), b = prevValue(last)
    out.set(val, [0.75 * pv[2 * val] + 0.125 * (pv[2 * a] + pv[2 * b]), 0.75 * pv[2 * val + 1] + 0.125 * (pv[2 * a + 1] + pv[2 * b + 1])])
  }

  // every face has the same value: a seam ends here (or a one-face corner); the span runs from a seam edge round to it
  let single = true
  for (let i = 1; i < m; i++) if (value(i) !== value(0)) single = false
  if (single && !boundary) {
    let start = -1, discts = false, sharp = 0
    for (let i = 0; i < m; i++) {
      const e = leading(i)
      if (seam[e]) {
        if (start >= 0) discts = true
        else start = i
      } else if (p.edgeSharp[e]) sharp++
    }
    if (discts || sharp || start < 0 || m === 1) keep(value(0))
    else crease(value(0), start, (start + m - 1) % m)
    return out
  }

  // runs of equal values around the ring (cyclic for an interior vertex), split where the value changes
  let rot = 0
  if (!boundary) while (rot < m && value(rot) === value((rot + m - 1) % m)) rot++
  const runs = new Map<number, { first: number; last: number; size: number; count: number; inner: number }>()
  let i = 0
  while (i < m) {
    const first = (rot + i) % m
    const val = value(first)
    let last = first, len = 1, inner = 0
    while (i + len < m && value((rot + i + len) % m) === val) {
      // the edge between two faces of the span: a seam or a sharp edge inside it makes it sharp
      const e = trailing(last)
      if (seam[e] || p.edgeSharp[e]) inner++
      last = (rot + i + len) % m
      len++
    }
    const r = runs.get(val)
    if (r) {
      r.count++
      r.size += len
    } else runs.set(val, { first, last, size: len, count: 1, inner })
    i += len
  }
  for (const [val, r] of runs) {
    if (r.count > 1 || r.inner || r.size === 1) keep(val)
    else crease(val, r.first, r.last)
  }
  return out
}

// ------------------------------------------------------------------------------------------------
// public

/** Refines `cage` `levels` times. */
export function refine(cage: CageMesh, levels: number, boundary: BoundaryInterpolation = 'edges'): Refinement {
  let l = baseLevel(cage, boundary)
  const stencils: Stencils[] = []
  let parent = new Int32Array(l.nf)
  for (let f = 0; f < l.nf; f++) parent[f] = f
  for (let k = 0; k < levels; k++) {
    const r = refineLevel(l)
    stencils.push(r.stencils)
    // child face (parent face, corner j) is numbered by the parent's face-corner position
    const next = new Int32Array(r.child.nf)
    for (let f = 0; f < l.nf; f++) for (let c = l.faceStart[f]; c < l.faceStart[f + 1]; c++) next[c] = parent[f]
    parent = next
    l = r.child
  }
  return {
    levels: stencils,
    vertexCount: l.nv,
    quads: levels ? l.faceVerts : new Int32Array(0),
    quadParent: parent,
    quadValues: l.faceValues && levels ? l.faceValues : new Int32Array(0),
    values: l.values && levels ? l.values : new Float32Array(0),
  }
}

/** Refines per-vertex data (`width` floats per cage vertex) to the finest level. */
export function refineDense(r: Refinement, data: Float32Array, width: number): Float32Array {
  let src = data
  for (const s of r.levels) {
    const n = s.rowStart.length - 1
    const dst = new Float32Array(n * width)
    for (let row = 0; row < n; row++) {
      for (let k = s.rowStart[row]; k < s.rowStart[row + 1]; k++) {
        const w = s.weight[k], c = s.col[k] * width
        for (let x = 0; x < width; x++) dst[row * width + x] += src[c + x] * w
      }
    }
    src = dst
  }
  return src
}

function transposeOf(s: Stencils): NonNullable<Stencils['transpose']> {
  if (s.transpose) return s.transpose
  const start = new Int32Array(s.parentCount + 1)
  for (let k = 0; k < s.col.length; k++) start[s.col[k] + 1]++
  for (let i = 0; i < s.parentCount; i++) start[i + 1] += start[i]
  const fill = start.slice(0, s.parentCount)
  const row = new Int32Array(s.col.length)
  const n = s.rowStart.length - 1
  for (let r = 0; r < n; r++) for (let k = s.rowStart[r]; k < s.rowStart[r + 1]; k++) row[fill[s.col[k]]++] = r
  return (s.transpose = { start, row })
}

/**
 * Refines sparse per-vertex data (`width` floats per listed cage vertex), such as a morph's deltas.
 * Only the refined vertices that read a listed vertex are computed; the result lists those.
 */
export function refineSparse(r: Refinement, indices: ArrayLike<number>, data: Float32Array, width: number): { indices: Uint32Array; data: Float32Array } {
  let idx: ArrayLike<number> = indices
  let vals = data
  for (const s of r.levels) {
    const t = transposeOf(s)
    // scratch kept with the level and cleared after use: morphs refine one after another, hundreds at a load
    const sc = scratchOf(s, width)
    const { parent, has, touched, found } = sc
    for (let i = 0; i < idx.length; i++) {
      has[idx[i]] = 1
      for (let x = 0; x < width; x++) parent[idx[i] * width + x] = vals[i * width + x]
    }
    // the child rows that read a listed vertex, in order
    let m = 0
    for (let i = 0; i < idx.length; i++) {
      for (let k = t.start[idx[i]]; k < t.start[idx[i] + 1]; k++) {
        const row = t.row[k]
        if (!touched[row]) {
          touched[row] = 1
          found[m++] = row
        }
      }
    }
    let rows: Int32Array
    if (m > touched.length / 16) {
      // many: read them off the flags, in order, instead of sorting
      rows = new Int32Array(m)
      for (let r = 0, j = 0; j < m; r++) if (touched[r]) rows[j++] = r
    } else rows = found.slice(0, m).sort()
    const out = new Float32Array(rows.length * width)
    for (let i = 0; i < rows.length; i++) {
      const row = rows[i]
      touched[row] = 0
      for (let k = s.rowStart[row]; k < s.rowStart[row + 1]; k++) {
        const c = s.col[k]
        if (!has[c]) continue
        const w = s.weight[k]
        for (let x = 0; x < width; x++) out[i * width + x] += parent[c * width + x] * w
      }
    }
    for (let i = 0; i < idx.length; i++) {
      has[idx[i]] = 0
      for (let x = 0; x < width; x++) parent[idx[i] * width + x] = 0
    }
    idx = rows
    vals = out
  }
  return { indices: Uint32Array.from(idx), data: vals }
}

const scratch = new WeakMap<Stencils, { width: number; parent: Float32Array; has: Uint8Array; touched: Uint8Array; found: Int32Array }>()
function scratchOf(s: Stencils, width: number) {
  let sc = scratch.get(s)
  if (!sc || sc.width !== width) {
    const rows = s.rowStart.length - 1
    sc = { width, parent: new Float32Array(s.parentCount * width), has: new Uint8Array(s.parentCount), touched: new Uint8Array(rows), found: new Int32Array(rows) }
    scratch.set(s, sc)
  }
  return sc
}
