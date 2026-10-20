// Light-emitting surfaces from Iray Uber materials, and the camera exposure a DAZ scene sets.
//
// Iray emitters are meshes with a luminance in physical units: an office downlight's LED is
// 3,000,000 cd/m², a lit wall panel 1500. What that looks like depends on the scene's camera
// exposure (the Tonemapper Options node: exposure value and film ISO), so brightness is converted
// with it: a reflected-light meter puts mid-grey at L = 12.5 · 2^EV / ISO cd/m², and that is
// mapped to the 0.18 a mid-grey surface has in our renderers.
//
// Only the path tracers render emitters physically, and light the scene from them; the real-time
// view stays a plain, cheap glow (emissive intensity 1). The physical brightness waits in
// `userData.physicalEmission` for the web path tracer (withPhysicalEmission) and the RTX export.

import * as THREE from 'three/webgpu'
import type { Json } from './parse'

/** What a DAZ scene sets for exposure and environment, from its Tonemapper and Environment nodes. */
export interface SceneLighting {
  exposureValue: number
  iso: number
  /** Iray Environment Mode: 0 Dome and Scene, 1 Dome Only, 2 Sun-Sky Only, 3 Scene Only. */
  environmentMode: number | null
}

/** DAZ Studio's defaults, used for files without a Tonemapper node. */
const DEFAULT_LIGHTING: SceneLighting = { exposureValue: 13, iso: 100, environmentMode: null }

/** Emission settings `buildMaterial` stores on a material, resolved by `applyEmission`. */
export interface Emission {
  /** cd/m², or for `perArea` units the total flux in lumens. */
  amount: number
  /** The amount is a flux (lm or W) spread over the emitting area. */
  perArea: boolean
  twoSided: boolean
}

// Luminance Units: cd/m², kcd/m², cd/ft², cd/cm², lm, W
const UNIT_SCALE = [1, 1000, 10.7639, 10000, 1, 683]

/** The Iray Uber emission channels of a surface; null when it doesn't emit (or isn't Iray). */
export function readEmission(luminance: { value: unknown } | null, units: { value: unknown } | null, twoSided: { value: unknown } | null): Emission | null {
  if (!luminance || typeof luminance.value !== 'number' || luminance.value <= 0) return null
  const unit = typeof units?.value === 'number' ? units.value : 0
  return { amount: luminance.value * (UNIT_SCALE[unit] ?? 1), perArea: unit >= 4, twoSided: twoSided?.value === true }
}

/**
 * Linear RGB tint of a blackbody at `kelvin`, relative to Iray's neutral 6500 K and at unit
 * luminance, so it changes the colour of an emitter but not its brightness. Planckian locus
 * from Kim et al. (2002), valid from 1667 K to 25000 K.
 */
export function temperatureTint(kelvin: number): THREE.Color {
  const rgb = (t: number) => {
    t = THREE.MathUtils.clamp(t, 1667, 25000)
    const x =
      t <= 4000
        ? -0.2661239e9 / t ** 3 - 0.2343589e6 / t ** 2 + 0.8776956e3 / t + 0.17991
        : -3.0258469e9 / t ** 3 + 2.1070379e6 / t ** 2 + 0.2226347e3 / t + 0.24039
    const y =
      t <= 2222
        ? -1.1063814 * x ** 3 - 1.3481102 * x ** 2 + 2.18555832 * x - 0.20219683
        : t <= 4000
          ? -0.9549476 * x ** 3 - 1.37418593 * x ** 2 + 2.09137015 * x - 0.16748867
          : 3.081758 * x ** 3 - 5.8733867 * x ** 2 + 3.75112997 * x - 0.37001483
    const X = x / y
    const Z = (1 - x - y) / y
    return [3.2404542 * X - 1.5371385 - 0.4985314 * Z, -0.969266 * X + 1.8760108 + 0.041556 * Z, 0.0556434 * X - 0.2040259 + 1.0572252 * Z]
  }
  const c = rgb(kelvin)
  const w = rgb(6500)
  const out = new THREE.Color(Math.max(0, c[0] / w[0]), Math.max(0, c[1] / w[1]), Math.max(0, c[2] / w[2]))
  const lum = 0.2126 * out.r + 0.7152 * out.g + 0.0722 * out.b
  return lum > 0 ? out.multiplyScalar(1 / lum) : new THREE.Color(1, 1, 1)
}

// ------------------------------------------------------------------ scene settings

/** Channel values of a node definition, current values over defaults. */
function nodeChannels(node: Json | undefined, into: Map<string, unknown>) {
  for (const e of (node?.extra ?? []) as Json[]) {
    for (const c of (e.channels ?? []) as Json[]) {
      const ch = c.channel ?? c
      if (typeof ch?.id === 'string') into.set(ch.id, ch.current_value ?? ch.value)
    }
  }
}

