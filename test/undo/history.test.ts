import { beforeEach, describe, expect, it, vi } from 'vitest'

// The renderer client, the app and the scene-file helpers as the recorder sees them.
const sent: { name: string; args: Record<string, unknown>; record?: boolean }[] = []
const fake = vi.hoisted(() => ({
  native: {
    base: 'http://x',
    history: true,
    figure: null as string | null,
    props: [] as Record<string, unknown>[],
    topics: {} as Record<string, unknown>,
    beforeEdit: null as null | ((name: string, args: Record<string, unknown>) => Promise<unknown>),
    onHistoryReset: null as null | (() => void),
    onHistoryRemap: null as null | ((ids: Map<string, string>) => void),
    sceneLost: false,
    prop(id: string | null) {
      return (this.props as { id: string }[]).find((p) => p.id === id) ?? null
    },
    cmd: vi.fn(),
    waitJob: vi.fn(),
  },
  restoreProp: vi.fn(),
  recordProp: vi.fn(),
}))
vi.mock('../../src/lib/state/native.svelte', () => ({ native: fake.native }))
vi.mock('../../src/lib/state/app.svelte', () => ({ app: { tab: 'scene', notify: vi.fn(), settings: { rendererUndo: false } } }))
vi.mock('../../src/lib/native/scene', () => ({ recordProp: fake.recordProp, restoreProp: fake.restoreProp }))

import { installHistory, redo, undo, undoHistory } from '../../src/lib/undo/history.svelte'
import { app } from '../../src/lib/state/app.svelte'

const native = fake.native

/** Sends a command as the app would: the recorder looks first, then the answer comes. */
async function edit(name: string, args: Record<string, unknown>, result: unknown = { ok: true }) {
  const after = (await native.beforeEdit!(name, args)) as ((r: unknown) => void) | undefined
  after?.(result)
}

const prop = (id: string, t: number[] = [0, 0, 0], extra: Record<string, unknown> = {}) => ({
  id,
  kind: 'model',
  name: `Model ${id}`,
  parent: null,
  visible: true,
  order: 0,
  transform: { t, r: [0, 0, 0, 1], e: [0, 0, 0], s: [1, 1, 1] },
  ...extra,
})

beforeEach(() => {
  sent.length = 0
  native.props = []
  native.topics = {}
  native.figure = null
  native.cmd.mockReset()
  native.cmd.mockImplementation(async (name: string, args: Record<string, unknown>, opts?: { record?: boolean }) => {
    sent.push({ name, args, record: opts?.record })
    return { ok: true }
  })
  installHistory()
  native.onHistoryReset!()
})

