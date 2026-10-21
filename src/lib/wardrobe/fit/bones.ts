// A clothing bone and the figure bone that should lead it, across Genesis generations.
// Both names reduce to an anatomical slot (G8 `lShldrBend` and G9 `l_upperarm` are both the
// upper arm; G9's `l_shoulder` is the collar). Exact names win, so a same-generation outfit never
// takes the alias. Left never matches right.

export interface BoneRef {
  name: string
  parent: string | null
}

export interface LeaderPlan {
  /** Item bone name → figure bone name. The item bone copies that leader's rotation. */
  follow: Map<string, string>
  /** Item bones that move because an ancestor follows, and must not also copy the leader. */
  inherit: Set<string>
}

export interface Parsed {
  side: '' | 'l' | 'r'
  /** Lowercase, side and separators removed: `lBigToe_2` → `bigtoe2`. */
  token: string
  /** The anatomical slot, or the token itself when the table does not know it. */
  slot: string
  /** A twist helper: an alias prefers the bend bone of the same slot. */
  twist: boolean
}

/** Name token → slot, for Genesis 2, 3, 8, 8.1 and 9. */
const SLOT: Record<string, string> = {
  thighbend: 'thigh',
  thightwist: 'thigh',
  thightwist1: 'thigh',
  thightwist2: 'thigh',
  metatarsals: 'metatarsal',
  toe: 'toes',
  heel: 'foot',
  bigtoe: 'bigtoe1',
  smalltoe1: 'indextoe1',
  smalltoe12: 'indextoe2',
  smalltoe2: 'midtoe1',
  smalltoe22: 'midtoe2',
  smalltoe3: 'ringtoe1',
  smalltoe32: 'ringtoe2',
  smalltoe4: 'pinkytoe1',
  smalltoe42: 'pinkytoe2',
  abdomen: 'spine1',
  abdomenlower: 'spine1',
  abdomen2: 'spine2',
  abdomenupper: 'spine2',
  chest: 'spine3',
  chestlower: 'spine3',
  chestupper: 'spine4',
  neck: 'neck1',
  necklower: 'neck1',
  neckupper: 'neck2',
  // Genesis 9 calls the collar its shoulder
  shoulder: 'collar',
  shldr: 'upperarm',
  shldrbend: 'upperarm',
  shldrtwist: 'upperarm',
  upperarmtwist1: 'upperarm',
  upperarmtwist2: 'upperarm',
  forearmbend: 'forearm',
  forearmtwist: 'forearm',
  forearmtwist1: 'forearm',
  forearmtwist2: 'forearm',
  handanchor: 'hand',
  carpal1: 'indexmc',
  carpal2: 'midmc',
  carpal3: 'ringmc',
  carpal4: 'pinkymc',
  indexmetacarpal: 'indexmc',
  midmetacarpal: 'midmc',
  ringmetacarpal: 'ringmc',
  pinkymetacarpal: 'pinkymc',
}

/** The slot to try next when the figure has nothing in this one. */
const FALLBACK: Record<string, string> = {
  metatarsal: 'foot',
  toes: 'foot',
  bigtoe1: 'toes',
  bigtoe2: 'bigtoe1',
  indextoe1: 'toes',
  indextoe2: 'indextoe1',
  midtoe1: 'toes',
  midtoe2: 'midtoe1',
  ringtoe1: 'toes',
  ringtoe2: 'ringtoe1',
  pinkytoe1: 'toes',
  pinkytoe2: 'pinkytoe1',
  spine2: 'spine1',
  spine4: 'spine3',
  neck2: 'neck1',
  indexmc: 'hand',
  midmc: 'hand',
  ringmc: 'hand',
  pinkymc: 'hand',
  thumb1: 'hand',
  index1: 'indexmc',
  mid1: 'midmc',
  ring1: 'ringmc',
  pinky1: 'pinkymc',
}

/** `lThighBend` → left thigh, `l_toes` → left toes, `lip` stays a whole token with no side. */
export function parseBone(name: string): Parsed {
  let side: Parsed['side'] = ''
  let rest = name
  if (/^l(?=[A-Z_])/.test(name) || /^left(?=[A-Z_])/i.test(name)) {
    side = 'l'
    rest = name.replace(/^(left|l_?)/i, '')
  } else if (/^r(?=[A-Z_])/.test(name) || /^right(?=[A-Z_])/i.test(name)) {
    side = 'r'
    rest = name.replace(/^(right|r_?)/i, '')
  }
  const token = rest.toLowerCase().replace(/[_\s-]/g, '')
  return { side, token, slot: SLOT[token] ?? token, twist: /twist\d?$/.test(token) }
}

/** The figure bone `name` should follow, or undefined when nothing on the figure corresponds. */
export function matchBone(name: string, targets: readonly string[]): string | undefined {
  if (targets.includes(name)) return name
  const parsed = parseBone(name)
  const parsedTargets = targets.map((t) => [t, parseBone(t)] as const)
  const seen = new Set<string>()
  for (let slot: string | undefined = parsed.slot; slot && !seen.has(slot); slot = FALLBACK[slot]) {
    seen.add(slot)
    let twist: string | undefined
    for (const [t, p] of parsedTargets) {
      if (p.side !== parsed.side || p.slot !== slot) continue
      if (!p.twist) return t
      twist ??= t
    }
    if (twist) return twist
  }
  return undefined
}

/**
 * Which item bones copy a figure bone, and which inherit that motion from their parent.
 * A twist bone parented to the bend bone that already follows the same leader is inherited:
 * copying the leader again would apply the rotation twice.
 */
export function planLeaders(bones: readonly BoneRef[], targets: readonly string[]): LeaderPlan {
  const byName = new Map(bones.map((b) => [b.name, b]))
  const direct = new Map<string, string>()
  for (const b of bones) {
    const leader = matchBone(b.name, targets)
    if (leader) direct.set(b.name, leader)
  }
  const follow = new Map<string, string>()
  const inherit = new Set<string>()
  const ancestorLeader = (name: string): string | undefined => {
    let parent = byName.get(name)?.parent ?? null
    const seen = new Set<string>()
    while (parent && !seen.has(parent)) {
      seen.add(parent)
      const leader = direct.get(parent)
      if (leader) return leader
      parent = byName.get(parent)?.parent ?? null
    }
    return undefined
  }
  for (const b of bones) {
    const leader = direct.get(b.name)
    if (!leader) {
      if (ancestorLeader(b.name)) inherit.add(b.name)
      continue
    }
    if (ancestorLeader(b.name) === leader) inherit.add(b.name)
    else follow.set(b.name, leader)
  }
  return { follow, inherit }
}
