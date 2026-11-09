// A face seen in a photo or a camera, put on a figure (docs/face-capture.md). A face tracker gives the
// 52 ARKit expression values (MediaPipe's names; Left and Right are the subject's own sides) and the
// head's rotation; this turns them into the figure's own face dials and head and neck bones. Pure: the
// tracker is faceTracker.ts, the panel FaceCapture.svelte.
//
// The values come two ways (fuse): MediaPipe's own network, and a fit of the figure's units to the
// face's points (faceFit.ts), which reads the brows, mouth and jaw far better; the eyes stay the
// network's. Genesis 9 and 8.1 faces are rigged with the same units as ARKit, so most values go one
// to one onto a dial named alike (file stems, as the morphs topic lists them). Genesis 3 and 8 have expression
// dials instead (eCTRL*), a rough match: some ARKit values have none, some share one. DAZ's two-way
// dials are positive for their first word ("Up-Down": up), and their "Side-Side" for the figure's right.

/** The tracker's values by name, 0 to 1. */
export type Shapes = Record<string, number>

/** The figure's face, by the dials it has. */
export type FaceRig = 'genesis9' | 'genesis8.1' | 'genesis8'

export const RIG_LABEL: Record<FaceRig, string> = {
  genesis9: 'Genesis 9 face units',
  'genesis8.1': 'Genesis 8.1 face units',
  genesis8: 'Genesis 3 and 8 expression dials, a rough match',
}

/** A dial and the tracker's values that make it: the sum of each times its weight, within min..max. */
export interface FaceDial {
  dial: string
  terms: readonly (readonly [shape: string, weight: number])[]
  min: number
  max: number
  /** Where the eyes look: not scaled by the strength. */
  gaze?: boolean
}

const SIDES = [
  ['Left', 'L'],
  ['Right', 'R'],
] as const

const one = (dial: string, shape: string, weight = 1, min = 0, max = 1): FaceDial => ({ dial, terms: [[shape, weight]], min, max })
const both = (make: (side: 'Left' | 'Right', s: 'L' | 'R') => FaceDial[]) => SIDES.flatMap(([side, s]) => make(side, s))

// the eyes of Genesis 8.1 and 9: each eye's Up-Down (+1 up 20°) and Side-Side (+1 toward the figure's
// right, 30°: the left eye in, the right eye out)
const facsGaze: FaceDial[] = [
  { dial: 'facs_ctrl_EyeLookUp-DownLeft', terms: [['eyeLookUpLeft', 1], ['eyeLookDownLeft', -1]], min: -1, max: 1, gaze: true },
  { dial: 'facs_ctrl_EyeLookUp-DownRight', terms: [['eyeLookUpRight', 1], ['eyeLookDownRight', -1]], min: -1, max: 1, gaze: true },
  { dial: 'facs_ctrl_EyeLookSide-SideLeft', terms: [['eyeLookInLeft', 1], ['eyeLookOutLeft', -1]], min: -1, max: 1, gaze: true },
  { dial: 'facs_ctrl_EyeLookSide-SideRight', terms: [['eyeLookOutRight', 1], ['eyeLookInRight', -1]], min: -1, max: 1, gaze: true },
]

