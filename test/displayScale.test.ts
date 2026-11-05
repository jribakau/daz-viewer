import { describe, expect, it } from 'vitest'
import { watchDisplayScale } from '../src/lib/displayScale'

/** A window whose scale can be changed, firing the media query armed for the old one. */
function fakeWindow(dpr: number) {
  const listeners = new Map<string, Set<() => void>>()
  const win = {
    devicePixelRatio: dpr,
    queries: [] as string[],
    matchMedia(query: string) {
      win.queries.push(query)
      const set = listeners.get(query) ?? new Set()
      listeners.set(query, set)
      return {
        addEventListener: (_: string, fn: () => void) => set.add(fn),
        removeEventListener: (_: string, fn: () => void) => set.delete(fn),
      } as unknown as MediaQueryList
    },
    setScale(next: number) {
      const old = `(resolution: ${win.devicePixelRatio}dppx)`
      win.devicePixelRatio = next
      for (const fn of [...(listeners.get(old) ?? [])]) fn()
    },
    listening: () => [...listeners.values()].reduce((n, s) => n + s.size, 0),
  }
  return win
}

describe('display scale', () => {
  it('reports each change, watching the new scale after each', () => {
    const win = fakeWindow(1)
    const seen: number[] = []
    const stop = watchDisplayScale((s) => seen.push(s), win)
    win.setScale(1.5)
    win.setScale(2)
    expect(seen).toEqual([1.5, 2])
    expect(win.queries).toEqual(['(resolution: 1dppx)', '(resolution: 1.5dppx)', '(resolution: 2dppx)'])
    expect(win.listening()).toBe(1)
    stop()
    expect(win.listening()).toBe(0)
    win.setScale(1)
    expect(seen).toEqual([1.5, 2])
  })
})

