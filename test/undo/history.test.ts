import { beforeEach, describe, expect, it, vi } from 'vitest'

// Undo in the renderer's history: the app sends history.undo and history.redo and shows the labels
// of its "history" topic.
const fake = vi.hoisted(() => ({
  native: { topics: {} as Record<string, unknown>, cmd: vi.fn(), waitJob: vi.fn() },
  app: { notify: vi.fn() },
}))
vi.mock('../../src/lib/state/native.svelte', () => ({ native: fake.native }))
vi.mock('../../src/lib/state/app.svelte', () => ({ app: fake.app }))

import { redo, undo, undoHistory } from '../../src/lib/undo/history.svelte'

const native = fake.native
const sent: string[] = []

beforeEach(() => {
  sent.length = 0
  fake.app.notify.mockReset()
  native.topics = { history: { undo: ['Move Box', 'Add Box'], redo: ['Lighting'], busy: false } }
  native.cmd.mockReset()
  native.cmd.mockImplementation(async (name: string) => {
    sent.push(name)
    return { label: 'Move Box' }
  })
  native.waitJob.mockReset()
})

describe("undo in the renderer's history", () => {
  it('shows the next step each way from the topic, and sends undo and redo', async () => {
    expect(undoHistory.undo).toBe('Move Box')
    expect(undoHistory.redo).toBe('Lighting')
    await undo()
    await redo()
    expect(sent).toEqual(['history.undo', 'history.redo'])
    native.topics = {}
    expect(undoHistory.undo).toBeNull()
    expect(undoHistory.redo).toBeNull()
  })

  it('waits for a step that loads, and says what of it could not be put back', async () => {
    native.cmd.mockImplementation(async () => ({ label: 'Remove Leyla', job: 7 }))
    native.waitJob.mockResolvedValueOnce({ state: 'done', problems: ['restoring p:3: it did not load'] })
    await undo()
    expect(native.waitJob).toHaveBeenCalledWith(7)
    expect(fake.app.notify).toHaveBeenCalledWith('Could not undo all of "Remove Leyla": restoring p:3: it did not load', 'warn', 9000)
  })

  it('says why the renderer refused', async () => {
    native.cmd.mockRejectedValueOnce(new Error('a scene file is still opening'))
    await redo()
    expect(fake.app.notify).toHaveBeenCalledWith('Could not redo: a scene file is still opening', 'error')
  })
})