const GENESIS9: FaceDial[] = [
  ...both((side) => [
    one(`facs_bs_BrowDown${side}`, `browDown${side}`),
    one(`facs_bs_BrowInnerUp${side}`, `browInnerUp${side}`),
    one(`facs_bs_BrowOuterUp${side}`, `browOuterUp${side}`),
    // the brows drawn together, and the nose's bridge wrinkled pulling their inner ends down (anger)
    one(`facs_bs_BrowSqueeze${side}`, `browSqueeze${side}`),
    one(`facs_bs_NoseSneerUpper${side}`, `noseSneerUpper${side}`),
    one(`facs_bs_CheekPuff${side}`, `cheekPuff${side}`),
    one(`facs_bs_CheekSquint${side}`, `cheekSquint${side}`),
    one(`facs_bs_EyeBlink${side}`, `eyeBlink${side}`),
    one(`facs_bs_EyeSquint${side}`, `eyeSquint${side}`),
    one(`facs_ctrl_EyeWide${side}`, `eyeWide${side}`),
    one(`facs_bs_MouthDimple${side}`, `mouthDimple${side}`),
    one(`facs_bs_MouthFrown${side}`, `mouthFrown${side}`),
    one(`facs_bs_MouthLowerDown${side}`, `mouthLowerDown${side}`),
    one(`facs_ctrl_MouthPress${side}`, `mouthPress${side}`),
    one(`facs_bs_MouthSmile${side}`, `mouthSmile${side}`),
    one(`facs_bs_MouthStretch${side}`, `mouthStretch${side}`),
    one(`facs_bs_MouthUpperUp${side}`, `mouthUpperUp${side}`),
    one(`facs_bs_NoseSneer${side}`, `noseSneer${side}`),
  ]),
  one('facs_bs_JawForward', 'jawForward'),
  one('facs_bs_JawLeft', 'jawLeft'),
  one('facs_bs_JawRight', 'jawRight'),
  one('facs_bs_JawOpen', 'jawOpen'),
  one('facs_ctrl_MouthClose', 'mouthClose'),
  one('facs_ctrl_MouthFunnel', 'mouthFunnel'),
  one('facs_ctrl_MouthPucker', 'mouthPucker'),
  one('facs_bs_MouthLeft', 'mouthLeft'),
  one('facs_bs_MouthRight', 'mouthRight'),
  one('facs_ctrl_MouthRollLower', 'mouthRollLower'),
  one('facs_ctrl_MouthRollUpper', 'mouthRollUpper'),
  one('facs_ctrl_MouthShrugLower', 'mouthShrugLower'),
  one('facs_ctrl_MouthShrugUpper', 'mouthShrugUpper'),
  one('facs_bs_TongueOut', 'tongueOut'),
  ...facsGaze,
]

// the eyelids and jaw move by joints (facs_jnt_), the rest are shapes (_div2)
const GENESIS8_1: FaceDial[] = [
  ...both((side) => [
    // no unit of its own for the nose bridge's wrinkle: half to the brow, half to the nose
    {
      dial: `facs_bs_BrowDown${side}_div2`,
      terms: [
        [`browDown${side}`, 1],
        [`noseSneerUpper${side}`, 0.5],
      ],
      min: 0,
      max: 1,
    },
    one(`facs_bs_BrowInnerUp${side}_div2`, `browInnerUp${side}`),
    one(`facs_bs_BrowOuterUp${side}_div2`, `browOuterUp${side}`),
    one(`facs_bs_CheekPuff${side}_div2`, `cheekPuff${side}`),
    one(`facs_bs_CheekSquint${side}_div2`, `cheekSquint${side}`),
    one(`facs_jnt_EyeBlink${side}`, `eyeBlink${side}`),
    one(`facs_bs_EyeSquint${side}_div2`, `eyeSquint${side}`),
    one(`facs_jnt_EyeWide${side}`, `eyeWide${side}`),
    one(`facs_bs_MouthDimple${side}_div2`, `mouthDimple${side}`),
    one(`facs_bs_MouthFrown${side}_div2`, `mouthFrown${side}`),
    one(`facs_bs_MouthLowerDown${side}_div2`, `mouthLowerDown${side}`),
    one(`facs_bs_MouthPress${side}_div2`, `mouthPress${side}`),
    one(`facs_bs_MouthSmile${side}_div2`, `mouthSmile${side}`),
    one(`facs_bs_MouthStretch${side}_div2`, `mouthStretch${side}`),
    one(`facs_bs_MouthUpperUp${side}_div2`, `mouthUpperUp${side}`),
    {
      dial: `facs_bs_NoseSneer${side}_div2`,
      terms: [
        [`noseSneer${side}`, 1],
        [`noseSneerUpper${side}`, 0.5],
      ],
      min: 0,
      max: 1,
    },
  ]),
  one('facs_jnt_JawForward', 'jawForward'),
  one('facs_jnt_JawLeft', 'jawLeft'),
  one('facs_jnt_JawRight', 'jawRight'),
  one('facs_jnt_JawOpen', 'jawOpen'),
  one('facs_bs_MouthClose_div2', 'mouthClose'),
  one('facs_bs_MouthFunnel_div2', 'mouthFunnel'),
  one('facs_bs_MouthPucker_div2', 'mouthPucker'),
  one('facs_bs_MouthLeft_div2', 'mouthLeft'),
  one('facs_bs_MouthRight_div2', 'mouthRight'),
  one('facs_bs_MouthRollLower_div2', 'mouthRollLower'),
  one('facs_bs_MouthRollUpper_div2', 'mouthRollUpper'),
  one('facs_bs_MouthShrugLower_div2', 'mouthShrugLower'),
  one('facs_bs_MouthShrugUpper_div2', 'mouthShrugUpper'),
  one('facs_bs_TongueOut', 'tongueOut'),
  ...facsGaze,
]

