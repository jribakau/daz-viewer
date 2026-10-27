/**
 * Native presentation (docs/foundations-roadmap.md item 1): the renderer presents its frames into a
 * layer under the transparent webview (src-tauri/src/viewport.rs) instead of the MJPEG stream's
 * `<img>`. These are the pure parts: where the layer goes, and what the renderer's present status
 * says about falling back to the stream.
 */

export interface Rect {
  left: number
  top: number
  width: number
  height: number
}

/** The viewport in the window's client pixels: where the layer goes, and the swapchain's size. */
export interface Layout {
  x: number
  y: number
  width: number
  height: number
}

/**
 * The viewport at `rect` (CSS pixels) in client pixels. Edges are rounded on their own, so the
 * frame meets the panels beside it without a seam. The renderer's swapchain takes the size
 * (`/present/view`) and DXGI stretches whatever frame it has over it: one capped by Max
 * resolution, or one still at its old size while a resize is on its way, fills the viewport in shape.
 */
export function layoutFor(rect: Rect, dpr: number): Layout {
  const x = Math.round(rect.left * dpr)
  const y = Math.round(rect.top * dpr)
  return { x, y, width: Math.round((rect.left + rect.width) * dpr) - x, height: Math.round((rect.top + rect.height) * dpr) - y }
}

/** GET /present (native/vk_gltf_renderer/src/frame_present.hpp). */
export interface PresentStatus {
  state: 'attached' | 'hidden' | 'detached'
  width: number
  height: number
  presented: number
  dropped: number
  skipped: number
  /** From an /input's arrival to the Present() of the first frame drawn after it, in ms (the refresh and the compositor add to it). */
  inputMs: number
  inputMsLast: number
  inputSamples: number
  error: string | null
}

/** What `viewport_attach` answers: the renderer's verdict and its status. */
export interface AttachAnswer {
  ok: boolean
  status: PresentStatus
}

/** Why the renderer stopped presenting (it detached itself after a failure), or null while it presents. */
export function presentFailure(s: PresentStatus | null | undefined): string | null {
  if (!s || s.state !== 'detached') return null
  return s.error ?? 'the renderer stopped presenting'
}

/** Why an attach did not take: the renderer's error, or the call's. */
export function attachFailure(answer: AttachAnswer | null, error?: unknown): string | null {
  if (error !== undefined) return String(error)
  if (!answer) return 'no answer'
  if (answer.ok) return null
  return answer.status?.error ?? 'the renderer could not present'
}
