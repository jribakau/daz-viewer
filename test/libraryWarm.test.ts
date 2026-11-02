// The Library's index costs about half a second on a big library: it is built ahead of the first
// open, once its inputs have settled, and that open finds it built.
import { flushSync } from 'svelte'
import { beforeEach, describe, expect, it, vi } from 'vitest'

const ipc = vi.hoisted(() => ({
  scan: { finish: (_items: unknown[]) => {} },
}))

vi.mock('../src/lib/ipc', async (original) => ({
  ...(await original<typeof import('../src/lib/ipc')>()),
  inTauri: true,
  THUMB_SIZE: 256,
  FolderSource: { mount: async () => ({ url: (p: string) => p }) },
  assetPackages: async () => [],
  assetsDir: async () => 'C:/assets',
  libraryCached: async () => ({ installed: [], daz: [{ rel: 'People/A.duf', name: 'A' }] }),
  libraryOverrides: async () => ({ value: null, setAside: null }),
  missingAssetDeps: async () => [],
  scanLibrary: () => new Promise((resolve) => (ipc.scan.finish = resolve)),
  setLibraryOverrides: async () => {},
}))
vi.mock('../src/lib/libraryProducts', async (original) => {
  const real = await original<typeof import('../src/lib/libraryProducts')>()
  return { ...real, buildLibrary: vi.fn(real.buildLibrary) }
})

import { buildLibrary } from '../src/lib/libraryProducts'
import { app } from '../src/lib/state/app.svelte'
import { library } from '../src/lib/state/library.svelte'

const settle = async (ms: number) => {
  await vi.advanceTimersByTimeAsync(ms)
  flushSync()
  await vi.advanceTimersByTimeAsync(0)
}

describe('the Library index ahead of an open', () => {
  beforeEach(() => {
    vi.useFakeTimers()
    vi.stubGlobal('requestIdleCallback', (run: () => void) => setTimeout(run, 0) as unknown as number)
    vi.stubGlobal('cancelIdleCallback', (id: number) => clearTimeout(id))
    app.settings = { ...app.settings, dazLibraryRoot: 'C:/daz' }
    vi.mocked(buildLibrary).mockClear()
  })

  it('waits for the scan, builds once, and the open finds it built', async () => {
    void library.warm()
    await settle(0)
    // the saved index is in, the scan still going: not yet, or a startup would build it twice
    await settle(5000)
    expect(buildLibrary).not.toHaveBeenCalled()

    ipc.scan.finish([{ rel: 'People/A.duf', name: 'A' }, { rel: 'People/B.duf', name: 'B' }])
    await settle(0)
    expect(buildLibrary).not.toHaveBeenCalled()
    await settle(1100)
    expect(buildLibrary).toHaveBeenCalledTimes(1)

    // what the window reads when it opens
    expect(library.index.products.length).toBeGreaterThan(0)
    expect(library.grid.length).toBeGreaterThan(0)
    expect(buildLibrary).toHaveBeenCalledTimes(1)

    // samples arriving later: built again, once, ahead of the open too
    app.samples = [{ name: 'Box.glb', path: 'C:/samples/Box.glb' }]
    await settle(400)
    app.hdris = [{ name: 'Sky', path: 'C:/samples/Sky.hdr' }]
    await settle(1100)
    expect(buildLibrary).toHaveBeenCalledTimes(2)
    void library.index
    expect(buildLibrary).toHaveBeenCalledTimes(2)
  })
})
