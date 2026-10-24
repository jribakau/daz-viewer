import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import { RtxQuality, type RtxPhase } from '../../src/lib/native/rtx'
import { defaultSettings, type Settings } from '../../src/lib/ipc'

function setup(opts: { refiningFor?: number; settings?: Partial<Settings> } = {}) {
  const phases: (RtxPhase | null)[] = []
  const sets: Record<string, unknown>[] = []
  let polls = 0
  const q = new RtxQuality({
    set: (values) => {
      sets.push(values)
      return Promise.resolve()
    },
    // refining for the first `refiningFor` polls, then done
    status: () => Promise.resolve({ refining: polls++ < (opts.refiningFor ?? 1) }),
    phase: (p) => phases.push(p),
    rtx: () => true,
    playing: () => false,
    settings: () => ({ ...defaultSettings, rtxRefine: true, ...opts.settings }),
  })
  return { q, phases, sets, polls: () => polls }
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

describe('RtxQuality parameters', () => {
  beforeEach(() => vi.useFakeTimers())
  afterEach(() => vi.useRealTimers())

  it('leaves the firefly clamp to the lighting, in both views', async () => {
    const { q, sets } = setup()
    await q.start()
    await vi.advanceTimersByTimeAsync(600)
    expect(sets.length).toBeGreaterThan(1)
    expect(sets.some((s) => 'ptFireflyClamp' in s)).toBe(false)
  })

  it('the still denoises every other frame at full chroma', async () => {
    const { q, sets } = setup()
    await q.start()
    await vi.advanceTimersByTimeAsync(600)
    expect(sets.at(-1)).toMatchObject({ dlssEnable: false, optixAutoDenoiseInterval: 2, streamQuality: 95, streamFullChroma: true })
  })

  it('the DLSS still sends no sample count, which the renderer would ignore', async () => {
    const { q, sets } = setup({ settings: { rtxRefineMode: 'dlss', rtxStillSamples: 8 } })
    await q.start()
    await vi.advanceTimersByTimeAsync(600)
    expect(sets.at(-1)).not.toHaveProperty('ptSamples')
    expect(sets.at(-1)).not.toHaveProperty('dlssEnable')
  })

  it('stop puts the stream back to the moving encoding', async () => {
    const { q, sets } = setup()
    await q.start()
    await vi.advanceTimersByTimeAsync(600)
    q.stop()
    expect(sets.at(-1)).toEqual({ streamQuality: 92, streamFullChroma: false })
  })
})
