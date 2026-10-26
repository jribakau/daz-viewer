// The undo history: steps done and undone, each knowing how to go back and forth. The renderer has
// no undo of its own for the scene of props, so a step sends the commands that put back what an edit
// replaced (undo/history.svelte.ts builds them). Kept apart from Svelte and the renderer so it can be
// tested.

export interface Step {
  /** What it was, for the Undo button's tooltip: "Move Fox", "Morph Body Tone". */
  label: string
  /**
   * Edits with the same key in a row, each within MERGE_MS of the last, are one step: a slider drag
   * or a scrub is one undo, not one per frame.
   */
  key?: string
  undo(): Promise<void>
  redo(): Promise<void>
}

interface Kept extends Step {
  at: number
  /** The renderer it was recorded against (see `remap`): the ids it names are that renderer's. */
  gen: number
}

export interface UndoStackOptions {
  now?: () => number
  /** Steps kept; the oldest go. */
  limit?: number
  mergeMs?: number
  /** Called after every change to what can be undone or redone. */
  changed?: () => void
  /** A step failed to undo or redo; it is dropped. */
  failed?: (label: string, error: unknown) => void
}

export class UndoStack {
  private done: Kept[] = []
  private undone: Kept[] = []
  /**
   * Which renderer the history is at: a crash's recovered scene is another renderer's, whose ids
   * start again from p:1 and so mean other props than the same ids before (`remap`).
   */
  private gen = 0
  /**
   * Per renderer, ids of things undo made again (a removed prop put back gets a new id): old id ->
   * the id it has now, and the renderer that gave it (a step from before a crash puts a prop back
   * into the renderer there is now).
   */
  private aliases: Map<string, { id: string; gen: number }>[] = [new Map()]
  /** Per renderer but the last: its ids -> the next one's, as the recovered copy put them. */
  private remaps: Map<string, string>[] = []
  /** The renderer of the step running, whose ids `resolve` and `alias` are given. */
  private runningGen: number | null = null
  /** One undo or redo at a time: a held Ctrl+Z goes step by step. */
  private running: Promise<void> = Promise.resolve()
  private now: () => number
  private limit: number
  private mergeMs: number
  private changed: () => void
  private failed: (label: string, error: unknown) => void

  constructor(opts: UndoStackOptions = {}) {
    this.now = opts.now ?? (() => Date.now())
    this.limit = opts.limit ?? 200
    this.mergeMs = opts.mergeMs ?? 800
    this.changed = opts.changed ?? (() => {})
    this.failed = opts.failed ?? (() => {})
  }

  get undoLabel(): string | null {
    return this.done.at(-1)?.label ?? null
  }

  get redoLabel(): string | null {
    return this.undone.at(-1)?.label ?? null
  }

  /**
   * A new edit: a step of its own, or the same drag as the last step. What was undone can't be redone
   * after it. Returns the step as kept, for `drop`.
   */
  push(step: Step): Step {
    const top = this.done.at(-1)
    const at = this.now()
    let kept: Kept
    if (step.key !== undefined && top?.key === step.key && top.gen === this.gen && at - top.at <= this.mergeMs && !this.undone.length) {
      // the first edit's undo is the one that goes back to before the drag
      top.redo = step.redo
      top.at = at
      kept = top
    } else {
      kept = { ...step, at, gen: this.gen }
      this.done.push(kept)
      if (this.done.length > this.limit) this.done.shift()
    }
    this.undone = []
    this.changed()
    return kept
  }

  /** Forgets one step, wherever it is: an edit pushed when it was sent that turned out to change nothing. */
  drop(step: Step) {
    const before = this.done.length + this.undone.length
    this.done = this.done.filter((s) => s !== step)
    this.undone = this.undone.filter((s) => s !== step)
    if (this.done.length + this.undone.length !== before) this.changed()
  }

  undo(): Promise<void> {
    return this.queue(this.done, this.undone, 'undo')
  }

  redo(): Promise<void> {
    return this.queue(this.undone, this.done, 'redo')
  }

  /** Forgets everything: another scene, a renderer started again. */
  clear() {
    this.done = []
    this.undone = []
    this.gen = 0
    this.aliases = [new Map()]
    this.remaps = []
    this.changed()
  }

  /** `from` (an id the running step names) was made again as `to` (the renderer's now); what refers to `from` now means `to`. */
  alias(from: string, to: string) {
    const gen = this.runningGen ?? this.gen
    if (from !== to || gen !== this.gen) this.aliases[gen].set(from, { id: to, gen: this.gen })
  }

  /**
   * The renderer was started again and the scene recovered into it: `ids` maps the old renderer's
   * ids, as the copy had them, to the new one's. The history goes on; its steps from before name
   * their props through this map, applied once, and one that names a prop the copy lacks (gone with
   * the crash, added after the copy was made) is dropped when reached instead of reaching a prop
   * that has its id now.
   */
  remap(ids: Map<string, string>) {
    this.remaps[this.gen] = new Map(ids)
    this.gen++
    this.aliases[this.gen] = new Map()
  }

  /**
   * The id a recorded id stands for now, the id as the running step (or, outside one, an edit now)
   * names it. Throws when it is of a renderer before a crash and the recovered scene doesn't have it.
   */
  resolve(id: string): string {
    const seen = new Set<string>()
    let at = id
    let gen = this.runningGen ?? this.gen
    for (;;) {
      const made = this.aliases[gen].get(at)
      if (made && !seen.has(`${gen} ${at}`)) {
        seen.add(`${gen} ${at}`)
        ;({ id: at, gen } = made)
        continue
      }
      if (gen >= this.gen) return at
      const next = this.remaps[gen].get(at)
      if (next === undefined) throw new Error('a prop it names is not in the recovered scene')
      at = next
      gen++
    }
  }

  private queue(from: Kept[], to: Kept[], way: 'undo' | 'redo'): Promise<void> {
    this.running = this.running.then(async () => {
      const step = from.pop()
      if (!step) return
      this.changed()
      this.runningGen = step.gen
      try {
        await step[way]()
        // a step done again counts from now, so it doesn't merge with the next edit
        step.at = -Infinity
        to.push(step)
      } catch (e) {
        this.failed(step.label, e)
      } finally {
        this.runningGen = null
      }
      this.changed()
    })
    return this.running
  }
}
