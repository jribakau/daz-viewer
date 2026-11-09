import { describe, expect, it } from 'vitest'
import { existsSync, readdirSync } from 'node:fs'
import { join } from 'node:path'
import {
  FACE_DIALS,
  OneEuro,
  Smoother,
  angleOver,
  faceRigOf,
  faceValues,
  fuse,
  headAngles,
  headPose,
  mirrorAngles,
  mirrorShapes,
  overNeutral,
  readFaceSettings,
  ReachRecorder,
  restingFace,
  shapesOf,
  strongest,
  type PoseBone,
} from '../src/lib/faceCapture'

const full = { strength: 1, gaze: true }

describe('faceRigOf', () => {
  it('knows a face by the dials it has', () => {
    expect(faceRigOf(['facs_bs_JawOpen', 'facs_bs_EyeBlinkLeft'])).toBe('genesis9')
    // Genesis 8.1 carries two eCTRL eyes-closed dials of its own: still its face units
    expect(faceRigOf(['eCTRLEyesClosedL', 'facs_bs_MouthSmileLeft_div2'])).toBe('genesis8.1')
    expect(faceRigOf(['eCTRLEyesClosedL', 'eCTRLMouthOpen'])).toBe('genesis8')
    expect(faceRigOf(['FBMVictoria8', 'PBMBreastsSize'])).toBeNull()
  })
})

describe('faceValues', () => {
  it("puts each side on the figure's own side, and the network's one-sided value on both", () => {
    const v = faceValues('genesis9', fuse({ eyeBlinkLeft: 0.9, browInnerUp: 0.4, jawOpen: 0.5 }, null), full)
    expect(v.facs_bs_EyeBlinkLeft).toBe(0.9)
    expect(v.facs_bs_EyeBlinkRight).toBe(0)
    expect(v.facs_bs_BrowInnerUpLeft).toBe(0.4)
    expect(v.facs_bs_BrowInnerUpRight).toBe(0.4)
    expect(v.facs_bs_JawOpen).toBe(0.5)
  })

  it("puts the fit's units ARKit lacks on Genesis 9's own, and shares them out on the others", () => {
    const shapes = { browSqueezeLeft: 0.6, noseSneerUpperRight: 0.8, browDownRight: 0.2, browInnerUpLeft: 0.5 }
    const g9 = faceValues('genesis9', shapes, full)
    expect(g9.facs_bs_BrowSqueezeLeft).toBe(0.6)
    expect(g9.facs_bs_NoseSneerUpperRight).toBe(0.8)
    expect(g9.facs_bs_BrowInnerUpLeft).toBe(0.5)
    expect(g9.facs_bs_BrowInnerUpRight).toBe(0)
    const g81 = faceValues('genesis8.1', shapes, full)
    expect(g81.facs_bs_BrowDownRight_div2).toBeCloseTo(0.6)
    expect(g81.facs_bs_NoseSneerRight_div2).toBeCloseTo(0.4)
    const g8 = faceValues('genesis8', shapes, full)
    expect(g8.eCTRLBrowSqueezeL).toBe(0.6)
    expect(g8['eCTRLBrowUp-DownR']).toBeCloseTo(-0.6)
    expect(g8['eCTRLBrowInnerUp-DownL']).toBe(0.5)
    expect(g8.eCTRLNoseWrinkle).toBeCloseTo(0.2)
  })

  it('sends every dial each time, so a face that relaxes goes back to rest', () => {
    for (const rig of ['genesis9', 'genesis8.1', 'genesis8'] as const) {
      const v = faceValues(rig, {}, full)
      expect(Object.keys(v).sort()).toEqual(Object.keys(restingFace(rig)).sort())
      expect(Object.values(v).every((x) => x === 0)).toBe(true)
    }
  })

  it("without a fit, takes the smile's share off the network's upper lip, so a broad smile doesn't bare the gums", () => {
    // the laughing photo's reading (2026-11-09)
    const v = faceValues('genesis9', fuse({ mouthSmileLeft: 0.949, mouthSmileRight: 0.951, mouthUpperUpLeft: 0.904, mouthUpperUpRight: 0.917 }, null), full)
    expect(v.facs_bs_MouthSmileLeft).toBe(0.949)
    expect(v.facs_bs_MouthUpperUpLeft).toBeCloseTo(0.145, 3)
    expect(v.facs_bs_MouthUpperUpRight).toBeCloseTo(0.156, 3)
    // a sneer's raise, with no smile, keeps it all; a raise less than the smile's share goes to 0
    expect(fuse({ mouthUpperUpLeft: 0.7 }, null).mouthUpperUpLeft).toBe(0.7)
    expect(fuse({ mouthUpperUpRight: 0.3, mouthSmileRight: 0.6 }, null).mouthUpperUpRight).toBe(0)
  })

  it('moves Genesis 8.1 eyelids and jaw by their joint units', () => {
    const v = faceValues('genesis8.1', { eyeBlinkRight: 1, jawOpen: 0.3, mouthSmileLeft: 0.6 }, full)
    expect(v.facs_jnt_EyeBlinkRight).toBe(1)
    expect(v.facs_jnt_JawOpen).toBe(0.3)
    expect(v.facs_bs_MouthSmileLeft_div2).toBe(0.6)
  })

  it('scales the expression by the strength within each dial, but not the gaze', () => {
    const v = faceValues('genesis9', { mouthSmileLeft: 0.6, eyeLookUpLeft: 0.5 }, { strength: 2, gaze: true })
    expect(v.facs_bs_MouthSmileLeft).toBe(1)
    expect(v['facs_ctrl_EyeLookUp-DownLeft']).toBe(0.5)
    expect('facs_ctrl_EyeLookUp-DownLeft' in faceValues('genesis9', {}, { strength: 1, gaze: false })).toBe(false)
  })

  it("looks both eyes the same way: toward the figure's right is the left eye in and the right eye out", () => {
    const right = faceValues('genesis9', { eyeLookInLeft: 0.6, eyeLookOutRight: 0.6, eyeLookDownLeft: 0.3, eyeLookDownRight: 0.3 }, full)
    expect(right['facs_ctrl_EyeLookSide-SideLeft']).toBe(0.6)
    expect(right['facs_ctrl_EyeLookSide-SideRight']).toBe(0.6)
    expect(right['facs_ctrl_EyeLookUp-DownLeft']).toBe(-0.3)
    const g8 = faceValues('genesis8', { eyeLookOutLeft: 0.4, eyeLookInRight: 0.4 }, full)
    expect(g8.eCTRLEyesSideSide).toBe(-0.4)
  })

  it("turns Genesis 8's two-way dials the way their first word says", () => {
    const v = faceValues('genesis8', { browDownLeft: 0.5, jawRight: 0.4, mouthLeft: 0.2, tongueOut: 0.7, mouthRollLower: 0.3, mouthFrownRight: 0.6 }, full)
    expect(v['eCTRLBrowUp-DownL']).toBe(-0.5)
    expect(v['eCTRLJawSide-Side']).toBe(0.4)
    expect(v['eCTRLMouthSide-Side']).toBe(-0.2)
    expect(v['eCTRLTongueIn-Out']).toBe(-0.7)
    expect(v['eCTRLLipBottomOut-In']).toBe(-0.3)
    expect(v['eCTRLMouthCornerUp-DownR']).toBe(-0.6)
  })
})

