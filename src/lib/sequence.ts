// Image sequences from the export loop: a turntable (the free view orbiting its target) or a clip's
// frames, each refined to its still and saved as a numbered file. The steps are planned here and
// run against whatever applies one, waits for its still and saves it, so the loop is the same for
// both kinds and testable without a renderer.

export type V3 = [number, number, number]
export interface View {
  position: V3
  target: V3
  up: V3
}

/** `frames` views around the target, turning about the world's up (Y) from where the view is: the first is the view itself. */
export function turntableViews(view: View, frames: number): View[] {
  const n = Math.max(1, Math.floor(frames))
  const turn = (v: V3, a: number): V3 => [v[0] * Math.cos(a) + v[2] * Math.sin(a), v[1], -v[0] * Math.sin(a) + v[2] * Math.cos(a)]
  const offset: V3 = [view.position[0] - view.target[0], view.position[1] - view.target[1], view.position[2] - view.target[2]]
  return Array.from({ length: n }, (_, i) => {
    const a = (2 * Math.PI * i) / n
    const o = turn(offset, a)
    return { position: [view.target[0] + o[0], view.target[1] + o[1], view.target[2] + o[2]], target: [...view.target], up: turn(view.up, a) }
  })
}

/** The animation topic as far as the current clip goes: clips by id, with their display order, and the current id. */
export interface ClipsTopic<C> {
  clips?: Record<string, C & { order?: number }>
  current?: number | null
}

/**
 * The clip the animation topic calls current. A clip id is a name, not a place in the list (ids
 * may not start at 0, and need not run on), so when the topic names none, or one that is gone, the
 * first clip in display order stands in, as the Animation panel lists them. Null without clips.
 */
export function currentClip<C>(anim: ClipsTopic<C> | null | undefined): C | null {
  const clips = anim?.clips
  if (!clips) return null
  if (anim.current != null && clips[String(anim.current)]) return clips[String(anim.current)]
  const first = Object.entries(clips).sort(([a, x], [b, y]) => (x.order ?? Number(a)) - (y.order ?? Number(b)) || Number(a) - Number(b))[0]
  return first ? first[1] : null
}

const STRUCTURAL = new Set(['load', 'prop.add', 'prop.remove', 'prop.duplicate', 'scene.clear', 'scene.order', 'scene.restore', 'wear', 'wardrobe.remove', 'wardrobe.visible'])

/**
 * Whether a renderer command changes the scene's structure (a prop or an item comes or goes, a new
 * parent, an order, a light's type): what an image sequence's export refuses while it runs (D19),
 * so its frames show the scene it started with. A clip's place and the camera are the sequence's own.
 */
export function structuralCommand(name: string, args: Record<string, unknown> = {}): boolean {
  if (STRUCTURAL.has(name)) return true
  if (name !== 'prop.set') return false
  const light = args.light as { type?: unknown } | undefined
  return 'parent' in args || light?.type !== undefined
}

/**
 * What an opening scene file refuses from anything but itself: a structural command, and a group of
 * the history, which would take the open's place (fv_journal.hpp has one group, no nesting) and split
 * the Open into steps that no longer say they open a file.
 */
export function disturbsOpen(name: string, args: Record<string, unknown> = {}): boolean {
  return structuralCommand(name, args) || name === 'history.begin' || name === 'history.end'
}

/** A clip's frame times at `fps`, evenly spaced from its start, its end left out (a loop's last frame is its first). */
export function clipTimes(duration: number, fps: number): number[] {
  const n = Math.max(1, Math.round(Math.max(0, duration) * Math.max(1, fps)))
  return Array.from({ length: n }, (_, i) => (i * Math.max(0, duration)) / n)
}

/**
 * What a sequence does with the animation: a playing clip is paused for either kind, or a
 * turntable's every frame would start its still again and never finish refining; the clip's own
 * frames pause it whether it plays or not. It plays again after if it was playing.
 */
export function sequencePlayback(kind: 'turntable' | 'clip', playing: boolean): { pause: boolean; resume: boolean } {
  return { pause: kind === 'clip' || playing, resume: playing }
}

/** The file of frame `i` (from 0) of `count`: `<dir>/<base>_0001.<ext>`, padded to at least four digits. */
export function frameFile(dir: string, base: string, i: number, count: number, ext: string): string {
  const width = Math.max(4, String(count).length)
  const sep = dir.includes('\\') && !dir.includes('/') ? '\\' : '/'
  return `${dir.replace(/[\\/]+$/, '')}${sep}${base}_${String(i + 1).padStart(width, '0')}.${ext}`
}

export interface SequenceHost {
  /** Puts frame `i` in place (moves the view, seeks the clip). */
  apply(i: number): Promise<void>
  /** Waits for that frame's still. */
  waitStill(): Promise<'done' | 'timeout' | 'cancelled'>
  /** Saves the frame shown. */
  save(path: string): Promise<void>
}

export interface SequenceResult {
  saved: number
  /** Frames saved before they finished refining (the wait timed out). */
  unconverged: number
  cancelled: boolean
}

/** Applies, refines and saves each frame in turn; stops between frames once `signal` aborts. */
export async function runSequence(count: number, host: SequenceHost, file: (i: number) => string, signal?: AbortSignal, onProgress?: (label: string) => void): Promise<SequenceResult> {
  const out: SequenceResult = { saved: 0, unconverged: 0, cancelled: false }
  for (let i = 0; i < count; i++) {
    if (signal?.aborted) return { ...out, cancelled: true }
    onProgress?.(`Frame ${i + 1} of ${count}`)
    await host.apply(i)
    const still = await host.waitStill()
    if (still === 'cancelled' || signal?.aborted) return { ...out, cancelled: true }
    await host.save(file(i))
    out.saved++
    if (still === 'timeout') out.unconverged++
  }
  return out
}
