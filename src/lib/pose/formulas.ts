// One DSON formula's operations (ERC), run as DAZ Studio does: a stack machine of push / mult /
// add / sub / div and spline_tcb (or spline_linear) over one input. What reads them, and in which
// order, is erc.ts.

export type Op = { op: string; url?: string; val?: unknown }

/** Kochanek–Bartels (TCB) interpolation through knots [x, y, tension, continuity, bias]. */
function splineTcb(x: number, knots: number[][], linear: boolean): number {
  // DSON writes knots in order; only an unordered list pays for a sorted copy
  const k = knots.every((p, i) => i === 0 || knots[i - 1][0] <= p[0]) ? knots : [...knots].sort((a, b) => a[0] - b[0])
  if (!k.length) return 0
  if (x <= k[0][0]) return k[0][1]
  const last = k[k.length - 1]
  if (x >= last[0]) return last[1]
  let i = 0
  while (i < k.length - 2 && x > k[i + 1][0]) i++
  const p1 = k[i]
  const p2 = k[i + 1]
  const u = (x - p1[0]) / (p2[0] - p1[0] || 1)
  if (linear) return p1[1] + (p2[1] - p1[1]) * u
  const p0 = k[i - 1] ?? p1
  const p3 = k[i + 2] ?? p2
  const tangent = (prev: number[], cur: number[], next: number[], out: boolean) => {
    const [t, c, b] = [cur[2] ?? 0, cur[3] ?? 0, cur[4] ?? 0]
    const a = out ? ((1 - t) * (1 + b) * (1 - c)) / 2 : ((1 - t) * (1 + b) * (1 + c)) / 2
    const d = out ? ((1 - t) * (1 - b) * (1 + c)) / 2 : ((1 - t) * (1 - b) * (1 - c)) / 2
    return a * (cur[1] - prev[1]) + d * (next[1] - cur[1])
  }
  const m1 = tangent(p0, p1, p2, true)
  const m2 = tangent(p1, p2, p3, false)
  const u2 = u * u
  const u3 = u2 * u
  return (2 * u3 - 3 * u2 + 1) * p1[1] + (u3 - 2 * u2 + u) * m1 + (-2 * u3 + 3 * u2) * p2[1] + (u3 - u2) * m2
}

/** Runs a formula's operations; `read` resolves pushed urls (undefined: unknown input). */
export function evaluate(ops: Op[], read: (url: string) => number | undefined): number | undefined {
  const stack: unknown[] = []
  for (const o of ops) {
    switch (o.op) {
      case 'push':
        if (o.url !== undefined) {
          const v = read(o.url)
          if (v === undefined) return undefined
          stack.push(v)
        } else stack.push(o.val)
        break
      case 'mult':
      case 'add':
      case 'sub':
      case 'div': {
        const b = stack.pop() as number
        const a = stack.pop() as number
        if (typeof a !== 'number' || typeof b !== 'number') return undefined
        stack.push(o.op === 'mult' ? a * b : o.op === 'add' ? a + b : o.op === 'sub' ? a - b : b === 0 ? 0 : a / b)
        break
      }
      case 'spline_tcb':
      case 'spline_linear': {
        const n = stack.pop() as number
        if (typeof n !== 'number') return undefined
        const knots = stack.splice(stack.length - n, n) as number[][]
        const x = stack.pop() as number
        if (typeof x !== 'number' || knots.some((k) => !Array.isArray(k))) return undefined
        stack.push(splineTcb(x, knots, o.op === 'spline_linear'))
        break
      }
      default:
        return undefined
    }
  }
  const r = stack.pop()
  return typeof r === 'number' ? r : undefined
}