/** The exposure and environment a scene file sets; null when it has neither node. */
export function sceneLighting(doc: Json): SceneLighting | null {
  const lib = (doc.node_library ?? []) as Json[]
  const sceneNodes = (doc.scene?.nodes ?? []) as Json[]
  const settings = (type: string) => {
    const def = lib.find((n) => ((n.extra ?? []) as Json[]).some((e) => e.type === type))
    if (!def) return null
    const ch = new Map<string, unknown>()
    nodeChannels(def, ch)
    // the scene's instance of the node may change some of them
    const inst = sceneNodes.find((n) => typeof n.url === 'string' && decodeURIComponent(n.url.split('#').pop() ?? '') === def.id)
    nodeChannels(inst, ch)
    return ch
  }
  const tone = settings('studio/node/tone_mapper')
  const env = settings('studio/node/environment')
  if (!tone && !env) return null
  const num = (v: unknown, d: number) => (typeof v === 'number' && Number.isFinite(v) ? v : d)
  return {
    exposureValue: num(tone?.get('Exposure Value'), DEFAULT_LIGHTING.exposureValue),
    iso: num(tone?.get('Film ISO'), DEFAULT_LIGHTING.iso),
    environmentMode: env ? num(env.get('Environment Mode'), 0) : null,
  }
}

// ------------------------------------------------------------------ emitters

/** Area of a geometry group, in the geometry's units. */
function groupArea(g: THREE.BufferGeometry, start: number, count: number): number {
  const pos = g.attributes.position as THREE.BufferAttribute
  const index = g.index
  const end = Math.min(index ? index.count : pos.count, start + count)
  const a = new THREE.Vector3(), b = new THREE.Vector3(), c = new THREE.Vector3()
  let area = 0
  for (let i = start; i + 2 < end; i += 3) {
    a.fromBufferAttribute(pos, index ? index.getX(i) : i)
    b.fromBufferAttribute(pos, index ? index.getX(i + 1) : i + 1)
    c.fromBufferAttribute(pos, index ? index.getX(i + 2) : i + 2)
    area += b.sub(a).cross(c.sub(a)).length() / 2
  }
  return area
}

/**
 * Works out every emitter's physical brightness from its luminance and the scene's exposure, for
 * the path tracers (`userData.physicalEmission`). `unitScale` converts world units to metres for
 * models not yet scaled (worn items, which take their figure's scale).
 */
export function applyEmission(root: THREE.Object3D, lighting: SceneLighting | null, unitScale = 1) {
  const { exposureValue, iso } = lighting ?? DEFAULT_LIGHTING
  const k = (0.18 * iso) / (12.5 * 2 ** exposureValue)
  // materials rebuilt later (presets) resolve their brightness with the same exposure
  root.userData.exposureScale = k
  root.updateMatrixWorld(true)
  const done = new Set<THREE.Material>()
  root.traverse((o) => {
    const mesh = o as THREE.Mesh
    if (!mesh.isMesh || !mesh.geometry?.attributes.position) return
    const mats = Array.isArray(mesh.material) ? mesh.material : [mesh.material]
    const groups = mesh.geometry.groups.length ? mesh.geometry.groups : [{ start: 0, count: Infinity, materialIndex: 0 }]
    for (const grp of groups) {
      const m = mats[grp.materialIndex ?? 0]
      const e = m?.userData.emission as Emission | undefined
      if (!m || !e || done.has(m)) continue
      done.add(m)
      let luminance = e.amount
      if (e.perArea) {
        // a flux spreads over the surface: L = Φ / (π A), twice the area for two-sided emitters
        const scale = mesh.matrixWorld.getMaxScaleOnAxis() * unitScale
        const areaM2 = groupArea(mesh.geometry, grp.start, grp.count) * scale * scale
        luminance = areaM2 > 0 ? e.amount / (Math.PI * areaM2 * (e.twoSided ? 2 : 1)) : 0
      }
      m.userData.physicalEmission = luminance * k
    }
  })
}

/**
 * Brightness for a material rebuilt after loading (a material preset), with the exposure the
 * model was loaded with. A flux (lm, W) needs the emitting area, which a rebuilt material doesn't
 * know, so it keeps the brightness of the material it replaces.
 */
export function resolveEmission(m: THREE.Material, replaced: THREE.Material, root: THREE.Object3D) {
  const e = m.userData.emission as Emission | undefined
  if (!e) return
  m.userData.physicalEmission = e.perArea
    ? ((replaced.userData.physicalEmission as number | undefined) ?? 1)
    : e.amount * ((root.userData.exposureScale as number | undefined) ?? (0.18 * DEFAULT_LIGHTING.iso) / (12.5 * 2 ** DEFAULT_LIGHTING.exposureValue))
}

/** The brightness a path tracer gives a material: physical for Iray emitters, as is otherwise. */
export const physicalEmission = (m: THREE.Material) => (m.userData.physicalEmission as number | undefined) ?? (m as THREE.MeshStandardMaterial).emissiveIntensity

/**
 * Runs `fn` with every emitter under `root` at its physical brightness, then puts the real-time
 * glow back. The path tracer reads materials while it builds or updates, synchronously.
 */
export function withPhysicalEmission<T>(root: THREE.Object3D, fn: () => T): T {
  const saved = new Map<THREE.MeshStandardMaterial, number>()
  root.traverse((o) => {
    const mesh = o as THREE.Mesh
    if (!mesh.isMesh) return
    for (const m of (Array.isArray(mesh.material) ? mesh.material : [mesh.material]) as THREE.MeshStandardMaterial[]) {
      if (m?.userData.physicalEmission === undefined || saved.has(m)) continue
      saved.set(m, m.emissiveIntensity)
      m.emissiveIntensity = m.userData.physicalEmission
    }
  })
  try {
    return fn()
  } finally {
    for (const [m, v] of saved) m.emissiveIntensity = v
  }
}
