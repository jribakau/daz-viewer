import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import { RtxQuality, type RtxPhase } from '../../src/lib/native/rtx'
import { defaultSettings } from '../../src/lib/ipc'
import { defaultRaster } from '../../src/lib/options'

function setup(opts: { refiningFor?: number } = {}) {
  const phases: (RtxPhase | null)[] = []
  let polls = 0
  const q = new RtxQuality({
    set: () => Promise.resolve(),
    // refining for the first `refiningFor` polls, then done
    status: () => Promise.resolve({ refining: polls++ < (opts.refiningFor ?? 1) }),
    phase: (p) => phases.push(p),
    rtx: () => true,
    playing: () => false,
    settings: () => ({ ...defaultSettings, rtxRefine: true }),
    raster: () => ({ ...defaultRaster }),
  })
  return { q, phases, polls: () => polls }
}

describe('RtxQuality phases', () => {
  beforeEach(() => vi.useFakeTimers())
  afterEach(() => vi.useRealTimers())

  it('goes moving, refining, then done once the renderer says so', async () => {
    const { q, phases } = setup({ refiningFor: 2 })
    await q.start()
    expect(phases.at(-1)).toBe('moving')
    await vi.advanceTimersByTimeAsync(500)
    expect(phases.at(-1)).toBe('refining')
    await vi.advanceTimersByTimeAsync(2000)
    expect(phases.at(-1)).toBe('refining')
    await vi.advanceTimersByTimeAsync(1000)
    expect(phases.at(-1)).toBe('done')
  })

  it('a touch while refining is back to moving and stops asking', async () => {
    const { q, phases, polls } = setup({ refiningFor: 100 })
    await q.start()
    await vi.advanceTimersByTimeAsync(1600)
    expect(phases.at(-1)).toBe('refining')
    q.touch()
    expect(phases.at(-1)).toBe('moving')
    const asked = polls()
    await vi.advanceTimersByTimeAsync(300)
    expect(polls()).toBe(asked)
  })

  it('stop clears the phase', async () => {
    const { q, phases } = setup()
    await q.start()
    q.stop()
    expect(phases.at(-1)).toBeNull()
  })
})
