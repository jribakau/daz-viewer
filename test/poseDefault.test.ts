import { describe, expect, it } from 'vitest'
import { defaultPose } from '../src/lib/poseDefault'

const axis = (kind: 'rotation' | 'translation' | 'scale', value: number, min = -180, max = 180) => ({ kind, value, min, max })

describe('defaultPose', () => {
  it('straightens every bone but the root, scales back to 1, and sends only what moves', () => {
    const v = defaultPose({
      root: { group: 'Figure', axes: { 'translation/x': axis('translation', 40), 'rotation/y': axis('rotation', 90) } },
      hip: { group: 'Torso', axes: { 'translation/y': axis('translation', -12), 'rotation/x': axis('rotation', 0) } },
      l_forearm: { group: 'Left arm', axes: { 'rotation/z': axis('rotation', 35), 'scale/general': axis('scale', 1.2, 0, 3) } },
      head: { group: 'Head & neck', axes: { 'rotation/y': axis('rotation', 0) } },
    })
    expect(v).toEqual({ 'hip/translation/y': 0, 'l_forearm/rotation/z': 0, 'l_forearm/scale/general': 1 })
  })

  it("keeps a bone's straight value within its limits", () => {
    expect(defaultPose({ knee: { group: 'Left leg', axes: { 'rotation/x': axis('rotation', 60, 5, 150) } } })).toEqual({ 'knee/rotation/x': 5 })
  })

  it('is empty when the figure already stands in its default pose', () => {
    expect(defaultPose({ hip: { group: 'Torso', axes: { 'rotation/x': axis('rotation', 0), 'scale/general': axis('scale', 1, 0, 3) } } })).toEqual({})
  })
})
