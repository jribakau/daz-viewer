// A material as plain data, for snapshots: everything the renderers read from it.

import * as THREE from 'three/webgpu'
import { isSkin, readSkin } from '../../src/lib/materials/skin'
import { surfaceOf } from '../../src/lib/materials/surface'
import type { Channel, TextureGetter } from '../../src/lib/loaders/dson/materials'

const texName = (t: THREE.Texture | null | undefined) => (t ? `${t.name}${t.colorSpace === THREE.SRGBColorSpace ? ' (srgb)' : ''}` : null)
const col = (c: THREE.Color | undefined) => (c ? c.toArray().map((v) => +v.toFixed(4)) : null)
const num = (v: number | undefined) => (v === undefined ? undefined : +v.toFixed(4))

export function describeMaterial(m: THREE.Material): Record<string, unknown> {
  const p = m as THREE.MeshPhysicalMaterial
  const out: Record<string, unknown> = {
    type: m.type,
    name: m.name,
    color: col(p.color),
    map: texName(p.map),
    opacity: num(p.opacity),
    transparent: p.transparent,
    alphaHash: p.alphaHash,
    alphaTest: num(p.alphaTest),
    alphaMap: texName(p.alphaMap),
    side: p.side,
    depthWrite: p.depthWrite,
    normalMap: texName(p.normalMap),
    normalScale: p.normalScale ? [num(p.normalScale.x), num(p.normalScale.y)] : null,
    bumpMap: texName(p.bumpMap),
    bumpScale: num(p.bumpScale),
    roughness: num(p.roughness),
    roughnessMap: texName(p.roughnessMap),
    metalness: num(p.metalness),
    metalnessMap: texName(p.metalnessMap),
    specularIntensity: num(p.specularIntensity),
    specularColor: col(p.specularColor),
    clearcoat: num(p.clearcoat),
    clearcoatRoughness: num(p.clearcoatRoughness),
    clearcoatRoughnessMap: texName(p.clearcoatRoughnessMap),
    clearcoatNormalMap: texName(p.clearcoatNormalMap),
    clearcoatNormalScale: p.clearcoatNormalScale ? [num(p.clearcoatNormalScale.x), num(p.clearcoatNormalScale.y)] : null,
    sheen: num(p.sheen),
    sheenRoughness: num(p.sheenRoughness),
    sheenColor: col(p.sheenColor),
    transmission: num(p.transmission),
    ior: num(p.ior),
    thickness: num(p.thickness),
    emissive: col(p.emissive),
    emissiveMap: texName(p.emissiveMap),
    emissiveIntensity: num(p.emissiveIntensity),
    surface: m.userData.surface ?? null,
    emission: m.userData.emission ?? null,
    nodes: ['colorNode', 'normalNode', 'roughnessNode', 'clearcoatNormalNode', 'clearcoatRoughnessNode'].filter((k) => (m as unknown as Record<string, unknown>)[k]),
  }
  const s = surfaceOf(m)
  if (isSkin(m)) {
    out.sss = readSkin(m)
    const t = s?.translucency
    out.iray = t ? { weight: num(t.weight), color: col((t.color ?? new THREE.Color(1, 1, 1)).clone().multiply(t.reflectanceTint)), map: texName(t.map) } : null
    const sss = t?.subsurface
    out.subsurface = sss
      ? { transmitted: col(sss.transmittedColor), transmittedDistance: num(sss.transmittedDistance), scatter: col(sss.scatterColor), scatterMap: texName(sss.scatterMap), scatterDistance: num(sss.scatterDistance), direction: num(sss.direction) }
      : null
    const u = m as unknown as { thicknessColorNode?: unknown }
    out.thicknessColorNode = u.thicknessColorNode ? 'set' : null
  }
  const layers = s && (s.detail || s.makeup) ? { detail: s.detail, makeup: s.makeup } : null
  out.layers = layers
    ? {
        detail: layers.detail
          ? {
              map: texName(layers.detail.map),
              mode: layers.detail.mode,
              strength: num(layers.detail.strength),
              weight: num(layers.detail.weight),
              weightMap: texName(layers.detail.weightMap),
              tiles: layers.detail.tiles,
              offset: layers.detail.offset,
              roughness: num(layers.detail.roughness),
              roughnessMap: texName(layers.detail.roughnessMap),
            }
          : null,
        makeup: layers.makeup
          ? { color: col(layers.makeup.color), map: texName(layers.makeup.map), weight: num(layers.makeup.weight), weightMap: texName(layers.makeup.weightMap) }
          : null,
      }
    : null
  return out
}

/** A texture getter that makes stand-in textures named after their path, one per path and colour space. */
export function stubTextures(): TextureGetter {
  const cache = new Map<string, THREE.Texture>()
  return (path, srgb, opts) => {
    const blend = opts?.blend
    const key = `${path}|${srgb}|${JSON.stringify(opts ?? null)}`
    let t = cache.get(key)
    if (!t) {
      t = new THREE.Texture()
      const file = (p: string) => p.split('/').pop() ?? p
      // a blended stand-in is named for both images, the weight and the tint
      t.name = blend ? `${file(path)}~${blend.path ? file(blend.path) : 'flat'}@${blend.weight}x#${new THREE.Color(...blend.tint).getHexString()}` : file(path)
      t.colorSpace = srgb ? THREE.SRGBColorSpace : THREE.NoColorSpace
      cache.set(key, t)
    }
    return t
  }
}

/** A channel map from DSON-style channel entries: `[id, value, image?]`. */
export function channels(entries: [string, unknown, string?][]): Map<string, Channel> {
  const ch = new Map<string, Channel>()
  for (const [id, value, image] of entries) {
    const norm = id.toLowerCase().replace(/[^a-z0-9]/g, '')
    ch.set(norm, { value, image: image ?? null })
  }
  return ch
}