describe('fuse', () => {
  // the angry photo (2026-11-09): the network read an open jaw and a smile, the fit bared teeth
  const tracked = { jawOpen: 0.4, mouthSmileLeft: 0.25, mouthUpperUpLeft: 0.25, eyeSquintLeft: 0.79, cheekSquintLeft: 0.3, noseSneerLeft: 0.1, mouthClose: 0.2, browInnerUp: 0.1 }
  const fitted = { jawOpen: 0.1, mouthSmileLeft: 0, mouthUpperUpLeft: 0.44, mouthLowerDownLeft: 1.29, eyeSquintLeft: 0.05, cheekSquintLeft: 0.1, browInnerUpLeft: 0.2, browInnerUpRight: 0 }
  const v = fuse(tracked, fitted)
  it("takes the fit's brows, mouth and jaw over the network's", () => {
    expect(v.jawOpen).toBe(0.1)
    expect(v.mouthSmileLeft).toBe(0)
    expect(v.mouthUpperUpLeft).toBe(0.44)
    expect(v.mouthLowerDownLeft).toBe(1.29)
  })
  it("keeps the network's eyes and sneer, the cheek's squint the more of the two, and lips shut no more than the jaw", () => {
    expect(v.eyeSquintLeft).toBe(0.79)
    expect(v.noseSneerLeft).toBe(0.1)
    expect(v.cheekSquintLeft).toBe(0.3)
    expect(v.mouthClose).toBe(0.1)
  })
  it("gives ARKit's one-sided values from the sides", () => {
    expect(v.browInnerUp).toBeCloseTo(0.1)
  })
})

