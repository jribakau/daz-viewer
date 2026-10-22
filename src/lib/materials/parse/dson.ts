// DSON material channels to a Surface. DAZ figures use the Iray Uber shader; Genesis 8.1 and 9
// skins use PBRSkin, which has per-layer switches, a detail and a makeup layer and its own
// dual-lobe parameters; older content uses top-level channels (diffuse, bump, glossiness...).
// Channels are looked up by id and label, case- and space-insensitively, because both spellings
// appear in the wild.

import * as THREE from 'three/webgpu'
import { classifySurface } from '../daz'
import { readEmission } from '../../loaders/dson/emission'
import type { DetailLayer, MakeupLayer } from '../layers'
import type { DualLobe, GlossyLayer, ScalarMap, Subsurface, Surface } from '../surface'
import type { TextureBlend } from '../../ipc'

export interface Channel {
  value: unknown
  image: string | null
}

/**
 * Loads a texture by library path; `srgb` says whether it holds colour. With `opts.blend`, the
 * texture with another image laid over it by the cooker, or null where there is no cooker.
 */
/** How a texture is used, where that changes what is loaded. */
export interface TextureOptions {
  /** Makeup laid over the image by the texture cooker. */
  blend?: TextureBlend
  /** The image holds normals: the cooker compresses those more carefully (BC7's best preset). */
  normal?: boolean
  /** A cutout opacity map: until it loads, the surface shows nothing rather than a solid sheet. */
  cutout?: boolean
}

export type TextureGetter = (path: string, srgb: boolean, opts?: TextureOptions) => THREE.Texture | null

// memoised: the same few hundred channel names come up for every material of a scene
const normed = new Map<string, string>()
export const norm = (s: string) => {
  let n = normed.get(s)
  if (n === undefined) normed.set(s, (n = s.toLowerCase().replace(/[^a-z0-9]/g, '')))
  return n
}

function find(ch: Map<string, Channel>, ...names: string[]): Channel | null {
  for (const n of names) {
    const c = ch.get(norm(n))
    if (c) return c
  }
  return null
}

const num = (c: Channel | null, d: number) => (c && typeof c.value === 'number' ? c.value : d)
const truthy = (c: Channel | null) => !!c && (c.value === true || (typeof c.value === 'number' && c.value !== 0))
// DSON colour channels hold sRGB values, as shown in the DAZ Studio colour pickers
const color = (c: Channel | null): THREE.Color | null =>
  c && Array.isArray(c.value) && c.value.length >= 3 ? new THREE.Color().setRGB(c.value[0], c.value[1], c.value[2], THREE.SRGBColorSpace) : null
const white = () => new THREE.Color(1, 1, 1)

