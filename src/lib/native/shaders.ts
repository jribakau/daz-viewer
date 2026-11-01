// A shader preset on some surfaces: `material.shader` swaps a whole one in, lays an option over, and
// with null puts the surfaces back as they came. The Shader section and the Library both go through here.

import { app } from '../state/app.svelte'
import { native } from '../state/native.svelte'

/** Resolves true once it is on; false, with a notice saying why, when the renderer refused. */
export async function chooseShader(prop: string, surfaces: string[], rel: string | null): Promise<boolean> {
  try {
    const answer = await native.cmd<{ job?: unknown } | null>('material.shader', { prop, material: surfaces, rel })
    if (answer?.job !== undefined) await native.waitJob(answer.job)
    return true
  } catch (e) {
    app.notify(`Could not change the shader: ${(e as Error).message ?? e}`, 'error', 8000)
    return false
  }
}
