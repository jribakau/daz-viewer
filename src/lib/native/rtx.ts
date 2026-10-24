// RTX quality on the renderer: the Render tab's settings as renderer parameters (`params.set`), and
// the switch between its two RTX views. A port of what the old bridge (src/lib/rtx) did over MCP.
//
// While the camera or the scene changes, DLSS Ray Reconstruction rebuilds each frame from one
// sample per pixel (fast, but soft), skin as the thin preview. Once the view has been still for
// REFINE_DELAY_MS the renderer refines (rtxRefineMode): by default it leaves DLSS and accumulates
// samples with the OptiX denoiser on top, converging to a clean image; or it stays on DLSS with more
// samples per pixel. Anything that changes the image switches back.

import type { Settings } from '../ipc'
import type { RasterOptions } from '../options'

/** Stillness before the renderer leaves DLSS and accumulates a converged image. */
const REFINE_DELAY_MS = 500

/**
 * The renderer's firefly clamp scales a path down when its mean radiance, before exposure, passes
 * the threshold. Set from the exposure: with ACES, AgX and filmic curves, linear values above about
 * 16 after exposure come out white, so 16 keeps every highlight that could be seen (sun catchlights,
 * lip speculars) and still removes the outliers that Ray Reconstruction smears.
 */
const FIREFLY_CLAMP = 16

/** The tone mapper's own exposure (fv_lighting.cpp `tmExposure`): ACES is scaled. */
const tmExposure = (r: RasterOptions) => (r.toneMap === 'aces' ? r.exposure / 0.6 : r.exposure)

/** The moving view: DLSS from one sample per pixel, skin as the thin preview, frames encoded for speed. */
function interactive(r: RasterOptions): Record<string, unknown> {
  return { dlssEnable: true, optixEnable: false, scatterAsThin: true, ptSamples: 1, ptFireflyClamp: FIREFLY_CLAMP / tmExposure(r), streamQuality: 92, streamFullChroma: false }
}

/**
 * The still view. Accumulate: samples add up (adaptive sampling picks how many per frame) and OptiX
 * denoises every frame, with rtxDenoiseBlend of the raw accumulation mixed back in by the last frame.
 * DLSS: Ray Reconstruction keeps its history, fed more samples per pixel. Both leave the thin skin
 * preview for the volume walk and stream full-chroma frames at a higher JPEG quality.
 */
function refining(s: Settings, r: RasterOptions): Record<string, unknown> {
  const common = { scatterAsThin: false, ptFireflyClamp: FIREFLY_CLAMP / tmExposure(r), streamQuality: 95, streamFullChroma: true }
  if (s.rtxRefineMode === 'dlss') return { ...common, ptSamples: s.rtxStillSamples }
  return {
    ...common,
    dlssEnable: false,
    optixEnable: s.rtxDenoise,
    optixAutoDenoiseEnabled: true,
    optixAutoDenoiseInterval: 1,
    optixBlendMax: s.rtxDenoiseBlend,
    ptAdaptiveSampling: true,
  }
}

/** Quality settings from the Render tab, as renderer parameters. */
function quality(s: Settings): Record<string, unknown> {
  return { ptMaxDepth: s.rtxMaxBounces, ptMaxFrames: s.rtxMaxFrames, dlssInputSize: s.rtxDlssInput, dlssPreset: s.rtxDlssPreset }
}

/**
 * Parameters a renderer built before them may not know. Sent on their own so an older build
 * rejecting one does not reject the batch.
 */
const OPTIONAL: Record<string, unknown> = {
  // volume skin as a random walk with a diffuse exit: the walk gathers light where it leaves the skin
  ptVolumeDiffuseExit: true,
}

/** Where RTX is, for the viewport's badge: the moving view, refining a still, or done refining. */
export type RtxPhase = 'moving' | 'refining' | 'done'

/** How often a refining still is asked whether it is done. */
const STATUS_MS = 1000

export interface RtxHost {
  /** Sets renderer parameters as one batch. */
  set(values: Record<string, unknown>): Promise<unknown>
  /** Whether the renderer is still refining (`render.status`). */
  status(): Promise<{ refining: boolean }>
  /** The phase changed; null when RTX is off. */
  phase(p: RtxPhase | null): void
  rtx(): boolean
  /** A clip is playing: nothing to converge. */
  playing(): boolean
  settings(): Settings
  raster(): RasterOptions
}

export class RtxQuality {
  private refining = false
  private timer: ReturnType<typeof setTimeout> | null = null
  private poll: ReturnType<typeof setTimeout> | null = null

  constructor(private host: RtxHost) {}

  /** The renderer started or entered RTX: everything from the settings, then the moving view. */
  async start() {
    const s = this.host.settings()
    this.refining = false
    this.moving()
    await this.host.set({ ...quality(s), ...interactive(this.host.raster()) }).catch((e) => console.warn('[rtx]', e))
    for (const [name, value] of Object.entries(OPTIONAL)) await this.host.set({ [name]: value }).catch(() => console.warn(`[rtx] this renderer build has no ${name}`))
    this.schedule()
  }

  /** The Render tab changed: the quality parameters, and back to the moving view to converge again. */
  applySettings() {
    if (!this.host.rtx()) return
    this.refining = false
    this.moving()
    void this.host.set({ ...quality(this.host.settings()), ...interactive(this.host.raster()) }).catch((e) => console.warn('[rtx]', e))
    this.schedule()
  }

  /** Something is about to change the image: back to the moving view, and the countdown restarts. */
  touch() {
    if (!this.host.rtx()) return
    this.schedule()
    if (!this.refining) return
    this.refining = false
    this.moving()
    void this.host.set(interactive(this.host.raster())).catch((e) => console.warn('[rtx]', e))
  }

  stop() {
    if (this.timer) clearTimeout(this.timer)
    this.timer = null
    this.refining = false
    this.stopPolling()
    this.host.phase(null)
  }

  private moving() {
    this.stopPolling()
    this.host.phase('moving')
  }

  private stopPolling() {
    if (this.poll) clearTimeout(this.poll)
    this.poll = null
  }

  /** Asks the renderer, once a second while it refines, whether the still is done. */
  private watch() {
    this.stopPolling()
    this.poll = setTimeout(async () => {
      this.poll = null
      if (!this.refining) return
      const s = await this.host.status().catch(() => null)
      if (!this.refining) return
      if (s && !s.refining) this.host.phase('done')
      else this.watch()
    }, STATUS_MS)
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
    if (this.refining || !this.host.rtx() || !s.rtxRefine) return
    // a playing clip changes every frame; look again later
    if (this.host.playing()) return this.schedule(1000)
    this.refining = true
    this.host.phase('refining')
    const ok = await this.host.set(refining(s, this.host.raster())).then(
      () => true,
      (e) => {
        console.warn('[rtx]', e)
        this.refining = false
        this.host.phase('moving')
        return false
      },
    )
    if (ok && this.refining) this.watch()
  }
}
