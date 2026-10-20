// DSON materials to three.js. DAZ figures use the Iray Uber shader; its parameters live in
// `extra[{ type: "studio/material/uber_iray", channels: [...] }]`, while older shaders use the
// top-level DSON channels (diffuse, bump, transparency...). Channels are matched by id and label,
// case- and space-insensitively, because both spellings appear in the wild.

import * as THREE from 'three/webgpu'
import { parseRef, type Json } from './parse'
import { createSkinMaterial } from '../../materials/skin'
import { classifySurface, DAZ_BUMP_SCALE } from '../../materials/daz'
import { readEmission, temperatureTint } from './emission'

export interface Channel {
  value: unknown
  image: string | null
}

// memoised: the same few hundred channel names come up for every material of a scene
const normed = new Map<string, string>()
const norm = (s: string) => {
  let n = normed.get(s)
  if (n === undefined) normed.set(s, (n = s.toLowerCase().replace(/[^a-z0-9]/g, '')))
  return n
}

/** Every name a channel entry was stored under, so an override finds them without scanning the map. */
const storedAs = new WeakMap<Channel, string[]>()

/** Collects channels from a DSON material definition into a normalised map. Later calls override. */
export function collectChannels(def: Json, into: Map<string, Channel>, images: Map<string, string>, file: string) {
  if (!def) return
  const put = (c: Json) => {
    if (!c) return
    const ch = c.channel ?? c
    const own = [ch.id, ch.label, ch.name].filter(Boolean).map(norm)
    if (!own.length) return
    const prev = own.map((k) => into.get(k)).find(Boolean)
    // an override also replaces the names the earlier channel was stored under: the figure's Iray
    // "diffuse"/"Base Color" channel is overridden by a character's "diffuse"/"Diffuse Color"
    const keys = prev ? [...new Set([...own, ...(storedAs.get(prev) ?? []).filter((k) => into.get(k) === prev)])] : own
    const value = ch.current_value ?? ch.value ?? prev?.value
    let image: string | null = prev?.image ?? null
    if ('image_file' in ch || 'image' in ch) {
      image = null
      if (typeof ch.image_file === 'string' && ch.image_file) image = ch.image_file
      else if (typeof ch.image === 'string' && ch.image) {
        const ref = parseRef(ch.image, file)
        image = (ref && images.get(ref.id)) ?? null
      }
    }
    // one shared object per channel, so a later override can find every name it is stored under
    const entry = { value, image }
    for (const k of keys) into.set(k, entry)
    storedAs.set(entry, keys)
  }
  for (const [k, v] of Object.entries(def)) {
    if (v && typeof v === 'object' && 'channel' in (v as object)) put(v)
    else if (k === 'extra' && Array.isArray(v)) {
      for (const ex of v) for (const c of (ex?.channels ?? []) as Json[]) put(c)
    }
  }
}

/**
 * Identifies the material `buildMaterial` would make from a surface name and its channels, so
 * surfaces that resolve to the same values share one material. Scene files repeat each prop's
 * full material for every copy placed: the Office Lady scene has 2664 of them, 180 distinct.
 */
export function materialKey(name: string, ch: Map<string, Channel>): string {
  const parts = [name]
  for (const [k, c] of ch) parts.push(`${k}=${JSON.stringify(c.value) ?? ''}|${c.image ?? ''}`)
  return parts.join('\n')
}

/** image_library entries map an id to one or more image files; take the first. */
export function collectImages(doc: Json, into: Map<string, string>) {
  for (const img of (doc?.image_library ?? []) as Json[]) {
    const url = img?.map?.[0]?.url
    if (img?.id && typeof url === 'string') into.set(img.id, url)
  }
}

function find(ch: Map<string, Channel>, ...names: string[]): Channel | null {
  for (const n of names) {
    const c = ch.get(norm(n))
    if (c) return c
  }
  return null
}

const num = (c: Channel | null, d: number) => (c && typeof c.value === 'number' ? c.value : d)
// DSON colour channels hold sRGB values, as shown in the DAZ Studio colour pickers
const color = (c: Channel | null): THREE.Color | null =>
  c && Array.isArray(c.value) && c.value.length >= 3 ? new THREE.Color().setRGB(c.value[0], c.value[1], c.value[2], THREE.SRGBColorSpace) : null

export type TextureGetter = (path: string, srgb: boolean) => THREE.Texture | null