// No dimples, shrugs, mouth close or cheek squint's own dial; both eyes look as one (±16° up, ±20° aside)
const GENESIS8: FaceDial[] = [
  ...both((side, s) => [
    one(`eCTRLEyesClosed${s}`, `eyeBlink${side}`),
    one(`eCTRLEyesSquint${s}`, `eyeSquint${side}`),
    one(`eCTRLEyesWiden${s}`, `eyeWide${side}`),
    {
      dial: `eCTRLBrowUp-Down${s}`,
      terms: [
        [`browDown${side}`, -1],
        [`noseSneerUpper${side}`, -0.5],
      ],
      min: -1,
      max: 1,
    },
    one(`eCTRLBrowInnerUp-Down${s}`, `browInnerUp${side}`, 1, -1, 1),
    one(`eCTRLBrowSqueeze${s}`, `browSqueeze${side}`),
    one(`eCTRLBrowOuterUp-Down${s}`, `browOuterUp${side}`, 1, -1, 1),
    one(`eCTRLCheeksBalloon${s}`, `cheekPuff${side}`),
    one(`eCTRLCheekEyeFlex${s}`, `cheekSquint${side}`, 1, -1, 1),
    one(`eCTRLMouthSmileSimple${s}`, `mouthSmile${side}`, 1, -1, 1),
    one(`eCTRLMouthCornerUp-Down${s}`, `mouthFrown${side}`, -1, -1, 1),
    one(`eCTRLMouthWide${s}`, `mouthStretch${side}`),
    one(`eCTRLLipTopUp-Down${s}`, `mouthUpperUp${side}`, 1, -1, 1),
    one(`eCTRLLipBottomUp-Down${s}`, `mouthLowerDown${side}`, -1, -1, 1),
  ]),
  one('eCTRLMouthOpen', 'jawOpen'),
  one('eCTRLJawOut-In', 'jawForward', 1, -0.5, 1),
  { dial: 'eCTRLJawSide-Side', terms: [['jawRight', 1], ['jawLeft', -1]], min: -1, max: 1 },
  { dial: 'eCTRLMouthSide-Side', terms: [['mouthRight', 1], ['mouthLeft', -1]], min: -1, max: 1 },
  one('eCTRLLipsPucker', 'mouthPucker'),
  one('eCTRLLipsPuckerWide', 'mouthFunnel'),
  { dial: 'eCTRLLipsPressed', terms: [['mouthPressLeft', 0.5], ['mouthPressRight', 0.5]], min: 0, max: 1 },
  {
    dial: 'eCTRLNoseWrinkle',
    terms: [
      ['noseSneerLeft', 0.5],
      ['noseSneerRight', 0.5],
      ['noseSneerUpperLeft', 0.25],
      ['noseSneerUpperRight', 0.25],
    ],
    min: 0,
    max: 1,
  },
  one('eCTRLLipBottomOut-In', 'mouthRollLower', -1, -1, 1),
  one('eCTRLLipTopOut-In', 'mouthRollUpper', -1, -1, 1),
  one('eCTRLTongueIn-Out', 'tongueOut', -1, -1, 1),
  {
    dial: 'eCTRLEyesUpDown',
    terms: [['eyeLookUpLeft', 0.5], ['eyeLookUpRight', 0.5], ['eyeLookDownLeft', -0.5], ['eyeLookDownRight', -0.5]],
    min: -1,
    max: 1,
    gaze: true,
  },
  {
    dial: 'eCTRLEyesSideSide',
    terms: [['eyeLookInLeft', 0.5], ['eyeLookOutLeft', -0.5], ['eyeLookOutRight', 0.5], ['eyeLookInRight', -0.5]],
    min: -1,
    max: 1,
    gaze: true,
  },
]