/** Parses one surface's merged channels. */
export function parseDsonSurface(name: string, ch: Map<string, Channel>, tex: TextureGetter): Surface {
  // OmniHair (strand hair): surfaces named Fine, Mid, Outer... are hair all the same
  const omniHair = omniHairColor(ch)
  const kind = omniHair ? 'hair' : classifySurface(name)
  // PBRSkin is a different shader from Iray Uber: it has per-layer enable switches, a detail and
  // a makeup layer, and its own dual-lobe parameters. Only it has these channels.
  const pbrSkin = !!find(ch, 'Specular Lobe 2 Roughness Mult', 'Detail Enable', 'Makeup Enable')
  /** A PBRSkin layer switch; Iray Uber has none, so its layers are always on. */
  const enabled = (switchName: string) => !pbrSkin || truthy(find(ch, switchName))
  const scalar = (c: Channel | null, d: number, srgb = false): ScalarMap => ({ value: num(c, d), map: c?.image ? tex(c.image, srgb) : null })

  const base = find(ch, 'Base Color', 'diffuse', 'Diffuse Color')
  const cut = find(ch, 'Cutout Opacity', 'transparency', 'opacity')
  const normalCh = find(ch, 'Normal Map', 'normal')
  const normalMap = normalCh?.image ? tex(normalCh.image, false, { normal: true }) : null
  const bumpCh = find(ch, 'Bump Strength', 'bump')
  const bumpMap = bumpCh?.image ? tex(bumpCh.image, false) : null

  // roughness: Iray's Glossy Roughness, else the inverse of a legacy glossiness, else a guess.
  // Base Mixing 1 is Iray Uber's PBR Specular/Glossiness mode, whose layers read the Glossiness
  // channels and ignore the Roughness ones (hair often sets it, with every roughness left at 0).
  const specGloss = num(find(ch, 'Base Mixing'), 0) === 1
  const roughFromGloss = (name: string): number | null => {
    const g = find(ch, name)
    return specGloss && g ? THREE.MathUtils.clamp(1 - num(g, 0.5), 0, 1) : null
  }
  const glossRough = find(ch, 'Glossy Roughness', 'Specular Lobe 1 Roughness', 'roughness')
  const glossiness = find(ch, 'Glossiness', 'glossiness')
  const glossyFromGloss = roughFromGloss('Glossiness')
  const roughness: ScalarMap =
    glossyFromGloss !== null ? { value: glossyFromGloss, map: null } : glossRough ? scalar(glossRough, 0.5) : { value: glossiness ? 1 - num(glossiness, 0.5) : 0.6, map: null }

  // Specular layers. Iray's reflectivities are Principled-style: 0.5 is a plain dielectric. In
  // Iray Uber, Dual Lobe Specular Ratio is lobe 1's share of the dual-lobe weight and each lobe has
  // its own roughness. PBRSkin derives both lobes from Specular Lobe 1 Roughness and its map (times
  // Dual Lobe Specular Roughness Mult, lobe 2 times Specular Lobe 2 Roughness Mult on top), and its
  // Ratio is lobe 2's share, as Diffeomorphic's importer reads them. A material with neither a
  // glossy weight nor dual-lobe channels gets half a glossy layer, a believable dielectric.
  const glossW = find(ch, 'Glossy Layered Weight', 'Glossy Weight')
  const dualCh = find(ch, 'Dual Lobe Specular Weight')
  const glossy: GlossyLayer = {
    weight: glossW ? num(glossW, 0) : dualCh ? 0 : 0.5,
    reflectivity: num(find(ch, 'Glossy Reflectivity'), 0.5),
    roughness,
  }
  let dual: DualLobe | null = null
  if (dualCh) {
    const ratio = THREE.MathUtils.clamp(num(find(ch, 'Dual Lobe Specular Ratio'), 1), 0, 1)
    const lobe1Ch = find(ch, 'Specular Lobe 1 Roughness')
    const lobe1Gloss = roughFromGloss('Specular Lobe 1 Glossiness')
    const lobe1: ScalarMap = lobe1Gloss !== null ? { value: lobe1Gloss, map: null } : { value: num(lobe1Ch, roughness.value), map: lobe1Ch?.image ? tex(lobe1Ch.image, false) : null }
    let lobe2: ScalarMap
    if (pbrSkin) {
      lobe1.value *= num(find(ch, 'Dual Lobe Specular Roughness Mult'), 1)
      lobe2 = { value: lobe1.value * num(find(ch, 'Specular Lobe 2 Roughness Mult'), 1), map: lobe1.map }
    } else {
      const lobe2Ch = find(ch, 'Specular Lobe 2 Roughness')
      const lobe2Gloss = roughFromGloss('Specular Lobe 2 Glossiness')
      lobe2 = lobe2Gloss !== null ? { value: lobe2Gloss, map: null } : { value: num(lobe2Ch, lobe1.value), map: lobe2Ch?.image ? tex(lobe2Ch.image, false) : null }
    }
    dual = {
      weight: enabled('Dual Lobe Specular Enable') ? num(dualCh, 0) : 0,
      reflectivity: num(find(ch, 'Dual Lobe Specular Reflectivity'), 0.5),
      lobe1,
      lobe2,
      ratio: pbrSkin ? 1 - ratio : ratio,
    }
  }

  const refr = find(ch, 'Refraction Weight')
  const coat = find(ch, 'Top Coat Weight')

  // Iray emitters: brightness is resolved against the scene's exposure once the model is built
  // (emission.ts); emission without an Iray luminance keeps a plain glow
  const emitCh = find(ch, 'Emission Color', 'emission')
  const emit = color(emitCh)
  const emission: Surface['emission'] =
    emit && emit.r + emit.g + emit.b > 0.01
      ? {
          color: { color: emit, map: emitCh?.image ? tex(emitCh.image, true) : null },
          temperature: num(find(ch, 'Emission Temperature'), 6500),
          luminance: readEmission(find(ch, 'Luminance'), find(ch, 'Luminance Units'), find(ch, 'Two Sided Light')),
        }
      : null

  const anisoCh = find(ch, 'Glossy Anisotropy')
  const transCh = find(ch, 'Translucency Weight')
  const transCol = find(ch, 'Translucency Color')
  let translucency: Surface['translucency'] = null
  if (transCh) {
    const weight = THREE.MathUtils.clamp(enabled('Translucency Enable') ? num(transCh, 0) : 0, 0, 1)
    const tint = color(transCol)
    const reflectanceTint = color(find(ch, 'SSS Reflectance Tint')) ?? white()
    translucency = {
      weight,
      color: tint,
      map: transCol?.image ? tex(transCol.image, true) : null,
      reflectanceTint,
      subsurface: readSubsurface(ch, tex, pbrSkin, enabled),
    }
  }

  return {
    name,
    kind,
    shader: pbrSkin ? 'pbrskin' : find(ch, 'Glossy Roughness', 'Translucency Weight', 'Metallic Weight') ? 'iray' : 'legacy',
    // OmniHair's diffuse is only its viewport colour
    base: omniHair ? { color: omniHair, map: null } : { color: color(base) ?? white(), map: base?.image ? tex(base.image, true) : null },
    opacity: { value: num(cut, 1), map: cut?.image ? tex(cut.image, false, { cutout: true }) : null },
    normal: normalMap ? { map: normalMap, strength: num(normalCh, 1) } : null,
    bump: bumpMap ? { map: bumpMap, strength: num(bumpCh, 1) } : null,
    glossy,
    dual,
    metallic: scalar(find(ch, 'Metallic Weight', 'Metallicity'), 0),
    // hair and lashes use refraction to let light through the strands, not as glass
    refraction: refr && kind !== 'hair' && kind !== 'lashes' ? { weight: num(refr, 0), ior: num(find(ch, 'Refraction Index', 'ior'), 1.4) } : null,
    topCoat: num(coat, 0) > 0 ? { weight: num(coat, 0), roughness: roughFromGloss('Top Coat Glossiness') ?? num(find(ch, 'Top Coat Roughness'), 0.1) } : null,
    emission,
    translucency,
    detail: pbrSkin && enabled('Detail Enable') ? readDetail(ch, tex) : null,
    makeup: pbrSkin && enabled('Makeup Enable') ? readMakeup(ch, tex) : null,
    // 0 is authored: the highlight stays round. Absent (null) is not the same thing.
    glossyAnisotropy: anisoCh ? THREE.MathUtils.clamp(num(anisoCh, 0), 0, 1) : null,
    twoSided: !!omniHair,
  }
}

