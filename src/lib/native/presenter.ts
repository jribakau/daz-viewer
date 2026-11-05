/**
 * Native presentation (docs/foundations-roadmap.md item 1): the renderer presents its frames into a
 * layer under the transparent webview (src-tauri/src/viewport.rs). It is the viewport's only view,
 * so an attach is tried until it takes (`connect`). These are the parts without the page: where the
 * layer goes, and how an attach goes.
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
  /** attaching: an attach is on its way (the renderer's loop hasn't taken it yet) */
  state: 'attaching' | 'attached' | 'hidden' | 'detached'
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
  /** The renderer's loop had no time for it within 10 s (a start building its pipeline): it attaches when it comes back. */
  pending?: boolean
  status: PresentStatus
}

/** Why the renderer stopped presenting (it detached itself after a failure), or null while it presents. */
export function presentFailure(s: PresentStatus | null | undefined): string | null {
  if (!s || s.state !== 'detached') return null
  return s.error ?? 'the renderer stopped presenting'
}

/** How an attach went: the renderer presents, the attach is still on its way, or why it failed. */
export type AttachOutcome = { kind: 'presenting' } | { kind: 'pending' } | { kind: 'failed'; why: string }

/** The outcome of `viewport_attach`: its answer, or the call's error. */
export function attachOutcome(answer: AttachAnswer | null, error?: unknown): AttachOutcome {
  if (error !== undefined) return { kind: 'failed', why: String(error) }
  if (!answer) return { kind: 'failed', why: 'no answer' }
  if (answer.ok) return { kind: 'presenting' }
  if (answer.pending) return { kind: 'pending' }
  return { kind: 'failed', why: answer.status?.error ?? 'the renderer could not present' }
}

/** A pending attach, from GET /present: still on its way (or no answer yet), presenting, or why it failed. */
export function pendingOutcome(s: PresentStatus | null): AttachOutcome {
  if (!s || s.state === 'attaching') return { kind: 'pending' }
  if (s.state === 'detached') return { kind: 'failed', why: s.error ?? 'the renderer could not present' }
  return { kind: 'presenting' }
}

/** The first wait before an attach is tried again; it doubles up to RETRY_MAX_MS. */
export const RETRY_FIRST_MS = 500
export const RETRY_MAX_MS = 8000
/** How often a pending attach's status is read. */
export const PENDING_POLL_MS = 250

export interface Connection {
  /** viewport_attach: rejects with the call's error */
  attach: () => Promise<AttachAnswer>
  /** GET /present */
  status: () => Promise<PresentStatus | null>
  sleep: (ms: number) => Promise<void>
  /** Still wanted: the same renderer session, the viewport still there. */
  alive: () => boolean
  /** The failure being tried again, or null once the renderer presents. */
  trouble: (why: string | null) => void
}

/**
 * Attaches until the renderer presents: true once it does, false if `alive` ends first. A pending
 * attach is waited for rather than sent again (the renderer's loop runs it when it comes back); a
 * failed one is tried again, a little later each time.
 */
export async function connect(c: Connection): Promise<boolean> {
  let wait = RETRY_FIRST_MS
  while (c.alive()) {
    let outcome = await c.attach().then(
      (a) => attachOutcome(a),
      (e: unknown) => attachOutcome(null, e ?? 'no answer'),
    )
    while (outcome.kind === 'pending' && c.alive()) {
      await c.sleep(PENDING_POLL_MS)
      outcome = pendingOutcome(await c.status().catch(() => null))
    }
    if (!c.alive()) return false
    if (outcome.kind === 'presenting') {
      c.trouble(null)
      return true
    }
    if (outcome.kind === 'failed') c.trouble(outcome.why)
    await c.sleep(wait)
    wait = Math.min(RETRY_MAX_MS, wait * 2)
  }
  return false
}