export const FACE_DIALS: Record<FaceRig, readonly FaceDial[]> = { genesis9: GENESIS9, 'genesis8.1': GENESIS8_1, genesis8: GENESIS8 }

/** The face a figure has, by its dials' names (the morphs topic's channels); null for none we know. */
export function faceRigOf(names: Iterable<string>): FaceRig | null {
  const has = new Set(names)
  if (has.has('facs_bs_JawOpen')) return 'genesis9'
  if (has.has('facs_bs_MouthSmileLeft_div2')) return 'genesis8.1'
  if (has.has('eCTRLEyesClosedL')) return 'genesis8'
  return null
}

export interface FaceOptions {
  /** The expression's size: 1 as seen, more to push it. Not the gaze. */
  strength: number
  /** Where the eyes look, or the eyes left as they are. */
  gaze: boolean
}

// Of the upper lip's raise, the share that goes with a smile (lipOverSmile)
const LIP_WITH_SMILE = 0.8

/**
 * The tracker reads a broad smile's upper lip as raised on its own as well: a laughing photo read
 * mouthUpperUp 0.90-0.92 beside smiles of 0.95, its lip no higher than the smile takes it (2026-11-09).
 * A figure's smile lifts the lip itself (Genesis 9's 2.5 mm at 0.95), and its upper-lip unit at 0.91
 * adds 5.3 mm more, which bares the gums. So the share of the upper-lip value that goes with the smile
 * on its side is taken off; a lip raised with no smile (a sneer) keeps all of it.
 */
export function lipOverSmile(shapes: Shapes): Shapes {
  const out = { ...shapes }
  for (const side of ['Left', 'Right']) {
    const up = shapes[`mouthUpperUp${side}`]
    if (up !== undefined) out[`mouthUpperUp${side}`] = Math.max(0, up - LIP_WITH_SMILE * (shapes[`mouthSmile${side}`] ?? 0))
  }
  return out
}

/**
 * The values to put on the figure: the fit's (faceFit.ts, the points read with the figure's own
 * units) where it has them, the tracker's network's for the eyes, the nose's sneer, the jaw's push
 * forward and the tongue, which the points barely show. A cheek's squint is the more of the two.
 * Without a fit (no points), the network's alone, its broad smile's lip lowered (lipOverSmile).
 * Either way each brow's inner raise and each cheek's puff come per side, as the figures have them.
 */
export function fuse(tracked: Shapes, fitted: Shapes | null): Shapes {
  if (!fitted) {
    const out = lipOverSmile(tracked)
    for (const side of ['Left', 'Right']) {
      out[`browInnerUp${side}`] ??= tracked.browInnerUp ?? 0
      out[`cheekPuff${side}`] ??= tracked.cheekPuff ?? 0
    }
    return out
  }
  const out: Shapes = { ...tracked }
  for (const [name, v] of Object.entries(fitted)) {
    if (name.startsWith('eye')) continue
    out[name] = name.startsWith('cheekSquint') ? Math.max(v, tracked[name] ?? 0) : v
  }
  // ARKit's one-sided values, for whatever reads them
  out.browInnerUp = ((out.browInnerUpLeft ?? 0) + (out.browInnerUpRight ?? 0)) / 2
  out.cheekPuff = ((out.cheekPuffLeft ?? 0) + (out.cheekPuffRight ?? 0)) / 2
  // the lips held shut over an open jaw: no more than the jaw the fit found
  if (out.mouthClose !== undefined) out.mouthClose = Math.min(out.mouthClose, out.jawOpen ?? 0)
  return out
}

