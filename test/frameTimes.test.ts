import { describe, expect, it } from 'vitest'
import { appendFrames, graphScale } from '../src/lib/frameTimes'

describe('frame-time graph', () => {
  it('scales to the first step at or above the slowest frame shown', () => {
    expect(graphScale([])).toBe(8.33)
    expect(graphScale([3, 7.9])).toBe(8.33)
    expect(graphScale([12, 16.6])).toBe(16.67)
    expect(graphScale([12, 40])).toBe(50)
    expect(graphScale([316])).toBe(500)
    expect(graphScale([60_000])).toBe(5000)
  })

  it('keeps the newest frames, up to its cap', () => {
    expect(appendFrames([1, 2], [3], 5)).toEqual([1, 2, 3])
    expect(appendFrames([1, 2, 3], [4, 5, 6], 4)).toEqual([3, 4, 5, 6])
    expect(appendFrames([], [1, 2, 3, 4, 5, 6], 2)).toEqual([5, 6])
  })
})
