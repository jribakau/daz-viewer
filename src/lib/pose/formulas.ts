// DSON formulas (ERC) for joint correctives: morphs whose value follows a bone rotation, e.g.
// pJCMShldrDown_40_L = lShldr rotation/z × -0.025, gated by "JCMs On". Supports what Genesis 8
// correctives use: push / mult / add / sub / div and spline_tcb (and spline_linear) over one input.

import { parseRef, type Json } from '../loaders/dson/parse'

export type Op = { op: string; url?: string; val?: unknown }

export interface Formula {
  /** Modifier id whose value this writes. */
  output: string
  stage: 'sum' | 'mult'
  ops: Op[]
}

/** A reference a formula reads: a bone channel, or another modifier's value. */
export type Input = { kind: 'bone'; id: string; channel: 'rotation' | 'translation' | 'scale'; axis: string } | { kind: 'value'; id: string }

/** Strips the node prefix ERC urls carry, e.g. "lShldr:/data/...#lShldr?rotation/z" -> "/data/...#lShldr?rotation/z". */
function stripNode(url: string): string {
  const colon = url.indexOf(':')
  return colon >= 0 && (url[colon + 1] === '/' || url[colon + 1] === '#') ? url.slice(colon + 1) : url
}

/** What a formula url points at, or null for anything this evaluator doesn't read. */
export function parseInput(url: string, file: string): Input | null {
  const q = url.indexOf('?')
  if (q < 0) return null
  const prop = url.slice(q + 1).replace(/\/value$/, '')
  const ref = parseRef(stripNode(url.slice(0, q)), file)
  if (!ref?.id) return null
  const id = ref.id
  if (prop === 'value') return { kind: 'value', id }
  const m = prop.match(/^(rotation|translation|scale)\/(x|y|z|general)$/)
  return m ? { kind: 'bone', id, channel: m[1] as 'rotation', axis: m[2] } : null
}

/** The modifier id a formula output names ("Genesis8Female:#pJCMShldrDown_40_L?value"), or null. */
export function outputId(output: unknown, file: string): string | null {
  if (typeof output !== 'string' || !output.endsWith('?value')) return null
  const ref = parseRef(stripNode(output.slice(0, -'?value'.length)), file)
  return ref?.id ?? null
}

export function formulasOf(mod: Json, file: string): Formula[] {
  const out: Formula[] = []
  for (const f of (mod.formulas ?? []) as Json[]) {
    const id = outputId(f.output, file)
    if (!id || !Array.isArray(f.operations)) continue
    const stage = f.stage === 'mult' ? 'mult' : f.stage && f.stage !== 'sum' ? null : 'sum'
    if (!stage) continue
    out.push({ output: id, stage, ops: f.operations as Op[] })
  }
  return out
}

/** Kochanek–Bartels (TCB) interpolation through knots [x, y, tension, continuity, bias]. */
function splineTcb(x: number, knots: number[][], linear: boolean): number {
  const k = [...knots].sort((a, b) => a[0] - b[0])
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
