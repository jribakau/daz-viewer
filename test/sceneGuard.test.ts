import { beforeAll, beforeEach, describe, expect, it, vi } from 'vitest'

// The crash recovery as the app sees it: the renderer client and the dialog.
const fake = vi.hoisted(() => ({
  native: {
    props: [] as unknown[],
    onRecover: null as null | ((first: boolean) => void),
    cmd: vi.fn(),
    waitJob: vi.fn(),
    markUnsaved: vi.fn(),
    takeFileBeforeStop: vi.fn(() => 'C:/scenes/a.fvscene' as string | null),
  },
  app: { scenePath: null as string | null },
  sent: [] as { name: string; args: Record<string, unknown> }[],
  kept: { props: 0, at: null as number | null },
  ask: vi.fn(),
  notify: vi.fn(),
}))
vi.mock('../src/lib/ipc', () => ({ inTauri: true }))
vi.mock('@tauri-apps/api/path', () => ({ appConfigDir: async () => 'C:/cfg', join: async (...parts: string[]) => parts.join('/') }))
vi.mock('@tauri-apps/api/window', () => ({ getCurrentWindow: () => ({ onCloseRequested: async () => () => {} }) }))
vi.mock('@tauri-apps/plugin-dialog', () => ({ ask: fake.ask }))
vi.mock('../src/lib/state/app.svelte', () => ({ app: Object.assign(fake.app, { notify: fake.notify, flushSettings: vi.fn() }) }))
vi.mock('../src/lib/state/native.svelte', () => ({ native: fake.native }))

import { guardScene } from '../src/lib/sceneGuard'

const recover = async (first = false) => {
  fake.native.onRecover!(first)
  await vi.waitFor(() => expect(fake.sent.at(-1)?.name).toBe('recovery.file'))
}
const names = () => fake.sent.map((c) => c.name)
const path = 'C:/cfg/recovery.json'

beforeAll(() => guardScene())
beforeEach(() => {
  fake.sent.length = 0
  fake.kept = { props: 0, at: null }
  fake.native.props = []
  fake.app.scenePath = null
  fake.ask.mockReset()
  fake.notify.mockReset()
  fake.native.cmd.mockReset()
  fake.native.cmd.mockImplementation(async (name: string, args: Record<string, unknown>) => {
    fake.sent.push({ name, args })
    if (name === 'recovery.peek') return fake.kept
    if (name === 'scene.recover') return { label: 'Recover the scene', job: 4 }
    return { ok: true }
  })
  fake.native.waitJob.mockReset()
  fake.native.waitJob.mockResolvedValue({ state: 'done' })
})

describe('recovering the scene', () => {
  it('asks nothing when no scene was kept, and has the renderer keep this one', async () => {
    await recover(true)
    expect(fake.ask).not.toHaveBeenCalled()
    expect(fake.sent).toEqual([
      { name: 'recovery.peek', args: { path } },
      { name: 'recovery.file', args: { path } },
    ])
  })

  it('brings the kept scene back once asked, and waits for its props to load', async () => {
    fake.kept = { props: 2, at: Date.UTC(2026, 9, 28, 14, 5) }
    fake.ask.mockResolvedValue(true)
    await recover()
    expect(fake.ask.mock.calls[0][0]).toMatch(/^The renderer stopped and the scene went with it\. Bring the scene back as it was \(kept at /)
    expect(names()).toEqual(['recovery.peek', 'scene.recover', 'recovery.file'])
    expect(fake.native.waitJob).toHaveBeenCalledWith(4)
    expect(fake.notify).toHaveBeenCalledWith('The scene is back as it was. Save it to keep it.')
    // all of it is back: it is its file's again, with what wasn't saved still to save
    expect(fake.app.scenePath).toBe('C:/scenes/a.fvscene')
    expect(fake.native.markUnsaved).toHaveBeenCalled()
  })

  it('leaves it when declined, and the copy is this scene from then on', async () => {
    fake.kept = { props: 1, at: null }
    fake.ask.mockResolvedValue(false)
    await recover(true)
    expect(fake.ask.mock.calls[0][0]).toBe('The app closed without its scene being closed. Bring the scene back as it was?')
    expect(names()).toEqual(['recovery.peek', 'recovery.file'])
    expect(fake.app.scenePath).toBeNull()
  })

  it('says what could not come back, and keeps the scene still', async () => {
    fake.kept = { props: 1, at: null }
    fake.ask.mockResolvedValue(true)
    fake.native.waitJob.mockResolvedValue({ state: 'done', problems: ['prop.restore: no such file'] })
    await recover()
    expect(fake.notify).toHaveBeenCalledWith('Some of the scene could not come back: prop.restore: no such file', 'warn', 12000)
    expect(names().at(-1)).toBe('recovery.file')
    // and a save must not write what did come back over the file
    expect(fake.app.scenePath).toBeNull()
  })
})
