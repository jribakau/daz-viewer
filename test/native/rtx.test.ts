import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import { RtxQuality, type RtxPhase, type RtxStatus } from '../../src/lib/native/rtx'
import { defaultSettings, type Settings } from '../../src/lib/ipc'

function setup(opts: { statuses?: RtxStatus[]; settings?: Partial<Settings> } = {}) {
  const phases: (RtxPhase | null)[] = []
  const sets: Record<string, unknown>[] = []
  let polls = 0
  // the renderer's answers in turn; the last one repeats
  const statuses = opts.statuses ?? [{ refining: true }, { refining: false, converged: true }]
  const q = new RtxQuality({
    set: (values) => {
      sets.push(values)
      return Promise.resolve()
    },
    status: () => Promise.resolve(statuses[Math.min(polls++, statuses.length - 1)]),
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

  it('goes moving, refining, then done once the renderer says the still converged', async () => {
    const { q, phases } = setup({ statuses: [{ refining: true }, { refining: true }, { refining: false, converged: true }] })
    await q.start()
    expect(phases.at(-1)).toBe('moving')
    await vi.advanceTimersByTimeAsync(500)
    expect(phases.at(-1)).toBe('refining')
    await vi.advanceTimersByTimeAsync(1000)
    expect(phases.at(-1)).toBe('refining')
    await vi.advanceTimersByTimeAsync(1100)
    expect(phases.at(-1)).toBe('done')
  })

  it('a touch while refining is back to moving and stops asking', async () => {
    const { q, phases, polls } = setup({ statuses: [{ refining: true }] })
    await q.start()
    await vi.advanceTimersByTimeAsync(1600)
    expect(phases.at(-1)).toBe('refining')
    q.touch()
    expect(phases.at(-1)).toBe('moving')
    // no more polls until the countdown has run again
    const asked = polls()
    await vi.advanceTimersByTimeAsync(400)
    expect(polls()).toBe(asked)
  })

  it('stop clears the phase', async () => {
    const { q, phases } = setup()
    await q.start()
    q.stop()
    expect(phases.at(-1)).toBeNull()
  })

  it('the DLSS still is done when the sample cap is reached', async () => {
    const { q, phases } = setup({ settings: { rtxRefineMode: 'dlss' }, statuses: [{ refining: false }, { refining: false, complete: true }] })
    await q.start()
    await vi.advanceTimersByTimeAsync(600)
    expect(phases.at(-1)).toBe('refining')
    await vi.advanceTimersByTimeAsync(1100)
    expect(phases.at(-1)).toBe('done')
  })
})

describe('RtxQuality parameters', () => {
  beforeEach(() => vi.useFakeTimers())
  afterEach(() => vi.useRealTimers())

  it('sets the renderer up for its own hand-off: DLSS moving, the denoiser for the still, the thin preview on DLSS frames', async () => {
    const { q, sets } = setup()
    await q.start()
    expect(sets[0]).toMatchObject({ dlssEnable: true, optixEnable: true, optixAutoDenoiseSpp: 2, scatterAsThin: 2, ptMaxSamples: defaultSettings.rtxMaxFrames, ptAdaptiveSampling: true })
    expect(sets[0]).toMatchObject({ streamQuality: 92, streamFullChroma: false })
    expect(sets.some((s) => 'ptFireflyClamp' in s)).toBe(false)
  })

  it('sends nothing for the still when the renderer hands off', async () => {
    const { q, sets } = setup()
    await q.start()
    const before = sets.length
    await vi.advanceTimersByTimeAsync(2000)
    q.touch()
    await vi.advanceTimersByTimeAsync(10)
    expect(sets.length).toBe(before)
  })

  it('the DLSS still is the volume skin under DLSS, and a touch the thin preview again', async () => {
    const { q, sets } = setup({ settings: { rtxRefineMode: 'dlss' }, statuses: [{ refining: false }] })
    await q.start()
    expect(sets[0]).toMatchObject({ optixEnable: false })
    await vi.advanceTimersByTimeAsync(600)
    expect(sets.at(-1)).toEqual({ scatterAsThin: 0 })
    q.touch()
    expect(sets.at(-1)).toEqual({ scatterAsThin: 2 })
  })

  it('accumulating without the denoiser leaves DLSS for the still and comes back on a touch', async () => {
    const { q, sets } = setup({ settings: { rtxDenoise: false }, statuses: [{ refining: true }] })
    await q.start()
    expect(sets[0]).toMatchObject({ optixEnable: false })
    await vi.advanceTimersByTimeAsync(600)
    expect(sets.at(-1)).toEqual({ dlssEnable: false, scatterAsThin: 0 })
    q.touch()
    expect(sets.at(-1)).toEqual({ dlssEnable: true, scatterAsThin: 2 })
  })

  it('with Refine when still off, the still never comes', async () => {
    const { q, sets, polls } = setup({ settings: { rtxRefine: false } })
    await q.start()
    expect(sets[0]).toMatchObject({ optixEnable: false })
    const before = sets.length
    await vi.advanceTimersByTimeAsync(3000)
    expect(sets.length).toBe(before)
    expect(polls()).toBe(0)
  })
})
