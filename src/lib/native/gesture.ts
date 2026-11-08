// A slider's drag, press to release, is one step of the renderer's history (protocol 11): the
// morph.set, pose.set, material.set, wardrobe.tight, figure.contact, figure.rain, physics.set, physics.secondary and physics.soft sent meanwhile carry one gesture id. The release ends it
// once the value a slider still holds (frameBatch.ts) has gone, so that goes with it.
// Without a press (arrow keys, a typed number) the renderer merges a slider's edits by time.

import { afterBatches } from '../frameBatch'

const CARRY = new Set(['morph.set', 'pose.set', 'material.set', 'wardrobe.tight', 'figure.contact', 'figure.rain', 'physics.set', 'physics.secondary', 'physics.soft'])
let count = 0
let current: number | null = null

/** A press anywhere in the window: a gesture starts. */
export function pressed() {
  current = ++count
}

/** The release: the gesture ends once the batched values have gone. */
export function released(later: (run: () => void) => unknown = (run) => requestAnimationFrame(() => afterBatches(run))) {
  const id = current
  later(() => {
    if (current === id) current = null
  })
}

/** A command's args with the gesture going on, for the commands a slider sends. */
export function withGesture(name: string, args: Record<string, unknown>): Record<string, unknown> {
  return current !== null && CARRY.has(name) && !('gesture' in args) ? { ...args, gesture: { id: current } } : args
}
