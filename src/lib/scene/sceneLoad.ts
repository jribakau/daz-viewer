// Puts a scene file back: opens the model and what it wears, then sets dials, pose, node edits,
// material edits, lighting, render options, camera and render mode, in the order the figure's
// own machinery needs (items before dials, dials before pose, since body shapes move joints).

import * as THREE from 'three/webgpu'
import { app } from '../state/app.svelte'
import { edits } from '../state/edits'
import { rememberInitial } from '../state/transforms'
import { rtx } from '../rtx/rtx.svelte'
import { loadPath, loadLibraryItem, loadHdri, useBuiltinEnvironment, wearByRel } from '../actions'
import { applyEdits, editsFromJson } from '../materials/edits'
import { isSkin, writeSkin } from '../materials/skin'
import { findNode, type SceneFile } from './sceneFile'

/** Materials under `root` by the keys `serializeScene` gives them. */
function materialsByKey(root: THREE.Object3D): Map<string, THREE.Material> {
  const byKey = new Map<string, THREE.Material>()
  const counts = new Map<string, number>()
  const seen = new Set<THREE.Material>()
  root.traverse((o) => {
    const mesh = o as THREE.Mesh
    if (!mesh.isMesh) return
    for (const m of Array.isArray(mesh.material) ? mesh.material : [mesh.material]) {
      if (seen.has(m)) continue
      seen.add(m)
      const n = counts.get(m.name) ?? 0
      counts.set(m.name, n + 1)
      byKey.set(n > 0 ? `${m.name}#${n}` : m.name, m)
    }
  })
  return byKey
}

/**
 * Applies a parsed scene file. Problems that leave the scene usable (a missing HDRI, an item or
 * dial that isn't there any more) are reported as notices; a model that can't be opened throws.
 */
export async function applyScene(scene: SceneFile) {
  const viewer = app.viewer
  if (!viewer) throw new Error('the viewer is not ready')
  // the RTX view re-exports on every model change; it comes back at the end if the scene used it
  if (rtx.running) await rtx.stop()

  // load-time options first: subdivision applies when the model loads
  app.updateSettings({ subdivision: scene.subdivision ?? app.settings.subdivision, rtxSkinMode: scene.render?.rtxSkinMode ?? app.settings.rtxSkinMode })

  const m = scene.model
  if (m.path) await loadPath(m.path, { replace: true, libraryRoot: m.libraryRoot })
  else await loadLibraryItem(m.rel, { replace: true })
  const model = app.model
  const opened = model?.source && (m.path ? model.source.path?.toLowerCase() === m.path.toLowerCase() : model.source.rel.toLowerCase() === m.rel.toLowerCase())
  if (!model || !opened) throw new Error(`could not open ${m.name || m.rel}`)

  // another model was opened meanwhile (a library pick, a drop): this scene isn't wanted any more,
  // and its items, dials and edits would land on the wrong figure
  const superseded = () => app.model !== model

  const problems: string[] = []
  for (const w of scene.worn) {
    if (superseded()) return
    try {
      await wearByRel(w.rel, w.visible, model)
    } catch (e) {
      problems.push(`${w.label || w.rel}: ${(e as Error).message ?? e}`)
    }
  }
  if (superseded()) return

  const dials = Object.entries(scene.morphs).filter(([name]) => model.morphs.channel(name))
  if (dials.length) model.morphs.setMany(dials)
  const missing = Object.keys(scene.morphs).length - dials.length
  if (missing) problems.push(`${missing} morph dial${missing === 1 ? '' : 's'} not found`)

  if (scene.pose.length) {
    if (model.rig) model.rig.setMany(scene.pose)
    else problems.push('the pose was skipped: this model has no pose rig')
  }

  const touched: THREE.Object3D[] = []
  const shown: THREE.Object3D[] = []
  for (const [key, node] of Object.entries(scene.nodes)) {
    const o = findNode(model.root, key)
    if (!o) {
      problems.push(`node ${decodeURIComponent(key.split('/').pop() ?? key)} not found`)
      continue
    }
    rememberInitial(o)
    if (node.p) o.position.fromArray(node.p)
    if (node.q) o.quaternion.fromArray(node.q)
    if (node.s) o.scale.fromArray(node.s)
    if (node.p || node.q || node.s) {
      o.updateMatrixWorld(true)
      touched.push(o)
    }
    if (node.visible !== undefined && o.visible !== node.visible) {
      o.visible = node.visible
      shown.push(o)
    }
  }
  if (touched.length || shown.length) {
    viewer.invalidateGeometry()
    if (touched.length) edits.emit({ type: 'transform', objects: touched })
    if (shown.length) edits.emit({ type: 'visibility', objects: shown })
  }

  const materials = materialsByKey(model.root)
  const changed: THREE.Material[] = []
  for (const [key, entry] of Object.entries(scene.materials)) {
    const mat = materials.get(key)
    if (!mat) {
      problems.push(`material ${key} not found`)
      continue
    }
    if (entry.edits) applyEdits(mat as THREE.MeshPhysicalMaterial, editsFromJson(entry.edits))
    if (entry.sss && isSkin(mat)) writeSkin(mat, entry.sss)
    changed.push(mat)
  }
  if (changed.length) {
    viewer.materialsChanged()
    edits.emit({ type: 'material', materials: changed })
  }

  if (scene.lighting) {
    const { hdri, envName: _envName, ...rest } = scene.lighting
    if (hdri) {
      await loadHdri(hdri)
      if (app.settings.hdri !== hdri) problems.push(`environment ${hdri.split('/').pop()} could not be loaded; the built-in studio is used`)
    } else useBuiltinEnvironment()
    app.setLighting(rest)
  }
  if (scene.raster) app.setRaster(scene.raster)

  const c = scene.camera
  if (c) {
    app.setCamera({ focalLength: c.focalLength, dof: c.dof, fStop: c.fStop, focusMode: c.focusMode, focusDistance: c.focusDistance, apertureBlades: c.apertureBlades })
    viewer.animateTo(new THREE.Vector3(...c.position), new THREE.Vector3(...c.target), 0)
  }

  const a = scene.animation
  const animator = viewer.animator
  if (a?.clip && animator.hasClips) {
    const index = animator.state.clips.findIndex((clip) => clip.name === a.clip)
    if (index >= 0) {
      animator.setLoop(a.loop)
      animator.setSpeed(a.speed)
      animator.select(index, false)
      animator.seek(a.time)
    } else problems.push(`animation ${a.clip} not found`)
  }

  const mode = scene.render?.mode ?? 'raster'
  app.setMode(mode === 'rtx' ? 'raster' : mode)
  app.bump()
  if (mode === 'rtx') await rtx.start()

  for (const p of problems.slice(0, 5)) app.notify(p, 'warn', 9000)
  if (problems.length > 5) app.notify(`${problems.length - 5} more problems in the console`, 'warn', 9000)
  problems.forEach((p) => console.warn('[scene]', p))
}