describe('undo history', () => {
  it('puts a moved prop back, and moves it again on redo', async () => {
    native.props = [prop('p:1', [0, 0, 0])]
    await edit('prop.set', { prop: 'p:1', transform: { t: [1, 2, 3] } })
    expect(undoHistory.undo).toBe('Move Model p:1')
    await undo()
    expect(sent).toEqual([{ name: 'prop.set', args: { prop: 'p:1', transform: { t: [0, 0, 0], r: [0, 0, 0, 1], s: [1, 1, 1] } }, record: false }])
    await redo()
    expect(sent[1]).toEqual({ name: 'prop.set', args: { prop: 'p:1', transform: { t: [1, 2, 3] } }, record: false })
  })

  it('makes one step of a slider drag', async () => {
    native.props = [prop('p:1', [0, 0, 0], { kind: 'light', light: { type: 'point', intensity: 10, radius: 0.1, color: '#fff', inner: 0, outer: 1 } })]
    for (const v of [20, 30, 40]) await edit('prop.set', { prop: 'p:1', light: { intensity: v } })
    await undo()
    expect(sent).toEqual([{ name: 'prop.set', args: { prop: 'p:1', light: { intensity: 10 } }, record: false }])
    expect(undoHistory.undo).toBeNull()
  })

  it('puts the old parent back before the old place under it', async () => {
    native.props = [prop('p:1'), prop('p:2', [5, 0, 0])]
    await edit('prop.set', { prop: 'p:2', parent: 'p:1' })
    await undo()
    expect(sent.map((s) => s.args)).toEqual([
      { prop: 'p:2', parent: null },
      { prop: 'p:2', transform: { t: [5, 0, 0], r: [0, 0, 0, 1], s: [1, 1, 1] } },
    ])
  })

  it('sets morphs back to what they were', async () => {
    native.topics['morphs/p:1'] = { channels: { Tone: { value: 0.2, label: 'Body Tone' } } }
    await edit('morph.set', { figure: 'p:1', values: { Tone: 0.8 } })
    expect(undoHistory.undo).toBe('Morph Body Tone')
    await undo()
    expect(sent[0]).toEqual({ name: 'morph.set', args: { figure: 'p:1', values: { Tone: 0.2 } }, record: false })
  })

  it('a removed prop comes back, and what refers to it follows its new id', async () => {
    native.props = [prop('p:1', [1, 0, 0])]
    fake.recordProp.mockResolvedValue({ id: 'p:1', kind: 'model', name: 'Model p:1', parent: null, visible: true, transform: { t: [1, 0, 0], r: [0, 0, 0, 1], s: [1, 1, 1] } })
    fake.restoreProp.mockResolvedValue('p:7')
    // an edit before the removal, which undo will reach after putting the prop back
    await edit('prop.set', { prop: 'p:1', name: 'Fox' })
    await edit('prop.remove', { prop: 'p:1' })
    expect(undoHistory.undo).toBe('Remove Model p:1')
    await undo()
    expect(fake.restoreProp).toHaveBeenCalled()
    await undo()
    // the rename's undo goes to the prop as it is now
    expect(sent.at(-1)).toEqual({ name: 'prop.set', args: { prop: 'p:7', name: 'Model p:1' }, record: false })
  })

  it('names a whole-pose edit by its label and puts every channel back', async () => {
    native.topics['pose/p:1'] = { bones: { l_thigh: { axes: { 'rotation/x': { value: -30 } } }, r_thigh: { axes: { 'rotation/x': { value: 0 } } } } }
    await edit('pose.set', { figure: 'p:1', values: { 'r_thigh/rotation/x': -30, 'l_thigh/rotation/x': 0 }, label: 'Mirror pose' })
    expect(undoHistory.undo).toBe('Mirror pose')
    await undo()
    expect(sent[0].name).toBe('pose.set')
    expect(sent[0].args.values).toEqual({ 'l_thigh/rotation/x': -30, 'r_thigh/rotation/x': 0 })
  })

  it('keeps two mirrors in a row as two steps', async () => {
    native.topics['pose/p:1'] = { bones: { l_thigh: { axes: { 'rotation/x': { value: -30 } } }, r_thigh: { axes: { 'rotation/x': { value: 0 } } } } }
    const args = { figure: 'p:1', values: { 'r_thigh/rotation/x': -30, 'l_thigh/rotation/x': 0 }, label: 'Mirror pose' }
    await edit('pose.set', args)
    await edit('pose.set', args)
    await undo()
    expect(undoHistory.undo).toBe('Mirror pose')
  })

  it('carries on into a recovered scene, whose props answer to their new ids', async () => {
    native.props = [prop('p:1', [0, 0, 0])]
    await edit('prop.set', { prop: 'p:1', transform: { t: [1, 2, 3] } })
    native.onHistoryRemap!(new Map([['p:1', 'p:4']]))
    await undo()
    expect(sent[0].args.prop).toBe('p:4')
  })

  it('maps a recovered scene once, though its ids are the old ones swapped, and drops a step whose prop it lacks', async () => {
    native.props = [prop('p:1', [0, 0, 0]), prop('p:2', [5, 0, 0]), prop('p:3', [9, 0, 0])]
    await edit('prop.set', { prop: 'p:1', transform: { t: [1, 0, 0] } })
    await edit('prop.set', { prop: 'p:2', transform: { t: [6, 0, 0] } })
    // added after the copy was made: the copy lacks it, and the new renderer has a p:3 of its own
    await edit('prop.set', { prop: 'p:3', transform: { t: [8, 0, 0] } })
    native.onHistoryRemap!(new Map([['p:1', 'p:2'], ['p:2', 'p:1']]))
    native.props = [prop('p:1', [6, 0, 0]), prop('p:2', [1, 0, 0]), prop('p:3', [0, 7, 0])]
    // after the recovery, an edit of the new renderer's p:1
    await edit('prop.set', { prop: 'p:1', visible: false })
    await undo()
    await undo()
    await undo()
    await undo()
    expect(sent.map((s) => s.args.prop)).toEqual(['p:1', 'p:1', 'p:2'])
    expect(sent[1].args.transform).toEqual({ t: [5, 0, 0], r: [0, 0, 0, 1], s: [1, 1, 1] })
    expect(app.notify).toHaveBeenCalledWith(expect.stringContaining('not in the recovered scene'), 'error')
  })

  it('waits while a crash has the scene, and keeps the step for the copy', async () => {
    native.props = [prop('p:1', [0, 0, 0])]
    await edit('prop.set', { prop: 'p:1', transform: { t: [1, 2, 3] } })
    ;(native as unknown as { sceneLost: boolean }).sceneLost = true
    try {
      await undo()
      expect(sent).toEqual([])
      expect(undoHistory.undo).toBe('Move Model p:1')
    } finally {
      ;(native as unknown as { sceneLost: boolean }).sceneLost = false
    }
  })

  it('New starts the history again', async () => {
    native.props = [prop('p:1')]
    await edit('prop.set', { prop: 'p:1', visible: false })
    expect(undoHistory.undo).toBe('Hide Model p:1')
    await edit('scene.clear', {})
    expect(undoHistory.undo).toBeNull()
  })
})

