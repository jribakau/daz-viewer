// RTX quality on the renderer: the Render tab's settings as renderer parameters (`params.set`), and
// the phase of its view for the viewport's badge.
//
// The renderer switches between its two RTX views itself. DLSS Ray Reconstruction rebuilds each
// frame from one sample per pixel while the camera or the scene changes (fast, but soft), skin as
// the thin preview; the frame after the view stops begins an accumulation that the still's denoiser
// (ray reconstruction over the accumulation) cleans on its schedule, shown blended from DLSS's last image as the samples come in; it waits 0.4 s
// of stillness first, as input arrives slower than frames render and a pause of one frame
// is no still. The thin
// preview goes with the DLSS frames (`scatterAsThin` 2), so nothing here resets the
// accumulation once it runs. Anything that
// changes the image starts it over in the renderer.
//
// Two of the Render tab's modes still need a hand 0.4 s after the view stops, since the
// renderer hands off only from DLSS to a denoiser: refining with DLSS (the volume skin under DLSS,
// which restarts its accumulation once), and accumulating without the denoiser (DLSS is left).

import type { Settings } from '../ipc'

/** Stillness before the still begins: the renderer's hand-off waits this long, and so do the app's own modes. */
const REFINE_DELAY_MS = 400

/** Samples per pixel over which the shown image blends from DLSS's to the denoised accumulation: 32, a second at the still's
 * 30 fps on a figure, where 64 kept DLSS's thin skin preview on screen for two. */
const HANDOFF_SPP = 32

/** Samples per pixel between the still's denoises once the hand-off has ended (it denoises at each doubling until then).
 * 8, not 2: past 32 samples a step of 2 is not visible, and each denoise costs GPU time (OptiX, the denoiser it was set
 * for, took about 30 ms and drained the queue: a 128-sample still ran about 47 of them). */
const DENOISE_SPP = 8
/**
 * The still's Keep detail at 1, as the renderer's noise threshold (rrStillKeepNoise: the adaptive stop's measure, in
 * displayed brightness). Measured 2026-11-11 against 2048-sample stills: 0.01 to 0.02 kept the most true detail on
 * all four views and made none worse; from 0.04 the meadow's grain came back. The slider's 0.4 is 0.02.
 */
export const KEEP_DETAIL_NOISE = 0.05

/** The still's adaptive stop (ptAdaptiveThreshold) by the Render tab's still quality: the renderer's 0.09, and 0.13
 * (test4: still 9.0 → 6.5 s, where the denoiser of the time, OptiX, smoothed the skin's pores away). Exact turns the stop off. */
const STILL_THRESHOLD = { fast: 0.13, balanced: 0.09, exact: 0.09 } as const

/** The samples a pixel of the still takes before it may stop (ptAdaptiveMin). A dark pixel lit by small lamps that its
 * first samples happen to miss looks converged and stops too dark: at the renderer's 32, a bar lit by candles and
 * spots came out 2.5% dark in its shadows, in patches. 64: within 1.5%; 128: within 1%. */
const STILL_MIN_SAMPLES = { fast: 64, balanced: 128, exact: 128 } as const

/** What Still quality Custom may be set to: the noise threshold's and the minimum samples' ranges. */
export const NOISE_THRESHOLD_RANGE = { min: 0.01, max: 0.3 } as const
export const MIN_SAMPLES_RANGE = { min: 8, max: 4096 } as const

type StillStop = Pick<Settings, 'rtxStillQuality'> & Partial<Pick<Settings, 'rtxNoiseThreshold' | 'rtxMinSamples'>>

const within = (v: unknown, range: { min: number; max: number }, otherwise: number) =>
  typeof v === 'number' && Number.isFinite(v) ? Math.min(Math.max(v, range.min), range.max) : otherwise

/** The noise a pixel of the still stops at (ptAdaptiveThreshold): the quality's, or Custom's own number. */
export function stillThreshold(s: StillStop): number {
  return s.rtxStillQuality === 'custom' ? within(s.rtxNoiseThreshold, NOISE_THRESHOLD_RANGE, STILL_THRESHOLD.balanced) : STILL_THRESHOLD[s.rtxStillQuality]
}

