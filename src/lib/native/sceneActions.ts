// What the Scene tab, the viewport's overlay, the menus and the keyboard do to the scene: start an
// empty one, add a camera or a light, duplicate or remove the selected prop, look through a camera,
// choose what the gizmo does.

import { ask } from '@tauri-apps/plugin-dialog'
import { app } from '../state/app.svelte'
import { native } from '../state/native.svelte'
import { isBody, isDaz, type LightType, type PropInfo } from './props'

export type TransformMode = 'move' | 'rotate' | 'scale'

const fail = (e: unknown) => app.notify(String((e as Error).message ?? e), 'error')

/** Empties the scene, after asking when there is something in it. */
export async function newScene() {
  const unsaved = native.unsaved ? ' It has changes that were not saved.' : ''
  if (native.props.length && !(await ask(`Remove everything from the scene?${unsaved}`, { title: 'New scene', kind: 'warning', okLabel: 'Clear' }))) return
  await native.cmd('scene.clear').then(
    () => {
      app.scenePath = null
      void native.dropSceneSubdivision()
    },
    (e) => app.notify(String(e), 'error'),
  )
}

/** A camera where the view is now, with the lens of the view in use: a camera's looked through, else the free view's. */
export async function addCamera() {
  const { focalLength, dof, fStop, focusMode, focusDistance, blades, bladeRotation } = app.lens
  try {
    await native.cmd('prop.add', { kind: 'camera', camera: { focalLength, dof, fStop, focusMode, focusDistance, blades, bladeRotation } })
  } catch (e) {
    fail(e)
  }
}

/** A light above the orbit target, aimed at it. */
export async function addLight(type: LightType) {
  try {
    await native.cmd('prop.add', { kind: 'light', type })
  } catch (e) {
    fail(e)
  }
}

/** An empty group where the view looks, to put props under. */
export async function addGroup() {
  try {
    await native.cmd('prop.add', { kind: 'group' })
  } catch (e) {
    fail(e)
  }
}

/** Duplicates the selected prop; a figure loads again, so a second press waits for the first (`app.duplicating`). */
export async function duplicateSelected() {
  const id = native.selectedProp
  if (!id || app.duplicating) return
  app.duplicating = true
  try {
    const answer = await native.cmd<{ job?: unknown }>('prop.duplicate', { prop: id })
    if (answer?.job !== undefined) await native.waitJob(answer.job)
  } catch (e) {
    fail(e)
  } finally {
    app.duplicating = false
  }
}

/** What Remove asks before a DAZ object goes, since Ctrl+Z loads it again; null for what comes back at once. */
export function removeQuestion(p: Pick<PropInfo, 'name' | 'kind' | 'body'>): string | null {
  if (isBody(p)) return `Remove ${p.name} from the scene? Ctrl+Z brings it back, loading it again with its morphs, pose and clothing.`
  if (isDaz(p.kind)) return `Remove ${p.name} from the scene? Ctrl+Z brings it back by loading it again.`
  return null
}

/**
 * Removes the selected prop. A DAZ object is asked about first: Ctrl+Z brings it back, but by loading
 * it again (a character with its dials, pose and wardrobe), which takes a while. What rides on it stays
 * where it is in the world.
 */
export async function removeSelected() {
  const id = native.selectedProp
  const prop = native.prop(id)
  if (!id || !prop) return
  const question = removeQuestion(prop)
  if (question && !(await ask(question, { title: 'Remove', kind: 'warning', okLabel: 'Remove' }))) return
  await native.cmd('prop.remove', { prop: id }).catch(fail)
}

/** Brings the selection down (or up out of what it is sunk in) to rest on what is under it, else on the ground. */
export async function dropSelected() {
  const id = native.selectedProp
  if (!id) return
  try {
    const answer = await native.cmd<{ job?: unknown }>('prop.drop', { prop: id })
    if (answer?.job !== undefined) await native.waitJob(answer.job)
  } catch (e) {
    fail(e)
  }
}

/** Turns a light, a camera or anything so it looks at a prop's middle. */
export async function aimAt(prop: string, at: string) {
  await native.cmd('prop.aim', { prop, at }).catch(fail)
}

/** Isolate: shows only the selection (with what it carries); again, everything. */
export async function toggleIsolate() {
  if (native.solo.length) return void native.cmd('view.set', { solo: null }, { touch: false }).catch(fail)
  const id = native.selectedProp
  if (!id) return app.notify('Select what to isolate first: Isolate shows only the selection.', 'info')
  await native.cmd('view.set', { solo: [id] }, { touch: false }).catch(fail)
}

/** Looks through a camera prop, or (null) goes back to the free view. */
export async function lookThrough(camera: string | null) {
  await native.cmd('view.use', { camera }).catch(fail)
}

/** The cameras in turn, then the free view again. */
export async function nextCamera() {
  const cameras = native.props.filter((p) => p.kind === 'camera').map((p) => p.id)
  if (!cameras.length) return app.notify('There are no cameras in the scene: add one with Add ▸ Camera from view.', 'info')
  const at = native.viewCamera ? cameras.indexOf(native.viewCamera) : -1
  await lookThrough(at + 1 < cameras.length ? cameras[at + 1] : null)
}

/** What the gizmo on a selected prop does. */
export function setTransformMode(mode: TransformMode) {
  app.transformMode = mode
  void native.cmd('view.set', { transform: mode }, { touch: false }).catch(() => {})
}
