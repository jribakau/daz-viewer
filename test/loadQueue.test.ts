// Model loads run one at a time, in the order asked for; one that replaces the model cancels the
// others; the busy state clears once, when the last one is done.

import { describe, expect, it, vi } from 'vitest'
import { LoadQueue } from '../src/lib/loadQueue'

const tick = () => new Promise((r) => setTimeout(r, 0))

/** A load that takes as long as the test lets it: `finish()` ends it, honouring cancellation like a loader does. */
function slow(log: string[], name: string) {
  let finish!: () => void
  const work = (signal: AbortSignal) =>
    new Promise<string>((resolve, reject) => {
      log.push(`${name} start`)
      finish = () => {
        // a checkpoint: stop if it is no longer wanted
        if (signal.aborted) {
          log.push(`${name} cancelled`)
          reject(signal.reason)
        } else {
          log.push(`${name} done`)
          resolve(name)
        }
      }
    })
  return { work, finish: () => finish() }
}

describe('LoadQueue', () => {
  it('runs loads one at a time, in the order they were asked for', async () => {
    const q = new LoadQueue(() => {})
    const log: string[] = []
    const a = slow(log, 'a')
    const b = slow(log, 'b')
    const pa = q.run('add', a.work)
    const pb = q.run('add', b.work)
    await tick()
    expect(log).toEqual(['a start'])
    a.finish()
    await pa
    await tick()
    expect(log).toEqual(['a start', 'a done', 'b start'])
    b.finish()
    expect(await pb).toBe('b')
  })

  it('cancels what runs and what waits when a load replaces the model, and the replacement runs', async () => {
    const q = new LoadQueue(() => {})
    const log: string[] = []
    const a = slow(log, 'a')
    const b = slow(log, 'b')
    const c = slow(log, 'c')
    const pa = q.run('replace', a.work)
    const pb = q.run('add', b.work)
    await tick()
    const pc = q.run('replace', c.work)
    // the running one is told; the waiting one never starts
    a.finish()
    expect(await pa).toBeUndefined()
    expect(await pb).toBeUndefined()
    await tick()
    c.finish()
    expect(await pc).toBe('c')
    expect(log).toEqual(['a start', 'a cancelled', 'c start', 'c done'])
  })

  it('leaves loads asked for after a replacement alone', async () => {
    const q = new LoadQueue(() => {})
    const log: string[] = []
    const a = slow(log, 'a')
    const b = slow(log, 'b')
    const pa = q.run('replace', a.work)
    const pb = q.run('add', b.work)
    await tick()
    a.finish()
    expect(await pa).toBe('a')
    await tick()
    b.finish()
    expect(await pb).toBe('b')
  })

  it('reports a failure to its own caller and goes on with the next', async () => {
    const q = new LoadQueue(() => {})
    const failed = q.run('add', async () => {
      throw new Error('no such file')
    })
    const next = q.run('add', async () => 'ok')
    await expect(failed).rejects.toThrow('no such file')
    expect(await next).toBe('ok')
  })

  it('drops the failure of a load that was cancelled meanwhile', async () => {
    const q = new LoadQueue(() => {})
    let fail!: (e: Error) => void
    const a = q.run('replace', () => new Promise((_, reject) => (fail = reject)))
    await tick()
    void q.run('replace', async () => 'b')
    fail(new Error('torn down while loading'))
    expect(await a).toBeUndefined()
  })

  it('clears the busy state once, when the last load is done', async () => {
    const idle = vi.fn()
    const q = new LoadQueue(idle)
    expect(q.idle).toBe(true)
    const log: string[] = []
    const a = slow(log, 'a')
    const b = slow(log, 'b')
    const pa = q.run('add', a.work)
    const pb = q.run('add', b.work)
    expect(q.idle).toBe(false)
    await tick()
    a.finish()
    await pa
    await tick()
    // b still waits or runs: not idle, and the first load's end didn't clear it
    expect(idle).not.toHaveBeenCalled()
    expect(q.idle).toBe(false)
    b.finish()
    await pb
    await tick()
    expect(idle).toHaveBeenCalledTimes(1)
    expect(q.idle).toBe(true)
  })

  it('drops a load cancelled before its turn without starting it, and still goes idle', async () => {
    const idle = vi.fn()
    const q = new LoadQueue(idle)
    const started = vi.fn()
    const first = q.run('add', async () => started('first'))
    const second = q.run('replace', async () => started('second'))
    expect(await first).toBeUndefined()
    await second
    await tick()
    expect(started.mock.calls).toEqual([['second']])
    expect(idle).toHaveBeenCalledTimes(1)
  })

  it('holds the queue for a load that ignores its signal, until it ends', async () => {
    const idle = vi.fn()
    const q = new LoadQueue(idle)
    let end!: () => void
    const stubborn = q.run('add', () => new Promise<void>((r) => (end = r)))
    await tick()
    const next = q.run('replace', async () => 'next')
    await tick()
    // the stubborn one was told to stop but hasn't: the replacement waits, it doesn't race it
    expect(idle).not.toHaveBeenCalled()
    end()
    expect(await stubborn).toBeUndefined()
    expect(await next).toBe('next')
  })
})
