// A stand-in for the smoothing and collision modifiers the loader does not read. A garment vertex
// that ends just under the skin is moved out along the skin's normal.

import type { BindSurface, SurfaceBinding } from '../../loaders/dson/bind'
import { laplacian } from './transfer'

function triNormal(p: Float32Array, a: number, b: number, c: number): [number, number, number] {
  const ax = p[b * 3] - p[a * 3], ay = p[b * 3 + 1] - p[a * 3 + 1], az = p[b * 3 + 2] - p[a * 3 + 2]
  const bx = p[c * 3] - p[a * 3], by = p[c * 3 + 1] - p[a * 3 + 1], bz = p[c * 3 + 2] - p[a * 3 + 2]
  const x = ay * bz - az * by, y = az * bx - ax * bz, z = ax * by - ay * bx
  const len = Math.hypot(x, y, z)
  if (len < 1e-8) return [0, 1, 0]
  return [x / len, y / len, z / len]
}

/**
 * Pushes `positions` out of `body` to `margin` centimetres. Only a vertex within `depth` of the
 * skin, and behind the face it is closest to rather than off to one side of its edge, counts as
 * inside: a heel's stem below the sole is outside, though it lies behind the sole's plane.
 * The push of one vertex is capped, so a bad binding cannot throw it across the figure.
 */
export function pushOut(positions: Float32Array, body: BindSurface, binding: SurfaceBinding, margin: number, depth = 3): Float32Array {
  const out = positions.slice()
  const p = body.positions
  const n = positions.length / 3
  const cap = 2
  for (let v = 0; v < n; v++) {
    const k = v * 3
    const w = binding.weights[k] + binding.weights[k + 1] + binding.weights[k + 2]
    if (w <= 0) continue
    const ia = binding.verts[k], ib = binding.verts[k + 1], ic = binding.verts[k + 2]
    const wa = binding.weights[k], wb = binding.weights[k + 1], wc = binding.weights[k + 2]
    const sx = p[ia * 3] * wa + p[ib * 3] * wb + p[ic * 3] * wc
    const sy = p[ia * 3 + 1] * wa + p[ib * 3 + 1] * wb + p[ic * 3 + 1] * wc
    const sz = p[ia * 3 + 2] * wa + p[ib * 3 + 2] * wb + p[ic * 3 + 2] * wc
    const [nx, ny, nz] = triNormal(p, ia, ib, ic)
    const dx = positions[k] - sx, dy = positions[k + 1] - sy, dz = positions[k + 2] - sz
    const signed = dx * nx + dy * ny + dz * nz
    if (signed >= margin) continue
    const dist = Math.hypot(dx, dy, dz)
    if (dist > depth) continue
    // mostly sideways from the closest point: past an edge, not under the face
    if (signed < 0 && -signed < 0.6 * dist) continue
    const push = Math.min(margin - signed, cap)
    out[k] += nx * push
    out[k + 1] += ny * push
    out[k + 2] += nz * push
  }
  return out
}

/** Two Laplacian steps on the correction (`next` − `prev`), leaving the garment's cut in place. */
export function smoothCorrection(prev: Float32Array, next: Float32Array, tris: ArrayLike<number>): Float32Array {
  const corr = new Float32Array(prev.length)
  for (let i = 0; i < corr.length; i++) corr[i] = next[i] - prev[i]
  const smooth = laplacian(corr, tris, prev.length / 3, 2)
  const out = new Float32Array(prev.length)
  for (let i = 0; i < out.length; i++) out[i] = prev[i] + smooth[i]
  return out
}
