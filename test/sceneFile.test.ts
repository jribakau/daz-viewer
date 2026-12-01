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

describe('a figure’s Physics mode in a scene file', () => {
  const file = (physics: unknown) =>
    JSON.stringify({ app: 'Figure Viewer', version: SCENE_VERSION, props: [{ id: 'p:1', kind: 'figure', source: { rel: 'People/A.duf' }, figure: { physics } }] })
  const read = (physics: unknown) => parseScene(file(physics)).props[0].figure?.physics
  it('is kept as saved', () => {
    const saved = { on: true, strength: 0.6, parts: { 'Left arm': 0.1 }, gravity: true, letFall: false, physical: { 'lForearmBend/rotation/z': 12.5 } }
    expect(read(saved)).toEqual(saved)
  })
  it('without its switch is dropped, so the figure opens in Skeletal mode', () => {
    for (const p of [undefined, null, true, { strength: 0.5 }, { on: 1 }]) expect(read(p)).toBeUndefined()
  })
  it('loses what it can’t read, and keeps the rest', () => {
    expect(read({ on: true, strength: 'firm', gravity: 'yes', letFall: true, physical: { 'head/rotation/x': 3, 'head/rotation/y': 'a lot', 'head/rotation/z': null } })).toEqual({
      on: true,
      letFall: true,
      physical: { 'head/rotation/x': 3 },
    })
    expect(read({ on: false, physical: [1, 2] })).toEqual({ on: false })
    expect(read({ on: true, parts: { 'Left arm': 0.2, 'Right arm': 'loose' } })).toEqual({ on: true, parts: { 'Left arm': 0.2 } })
    expect(read({ on: true, parts: 0.2 })).toEqual({ on: true })
    // a pin it can't place is left out
    const pin = { bone: 'l_hand', turn: true, at: [1, 2, 3], rotation: [0, 0, 0, 1] }
    expect(read({ on: true, pins: [pin, { bone: 'r_hand', at: [1, 2], rotation: [0, 0, 0, 1] }, { at: [1, 2, 3], rotation: [0, 0, 0, 1] }] })).toEqual({ on: true, pins: [pin] })
    expect(read({ on: true, pins: 'all' })).toEqual({ on: true })
  })
})

describe('a figure’s soft flesh in a scene file', () => {
  const file = (soft: unknown) =>
    JSON.stringify({ app: 'Figure Viewer', version: SCENE_VERSION, props: [{ id: 'p:1', kind: 'figure', source: { rel: 'People/A.duf' }, figure: { soft } }] })
  const read = (soft: unknown) => parseScene(file(soft)).props[0].figure?.soft
  it('is kept as saved', () => {
    expect(read({ on: true, softness: { chest: 0.7, glutes: 0.2 }, damping: 0.5 })).toEqual({ on: true, softness: { chest: 0.7, glutes: 0.2 }, damping: 0.5 })
  })
  it('without its switch is dropped, so it opens off', () => {
    for (const s of [undefined, null, 'on', { damping: 0.3 }, { on: 1 }]) expect(read(s)).toBeUndefined()
  })
  it('loses a part or a number it can’t read, and keeps the rest', () => {
    expect(read({ on: true, softness: { chest: 'lots', nose: 1, belly: 0.4 }, damping: null })).toEqual({ on: true, softness: { belly: 0.4 } })
  })
})

