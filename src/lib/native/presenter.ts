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

/** The layer's place in the window's client pixels, and its scale: the viewport over the frame. */
export interface Layout {
  x: number
  y: number
  scaleX: number
  scaleY: number
}

/**
 * Where the frame goes for a viewport at `rect` (CSS pixels) and a frame of `frame` device pixels.
 * Edges are rounded on their own, so the frame meets the panels beside it without a seam; the
 * scale stretches a frame capped by Max resolution, or one still at its old size while a resize
 * is on its way, over the whole viewport, as the stream's `<img>` was.
 */
export function layoutFor(rect: Rect, dpr: number, frame: { width: number; height: number }): Layout {
  const x = Math.round(rect.left * dpr)
  const y = Math.round(rect.top * dpr)
  const w = Math.round((rect.left + rect.width) * dpr) - x
  const h = Math.round((rect.top + rect.height) * dpr) - y
  return {
    x,
    y,
    scaleX: frame.width > 0 && w > 0 ? w / frame.width : 1,
    scaleY: frame.height > 0 && h > 0 ? h / frame.height : 1,
  }
}

/** GET /present (native/vk_gltf_renderer/src/frame_present.hpp). */
export interface PresentStatus {
  state: 'attached' | 'hidden' | 'detached'
  width: number
  height: number
  presented: number
  dropped: number
  skipped: number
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
