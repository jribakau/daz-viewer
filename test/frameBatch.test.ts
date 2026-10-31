import { describe, expect, it, vi } from 'vitest'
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

  /** Lets the promise callbacks that have come due run. */
  const settled = () => new Promise<void>((done) => setTimeout(done))

  it('sends nothing more until the answer comes, then only the newest value', async () => {
    const c = clock()
    const sent: number[] = []
    const answers: (() => void)[] = []
    const b = frameBatch<number>(
      (m) => {
        sent.push(m.get('x')!)
        return new Promise<void>((done) => answers.push(done))
      },
      c.schedule,
      c.cancel,
    )
    b.push('x', 1)
    c.frame()
    expect(sent).toEqual([1])
    // the renderer is busy for ten frames, with the slider moving through all of them
    for (let i = 2; i <= 11; i++) {
      b.push('x', i)
      c.frame()
    }
    expect(sent).toEqual([1])
    answers.shift()!()
    await settled()
    c.frame()
    expect(sent).toEqual([1, 11])
  })

  it('at a 60 Hz drag against answers every three frames, keeps at most one value behind, and ends on the last', async () => {
    const c = clock()
    const sent: number[] = []
    let outstanding: (() => void) | null = null
    const b = frameBatch<number>(
      (m) => {
        sent.push(m.get('x')!)
        return new Promise<void>((done) => (outstanding = done))
      },
      c.schedule,
      c.cancel,
    )
    for (let frame = 1; frame <= 180; frame++) {
      b.push('x', frame)
      c.frame()
      if (frame % 3 === 0 && outstanding) {
        ;(outstanding as () => void)()
        outstanding = null
        await settled()
      }
      // never more than the frames since the last answer behind the pointer
      expect(frame - sent[sent.length - 1]).toBeLessThanOrEqual(3)
    }
    expect(sent.length).toBeLessThanOrEqual(61)
    // the pointer stops: the value it stopped on goes once the last answer is in
    ;(outstanding as (() => void) | null)?.()
    await settled()
    c.frame()
    expect(sent[sent.length - 1]).toBe(180)
  })

  it('goes on after a failed command, and flush sends without waiting', async () => {
    const c = clock()
    const sent: number[] = []
    const answers: ((why: unknown) => void)[] = []
    const b = frameBatch<number>(
      (m) => {
        sent.push(m.get('x')!)
        return new Promise<void>((_, fail) => answers.push(fail))
      },
      c.schedule,
      c.cancel,
    )
    b.push('x', 1)
    c.frame()
    b.push('x', 2)
    b.flush()
    expect(sent).toEqual([1, 2])
    answers.forEach((fail) => fail(new Error('no')))
    await settled()
    b.push('x', 3)
    c.frame()
    expect(sent).toEqual([1, 2, 3])
    answers.at(-1)!(new Error('no'))
    await settled()
  })

  it('says when every batch has sent its values and had its answers', async () => {
    // (a copy of its own: the tests above leave batches holding values)
    vi.resetModules()
    const { afterBatches, frameBatch } = await import('../src/lib/frameBatch')
    const c = clock()
    let answer = () => {}
    const b = frameBatch<number>(() => new Promise<void>((done) => (answer = done)), c.schedule, c.cancel)
    let ran = 0
    afterBatches(() => ran++)
    expect(ran).toBe(1)
    b.push('x', 1)
    afterBatches(() => ran++)
    expect(ran).toBe(1)
    c.frame()
    expect(ran).toBe(1)
    b.push('x', 2)
    answer()
    await settled()
    expect(ran).toBe(1)
    c.frame()
    answer()
    await settled()
    expect(ran).toBe(2)
  })
})
