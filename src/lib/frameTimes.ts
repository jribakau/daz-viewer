/** The renderer's /frametimes answer: the frames after `since`, oldest first, in ms. */
export interface FrameTimes {
  next: number
  interval: number[]
  gpu: number[]
}

/** Frames the graph shows. */
export const GRAPH_FRAMES = 240

/** The graph's top, ms: the first step at or above the slowest frame shown, so a spike stays in view. */
const SCALE_STEPS = [8.33, 16.67, 33.33, 50, 100, 200, 500, 1000, 2000, 5000]

export function graphScale(frames: readonly number[]): number {
  const slowest = frames.reduce((m, v) => Math.max(m, v), 0)
  return SCALE_STEPS.find((s) => s >= slowest) ?? SCALE_STEPS[SCALE_STEPS.length - 1]
}

/** `kept` with `added` after it, the last `cap` of them. */
export function appendFrames(kept: readonly number[], added: readonly number[], cap = GRAPH_FRAMES): number[] {
  const all = kept.concat(added)
  return all.length > cap ? all.slice(all.length - cap) : all
}
