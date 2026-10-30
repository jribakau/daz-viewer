// Keeps a scene that was not saved from being lost. Closing the window with changes asks first. The
// renderer keeps a copy of the scene on disk, `recovery.json` next to the settings, rewritten a moment
// after each change (fv_host.hpp's recovery.file). When the renderer or the app stopped without the
// scene being closed, the copy is offered back once a renderer runs again: every prop as it was, under
// the same ids. Undo (undo/history.svelte.ts) takes back single edits; this guards the whole scene.

import { appConfigDir, join } from '@tauri-apps/api/path'
import { getCurrentWindow } from '@tauri-apps/api/window'
import { ask } from '@tauri-apps/plugin-dialog'
import { app } from './state/app.svelte'
import { native } from './state/native.svelte'
import { inTauri } from './ipc'

let file: string | null = null

async function recoveryFile(): Promise<string> {
  file ??= await join(await appConfigDir(), 'recovery.json')
  return file
}

/**
 * A renderer runs (`first`: as the app starts; else again, after one stopped): offers back the scene
 * the last one kept, then has this one keep its own there.
 */
async function recover(first: boolean) {
  const path = await recoveryFile()
  const file = native.takeFileBeforeStop()
  try {
    const kept = await native.cmd<{ props?: number; at?: number | null }>('recovery.peek', { path })
    if (!kept?.props || native.props.length) return
    const at = kept.at ? ` (kept at ${new Date(kept.at).toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' })})` : ''
    const what = first ? 'The app closed without its scene being closed' : 'The renderer stopped and the scene went with it'
    if (!(await ask(`${what}. Bring the scene back as it was${at}?`, { title: 'Recover the scene', kind: 'warning', okLabel: 'Bring it back', cancelLabel: 'Leave it' }))) return
    const answer = await native.cmd<{ job?: unknown; problems?: string[] } | null>('scene.recover', { path })
    const end = answer?.job !== undefined ? ((await native.waitJob(answer.job)) as { problems?: string[] }) : answer
    if (end?.problems?.length) app.notify(`Some of the scene could not come back: ${end.problems.join('; ')}`, 'warn', 12000)
    else {
      // all of it: the scene is that file's again, with what wasn't saved still to save
      app.scenePath = file
      native.markUnsaved()
      app.notify('The scene is back as it was. Save it to keep it.')
    }
  } catch (e) {
    app.notify(`Could not bring the scene back: ${(e as Error).message ?? e}`, 'error', 12000)
  } finally {
    // this renderer keeps its scene there from now on, in place of the one offered
    await native.cmd('recovery.file', { path }).catch((e) => console.warn('[recovery]', e))
  }
}

/** Starts the question on closing and the crash recovery. Once, at startup. */
export function guardScene() {
  if (!inTauri) return
  native.onRecover = (first) => void recover(first)
  void getCurrentWindow().onCloseRequested(async (event) => {
    if (native.unsaved && !(await ask('The scene has changes that were not saved. Close anyway?', { title: 'Close', kind: 'warning', okLabel: 'Close without saving', cancelLabel: 'Cancel' }))) {
      event.preventDefault()
      return
    }
    // closed as meant: nothing to offer back at the next start
    await native.cmd('recovery.file', { path: null }).catch(() => {})
    // a change made in the last moment before closing is still saved
    await app.flushSettings()
  })
}
