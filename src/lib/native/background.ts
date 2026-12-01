// The renderer idles while the app is in the background (Preferences › Idle in the background): the
// renderer's `streamBackground` parameter holds its loop to a frame a second, a refining still included,
// until it is cleared (frame_stream.hpp, setBackground). A command still wakes it at once, so the app is
// answered as quickly as ever. "In the background" is the webview's own view of its window: hidden
// (minimized) for 'minimized', and also without the focus for 'unfocused'. An export keeps it awake
// (keepAwake), so a final render left to finish while you work elsewhere isn't slowed.

import type { BackgroundIdle } from '../ipc'

/** Whether the renderer should idle, for the setting and the window as it is. */
export function inBackground(mode: BackgroundIdle, hidden: boolean, focused: boolean): boolean {
  if (mode === 'off') return false
  if (hidden) return true
  return mode === 'unfocused' && !focused
}

/** How long the window must have been in the background before the renderer idles (an Alt+Tab and back doesn't). */
export const IDLE_AFTER_MS = 1000

export interface BackgroundHost {
  /** Sets the renderer's streamBackground. */
  set(on: boolean): Promise<unknown>
  /** The setting now. */
  mode(): BackgroundIdle
  /** The renderer is up and takes parameters. */
  ready(): boolean
}

/** The window as the webview sees it; the document's, but given so tests can stand in. */
export interface WindowState {
  hidden(): boolean
  focused(): boolean
}

const DOCUMENT_STATE: WindowState = {
  hidden: () => typeof document !== 'undefined' && document.visibilityState === 'hidden',
  focused: () => typeof document === 'undefined' || document.hasFocus(),
}

export class BackgroundIdler {
  /** What the renderer was last told (null: nothing yet this start, or the last send failed). */
  private sent: boolean | null = null
  /** Exports running, which keep it awake. */
  private kept = 0
  private timer: ReturnType<typeof setTimeout> | null = null
  private attached = false

  constructor(
    private host: BackgroundHost,
    private view: WindowState = DOCUMENT_STATE,
  ) {}

  /** Listens to the window's focus and visibility (once). */
  attach() {
    if (this.attached || typeof window === 'undefined' || typeof document === 'undefined') return
    this.attached = true
    const update = () => this.update()
    document.addEventListener('visibilitychange', update)
    window.addEventListener('focus', update)
    window.addEventListener('blur', update)
  }

  /** The renderer (re)started: it begins in the foreground, so it is told again. */
  started() {
    this.sent = null
    this.update()
  }

  /** An export began (true) or ended (false): the renderer stays awake while one runs. */
  keepAwake(on: boolean) {
    this.kept = Math.max(0, this.kept + (on ? 1 : -1))
    this.update()
  }

  /** The window or the setting changed: idle after IDLE_AFTER_MS in the background, wake at once. */
  update() {
    const want = this.kept === 0 && inBackground(this.host.mode(), this.view.hidden(), this.view.focused())
    if (this.timer) {
      clearTimeout(this.timer)
      this.timer = null
    }
    if (want && this.sent !== true) this.timer = setTimeout(() => this.send(true), IDLE_AFTER_MS)
    else if (!want && this.sent !== false) this.send(false)
  }

  private send(on: boolean) {
    this.timer = null
    if (!this.host.ready() || this.sent === on) return
    this.sent = on
    this.host.set(on).catch((e) => {
      // an older renderer has no streamBackground: nothing to idle, nothing to say
      this.sent = null
      console.warn('[background]', e)
    })
  }
}
