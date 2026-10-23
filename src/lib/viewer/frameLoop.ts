// The viewer's frame loop. While the view changes it runs on every animation frame. Once the
// view is still (nothing changed for a moment, and what is drawn has converged) there is nothing
// to do between the occasional redraw, so it steps aside to a slow timer: a still viewer wakes a
// few times a second instead of sixty. Anything that changes the image calls `wake()`, and the
// next animation frame runs at once.

/** Where animation frames come from (three's renderer.setAnimationLoop, or a test's clock). */
export interface LoopDriver {
  start(run: () => void): void
  stop(): void
}

export class FrameLoop {
  private timer: ReturnType<typeof setTimeout> | null = null
  /** Running on animation frames, rather than asleep on the timer. */
  private fast = false
  private stopped = true

  /**
   * `step` runs one frame and says whether the view is idle. `slowMs` is how often an idle view
   * wakes: a failed texture fetch can be retried, the stats keep moving, and the path tracer's
   * atlas is checked. Drawing waits for something to call `wake()`.
   */
  constructor(
    private step: () => boolean,
    private driver: LoopDriver,
    private slowMs: number,
  ) {}

  start() {
    this.stopped = false
    this.arm()
  }

  /** The image is about to change: leave the slow timer for animation frames. */
  wake() {
    if (!this.stopped && !this.fast) this.arm()
  }

  stop() {
    this.stopped = true
    this.clear()
    if (this.fast) this.driver.stop()
    this.fast = false
  }

  private clear() {
    if (this.timer !== null) clearTimeout(this.timer)
    this.timer = null
  }

  private arm() {
    this.clear()
    this.fast = true
    this.driver.start(() => this.run())
  }

  private run() {
    if (this.stopped) return
    // a frame that throws is not idle: the loop goes on, as animation frames do, and the error surfaces
    let idle = false
    try {
      idle = this.step()
    } finally {
      this.schedule(idle)
    }
  }

  private schedule(idle: boolean) {
    if (this.stopped) return
    if (idle) {
      if (this.fast) {
        this.fast = false
        this.driver.stop()
      }
      this.timer ??= setTimeout(() => {
        this.timer = null
        this.run()
      }, this.slowMs)
    } else if (!this.fast) this.arm()
  }
}
