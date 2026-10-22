// A figure load lists its Morphs folder; loads that follow do not walk the disk again.

import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'

const findFiles = vi.fn()
vi.mock('../../src/lib/ipc', () => ({ findFiles: (...a: unknown[]) => findFiles(...a) }))

const { listFiles, clearListings } = await import('../../src/lib/loaders/dson/listing')

beforeEach(() => {
  vi.useFakeTimers()
  clearListings()
  findFiles.mockReset()
  findFiles.mockResolvedValue(['data/Morphs/a.dsf'])
})
afterEach(() => vi.useRealTimers())

describe('folder listings', () => {
  it('walks a folder once for the loads that follow', async () => {
    const a = await listFiles('/lib', 'data/G9/Morphs', ['.dsf'])
    const b = await listFiles('/lib', 'data/G9/Morphs', ['.dsf'])
    expect(b).toBe(a)
    expect(findFiles).toHaveBeenCalledTimes(1)
  })

  it('shares a walk that is still running', async () => {
    await Promise.all([listFiles('/lib', 'x', ['.dsf']), listFiles('/lib', 'x', ['.dsf'])])
    expect(findFiles).toHaveBeenCalledTimes(1)
  })

  it('keeps folders, libraries and extensions apart', async () => {
    await listFiles('/lib', 'x', ['.dsf'])
    await listFiles('/lib', 'y', ['.dsf'])
    await listFiles('/other', 'x', ['.dsf'])
    await listFiles('/lib', 'x', ['.duf'])
    expect(findFiles).toHaveBeenCalledTimes(4)
  })

  it('looks again after a while, so content installed elsewhere shows up', async () => {
    await listFiles('/lib', 'x', ['.dsf'])
    vi.advanceTimersByTime(119_000)
    await listFiles('/lib', 'x', ['.dsf'])
    expect(findFiles).toHaveBeenCalledTimes(1)
    vi.advanceTimersByTime(2_000)
    await listFiles('/lib', 'x', ['.dsf'])
    expect(findFiles).toHaveBeenCalledTimes(2)
  })

  it('looks again once told the content changed', async () => {
    await listFiles('/lib', 'x', ['.dsf'])
    clearListings()
    await listFiles('/lib', 'x', ['.dsf'])
    expect(findFiles).toHaveBeenCalledTimes(2)
  })

  it('does not keep a walk that failed', async () => {
    findFiles.mockRejectedValueOnce(new Error('no such folder'))
    await expect(listFiles('/lib', 'x', ['.dsf'])).rejects.toThrow('no such folder')
    await Promise.resolve()
    await expect(listFiles('/lib', 'x', ['.dsf'])).resolves.toEqual(['data/Morphs/a.dsf'])
  })
})
