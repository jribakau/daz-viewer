import { describe, expect, it } from 'vitest'
import { SCENE_VERSION, openStepLabel, parseScene, sceneSubdivision } from '../src/lib/scene/sceneFile'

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

describe('a figure’s body contact in a scene file', () => {
  const file = (contact: unknown) =>
    JSON.stringify({ app: 'Figure Viewer', version: SCENE_VERSION, props: [{ id: 'p:1', kind: 'figure', source: { rel: 'People/A.duf' }, figure: { contact } }] })
  const read = (contact: unknown) => parseScene(file(contact)).props[0].figure?.contact
  it('is kept as saved', () => {
    expect(read({ on: true, softness: 0.5, bulge: 0.3, reach: 4 })).toEqual({ on: true, softness: 0.5, bulge: 0.3, reach: 4 })
  })
  it('without its switch is dropped, so the figure opens without dents', () => {
    for (const c of [undefined, null, 'on', { bulge: 0.3 }, { on: 'yes' }]) expect(read(c)).toBeUndefined()
  })
  it('loses a hand-edited number it can’t read, and keeps the rest', () => {
    expect(read({ on: false, bulge: 'lots', reach: 4 })).toEqual({ on: false, reach: 4 })
  })
})
