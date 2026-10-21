// DAZ's ERC (Enhanced Remote Control): formulas that set one property from others. A figure's
// controllers, joint correctives, expressions and hand poses are all formulas: a controller dial
// drives shape morphs, a pose control drives finger rotations, a bone rotation drives a corrective
// morph, and a body shape moves the joint centres. One graph per figure holds every formula of the
// files loaded so far and evaluates them together, in dependency order.
//
// A property's value is (base + the sum-stage formulas) x the mult-stage formulas, clamped when its
// channel is: the base is a morph's dial, a bone channel's posed value, or 0 for a joint centre,
// whose formulas give an offset. Properties are keyed:
//   m:<modifier id>                     a modifier's value (morph, controller, switch)
//   b:<bone id>:<property>/<axis>       rotation, translation or scale (x, y, z, general), and
//                                       center_point, end_point or orientation (x, y, z)

import { parseRef, type Json } from '../loaders/dson/parse'
import { evaluate, type Op } from './formulas'

export type Key = string

const BONE_PROPS = /^(rotation|translation|scale|center_point|end_point|orientation)\/(x|y|z|general)$/

/** Strips the node prefix ERC urls carry, e.g. "lShldr:/data/...#lShldr?rotation/z" -> "/data/...#lShldr?rotation/z". */
function stripNode(url: string): string {
  const colon = url.indexOf(':')
  return colon >= 0 && (url[colon + 1] === '/' || url[colon + 1] === '#') ? url.slice(colon + 1) : url
}

/**
 * The property a formula url names, and the file it names when it gives one explicitly ("/data/...
 * #FBMHeavy?value"); a bare "#FBMHeavy?value" means a modifier of the same figure, wherever it is.
 */
export function keyOf(url: string, file: string): { key: Key; file: string | null } | null {
  if (typeof url !== 'string') return null
  const q = url.indexOf('?')
  if (q < 0) return null
  const prop = url.slice(q + 1).replace(/\/value$/, '')
  const target = stripNode(url.slice(0, q))
  const ref = parseRef(target, file)
  if (!ref?.id) return null
  const explicit = target.startsWith('/') ? ref.file : null
  if (prop === 'value') return { key: `m:${ref.id}`, file: explicit }
  return BONE_PROPS.test(prop) ? { key: `b:${ref.id}:${prop}`, file: explicit } : null
}

/** The parts of a bone key: 'b:lShldrBend:rotation/z' -> { bone, prop: 'rotation', axis: 'z' }. */
export function boneKey(key: Key): { bone: string; prop: string; axis: string } | null {
  if (!key.startsWith('b:')) return null
  const at = key.lastIndexOf(':')
  const [prop, axis] = key.slice(at + 1).split('/')
  return { bone: key.slice(2, at), prop, axis }
}

interface Compiled {
  output: Key
  stage: 'sum' | 'mult'
  ops: Op[]
  /** Pushed url -> property key; null for an input this graph can't read (the formula is skipped). */
  inputs: Map<string, Key | null>
  /** The modifier file this formula came from. */
  file: string
}

export interface ChannelMeta {
  /** Value with no dial: a switch such as "JCMs On" is 1. */
  base: number
  clamp: [number, number] | null
}

/** Looks a property's base up: a dial, a posed bone value; undefined for a property nothing knows. */
export type BaseOf = (key: Key) => number | undefined

export class ErcGraph {
  private byOutput = new Map<Key, Compiled[]>()
  private metas = new Map<string, ChannelMeta>()
  /** Modifier id -> the file that holds it, from explicit urls and from the files registered. */
  private files = new Map<string, string>()
  private docs = new Set<string>()
  /** Bumped whenever formulas are added, so cached results can tell. */
  version = 0

