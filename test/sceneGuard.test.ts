import { afterAll, beforeAll, beforeEach, describe, expect, it, vi } from 'vitest'

// The crash recovery as the app sees it: the renderer client, the dialog and the scene loader.
const fake = vi.hoisted(() => ({
  native: { base: 'http://x', unsaved: true, runningJob: null, editCount: 1, onRecover: null as null | (() => void), endRecovery: vi.fn() },
  ask: vi.fn(),
  loadScene: vi.fn(),
}))
vi.mock('../src/lib/ipc', () => ({ inTauri: true }))
vi.mock('@tauri-apps/api/path', () => ({ appConfigDir: async () => 'C:/cfg', join: async (...parts: string[]) => parts.join('/') }))
vi.mock('@tauri-apps/api/window', () => ({ getCurrentWindow: () => ({ onCloseRequested: async () => () => {} }) }))
vi.mock('@tauri-apps/plugin-dialog', () => ({ ask: fake.ask }))
vi.mock('../src/lib/state/app.svelte', () => ({ app: { busy: null, notify: vi.fn(), flushSettings: vi.fn() } }))
vi.mock('../src/lib/state/native.svelte', () => ({ native: fake.native }))
vi.mock('../src/lib/native/scene', () => ({ nativeScene: async () => ({ props: [] }) }))
vi.mock('../src/lib/actions', () => ({ loadScene: fake.loadScene, writeTextFile: vi.fn(async () => {}) }))

import { guardScene } from '../src/lib/sceneGuard'

const recover = async () => {
  fake.native.onRecover!()
  await vi.advanceTimersByTimeAsync(0)
}

beforeAll(() => {
  vi.useFakeTimers({ toFake: ['setInterval', 'setTimeout'] })
  guardScene()
})
afterAll(() => vi.useRealTimers())
beforeEach(() => {
  fake.native.endRecovery.mockReset()
  fake.ask.mockReset()
  fake.loadScene.mockReset()
})

describe('recovering the scene after a crash', () => {
  it('lets the history go when nothing was autosaved', async () => {
    await recover()
    expect(fake.ask).not.toHaveBeenCalled()
    expect(fake.native.endRecovery).toHaveBeenCalledWith(false)
  })

  it('holds undo while the question is open, and lets the history go when declined', async () => {
    // a copy is made
    await vi.advanceTimersByTimeAsync(60_000)
    let answer!: (open: boolean) => void
    fake.ask.mockReturnValue(new Promise<boolean>((r) => (answer = r)))
    await recover()
    expect(fake.ask).toHaveBeenCalled()
    expect(fake.native.endRecovery).not.toHaveBeenCalled()
    answer(false)
    await vi.advanceTimersByTimeAsync(0)
    expect(fake.loadScene).not.toHaveBeenCalled()
    expect(fake.native.endRecovery).toHaveBeenCalledWith(false)
  })

  it('keeps the history once the copy opened, and lets it go when the copy failed to open', async () => {
    fake.ask.mockResolvedValue(true)
    fake.loadScene.mockResolvedValue(true)
    await recover()
    expect(fake.loadScene).toHaveBeenCalledWith('C:/cfg/autosave.fvscene', { recovered: true })
    expect(fake.native.endRecovery).toHaveBeenCalledWith(true)

    fake.native.endRecovery.mockReset()
    fake.loadScene.mockResolvedValue(false)
    await recover()
    expect(fake.native.endRecovery).toHaveBeenCalledWith(false)
  })
})
