// A load given a store reads its files through it, so a file the caller already read is not
// fetched and parsed again.

import { describe, expect, it, vi } from 'vitest'

const parseDson = vi.fn(async () => ({ text: JSON.stringify({ file_version: '0.6.0.0', scene: { nodes: [] } }), tables: [], ms: 1 }))
vi.mock('../../src/lib/workers/dson', () => ({ parseDson: () => parseDson() }))

const { DsonStore } = await import('../../src/lib/loaders/dson/parse')
const { loadDson } = await import('../../src/lib/loaders/dson/figure')

const source = { label: 't', dir: null, url: (rel: string) => `http://x/${rel}`, findByName: () => null }

describe('loadDson with the operation\'s store', () => {
  it('does not fetch a file the store already has', async () => {
    const fetched: string[] = []
    vi.stubGlobal('fetch', async (url: string) => {
      fetched.push(url)
      return { status: 200, ok: true, headers: new Headers(), arrayBuffer: async () => new ArrayBuffer(8) }
    })
    const store = new DsonStore(source)
    await store.load('People/Me.duf') // what actions.ts reads first to see whether it is wearable
    expect(fetched).toHaveLength(1)
    await loadDson({ source, rel: 'People/Me.duf', store } as never, { warnings: [] } as never).catch(() => {})
    expect(fetched).toHaveLength(1)
    expect(parseDson).toHaveBeenCalledTimes(1)
  })

  it('makes its own store when given none, and fetches', async () => {
    const fetched: string[] = []
    vi.stubGlobal('fetch', async (url: string) => {
      fetched.push(url)
      return { status: 200, ok: true, headers: new Headers(), arrayBuffer: async () => new ArrayBuffer(8) }
    })
    await loadDson({ source, rel: 'People/Other.duf' } as never, { warnings: [] } as never).catch(() => {})
    expect(fetched).toEqual(['http://x/People/Other.duf'])
  })
})
