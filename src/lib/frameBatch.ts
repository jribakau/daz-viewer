// Slider input arrives faster than frames are drawn: a mouse reports at 125 Hz or more, a screen
// draws at 60. Applying every event runs the morph or the pose, the formulas that follow and the
// refits for each, and only the last of a frame's events can be seen. A batch keeps the newest
// value of each key and hands them over once per animation frame.
//
// The renderer can answer slower than the screen draws, and commands run in order, each after the last
// one's answer: sent every frame they'd queue up, and what's dragged would fall further behind the pointer
// and keep moving after it stops. So when `apply` returns its answer as a promise, nothing more goes until
// that comes back, and then only the newest values.

export interface FrameBatch<V> {
  /** Sets `key`'s value; the newest one before the frame is the one applied. */
  push(key: string, value: V): void
  /** Applies what is waiting now, instead of at the next frame, and without waiting for an answer. */
  flush(): void
  /** Drops what is waiting, without applying it. */
  discard(): void
}

// the batches with a value still to send or an answer still to come
const holding = new Set<object>()
let afterHolding: (() => void)[] = []

/** Runs `run` once every batch has sent what it holds and had its answer: at once when none holds anything. */
export function afterBatches(run: () => void) {
  if (holding.size) afterHolding.push(run)
  else run()
}

export function frameBatch<V>(
  apply: (latest: Map<string, V>) => unknown,
  schedule: (run: () => void) => number = (run) => requestAnimationFrame(run),
  cancel: (handle: number) => void = (handle) => cancelAnimationFrame(handle),
): FrameBatch<V> {
  let waiting = new Map<string, V>()
  let handle: number | null = null
  let unanswered = 0
  const self = {}
  const note = () => {
    if (waiting.size || unanswered) {
      holding.add(self)
      return
    }
    holding.delete(self)
    if (holding.size) return
    const runs = afterHolding
    afterHolding = []
    runs.forEach((run) => run())
  }
  const send = () => {
    if (!waiting.size) return
    const latest = waiting
    waiting = new Map()
    const answer = apply(latest) as PromiseLike<unknown> | undefined
    if (typeof answer?.then !== 'function') return
    unanswered++
    const answered = () => {
      unanswered--
      if (!unanswered && waiting.size) handle ??= schedule(frame)
      note()
    }
    answer.then(answered, answered)
  }
  const frame = () => {
    handle = null
    if (!unanswered) send()
    note()
  }
  return {
    push(key, value) {
      waiting.set(key, value)
      if (!unanswered) handle ??= schedule(frame)
      note()
    },
    flush() {
      if (handle !== null) cancel(handle)
      handle = null
      send()
      note()
    },
    discard() {
      if (handle !== null) cancel(handle)
      handle = null
      waiting = new Map()
      note()
    },
  }
}
