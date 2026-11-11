// The backdrop's plants: whether the kit folder holds them, and their download
// (src-tauri/src/backdrop_kit.rs). The renderer plants a backdrop from that folder
// (fv_host_backdrop.cpp); with none there its topic says `missing` and the Light tab offers this.

import { backdropKitStatus, cancelBackdropKit, downloadBackdropKit } from '../ipc'
import { native } from '../state/native.svelte'

export const kit = $state({
  /** The folder holds this build's plants; `checked`, once that has been asked. */
  ready: false,
  checked: false,
  /** The folder holds an older build's plants: they only need bringing up to date. */
  stale: false,
  /** It holds Mature woods' grown firs; `downloadingMature`, a download is fetching them. */
  mature: false,
  downloadingMature: false,
  downloading: false,
  /** Bytes of the download's total, 0 before Poly Haven has said what there is. */
  done: 0,
  total: 0,
  step: '',
  /** Why the last download stopped, '' when it didn't or was cancelled. */
  error: '',
})

/** How far a download is, as the panel says it: "34 of 127 MB", or the step before the size is known. */
export function progressText(done: number, total: number, step: string): string {
  const mb = (bytes: number) => Math.round(bytes / (1 << 20))
  if (total <= 0) return step || 'Starting'
  return done >= total ? step || 'Finishing' : `${mb(done)} of ${mb(total)} MB`
}

/** Reads whether the plants are there. */
export async function checkKit() {
  if (kit.downloading) return
  const status = await backdropKitStatus().catch(() => null)
  kit.ready = status?.ready ?? false
  kit.stale = status?.stale ?? false
  kit.mature = status?.mature ?? false
  kit.checked = true
}

/** Downloads the plants (with `mature`, Mature woods' grown firs too), then has the renderer read the
 * folder again. Answers whether they are all there. */
export async function downloadKit(mature = false): Promise<boolean> {
  if (kit.downloading) return false
  Object.assign(kit, { downloading: true, downloadingMature: mature, done: 0, total: 0, step: '', error: '' })
  try {
    const status = await downloadBackdropKit((p) => Object.assign(kit, p), mature)
    kit.ready = status.ready
    kit.stale = status.stale ?? false
    kit.mature = status.mature ?? false
    await native.applySettings({ backdropKitChanged: true })
    return kit.ready
  } catch (e) {
    const said = String((e as Error)?.message ?? e)
    if (said !== 'Cancelled') kit.error = said
    return false
  } finally {
    kit.downloading = false
    kit.downloadingMature = false
  }
}

export const cancelKit = () => cancelBackdropKit().catch(() => {})