/** OmniHair's Melanin Presets, White to Black; the eighth, Custom, uses the Melanin slider. */
const MELANIN_PRESETS = [0, 0.0025, 0.1, 0.175, 0.3, 0.65, 1]

/** Chiang et al.'s fit between a hair colour and its absorption, by azimuthal roughness. */
const chiangFit = (b: number) => 5.969 - 0.215 * b + 2.532 * b ** 2 - 10.73 * b ** 3 + 5.574 * b ** 4 + 0.245 * b ** 5

/**
 * OmniHair's colour, linear, or null for any other shader. Iray renders it as Chiang's hair fibre
 * with the absorption OmniHairBase.mdl builds: melanin (Melanin² × 2.4, split by Melanin Redness,
 * with Bitterli's eumelanin and pheomelanin spectra), and the dye colour (Hair Root and Tip Color
 * × Diffuse Strength × 2.4, through Chiang's colour-to-absorption fit), the two mixed by
 * sqrt(Melanin). A surface has no fibres for light to scatter through, so the colour is read back
 * through the same fit with its exponent scaled by 0.6, which matches the thumbnails DAZ rendered
 * for one product's 30 colour presets within 0.02 linear. Root and tip are averaged: a ribbon has
 * no colour along the strand.
 */
export function omniHairColor(ch: Map<string, Channel>): THREE.Color | null {
  const melaninCh = find(ch, 'Melanin')
  if (!melaninCh) return null
  const clamp = THREE.MathUtils.clamp
  const preset = num(find(ch, 'Melanin Presets'), MELANIN_PRESETS.length)
  const m = preset >= 0 && preset < MELANIN_PRESETS.length ? MELANIN_PRESETS[preset] : clamp(num(melaninCh, 0.5), 0, 1)
  const red = clamp(num(find(ch, 'Melanin Redness'), 0.5), 0, 1)
  const melanin = m * m * 2.4
  const eu = melanin * (1 - red), pheo = melanin * red
  const sigmaMelanin = [eu * 0.506 + pheo * 0.343, eu * 0.841 + pheo * 0.733, eu * 1.653 + pheo * 1.924]
  // the MDL's own pick: the azimuthal roughness when it is separate, else the longitudinal one
  const anisotropic = find(ch, 'Anisotropic Roughness') ? truthy(find(ch, 'Anisotropic Roughness')) : true
  const rough = clamp(num(find(ch, 'Roughness'), 0.2), 0, 1)
  const longitudinal = (0.726 * rough + 0.812 * rough ** 2 + 3.7 * rough ** 20) ** 2
  const fit = chiangFit(anisotropic ? clamp(num(find(ch, 'Azimuthal Roughness'), 0.2), 0, 1) : longitudinal)
  const dye = (color(find(ch, 'Hair Root Color')) ?? white()).lerp(color(find(ch, 'Hair Tip Color')) ?? white(), 0.5)
  const weight = num(find(ch, 'Diffuse Strength'), 0.8)
  const plain = dye.r === 1 && dye.g === 1 && dye.b === 1 && weight === 1
  const sigma = [dye.r, dye.g, dye.b].map((c, i) => {
    if (plain) return sigmaMelanin[i]
    const sigmaDye = (Math.log(clamp(c * weight * 2.4, 0.001, 1)) / fit) ** 2
    return sigmaDye + (sigmaMelanin[i] - sigmaDye) * Math.sqrt(m)
  })
  const read = (s: number) => Math.exp(-0.6 * Math.sqrt(s) * fit)
  return new THREE.Color(read(sigma[0]), read(sigma[1]), read(sigma[2]))
}

