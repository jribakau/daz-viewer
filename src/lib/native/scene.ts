// The scene file (.fvscene) on the native path: the renderer owns the figure, so what it knows (how
// the figure was opened, what it wears, dials, pose, material edits) comes from `scene.state`, and
// the app adds what it holds itself (lighting, Render tab options, camera, render mode). The file
// keeps the shape the TypeScript viewer wrote, so its files still open.

import { app } from '../state/app.svelte'
import { native } from '../state/native.svelte'
import { SCENE_VERSION, type SceneFile } from '../scene/sceneFile'

interface HostState {
  source: { rel?: string; path?: string }
  worn: { rel: string; visible: boolean; label: string }[]
  morphs: Record<string, number>
  pose: { bone: string; kind: string; axis: string; value: number }[]
  materials: Record<string, Record<string, unknown>>
  materialPresets?: string[]
  dforce?: boolean
}

const round = (n: number, digits = 5) => +n.toFixed(digits)

/** The scene as a file records it, or null when nothing is loaded. */
export async function nativeScene(): Promise<SceneFile | null> {
  const scene = native.topics.scene as { figure?: string; name?: string } | undefined
  if (!scene?.figure) return null
  const host = await native.cmd<HostState>('scene.state')
  const cam = native.topics.camera as { position?: number[]; target?: number[]; focalLength?: number } | undefined
  const c = app.settings.camera
  const render = native.topics.render as { mode?: string } | undefined
  return {
    version: SCENE_VERSION,
    app: 'Figure Viewer',
    model: {
      path: host.source.path ?? null,
      rel: host.source.rel ?? host.source.path ?? '',
      libraryRoot: null,
      // a figure ("fig:N") or an imported glTF, GLB or OBJ ("model:N")
      format: scene.figure.startsWith('model:') ? (host.source.path?.split('.').pop()?.toLowerCase() ?? 'gltf') : 'duf',
      name: scene.name ?? '',
    },
    subdivision: app.settings.subdivision,
    worn: host.worn,
    morphs: host.morphs,
    pose: host.pose as SceneFile['pose'],
    nodes: {},
    // the renderer's edits are the panel's own values, by material name
    materials: Object.fromEntries(Object.entries(host.materials).map(([key, edits]) => [key, { edits: edits as never }])),
    materialPresets: host.materialPresets ?? [],
    ...(host.dforce !== undefined ? { dforce: host.dforce } : {}),
    lighting: { ...app.lighting, hdri: app.settings.hdri },
    raster: { ...app.raster },
    camera: {
      position: (cam?.position ?? [0, 1, 3]).map((n) => round(n)) as [number, number, number],
      target: (cam?.target ?? [0, 1, 0]).map((n) => round(n)) as [number, number, number],
      focalLength: cam?.focalLength ?? c.focalLength,
      dof: c.dof,
      fStop: c.fStop,
      focusMode: c.focusMode,
      focusDistance: c.focusDistance,
    },
    render: { mode: render?.mode === 'rtx' ? 'rtx' : 'raster', rtxSkinMode: app.settings.rtxSkinMode },
    animation: { clip: null, time: 0, speed: 1, loop: true },
  } as SceneFile
}

/** Opens the figure a scene file names and puts everything it recorded back. */
export async function applyNativeScene(scene: SceneFile, load: (args: { path: string } | { rel: string }) => Promise<unknown>) {
  app.updateSettings({ subdivision: scene.subdivision ?? app.settings.subdivision })
  await native.applySettings()
  const m = scene.model
  const opened = (await load(m.path ? { path: m.path } : { rel: m.rel })) as { job?: unknown } | undefined
  if (opened?.job !== undefined) await native.waitJob(opened.job)

  const restore = await native.cmd<{ job?: unknown }>('scene.restore', {
    worn: scene.worn,
    morphs: scene.morphs,
    pose: scene.pose,
    materialPresets: scene.materialPresets ?? [],
    materials: Object.fromEntries(Object.entries(scene.materials).filter(([, v]) => v.edits).map(([k, v]) => [k, v.edits])),
    ...(scene.dforce !== undefined ? { dforce: scene.dforce } : {}),
  })
  if (restore?.job !== undefined) await native.waitJob(restore.job)

  if (scene.lighting) {
    const { hdri, envName: _envName, ...rest } = scene.lighting
    app.updateSettings({ hdri: hdri ?? null })
    app.setLighting(rest)
  }
  if (scene.raster) {
    // files from the TypeScript viewer carry its own options too (ao, taa, floor); the renderer takes these
    const { shadows, ground, shadowSize, contactHardening, toneMap, exposure } = scene.raster
    app.setRaster(Object.fromEntries(Object.entries({ shadows, ground, shadowSize, contactHardening, toneMap, exposure }).filter(([, v]) => v !== undefined)))
  }
  const c = scene.camera
  if (c) {
    app.setCamera({ focalLength: c.focalLength, dof: c.dof, fStop: c.fStop, focusMode: c.focusMode, focusDistance: c.focusDistance })
    await native.cmd('camera.goto', { position: c.position, target: c.target, focalLength: c.focalLength })
  }
  await native.setMode(scene.render?.mode === 'rtx' ? 'rtx' : 'raster')
}
