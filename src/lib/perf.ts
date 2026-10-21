// Load-time instrumentation. A load is a sequence of stages, each recorded as a performance
// measure (so it shows in the DevTools Performance panel) and summed into one console line at
// the end. Work spread across a stage (parsing every file, building every mesh) is accumulated
// separately with `add` / `time`.

export class LoadTimer {
  private readonly t0 = performance.now()
  private last = this.t0
  private readonly stages: [string, number][] = []
  private readonly totals = new Map<string, { ms: number; count: number }>()

  constructor(readonly label: string) {}

  /** Ends the current stage, naming it. */
  mark(stage: string) {
    const now = performance.now()
    try {
      performance.measure(`[load] ${stage}`, { start: this.last, end: now })
    } catch {
      /* measure with options is unsupported */
    }
    this.stages.push([stage, now - this.last])
    this.last = now
  }

  /** Adds to a running total, e.g. time spent parsing JSON across every file. */
  add(name: string, ms: number, count = 1) {
    const t = this.totals.get(name)
    if (t) {
      t.ms += ms
      t.count += count
    } else this.totals.set(name, { ms, count })
  }

  /** Runs `fn` and adds its duration to the `name` total. */
  time<T>(name: string, fn: () => T): T {
    const t = performance.now()
    try {
      return fn()
    } finally {
      this.add(name, performance.now() - t)
    }
  }

  /** Awaits `fn` and adds its duration to the `name` total: wall time, including work done in a worker meanwhile. */
  async timeAsync<T>(name: string, fn: () => Promise<T>): Promise<T> {
    const t = performance.now()
    try {
      return await fn()
    } finally {
      this.add(name, performance.now() - t)
    }
  }

  /** Logs the summary and returns it. */
  end(): string {
    const total = performance.now() - this.t0
    const fmt = (ms: number) => (ms >= 1000 ? `${(ms / 1000).toFixed(2)} s` : `${Math.round(ms)} ms`)
    const stages = this.stages.map(([s, ms]) => `${s} ${fmt(ms)}`).join(' · ')
    const totals = [...this.totals].map(([s, t]) => `${s} ${fmt(t.ms)} (${t.count}×)`).join(' · ')
    const line = `[load] ${this.label} ${fmt(total)}: ${stages}${totals ? `\n[load]   within: ${totals}` : ''}`
    console.info(line)
    return line
  }
}
