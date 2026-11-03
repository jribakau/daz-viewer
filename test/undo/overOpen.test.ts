import { beforeEach, describe, expect, it, vi } from 'vitest'

// Undo and redo as the app sees them: over an Open, what is on screen is not the file the scene had.
const fake = vi.hoisted(() => ({
  native: { topics: new Map(), cmd: vi.fn(), waitJob: vi.fn(), markUnsaved: vi.fn(), dropSceneSubdivision: vi.fn(async () => {}) },
  app: { scenePath: 'C:/scenes/b.fvscene' as string | null, notify: vi.fn() },
}))
vi.mock('../../src/lib/state/native.svelte', () => ({ native: fake.native }))
vi.mock('../../src/lib/state/app.svelte', () => ({ app: fake.app }))

import { redo, undo } from '../../src/lib/undo/history.svelte'

// an undo first lets a slider's held value go, a frame later
vi.stubGlobal('requestAnimationFrame', (run: FrameRequestCallback) => (run(0), 0))

beforeEach(() => {
  fake.app.scenePath = 'C:/scenes/b.fvscene'
  fake.native.markUnsaved.mockReset()
  fake.native.dropSceneSubdivision.mockClear()
  fake.native.cmd.mockReset()
})

describe('undo and the scene file', () => {
  it.each([
    ['undo', undo],
    ['redo', redo],
  ])('%s over an Open lets go of the file, so Ctrl+Shift+S asks where', async (_name, step) => {
    fake.native.cmd.mockResolvedValue({ label: 'Open Beach', open: true })
    await step()
    expect(fake.app.scenePath).toBeNull()
    expect(fake.native.markUnsaved).toHaveBeenCalled()
    // nor is its Subdivision the file's: a save would write the file's level into another scene
    expect(fake.native.dropSceneSubdivision).toHaveBeenCalled()
  })

  it('any other step keeps it, whatever its name', async () => {
    // an item called "Open Front Cardigan" recoloured: the renderer says what the step was, not its name
    fake.native.cmd.mockResolvedValue({ label: 'Open Front Cardigan: Red', open: false })
    await undo()
    expect(fake.app.scenePath).toBe('C:/scenes/b.fvscene')
    expect(fake.native.markUnsaved).not.toHaveBeenCalled()
    expect(fake.native.dropSceneSubdivision).not.toHaveBeenCalled()
  })

  it('an undo that failed keeps it too', async () => {
    fake.native.cmd.mockRejectedValue(new Error('nothing to undo'))
    await undo()
    expect(fake.app.scenePath).toBe('C:/scenes/b.fvscene')
  })
})