/** The samples a pixel of the still takes before it may stop (ptAdaptiveMin): the quality's, or Custom's own number. */
export function stillMinSamples(s: StillStop): number {
  return s.rtxStillQuality === 'custom' ? Math.round(within(s.rtxMinSamples, MIN_SAMPLES_RANGE, STILL_MIN_SAMPLES.balanced)) : STILL_MIN_SAMPLES[s.rtxStillQuality]
}

/** What the Display menu's Samples view can show at these settings: the still's minimum and cap, and whether the
 * adaptive stop can end a pixel before the cap at all (it is off at Exact, and a minimum at or past the cap leaves
 * every pixel at the cap). */
export function stillSampleRange(s: StillStop & Pick<Settings, 'rtxMaxFrames'>): { min: number; cap: number; stops: boolean } {
  const min = stillMinSamples(s)
  return { min, cap: s.rtxMaxFrames, stops: s.rtxStillQuality !== 'exact' && s.rtxMaxFrames > min }
}

/** The Render tab's Advanced settings: what its Reset puts back. */
export const ADVANCED_KEYS = ['rtxStillClamp', 'rtxGlossyFilter', 'rtxLightTree', 'rtxLightCandidates', 'rtxPattern', 'rtxSeed'] as const satisfies readonly (keyof Settings)[]

/** The Advanced settings of `defaults`, to set them back with. */
export function advancedDefaults(defaults: Settings): Partial<Settings> {
  return Object.fromEntries(ADVANCED_KEYS.map((k) => [k, defaults[k]]))
}

/** Whether any Advanced setting is not as it starts. */
export function advancedChanged(s: Settings, defaults: Settings): boolean {
  return ADVANCED_KEYS.some((k) => s[k] !== defaults[k])
}

/** The Render tab's Glossy filter as the renderer's ptRegularize. */
const GLOSSY_FILTER = { never: 0, moving: 1, always: 2 } as const

/** The Render tab's Pattern as the renderer's ptSampler. */
const PATTERN = { random: 0, sobol: 1 } as const

/**
 * The Render tab's Advanced settings as renderer parameters: what the renderer does by itself when
 * they are as they start. A stored value that is not one the tab offers goes as the default, so a
 * hand-edited file cannot send the renderer something it refuses (it refuses the whole batch).
 */
function advanced(s: Settings): Record<string, unknown> {
  return {
    // a still ends after this many seconds of tracing (0: at its samples). Only a still: with Refine when still off
    // the view is DLSS's frames, which the renderer would stop drawing at the limit as it does at the sample cap
    ptTimeLimit: s.rtxRefine ? within(s.rtxTimeLimit, { min: 0, max: 86400 }, 0) : 0,
    // the still's clamp on bounced light, times the level the host sets from the exposure (0: none)
    ptClampStillScale: within(s.rtxStillClamp, { min: 0, max: 1024 }, 1),
    ptRegularize: GLOSSY_FILTER[s.rtxGlossyFilter] ?? GLOSSY_FILTER.moving,
    ptLightTree: s.rtxLightTree !== false,
    ptLightCandidates: Math.round(within(s.rtxLightCandidates, { min: 1, max: 16 }, 1)),
    ptSampler: PATTERN[s.rtxPattern] ?? PATTERN.sobol,
    ptSeed: Math.round(within(s.rtxSeed, { min: 0, max: 1_000_000 }, 0)),
  }
}

/** The fibre event a moving view's path through hair ends at (ptHairCutDlss): the renderer's 4, or 0, never. At the
 * third, a sunlit figure's shadowed hair came out 12% darker than the still (20% in red); at the fourth 6%, uncut 3%,
 * for no time measured (2026-11-09). */
const MOVING_HAIR_CUT = { fast: 4, full: 0 } as const

