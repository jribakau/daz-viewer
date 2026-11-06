// The wipe against a kept frame (the renderer's view.wipe): keep the image as it is, change something,
// and drag a divider across the viewport, the kept frame left of it and the live image right. The
// renderer copies the kept frame over its side of each frame; the divider and its handle are drawn
// here, over the native view. Moving the divider changes nothing the renderer traces, so a still keeps
// refining. A resize drops the kept frame (the renderer's side then shows the live image): keep again.

type Send = (args: { keep?: boolean; at: number | null }) => Promise<unknown>

export class Wipe {
  /** whether a frame is kept and the divider shows */
  on = $state(false)
  /** where the divider is, a share of the view's width from its left edge */
  at = $state(0.5)
  #send: Send
  #sending = false
  #pending: number | null = null

  constructor(send: Send) {
    this.#send = send
  }

  /** Keeps the frame as it is now, the divider in the middle. */
  keep() {
    this.on = true
    this.at = 0.5
    this.#pending = null
    void this.#send({ keep: true, at: this.at }).catch(() => (this.on = false))
  }

  /** Moves the divider: one command out at a time, the latest position next. */
  move(at: number) {
    this.at = Math.min(1, Math.max(0, Number.isFinite(at) ? at : this.at))
    if (!this.on) return
    this.#pending = this.at
    if (!this.#sending) void this.#flush()
  }

  async #flush() {
    this.#sending = true
    while (this.#pending !== null && this.on) {
      const at = this.#pending
      this.#pending = null
      await this.#send({ at }).catch(() => {})
    }
    this.#sending = false
  }

  /** Ends the wipe: the renderer lets the kept frame go. */
  end() {
    if (!this.on) return
    this.on = false
    this.#pending = null
    void this.#send({ at: null }).catch(() => {})
  }
}

export const wipe = new Wipe(async (args) => {
  const { native } = await import('../state/native.svelte')
  return native.cmd('view.wipe', args, { touch: false })
})
