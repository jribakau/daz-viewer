// Slider input arrives faster than frames are drawn: a mouse reports at 125 Hz or more, a screen
// draws at 60. Applying every event runs the morph or the pose, the formulas that follow and the
// refits for each, and only the last of a frame's events can be seen. A batch keeps the newest
// value of each key and hands them over once per animation frame.

export interface FrameBatch<V> {
  /** Sets `key`'s value; the newest one before the frame is the one applied. */
  push(key: string, value: V): void
  /** Applies what is waiting now, instead of at the next frame. */
  flush(): void
  /** Drops what is waiting, without applying it. */
  discard(): void
}

export function frameBatch<V>(
  apply: (latest: Map<string, V>) => void,
  schedule: (run: () => void) => number = (run) => requestAnimationFrame(run),
  cancel: (handle: number) => void = (handle) => cancelAnimationFrame(handle),
): FrameBatch<V> {
  let waiting = new Map<string, V>()
  let handle: number | null = null
  const flush = () => {
    if (handle !== null) cancel(handle)
    handle = null
    if (!waiting.size) return
    const latest = waiting
    waiting = new Map()
    apply(latest)
  }
  return {
    push(key, value) {
      waiting.set(key, value)
      handle ??= schedule(flush)
    },
    flush,
    discard() {
      if (handle !== null) cancel(handle)
      handle = null
      waiting = new Map()
    },
  }
}