/** The surface event a moving view's path starts its roulette at on a cut-out, a leaf or a blade (ptCutoutRouletteFromDlss): the
 * camera's own hit, or the bounce after, the renderer's 1. From the hit, the 11-11 forest glade took 5.7 ms a frame against 8.8,
 * its shade 6-7% darker; the still is never cut so */
const MOVING_FOLIAGE = { fast: 0, full: 1 } as const

/** Whether the renderer runs the still on its own: an accumulation the denoiser takes over from DLSS. */
function handsOff(s: Settings): boolean {
  return s.rtxRefine && s.rtxDenoise
}

/**
 * Everything the renderer renders RTX with: the Render tab's quality, the moving view (DLSS from one
 * sample per pixel, skin as the thin preview on those frames, frames encoded for speed) and, when the
 * renderer hands off, the still's denoiser and sampling. The firefly clamp is not here: the host
 * sends it with the lighting, from the exposure, and again after every load.
 */
function rendering(s: Settings): Record<string, unknown> {
  return {
    // rtxMaxFrames is a cap in samples per pixel since the renderer counts its accumulation in samples (one a frame at 1 spp)
    ptMaxDepth: s.rtxMaxBounces,
    ptMaxDepthDlss: s.rtxMovingBounces,
    ptHairCutDlss: MOVING_HAIR_CUT[s.rtxMovingHair],
    ptCutoutRouletteFromDlss: MOVING_FOLIAGE[s.rtxMovingFoliage] ?? MOVING_FOLIAGE.fast,
    // far leaves and grass tested a pixel-wide cell of their map at a time on DLSS's frames, so the jitter doesn't flicker them
    ptCutoutCell: s.rtxSteadyLeaves === false ? 0 : 1,
    // the Render tab's Keep drawing: every frame as a moving one, so the view never idles and its rate can be read standing
    liveWhenStill: s.rtxLiveWhenStill === true,
    // the moving view's bounce cache: the frames DLSS draws read it, the accumulated still never does
    ptRadianceCache: s.rtxBounceCache,
    // the path tracer compiled with only the material features the scene uses: a planet's wood 12.5 -> 8.2 ms a
    // frame, its site 17.7 -> 12.1 (2026-11-16; a figure keeps hair and scatter, so gains less). The renderer
    // draws with every feature while a scene's variant builds, so nothing waits on it
    ptOptimalShader: true,
    ptGlassBounces: s.rtxGlassBounces,
    // Measured skin's map as the walk's albedo lit head-on (the Render tab's Skin at its map)
    ptSkinFaceOn: s.rtxSkinFaceOn,
    // a lamp's light on the iris bent through the tear film (the Render tab's Eye caustic)
    ptEyeCaustic: s.rtxEyeCaustic,
    // a planet's grass shading itself (the World tab's Grass shadows): off, no shadow ray meets a blade, which was much
    // of a meadow's frame (2026-11-16)
    worldGrassShadows: s.planetGrassShadows === true,
    // the light sample kept from frame to frame (ReSTIR's temporal pass) stays off: on Casino Strip at
    // night it showed no difference for a moving frame of 40 ms instead of 30 (docs/improvements.md)
    ptLightReuseDlss: false,
    ptLightReuse: false,
    ptAdaptiveStop: s.rtxStillQuality !== 'exact',
    ptAdaptiveThreshold: stillThreshold(s),
    ptAdaptiveMin: stillMinSamples(s),
    ptMaxSamples: s.rtxMaxFrames,
    ...advanced(s),
    dlssRrQuality: s.rtxDlssQuality,
    dlssPreset: s.rtxDlssPreset,
    // the viewport on an HDR display (Preferences): an older renderer without it drops it (set)
    presentHdr: s.hdrDisplay,
    dlssEnable: true,
    // A still traces one sample a frame, with Auto SPP off (ptAdaptiveSampling, below). On an RTX 4080 at
    // 2160x1395 a sample costs more the more a frame traces (11.6 ms at one a frame, 14.7 at four), so
    // Auto SPP's search settled on one anyway and its trial frames made a 64-sample still 7-18% longer
    // (docs/improvements.md, Done, 2026-11-10)
    ptSamples: 1,
    scatterAsThin: 2,
    // the still's denoiser: DLSS-RR over the still as it refines, every DENOISE_SPP samples, and over its final image
    rrStillEnable: handsOff(s),
    // Keep detail, pixel by pixel; nothing of the raw image mixed in over the rest
    rrStillKeepNoise: KEEP_DETAIL_NOISE * s.rtxKeepDetail,
    rrStillBlendMax: 0,
    rrStillAutoDenoiseSpp: DENOISE_SPP,
    ptAdaptiveSampling: false,
    dlssHandoffSpp: HANDOFF_SPP,
    dlssHandoffDelayMs: REFINE_DELAY_MS,
  }
}

