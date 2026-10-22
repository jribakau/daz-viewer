// Parsed library files (.dsf) are kept between loads; scene files (.duf) are not.

import { beforeEach, describe, expect, it, vi } from 'vitest'

const parseDson = vi.fn()
vi.mock('../../src/lib/workers/dson', () => ({ parseDson: (b: Uint8Array) => parseDson(b) }))

const { DsonStore, MissingFileError, clearDsonCache, dsonCacheBytes, setDsonCacheLimit } = await import('../../src/lib/loaders/dson/parse')

const source = (root = 'lib') => ({ label: root, dir: root, url: (rel: string) => `http://x/${root}/${rel}`, findByName: () => null })

let fetches: string[] = []
beforeEach(() => {
  clearDsonCache()
  setDsonCacheLimit()
  fetches = []
  parseDson.mockReset()
  parseDson.mockImplementation(async () => ({ text: JSON.stringify({ asset_info: {} }), tables: [], ms: 1 }))
  vi.stubGlobal('fetch', async (url: string) => {
    fetches.push(url)
    if (url.includes('missing')) return { status: 404, ok: false, headers: new Headers() }
    return { status: 200, ok: true, headers: new Headers(), arrayBuffer: async () => new ArrayBuffer(8) }
  })
})

describe('parsed DSON files between loads', () => {
  it('parses a library file once for any number of loads', async () => {
    const lib = source()
    const a = await new DsonStore(lib).load('data/Genesis9.dsf')
    const b = await new DsonStore(lib).load('data/Genesis9.dsf')
    expect(b).toBe(a)
    expect(fetches).toHaveLength(1)
    expect(parseDson).toHaveBeenCalledTimes(1)
  })

  it('shares a load that is still in flight', async () => {
    const lib = source()
    const [a, b] = await Promise.all([new DsonStore(lib).load('data/G.dsf'), new DsonStore(lib).load('data/G.dsf')])
    expect(b).toBe(a)
    expect(parseDson).toHaveBeenCalledTimes(1)
  })

  it('reads a scene file again every load', async () => {
    const lib = source()
    await new DsonStore(lib).load('People/Me.duf')
    await new DsonStore(lib).load('People/Me.duf')
    expect(parseDson).toHaveBeenCalledTimes(2)
  })

  it('keeps libraries apart and forgets when told the library changed', async () => {
    await new DsonStore(source('a')).load('data/G.dsf')
    await new DsonStore(source('b')).load('data/G.dsf')
    expect(parseDson).toHaveBeenCalledTimes(2)
    clearDsonCache()
    expect(dsonCacheBytes()).toBe(0)
    await new DsonStore(source('a')).load('data/G.dsf')
    expect(parseDson).toHaveBeenCalledTimes(3)
  })

  it('does not keep a file that is missing or fails to parse', async () => {
    const lib = source()
    await expect(new DsonStore(lib).load('data/missing.dsf')).rejects.toBeInstanceOf(MissingFileError)
    await expect(new DsonStore(lib).load('data/missing.dsf')).rejects.toBeInstanceOf(MissingFileError)
    expect(fetches.filter((u) => u.includes('missing'))).toHaveLength(2)
    parseDson.mockRejectedValueOnce(new Error('bad'))
    await expect(new DsonStore(lib).load('data/bad.dsf')).rejects.toThrow('bad')
    await expect(new DsonStore(lib).load('data/bad.dsf')).resolves.toBeTruthy()
  })

  it('stays within its budget, dropping the least recently used', async () => {
    const lib = source()
    await new DsonStore(lib).load('data/a.dsf')
    const one = dsonCacheBytes()
    expect(one).toBeGreaterThan(0)
    setDsonCacheLimit(one * 2)
    await new DsonStore(lib).load('data/b.dsf')
    await new DsonStore(lib).load('data/a.dsf') // a is used again: b is now the oldest
    await new DsonStore(lib).load('data/c.dsf')
    expect(dsonCacheBytes()).toBeLessThanOrEqual(one * 2)
    parseDson.mockClear()
    await new DsonStore(lib).load('data/a.dsf')
    expect(parseDson).not.toHaveBeenCalled()
    await new DsonStore(lib).load('data/b.dsf')
    expect(parseDson).toHaveBeenCalledTimes(1)
  })

  it('does not keep one bigger than the whole budget', async () => {
    setDsonCacheLimit(4)
    await new DsonStore(source()).load('data/huge.dsf')
    expect(dsonCacheBytes()).toBe(0)
  })
})
