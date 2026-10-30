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
    expect(compiling.seconds).toBe(1)
    const building = shaderBadge({ stage: 'pipeline', ms: 25600 })!
    expect(building.label).toBe('Building shaders')
    expect(building.seconds).toBe(25)
    expect(building.title).toContain('paused')
  })

  it('says work in the background holds nothing up', () => {
    const warm = shaderBadge({ stage: 'warm', ms: 5000 })!
    expect(warm.blocking).toBe(false)
    expect(warm.seconds).toBeNull()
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
