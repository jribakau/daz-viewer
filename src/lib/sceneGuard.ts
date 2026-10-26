// Keeps a scene that was not saved from being lost: a copy is autosaved while it has edits, closing
// the window asks first, and when the renderer dies with the scene in it the copy is offered back
// once a renderer runs again. The copy is `autosave.fvscene` next to the settings. Undo
// (undo/history.svelte.ts) takes back single edits; this guards the whole scene, which a crash or a
// closed window would take with it.

import { appConfigDir, join } from '@tauri-apps/api/path'
import { getCurrentWindow } from '@tauri-apps/api/window'
import { ask } from '@tauri-apps/plugin-dialog'
import { app } from './state/app.svelte'
import { native } from './state/native.svelte'
import { nativeScene } from './native/scene'
import { inTauri } from './ipc'
import { loadScene, writeTextFile } from './actions'

/** How often an edited scene is copied. Saving asks the renderer for each figure's state, a few ms. */
const AUTOSAVE_MS = 60_000

let file: string | null = null
/** When the copy was last written in this session, and the edit it holds. */
let savedAt: number | null = null
let savedEdits = -1
let saving = false

async function autosaveFile(): Promise<string> {
  file ??= await join(await appConfigDir(), 'autosave.fvscene')
  return file
}

/** Writes the copy, when there are edits it doesn't hold yet and nothing is loading. */
async function autosave() {
  if (saving || !native.base || !native.unsaved || app.busy || native.runningJob || native.editCount === savedEdits) return
  saving = true
  try {
    const edits = native.editCount
    const scene = await nativeScene()
    if (!scene) return
    await writeTextFile(await autosaveFile(), JSON.stringify(scene))
    savedEdits = edits
    savedAt = Date.now()
  } catch (e) {
    console.warn('[autosave]', e)
  } finally {
    saving = false
  }
}

/** The renderer is back after a crash that took the scene: offers the copy. */
async function recover() {
  if (savedAt === null) {
    native.endRecovery(false)
    app.notify('The scene was lost with the renderer, and nothing had been autosaved yet.', 'warn', 12000)
    return
  }
  const at = new Date(savedAt).toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' })
  // the history waits for this answer and the copy (NativeClient.stop): it carries on into the
  // copy once that opened, or goes
  let kept = false
  try {
    if (await ask(`The renderer stopped and the scene went with it. Open the copy autosaved at ${at}? Undo carries on in it.`, { title: 'Recover the scene', kind: 'warning', okLabel: 'Open', cancelLabel: 'Leave it' }))
      kept = await loadScene(await autosaveFile(), { recovered: true })
  } finally {
    native.endRecovery(kept)
  }
}

/** Starts the autosave, the question on closing and the crash recovery. Once, at startup. */
export function guardScene() {
  if (!inTauri) return
  setInterval(() => void autosave(), AUTOSAVE_MS)
  native.onRecover = () => void recover()
  void getCurrentWindow().onCloseRequested(async (event) => {
    if (native.unsaved && !(await ask('The scene has changes that were not saved. Close anyway?', { title: 'Close', kind: 'warning', okLabel: 'Close without saving', cancelLabel: 'Cancel' }))) {
      event.preventDefault()
      return
    }
    // a change made in the last moment before closing is still saved
    await app.flushSettings()
  })
}
