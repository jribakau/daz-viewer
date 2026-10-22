// Bind-space drape from a simulated mesh-local position.
//
// Linear blend skinning is (Σ wᵢ Mᵢ) p, and the 3×3 of that blend includes scale: it shrinks at
// a joint. The drape offset is that 3×3 inverted, using the same four weights the GPU skin uses.
// A near-singular blend (a collapsed joint) leaves the vertex undraped. The result is exact at
// cage vertices; subdivided vertices are the stencil of those deltas, then skinned with their own
// weights.

/** Column-major 3×3. Returns null when the matrix has no usable inverse. */
export function invertBlend(offset: readonly [number, number, number], m: ArrayLike<number>): [number, number, number] | null {
  const c00 = m[0], c10 = m[1], c20 = m[2]
  const c01 = m[3], c11 = m[4], c21 = m[5]
  const c02 = m[6], c12 = m[7], c22 = m[8]
  const det = c00 * (c11 * c22 - c21 * c12) - c01 * (c10 * c22 - c20 * c12) + c02 * (c10 * c21 - c20 * c11)
  if (Math.abs(det) < 1e-6) return null
  const inv = 1 / det
  // inverse is also column-major: columns of the adjugate, transposed by the multiply below
  const i00 = (c11 * c22 - c21 * c12) * inv
  const i10 = (c20 * c12 - c10 * c22) * inv
  const i20 = (c10 * c21 - c20 * c11) * inv
  const i01 = (c21 * c02 - c01 * c22) * inv
  const i11 = (c00 * c22 - c20 * c02) * inv
  const i21 = (c20 * c01 - c00 * c21) * inv
  const i02 = (c01 * c12 - c11 * c02) * inv
  const i12 = (c10 * c02 - c00 * c12) * inv
  const i22 = (c00 * c11 - c10 * c01) * inv
  const [x, y, z] = offset
  return [i00 * x + i01 * y + i02 * z, i10 * x + i11 * y + i12 * z, i20 * x + i21 * y + i22 * z]
}

const tmp = new Float64Array(16)
const blended = new Float64Array(16)

function mul4(a: ArrayLike<number>, ao: number, b: ArrayLike<number>, bo: number, out: Float64Array) {
  for (let c = 0; c < 4; c++)
    for (let r = 0; r < 4; r++)
      out[c * 4 + r] = a[ao + r] * b[bo + c * 4] + a[ao + 4 + r] * b[bo + c * 4 + 1] + a[ao + 8 + r] * b[bo + c * 4 + 2] + a[ao + 12 + r] * b[bo + c * 4 + 3]
}

/** bindInverse * bone * bind, one 4×4 per bone, column-major. */
function skinMatrices(boneMatrices: ArrayLike<number>, bind: ArrayLike<number>, bindInv: ArrayLike<number>): Float64Array {
  const nb = boneMatrices.length / 16
  const S = new Float64Array(nb * 16)
  const bone = new Float64Array(16)
  for (let k = 0; k < nb; k++) {
    for (let i = 0; i < 16; i++) bone[i] = boneMatrices[k * 16 + i]
    mul4(bone, 0, bind, 0, tmp)
    mul4(bindInv, 0, tmp, 0, S.subarray(k * 16, k * 16 + 16))
  }
  return S
}

/**
 * Mesh-local skinned positions, the same blend three's shader uses before the mesh world matrix:
 * bindInverse * (Σ wᵢ boneWorldᵢ * inverseBind) * bind * p. `index` and `weight` are four per vertex.
 */
