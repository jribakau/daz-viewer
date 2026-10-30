import { beforeEach, describe, expect, it, vi } from 'vitest'

// Undo and redo as the app sees them: over an Open, what is on screen is not the file the scene had.
const fake = vi.hoisted(() => ({
  native: { topics: {}, cmd: vi.fn(), waitJob: vi.fn(), markUnsaved: vi.fn() },
  app: { scenePath: 'C:/scenes/b.fvscene' as string | null, notify: vi.fn() },
}))
vi.mock('../../src/lib/state/native.svelte', () => ({ native: fake.native }))
vi.mock('../../src/lib/state/app.svelte', () => ({ app: fake.app }))

import { redo, undo } from '../../src/lib/undo/history.svelte'
import { isOpenStep, openStepLabel } from '../../src/lib/scene/sceneFile'

beforeEach(() => {
  fake.app.scenePath = 'C:/scenes/b.fvscene'
  fake.native.markUnsaved.mockReset()
  fake.native.cmd.mockReset()
})

describe('undo and the scene file', () => {
  it('an Open step is named so an undo can tell', () => {
    expect(openStepLabel('Beach.fvscene')).toBe('Open Beach')
    expect(isOpenStep('Open Beach')).toBe(true)
    expect(isOpenStep('Move Polina')).toBe(false)
    expect(isOpenStep(null)).toBe(false)
  })

  it.each([
    ['undo', undo],
    ['redo', redo],
  ])('%s over an Open lets go of the file, so Ctrl+Shift+S asks where', async (_name, step) => {
    fake.native.cmd.mockResolvedValue({ label: 'Open Beach' })
    await step()
    expect(fake.app.scenePath).toBeNull()
    expect(fake.native.markUnsaved).toHaveBeenCalled()
  })

  it('any other step keeps it', async () => {
    fake.native.cmd.mockResolvedValue({ label: 'Move Polina' })
    await undo()
    expect(fake.app.scenePath).toBe('C:/scenes/b.fvscene')
    expect(fake.native.markUnsaved).not.toHaveBeenCalled()
  })

  it('an undo that failed keeps it too', async () => {
    fake.native.cmd.mockRejectedValue(new Error('nothing to undo'))
    await undo()
    expect(fake.app.scenePath).toBe('C:/scenes/b.fvscene')
  })
})
