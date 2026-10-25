// The viewport's frame stream is an <img> on the renderer's MJPEG endpoint. When the connection
// drops while the renderer keeps its address (a stalled socket, a network hiccup), the image stays
// broken until something changes its URL; this tries again, a little later each time, by changing a
// counter in the URL. A renderer at a new address, or a frame arriving, starts the delays over.

export const RETRY_FIRST_MS = 500
export const RETRY_MAX_MS = 5000

export class StreamRetry {
  /** Goes in the stream's URL; a new value is a new connection. */
  attempt = 0
  private delay = RETRY_FIRST_MS
  private timer: ReturnType<typeof setTimeout> | null = null

  constructor(
    private readonly bump: (attempt: number) => void,
    private readonly schedule: (fn: () => void, ms: number) => ReturnType<typeof setTimeout> = setTimeout,
    private readonly cancel: (t: ReturnType<typeof setTimeout>) => void = clearTimeout,
  ) {}

  /** The image failed: try again after the current delay, which then doubles up to the cap. */
  failed() {
    if (this.timer !== null) return
    const ms = this.delay
    this.delay = Math.min(RETRY_MAX_MS, this.delay * 2)
    this.timer = this.schedule(() => {
      this.timer = null
      this.bump(++this.attempt)
    }, ms)
  }

  /** A frame arrived, or the renderer is a new one: the next failure tries again soon. */
  reset() {
    this.delay = RETRY_FIRST_MS
    if (this.timer !== null) this.cancel(this.timer)
    this.timer = null
  }
}
