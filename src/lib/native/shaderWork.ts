// What the renderer is building, for the viewport's badge. The renderer's `/stats` answers from the
// stream's own thread, so it is the one thing that still answers while a build holds the application
// thread and every command waits.

export interface ShaderWork {
  /** `compile` and `pipeline` hold the view until they end; `warm` builds ahead of need, behind everything else. */
  stage: 'compile' | 'pipeline' | 'warm'
  /** How long it has been going. */
  ms: number
}

export interface ShaderBadge {
  label: string
  /** Whether the view is paused until it ends. */
  blocking: boolean
  /** Whole seconds so far, for a wait; null for work nothing waits on. */
  seconds: number | null
  title: string
}

/** A build quicker than this (from the pipeline cache, about 20 ms) is no wait to explain. */
const SHOW_BUILD_AFTER_MS = 400
/** The warm-up takes about 70 ms from the cache: only real work, after an update or a new driver or for a new scene feature, is worth a word. */
const SHOW_WARM_AFTER_MS = 1500
const POLL_MS = 500

const BUILDING =
  "The renderer is building a shader it hasn't used yet, for your GPU and driver. The view is paused until it's done, and changes you make meanwhile apply then. It can take a minute or two, and the result is kept, so it happens once for each shader."
const WARMING =
  "Getting RTX's shaders ready in the background, after an update, a new driver or a change in the scene, so RTX doesn't stop to build them. You can keep working. If RTX needs one before it's ready, the view waits for it."

/** The badge for what `/stats` reports; null when there is nothing to say. */
export function shaderBadge(work: ShaderWork | null | undefined): ShaderBadge | null {
  if (!work) return null
  if (work.stage === 'warm') {
    if (work.ms < SHOW_WARM_AFTER_MS) return null
    return { label: 'Preparing shaders', blocking: false, seconds: null, title: WARMING }
  }
  if (work.ms < SHOW_BUILD_AFTER_MS) return null
  return { label: work.stage === 'compile' ? 'Compiling shaders' : 'Building shaders', blocking: true, seconds: Math.floor(work.ms / 1000), title: BUILDING }
}

/** Reads `/stats` twice a second and hands on what it says, one request at a time. A renderer before this field says nothing. Returns the stop. */
export function watchShaderWork(stats: () => Promise<{ shaderWork?: { stage?: string; ms?: number } } | null>, set: (work: ShaderWork | null) => void, everyMs = POLL_MS): () => void {
  let asking = false
  let stopped = false
  const timer = setInterval(() => {
    if (asking) return
    asking = true
    void stats()
      .catch(() => null)
      .then((s) => {
        asking = false
        if (stopped) return
        const w = s?.shaderWork
        set(w && (w.stage === 'compile' || w.stage === 'pipeline' || w.stage === 'warm') ? { stage: w.stage, ms: w.ms ?? 0 } : null)
      })
  }, everyMs)
  return () => {
    stopped = true
    clearInterval(timer)
    set(null)
  }
}