/** Every dial of the rig and its value for `shapes` (fuse's): all of them each time, so a face that relaxes goes back to 0. */
export function faceValues(rig: FaceRig, shapes: Shapes, o: FaceOptions): Record<string, number> {
  const out: Record<string, number> = {}
  for (const d of FACE_DIALS[rig]) {
    if (d.gaze && !o.gaze) continue
    let v = 0
    for (const [shape, weight] of d.terms) v += (shapes[shape] ?? 0) * weight
    if (!d.gaze) v *= o.strength
    out[d.dial] = round(Math.min(d.max, Math.max(d.min, v)))
  }
  return out
}

/** Every dial of the rig at 0: the face as it rests. */
export function restingFace(rig: FaceRig): Record<string, number> {
  return Object.fromEntries(FACE_DIALS[rig].map((d) => [d.dial, 0]))
}

/** The values as a mirror shows them: Left and Right swapped (a selfie saved mirrored). */
export function mirrorShapes(shapes: Shapes): Shapes {
  const out: Shapes = {}
  for (const [name, v] of Object.entries(shapes)) out[name.replace(/Left$|Right$/, (s) => (s === 'Left' ? 'Right' : 'Left'))] = v
  return out
}

// below this much movement past the resting face, a calibrated reach is taken as a value not tried
const MIN_REACH = 0.12

/**
 * Values over the person's own face: what their relaxed face reads goes to 0, and the most they
 * reached when calibrating (`reach`) to 1, so a value the tracker reads small for everyone (it reads
 * expressions from 146 points of the face's outline in 2D) still moves its dial all the way. A value
 * with no reach, or one barely tried, stretches to 1 alone. Where the eyes look is not stretched:
 * those are angles. A value the resting face already has nearly at 1 is left at 0.
 */
export function overNeutral(shapes: Shapes, neutral: Shapes | null, reach: Shapes | null = null): Shapes {
  if (!neutral && !reach) return shapes
  const out: Shapes = {}
  for (const [name, v] of Object.entries(shapes)) {
    const n = neutral?.[name] ?? 0
    const top = name.startsWith('eyeLook') ? undefined : reach?.[name]
    const span = top !== undefined && top - n >= MIN_REACH ? top - n : 1 - n
    out[name] = span <= 0.05 ? 0 : Math.min(1, Math.max(0, (v - n) / span))
  }
  return out
}

/**
 * The most each value reached over a calibration's frames: the third highest, so a frame or two the
 * tracker misreads don't set it.
 */
export class ReachRecorder {
  #top = new Map<string, number[]>()
  #frames = 0

  add(shapes: Shapes) {
    this.#frames++
    for (const [name, v] of Object.entries(shapes)) {
      const top = this.#top.get(name) ?? []
      if (top.length < 3 || v > top[2]) {
        top.push(v)
        top.sort((a, b) => b - a)
        if (top.length > 3) top.length = 3
        this.#top.set(name, top)
      }
    }
  }

  /** The frames it has read. */
  get frames(): number {
    return this.#frames
  }

