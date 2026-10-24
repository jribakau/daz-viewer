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
vi.mock('../../src/lib/state/app.svelte', () => ({ app: { tab: 'scene', notify: vi.fn() } }))
vi.mock('../../src/lib/native/scene', () => ({ recordProp: fake.recordProp, restoreProp: fake.restoreProp }))

import { installHistory, redo, undo, undoHistory } from '../../src/lib/undo/history.svelte'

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

  it('New starts the history again', async () => {
    native.props = [prop('p:1')]
    await edit('prop.set', { prop: 'p:1', visible: false })
    expect(undoHistory.undo).toBe('Hide Model p:1')
    await edit('scene.clear', {})
    expect(undoHistory.undo).toBeNull()
  })
})