describe('eyes and material colours', () => {
  const eyeItem = (name: string, values: Record<string, unknown>, edited: string[] = []) => ({ name, kind: 'eye', values, edited, eye: { iris: true, sclera: true, baked: true } })
  const materialsTopic = (eyes: Record<string, unknown>, items: Record<string, unknown>) => ({ eyes: { own: [], ready: true, surfaces: ['m:1', 'm:2'], ...eyes }, items })
  const job = (n: number) => ({ job: n })
  const settled = () => new Promise((r) => setTimeout(r, 0))

  beforeEach(() => {
    native.waitJob.mockReset()
    native.waitJob.mockResolvedValue({ state: 'done' })
    native.cmd.mockImplementation(async (name: string, args: Record<string, unknown>, opts?: { record?: boolean }) => {
      sent.push({ name, args, record: opts?.record })
      return name === 'material.eyes' ? job(9) : { ok: true }
    })
  })

  it('puts the eyes before back, then the eye edits the swap cleared; redo swaps again', async () => {
    native.topics['materials/p:1'] = materialsTopic(
      { rel: 'People/Genesis 9/Eyes A.duf' },
      {
        'm:1': eyeItem('Eye Left', { color: '#ffffff', irisColor: '#3f6fa8', irisStrength: 0.8 }, ['irisColor', 'irisStrength']),
        'm:2': eyeItem('Eye Right', { color: '#ffffff' }),
        'm:3': { name: 'Skin', kind: 'skin', values: { color: '#ff0000' }, edited: ['color'] },
      },
    )
    await edit('material.eyes', { prop: 'p:1', rel: 'People\\Genesis 9\\Eyes B.duf' }, job(5))
    await settled()
    expect(undoHistory.undo).toBe('Eyes: Eyes B')
    await undo()
    expect(sent).toEqual([
      { name: 'material.eyes', args: { prop: 'p:1', rel: 'People/Genesis 9/Eyes A.duf' }, record: false },
      { name: 'material.set', args: { prop: 'p:1', material: ['m:1'], values: { irisColor: '#3f6fa8', irisStrength: 0.8 } }, record: false },
    ])
    expect(native.waitJob).toHaveBeenCalledWith(9)
    sent.length = 0
    await redo()
    expect(sent).toEqual([{ name: 'material.eyes', args: { prop: 'p:1', rel: 'People\\Genesis 9\\Eyes B.duf' }, record: false }])
  })

  it("goes back to the character's own, and to the eye part of a mixed preset", async () => {
    native.topics['materials/p:1'] = materialsTopic({}, { 'm:1': eyeItem('Eye Left', {}) })
    await edit('material.eyes', { prop: 'p:1', rel: 'b.duf' }, job(5))
    await settled()
    await undo()
    expect(sent[0]).toEqual({ name: 'material.eyes', args: { prop: 'p:1', rel: null }, record: false })

    sent.length = 0
    native.topics['materials/p:1'] = materialsTopic({ preset: 'Addy Skin.duf' }, { 'm:1': eyeItem('Eye Left', {}) })
    await edit('material.eyes', { prop: 'p:1', rel: null }, job(6))
    await settled()
    expect(undoHistory.undo).toBe("Eyes: character's own")
    await undo()
    expect(sent[0]).toEqual({ name: 'material.eyes', args: { prop: 'p:1', rel: 'Addy Skin.duf' }, record: false })
  })

  it('keeps no step for a swap the renderer refused', async () => {
    native.topics['materials/p:1'] = materialsTopic({ rel: 'a.duf' }, {})
    native.waitJob.mockRejectedValue(new Error("None of Chair's surfaces are this figure's eyes"))
    await edit('material.eyes', { prop: 'p:1', rel: 'b.duf' }, job(5))
    await settled()
    expect(undoHistory.undo).toBeNull()
  })

  it('makes one step of three iris colours in a row, which resets a surface nobody had edited', async () => {
    native.topics['materials/p:1'] = materialsTopic({}, { 'm:1': eyeItem('Eye Left', { color: '#ffffff', irisStrength: 1 }), 'm:2': eyeItem('Eye Right', { color: '#ffffff', irisStrength: 1 }) })
    for (const c of ['#3f6fa8', '#4f7a3a', '#6b4226']) await edit('material.set', { prop: 'p:1', material: ['m:1', 'm:2'], values: { irisColor: c } })
    expect(undoHistory.undo).toBe('Material Eye Left and 1 more')
    await undo()
    expect(sent).toEqual([
      { name: 'material.reset', args: { prop: 'p:1', material: ['m:1'] }, record: false },
      { name: 'material.reset', args: { prop: 'p:1', material: ['m:2'] }, record: false },
    ])
    expect(undoHistory.undo).toBeNull()
  })

  it('undoes the first iris colour on an edited surface to null, which a patch had left out', async () => {
    // the topic dropped `irisColor: null`, as a patch does
    native.topics['materials/p:1'] = materialsTopic({}, { 'm:1': eyeItem('Eye Left', { color: '#ff8080', irisStrength: 1 }, ['color']) })
    await edit('material.set', { prop: 'p:1', material: ['m:1'], values: { irisColor: '#3f6fa8' } })
    await undo()
    expect(sent).toEqual([{ name: 'material.set', args: { prop: 'p:1', material: ['m:1'], values: { irisColor: null } }, record: false }])
  })

  it('undoes a preset that changed the eyes with the eyes first, leaving their surfaces to them', async () => {
    vi.useFakeTimers({ toFake: ['setTimeout'] })
    try {
      const before = materialsTopic(
        { rel: 'Eyes A.duf' },
        {
          'm:1': eyeItem('Eye Left', { color: '#ffffff' }),
          'm:3': { name: 'Skin', kind: 'skin', values: { color: '#ff0000' }, edited: [] },
        },
      )
      native.topics['materials/p:1'] = before
      // the preset opened (File > Open) went to the eyes and also coloured the skin
      native.waitJob.mockImplementation(async () => {
        native.topics['materials/p:1'] = materialsTopic(
          { rel: 'Eyes B.duf' },
          {
            'm:1': eyeItem('Eye Left', { color: '#eeeeee' }),
            'm:3': { name: 'Skin', kind: 'skin', values: { color: '#00ff00' }, edited: [] },
          },
        )
        return { state: 'done' }
      })
      await edit('load', { rel: 'Eyes B.duf', prop: 'p:1' }, job(3))
      await vi.advanceTimersByTimeAsync(500)
      expect(undoHistory.undo).toBe('Apply Eyes B')
      native.waitJob.mockResolvedValue({ state: 'done' })
      await undo()
      expect(sent).toEqual([
        { name: 'material.eyes', args: { prop: 'p:1', rel: 'Eyes A.duf' }, record: false },
        { name: 'material.set', args: { prop: 'p:1', material: ['m:3'], values: { color: '#ff0000' } }, record: false },
      ])
    } finally {
      vi.useRealTimers()
    }
  })

  /** A preset opened over eyes whose iris was coloured: the eyes go to Eyes B, the skin to green. */
  async function loadOverColouredIris() {
    native.topics['materials/p:1'] = materialsTopic(
      { rel: 'Eyes A.duf' },
      {
        'm:1': eyeItem('Eye Left', { color: '#ffffff', irisColor: '#3f6fa8' }, ['irisColor']),
        'm:3': { name: 'Skin', kind: 'skin', values: { color: '#ff0000' }, edited: [] },
      },
    )
    native.waitJob.mockImplementation(async () => {
      native.topics['materials/p:1'] = materialsTopic(
        { rel: 'Eyes B.duf' },
        {
          'm:1': eyeItem('Eye Left', { color: '#eeeeee' }),
          'm:3': { name: 'Skin', kind: 'skin', values: { color: '#00ff00' }, edited: [] },
        },
      )
      return { state: 'done' }
    })
    await edit('load', { rel: 'Eyes B.duf', prop: 'p:1' }, job(3))
    await vi.advanceTimersByTimeAsync(500)
  }

  it('undoes a preset that changed the eyes back to the eyes before and the iris colour they had', async () => {
    vi.useFakeTimers({ toFake: ['setTimeout'] })
    try {
      await loadOverColouredIris()
      native.waitJob.mockResolvedValue({ state: 'done' })
      await undo()
      expect(sent).toEqual([
        { name: 'material.eyes', args: { prop: 'p:1', rel: 'Eyes A.duf' }, record: false },
        { name: 'material.set', args: { prop: 'p:1', material: ['m:3'], values: { color: '#ff0000' } }, record: false },
        { name: 'material.set', args: { prop: 'p:1', material: ['m:1'], values: { irisColor: '#3f6fa8' } }, record: false },
      ])
    } finally {
      vi.useRealTimers()
    }
  })

  it('undoes the rest of a preset when its eyes cannot go back, and says so', async () => {
    vi.useFakeTimers({ toFake: ['setTimeout'] })
    try {
      await loadOverColouredIris()
      native.waitJob.mockRejectedValue(new Error('Eyes A.duf is not in the library'))
      vi.mocked(app.notify).mockClear()
      await undo()
      // the eye surfaces get the values back that the eyes could not
      expect(sent.slice(1)).toEqual([
        { name: 'material.set', args: { prop: 'p:1', material: ['m:1'], values: { color: '#ffffff', irisColor: '#3f6fa8' } }, record: false },
        { name: 'material.set', args: { prop: 'p:1', material: ['m:3'], values: { color: '#ff0000' } }, record: false },
      ])
      expect(app.notify).toHaveBeenCalledWith(expect.stringContaining('Eyes A.duf is not in the library'), 'error')
    } finally {
      vi.useRealTimers()
    }
  })

  it('undoes an edit made while the eyes were still changing before the eyes', async () => {
    native.topics['materials/p:1'] = materialsTopic(
      { rel: 'Eyes A.duf' },
      { 'm:1': eyeItem('Eye Left', {}), 'm:3': { name: 'Skin', kind: 'skin', values: { color: '#ff0000' }, edited: ['color'] } },
    )
    let swapped!: (v: unknown) => void
    native.waitJob.mockImplementationOnce(() => new Promise((r) => (swapped = r)))
    await edit('material.eyes', { prop: 'p:1', rel: 'b.duf' }, job(5))
    await edit('material.set', { prop: 'p:1', material: ['m:3'], values: { color: '#00ff00' } })
    expect(undoHistory.undo).toBe('Material Skin')
    await undo()
    expect(sent).toEqual([{ name: 'material.set', args: { prop: 'p:1', material: ['m:3'], values: { color: '#ff0000' } }, record: false }])
    expect(undoHistory.undo).toBe('Eyes: b')
    swapped({ state: 'done' })
    await undo()
    expect(sent[1]).toEqual({ name: 'material.eyes', args: { prop: 'p:1', rel: 'Eyes A.duf' }, record: false })
  })
})

