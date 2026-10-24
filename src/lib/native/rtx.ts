// RTX quality on the renderer: the Render tab's settings as renderer parameters (`params.set`), and
// the switch between its two RTX views. A port of what the old bridge (src/lib/rtx) did over MCP.
//
// While the camera or the scene changes, DLSS Ray Reconstruction rebuilds each frame from one
// sample per pixel (fast, but soft), skin as the thin preview. Once the view has been still for
// REFINE_DELAY_MS the renderer refines (rtxRefineMode): by default it leaves DLSS and accumulates
// samples with the OptiX denoiser on top, converging to a clean image; or it stays on DLSS with more
// samples per pixel. Anything that changes the image switches back.

import type { Settings } from '../ipc'

/** Stillness before the renderer leaves DLSS and accumulates a converged image. */
const REFINE_DELAY_MS = 500

/** The stream while the image moves: the default quality at 4:2:0 chroma, encoded for speed. What Real-time streams with too. */
const STREAM_MOVING = { streamQuality: 92, streamFullChroma: false }

/**
 * The moving view: DLSS from one sample per pixel, skin as the thin preview, frames encoded for speed.
 * The firefly clamp is not set here: the host sends it with the lighting, from the exposure, and
 * again after every load (the renderer recalibrates it on each).
 */
function interactive(): Record<string, unknown> {
  return { dlssEnable: true, optixEnable: false, scatterAsThin: true, ptSamples: 1, ...STREAM_MOVING }
}

/**
 * The still view. Accumulate: samples add up (adaptive sampling picks how many per frame) and OptiX
 * denoises every other sample per pixel, one frame at 1 spp (each denoise waits on the GPU; the frame
 * between shows the last one),
 * with rtxDenoiseBlend of the raw accumulation mixed back in by the last frame. DLSS: Ray
 * Reconstruction keeps its history. Its samples per pixel stay at 1: the renderer forces that under
 * DLSS, so Still samples would do nothing and is not sent. Both leave the thin skin preview for the
 * volume walk and stream full-chroma frames at a higher JPEG quality.
 */
function refining(s: Settings): Record<string, unknown> {
  const common = { scatterAsThin: false, streamQuality: 95, streamFullChroma: true }
  if (s.rtxRefineMode === 'dlss') return common
  return {
    ...common,
    dlssEnable: false,
    optixEnable: s.rtxDenoise,
    optixAutoDenoiseEnabled: true,
    optixAutoDenoiseSpp: 2,
    optixBlendMax: s.rtxDenoiseBlend,
    ptAdaptiveSampling: true,
  }
}

/** Quality settings from the Render tab, as renderer parameters. */
function quality(s: Settings): Record<string, unknown> {
  // rtxMaxFrames is a cap in samples per pixel since the renderer counts its accumulation in samples (one a frame at 1 spp)
  return { ptMaxDepth: s.rtxMaxBounces, ptMaxSamples: s.rtxMaxFrames, dlssInputSize: s.rtxDlssInput, dlssPreset: s.rtxDlssPreset }
}

/**
 * Parameters a renderer built before them may not know. Sent on their own so an older build
 * rejecting one does not reject the batch.
 */
const OPTIONAL: Record<string, unknown> = {
  // volume skin as a random walk with a diffuse exit: the walk gathers light where it leaves the skin
  ptVolumeDiffuseExit: true,
  // the camera is never inside a figure's skin: the renderer's probe for the camera's medium passes
  // through an eye socket or a mouth, meets the skin from inside, and starts every path in it (black)
  ptCameraMedium: false,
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
    await this.host.set({ ...quality(s), ...interactive() }).catch((e) => console.warn('[rtx]', e))
    for (const [name, value] of Object.entries(OPTIONAL)) await this.host.set({ [name]: value }).catch(() => console.warn(`[rtx] this renderer build has no ${name}`))
    this.schedule()
  }

  /** The Render tab changed: the quality parameters, and back to the moving view to converge again. */
  applySettings() {
    if (!this.host.rtx()) return
    this.refining = false
    this.moving()
    void this.host.set({ ...quality(this.host.settings()), ...interactive() }).catch((e) => console.warn('[rtx]', e))
    this.schedule()
  }

  /** Something is about to change the image: back to the moving view, and the countdown restarts. */
  touch() {
    if (!this.host.rtx()) return
    this.schedule()
    if (!this.refining) return
    this.refining = false
    this.moving()
    void this.host.set(interactive()).catch((e) => console.warn('[rtx]', e))
  }

  /** RTX is left (or the renderer stops): the stream encodes for speed again, as Real-time wants it. */
  stop() {
    if (this.timer) clearTimeout(this.timer)
    this.timer = null
    this.refining = false
    this.stopPolling()
    this.host.phase(null)
    void this.host.set(STREAM_MOVING).catch(() => {})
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
    const ok = await this.host.set(refining(s)).then(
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
