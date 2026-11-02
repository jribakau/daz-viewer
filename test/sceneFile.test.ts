import { describe, expect, it } from 'vitest'
import { openStepLabel, sceneSubdivision } from '../src/lib/scene/sceneFile'

describe('a scene file’s Subdivision', () => {
  it('is taken when the Render tab offers it', () => {
    expect([0, 1, 2].map(sceneSubdivision)).toEqual([0, 1, 2])
  })
  it('falls back to the setting for a missing, hand-edited or out-of-range one', () => {
    for (const v of [undefined, null, '2', 1.5, -1, 3, NaN]) expect(sceneSubdivision(v)).toBeNull()
  })
})

describe('the Open step', () => {
  it('is named after the file', () => {
    expect(openStepLabel('Beach.fvscene')).toBe('Open Beach')
  })
})