describe('neutral and mirror', () => {
  it('reads a relaxed face as 0 and stretches the rest back to 1', () => {
    const v = overNeutral({ browDownLeft: 0.2, jawOpen: 0.6, eyeSquintLeft: 0.1 }, { browDownLeft: 0.2, jawOpen: 0.2, eyeSquintLeft: 0.97 })
    expect(v.browDownLeft).toBe(0)
    expect(v.jawOpen).toBeCloseTo(0.5)
    expect(v.eyeSquintLeft).toBe(0)
    expect(angleOver({ pitch: 12, yaw: -3, roll: 1 }, { pitch: 10, yaw: -5, roll: 1 })).toEqual({ pitch: 2, yaw: 2, roll: 0 })
  })

  it("stretches each value over the person's own reach, but not one barely tried, nor the gaze", () => {
    const neutral = { browOuterUpLeft: 0.05, mouthPressLeft: 0.1, jawOpen: 0 }
    const reach = { browOuterUpLeft: 0.35, mouthPressLeft: 0.15, jawOpen: 0.9, eyeLookUpLeft: 0.3 }
    const v = overNeutral({ browOuterUpLeft: 0.2, mouthPressLeft: 0.15, jawOpen: 0.45, eyeLookUpLeft: 0.3 }, neutral, reach)
    // a small brow raise (0.15 of a reach of 0.3) is half way
    expect(v.browOuterUpLeft).toBeCloseTo(0.5)
    // a press that moved 0.05 in calibration isn't trusted: stretched to 1 alone
    expect(v.mouthPressLeft).toBeCloseTo(0.05 / 0.9)
    expect(v.jawOpen).toBeCloseTo(0.5)
    expect(v.eyeLookUpLeft).toBeCloseTo(0.3)
    // past the reach stays at 1; a reach alone works without a neutral face
    expect(overNeutral({ browOuterUpLeft: 0.6 }, null, reach).browOuterUpLeft).toBe(1)
  })

  it('takes the third highest of each value as its reach, past a frame or two misread', () => {
    const r = new ReachRecorder()
    for (const v of [0.1, 0.3, 0.32, 0.31, 0.9, 0.95, 0.2]) r.add({ cheekSquintLeft: v, jawOpen: v / 2 })
    expect(r.frames).toBe(7)
    expect(r.result().cheekSquintLeft).toBe(0.32)
    expect(r.result().jawOpen).toBe(0.16)
  })

  it('swaps the sides and the turn for a mirror', () => {
    expect(mirrorShapes({ eyeBlinkLeft: 1, jawOpen: 0.5, mouthSmileRight: 0.3 })).toEqual({ eyeBlinkRight: 1, jawOpen: 0.5, mouthSmileLeft: 0.3 })
    expect(mirrorAngles({ pitch: 5, yaw: 20, roll: -8 })).toEqual({ pitch: 5, yaw: -20, roll: 8 })
  })
})

// a rotation matrix, column by column (as MediaPipe gives it), from R = Ry(yaw)·Rx(pitch)·Rz(roll)
function matrix(pitch: number, yaw: number, roll: number, scale = 1): number[] {
  const r = Math.PI / 180
  const [cx, sx, cy, sy, cz, sz] = [Math.cos(pitch * r), Math.sin(pitch * r), Math.cos(yaw * r), Math.sin(yaw * r), Math.cos(roll * r), Math.sin(roll * r)]
  const R = [
    [cy * cz + sy * sx * sz, -cy * sz + sy * sx * cz, sy * cx],
    [cx * sz, cx * cz, -sx],
    [-sy * cz + cy * sx * sz, sy * sz + cy * sx * cz, cy * cx],
  ]
  const out: number[] = []
  for (let c = 0; c < 4; c++) for (let row = 0; row < 4; row++) out.push(c < 3 && row < 3 ? R[row][c] * scale : c === 3 && row === 3 ? 1 : c === 3 && row === 2 ? -40 : 0)
  return out
}

describe('headAngles', () => {
  it('reads the turn back from the face matrix, whatever its scale', () => {
    const a = headAngles(matrix(15, -25, 8, 1.3))!
    expect(a.pitch).toBeCloseTo(15, 2)
    expect(a.yaw).toBeCloseTo(-25, 2)
    expect(a.roll).toBeCloseTo(8, 2)
  })

  it("gives a subject turning to their left a yaw toward the figure's left: their nose toward the image's right (+x)", () => {
    const a = headAngles(matrix(0, 30, 0))!
    // the face's forward (its matrix's third column) points to +x
    expect(matrix(0, 30, 0)[8]).toBeGreaterThan(0)
    expect(a.yaw).toBeCloseTo(30, 2)
    // looking down: forward points to -y, and the head bends forward (+x on the head)
    expect(matrix(20, 0, 0)[9]).toBeLessThan(0)
    expect(headAngles(matrix(20, 0, 0))!.pitch).toBeCloseTo(20, 2)
  })
})

