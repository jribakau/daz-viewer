// What part of the body a worn mesh sits on, and which limb each vertex belongs to, so a binding
// keeps a left shoe off the right foot and a sleeve off the chest.

import type { BindFilter } from '../../loaders/dson/bind'
import { parseBone } from './bones'

export type FitRegion = 'body' | 'shoe' | 'boot' | 'boot-thigh' | 'glove' | 'head'

/** Limb ids, small enough to pack into a bitmask. 0 means the vertex has no limb. */
export const LIMB = {
  head: 1,
  larm: 3,
  rarm: 4,
  lthigh: 5,
  rthigh: 6,
  lshin: 7,
  rshin: 8,
  lfoot: 9,
  rfoot: 10,
  lhand: 11,
  rhand: 12,
} as const

const FOOT = new Set(['foot', 'metatarsal', 'toes'])
const HAND = new Set(['hand', 'indexmc', 'midmc', 'ringmc', 'pinkymc'])
const ARM = new Set(['collar', 'upperarm', 'forearm'])
const HEAD = new Set(['head', 'neck1', 'neck2'])

/** The limb a bone belongs to, or 0 when it is not a limb we fit against. */
export function limbOfBone(name: string): number {
  const { side, slot } = parseBone(name)
  const left = side !== 'r'
  if (FOOT.has(slot) || /toe\d$/.test(slot)) return left ? LIMB.lfoot : LIMB.rfoot
  if (slot === 'shin') return left ? LIMB.lshin : LIMB.rshin
  if (slot === 'thigh') return left ? LIMB.lthigh : LIMB.rthigh
  if (HAND.has(slot) || /^(thumb|index|mid|ring|pinky)\d$/.test(slot)) return left ? LIMB.lhand : LIMB.rhand
  if (ARM.has(slot)) return left ? LIMB.larm : LIMB.rarm
  if (HEAD.has(slot)) return LIMB.head
  return 0
}

/** The region a wearable occupies, from its path and, failing that, the bones it skins to. */
export function regionOf(path: string | null, boneNames: Iterable<string>): FitRegion {
  const p = (path ?? '').replace(/%20/g, ' ').toLowerCase()
  if (/thigh\s*-?\s*high|over\s*-?\s*knee/.test(p)) return 'boot-thigh'
  if (/\/boots?\b|\bboots?\b/.test(p)) return 'boot'
  if (/\/shoes?\b|\bfootwear\b|\bheels?\b|highheels?\b|\bsneakers?\b|\bpumps?\b|\bsandals?\b/.test(p)) return 'shoe'
  if (/\/gloves?\b|\bgloves?\b/.test(p)) return 'glove'
  if (/\/hair\b|\bhelmet|\bglasses\b|\beyewear\b/.test(p)) return 'head'
  let foot = 0
  let hand = 0
  let head = 0
  let other = 0
  for (const name of boneNames) {
    const limb = limbOfBone(name)
    if (limb === LIMB.lfoot || limb === LIMB.rfoot) foot++
    else if (limb === LIMB.lhand || limb === LIMB.rhand) hand++
    else if (limb === LIMB.head) head++
    else if (limb) other++
  }
  if (foot && foot > other) return 'shoe'
  if (hand && hand > other) return 'glove'
  if (head && !other && !foot) return 'head'
  return 'body'
}

/** Per cage vertex: the limb of its strongest bone, or 0. */
export function vertexLimbs(
  count: number,
  skin: { start: ArrayLike<number>; bone: ArrayLike<number>; weight: ArrayLike<number> } | null,
  boneLimb: ArrayLike<number>,
): Int16Array {
  const out = new Int16Array(count)
  if (!skin) return out
  for (let v = 0; v < count; v++) {
    let best = 0
    let limb = 0
    for (let i = skin.start[v]; i < skin.start[v + 1]; i++) {
      const w = skin.weight[i]
      if (w > best) {
        best = w
        limb = boneLimb[skin.bone[i]] ?? 0
      }
    }
    out[v] = limb
  }
  return out
}

/** Binds a vertex with a limb only to faces of that limb (or of no limb). Null when the body has none. */
export function limbFilter(bodyLimbs: Int16Array, itemLimbs: Int16Array): BindFilter | null {
  if (!bodyLimbs.some((l) => l !== 0)) return null
  const itemMask = new Int32Array(itemLimbs.length)
  for (let v = 0; v < itemLimbs.length; v++) itemMask[v] = itemLimbs[v] ? 1 << itemLimbs[v] : 0
  return { bodyLimb: bodyLimbs, itemMask }
}