/** Builds a material for one surface from its merged channels. */
export function buildMaterial(name: string, ch: Map<string, Channel>, tex: TextureGetter): THREE.Material {
  const m = new THREE.MeshPhysicalMaterial({ name })
  const kind = classifySurface(name)

  const base = find(ch, 'Base Color', 'diffuse', 'Diffuse Color')
  m.color.copy(color(base) ?? new THREE.Color(1, 1, 1))
  if (base?.image) m.map = tex(base.image, true)

  const cut = find(ch, 'Cutout Opacity', 'transparency', 'opacity')
  m.opacity = num(cut, 1)
  if (cut?.image) m.alphaMap = tex(cut.image, false)

  const normal = find(ch, 'Normal Map', 'normal')
  if (normal?.image) {
    m.normalMap = tex(normal.image, false)
    const s = num(normal, 1)
    m.normalScale.set(s, s)
  }
  const bump = find(ch, 'Bump Strength', 'bump')
  if (bump?.image) {
    m.bumpMap = tex(bump.image, false)
    // DAZ bump strength is 0..1+ with a ±mm range; three's bumpScale is in texture-height units
    m.bumpScale = num(bump, 1) * DAZ_BUMP_SCALE
  }

  const glossRough = find(ch, 'Glossy Roughness', 'Specular Lobe 1 Roughness', 'roughness')
  const glossiness = find(ch, 'Glossiness', 'glossiness')
  m.roughness = glossRough ? num(glossRough, 0.5) : glossiness ? 1 - num(glossiness, 0.5) : 0.6
  if (glossRough?.image) m.roughnessMap = tex(glossRough.image, false)
  // Specular at normal incidence. Iray's reflectivities are Principled-style: 0.5 is a plain
  // dielectric (4%), which is three's specularIntensity 1. The glossy layer and the broader of the
  // two dual-lobe specular lobes add up into the main lobe; the tighter dual lobe becomes a
  // clearcoat, the one extra lobe three and glTF have, so skin keeps Iray's sharp wet highlight
  // over its broad one. Dual Lobe Specular Ratio is lobe 1's share of the dual-lobe weight.
  const glossW = find(ch, 'Glossy Layered Weight', 'Glossy Weight')
  const glossRefl = num(find(ch, 'Glossy Reflectivity'), 0.5)
  const dual = find(ch, 'Dual Lobe Specular Weight')
  const dualW = num(dual, 0)
  const dualRefl = num(find(ch, 'Dual Lobe Specular Reflectivity'), 0.5)
  const r1 = num(find(ch, 'Specular Lobe 1 Roughness'), m.roughness)
  const r2 = num(find(ch, 'Specular Lobe 2 Roughness'), r1)
  const ratio = THREE.MathUtils.clamp(num(find(ch, 'Dual Lobe Specular Ratio'), 1), 0, 1)
  const [tightR, tightShare, broadR] = r1 <= r2 ? [r1, ratio, r2] : [r2, 1 - ratio, r1]
  const glossF = (glossW ? num(glossW, 0) : dual ? 0 : 0.5) * glossRefl * 2
  const dualF = dualW * dualRefl * 2
  m.specularIntensity = THREE.MathUtils.clamp(glossF + dualF * (1 - tightShare), 0, 1)
  if (glossF <= 0.01 && dualF > 0) {
    // no glossy layer: the main lobe is the broad dual lobe, whose roughness is a plain value
    m.roughness = broadR
    m.roughnessMap = null
  }
  const tightF = dualF * tightShare
  if (tightF > 0.01 && tightR < m.roughness - 0.05) {
    m.clearcoat = Math.min(1, tightF)
    m.clearcoatRoughness = tightR
  }

  const metal = find(ch, 'Metallic Weight', 'Metallicity')
  m.metalness = num(metal, 0)
  if (metal?.image) m.metalnessMap = tex(metal.image, false)

  const refr = find(ch, 'Refraction Weight')
  if (num(refr, 0) > 0.05) {
    m.transmission = num(refr, 0)
    m.ior = num(find(ch, 'Refraction Index', 'ior'), 1.4)
    m.thickness = 0
    m.roughness = Math.min(m.roughness, 0.1)
    // raster transmission is approximate; keep these surfaces nearly invisible there
    m.transparent = true
    m.opacity = Math.min(m.opacity, 0.15)
    m.depthWrite = false
  }

  const coat = find(ch, 'Top Coat Weight')
  if (num(coat, 0) > 0) {
    m.clearcoat = num(coat, 0)
    m.clearcoatRoughness = num(find(ch, 'Top Coat Roughness'), 0.1)
  }
  // the extra lobe sits on the same surface detail as the main one (bump maps have no clearcoat
  // form in three; the RTX export derives one)
  if (m.clearcoat > 0 && m.normalMap) {
    m.clearcoatNormalMap = m.normalMap
    m.clearcoatNormalScale.copy(m.normalScale)
  }

  // Iray emitters: brightness is resolved against the scene's exposure once the model is built
  // (emission.ts); emission without an Iray luminance keeps a plain glow
  const emitCh = find(ch, 'Emission Color', 'emission')
  const emit = color(emitCh)
  if (emit && emit.r + emit.g + emit.b > 0.01) {
    const temperature = find(ch, 'Emission Temperature')
    m.emissive.copy(emit).multiply(temperatureTint(num(temperature, 6500)))
    if (emitCh?.image) m.emissiveMap = tex(emitCh.image, true)
    const e = readEmission(find(ch, 'Luminance'), find(ch, 'Luminance Units'), find(ch, 'Two Sided Light'))
    if (e) m.userData.emission = e
  }

  if (m.alphaMap || (m.opacity < 1 && !m.transparent)) {
    // hair, lashes, cutout clothing: alpha hashing sorts itself out and TRAA smooths it
    m.alphaHash = true
    m.side = THREE.DoubleSide
    m.depthWrite = true
  }

  const transCh = find(ch, 'Translucency Weight')
  const transW = num(transCh, 0)
  const transCol = find(ch, 'Translucency Color')
  if ((transW > 0.15 && kind !== 'other' && kind !== 'hair' && kind !== 'lashes') || kind === 'skin') {
    const tmap = transCol?.image ? tex(transCol.image, true) : null
    const tint = color(transCol)
    const skin = createSkinMaterial(m, tint ? { sssColor: `#${tint.getHexString()}`, sssScale: 2 + transW * 3 } : {}, tmap)
    // the Iray values themselves, for the RTX export, which models the translucency as Iray does
    if (transCh) {
      const reflect = color(find(ch, 'SSS Reflectance Tint')) ?? new THREE.Color(1, 1, 1)
      skin.userData.iray = { weight: THREE.MathUtils.clamp(transW, 0, 1), color: (tint ?? new THREE.Color(1, 1, 1)).clone().multiply(reflect), map: tmap }
    }
    return skin
  }
  if (kind === 'eye') m.roughness = Math.min(m.roughness, 0.35)
  m.userData.surface = kind
  return m
}
