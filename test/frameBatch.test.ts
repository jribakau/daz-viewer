import { describe, expect, it } from 'vitest'
import { frameBatch } from '../src/lib/frameBatch'

/** A frame clock to step by hand. */
function clock() {
  const queue = new Map<number, () => void>()
  let next = 1
  return {
    schedule: (run: () => void) => {
      queue.set(next, run)
      return next++
    },
    cancel: (h: number) => void queue.delete(h),
    frame: () => {
      const runs = [...queue.values()]
      queue.clear()
      runs.forEach((r) => r())
    },
    pending: () => queue.size,
  }
}

describe('frame batch', () => {
  it('applies the newest value of a key, once per frame, however many events came', () => {
    const c = clock()
    const applied: Map<string, number>[] = []
    const b = frameBatch<number>((m) => applied.push(m), c.schedule, c.cancel)
    for (let i = 1; i <= 16; i++) b.push('Body Weight', i / 16)
    expect(applied).toHaveLength(0)
    c.frame()
    expect(applied).toHaveLength(1)
    expect([...applied[0]]).toEqual([['Body Weight', 1]])
    c.frame()
    expect(applied).toHaveLength(1)
  })

  it('keeps every key that moved in the frame, in one call', () => {
    const c = clock()
    const applied: [string, number][][] = []
    const b = frameBatch<number>((m) => applied.push([...m]), c.schedule, c.cancel)
    b.push('a', 1)
    b.push('b', 2)
    b.push('a', 3)
    c.frame()
    expect(applied).toEqual([
      [
        ['a', 3],
        ['b', 2],
      ],
    ])
  })

  it('schedules one frame for a burst and another for the next', () => {
    const c = clock()
    const b = frameBatch<number>(() => {}, c.schedule, c.cancel)
    b.push('a', 1)
    b.push('a', 2)
    expect(c.pending()).toBe(1)
    c.frame()
    b.push('a', 3)
    expect(c.pending()).toBe(1)
  })

  it('discard drops a pending value and cancels its frame', () => {
    const c = clock()
    let calls = 0
    const b = frameBatch<number>(() => calls++, c.schedule, c.cancel)
    b.push('a', 1)
    b.discard()
    expect(c.pending()).toBe(0)
    c.frame()
    expect(calls).toBe(0)
  })

  it('flush applies at once and leaves nothing for the frame', () => {
    const c = clock()
    let calls = 0
    const b = frameBatch<number>(() => calls++, c.schedule, c.cancel)
    b.push('a', 1)
    b.flush()
    expect(calls).toBe(1)
    expect(c.pending()).toBe(0)
    c.frame()
    b.flush()
    expect(calls).toBe(1)
  })

  it('applies once per frame at any input rate: a drag costs frames, not events', () => {
    for (const hz of [125, 1000]) {
      const c = clock()
      let applies = 0
      const b = frameBatch<number>(() => applies++, c.schedule, c.cancel)
      // a half-second drag on a 60 Hz screen
      const events = hz / 2
      let nextFrame = 1000 / 60
      for (let i = 0; i < events; i++) {
        const t = (i + 1) * (1000 / hz)
        while (nextFrame <= t) {
          c.frame()
          nextFrame += 1000 / 60
        }
        b.push('Body Weight', i / events)
      }
      c.frame()
      expect(applies).toBeLessThanOrEqual(31)
      expect(applies).toBeGreaterThanOrEqual(29)
    }
  })
})
