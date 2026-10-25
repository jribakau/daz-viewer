import { describe, expect, it } from 'vitest'
import { watchDisplayScale } from '../src/lib/displayScale'
import { RETRY_FIRST_MS, RETRY_MAX_MS, StreamRetry } from '../src/lib/streamRetry'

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

describe('stream retry', () => {
  function fakeTimers() {
    const pending: { fn: () => void; ms: number }[] = []
    return {
      pending,
      schedule: (fn: () => void, ms: number) => {
        pending.push({ fn, ms })
        return pending.length as unknown as ReturnType<typeof setTimeout>
      },
      cancel: () => void pending.splice(0),
      run: () => pending.shift()?.fn(),
    }
  }

  it('tries again later each time, up to a cap, once per failure', () => {
    const t = fakeTimers()
    const attempts: number[] = []
    const r = new StreamRetry((a) => attempts.push(a), t.schedule, t.cancel)
    r.failed()
    r.failed()
    expect(t.pending.map((p) => p.ms)).toEqual([RETRY_FIRST_MS])
    const delays: number[] = []
    for (let i = 0; i < 6; i++) {
      delays.push(t.pending[0].ms)
      t.run()
      r.failed()
    }
    expect(delays).toEqual([500, 1000, 2000, 4000, RETRY_MAX_MS, RETRY_MAX_MS])
    expect(attempts).toEqual([1, 2, 3, 4, 5, 6])
  })

  it('starts the delays over once a frame arrives', () => {
    const t = fakeTimers()
    const r = new StreamRetry(() => {}, t.schedule, t.cancel)
    r.failed()
    t.run()
    r.failed()
    expect(t.pending[0].ms).toBe(1000)
    r.reset()
    expect(t.pending).toHaveLength(0)
    r.failed()
    expect(t.pending[0].ms).toBe(RETRY_FIRST_MS)
  })
})
