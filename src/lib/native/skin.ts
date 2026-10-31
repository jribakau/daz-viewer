// Another skin or makeup on a figure: `material.skin` puts the character's skin back as it came and
// applies only the preset's part on it, so skins don't stack; `material.makeup` takes off only what
// the last makeup set. The Material tab's Skin section and the Library window both go through here.

import { app } from '../state/app.svelte'
import { native } from '../state/native.svelte'

async function choose(command: string, what: string, prop: string, rel: string | null): Promise<boolean> {
  try {
    const answer = await native.cmd<{ job?: unknown } | null>(command, { prop, rel })
    if (answer?.job !== undefined) await native.waitJob(answer.job)
    return true
  } catch (e) {
    app.notify(`Could not change the ${what}: ${(e as Error).message ?? e}`, 'error', 8000)
    return false
  }
}

/**
 * Puts the skin preset at `rel` on figure `prop`, or with null the character's own skin. Resolves
 * true once it is on; false, with a notice saying why, when the renderer refused.
 */
export const chooseSkin = (prop: string, rel: string | null) => choose('material.skin', 'skin', prop, rel)

/** The same for makeup; null takes the last makeup off. */
export const chooseMakeup = (prop: string, rel: string | null) => choose('material.makeup', 'makeup', prop, rel)

/** Puts the tattoo at `rel` on top of those on figure `prop`. */
export const addTattoo = (prop: string, rel: string) => choose('material.tattoo', 'tattoos', prop, rel)

/** Shows, hides or fades one of them. A fade cooks the skin's maps, so it is sent when you let go. */
export function setTattoo(prop: string, rel: string, values: { on?: boolean; opacity?: number }) {
  return native.cmd('material.tattoo.set', { prop, rel, ...values }).catch((e) => app.notify(`Could not change the tattoo: ${(e as Error).message ?? e}`, 'error', 8000))
}

/** Takes one off, or with no `rel` all of them. Ctrl+Z puts them back. */
export function removeTattoo(prop: string, rel?: string) {
  return native.cmd('material.tattoo.remove', rel ? { prop, rel } : { prop }).catch((e) => app.notify(`Could not remove the tattoo: ${(e as Error).message ?? e}`, 'error', 8000))
}
