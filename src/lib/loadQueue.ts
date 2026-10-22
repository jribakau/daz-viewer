// Model loads run one at a time, in the order they were asked for. Library picks, drops, scene
// files and "put this on" all change the one model on screen, and each takes seconds: started
// together they raced. Whichever finished last won `setModel`, a wear could attach to a figure
// that was being replaced, and the first to finish cleared the busy state while the others ran.
//
// A load that replaces the model ('replace': a figure, a scene, Shift-click) cancels everything
// running or waiting before it: that work is for a model that is going away. Its AbortSignal is
// aborted, the loaders stop at their next checkpoint, and nothing cancelled reaches the viewer.
// Loads that add to the model ('add': a wearable, which only turns out to be one once its file is
// read) wait their turn instead: they apply to whatever model the earlier loads leave.

export type LoadKind = 'replace' | 'add'

interface Job {
  controller: AbortController
}

export class LoadQueue {
  private tail: Promise<void> = Promise.resolve()
  private jobs = new Set<Job>()

  /** `onIdle` runs when the last load, running or waiting, is done. */
  constructor(private onIdle: () => void) {}

  /** No load is running or waiting. */
  get idle(): boolean {
    return this.jobs.size === 0
  }

  /**
   * Runs `work` once the loads before it are done. Resolves with its result, or with undefined
   * when it was cancelled (its signal aborted) before or while it ran. A failure of a load that
   * was not cancelled is rethrown; one after cancellation is moot and dropped.
   */
  run<T>(kind: LoadKind, work: (signal: AbortSignal) => Promise<T>): Promise<T | undefined> {
    const job: Job = { controller: new AbortController() }
    if (kind === 'replace') for (const earlier of this.jobs) earlier.controller.abort()
    this.jobs.add(job)

    const result = this.tail.then(async () => {
      const { signal } = job.controller
      if (signal.aborted) return undefined
      try {
        return await work(signal)
      } catch (e) {
        if (signal.aborted) return undefined
        throw e
      }
    })
    // the next load waits for this one however it ends
    this.tail = result
      .then(
        () => undefined,
        () => undefined,
      )
      .then(() => {
        this.jobs.delete(job)
        if (this.jobs.size === 0) this.onIdle()
      })
    return result
  }
}
