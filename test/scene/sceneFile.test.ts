// The scene file: a file this version reads is filled in where sections are absent, and one it
// can't read is refused with a reason, a one-figure file from before the scene of props among them.

import { describe, expect, it } from 'vitest'
import { existsSync, readFileSync } from 'node:fs'
import { parseScene, SCENE_VERSION } from '../../src/lib/scene/sceneFile'

const file = (props: unknown[], extra: Record<string, unknown> = {}) => JSON.stringify({ version: SCENE_VERSION, app: 'Figure Viewer', props, ...extra })

describe('the kinds of version 3', () => {
  it('reads each kind, a group without a file, and drops one it does not know', () => {
    const s = parseScene(
      file([
        { id: 'p:1', kind: 'character', source: { rel: 'People/A.duf', path: null, format: 'duf' }, figure: {} },
        { id: 'p:2', kind: 'set', source: { rel: 'Environments/XI CAS.duf', path: null, format: 'duf' }, figure: {} },
        { id: 'p:3', kind: 'vehicle', source: { rel: 'Vehicles/Car.duf', path: null, format: 'duf' }, figure: {} },
        { id: 'p:4', kind: 'group', name: 'Lights' },
        { id: 'p:5', kind: 'spaceship', source: { rel: 'x.duf', path: null, format: 'duf' } },
      ]),
    )
    expect(s.props.map((p) => p.kind)).toEqual(['character', 'set', 'vehicle', 'group'])
  })

  it('refuses a DAZ kind that does not say which file it is', () => {
    expect(() => parseScene(file([{ id: 'p:1', kind: 'prop', name: 'Chair' }]))).toThrow(/Chair doesn't say which file/)
  })

  it("keeps a prop's node edits that read, and leaves out the rest", () => {
    const s = parseScene(
      file([
        {
          id: 'p:1',
          kind: 'set',
          source: { rel: 'Environments/XI CAS.duf', path: null, format: 'duf' },
          figure: {},
          nodes: {
            '4': { visible: false },
            '7': { transform: { t: [0, 1, 0], r: [0, 0, 0, 1], s: [1, 1, 1] } },
            '9': { transform: { t: [0, 1] } },
            '11': { offCamera: true },
            '12': { offCamera: false },
            '13': { offCamera: 'yes' },
            wall: { visible: false },
          },
        },
      ]),
    )
    expect(s.props[0].nodes).toEqual({ '4': { visible: false }, '7': { transform: { t: [0, 1, 0], r: [0, 0, 0, 1], s: [1, 1, 1] } }, '11': { offCamera: true } })
  })

  it('keeps a prop hidden from the camera alone, and says nothing of one the camera sees', () => {
    const source = { rel: 'Props/Softbox.duf', path: null, format: 'duf' }
    const s = parseScene(
      file([
        { id: 'p:1', kind: 'prop', name: 'Softbox', source, figure: {}, offCamera: true },
        { id: 'p:2', kind: 'prop', name: 'Chair', source, figure: {}, offCamera: false },
        { id: 'p:3', kind: 'prop', name: 'Table', source, figure: {}, offCamera: 1 },
      ]),
    )
    expect(s.props.map((p) => p.offCamera)).toEqual([true, undefined, undefined])
    expect(s.props.every((p) => p.visible)).toBe(true)
  })

  it('reads a version 2 file, whose DAZ objects say "figure"', () => {
    const s = parseScene(JSON.stringify({ version: 2, app: 'Figure Viewer', props: [{ id: 'p:1', kind: 'figure', source: { rel: 'Props/Chair.duf', path: null, format: 'duf' }, figure: {} }] }))
    expect(s.props[0].kind).toBe('figure')
    expect(s.props[0].figure?.worn).toEqual([])
  })
})

describe('parseScene', () => {
  it('reads a current file and fills what a prop leaves out', () => {
    const s = parseScene(
      file([
        { id: 'p:1', kind: 'figure', name: 'Victoria', source: { rel: 'People/Genesis 9/Genesis 9.duf', path: null, format: 'duf' }, figure: {} },
        { id: 'p:2', kind: 'camera', parent: 'p:1', transform: { t: [0, 1.6, 3] } },
      ]),
    )
    expect(s.props).toHaveLength(2)
    const [fig, cam] = s.props
    expect(fig.figure).toEqual({ worn: [], morphs: {}, pose: [], materials: {}, materialPresets: [] })
    expect(fig.transform).toEqual({ t: [0, 0, 0], r: [0, 0, 0, 1], s: [1, 1, 1] })
    expect(fig.visible).toBe(true)
    expect(cam.name).toBe('camera')
    expect(cam.parent).toBe('p:1')
    expect(cam.transform.t).toEqual([0, 1.6, 3])
  })

  it("keeps the bone a prop rides on, and drops one that doesn't read or has no parent to be on", () => {
    const fig = { id: 'p:1', kind: 'figure', name: 'V', source: { rel: 'v.duf', path: null, format: 'duf' }, figure: {} }
    const s = parseScene(
      file([
        fig,
        { id: 'p:2', kind: 'model', source: { path: 'C:/hat.glb', rel: null, format: 'glb' }, parent: 'p:1', bone: 'head' },
        { id: 'p:3', kind: 'light', parent: 'p:1', bone: 7 },
        { id: 'p:4', kind: 'light', parent: 'p:9', bone: 'head' },
      ]),
    )
    expect(s.props.map((p) => p.bone)).toEqual([undefined, 'head', undefined, undefined])
  })

  it('keeps live cloth on the GPU and settles a scene saved with it on the CPU, which is not offered', () => {
    const s = parseScene(
      file([
        { id: 'p:1', kind: 'figure', name: 'A', source: { rel: 'a.duf', path: null, format: 'duf' }, figure: { dforce: true, dforceMode: 'live' } },
        { id: 'p:2', kind: 'figure', name: 'B', source: { rel: 'b.duf', path: null, format: 'duf' }, figure: { dforce: true, dforceMode: 'gpu' } },
      ]),
    )
    expect(s.props[0].figure).toMatchObject({ dforce: true })
    expect(s.props[0].figure).not.toHaveProperty('dforceMode')
    expect(s.props[1].figure).toMatchObject({ dforce: true, dforceMode: 'gpu' })
  })

  it("keeps a figure's collision and dForce switches and the dForce mode when they read, and drops them when they do not", () => {
    const s = parseScene(
      file([
        { id: 'p:1', kind: 'figure', name: 'A', source: { rel: 'a.duf', path: null, format: 'duf' }, figure: { collision: false, dforce: true, dforceMode: 'settle' } },
        { id: 'p:2', kind: 'figure', name: 'B', source: { rel: 'b.duf', path: null, format: 'duf' }, figure: { collision: 'no', dforce: 'yes', dforceMode: 'fast' } },
      ]),
    )
    expect(s.props[0].figure).toMatchObject({ collision: false, dforce: true, dforceMode: 'settle' })
    expect(s.props[1].figure).not.toHaveProperty('collision')
    expect(s.props[1].figure).not.toHaveProperty('dforce')
    expect(s.props[1].figure).not.toHaveProperty('dforceMode')
  })

  it("keeps a figure's light cloth switch when it reads, and drops it when it does not or is absent (a file from before it)", () => {
    const s = parseScene(
      file([
        { id: 'p:1', kind: 'figure', name: 'A', source: { rel: 'a.duf', path: null, format: 'duf' }, figure: { dforce: true, dforceLight: true } },
        { id: 'p:2', kind: 'figure', name: 'B', source: { rel: 'b.duf', path: null, format: 'duf' }, figure: { dforce: true, dforceLight: false } },
        { id: 'p:3', kind: 'figure', name: 'C', source: { rel: 'c.duf', path: null, format: 'duf' }, figure: { dforce: true, dforceLight: 'yes' } },
        { id: 'p:4', kind: 'figure', name: 'D', source: { rel: 'd.duf', path: null, format: 'duf' }, figure: { dforce: true } },
      ]),
    )
    expect(s.props[0].figure).toMatchObject({ dforceLight: true })
    expect(s.props[1].figure).toMatchObject({ dforceLight: false })
    expect(s.props[2].figure).not.toHaveProperty('dforceLight')
    expect(s.props[3].figure).not.toHaveProperty('dforceLight')
  })

  it("keeps a figure's chosen eyes, a preset or the character's own, and drops them when they do not read", () => {
    const fig = (id: string, eyes: unknown) => ({ id, kind: 'figure', name: id, source: { rel: `${id}.duf`, path: null, format: 'duf' }, figure: { eyes } })
    const s = parseScene(file([fig('p:1', 'People/Genesis 9/Eyes Blue.duf'), fig('p:2', null), fig('p:3', 4), fig('p:4', { rel: 'x.duf' }), { ...fig('p:5', 0), figure: {} }]))
    expect(s.props[0].figure!.eyes).toBe('People/Genesis 9/Eyes Blue.duf')
    expect(s.props[1].figure!.eyes).toBeNull()
    for (const p of s.props.slice(2)) expect(p.figure, p.id).not.toHaveProperty('eyes')
  })

  it("keeps a figure's chosen skin and makeup the way it keeps its eyes", () => {
    const fig = (id: string, skin: unknown, makeup: unknown) => ({ id, kind: 'figure', name: id, source: { rel: `${id}.duf`, path: null, format: 'duf' }, figure: { skin, makeup } })
    const s = parseScene(file([fig('p:1', 'Skin A.duf', null), fig('p:2', 3, { rel: 'x' }), { ...fig('p:3', 0, 0), figure: {} }]))
    expect(s.props[0].figure).toMatchObject({ skin: 'Skin A.duf', makeup: null })
    for (const p of s.props.slice(1)) {
      expect(p.figure, p.id).not.toHaveProperty('skin')
      expect(p.figure, p.id).not.toHaveProperty('makeup')
    }
  })

  it("keeps a worn item's colour, a preset or its own, and drops one that does not read", () => {
    const worn = [
      { rel: 'Hair/A.duf', visible: true, label: 'A', color: 'Hair/A Blonde.duf' },
      { rel: 'Hair/B.duf', visible: true, label: 'B', color: null },
      { rel: 'Hair/C.duf', visible: true, label: 'C', color: 7 },
      { rel: 'Hair/D.duf', visible: true, label: 'D' },
    ]
    const s = parseScene(file([{ id: 'p:1', kind: 'figure', name: 'p:1', source: { rel: 'p.duf', path: null, format: 'duf' }, figure: { worn } }]))
    const w = s.props[0].figure!.worn
    expect(w[0].color).toBe('Hair/A Blonde.duf')
    expect(w[1].color).toBeNull()
    expect(w[2]).not.toHaveProperty('color')
    expect(w[3]).not.toHaveProperty('color')
  })

  it("keeps a worn item's key and the presets over a chosen skin, and drops what does not read", () => {
    const worn = [
      { rel: 'A.duf', visible: true, label: 'A', key: 'w3.1' },
      { rel: 'B.duf', visible: true, label: 'B', key: 7 },
    ]
    const figure = { worn, materialPresetsOver: ['Tint.duf', 3] }
    const s = parseScene(file([{ id: 'p:1', kind: 'figure', name: 'p:1', source: { rel: 'p.duf', path: null, format: 'duf' }, figure }]))
    const f = s.props[0].figure!
    expect(f.worn[0].key).toBe('w3.1')
    expect(f.worn[1]).not.toHaveProperty('key')
    expect(f.materialPresetsOver).toEqual(['Tint.duf'])
    const none = parseScene(file([{ id: 'p:1', kind: 'figure', name: 'p:1', source: { rel: 'p.duf', path: null, format: 'duf' }, figure: { materialPresetsOver: 'x' } }]))
    expect(none.props[0].figure).not.toHaveProperty('materialPresetsOver')
  })

  it("keeps a figure's tattoos and drops what does not read", () => {
    const tattoos = [{ rel: 'Arm.duf', on: false, opacity: 0.5 }, { rel: 3 }, null, { on: true }]
    const s = parseScene(file([{ id: 'p:1', kind: 'figure', name: 'p:1', source: { rel: 'p.duf', path: null, format: 'duf' }, figure: { tattoos } }]))
    expect(s.props[0].figure!.tattoos).toEqual([{ rel: 'Arm.duf', on: false, opacity: 0.5 }])
    const none = parseScene(file([{ id: 'p:1', kind: 'figure', name: 'p:1', source: { rel: 'p.duf', path: null, format: 'duf' }, figure: { tattoos: 'x' } }]))
    expect(none.props[0].figure).not.toHaveProperty('tattoos')
  })

  it("keeps the shaders chosen for a figure's surfaces and drops what does not read", () => {
    const shaders = { Shirt: { rel: 'Gold.duf', options: ['Tile.duf'] } }
    const s = parseScene(file([{ id: 'p:1', kind: 'figure', name: 'p:1', source: { rel: 'p.duf', path: null, format: 'duf' }, figure: { shaders } }]))
    expect(s.props[0].figure!.shaders).toEqual(shaders)
    const none = parseScene(file([{ id: 'p:1', kind: 'figure', name: 'p:1', source: { rel: 'p.duf', path: null, format: 'duf' }, figure: { shaders: 'x' } }]))
    expect(none.props[0].figure).not.toHaveProperty('shaders')
  })

  it('keeps how skin tight a worn item was made, and drops what does not read', () => {
    const worn = [
      { rel: 'A.duf', visible: true, label: 'A', tight: 0.5 },
      { rel: 'B.duf', visible: true, label: 'B', tight: 'very' },
      { rel: 'C.duf', visible: true, label: 'C' },
    ]
    const s = parseScene(file([{ id: 'p:1', kind: 'figure', name: 'p:1', source: { rel: 'p.duf', path: null, format: 'duf' }, figure: { worn } }]))
    const w = s.props[0].figure!.worn
    expect(w[0].tight).toBe(0.5)
    expect(w[1]).not.toHaveProperty('tight')
    expect(w[2]).not.toHaveProperty('tight')
  })

  it('leaves out what it cannot read and lets go of a parent that is not there', () => {
    const s = parseScene(
      file([{ id: 'p:1', kind: 'light', parent: 'p:9' }, { id: 'p:2', kind: 'spaceship' }, 'nonsense'], {
        view: { active: 'p:7', free: { position: [0, 1, 3], target: [0, 1, 0], lens: { focalLength: 50 } } },
      }),
    )
    expect(s.props.map((p) => p.id)).toEqual(['p:1'])
    expect(s.props[0].parent).toBeNull()
    expect(s.view.active).toBeNull()
  })

  it('wants the file of every figure and model', () => {
    expect(() => parseScene(file([{ id: 'p:1', kind: 'model', name: 'Chair' }]))).toThrow(/Chair/)
  })

  it('refuses other files with a reason', () => {
    expect(() => parseScene('not json')).toThrow(/JSON/)
    expect(() => parseScene('{"asset":{"version":"2.0"}}')).toThrow(/not a Figure Viewer scene/)
    expect(() => parseScene(JSON.stringify({ version: 99, app: 'Figure Viewer', props: [] }))).toThrow(/version 99/)
  })

  it('refuses a one-figure file from before props', () => {
    expect(() => parseScene(JSON.stringify({ version: 1, app: 'Figure Viewer', model: { rel: 'x.duf' } }))).toThrow(/older Figure Viewer/)
    expect(() => parseScene(JSON.stringify({ model: { rel: 'x.duf' } }))).toThrow(/older Figure Viewer/)
  })

  // samples/ is the owner's own folder, not in the repo
  it.skipIf(!existsSync('samples/materialTest.fvscene'))('reads the material test scene, written by hand', () => {
    const s = parseScene(readFileSync('samples/materialTest.fvscene', 'utf-8'))
    expect(s.props.map((p) => p.name)).toEqual(['CJ Evangeline', 'Polina 9', 'Leyla 9', 'Addy Florence'])
    expect(s.props.every((p) => p.figure && p.figure.worn.length === 4)).toBe(true)
    expect(s.view?.active).toBeNull()
  })
})
