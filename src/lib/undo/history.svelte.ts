// Undo and redo. The renderer keeps the history (docs/command-journal-plan.md, C4): it records each
// edit as it applies it, reading what the edit replaces from its own state, so undo and redo are two
// commands, and what the buttons say is its "history" topic. A drag (a slider's, the gizmo's, a
// bone's rings) is one step from press to release (native/gesture.ts for sliders), and opening a
// scene file is one step (native/scene.ts). The View and Render tabs are settings, not the scene,
// and are not undone. A renderer restart starts the history again.

import { app } from '../state/app.svelte'
import { native } from '../state/native.svelte'
import { afterBatches } from '../frameBatch'

interface HistoryTopic {
  undo?: string[]
  redo?: string[]
  busy?: boolean
}
const topic = () => native.topics.get('history') as HistoryTopic | undefined

/** What the Undo and Redo buttons say: the label of the step each would take, or null. */
export const undoHistory = {
  get undo(): string | null {
    return topic()?.undo?.[0] ?? null
  },
  get redo(): string | null {
    return topic()?.redo?.[0] ?? null
  },
  /** A scene file is opening, or the last undo or redo is still loading: the renderer would refuse another. */
  get busy(): boolean {
    return !!topic()?.busy
  },
}

export const undo = () => step('history.undo')
export const redo = () => step('history.redo')

// a held Ctrl+Z repeats faster than the topic's `busy` comes back: one step at a time from here too
let stepping = false

/** An undo or a redo; one that puts a prop back loads it, under a job. */
async function step(cmd: 'history.undo' | 'history.redo') {
  const what = cmd === 'history.undo' ? 'undo' : 'redo'
  if (stepping || undoHistory.busy) return
  stepping = true
  try {
    // a slider let go a moment ago still holds its last value (frameBatch.ts): that goes first, so
    // the undo takes back the whole drag and not all but its end
    await new Promise<void>((done) => requestAnimationFrame(() => afterBatches(done)))
    const answer = await native.cmd<{ label?: string | null; open?: boolean; job?: unknown; problems?: string[] } | null>(cmd)
    const end = answer?.job !== undefined ? ((await native.waitJob(answer.job)) as { problems?: string[] }) : answer
    // back or forward over an Open: what is there now is not the file the scene had, and Ctrl+Shift+S
    // must not write over it
    if (answer?.open) {
      app.scenePath = null
      native.markUnsaved()
      await native.dropSceneSubdivision()
    }
    if (end?.problems?.length) app.notify(`Could not ${what} all of "${answer?.label}": ${end.problems.join('; ')}`, 'warn', 9000)
  } catch (e) {
    app.notify(`Could not ${what}: ${(e as Error).message ?? e}`, 'error')
  } finally {
    stepping = false
  }
}