/**
 * Iray's volume: Transmitted Color over Transmitted Measurement Distance (absorption), and the
 * scattering over Scattering Measurement Distance, coloured by SSS Color in chromatic mode or
 * grey by SSS Amount in mono mode (PBRSkin is always chromatic). Null when the material has
 * no measurement distance, or PBRSkin's Transmission and Sub Surface switches are off.
 */
function readSubsurface(ch: Map<string, Channel>, tex: TextureGetter, pbrSkin: boolean, enabled: (name: string) => boolean): Subsurface | null {
  if (!enabled('Transmission Enable') || !enabled('Sub Surface Enable')) return null
  const transmittedDistance = num(find(ch, 'Transmitted Measurement Distance'), 0)
  const scatterDistance = num(find(ch, 'Scattering Measurement Distance'), 0)
  if (transmittedDistance <= 0 && scatterDistance <= 0) return null
  const chromatic = pbrSkin || num(find(ch, 'SSS Mode'), 0) === 1
  const sssColor = find(ch, 'SSS Color', 'Subsurface Color')
  const amount = Math.min(1, num(find(ch, 'SSS Amount'), 0))
  const scatterColor = chromatic ? (color(sssColor) ?? white()) : new THREE.Color(amount, amount, amount)
  return {
    transmittedColor: color(find(ch, 'Transmitted Color')) ?? white(),
    transmittedDistance,
    scatterColor,
    scatterMap: chromatic && sssColor?.image ? tex(sssColor.image, true) : null,
    scatterDistance,
    direction: THREE.MathUtils.clamp(num(find(ch, 'SSS Direction'), 0), -0.99, 0.99),
  }
}

