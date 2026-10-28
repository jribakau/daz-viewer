// What makes a scene differ from the file it was opened from or saved to: the commands that change
// what a scene file records (scene.ts), an undo or a redo in the renderer, a scene brought back after
// a crash (it was never saved), and the edits the renderer makes on its own, from the
// viewport (a prop moved with the gizmo, a camera orbited while looking through it, a bone rotated).
// Selecting, the free view, lighting (kept with the settings too) and the render mode are not edits.

import type { TopicEvent } from './props'

const EDIT_COMMANDS = /^(?:load|wear|history\.undo|history\.redo|scene\.recover)$|^(?:prop|morph|pose|material|wardrobe|dforce)\./

/** Whether a command edits the scene. */
export function editsScene(cmd: string): boolean {
  return EDIT_COMMANDS.test(cmd)
}

/** Whether an event from the renderer reports an edit made in the viewport. */
export function eventEditsScene(e: TopicEvent): boolean {
  if (e.kind !== 'patch') return false
  if (e.topic.startsWith('pose/')) return true
  // the gizmo's per-frame patch lists the moved props; a patch of the view alone is not an edit
  return e.topic === 'scene' && !!e.data && typeof e.data === 'object' && !Array.isArray(e.data) && 'props' in e.data
}
