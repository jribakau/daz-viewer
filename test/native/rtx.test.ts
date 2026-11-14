import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import { advancedChanged, advancedDefaults, DRIVER_CACHE_FULL, RtxQuality, stillDone, stillSampleRange, waitForStill, type RtxPhase, type RtxStatus } from '../../src/lib/native/rtx'
import { defaultSettings, type Settings } from '../../src/lib/ipc'

function setup(opts: { statuses?: RtxStatus[]; settings?: Partial<Settings> } = {}) {
  const phases: (RtxPhase | null)[] = []
  const sets: Record<string, unknown>[] = []
  const progress: [number, number][] = []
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
    progress: (done, max) => progress.push([done, max]),
    rtx: () => true,
    playing: () => false,
    settings: () => ({ ...defaultSettings, rtxRefine: true, ...opts.settings }),
  })
  return { q, phases, sets, progress, polls: () => polls }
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
    await vi.advanceTimersByTimeAsync(250)
    expect(phases.at(-1)).toBe('refining')
    await vi.advanceTimersByTimeAsync(300)
    expect(phases.at(-1)).toBe('done')
  })

  it("counts the still's samples for the badge, up to the last", async () => {
    const { q, phases, progress } = setup({
      statuses: [{ refining: true, samples: 12, maxSamples: 256 }, { refining: true, samples: 140, maxSamples: 256 }, { refining: false, converged: true, samples: 256, maxSamples: 256 }],
    })
    await q.start()
    await vi.advanceTimersByTimeAsync(3000)
    expect(phases.at(-1)).toBe('done')
    expect(progress).toEqual([[12, 256], [140, 256], [256, 256]])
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

  it("prepares while the scene's textures cook, then refines once and is done", async () => {
    const cooking: number[] = []
    const phases: (RtxPhase | null)[] = []
    let polls = 0
    const statuses: RtxStatus[] = [{ refining: false, texturesCooking: 40 }, { refining: false, texturesCooking: 3 }, { refining: true, samples: 8, maxSamples: 256 }, { refining: false, converged: true }]
    const q = new RtxQuality({
      set: () => Promise.resolve(),
      status: () => Promise.resolve(statuses[Math.min(polls++, statuses.length - 1)]),
      phase: (p) => phases.push(p),
      cooking: (left) => cooking.push(left),
      rtx: () => true,
      playing: () => false,
      settings: () => ({ ...defaultSettings, rtxRefine: true }),
    })
    await q.start()
    await vi.advanceTimersByTimeAsync(3000)
    expect(phases).toEqual(['moving', 'preparing', 'refining', 'done'])
    expect(cooking).toEqual([40, 3])
  })

  it("the app's own modes send their still only once the textures are in", async () => {
    const { q, sets } = setup({ settings: { rtxDenoise: false }, statuses: [{ refining: false, texturesCooking: 2 }, { refining: false, texturesCooking: 1 }, { refining: true }] })
    await q.start()
    const before = sets.length
    await vi.advanceTimersByTimeAsync(700)
    expect(sets.length).toBe(before)
    await vi.advanceTimersByTimeAsync(300)
    expect(sets.slice(before)).toEqual([{ dlssEnable: false, scatterAsThin: 0 }])
    // asked again, the still isn't sent twice
    await vi.advanceTimersByTimeAsync(1000)
    expect(sets.length).toBe(before + 1)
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

  it('sets the renderer up for its own hand-off: DLSS moving, the denoiser for the still, the thin preview on DLSS frames', async () => {
    const { q, sets } = setup()
    await q.start()
    expect(sets[0]).toMatchObject({ dlssEnable: true, rrStillEnable: true, rrStillAutoDenoiseSpp: 8, scatterAsThin: 2, ptMaxSamples: defaultSettings.rtxMaxFrames, ptSamples: 1, ptAdaptiveSampling: false })
    // OIDN and OptiX are gone from the renderer, which would refuse their parameters
    expect(sets.some((s) => Object.keys(s).some((k) => /^(oidn|optix)/.test(k)))).toBe(false)
    // the app shows the frames the renderer presents into its window: the JPEG stream's settings are the headless tools'
    expect(sets.some((s) => 'streamQuality' in s || 'streamFullChroma' in s)).toBe(false)
    expect(sets.some((s) => 'ptFireflyClamp' in s)).toBe(false)
  })

  it("sends the moving view's bounces and hair, the glass allowance and the still's quality", async () => {
    const { q, sets } = setup()
    await q.start()
    expect(sets[0]).toMatchObject({ ptMaxDepth: 32, ptMaxDepthDlss: 8, ptHairCutDlss: 4, ptGlassBounces: 8, ptAdaptiveStop: true, ptAdaptiveThreshold: 0.09, ptAdaptiveMin: 128 })
    const fast = setup({ settings: { rtxMovingBounces: 4, rtxMovingHair: 'full', rtxGlassBounces: 0, rtxStillQuality: 'fast' } })
    await fast.q.start()
    expect(fast.sets[0]).toMatchObject({ ptMaxDepthDlss: 4, ptHairCutDlss: 0, ptGlassBounces: 0, ptAdaptiveStop: true, ptAdaptiveThreshold: 0.13, ptAdaptiveMin: 64 })
    const exact = setup({ settings: { rtxStillQuality: 'exact' } })
    await exact.q.start()
    expect(exact.sets[0]).toMatchObject({ ptAdaptiveStop: false })
  })

  it("Still quality Custom sends its own noise threshold and minimum samples, kept within what the renderer takes", async () => {
    const custom = setup({ settings: { rtxStillQuality: 'custom', rtxNoiseThreshold: 0.05, rtxMinSamples: 256 } })
    await custom.q.start()
    expect(custom.sets[0]).toMatchObject({ ptAdaptiveStop: true, ptAdaptiveThreshold: 0.05, ptAdaptiveMin: 256 })
    // the two numbers are Custom's alone: a named quality keeps its own
    const balanced = setup({ settings: { rtxStillQuality: 'balanced', rtxNoiseThreshold: 0.05, rtxMinSamples: 256 } })
    await balanced.q.start()
    expect(balanced.sets[0]).toMatchObject({ ptAdaptiveThreshold: 0.09, ptAdaptiveMin: 128 })
    // a file edited by hand: the renderer refuses a batch with a value out of its range
    const wild = setup({ settings: { rtxStillQuality: 'custom', rtxNoiseThreshold: 0, rtxMinSamples: Number.NaN } })
    await wild.q.start()
    expect(wild.sets[0]).toMatchObject({ ptAdaptiveThreshold: 0.01, ptAdaptiveMin: 128 })
  })

  it('sends no time limit and the Advanced settings as the renderer starts with them', async () => {
    const { q, sets } = setup()
    await q.start()
    expect(sets[0]).toMatchObject({ ptTimeLimit: 0, ptClampStillScale: 1, ptRegularize: 1, ptLightTree: true, ptLightCandidates: 1, ptSampler: 1, ptSeed: 0 })
    expect(advancedChanged(defaultSettings, defaultSettings)).toBe(false)
  })

  it('sends the time limit and the Advanced settings as set', async () => {
    const settings: Partial<Settings> = { rtxTimeLimit: 30, rtxStillClamp: 0, rtxGlossyFilter: 'always', rtxLightTree: false, rtxLightCandidates: 4, rtxPattern: 'random', rtxSeed: 7 }
    const { q, sets } = setup({ settings })
    await q.start()
    expect(sets[0]).toMatchObject({ ptTimeLimit: 30, ptClampStillScale: 0, ptRegularize: 2, ptLightTree: false, ptLightCandidates: 4, ptSampler: 0, ptSeed: 7 })
    const never = setup({ settings: { rtxGlossyFilter: 'never' } })
    await never.q.start()
    expect(never.sets[0]).toMatchObject({ ptRegularize: 0 })
    // the limit is a still's: with Refine when still off the view is DLSS's frames, which it must not stop
    const moving = setup({ settings: { rtxTimeLimit: 30, rtxRefine: false } })
    await moving.q.start()
    expect(moving.sets[0]).toMatchObject({ ptTimeLimit: 0 })
    // Reset puts the Advanced settings back and leaves the time limit, which is not one of them
    const all = { ...defaultSettings, ...settings }
    expect(advancedChanged(all, defaultSettings)).toBe(true)
    const back = { ...all, ...advancedDefaults(defaultSettings) }
    expect(advancedChanged(back, defaultSettings)).toBe(false)
    expect(back.rtxTimeLimit).toBe(30)
  })

  it('a stored Advanced value the tab does not offer goes as the default', async () => {
    const { q, sets } = setup({
      settings: { rtxTimeLimit: -5, rtxStillClamp: Number.NaN, rtxGlossyFilter: 'sometimes' as never, rtxLightCandidates: 99, rtxPattern: 'halton' as never, rtxSeed: -3 },
    })
    await q.start()
    expect(sets[0]).toMatchObject({ ptTimeLimit: 0, ptClampStillScale: 1, ptRegularize: 1, ptLightCandidates: 16, ptSampler: 1, ptSeed: 0 })
  })

  it("sends the eye's caustic, on unless the Render tab says otherwise", async () => {
    const { q, sets } = setup()
    await q.start()
    expect(sets[0]).toMatchObject({ ptEyeCaustic: true })
    const off = setup({ settings: { rtxEyeCaustic: false } })
    await off.q.start()
    expect(off.sets[0]).toMatchObject({ ptEyeCaustic: false })
  })

  it("sends whether measured skin comes back at its map face-on, off unless the Render tab says so", async () => {
    const { q, sets } = setup()
    await q.start()
    expect(sets[0]).toMatchObject({ ptSkinFaceOn: false })
    const on = setup({ settings: { rtxSkinFaceOn: true } })
    await on.q.start()
    expect(on.sets[0]).toMatchObject({ ptSkinFaceOn: true })
  })

  it('sends the light reuse off, for the moving view and the still', async () => {
    const { q, sets } = setup()
    await q.start()
    expect(sets[0]).toMatchObject({ ptLightReuseDlss: false, ptLightReuse: false })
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

  it('denoises the still with ray reconstruction as it refines and its final image, Keep detail pixel by pixel', async () => {
    const rr = setup({ settings: { rtxKeepDetail: 0.4 } })
    await rr.q.start()
    expect(rr.sets[0]).toMatchObject({ rrStillEnable: true, rrStillBlendMax: 0, rrStillAutoDenoiseSpp: 8, dlssEnable: true })
    expect(rr.sets[0].rrStillKeepNoise).toBeCloseTo(0.02, 6) // the default: what measured best
    const none = setup({ settings: { rtxKeepDetail: 0 } })
    await none.q.start()
    expect(none.sets[0]).toMatchObject({ rrStillKeepNoise: 0 })
    const off = setup({ settings: { rtxDenoise: false } })
    await off.q.start()
    expect(off.sets[0]).toMatchObject({ rrStillEnable: false })
  })

  it("sends the moving view's bounce cache as the Render tab has it", async () => {
    const { q, sets } = setup()
    await q.start()
    expect(sets[0]).toMatchObject({ ptRadianceCache: false })
    const on = setup({ settings: { rtxBounceCache: true } })
    await on.q.start()
    expect(on.sets[0]).toMatchObject({ ptRadianceCache: true })
  })

  it('never asks a DLSS frame for more than its one sample: the DLSS refine is gone', async () => {
    const { q, sets } = setup({ statuses: [{ refining: false }] })
    await q.start()
    await vi.advanceTimersByTimeAsync(2000)
    q.touch()
    expect(sets.some((s) => 'ptSamplesDlss' in s)).toBe(false)
  })

  it('accumulating without the denoiser leaves DLSS for the still and comes back on a touch', async () => {
    const { q, sets } = setup({ settings: { rtxDenoise: false }, statuses: [{ refining: true }] })
    await q.start()
    expect(sets[0]).toMatchObject({ rrStillEnable: false })
    await vi.advanceTimersByTimeAsync(600)
    expect(sets.at(-1)).toEqual({ dlssEnable: false, scatterAsThin: 0 })
    q.touch()
    expect(sets.at(-1)).toEqual({ dlssEnable: true, scatterAsThin: 2 })
  })

  it('with Refine when still off, the still never comes', async () => {
    const { q, sets, polls } = setup({ settings: { rtxRefine: false } })
    await q.start()
    expect(sets[0]).toMatchObject({ rrStillEnable: false })
    const before = sets.length
    await vi.advanceTimersByTimeAsync(3000)
    expect(sets.length).toBe(before)
    expect(polls()).toBe(0)
  })
})

describe('RtxQuality parameter batches', () => {
  beforeEach(() => vi.useFakeTimers())
  afterEach(() => vi.useRealTimers())

  it('tells the user when the renderer refuses the settings at the start', async () => {
    const warned: string[] = []
    const q = new RtxQuality({
      set: () => Promise.reject(new Error('timed out waiting for the renderer; the command was dropped')),
      status: () => Promise.resolve({ refining: false }),
      phase: () => {},
      rtx: () => true,
      playing: () => false,
      settings: () => ({ ...defaultSettings, rtxRefine: true }),
      warn: (m) => warned.push(m),
    })
    await q.start()
    expect(warned).toHaveLength(1)
    expect(warned[0]).toContain('timed out')
  })

  it('a parameter this renderer build lacks is dropped, the rest sent, and the user told once', async () => {
    const sets: Record<string, unknown>[] = []
    const warned: string[] = []
    const q = new RtxQuality({
      set: (v) => {
        sets.push({ ...v })
        return 'dlssHandoffDelayMs' in v ? Promise.reject(new Error('unknown exposed parameter: dlssHandoffDelayMs')) : Promise.resolve()
      },
      status: () => Promise.resolve({ refining: false }),
      phase: () => {},
      rtx: () => true,
      playing: () => false,
      settings: () => ({ ...defaultSettings, rtxRefine: true }),
      warn: (m) => warned.push(m),
    })
    await q.start()
    expect(sets[0]).toHaveProperty('dlssHandoffDelayMs')
    expect(sets[1]).not.toHaveProperty('dlssHandoffDelayMs')
    expect(sets[1]).toHaveProperty('ptMaxDepth')
    q.applySettings()
    await vi.advanceTimersByTimeAsync(10)
    expect(warned).toHaveLength(1)
    expect(warned[0]).toContain('dlssHandoffDelayMs')
  })

  it("any other refusal is the caller's", async () => {
    const q = new RtxQuality({
      set: () => Promise.reject(new Error('the renderer is stopping')),
      status: () => Promise.resolve({ refining: false }),
      phase: () => {},
      rtx: () => true,
      playing: () => false,
      settings: () => ({ ...defaultSettings, rtxRefine: true }),
    })
    const warn = vi.spyOn(console, 'warn').mockImplementation(() => {})
    await q.start()
    expect(warn).toHaveBeenCalled()
    warn.mockRestore()
  })
})

describe('RtxQuality driver cache', () => {
  beforeEach(() => vi.useFakeTimers())
  afterEach(() => vi.useRealTimers())

  it("says once that the driver's shader cache is full", async () => {
    const notices: string[] = []
    const q = new RtxQuality({
      set: () => Promise.resolve(),
      status: () => Promise.resolve({ refining: true, driverCacheFull: true }),
      notice: (m) => notices.push(m),
      phase: () => {},
      rtx: () => true,
      playing: () => false,
      settings: () => ({ ...defaultSettings, rtxRefine: true }),
    })
    await q.start()
    await vi.advanceTimersByTimeAsync(5000)
    q.touch()
    await vi.advanceTimersByTimeAsync(5000)
    expect(notices).toEqual([DRIVER_CACHE_FULL])
  })
})

describe('stillDone', () => {
  it('an accumulation is done when converged, not while refining or during the hand-off', () => {
    expect(stillDone({ refining: true, still: true, converged: false, complete: false })).toBe(false)
    // the hand-off delay's DLSS frames: no still yet, the count held
    expect(stillDone({ refining: false, still: false, converged: false, complete: false })).toBe(false)
    expect(stillDone({ refining: false, still: true, converged: true, complete: true })).toBe(true)
  })
  it('a DLSS view is done at its sample cap', () => {
    expect(stillDone({ refining: false, still: false, converged: false, complete: true })).toBe(true)
  })
  it('nothing is done while textures still cook: they would land in the image after', () => {
    expect(stillDone({ refining: false, still: false, converged: false, complete: true, texturesCooking: 4 })).toBe(false)
    expect(stillDone({ refining: false, still: true, converged: true, complete: true, texturesCooking: 1 })).toBe(false)
  })
})

describe('waitForStill', () => {
  beforeEach(() => vi.useFakeTimers())
  afterEach(() => vi.useRealTimers())

  function host(statuses: RtxStatus[]) {
    let polls = 0
    return { status: () => Promise.resolve(statuses[Math.min(polls++, statuses.length - 1)]), polls: () => polls }
  }

  it('waits for the frame to have the size, then for the still to converge', async () => {
    const old = { refining: false, still: true, converged: true, complete: true, width: 1920, height: 1080 }
    const h = host([old, old, { ...old, width: 3840, height: 2160, converged: false, complete: false, still: false }, { ...old, width: 3840, height: 2160, converged: false, complete: false, refining: true }, { ...old, width: 3840, height: 2160 }])
    const labels: string[] = []
    const p = waitForStill(h.status, { width: 3840, height: 2160, timeoutMs: 60_000, onProgress: (l) => labels.push(l) })
    await vi.advanceTimersByTimeAsync(5000)
    await expect(p).resolves.toBe('done')
    expect(h.polls()).toBe(5)
    expect(labels).toEqual(['Resizing', 'Resizing', 'Refining', 'Refining'])
  })

  it('a renderer without the size in its status is given the old fixed delay', async () => {
    const h = host([{ refining: false, converged: true }])
    const p = waitForStill(h.status, { width: 100, height: 100, timeoutMs: 60_000 })
    await vi.advanceTimersByTimeAsync(1000)
    await expect(p).resolves.toBe('done')
  })

  it('gives up on the size, and on the still, in time', async () => {
    const h = host([{ refining: false, width: 1, height: 1 }])
    const p = waitForStill(h.status, { width: 2, height: 2, timeoutMs: 60_000, sizeTimeoutMs: 1000 })
    p.catch(() => {})
    await vi.advanceTimersByTimeAsync(2000)
    await expect(p).rejects.toThrow(/did not take the size/)
    const h2 = host([{ refining: true, still: true, width: 2, height: 2 }])
    const p2 = waitForStill(h2.status, { width: 2, height: 2, timeoutMs: 1500 })
    await vi.advanceTimersByTimeAsync(3000)
    await expect(p2).resolves.toBe('timeout')
  })

  it('a cancelled export stops asking', async () => {
    const h = host([{ refining: true, still: true, width: 2, height: 2 }])
    const abort = new AbortController()
    const p = waitForStill(h.status, { width: 2, height: 2, timeoutMs: 60_000, signal: abort.signal })
    await vi.advanceTimersByTimeAsync(1000)
    abort.abort()
    await vi.advanceTimersByTimeAsync(1000)
    await expect(p).resolves.toBe('cancelled')
  })
})

describe('stillSampleRange', () => {
  it('maps from the still quality minimum to the cap when the stop can end a pixel early', () => {
    expect(stillSampleRange({ rtxStillQuality: 'fast', rtxMaxFrames: 512 })).toEqual({ min: 64, cap: 512, stops: true })
    expect(stillSampleRange({ rtxStillQuality: 'balanced', rtxMaxFrames: 1024 })).toEqual({ min: 128, cap: 1024, stops: true })
  })

  it('has nothing to map at Exact, or with the minimum at or past the cap', () => {
    expect(stillSampleRange({ rtxStillQuality: 'exact', rtxMaxFrames: 512 }).stops).toBe(false)
    expect(stillSampleRange({ rtxStillQuality: 'fast', rtxMaxFrames: 64 }).stops).toBe(false)
    expect(stillSampleRange({ rtxStillQuality: 'balanced', rtxMaxFrames: 64 }).stops).toBe(false)
  })

  it("maps from Custom's own minimum", () => {
    expect(stillSampleRange({ rtxStillQuality: 'custom', rtxMinSamples: 32, rtxMaxFrames: 512 })).toEqual({ min: 32, cap: 512, stops: true })
    expect(stillSampleRange({ rtxStillQuality: 'custom', rtxMinSamples: 512, rtxMaxFrames: 512 }).stops).toBe(false)
  })
})
