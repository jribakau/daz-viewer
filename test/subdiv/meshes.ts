// Test meshes for the subdivision tests: the awkward cases DAZ content has (UV seams, open
// boundaries, triangles and n-gons, poles), small enough to compare vertex by vertex.

export interface TestMesh {
  name: string
  level: number
  boundary: 'edges' | 'edges-and-corners'
  positions: number[][]
  uvs: number[][]
  /** Per face: vertex indices, and UV indices per corner. */
  faces: { v: number[]; uv: number[] }[]
}

/** A cube with its UVs unwrapped as a cross: seams on seven edges. */
function cube(): Omit<TestMesh, 'name' | 'level' | 'boundary'> {
  const positions = [
    [-1, -1, -1], [1, -1, -1], [1, 1, -1], [-1, 1, -1],
    [-1, -1, 1], [1, -1, 1], [1, 1, 1], [-1, 1, 1],
  ]
  // faces, each with its own UV square in a cross layout; shared UV corners where faces meet in the cross
  const quads = [
    [0, 3, 2, 1], [4, 5, 6, 7], [0, 1, 5, 4], [1, 2, 6, 5], [2, 3, 7, 6], [3, 0, 4, 7],
  ]
  const uvs: number[][] = []
  const uvIndex = new Map<string, number>()
  const uvOf = (u: number, v: number) => {
    const k = `${u},${v}`
    if (!uvIndex.has(k)) {
      uvIndex.set(k, uvs.length)
      uvs.push([u / 4, v / 3])
    }
    return uvIndex.get(k)!
  }
  // cross cells: column, row per face
  const cells = [[1, 0], [1, 2], [1, 1], [2, 1], [3, 1], [0, 1]]
  const faces = quads.map((v, i) => {
    const [c, r] = cells[i]
    return { v, uv: [uvOf(c, r), uvOf(c + 1, r), uvOf(c + 1, r + 1), uvOf(c, r + 1)] }
  })
  return { positions, uvs, faces }
}

/** An open grid of n x n quads, bumped, with a UV seam down its middle column of edges. */
function grid(n: number): Omit<TestMesh, 'name' | 'level' | 'boundary'> {
  const positions: number[][] = []
  for (let j = 0; j <= n; j++) for (let i = 0; i <= n; i++) positions.push([i, j, Math.sin(i * 1.3) * Math.cos(j * 0.7)])
  const uvs = positions.map((p) => [p[0] / n, p[1] / n])
  const mid = Math.floor(n / 2)
  // the right half gets its own copies of the seam column's UVs, shifted
  const seamCopy = new Map<number, number>()
  for (let j = 0; j <= n; j++) {
    const v = j * (n + 1) + mid
    seamCopy.set(v, uvs.length)
    uvs.push([uvs[v][0] + 0.05, uvs[v][1]])
  }
  const faces: TestMesh['faces'] = []
  for (let j = 0; j < n; j++) {
    for (let i = 0; i < n; i++) {
      const v = [j * (n + 1) + i, j * (n + 1) + i + 1, (j + 1) * (n + 1) + i + 1, (j + 1) * (n + 1) + i]
      const uv = v.map((x) => (i >= mid && seamCopy.has(x) ? seamCopy.get(x)! : x))
      faces.push({ v, uv })
    }
  }
  return { positions, uvs, faces }
}

/** Triangles, quads and a pentagon around an open boundary, with a one-face corner. */
function mixed(): Omit<TestMesh, 'name' | 'level' | 'boundary'> {
  const positions = [
    [0, 0, 0], [1, 0, 0.2], [2, 0, 0], [0, 1, 0.1], [1, 1, 0.5], [2, 1, 0.1], [0.5, 2, 0], [1.5, 2, 0.3], [2.6, 1.6, 0.2],
  ]
  const uvs = positions.map((p) => [p[0] / 3, p[1] / 2])
  const faces = [
    { v: [0, 1, 4, 3], uv: [0, 1, 4, 3] },
    { v: [1, 2, 5, 4], uv: [1, 2, 5, 4] },
    { v: [3, 4, 6], uv: [3, 4, 6] },
    { v: [4, 5, 8, 7, 6], uv: [4, 5, 8, 7, 6] },
  ]
  return { positions, uvs, faces }
}