/** What the app's own mode sends once the view has been still: null when the renderer's hand-off runs. */
function refining(s: Settings): Record<string, unknown> | null {
  if (handsOff(s)) return null
  // no denoiser to hand off to: leave DLSS and accumulate the raw samples
  return { dlssEnable: false, scatterAsThin: 0 }
}

/** Back to the moving view after a still the app set up. */
function moving(): Record<string, unknown> {
  return { dlssEnable: true, scatterAsThin: 2 }
}

/** Parameters a renderer built before them may not know; `set` drops the one such a build refuses and sends the rest. */
const OPTIONAL: Record<string, unknown> = {
  // volume skin as a random walk with a diffuse exit: the walk gathers light where it leaves the skin
  ptVolumeDiffuseExit: true,
  // the camera is never inside a figure's skin: the renderer's probe for the camera's medium passes
  // through an eye socket or a mouth, meets the skin from inside, and starts every path in it (black)
  ptCameraMedium: false,
}

/**
 * Where RTX is, for the viewport's badge: the moving view, waiting for the textures a scene took on a
 * cold cache to be cooked (the still begins once they are in, not again as each lands), refining a
 * still, or done refining.
 */
export type RtxPhase = 'moving' | 'preparing' | 'refining' | 'done'

/** How often a refining still is asked whether it is done, and how far it is (the badge's sample count). */
const STATUS_MS = 250

/**
 * The renderer's `render.status`: accumulating a still, holding a converged one, the raw sample cap
 * reached (a DLSS view counts its frames too), and the frame's size (protocol 7).
 */
export interface RtxStatus {
  refining: boolean
  still?: boolean
  converged?: boolean
  complete?: boolean
  width?: number
  height?: number
  /** A pipeline built on an earlier run compiled again: the graphics driver's shader cache is full. */
  driverCacheFull?: boolean
  /** Samples per pixel the still has accumulated, and the cap it refines to (absent from older renderers). */
  samples?: number
  maxSamples?: number
  /** Textures the scene took on a cold cache that are still cooking; the still waits for them (absent from older renderers). */
  texturesCooking?: number
}

/**
 * Whether the image the renderer shows is the one to keep: the accumulation converged, or under
 * DLSS (refining off) the sample cap reached. The hand-off's first frames are DLSS's with the count held, so neither bound fires
 * before the accumulation begins. Textures still cooking would land in it after.
 */
export function stillDone(s: RtxStatus): boolean {
  if (s.texturesCooking) return false
  return s.converged === true || (s.still === false && s.complete === true)
}

/** What a wait for the still ends with. */
export type StillOutcome = 'done' | 'timeout' | 'cancelled'

/**
 * Waits for a frame of the given size that is done refining (`stillDone`), asking the renderer every
 * `pollMs`. The size is waited for first: `/size` is applied before the renderer's next frame, and
 * until then the status is the old frame's. A renderer whose status has no size (protocol 6) is
 * given `legacyDelayMs` instead. `onProgress` gets 'Resizing', 'Preparing textures' or 'Refining'.
 */
