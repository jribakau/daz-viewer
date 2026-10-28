import { beforeEach, describe, expect, it, vi } from 'vitest'

// Undo with the rendererUndo setting: the renderer keeps the history, the app sends history.undo and
// history.redo and shows the labels of its "history" topic.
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
  app: { tab: 'scene', notify: vi.fn(), settings: { rendererUndo: true } },
}))
vi.mock('../../src/lib/state/native.svelte', () => ({ native: fake.native }))
vi.mock('../../src/lib/state/app.svelte', () => ({ app: fake.app }))
vi.mock('../../src/lib/native/scene', () => ({ recordProp: vi.fn(), restoreProp: vi.fn() }))

import { installHistory, redo, undo, undoHistory, viewportDown, viewportUp } from '../../src/lib/undo/history.svelte'

const native = fake.native
const sent: string[] = []
const model = (t: number[]) => ({ id: 'p:1', kind: 'model', name: 'Box', parent: null, visible: true, order: 0, transform: { t, r: [0, 0, 0, 1], e: [0, 0, 0], s: [1, 1, 1] } })

beforeEach(() => {
  sent.length = 0
  fake.app.settings.rendererUndo = true
  fake.app.notify.mockReset()
  native.topics = { history: { undo: ['Move Box', 'Add Box'], redo: ['Light'], busy: false } }
  native.props = []
  native.cmd.mockReset()
  native.cmd.mockImplementation(async (name: string) => {
    sent.push(name)
    return { label: 'Move Box' }
  })
  installHistory()
  native.onHistoryReset!()
})

describe("undo in the renderer's history", () => {
  it('shows the next step each way from the topic, and sends undo and redo', async () => {
    expect(undoHistory.undo).toBe('Move Box')
    expect(undoHistory.redo).toBe('Light')
    await undo()
    await redo()
    expect(sent).toEqual(['history.undo', 'history.redo'])
    native.topics = {}
    expect(undoHistory.undo).toBeNull()
  })

  it('waits for a step that loads, and says what of it could not be put back', async () => {
    native.cmd.mockImplementation(async () => ({ label: 'Remove Leyla', job: 7 }))
    native.waitJob.mockResolvedValueOnce({ state: 'done', problems: ['restoring p:3: it did not load'] })
    await undo()
    expect(native.waitJob).toHaveBeenCalledWith(7)
    expect(fake.app.notify).toHaveBeenCalledWith(expect.stringContaining('restoring p:3'), 'warn', 9000)
  })

  it('says why the renderer refused', async () => {
    native.cmd.mockRejectedValueOnce(new Error('a scene file is still opening'))
    await undo()
    expect(fake.app.notify).toHaveBeenCalledWith('Could not undo: a scene file is still opening', 'error')
  })

  it("records nothing of its own: no look before an edit, no viewport drag", async () => {
    native.props = [model([0, 0, 0])]
    viewportDown()
    native.props = [model([2, 0, 0])]
    viewportUp()
    await new Promise((r) => setTimeout(r, 350))
    fake.app.settings.rendererUndo = false
    expect(undoHistory.undo).toBeNull()
    fake.app.settings.rendererUndo = true
    expect(await native.beforeEdit!('prop.set', { prop: 'p:1', transform: { t: [1, 0, 0] } })).toBeUndefined()
  })

  it("starts the app's own history again once the renderer kept it meanwhile", async () => {
    fake.app.settings.rendererUndo = false
    native.props = [model([0, 0, 0])]
    const after = (await native.beforeEdit!('prop.set', { prop: 'p:1', transform: { t: [1, 0, 0] } })) as (r: unknown) => void
    after({ ok: true })
    expect(undoHistory.undo).toBe('Move Box')
    fake.app.settings.rendererUndo = true
    await native.beforeEdit!('prop.set', { prop: 'p:1', transform: { t: [2, 0, 0] } })
    fake.app.settings.rendererUndo = false
    expect(undoHistory.undo).toBeNull()
    await undo()
    expect(sent).toEqual([])
  })
})