/** An open tube with a pole cap at one end (triangles), its UVs wrapped with a seam at u = 0 / 1. */
function tube(segments: number, rings: number): Omit<TestMesh, 'name' | 'level' | 'boundary'> {
  const positions: number[][] = []
  for (let r = 0; r <= rings; r++) for (let s = 0; s < segments; s++) {
    const a = (s / segments) * Math.PI * 2
    positions.push([Math.cos(a) * (1 + 0.2 * r), r, Math.sin(a) * (1 + 0.1 * r)])
  }
  const pole = positions.length
  positions.push([0, -0.5, 0])
  const uvs: number[][] = []
  const uvAt = new Map<string, number>()
  const uv = (s: number, r: number) => {
    const k = `${s},${r}`
    if (!uvAt.has(k)) {
      uvAt.set(k, uvs.length)
      uvs.push([s / segments, (r + 1) / (rings + 1)])
    }
    return uvAt.get(k)!
  }
  const faces: TestMesh['faces'] = []
  const vi = (s: number, r: number) => r * segments + (s % segments)
  for (let r = 0; r < rings; r++) for (let s = 0; s < segments; s++) {
    faces.push({ v: [vi(s, r), vi(s, r + 1), vi(s + 1, r + 1), vi(s + 1, r)], uv: [uv(s, r), uv(s, r + 1), uv(s + 1, r + 1), uv(s + 1, r)] })
  }
  for (let s = 0; s < segments; s++) {
    const p = uvs.length
    uvs.push([(s + 0.5) / segments, 0])
    faces.push({ v: [pole, vi(s, 0), vi(s + 1, 0)], uv: [p, uv(s, 0), uv(s + 1, 0)] })
  }
  return { positions, uvs, faces }
}

/** Two fans sharing one vertex (a bowtie), which OpenSubdiv treats as non-manifold. */
function bowtie(): Omit<TestMesh, 'name' | 'level' | 'boundary'> {
  const positions = [[0, 0, 0], [1, 0, 0], [1, 1, 0], [0, 1, 0], [-1, 0, 0.2], [-1, -1, 0], [0, -1, 0.1]]
  const uvs = positions.map((p) => [(p[0] + 1) / 2, (p[1] + 1) / 2])
  const faces = [
    { v: [0, 1, 2, 3], uv: [0, 1, 2, 3] },
    { v: [0, 4, 5, 6], uv: [0, 4, 5, 6] },
  ]
  return { positions, uvs, faces }
}

/** Three fins on one spine: an edge shared by three faces, which OpenSubdiv treats as non-manifold. */
function fins(): Omit<TestMesh, 'name' | 'level' | 'boundary'> {
  const positions = [[0, 0, 0], [0, 1, 0], [1, 1, 0], [1, 0, 0], [-1, 0, 0.1], [-1, 1, 0], [0.1, 0, 1], [0, 1, 1]]
  const uvs = positions.map((p) => [(p[0] + 1) / 2, (p[1] + p[2]) / 2])
  const faces = [
    { v: [0, 1, 2, 3], uv: [0, 1, 2, 3] },
    { v: [1, 0, 4, 5], uv: [1, 0, 4, 5] },
    // against the first face's direction, like the second: only the count of faces makes the spine non-manifold
    { v: [1, 0, 6, 7], uv: [1, 0, 6, 7] },
  ]
  return { positions, uvs, faces }
}

export const MESHES: TestMesh[] = [
  { name: 'cube', level: 2, boundary: 'edges', ...cube() },
  { name: 'grid with a seam', level: 2, boundary: 'edges', ...grid(4) },
  { name: 'grid, three levels', level: 3, boundary: 'edges', ...grid(3) },
  { name: 'mixed faces', level: 2, boundary: 'edges', ...mixed() },
  { name: 'mixed faces, sharp corners', level: 2, boundary: 'edges-and-corners', ...mixed() },
  { name: 'tube with a pole', level: 2, boundary: 'edges', ...tube(6, 2) },
  { name: 'bowtie', level: 2, boundary: 'edges', ...bowtie() },
  { name: 'fins', level: 2, boundary: 'edges', ...fins() },
]
