// A panel's state on its way to the renderer (the lighting, the backdrop): a slider's drag changes it
// many times a frame, and the renderer wants the last of them, one command at a time and in order.

/**
 * Sends a state that keeps changing. `request` marks it changed; the changes of one frame go as one
 * `send`, and a change that comes while a send is on its way goes in the next, after it. `send` reads
 * the state as it is when it runs, and says its own failures. While anything is queued or on its way
 * `sending` is true: what the renderer says of the state meanwhile is older than the panel, and is not
 * to be copied back into it. `settled` runs once everything has gone.
 */
export class Coalesced {
  private dirty = false
  private busy = false
  private flushing: Promise<void> | null = null

  constructor(
    private readonly send: () => Promise<void>,
    /** Whether there is a renderer to send to. */
    private readonly live: () => boolean,
    private readonly settled: () => void = () => {},
  ) {}

  /** Something is queued or on its way. */
  get sending(): boolean {
    return this.busy
  }

  /** The state changed: it goes with the next frame. */
  request() {
    if (!this.live()) return
    this.dirty = true
    if (this.busy) return
    this.busy = true
    requestAnimationFrame(() => void this.flush())
  }

  /**
   * The state is to go, but not yet (a renderer just started, whose own state must not come back over
   * the app's before the app's has gone): `flush` sends it.
   */
  hold() {
    this.dirty = this.busy = true
  }

  /** Nothing is to go any more: the renderer stopped. */
  drop() {
    this.dirty = this.busy = false
  }

  /** Sends what is waiting, now. */
  flush(): Promise<void> {
    this.flushing ??= this.run().finally(() => {
      this.flushing = null
      if (this.dirty && this.live()) return void this.flush()
      this.busy = false
      this.settled()
    })
    return this.flushing
  }

  /** Resolves once the changes so far have gone to the renderer. */
  async sent() {
    while (this.busy && this.live()) await (this.flushing ?? new Promise((r) => requestAnimationFrame(() => r(undefined))))
  }

  // one at a time, so the renderer applies them in order
  private async run() {
    this.busy = true
    while (this.dirty && this.live()) {
      this.dirty = false
      await this.send()
    }
  }
}
