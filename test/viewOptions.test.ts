// The View tab's options as the app keeps them: the renderer hears only of what it draws, since any
// command restarts a settled RTX still; and a scene file's Subdivision is in force, not saved.
import { beforeEach, describe, expect, it, vi } from 'vitest'

const fake = vi.hoisted(() => ({ native: { cmd: vi.fn(async () => ({})) } }))
vi.mock('../src/lib/state/native.svelte', () => ({ native: fake.native }))
vi.mock('../src/lib/ipc', async (original) => ({
  ...(await original<typeof import('../src/lib/ipc')>()),
  setSettings: async () => {},
}))

import { app } from '../src/lib/state/app.svelte'

beforeEach(() => fake.native.cmd.mockClear())

describe('setView', () => {
  it("sends nothing for the app's own overlays", () => {
    app.setView({ stats: !app.settings.view.stats })
    app.setView({ gizmo: !app.settings.view.gizmo, statsFunctions: true })
    expect(fake.native.cmd).not.toHaveBeenCalled()
  })

  it('sends what the renderer draws, once it changes', () => {
    const grid = !app.settings.view.grid
    app.setView({ grid })
    expect(fake.native.cmd).toHaveBeenCalledTimes(1)
    expect(fake.native.cmd).toHaveBeenCalledWith('view.set', expect.objectContaining({ grid }))
    // the same again: nothing to draw differently
    app.setView({ grid })
    expect(fake.native.cmd).toHaveBeenCalledTimes(1)
  })

  it('sends click to select on its own, leaving a settled still refining', () => {
    app.setView({ select: false })
    expect(fake.native.cmd).toHaveBeenCalledTimes(1)
    expect(fake.native.cmd).toHaveBeenCalledWith('view.set', { select: false }, { touch: false })
    app.setView({ select: false })
    expect(fake.native.cmd).toHaveBeenCalledTimes(1)
    app.setView({ select: true })
    expect(fake.native.cmd).toHaveBeenLastCalledWith('view.set', { select: true }, { touch: false })
  })
})

describe('subdivision', () => {
  it("is the open scene's level while there is one, the Render tab's otherwise, which it leaves alone", () => {
    app.updateSettings({ subdivision: 1 })
    app.sceneSubdivision = 2
    expect(app.subdivision).toBe(2)
    expect(app.settings.subdivision).toBe(1)
    app.sceneSubdivision = 0
    expect(app.subdivision).toBe(0)
    app.sceneSubdivision = null
    expect(app.subdivision).toBe(1)
  })
})