describe('headPose', () => {
  const axes = (lim: number) => ({ 'rotation/x': { min: -lim, max: lim }, 'rotation/y': { min: -lim, max: lim }, 'rotation/z': { min: -lim, max: lim } })

  it('shares the turn between the head and the upper neck, each within its limits', () => {
    const bones: Record<string, PoseBone> = { head: { name: 'head', axes: axes(25) }, neck2: { name: 'neck2', axes: axes(10) }, neck1: { name: 'neck1', axes: axes(30) } }
    const v = headPose({ pitch: 10, yaw: 50, roll: -5 }, bones)
    expect(v['head/rotation/x']).toBe(6)
    expect(v['head/rotation/y']).toBe(25)
    expect(v['neck2/rotation/y']).toBe(10)
    expect(v['neck2/rotation/z']).toBe(-2)
    expect(Object.keys(v).some((k) => k.startsWith('neck1'))).toBe(false)
  })

  it('turns the head alone when there is no neck, and Genesis 8 by its neckUpper', () => {
    expect(headPose({ pitch: 0, yaw: 20, roll: 0 }, { h: { name: 'head', axes: axes(90) } })['h/rotation/y']).toBe(20)
    const g8 = headPose({ pitch: 0, yaw: 20, roll: 0 }, { head: { name: 'head', axes: axes(90) }, neckUpper: { name: 'neckUpper', axes: { 'rotation/y': { min: -90, max: 90 } } } })
    expect(g8['neckUpper/rotation/y']).toBe(8)
    expect('neckUpper/rotation/x' in g8).toBe(false)
  })
})

describe('smoothing', () => {
  it('holds a still value, and the 1€ filter follows a step', () => {
    const f = new OneEuro(1, 0)
    expect(f.filter(0, 0)).toBe(0)
    let v = 0
    for (let i = 1; i <= 30; i++) v = f.filter(1, i / 30)
    expect(v).toBeGreaterThan(0.9)
    expect(v).toBeLessThan(1)
  })

  it('passes values through at 0', () => {
    const s = new Smoother(0, 3)
    expect(s.filter({ a: 0.3 }, 0)).toEqual({ a: 0.3 })
    expect(s.filter({ a: 0.9 }, 0.03)).toEqual({ a: 0.9 })
  })
})

describe('reading the tracker', () => {
  it("drops the tracker's _neutral and names the strongest values", () => {
    const shapes = shapesOf([
      { categoryName: '_neutral', score: 0.9 },
      { categoryName: 'mouthSmileLeft', score: 0.82 },
      { categoryName: 'jawOpen', score: 0.31 },
      { categoryName: 'eyeLookUpLeft', score: 0.5 },
    ])
    expect('_neutral' in shapes).toBe(false)
    expect(strongest(shapes)).toBe('mouth smile left 0.82 · jaw open 0.31')
  })
})

describe('readFaceSettings', () => {
  it('keeps what reads and defaults the rest', () => {
    expect(readFaceSettings(undefined).strength).toBe(1)
    const s = readFaceSettings({ strength: 9, smoothing: 'x', head: false, neutral: { shapes: { jawOpen: 0.2, bad: 'x' }, head: { pitch: 4 }, points: [1, 'x'] }, range: { jawOpen: 2.4, mouthSmileLeft: 1.3 } })
    expect(s.strength).toBe(2)
    expect(s.smoothing).toBe(0.3)
    // the fit's values go past 1
    expect(s.range).toEqual({ jawOpen: 2, mouthSmileLeft: 1.3 })
    expect(s.head).toBe(false)
    expect(s.neutral).toEqual({ shapes: { jawOpen: 0.2 }, head: { pitch: 4, yaw: 0, roll: 0 }, points: null })
    expect(readFaceSettings({ neutral: { shapes: {}, head: null, points: [0.5, -1.25] } }).neutral?.points).toEqual([0.5, -1.25])
  })

  it('forgets a range calibrated before the fit: it measured the network alone', () => {
    expect(readFaceSettings({ reach: { jawOpen: 0.8 } }).range).toBeNull()
  })
})

// Every dial a rig sends is a morph file of that figure's base, by its file's name (the morphs topic's
// channel name): checked against the installed library where there is one
const LIB = join(process.cwd(), 'assets', 'daz', 'data', 'DAZ 3D')
describe.skipIf(!existsSync(join(LIB, 'Genesis 9')))('face dials in the library', () => {
  const stems = (...dirs: string[]) => new Set(dirs.flatMap((d) => (existsSync(join(LIB, d)) ? readdirSync(join(LIB, d)) : [])).filter((f) => f.endsWith('.dsf')).map((f) => f.slice(0, -4)))
  const folders = {
    genesis9: stems('Genesis 9/Base/Morphs/Daz 3D/FACS'),
    'genesis8.1': stems('Genesis 8/Female 8_1/Morphs/Daz 3D/FACS'),
    genesis8: stems('Genesis 8/Female/Morphs/Daz 3D/Base Pose Head'),
  } as const
  for (const rig of Object.keys(folders) as (keyof typeof folders)[])
    it(`${rig}'s dials are its files`, () => {
      expect(FACE_DIALS[rig].map((d) => d.dial).filter((n) => !folders[rig].has(n))).toEqual([])
    })
})