  /** Registers every modifier of a DSON document: its channel and its formulas. Once per file. */
  addDoc(doc: Json, file: string): void {
    const fileKey = file.toLowerCase()
    if (this.docs.has(fileKey)) return
    this.docs.add(fileKey)
    for (const mod of (doc?.modifier_library ?? []) as Json[]) {
      if (typeof mod?.id !== 'string') continue
      this.files.set(mod.id, file)
      const ch = mod.channel
      if (ch) {
        const raw = ch.current_value ?? ch.value
        const base = typeof raw === 'boolean' ? (raw ? 1 : 0) : typeof raw === 'number' ? raw : 0
        const clamp: [number, number] | null = ch.clamped && typeof ch.min === 'number' && typeof ch.max === 'number' ? [ch.min, ch.max] : null
        this.metas.set(mod.id, { base, clamp })
      }
      for (const f of (mod.formulas ?? []) as Json[]) this.addFormula(f, file)
    }
    this.version++
  }

  private addFormula(f: Json, file: string) {
    if (!Array.isArray(f?.operations)) return
    const stage = f.stage === 'mult' ? 'mult' : !f.stage || f.stage === 'sum' ? 'sum' : null
    const out = keyOf(f.output, file)
    if (!stage || !out) return
    if (out.file && out.key.startsWith('m:')) this.files.set(out.key.slice(2), out.file)
    const inputs = new Map<string, Key | null>()
    for (const op of f.operations as Op[]) {
      if (op?.op !== 'push' || typeof op.url !== 'string' || inputs.has(op.url)) continue
      const k = keyOf(op.url, file)
      inputs.set(op.url, k?.key ?? null)
      if (k?.file && k.key.startsWith('m:')) this.files.set(k.key.slice(2), k.file)
    }
    const c: Compiled = { output: out.key, stage, ops: f.operations as Op[], inputs, file }
    const list = this.byOutput.get(out.key)
    if (list) list.push(c)
    else this.byOutput.set(out.key, [c])
  }

  /** Every property some formula writes. */
  outputs(): IterableIterator<Key> {
    return this.byOutput.keys()
  }

  has(key: Key): boolean {
    return this.byOutput.has(key)
  }

  meta(id: string): ChannelMeta | undefined {
    return this.metas.get(id)
  }

  /** The file a modifier lives in, when a registered file or an explicit url said so. */
  fileOf(id: string): string | undefined {
    return this.files.get(id)
  }

  /** The modifiers a property's formulas read, recursively: what must be loaded for it to be right. */
  inputsOf(key: Key, out = new Set<Key>()): Set<Key> {
    for (const f of this.byOutput.get(key) ?? [])
      for (const k of f.inputs.values()) {
        if (!k || out.has(k)) continue
        out.add(k)
        this.inputsOf(k, out)
      }
    return out
  }

  /**
   * Evaluates properties on demand against `base`, each once (memoised for this evaluation).
   * Returns undefined for a property nothing knows: no base, no channel and no formula.
   */
  evaluator(base: BaseOf): (key: Key) => number | undefined {
    const memo = new Map<Key, number | undefined>()
    const busy = new Set<Key>()
    const value = (key: Key): number | undefined => {
      if (memo.has(key)) return memo.get(key)
      const formulas = this.byOutput.get(key)
      const id = key.startsWith('m:') ? key.slice(2) : null
      const meta = id ? this.metas.get(id) : undefined
      let v = base(key)
      if (v === undefined && meta) v = meta.base
      if (v === undefined && !formulas) {
        memo.set(key, undefined)
        return undefined
      }
      // a cycle reads the property as its base
      if (busy.has(key)) return v ?? 0
      busy.add(key)
      let out = v ?? 0
      let mult: number | null = null
      for (const f of formulas ?? []) {
        const r = evaluate(f.ops, (url) => {
          const k = f.inputs.get(url)
          return k ? value(k) : undefined
        })
        if (r === undefined || !Number.isFinite(r)) continue
        if (f.stage === 'sum') out += r
        else mult = (mult ?? 1) * r
      }
      if (mult !== null) out *= mult
      if (meta?.clamp) out = Math.min(meta.clamp[1], Math.max(meta.clamp[0], out))
      busy.delete(key)
      memo.set(key, out)
      return out
    }
    return value
  }
}
