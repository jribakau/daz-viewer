// DAZ .duf files that aren't models: render-settings presets (an Iray environment HDR), camera,
// light, pose and material presets. The loader recognises them up front so the app can apply
// what it supports (the environment) and name the rest, instead of failing with "no geometry".

import type { Json } from './parse'

export interface EnvironmentPreset {
  /** Library path of the HDR, e.g. "/Runtime/Textures/DimensionTheory/IrayHDRs/DTHDR-OutdoorA.hdr". */
  image: string
  intensity?: number
  /** Dome rotation in degrees. */
  rotation?: number
  /** Whether the HDR is drawn as the background ("Draw Dome"). */
  drawDome?: boolean
}

export interface PresetInfo {
  /** Human name of the preset kind, e.g. "pose preset". */
  kind: string
  environment: EnvironmentPreset | null
}

/** Thrown by the DSON loader for a preset file, so the caller can apply or explain it. */
export class PresetFileError extends Error {
  constructor(
    readonly file: string,
    readonly preset: PresetInfo,
    /** The preset document, for presets the app applies itself (poses). */
    readonly doc?: Json,
  ) {
    super(`${file.split('/').pop()} is a ${preset.kind}, not a model`)
  }
}

const KINDS: Record<string, string> = {
  preset_pose: 'pose preset',
  preset_hierarchical_pose: 'pose preset',
  preset_material: 'material preset',
  preset_hierarchical_material: 'material preset',
  preset_shader: 'shader preset',
  preset_shape: 'shape preset',
  preset_render_settings: 'render settings preset',
  preset_camera: 'camera preset',
  preset_light: 'light preset',
  preset_puppeteer: 'puppeteer preset',
  preset_dform: 'd-former preset',
  preset_layered_image: 'layered image preset',
  preset_properties: 'property preset',
  preset_simulation_settings: 'simulation settings preset',
  preset_deformer: 'deformer preset',
}

/** Null when the file builds geometry; otherwise what kind of preset it is and any environment it sets. */
export function describePreset(doc: Json): PresetInfo | null {
  const nodes = (doc?.scene?.nodes ?? []) as Json[]
  const type = String(doc?.asset_info?.type ?? '')
  // hierarchical presets list the nodes they apply to, geometry included: the type decides
  const hasGeometry = nodes.some((n) => (n.geometries ?? []).length > 0) || (!nodes.length && (doc?.geometry_library ?? []).length > 0)
  if (hasGeometry && !KINDS[type]) return null
  const environment = environmentFromDoc(doc)
  let kind = KINDS[type]
  if (!kind) {
    const nodeTypes = new Set(nodes.map((n) => nodeType(n)))
    if (environment) kind = 'lighting preset'
    else if (nodes.length && [...nodeTypes].every((t) => t === 'camera' || t === 'group')) kind = 'camera preset'
    else if (nodes.length && [...nodeTypes].every((t) => t === 'light' || t === 'group')) kind = 'light preset'
    else kind = 'preset with no geometry'
  }
  return { kind, environment }
}

function nodeType(n: Json): string {
  const extra = ((n.extra ?? []) as Json[]).map((e) => String(e?.type ?? ''))
  if (extra.some((t) => t.includes('group_node'))) return 'group'
  if (extra.some((t) => t.includes('/light'))) return 'light'
  if (/camera/i.test(String(n.url ?? n.id ?? ''))) return 'camera'
  return String(n.type ?? 'node')
}

/** The Iray environment a preset sets, from its render settings' "Environment Map" channel. */
export function environmentFromDoc(doc: Json): EnvironmentPreset | null {
  const channels = new Map<string, Json>()
  const walk = (el: Json) => {
    for (const c of (el?.channels ?? []) as Json[]) if (c?.channel?.id) channels.set(String(c.channel.id).toLowerCase(), c.channel)
    for (const child of (el?.children ?? []) as Json[]) walk(child)
  }
  for (const ex of (doc?.scene?.extra ?? []) as Json[]) {
    if (ex?.type !== 'studio_render_settings') continue
    for (const el of (ex.render_options?.render_elements ?? []) as Json[]) walk(el)
  }
  const map = channels.get('environment map')
  if (typeof map?.image_file !== 'string' || !map.image_file) return null
  const num = (id: string) => {
    const c = channels.get(id)
    const v = c?.current_value ?? c?.value
    return typeof v === 'number' ? v : undefined
  }
  const drawDome = channels.get('draw dome')
  return {
    image: map.image_file,
    intensity: num('environment intensity'),
    rotation: num('dome rotation'),
    drawDome: typeof drawDome?.current_value === 'boolean' ? drawDome.current_value : undefined,
  }
}
