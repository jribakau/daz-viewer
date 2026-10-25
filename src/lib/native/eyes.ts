// Another pair of eyes on a figure: `material.eyes` puts the eye surfaces back as the character
// came and applies only the eye part of the preset, so presets don't stack. The Material tab's Eyes
// section and the Library window's eye presets both go through here.

import { app } from '../state/app.svelte'
import { native } from '../state/native.svelte'

/**
 * Puts the eye preset at `rel` on figure `prop`, or with null the character's own eyes. Resolves
 * true once they are on; false, with a notice saying why, when the renderer refused.
 */
export async function chooseEyes(prop: string, rel: string | null): Promise<boolean> {
  try {
    const answer = await native.cmd<{ job?: unknown } | null>('material.eyes', { prop, rel })
    if (answer?.job !== undefined) await native.waitJob(answer.job)
    return true
  } catch (e) {
    app.notify(`Could not change the eyes: ${(e as Error).message ?? e}`, 'error', 8000)
    return false
  }
}
