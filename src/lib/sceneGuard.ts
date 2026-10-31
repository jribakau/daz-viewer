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

/** How long closing the window waits for the renderer. */
const CLOSE_WAIT_MS = 1500

let file: string | null = null

async function recoveryFile(): Promise<string> {
  file ??= await join(await appConfigDir(), 'recovery.json')
  return file
}

type Offered = 'whole' | 'part' | 'failed' | 'left'

/** Offers a kept scene back, and says how that went. */
async function offer(from: string, question: string, file: string | null): Promise<Offered> {
  if (!(await ask(question, { title: 'Recover the scene', kind: 'warning', okLabel: 'Bring it back', cancelLabel: 'Leave it' }))) return 'left'
  try {
    const answer = await native.cmd<{ job?: unknown; problems?: string[] } | null>('scene.recover', { path: from })
    const end = answer?.job !== undefined ? ((await native.waitJob(answer.job)) as { problems?: string[] }) : answer
    if (end?.problems?.length) {
      app.notify(`Some of the scene could not come back: ${end.problems.join('; ')}`, 'warn', 12000)
      return 'part'
    }
    // all of it: the scene is that file's again, with what wasn't saved still to save
    app.scenePath = file
    native.markUnsaved()
    app.notify('The scene is back as it was. Save it to keep it.')
    return 'whole'
  } catch (e) {
    app.notify(`Could not bring the scene back: ${(e as Error).message ?? e}`, 'error', 12000)
    return 'failed'
  }
}

const keptAt = (at?: number | null) => (at ? ` (kept at ${new Date(at).toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' })})` : '')

/**
 * A renderer runs (`first`: as the app starts; else again, after one stopped): offers back the scene
 * the last one kept, then has this one keep its own there. A copy that came back only in part, or
 * couldn't be read, is the only one of that scene (the library drive may just not be mounted): it goes
 * aside and is offered again, rather than being written over.
 */
async function recover(first: boolean) {
  const path = await recoveryFile()
  const aside = await join(await appConfigDir(), 'recovery.prev.json')
  const file = native.takeFileBeforeStop()
  let keepAs: string | undefined
  try {
    type Kept = { props?: number; at?: number | null; unreadable?: boolean }
    const kept = await native.cmd<Kept>('recovery.peek', { path })
    if (kept?.unreadable) keepAs = aside
    if (native.props.length) return
    if (kept?.props) {
      const what = first ? 'The app closed without its scene being closed' : 'The renderer stopped and the scene went with it'
      const offered = await offer(path, `${what}. Bring the scene back as it was${keptAt(kept.at)}?`, file)
      if (offered === 'part' || offered === 'failed') keepAs = aside
    } else {
      const older = await native.cmd<Kept>('recovery.peek', { path: aside })
      if (older?.props) {
        const offered = await offer(aside, `A scene that came back only in part is still kept${keptAt(older.at)}. Bring it back?`, null)
        if (offered === 'whole' || offered === 'left') await native.cmd('recovery.forget', { path: aside })
      }
    }
  } catch (e) {
    keepAs = aside
    console.warn('[recovery]', e)
  } finally {
    // this renderer keeps its scene there from now on, in place of the one offered
    await native.cmd('recovery.file', keepAs ? { path, keepAs } : { path }).catch((e) => console.warn('[recovery]', e))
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
    // a change made in the last moment before closing is still saved
    await app.flushSettings()
    // closed as meant: nothing to offer back at the next start. A hung renderer mustn't keep the window
    // open for it: a copy left behind is only offered back, which is safe
    const told = native.cmd('recovery.file', { path: null }).catch(() => {})
    await Promise.race([told, new Promise((done) => setTimeout(done, CLOSE_WAIT_MS))])
  })
}
