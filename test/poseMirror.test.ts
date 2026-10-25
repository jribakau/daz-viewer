import { describe, expect, it } from 'vitest'
import { counterpart, mirrorPose, mirroredValue } from '../src/lib/poseMirror'

describe('counterpart', () => {
  it('pairs the sides by Genesis 9 and Genesis 8 names, and leaves centre bones alone', () => {
    expect(counterpart('l_thigh')).toBe('r_thigh')
    expect(counterpart('r_forearm')).toBe('l_forearm')
    expect(counterpart('lShldrBend')).toBe('rShldrBend')
    expect(counterpart('rEye')).toBe('lEye')
    expect(counterpart('hip')).toBeNull()
    expect(counterpart('lowerJaw')).toBeNull()
    expect(counterpart('lr')).toBeNull()
  })
})

describe('mirroredValue', () => {
  it('flips rotations about Y and Z and a move along X', () => {
    expect(mirroredValue('rotation', 'x', 30)).toBe(30)
    expect(mirroredValue('rotation', 'y', 30)).toBe(-30)
    expect(mirroredValue('rotation', 'z', -12)).toBe(12)
    expect(mirroredValue('translation', 'x', 4)).toBe(-4)
    expect(mirroredValue('translation', 'y', 4)).toBe(4)
    expect(mirroredValue('scale', 'general', 1.2)).toBe(1.2)
    expect(Object.is(mirroredValue('rotation', 'y', 0), 0)).toBe(true)
  })
})

describe('mirrorPose', () => {
  it('swaps the sides and flips the centre', () => {
    const out = mirrorPose({
      'l_upperarm/rotation/z': 40,
      'r_upperarm/rotation/z': -10,
      'l_upperarm/rotation/x': 5,
      'r_upperarm/rotation/x': 0,
      'hip/rotation/y': 15,
      'hip/translation/x': 3,
      'head/rotation/x': 8,
    })
    expect(out).toEqual({
      'r_upperarm/rotation/z': -40,
      'l_upperarm/rotation/z': 10,
      'r_upperarm/rotation/x': 5,
      'l_upperarm/rotation/x': 0,
      'hip/rotation/y': -15,
      'hip/translation/x': -3,
      'head/rotation/x': 8,
    })
  })

  it('keeps a side bone in place when the figure has no counterpart channel', () => {
    expect(mirrorPose({ 'lPectoral/rotation/y': 6 })).toEqual({ 'lPectoral/rotation/y': -6 })
  })

  it('mirrored twice is the pose again', () => {
    const pose = { 'lThighBend/rotation/x': -30, 'rThighBend/rotation/x': 10, 'lThighBend/rotation/z': 7, 'rThighBend/rotation/z': 0, 'chestUpper/rotation/y': 9 }
    expect(mirrorPose(mirrorPose(pose))).toEqual(pose)
  })
})