describe("a garment's maps and tiling", () => {
  const shirt = (values: Record<string, unknown>, edited: string[] = []) => ({ name: 'Shirt', kind: 'other', meshes: [5], values, edited })
  const denim = '/Runtime/Textures/FigureViewer/User/0123456789abcdef/denim.png'

  it('undoes a map put on a surface nobody had edited with a reset, and redoes it', async () => {
    native.topics['materials/p:1'] = { items: { 'm:2': shirt({ baseMap: null, uvScaleU: 1 }) } }
    await edit('material.set', { prop: 'p:1', material: ['m:2'], values: { baseMap: denim } })
    await undo()
    expect(sent).toEqual([{ name: 'material.reset', args: { prop: 'p:1', material: ['m:2'] }, record: false }])
    await redo()
    expect(sent[1]).toEqual({ name: 'material.set', args: { prop: 'p:1', material: ['m:2'], values: { baseMap: denim } }, record: false })
  })

  it('puts back a removed map ("") and a tiling, which a later change replaced', async () => {
    native.topics['materials/p:1'] = { items: { 'm:2': shirt({ normalMap: '', uvScaleU: 2, uvScaleV: 2, uvRotation: 30 }, ['normalMap', 'uvScaleU', 'uvScaleV', 'uvRotation']) } }
    await edit('material.set', { prop: 'p:1', material: ['m:2'], values: { normalMap: denim, uvScaleU: 4, uvScaleV: 4 } })
    await undo()
    expect(sent).toEqual([{ name: 'material.set', args: { prop: 'p:1', material: ['m:2'], values: { normalMap: '', uvScaleU: 2, uvScaleV: 2 } }, record: false }])
  })

  it('undoes a map key the topic left out (a patch drops nulls) back to null', async () => {
    native.topics['materials/p:1'] = { items: { 'm:2': shirt({ uvOffsetU: 0.5 }, ['uvOffsetU']) } }
    await edit('material.set', { prop: 'p:1', material: ['m:2'], values: { roughnessMap: denim } })
    await undo()
    expect(sent).toEqual([{ name: 'material.set', args: { prop: 'p:1', material: ['m:2'], values: { roughnessMap: null } }, record: false }])
  })

  it("undoes a garment's reset with its maps, removed maps and tiling", async () => {
    native.topics['materials/p:1'] = {
      items: {
        'm:2': shirt({ baseMap: denim, opacityMap: '', uvScaleU: 3, uvOffsetV: 0.25, uvRotation: -45, color: '#ffffff' }, ['baseMap', 'opacityMap', 'uvScaleU', 'uvOffsetV', 'uvRotation']),
        'm:3': shirt({ uvScaleU: 1 }),
      },
    }
    await edit('material.reset', { prop: 'p:1', material: ['m:2', 'm:3'] })
    expect(undoHistory.undo).toBe('Reset material')
    await undo()
    expect(sent).toEqual([
      { name: 'material.set', args: { prop: 'p:1', material: ['m:2'], values: { baseMap: denim, opacityMap: '', uvScaleU: 3, uvOffsetV: 0.25, uvRotation: -45 } }, record: false },
    ])
    await redo()
    expect(sent[1]).toEqual({ name: 'material.reset', args: { prop: 'p:1', material: ['m:2', 'm:3'] }, record: false })
  })
})