  result(): Shapes {
    const out: Shapes = {}
    for (const [name, top] of this.#top) out[name] = top[Math.min(2, top.length - 1)]
    return out
  }
}

/** The head's turn in degrees, the figure's own way round: pitch + bends it forward, yaw + turns it to its left, roll + tips it to its right. */
export interface HeadAngles {
  pitch: number
  yaw: number
  roll: number
}

const DEG = 180 / Math.PI

/**
 * The head's turn from the tracker's face matrix (4×4, column by column, the canonical face into the
 * camera's space: x to the image's right, y up, z toward the camera). Facing the camera, the subject's
 * left is the image's right, so the camera's axes are the subject's own (x left, y up, z forward), as a
 * DAZ figure's are, and the angles carry over as they are: R = Ry(yaw)·Rx(pitch)·Rz(roll).
 */
export function headAngles(m: readonly number[]): HeadAngles | null {
  if (m.length < 16) return null
  // the rotation's columns, scale taken out
  const col = (c: number) => {
    const v = [m[c * 4], m[c * 4 + 1], m[c * 4 + 2]]
    const len = Math.hypot(v[0], v[1], v[2]) || 1
    return v.map((x) => x / len)
  }
  const [c0, c1, c2] = [col(0), col(1), col(2)]
  const r = (row: number, c: number) => [c0, c1, c2][c][row]
  return {
    pitch: round(Math.asin(Math.max(-1, Math.min(1, -r(1, 2)))) * DEG),
    yaw: round(Math.atan2(r(0, 2), r(2, 2)) * DEG),
    roll: round(Math.atan2(r(1, 0), r(1, 1)) * DEG),
  }
}

/** The angles as a mirror shows them. */
export const mirrorAngles = (a: HeadAngles): HeadAngles => ({ pitch: a.pitch, yaw: -a.yaw, roll: -a.roll })

export const angleOver = (a: HeadAngles, neutral: HeadAngles | null): HeadAngles =>
  neutral ? { pitch: a.pitch - neutral.pitch, yaw: a.yaw - neutral.yaw, roll: a.roll - neutral.roll } : a

/** A bone as the pose topic has it: its axes by "kind/axis", each with its limits. */
export interface PoseBone {
  name: string
  axes: Record<string, { min: number; max: number }>
}

// of a head turn, what the upper neck takes; the head takes the rest
const NECK_SHARE = 0.4
const NECKS = ['neck2', 'neckUpper', 'neck']

/** The head and the neck under it, by their bone names in the pose topic. */
export function headBones(bones: Record<string, PoseBone>): { head: string | null; neck: string | null } {
  const ids = Object.keys(bones)
  const named = (name: string) => ids.find((id) => bones[id].name === name) ?? null
  return { head: named('head'), neck: NECKS.map(named).find((id) => id !== null) ?? null }
}

/** pose.set's values for the head's turn: shared by the head and its neck, each within its limits. */
export function headPose(a: HeadAngles, bones: Record<string, PoseBone>): Record<string, number> {
  const { head, neck } = headBones(bones)
  const out: Record<string, number> = {}
  const put = (id: string | null, share: number) => {
    if (!id) return
    for (const [axis, deg] of [
      ['x', a.pitch],
      ['y', a.yaw],
      ['z', a.roll],
    ] as const) {
      const lim = bones[id].axes[`rotation/${axis}`]
      if (lim) out[`${id}/rotation/${axis}`] = round(Math.min(lim.max, Math.max(lim.min, deg * share)))
    }
  }
  put(head, neck ? 1 - NECK_SHARE : 1)
  put(neck, head ? NECK_SHARE : 1)
  return out
}

/** The strongest values, in words: "mouth smile left 0.82 · jaw open 0.31". Gaze left out. */
export function strongest(shapes: Shapes, n = 3, floor = 0.15): string {
  return Object.entries(shapes)
    .filter(([name, v]) => v >= floor && !name.startsWith('eyeLook'))
    .sort((a, b) => b[1] - a[1])
    .slice(0, n)
    .map(([name, v]) => `${name.replace(/[A-Z]/g, (c) => ` ${c.toLowerCase()}`)} ${v.toFixed(2)}`)
    .join(' · ')
}

/** The tracker's categories as values by name. */
export function shapesOf(categories: readonly { categoryName: string; score: number }[]): Shapes {
  const out: Shapes = {}
  for (const c of categories) if (c.categoryName && c.categoryName !== '_neutral') out[c.categoryName] = c.score
  return out
}

const round = (v: number) => Math.round(v * 1e4) / 1e4

/**
 * The 1€ filter (Casiez, Roussel and Vogel, 2012): steady when a value holds, quick when it moves. The
 * cutoff rises from `minCutoff` Hz with the value's speed times `beta`.
 */
export class OneEuro {
  #x: number | null = null
  #dx = 0
  #t = 0
  constructor(
    public minCutoff: number,
    public beta: number,
    public dCutoff = 1,
  ) {}

