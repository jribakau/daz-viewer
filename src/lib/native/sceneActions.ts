// What the Scene tab, the viewport's overlay and the keyboard do to the scene's props: add a camera
// or a light, duplicate or remove the selected prop, look through a camera, and choose what the
// gizmo does.

import { app } from '../state/app.svelte'
import { native } from '../state/native.svelte'
import type { LightType } from './props'

export type TransformMode = 'move' | 'rotate' | 'scale'

const fail = (e: unknown) => app.notify(String((e as Error).message ?? e), 'error')

/** A camera where the view is now, with the free view's lens. */
export async function addCamera() {
  try {
    await native.cmd('prop.add', { kind: 'camera', camera: app.settings.camera })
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

export async function duplicateSelected() {
  const id = native.selectedProp
  if (!id) return
  try {
    const answer = await native.cmd<{ job?: unknown }>('prop.duplicate', { prop: id })
    if (answer?.job !== undefined) await native.waitJob(answer.job)
  } catch (e) {
    fail(e)
  }
}

export async function removeSelected() {
  const id = native.selectedProp
  if (!id) return
  await native.cmd('prop.remove', { prop: id }).catch(fail)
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