describe("worn items' colours", () => {
  const job = (n: number) => ({ job: n })
  const settled = () => new Promise((r) => setTimeout(r, 0))
  const hair = (name: string, values: Record<string, unknown>, edited: string[] = []) => ({ name, kind: 'hair', meshes: [3], values, edited })

  beforeEach(() => {
    native.waitJob.mockReset()
    native.waitJob.mockResolvedValue({ state: 'done' })
    native.cmd.mockImplementation(async (name: string, args: Record<string, unknown>, opts?: { record?: boolean }) => {
      sent.push({ name, args, record: opts?.record })
      return name === 'wardrobe.color' ? job(9) : { ok: true }
    })
  })

  it("puts the colour before back, then the tint the swap cleared; redo swaps again", async () => {
    native.topics['wardrobe/p:1'] = { items: { 'i:1': { label: 'Bob Hair', kind: 'Hair', meshes: [3], color: 'Hair/Brown.duf' } } }
    native.topics['materials/p:1'] = { items: { 'm:2': hair('Hair', { recolor: '#d9b77e', recolorStrength: 1 }, ['recolor']), 'm:0': { name: 'Body', kind: 'skin', meshes: [0], values: {}, edited: ['color'] } } }
    await edit('wardrobe.color', { prop: 'p:1', item: 'i:1', rel: 'Hair\\Blonde.duf' }, job(5))
    await settled()
    expect(undoHistory.undo).toBe('Bob Hair: Blonde')
    await undo()
    expect(sent).toEqual([
      { name: 'wardrobe.color', args: { prop: 'p:1', item: 'i:1', rel: 'Hair/Brown.duf' }, record: false },
      { name: 'material.set', args: { prop: 'p:1', material: ['m:2'], values: { recolor: '#d9b77e' } }, record: false },
    ])
    sent.length = 0
    await redo()
    expect(sent).toEqual([{ name: 'wardrobe.color', args: { prop: 'p:1', item: 'i:1', rel: 'Hair\\Blonde.duf' }, record: false }])
  })

  it('finds the item again by its file when the figure numbered its items afresh', async () => {
    native.topics['wardrobe/p:1'] = { items: { 'i:2': { label: 'Bob Hair', rel: 'Hair/Bob.duf', meshes: [3], color: 'Hair/Brown.duf' } } }
    native.topics['materials/p:1'] = { items: {} }
    await edit('wardrobe.color', { prop: 'p:1', item: 'i:2', rel: 'Hair/Blonde.duf' }, job(5))
    await settled()
    // loaded again (a recovered scene): the same hair is i:7 now
    native.topics['wardrobe/p:1'] = { items: { 'i:7': { label: 'Bob Hair', rel: 'Hair/Bob.duf', meshes: [3], color: 'Hair/Blonde.duf' } } }
    await undo()
    expect(sent[0]).toEqual({ name: 'wardrobe.color', args: { prop: 'p:1', item: 'i:7', rel: 'Hair/Brown.duf' }, record: false })
  })

  it("puts a hair's pieces back together, those that had one colour in one swap", async () => {
    native.topics['wardrobe/p:1'] = {
      items: {
        'i:1': { label: 'Lena Base', kind: 'Hair', meshes: [3], color: 'Lena Black.duf' },
        'i:2': { label: 'Lena Cap', kind: 'Hair', meshes: [4], color: 'Lena Black.duf' },
        'i:3': { label: 'Lena Curls', kind: 'Hair', meshes: [5] },
      },
    }
    native.topics['materials/p:1'] = { items: { 'm:2': hair('Hair', {}), 'm:4': { ...hair('Curls', { recolor: '#d9b77e' }, ['recolor']), meshes: [5] } } }
    await edit('wardrobe.color', { prop: 'p:1', item: ['i:1', 'i:2', 'i:3'], rel: 'Lena Red.duf' }, job(5))
    await settled()
    expect(undoHistory.undo).toBe('Lena Base: Lena Red')
    await undo()
    expect(sent).toEqual([
      { name: 'wardrobe.color', args: { prop: 'p:1', item: ['i:1', 'i:2'], rel: 'Lena Black.duf' }, record: false },
      { name: 'wardrobe.color', args: { prop: 'p:1', item: 'i:3', rel: null }, record: false },
      { name: 'material.set', args: { prop: 'p:1', material: ['m:4'], values: { recolor: '#d9b77e' } }, record: false },
    ])
    sent.length = 0
    await redo()
    expect(sent).toEqual([{ name: 'wardrobe.color', args: { prop: 'p:1', item: ['i:1', 'i:2', 'i:3'], rel: 'Lena Red.duf' }, record: false }])
  })

  it("finds each piece of a hair worn from one file again, when the figure numbered its items afresh", async () => {
    native.topics['wardrobe/p:1'] = {
      items: {
        'i:1': { label: 'Lena Base', rel: 'Hair/Lena.duf', meshes: [3], color: 'Lena Black.duf' },
        'i:2': { label: 'Lena Cap', rel: 'Hair/Lena.duf', meshes: [4], color: 'Lena Black.duf' },
        'i:3': { label: 'Lena Curls', rel: 'Hair/Lena.duf', meshes: [5] },
      },
    }
    native.topics['materials/p:1'] = { items: {} }
    await edit('wardrobe.color', { prop: 'p:1', item: ['i:1', 'i:2', 'i:3'], rel: 'Lena Red.duf' }, job(5))
    await settled()
    // loaded again: the same pieces, numbered afresh and listed in another order
    native.topics['wardrobe/p:1'] = {
      items: {
        'i:9': { label: 'Lena Curls', rel: 'Hair/Lena.duf', meshes: [5], color: 'Lena Red.duf' },
        'i:7': { label: 'Lena Base', rel: 'Hair/Lena.duf', meshes: [3], color: 'Lena Red.duf' },
        'i:8': { label: 'Lena Cap', rel: 'Hair/Lena.duf', meshes: [4], color: 'Lena Red.duf' },
      },
    }
    await undo()
    expect(sent).toEqual([
      { name: 'wardrobe.color', args: { prop: 'p:1', item: ['i:7', 'i:8'], rel: 'Lena Black.duf' }, record: false },
      { name: 'wardrobe.color', args: { prop: 'p:1', item: 'i:9', rel: null }, record: false },
    ])
    sent.length = 0
    await redo()
    expect(sent).toEqual([{ name: 'wardrobe.color', args: { prop: 'p:1', item: ['i:7', 'i:8', 'i:9'], rel: 'Lena Red.duf' }, record: false }])
  })

  it('goes back to as worn when no colour was on, and keeps no step for a swap the renderer refused', async () => {
    native.topics['wardrobe/p:1'] = { items: { 'i:1': { label: 'Bob Hair', kind: 'Hair', meshes: [3] } } }
    native.topics['materials/p:1'] = { items: { 'm:2': hair('Hair', {}) } }
    await edit('wardrobe.color', { prop: 'p:1', item: 'i:1', rel: 'b.duf' }, job(5))
    await settled()
    await undo()
    expect(sent[0]).toEqual({ name: 'wardrobe.color', args: { prop: 'p:1', item: 'i:1', rel: null }, record: false })

    native.waitJob.mockRejectedValue(new Error("None of b's surfaces are Bob Hair's."))
    await edit('wardrobe.color', { prop: 'p:1', item: 'i:1', rel: 'b.duf' }, job(6))
    await settled()
    expect(undoHistory.undo).toBeNull()
  })

  it("undoes a preset that recoloured a worn item with the item's colour first, leaving its surfaces to it", async () => {
    vi.useFakeTimers({ toFake: ['setTimeout'] })
    try {
      native.topics['wardrobe/p:1'] = { items: { 'i:1': { label: 'Bob Hair', kind: 'Hair', meshes: [3] } } }
      native.topics['materials/p:1'] = { items: { 'm:2': hair('Hair', { color: '#ffffff', recolor: '#1c1714' }, ['recolor']), 'm:0': { name: 'Body', kind: 'skin', meshes: [0], values: { color: '#ff0000' }, edited: [] } } }
      // a character preset that coloured the hair and the skin
      native.waitJob.mockImplementation(async () => {
        native.topics['wardrobe/p:1'] = { items: { 'i:1': { label: 'Bob Hair', kind: 'Hair', meshes: [3], color: 'Skin and Hair.duf' } } }
        native.topics['materials/p:1'] = { items: { 'm:2': hair('Hair', { color: '#eeeeee' }), 'm:0': { name: 'Body', kind: 'skin', meshes: [0], values: { color: '#00ff00' }, edited: [] } } }
        return { state: 'done' }
      })
      await edit('load', { rel: 'Skin and Hair.duf', prop: 'p:1' }, job(3))
      await vi.advanceTimersByTimeAsync(500)
      native.waitJob.mockResolvedValue({ state: 'done' })
      await undo()
      expect(sent).toEqual([
        { name: 'wardrobe.color', args: { prop: 'p:1', item: 'i:1', rel: null }, record: false },
        { name: 'material.set', args: { prop: 'p:1', material: ['m:0'], values: { color: '#ff0000' } }, record: false },
        { name: 'material.set', args: { prop: 'p:1', material: ['m:2'], values: { recolor: '#1c1714' } }, record: false },
      ])
    } finally {
      vi.useRealTimers()
    }
  })
})

