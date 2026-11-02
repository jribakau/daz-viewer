// The Library's moves, hides and favourites on disk: what it reads decides whether it may save over
// the file, and its saves land one after another.
import { beforeEach, describe, expect, it, vi } from 'vitest'

const ipc = vi.hoisted(() => ({
  read: vi.fn(),
  write: vi.fn(),
}))
vi.mock('../src/lib/ipc', async (original) => ({
  ...(await original<typeof import('../src/lib/ipc')>()),
  inTauri: true,
  libraryOverrides: ipc.read,
  setLibraryOverrides: ipc.write,
}))

import type { Item } from '../src/lib/libraryProducts'

const item = (file: string) => ({ files: [{ file }], productKey: 'pkg:a' }) as unknown as Item
const written = () => ipc.write.mock.calls.map(([v]) => Object.keys((v as { files: object }).files))

/** A fresh Library, which reads the file once. */
async function opened(read: () => Promise<unknown>) {
  vi.resetModules()
  ipc.read.mockImplementation(read)
  const { library } = await import('../src/lib/state/library.svelte')
  const { app } = await import('../src/lib/state/app.svelte')
  const notify = vi.spyOn(app, 'notify').mockImplementation(() => {})
  await library.loadOverrides()
  return { library, notify }
}

beforeEach(() => {
  ipc.write.mockReset()
  ipc.write.mockResolvedValue(undefined)
})

describe("the Library's overrides file", () => {
  it('saves over its own, and over one with no shape it knows', async () => {
    for (const value of [null, {}, { version: 1, files: {} }]) {
      ipc.write.mockClear()
      const { library } = await opened(async () => ({ value, setAside: null }))
      library.hideItem(item('People/A.duf'), true)
      await vi.waitFor(() => expect(ipc.write).toHaveBeenCalledTimes(1))
    }
  })

  it('never saves over a newer app’s', async () => {
    const { library, notify } = await opened(async () => ({ value: { version: 2, files: {}, products: {} }, setAside: null }))
    library.hideItem(item('People/A.duf'), true)
    await Promise.resolve()
    expect(ipc.write).not.toHaveBeenCalled()
    expect(notify).toHaveBeenLastCalledWith(expect.stringContaining('Not saved'), 'warn', 8000)
  })

  it('nor over one it could not read, but starts afresh from one set aside', async () => {
    const unread = await opened(async () => {
      throw new Error('access denied')
    })
    unread.library.hideItem(item('People/A.duf'), true)
    await Promise.resolve()
    expect(ipc.write).not.toHaveBeenCalled()

    const aside = await opened(async () => ({ value: null, setAside: 'kept as library-overrides.json.bak' }))
    expect(aside.notify).toHaveBeenCalledWith(expect.stringContaining('kept as library-overrides.json.bak'), 'warn', 12000)
    aside.library.hideItem(item('People/A.duf'), true)
    await vi.waitFor(() => expect(ipc.write).toHaveBeenCalledTimes(1))
  })

  it('writes one click after another, so the last one is what stays', async () => {
    const { library } = await opened(async () => ({ value: null, setAside: null }))
    let finishFirst = () => {}
    ipc.write.mockImplementationOnce(() => new Promise<void>((done) => (finishFirst = done)))
    library.hideItem(item('People/A.duf'), true)
    library.hideItem(item('People/B.duf'), true)
    await vi.waitFor(() => expect(ipc.write).toHaveBeenCalledTimes(1))
    // the second waits for the first's write to end
    await new Promise((r) => setTimeout(r, 10))
    expect(ipc.write).toHaveBeenCalledTimes(1)
    finishFirst()
    await vi.waitFor(() => expect(ipc.write).toHaveBeenCalledTimes(2))
    expect(written()).toEqual([['people/a.duf'], ['people/a.duf', 'people/b.duf']])
  })
})
