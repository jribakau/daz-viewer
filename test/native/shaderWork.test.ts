import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import { shaderBadge, watchShaderWork, type ShaderWork } from '../../src/lib/native/shaderWork'

describe('shaderBadge', () => {
  it('says nothing when nothing is being built', () => {
    expect(shaderBadge(null)).toBeNull()
    expect(shaderBadge(undefined)).toBeNull()
  })

  it('leaves out a build from the cache, which is no wait', () => {
    expect(shaderBadge({ stage: 'pipeline', ms: 20 })).toBeNull()
    expect(shaderBadge({ stage: 'warm', ms: 70 })).toBeNull()
  })

  it('says a build holds the view, and for how long', () => {
    const compiling = shaderBadge({ stage: 'compile', ms: 1900 })!
    expect(compiling.label).toBe('Compiling shaders')
    expect(compiling.blocking).toBe(true)
    expect(compiling.detail).toBe('1 s')
    const building = shaderBadge({ stage: 'pipeline', ms: 25600 })!
    expect(building.label).toBe('Building shaders')
    expect(building.detail).toBe('25 s')
    expect(building.title).toContain('paused')
  })

  it('shows how many are done and how long the last build took, as far as it knows', () => {
    const both = { stage: 'pipeline', ms: 21400, done: 1, total: 2, lastMs: 23476 } as const
    expect(shaderBadge(both)!.detail).toBe('1 of 2 done · 21 of about 23 s')
    expect(shaderBadge({ ...both, done: 0 })!.detail).toBe('0 of 2 done · 21 of about 23 s')
    // past it there is nothing to go by
    expect(shaderBadge({ ...both, ms: 30000 })!.detail).toBe('1 of 2 done · 30 s')
    // one alone has nothing to count, and with nothing on record there is only the time
    expect(shaderBadge({ stage: 'pipeline', ms: 21400, done: 0, total: 1, lastMs: 0 })!.detail).toBe('21 s')
    // a Slang compile is not what the last build's time is of
    expect(shaderBadge({ ...both, stage: 'compile' })!.detail).toBe('21 s')
  })

  it('says work in the background holds nothing up', () => {
    const warm = shaderBadge({ stage: 'warm', ms: 5000 })!
    expect(warm.blocking).toBe(false)
    expect(warm.detail).toBe('5 s')
    expect(shaderBadge({ stage: 'warm', ms: 12000, done: 1, total: 2, lastMs: 20000 })!.detail).toBe('1 of 2 done · 12 of about 20 s')
    expect(warm.title).toContain('keep working')
  })
})

describe('watchShaderWork', () => {
  beforeEach(() => vi.useFakeTimers())
  afterEach(() => vi.useRealTimers())

  it('hands on what /stats reports, and nothing for what it does not know', async () => {
    const seen: (ShaderWork | null)[] = []
    const answers = [{ shaderWork: { stage: 'pipeline', ms: 900 } }, { shaderWork: { stage: '', ms: 0 } }, {}, null]
    let i = 0
    const stop = watchShaderWork(() => Promise.resolve(answers[i++]), (w) => seen.push(w))
    await vi.advanceTimersByTimeAsync(2000)
    expect(seen).toEqual([{ stage: 'pipeline', ms: 900 }, null, null, null])
    stop()
  })

  it('asks once at a time, and takes a failed answer as nothing', async () => {
    let asked = 0
    let answer: (v: null) => void = () => {}
    const seen: (ShaderWork | null)[] = []
    const stop = watchShaderWork(() => {
      asked++
      return new Promise((resolve) => (answer = resolve))
    }, (w) => seen.push(w))
    await vi.advanceTimersByTimeAsync(3000)
    expect(asked).toBe(1)
    answer(null)
    await vi.advanceTimersByTimeAsync(500)
    expect(asked).toBe(2)
    expect(seen).toEqual([null])
    stop()
  })

  it('clears the badge when it stops, and ignores an answer after that', async () => {
    const seen: (ShaderWork | null)[] = []
    let answer: (v: { shaderWork: { stage: string; ms: number } }) => void = () => {}
    const stop = watchShaderWork(() => new Promise((resolve) => (answer = resolve)), (w) => seen.push(w))
    await vi.advanceTimersByTimeAsync(500)
    stop()
    answer({ shaderWork: { stage: 'pipeline', ms: 900 } })
    await vi.advanceTimersByTimeAsync(0)
    expect(seen).toEqual([null])
  })
})