export async function waitForStill(
  status: () => Promise<RtxStatus>,
  opts: { width: number; height: number; timeoutMs: number; sizeTimeoutMs?: number; pollMs?: number; legacyDelayMs?: number; signal?: AbortSignal; onProgress?: (label: string) => void },
): Promise<StillOutcome> {
  const pollMs = opts.pollMs ?? 400
  const sleep = (ms: number) => new Promise<void>((r) => setTimeout(r, ms))
  const start = Date.now()
  const sizeUntil = start + (opts.sizeTimeoutMs ?? 15_000)
  // the size first
  let s = await status()
  if (s.width === undefined || s.height === undefined) {
    await sleep(opts.legacyDelayMs ?? 700)
  } else {
    while (s.width !== opts.width || s.height !== opts.height) {
      if (opts.signal?.aborted) return 'cancelled'
      if (Date.now() >= sizeUntil) throw new Error(`the renderer did not take the size ${opts.width} × ${opts.height}`)
      opts.onProgress?.('Resizing')
      await sleep(pollMs)
      s = await status()
    }
  }
  // then the image: the first frame at the new size is the view moving again, so ask until it is done
  const until = start + opts.timeoutMs
  for (;;) {
    if (opts.signal?.aborted) return 'cancelled'
    if (stillDone(s)) return 'done'
    if (Date.now() >= until) return 'timeout'
    opts.onProgress?.(s.texturesCooking ? 'Preparing textures' : 'Refining')
    await sleep(pollMs)
    s = await status()
  }
}

export interface RtxHost {
  /** Sets renderer parameters as one batch. */
  set(values: Record<string, unknown>): Promise<unknown>
  /** Where the still is (`render.status`). */
  status(): Promise<RtxStatus>
  /** The phase changed; null when RTX is off. */
  phase(p: RtxPhase | null): void
  /** How far a refining still is: samples per pixel so far, and the cap. */
  progress?(samples: number, maxSamples: number): void
  /** While preparing: the textures still cooking. */
  cooking?(left: number): void
  rtx(): boolean
  /** A clip is playing: nothing to converge. */
  playing(): boolean
  settings(): Settings
  /** Something the user should know: a parameter this renderer build lacks. */
  warn?(message: string): void
  /** Something the user should know of: the driver's shader cache was full. */
  notice?(message: string): void
}

/** The driver's shader cache was full; said once a session. The renderer empties it at its next start (driver_shader_cache.hpp). */
export const DRIVER_CACHE_FULL = "The graphics driver's shader cache was full, so RTX started slowly. The renderer empties it the next time it starts."


export class RtxQuality {
  /** The still phase is on: the badge polls, and the app's own modes have sent their still. */
  private refining = false
  /** The app's own mode sent its still parameters, which a touch takes back. */
  private sent = false
  private timer: ReturnType<typeof setTimeout> | null = null
  private poll: ReturnType<typeof setTimeout> | null = null
  /** Parameters this renderer build has refused as unknown, each said once. */
  private unknown = new Set<string>()
  /** The driver's full shader cache was said. */
  private toldCache = false
  /** The phase last passed on (show). */
  private shown: RtxPhase | null = null

  constructor(private host: RtxHost) {}

  /**
   * Sets a batch. The renderer refuses a batch whole when one parameter is unknown to its build
   * (`unknown exposed parameter: name`), which would leave every other setting unapplied:
   * the one it names is dropped and the rest sent again, and the user is told once per parameter.
   */
  private async set(values: Record<string, unknown>): Promise<void> {
    const rest = { ...values }
    while (Object.keys(rest).length) {
      try {
        await this.host.set(rest)
        return
      } catch (e) {
        const m = /unknown (?:exposed )?parameter[^:]*:\s*([A-Za-z0-9_]+)/.exec(String((e as Error)?.message ?? e))
        if (!m || !(m[1] in rest)) throw e
        delete rest[m[1]]
        if (!this.unknown.has(m[1])) {
          this.unknown.add(m[1])
          this.host.warn?.(`This renderer build has no ${m[1]}: close the app and run pnpm renderer:build for the Render tab's full effect.`)
        }
      }
    }
  }