describe('skin and makeup', () => {
  const job = (n: number) => ({ job: n })
  const settled = () => new Promise((r) => setTimeout(r, 0))
  const surface = (name: string, kind: string, values: Record<string, unknown>, edited: string[] = []) => ({ name, kind, meshes: [0], values, edited })
  const skinTopic = (skin: Record<string, unknown>, items: Record<string, unknown>) => ({ skin: { ready: true, surfaces: ['m:0', 'm:1'], ...skin }, items })

  beforeEach(() => {
    native.waitJob.mockReset()
    native.waitJob.mockResolvedValue({ state: 'done' })
    native.cmd.mockImplementation(async (name: string, args: Record<string, unknown>, opts?: { record?: boolean }) => {
      sent.push({ name, args, record: opts?.record })
      return name === 'material.skin' || name === 'material.makeup' ? job(9) : { ok: true }
    })
  })

  it('puts the skin before back with the makeup that was over it, then the tone the swap cleared', async () => {
    native.topics['materials/p:1'] = skinTopic(
      { rel: 'Skin A.duf', makeup: 'Lips Red.duf' },
      { 'm:0': surface('Body', 'skin', { tone: '#7c4c30', toneStrength: 1 }, ['tone']), 'm:1': surface('Lips', 'skin', {}) },
    )
    await edit('material.skin', { prop: 'p:1', rel: 'People\\Skin B.duf' }, job(5))
    await settled()
    expect(undoHistory.undo).toBe('Skin: Skin B')
    await undo()
    expect(sent).toEqual([
      { name: 'material.skin', args: { prop: 'p:1', rel: 'Skin A.duf' }, record: false },
      { name: 'material.makeup', args: { prop: 'p:1', rel: 'Lips Red.duf' }, record: false },
      { name: 'material.set', args: { prop: 'p:1', material: ['m:0'], values: { tone: '#7c4c30' } }, record: false },
    ])
    sent.length = 0
    await redo()
    expect(sent).toEqual([{ name: 'material.skin', args: { prop: 'p:1', rel: 'People\\Skin B.duf' }, record: false }])
  })

  it("puts the makeup before back (the skin's own here) and only the makeup colours the swap cleared", async () => {
    native.topics['materials/p:1'] = skinTopic(
      { rel: null },
      { 'm:1': surface('Lips', 'skin', { color: '#ff8080', makeupColor: '#b3141f', makeupWeight: 0.8 }, ['color', 'makeupColor']) },
    )
    await edit('material.makeup', { prop: 'p:1', rel: 'Lips Pink.duf' }, job(5))
    await settled()
    expect(undoHistory.undo).toBe('Makeup: Lips Pink')
    await undo()
    expect(sent).toEqual([
      { name: 'material.makeup', args: { prop: 'p:1', rel: null }, record: false },
      { name: 'material.set', args: { prop: 'p:1', material: ['m:1'], values: { makeupColor: '#b3141f' } }, record: false },
    ])
  })

  it('keeps no step for a skin the renderer refused', async () => {
    native.topics['materials/p:1'] = skinTopic({}, {})
    native.waitJob.mockRejectedValue(new Error("None of Chair's surfaces are Addy's skin."))
    await edit('material.skin', { prop: 'p:1', rel: 'b.duf' }, job(5))
    await settled()
    expect(undoHistory.undo).toBeNull()
  })

  it('undoes a preset that reached the skin with the skin first, leaving its surfaces to it', async () => {
    vi.useFakeTimers({ toFake: ['setTimeout'] })
    try {
      native.topics['materials/p:1'] = skinTopic({ rel: 'Skin A.duf' }, { 'm:0': surface('Body', 'skin', { color: '#ffffff' }), 'm:5': surface('Shirt', 'other', { color: '#ff0000' }) })
      // a character preset opened with File > Open: the skin and a shirt
      native.waitJob.mockImplementation(async () => {
        native.topics['materials/p:1'] = skinTopic({ rel: null, preset: 'Character.duf' }, { 'm:0': surface('Body', 'skin', { color: '#eeeeee' }), 'm:5': surface('Shirt', 'other', { color: '#00ff00' }) })
        return { state: 'done' }
      })
      await edit('load', { rel: 'Character.duf', prop: 'p:1' }, job(3))
      await vi.advanceTimersByTimeAsync(500)
      native.waitJob.mockResolvedValue({ state: 'done' })
      await undo()
      expect(sent).toEqual([
        { name: 'material.skin', args: { prop: 'p:1', rel: 'Skin A.duf' }, record: false },
        { name: 'material.set', args: { prop: 'p:1', material: ['m:5'], values: { color: '#ff0000' } }, record: false },
      ])
    } finally {
      vi.useRealTimers()
    }
  })
})