describe('a figure’s soft body in a scene file', () => {
  const file = (secondary: unknown) =>
    JSON.stringify({ app: 'Figure Viewer', version: SCENE_VERSION, props: [{ id: 'p:1', kind: 'figure', source: { rel: 'People/A.duf' }, figure: { secondary } }] })
  const read = (secondary: unknown) => parseScene(file(secondary)).props[0].figure?.secondary
  it('is kept as saved', () => {
    expect(read({ on: true, bounce: 0.7, damping: 0.2 })).toEqual({ on: true, bounce: 0.7, damping: 0.2 })
  })
  it('without its switch is dropped, so it opens off', () => {
    for (const s of [undefined, null, 'on', { bounce: 0.3 }, { on: 1 }]) expect(read(s)).toBeUndefined()
  })
  it('loses a number it can’t read, and keeps the rest', () => {
    expect(read({ on: true, bounce: 'lots', damping: 0.4 })).toEqual({ on: true, damping: 0.4 })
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
  it('keeps self-contact’s switch, and drops one it can’t read', () => {
    expect(read({ on: true, self: false, bulge: 0.3 })).toEqual({ on: true, self: false, bulge: 0.3 })
    expect(read({ on: true, self: 'yes' })).toEqual({ on: true })
  })
})

describe('a figure’s rain in a scene file', () => {
  const file = (rain: unknown) =>
    JSON.stringify({ app: 'Figure Viewer', version: SCENE_VERSION, props: [{ id: 'p:1', kind: 'figure', source: { rel: 'People/A.duf' }, figure: { rain } }] })
  const read = (rain: unknown) => parseScene(file(rain)).props[0].figure?.rain
  it('is kept as saved', () => {
    expect(read({ on: true, amount: 0.8, time: 45, dried: 10, seed: 3 })).toEqual({ on: true, amount: 0.8, time: 45, dried: 10, seed: 3 })
  })
  it('without its switch is dropped, so the skin opens dry', () => {
    for (const r of [undefined, null, 'on', { amount: 0.8 }, { on: 1 }]) expect(read(r)).toBeUndefined()
  })
  it('loses what it can’t read, and keeps the rest', () => {
    expect(read({ on: true, amount: 'lots', time: 20, seed: 1.5 })).toEqual({ on: true, time: 20 })
    expect(read({ on: false, dried: -Infinity, seed: -2 })).toEqual({ on: false })
  })
})

describe('a figure’s animation in a scene file', () => {
  const file = (animation: unknown) =>
    JSON.stringify({ app: 'Figure Viewer', version: SCENE_VERSION, props: [{ id: 'p:1', kind: 'figure', source: { rel: 'People/A.duf' }, figure: { animation } }] })
  const read = (animation: unknown) => parseScene(file(animation)).props[0].figure?.animation
  it('is kept as saved', () => {
    const saved = { rel: 'People/Genesis 8 Female/Poses/Walk.duf', time: 1.25, playing: true, before: { bones: { 'head/rotation/y': 15 }, dials: { 'CTRL Nod': 0 } } }
    expect(read(saved)).toEqual(saved)
    expect(read({ path: 'D:/Animations/Walk.duf' })).toEqual({ path: 'D:/Animations/Walk.duf' })
  })
  it('that doesn’t say which file it is is dropped', () => {
    for (const a of [undefined, null, 'Walk.duf', { time: 1 }, { rel: 3 }]) expect(read(a)).toBeUndefined()
  })
  it('loses what it can’t read, and keeps the rest', () => {
    expect(read({ rel: 'Walk.duf', time: -1, playing: 'yes', before: { bones: { 'head/rotation/y': 'a lot', 'hip/rotation/x': 2 }, dials: 4 } })).toEqual({
      rel: 'Walk.duf',
      before: { bones: { 'hip/rotation/x': 2 } },
    })
    expect(read({ rel: 'Walk.duf', before: 'all' })).toEqual({ rel: 'Walk.duf' })
  })
})

describe('a figure’s dynamic hair in a scene file', () => {
  const file = (dforceHair: unknown) =>
    JSON.stringify({ app: 'Figure Viewer', version: SCENE_VERSION, props: [{ id: 'p:1', kind: 'figure', source: { rel: 'People/A.duf' }, figure: { dforceHair } }] })
  const read = (hair: unknown) => parseScene(file(hair)).props[0].figure?.dforceHair
  it('is kept as saved', () => {
    expect(read({ on: true, stiffness: 1.5, damping: 0.1 })).toEqual({ on: true, stiffness: 1.5, damping: 0.1 })
  })
  it('without its switch is dropped, so it opens off', () => {
    for (const h of [undefined, null, 'on', { stiffness: 1 }, { on: 1 }]) expect(read(h)).toBeUndefined()
  })
  it('loses a number it can’t read and holds one out of range to it', () => {
    expect(read({ on: false, stiffness: 'stiff', damping: 7 })).toEqual({ on: false, damping: 1 })
  })
  it('keeps its drawn and simulated strands, within their ranges', () => {
    expect(read({ on: true, density: 0.35, strands: 2048 })).toEqual({ on: true, density: 0.35, strands: 2048 })
    expect(read({ on: true, density: 0, strands: 100000.4 })).toEqual({ on: true, density: 0.1, strands: 8192 })
  })
  it('keeps its cling to the body, within 0 to 1', () => {
    expect(read({ on: true, cling: 0.7 })).toEqual({ on: true, cling: 0.7 })
    expect(read({ on: true, cling: 3 })).toEqual({ on: true, cling: 1 })
    expect(read({ on: true, cling: 'lots' })).toEqual({ on: true })
  })
  it('from before its strands (protocol 90) opens without them', () => {
    expect(read({ on: true, stiffness: 1, damping: 0.03 })).toEqual({ on: true, stiffness: 1, damping: 0.03 })
  })
})