export function skinLocal(rest: Float32Array, index: ArrayLike<number>, weight: ArrayLike<number>, boneMatrices: ArrayLike<number>, bind: ArrayLike<number>, bindInv: ArrayLike<number>): Float32Array {
  const n = rest.length / 3
  const nb = boneMatrices.length / 16
  const S = skinMatrices(boneMatrices, bind, bindInv)
  const out = new Float32Array(rest.length)
  for (let v = 0; v < n; v++) {
    blended.fill(0)
    let wsum = 0
    for (let j = 0; j < 4; j++) {
      const w = weight[v * 4 + j]
      const k = index[v * 4 + j]
      if (!w || k >= nb) continue
      wsum += w
      const o = k * 16
      for (let c = 0; c < 16; c++) blended[c] += S[o + c] * w
    }
    if (wsum <= 0) {
      out[v * 3] = rest[v * 3]
      out[v * 3 + 1] = rest[v * 3 + 1]
      out[v * 3 + 2] = rest[v * 3 + 2]
      continue
    }
    const x = rest[v * 3], y = rest[v * 3 + 1], z = rest[v * 3 + 2]
    out[v * 3] = blended[0] * x + blended[4] * y + blended[8] * z + blended[12]
    out[v * 3 + 1] = blended[1] * x + blended[5] * y + blended[9] * z + blended[13]
    out[v * 3 + 2] = blended[2] * x + blended[6] * y + blended[10] * z + blended[14]
  }
  return out
}

/**
 * Cage deltas whose skinning approximates `simulated` (mesh-local, same space as `skinLocal`).
 * A vertex whose blended 3×3 is singular keeps a zero delta.
 */
export function drapeDelta(rest: Float32Array, simulated: Float32Array, index: ArrayLike<number>, weight: ArrayLike<number>, boneMatrices: ArrayLike<number>, bind: ArrayLike<number>, bindInv: ArrayLike<number>): Float32Array {
  const n = rest.length / 3
  const nb = boneMatrices.length / 16
  const S = skinMatrices(boneMatrices, bind, bindInv)
  const out = new Float32Array(rest.length)
  const m3 = new Float64Array(9)
  for (let v = 0; v < n; v++) {
    blended.fill(0)
    let wsum = 0
    for (let j = 0; j < 4; j++) {
      const w = weight[v * 4 + j]
      const k = index[v * 4 + j]
      if (!w || k >= nb) continue
      wsum += w
      const o = k * 16
      for (let c = 0; c < 16; c++) blended[c] += S[o + c] * w
    }
    const x = rest[v * 3], y = rest[v * 3 + 1], z = rest[v * 3 + 2]
    let sx: number, sy: number, sz: number
    if (wsum <= 0) {
      sx = x
      sy = y
      sz = z
      m3[0] = m3[4] = m3[8] = 1
    } else {
      sx = blended[0] * x + blended[4] * y + blended[8] * z + blended[12]
      sy = blended[1] * x + blended[5] * y + blended[9] * z + blended[13]
      sz = blended[2] * x + blended[6] * y + blended[10] * z + blended[14]
      // column-major 3×3 of the blended matrix
      m3[0] = blended[0]
      m3[1] = blended[1]
      m3[2] = blended[2]
      m3[3] = blended[4]
      m3[4] = blended[5]
      m3[5] = blended[6]
      m3[6] = blended[8]
      m3[7] = blended[9]
      m3[8] = blended[10]
    }
    const d = invertBlend([simulated[v * 3] - sx, simulated[v * 3 + 1] - sy, simulated[v * 3 + 2] - sz], m3)
    if (!d) continue
    out[v * 3] = d[0]
    out[v * 3 + 1] = d[1]
    out[v * 3 + 2] = d[2]
  }
  return out
}

/** The four strongest influences, renormalised, in the order the GPU skin uses. */
export function top4(start: ArrayLike<number>, bone: ArrayLike<number>, weight: ArrayLike<number>): { index: Uint16Array; weight: Float32Array } {
  const n = start.length - 1
  const index = new Uint16Array(n * 4)
  const out = new Float32Array(n * 4)
  const pick: { b: number; w: number }[] = []
  for (let v = 0; v < n; v++) {
    pick.length = 0
    for (let k = start[v]; k < start[v + 1]; k++) if (weight[k] > 0) pick.push({ b: bone[k], w: weight[k] })
    pick.sort((a, b) => b.w - a.w)
    const m = Math.min(4, pick.length)
    let sum = 0
    for (let k = 0; k < m; k++) sum += pick[k].w
    if (sum <= 0) {
      out[v * 4] = 1
      continue
    }
    for (let k = 0; k < m; k++) {
      index[v * 4 + k] = pick[k].b
      out[v * 4 + k] = pick[k].w / sum
    }
  }
  return { index, weight: out }
}
