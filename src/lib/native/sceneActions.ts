// What the Scene tab, the viewport's overlay, the menus and the keyboard do to the scene: start an
// empty one, add a camera or a light, duplicate or remove the selected prop, look through a camera,
// choose what the gizmo does.

import { ask } from '@tauri-apps/plugin-dialog'
import { app } from '../state/app.svelte'
import { native } from '../state/native.svelte'
import { isBody, isDaz, ridesOn, type LightType, type PropInfo } from './props'
import { oneStep, type Command } from './oneStep'
import { nudgedPart, offCameraNodes, partOf, type Part } from './part'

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
  const { focalLength, dof, fStop, focusMode, focusDistance, blades, bladeRotation, flash } = app.lens
  try {
    await native.cmd('prop.add', { kind: 'camera', camera: { focalLength, dof, fStop, focusMode, focusDistance, blades, bladeRotation, flash } })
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

/** Duplicates what is selected; a figure loads again, so a second press waits for the first (`app.duplicating`). */
export async function duplicateSelected() {
  const ids = native.selectedProps
  if (!ids.length || app.duplicating) return
  app.duplicating = true
  try {
    for (const id of ids) {
      const answer = await native.cmd<{ job?: unknown }>('prop.duplicate', { prop: id })
      if (answer?.job !== undefined) await native.waitJob(answer.job)
    }
  } catch (e) {
    fail(e)
  } finally {
    app.duplicating = false
  }
}

const send = (cmd: string, args: Record<string, unknown>) => native.cmd(cmd, args)
const names = (ids: string[]) => (ids.length === 1 ? (native.prop(ids[0])?.name ?? 'the prop') : `${ids.length} props`)

/** Selects every prop in the scene. */
export async function selectAll() {
  const ids = native.props.map((p) => p.id)
  if (ids.length) await native.cmd('select', { props: ids }, { touch: false }).catch(fail)
}

/** The part of a set that is selected by itself (a lamp clicked in the viewport), or null (part.ts). */
export const selectedPart = (): Part | null => partOf(native.topics.get('selection'), native.selectedProps.length)

/** Hides a part of a prop, or shows it again as its file has it; `say` tells how to get it back. One step. */
export async function setPartHidden(part: Part, hidden: boolean, say = false) {
  await native.cmd('node.set', { prop: part.prop, node: part.node, visible: hidden ? false : null }).then(() => {
    if (say && hidden) app.notify(`${part.name} is hidden. H, Ctrl+Z or its eye in the Nodes list shows it again.`, 'info')
  }, fail)
}

/** Delete on the selection: a part of a set is hidden (the set stays), anything else is removed. */
export async function removeSelection() {
  const part = selectedPart()
  await (part ? setPartHidden(part, true, true) : removeSelected())
}

/** H on the selection: a part of a set, or the props selected. */
export async function toggleSelectionHidden() {
  const part = selectedPart()
  await (part ? setPartHidden(part, part.visible) : toggleHidden())
}

/** Shows or hides what is selected: all shown, all hidden; mixed, all hidden. One step. */
export async function toggleHidden(ids = native.selectedProps) {
  const ps = ids.map((id) => native.prop(id)).filter((p): p is PropInfo => !!p)
  if (!ps.length) return
  const visible = !ps.every((p) => p.visible)
  await oneStep(send, `${visible ? 'Show' : 'Hide'} ${names(ids)}`, ps.map((p): Command => ['prop.set', { prop: p.id, visible }]), fail)
}

/**
 * Shift+H on the selection: hidden from the camera alone, or shown to it again. The camera and a click
 * look through it, while it still shades, bounces light and shows in mirrors: a wall between the camera
 * and a room. A part of a set, or the props selected (all on camera: all off; mixed: all off). One step.
 */
export async function toggleSelectionOffCamera() {
  const part = selectedPart()
  if (part) {
    await native.cmd('node.set', { prop: part.prop, node: part.node, offCamera: !part.offCamera }).then(() => {
      if (!part.offCamera) app.notify(`${part.name} is hidden from the camera and still lights the scene. Shift+H, Ctrl+Z or its camera in the Nodes list shows it again.`, 'info')
    }, fail)
    return
  }
  const ps = native.selectedProps.map((id) => native.prop(id)).filter((p): p is PropInfo => !!p)
  if (!ps.length) return
  const offCamera = !ps.every((p) => p.offCamera)
  const what = names(ps.map((p) => p.id))
  await oneStep(send, offCamera ? `Hide ${what} from the camera` : `Show ${what} to the camera`, ps.map((p): Command => ['prop.set', { prop: p.id, offCamera }]), fail)
}

/** What the camera looks through: the props, and the nodes inside props, hidden from it alone. */
export function hiddenFromCamera() {
  const props = native.props.filter((p) => p.offCamera)
  return { props, nodes: offCameraNodes(native.topics, new Set(native.props.map((p) => p.id))) }
}

/** Everything hidden from the camera alone is shown to it again: what can no longer be clicked. One step. */
export async function showAllToCamera() {
  const { props, nodes } = hiddenFromCamera()
  if (!props.length && !nodes.length) return
  await oneStep(
    send,
    'Show everything to the camera',
    [...props.map((p): Command => ['prop.set', { prop: p.id, offCamera: false }]), ...nodes.map((n): Command => ['node.set', { prop: n.prop, node: n.node, offCamera: false }])],
    fail,
  )
}

/** What is selected rides on `parent` (null: on nothing), where it is in the world. One step. */
export async function rideOn(parent: string | null, ids = native.selectedProps) {
  const moving = ids.filter((id) => id !== parent)
  await oneStep(send, `Change what ${names(moving)} rides on`, moving.map((id): Command => ['prop.set', { prop: id, parent }]), fail)
}

/** A group at what is selected, with it in it. */
export async function groupSelected() {
  const ids = native.selectedProps
  if (!ids.length) return addGroup()
  await native.cmd('prop.add', { kind: 'group', props: ids }).catch(fail)
}

/** The selected group's props on what carried it, and it gone. */
export async function ungroupSelected() {
  const id = native.selectedProp
  if (!id || native.prop(id)?.kind !== 'group') return
  await native.cmd('prop.ungroup', { prop: id }).catch(fail)
}

/** What Remove asks before a DAZ object goes, since Ctrl+Z loads it again; null for what comes back at once. */
export function removeQuestion(ps: Pick<PropInfo, 'name' | 'kind' | 'body'>[]): string | null {
  if (ps.length > 1)
    return ps.some((p) => isDaz(p.kind)) ? `Remove ${ps.length} props from the scene? Ctrl+Z brings them back, loading the DAZ ones again.` : null
  const p = ps[0]
  if (!p) return null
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
  const ps = native.selectedProps.map((id) => native.prop(id)).filter((p): p is PropInfo => !!p)
  if (!ps.length) return
  const question = removeQuestion(ps)
  if (question && !(await ask(question, { title: 'Remove', kind: 'warning', okLabel: 'Remove' }))) return
  // what rides on another of them goes with it
  const ids = ps.map((p) => p.id)
  const roots = ps.filter((p) => !ids.some((other) => other !== p.id && ridesOn(native.props, p.id, other)))
  await oneStep(send, `Remove ${names(ids)}`, roots.map((p): Command => ['prop.remove', { prop: p.id }]), fail)
}

/** Brings the selection down (or up out of what it is sunk in) to rest on what is under it, else on the ground. */
export async function dropSelected() {
  const ids = native.selectedProps
  if (!ids.length) return
  try {
    const answer = await native.cmd<{ job?: unknown }>('prop.drop', { props: ids })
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
  const ids = native.selectedProps
  if (!ids.length) return app.notify('Select what to isolate first: Isolate shows only the selection.', 'info')
  await native.cmd('view.set', { solo: ids }, { touch: false }).catch(fail)
}

/**
 * The selection moved along an axis by the snap's move step (ten with Shift), as the arrow keys and
 * Page Up and Down do: one step of the history. The axes are what each rides on's, the world's at the
 * scene's root.
 */
export async function nudgeSelected(axis: 0 | 1 | 2, sign: 1 | -1, fast = false) {
  const ids = native.selectedProps
  if (!ids.length) return
  const by = app.settings.view.snapSteps.move * (fast ? 10 : 1) * sign
  // a part of a set selected by itself moves, not the set
  const part = selectedPart()
  if (part) {
    const t = nudgedPart(part, axis, by)
    if (t) await native.cmd('node.set', { prop: part.prop, node: part.node, transform: { t } }).catch(fail)
    return
  }
  const items = ids
    .map((id) => native.prop(id))
    .filter((p): p is PropInfo => !!p && !ids.some((other) => other !== p.id && ridesOn(native.props, p.id, other)))
    .map((p) => {
      // along the axis of what it rides on: the world's for anything at the scene's root
      const t = [...p.transform.t] as [number, number, number]
      t[axis] += by
      return { prop: p.id, transform: { t } }
    })
  if (!items.length) return
  await native.cmd('prop.setMany', { props: items, label: `Nudge ${names(ids)}` }).catch(fail)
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
