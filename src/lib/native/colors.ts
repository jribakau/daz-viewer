// A worn item's colour: `wardrobe.color` puts the item back as it was worn and applies only the
// preset's part on its surfaces, so colours don't stack. Several items (a hair's pieces) go as one. The Material tab's Hair section and the
// Library's colours for a worn piece both go through here.

import { app } from '../state/app.svelte'
import { native } from '../state/native.svelte'

/**
 * Puts the colour preset at `rel` on the worn item `item` ("i:3", or several) of figure `prop`, or
 * with null the item as it was worn. Resolves true once it is on; false, with a notice saying why, when the
 * renderer refused.
 */
export async function chooseItemColor(prop: string, item: string | string[], rel: string | null): Promise<boolean> {
  try {
    const answer = await native.cmd<{ job?: unknown } | null>('wardrobe.color', { prop, item, rel })
    if (answer?.job !== undefined) await native.waitJob(answer.job)
    return true
  } catch (e) {
    app.notify(`Could not change the colour: ${(e as Error).message ?? e}`, 'error', 8000)
    return false
  }
}