  /** `t` in seconds. */
  filter(x: number, t: number): number {
    if (this.#x === null) {
      this.#x = x
      this.#t = t
      return x
    }
    const dt = Math.max(1e-3, t - this.#t)
    this.#t = t
    const alpha = (cutoff: number) => 1 / (1 + 1 / (2 * Math.PI * cutoff * dt))
    this.#dx += alpha(this.dCutoff) * ((x - this.#x) / dt - this.#dx)
    this.#x += alpha(this.minCutoff + this.beta * Math.abs(this.#dx)) * (x - this.#x)
    return this.#x
  }
}

/**
 * A filter per value, by name. `smoothing` 0 passes values through; 1 is steadiest (the slowest cutoff,
 * 0.25 Hz, against 10 Hz at the other end). `beta` is per unit a second: values 0..1 move a few a
 * second, angles tens of degrees.
 */
export class Smoother {
  #filters = new Map<string, OneEuro>()
  constructor(
    public smoothing: number,
    private beta: number,
  ) {}

  filter(values: Record<string, number>, t: number): Record<string, number> {
    if (this.smoothing <= 0) return values
    const minCutoff = 10 ** (1 - 1.6 * Math.min(1, this.smoothing))
    const out: Record<string, number> = {}
    for (const [name, v] of Object.entries(values)) {
      let f = this.#filters.get(name)
      if (!f) this.#filters.set(name, (f = new OneEuro(minCutoff, this.beta)))
      f.minCutoff = minCutoff
      out[name] = f.filter(v, t)
    }
    return out
  }

  reset() {
    this.#filters.clear()
  }
}

/** What the panel keeps between runs (settings `face`). */
export interface FaceSettings {
  strength: number
  smoothing: number
  head: boolean
  gaze: boolean
  mirror: boolean
  /**
   * The person's relaxed face from the camera: the tracker's values, the head's turn, and the face's
   * points aligned (faceFit's alignedPoints), which the fit reads the person's own face against.
   */
  neutral: { shapes: Shapes; head: HeadAngles | null; points: number[] | null } | null
  /**
   * The most each value (fuse's) reached when the person made their biggest faces (Calibrate range).
   * `reach`, the tracker's raw values before the fit (2026-11-09), is no longer read.
   */
  range: Shapes | null
}

export const defaultFaceSettings: FaceSettings = { strength: 1, smoothing: 0.3, head: true, gaze: true, mirror: false, neutral: null, range: null }

const num = (v: unknown, lo: number, hi: number, d: number) => (typeof v === 'number' && Number.isFinite(v) ? Math.min(hi, Math.max(lo, v)) : d)

/** Saved face settings over the defaults; anything unreadable takes its default. */
export function readFaceSettings(stored: unknown): FaceSettings {
  const s = (stored && typeof stored === 'object' ? stored : {}) as Partial<Record<keyof FaceSettings, unknown>>
  const d = defaultFaceSettings
  const bool = (v: unknown, def: boolean) => (typeof v === 'boolean' ? v : def)
  const values = (v: unknown, hi = 1): Shapes | null => {
    if (!v || typeof v !== 'object') return null
    const out: Shapes = {}
    for (const [k, x] of Object.entries(v)) if (typeof x === 'number' && Number.isFinite(x)) out[k] = Math.min(hi, Math.max(0, x))
    return out
  }
  let neutral: FaceSettings['neutral'] = null
  const n = s.neutral as { shapes?: unknown; head?: unknown; points?: unknown } | null | undefined
  const shapes = n && typeof n === 'object' ? values(n.shapes) : null
  if (n && shapes) {
    const h = n.head as Partial<HeadAngles> | null | undefined
    const head = h && typeof h === 'object' ? { pitch: num(h.pitch, -90, 90, 0), yaw: num(h.yaw, -90, 90, 0), roll: num(h.roll, -90, 90, 0) } : null
    const p = n.points
    const points = Array.isArray(p) && p.length > 0 && p.every((x) => typeof x === 'number' && Number.isFinite(x)) ? (p as number[]) : null
    neutral = { shapes, head, points }
  }
  return {
    strength: num(s.strength, 0, 2, d.strength),
    smoothing: num(s.smoothing, 0, 1, d.smoothing),
    head: bool(s.head, d.head),
    gaze: bool(s.gaze, d.gaze),
    mirror: bool(s.mirror, d.mirror),
    neutral,
    // the fit reads past 1 (faceFit's unitLimit)
    range: values(s.range, 2),
  }
}
