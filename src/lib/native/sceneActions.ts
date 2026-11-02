// What the Scene tab, the viewport's overlay, the menus and the keyboard do to the scene: start an
// empty one, add a camera or a light, duplicate or remove the selected prop, look through a camera,
// choose what the gizmo does and which renderer draws.

import { ask } from '@tauri-apps/plugin-dialog'
import { app } from '../state/app.svelte'
import { native } from '../state/native.svelte'
import type { LightType } from './props'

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

/** The renderer's view now: its rasterizer ("raster") or its path tracer ("rtx"). */
export function renderMode(): 'raster' | 'rtx' {
  return (native.topics.render as { mode?: string } | undefined)?.mode === 'rtx' ? 'rtx' : 'raster'
}

/** Draws with the rasterizer (Real-time) or the path tracer (RTX). */
export function setRenderMode(mode: 'raster' | 'rtx') {
  native.setMode(mode).catch((e) => app.notify(String(e), 'error'))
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

/**
 * Removes the selected prop. A figure is asked about first: Ctrl+Z brings it back, but by loading it
 * again with its dials, pose and wardrobe, which takes a while. What rides on it stays where it is in
 * the world.
 */
export async function removeSelected() {
  const id = native.selectedProp
  const prop = native.prop(id)
  if (!id || !prop) return
  if (prop.kind === 'figure' && !(await ask(`Remove ${prop.name} from the scene? Ctrl+Z brings it back, loading it again with its morphs, pose and clothing.`, { title: 'Remove', kind: 'warning', okLabel: 'Remove' })))
    return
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