  /** The renderer started or entered RTX: everything from the settings, then the moving view. */
  async start() {
    const s = this.host.settings()
    this.refining = this.sent = false
    this.moving()
    // told, or RTX runs on the renderer's defaults while the Render tab shows these
    await this.set(rendering(s)).catch((e) => {
      console.warn('[rtx]', e)
      this.host.warn?.(`The renderer didn't take the Render tab's settings: ${(e as Error)?.message ?? e}. Changing one sends them again.`)
    })
    await this.set(OPTIONAL).catch((e) => console.warn('[rtx]', e))
    this.schedule()
  }

  /** The Render tab changed: everything again, and the moving view to converge again. */
  applySettings() {
    if (!this.host.rtx()) return
    this.refining = this.sent = false
    this.moving()
    void this.set(rendering(this.host.settings())).catch((e) => console.warn('[rtx]', e))
    this.schedule()
  }

  /** Something is about to change the image: the badge back to moving, and the countdown restarts. */
  touch() {
    if (!this.host.rtx()) return
    this.schedule()
    if (!this.refining) return
    this.refining = false
    this.moving()
    if (this.sent) {
      this.sent = false
      void this.set(moving()).catch((e) => console.warn('[rtx]', e))
    }
  }

  /** RTX is left (or the renderer stops). */
  stop() {
    if (this.timer) clearTimeout(this.timer)
    this.timer = null
    this.refining = this.sent = false
    this.stopPolling()
    this.shown = null
    this.host.phase(null)
  }

  private moving() {
    this.stopPolling()
    this.show('moving')
  }

  private stopPolling() {
    if (this.poll) clearTimeout(this.poll)
    this.poll = null
  }

  /**
   * Asks the renderer where the still is: preparing while the scene's textures cook (the renderer's
   * hand-off waits for them, and the app's own modes send their still only once they are in), then
   * refining until it says converged, then done.
   */
  private watch(delayMs = STATUS_MS) {
    this.stopPolling()
    this.poll = setTimeout(async () => {
      this.poll = null
      if (!this.refining) return
      const s = await this.host.status().catch(() => null)
      if (s?.driverCacheFull && !this.toldCache) {
        this.toldCache = true
        this.host.notice?.(DRIVER_CACHE_FULL)
      }
      if (!this.refining) return
      if (s?.texturesCooking) {
        this.show('preparing')
        this.host.cooking?.(s.texturesCooking)
        return this.watch()
      }
      if (!(await this.sendStill()) || !this.refining) return
      this.show('refining')
      if (typeof s?.samples === 'number' && typeof s.maxSamples === 'number') this.host.progress?.(s.samples, s.maxSamples)
      if (s?.converged) this.show('done')
      else this.watch()
    }, delayMs)
  }

  /** Passes the phase on when it changes: a new one clears the badge's count. */
  private show(p: RtxPhase) {
    if (this.shown === p) return
    this.shown = p
    this.host.phase(p)
  }

  /** The app's own mode sends its still parameters, once; false when the renderer refused them. */
  private async sendStill(): Promise<boolean> {
    const values = refining(this.host.settings())
    if (!values || this.sent) return true
    this.sent = true
    return this.set(values).then(
      () => true,
      (e) => {
        console.warn('[rtx]', e)
        this.refining = this.sent = false
        this.moving()
        return false
      },
    )
  }

  private schedule(delayMs = REFINE_DELAY_MS) {
    if (this.timer) clearTimeout(this.timer)
    this.timer = setTimeout(() => {
      this.timer = null
      void this.refine()
    }, delayMs)
  }

  private async refine() {
    const s = this.host.settings()
    // (kept drawing: the renderer draws moving frames on, and there is no still to refine)
    if (this.refining || !this.host.rtx() || !s.rtxRefine || s.rtxLiveWhenStill) return
    // a playing clip changes every frame; look again later
    if (this.host.playing()) return this.schedule(1000)
    this.refining = true
    this.watch(0)
  }
}