/**
 * PBRSkin's detail layer: a small normal or height map tiled across the surface's UV tile on top
 * of its normal and bump maps, scaled by Detail Weight (a mask on the surface's own UVs). Detail
 * Specular Roughness Mult scales the specular roughness under the same weight. Null when there
 * is nothing to draw.
 */
function readDetail(ch: Map<string, Channel>, tex: TextureGetter): DetailLayer | null {
  const weightCh = find(ch, 'Detail Weight')
  const weight = num(weightCh, 0)
  const mapCh = find(ch, 'Detail Normal Map')
  if (weight <= 0 || !mapCh?.image) return null
  // Detail Normal Map Mode: 0 height map, 1 normal map (Diffeomorphic reads it so). Without the
  // channel, a file named like a normal map is taken for one.
  const modeCh = find(ch, 'Detail Normal Map Mode')
  const mode = modeCh ? (num(modeCh, 0) === 1 ? 'normal' : 'height') : /normal|[_-]nm?\b|nrm/i.test(mapCh.image) ? 'normal' : 'height'
  const map = tex(mapCh.image, false, { normal: mode === 'normal' })
  if (!map) return null
  const roughCh = find(ch, 'Detail Specular Roughness Mult')
  const tiles: [number, number] = [num(find(ch, 'Detail Horizontal Tiles'), 1) || 1, num(find(ch, 'Detail Vertical Tiles'), 1) || 1]
  const roughnessMap = roughCh?.image ? tex(roughCh.image, false) : null
  // the streamer sizes a texture by the screen density of the UVs it is sampled at
  const tiling = Math.max(Math.abs(tiles[0]), Math.abs(tiles[1]))
  for (const t of [map, roughnessMap]) if (t) t.userData.uvTiling = Math.max(t.userData.uvTiling ?? 1, tiling)
  return {
    map,
    mode,
    strength: num(mapCh, 1),
    weight: Math.min(weight, 1),
    weightMap: weightCh?.image ? tex(weightCh.image, false) : null,
    tiles,
    offset: [num(find(ch, 'Detail Horizontal Offset'), 0), num(find(ch, 'Detail Vertical Offset'), 0)],
    roughness: num(roughCh, 1),
    roughnessMap,
  }
}

/** PBRSkin's makeup layer: a colour laid over the base colour by Makeup Weight. Null when off. */
function readMakeup(ch: Map<string, Channel>, tex: TextureGetter): MakeupLayer | null {
  const weightCh = find(ch, 'Makeup Weight')
  const weight = num(weightCh, 0)
  if (weight <= 0) return null
  const colorCh = find(ch, 'Makeup Base Color')
  return {
    color: color(colorCh) ?? white(),
    map: colorCh?.image ? tex(colorCh.image, true) : null,
    weight: Math.min(weight, 1),
    weightMap: weightCh?.image ? tex(weightCh.image, false) : null,
  }
}
