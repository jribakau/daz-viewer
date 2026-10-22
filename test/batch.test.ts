import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import { batched } from '../src/lib/batch'

describe('batched', () => {
  beforeEach(() => vi.useFakeTimers())
  afterEach(() => vi.useRealTimers())

  it('hands a burst over once, after it has been quiet', () => {
    const flush = vi.fn()
    const add = batched<string>(500, flush)
    add('a')
    vi.advanceTimersByTime(400)
    add('b')
    vi.advanceTimersByTime(400)
    // the second one restarted the wait
    expect(flush).not.toHaveBeenCalled()
    vi.advanceTimersByTime(100)
    expect(flush).toHaveBeenCalledTimes(1)
    expect(flush).toHaveBeenCalledWith(['a', 'b'])
  })

  it('starts a new batch after one is handed over', () => {
    const flush = vi.fn()
    const add = batched<number>(100, flush)
    add(1)
    vi.advanceTimersByTime(100)
    add(2)
    vi.advanceTimersByTime(100)
    expect(flush.mock.calls).toEqual([[[1]], [[2]]])
  })
})
