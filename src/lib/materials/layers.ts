// PBRSkin's detail and makeup layers (Genesis 8.1 and 9 skins) as node graphs on top of a
// material's own colour, normal and roughness. The layer data stays on `userData.layers`, where
// the RTX export reads it: the renderer gets the detail layer as FV_materials_detail and the
// makeup baked into the base colour (rtx/export.ts).

import * as THREE from 'three/webgpu'
import {
  bitangentView,
  color,
  faceDirection,
  float,
  Fn,
  materialClearcoatNormal,
  materialClearcoatRoughness,
  materialColor,
  materialNormal,
  materialRoughness,
  mix,
  positionView,
  tangentView,
  texture,
  uv,
  vec2,
  vec3,
  vec4,
} from 'three/tsl'
import { DAZ_BUMP_SCALE } from './constants'

export interface DetailLayer {
  /** Normal map, or height map in mode 'height'; tiled. */
  map: THREE.Texture
  mode: 'normal' | 'height'
  /** Detail Normal Map strength: normal tilt, or DAZ bump strength for a height map. */
  strength: number
  /** Detail Weight, 0..1, times `weightMap` (on the surface's own UVs) when present. */
  weight: number
  weightMap: THREE.Texture | null
  /** Repeats across the UV tile, and the offset after repeating, in tiles. */
  tiles: [number, number]
  offset: [number, number]
  /** Detail Specular Roughness Mult, times `roughnessMap` (tiled) when present. */
  roughness: number
  roughnessMap: THREE.Texture | null
}

export interface MakeupLayer {
  /** Makeup Base Color, linear, times `map` when present. */
  color: THREE.Color
  map: THREE.Texture | null
  /** Makeup Weight, 0..1, times `weightMap` when present. */
  weight: number
  weightMap: THREE.Texture | null
}

export interface MaterialLayers {
  detail: DetailLayer | null
  makeup: MakeupLayer | null
}

export function layersOf(m: THREE.Material): MaterialLayers | null {
  return (m.userData.layers as MaterialLayers | undefined) ?? null
}

// three's TSL typings track each node's kind (VarNode of ConvertNode of float...) more narrowly
// than a graph assembled across helper functions can follow, so nodes pass between them untyped.
// eslint-disable-next-line @typescript-eslint/no-explicit-any
type N = any

/** A layer's weight: its value times its mask, on the mask's own UV set. */
function weightNode(weight: number, map: THREE.Texture | null): N {
  return map ? texture(map, uv(map.channel)).r.mul(weight) : float(weight)
}

/**
 * Surface normal bent by the detail layer, from `base` (a view-space normal: the material's own,
 * already bent by its normal or bump map). A normal map tilts it in the base's tangent frame; a
 * height map goes through the same screen-derivative bump as three's bump maps (Mikkelsen 2010),
 * with the base normal as the surface it bends.
 */
function detailNormal(d: DetailLayer, base: N): N {
  const weight: N = weightNode(d.weight, d.weightMap)
  const at: N = uv(d.map.channel).mul(vec2(d.tiles[0], d.tiles[1])).add(vec2(d.offset[0], d.offset[1]))
  const fn =
    d.mode === 'normal'
      ? Fn(() => {
          const n: N = texture(d.map, at).xyz.mul(2).sub(1)
          const xy: N = n.xy.mul(weight.mul(d.strength))
          return (tangentView as N).mul(xy.x).add((bitangentView as N).mul(xy.y)).add(base.mul(n.z)).normalize()
        })
      : Fn(() => {
          const height = (p: N): N => texture(d.map, p).r
          const h0 = height(at)
          const scale: N = weight.mul(d.strength * DAZ_BUMP_SCALE)
          const dH: N = vec2(height(at.add(at.dFdx())).sub(h0), height(at.add(at.dFdy())).sub(h0)).mul(scale)
          const sigmaX: N = positionView.dFdx().normalize()
          const sigmaY: N = positionView.dFdy().normalize()
          const r1: N = sigmaY.cross(base)
          const r2: N = base.cross(sigmaX)
          const det: N = sigmaX.dot(r1).mul(faceDirection)
          const grad: N = det.sign().mul(r1.mul(dH.x).add(r2.mul(dH.y)))
          return det.abs().mul(base).sub(grad).normalize()
        })
  return fn()
}

/** Roughness scaled by the detail layer's roughness multiplier under its weight. */
function detailRoughness(d: DetailLayer, base: N): N {
  const at: N = uv(d.roughnessMap?.channel ?? 0).mul(vec2(d.tiles[0], d.tiles[1])).add(vec2(d.offset[0], d.offset[1]))
  const mult: N = d.roughnessMap ? texture(d.roughnessMap, at).r.mul(d.roughness) : float(d.roughness)
  return base.mul(mix(float(1), mult, weightNode(d.weight, d.weightMap)))
}

/**
 * Puts PBRSkin's layers on a node material: the makeup over its colour (blended in linear light,
 * as Iray layers), the detail on its normal, its clearcoat normal and both roughnesses. The
 * material's own maps and factors stay live underneath, so the inspector keeps working.
 */
export function applyLayers(m: THREE.MeshPhysicalNodeMaterial, layers: MaterialLayers) {
  m.userData.layers = layers
  const { detail, makeup } = layers
  if (makeup) {
    // materialColor is the colour times the map: a vec4 with the map's alpha, or a vec3 (alpha 1)
    const base: N = vec4(materialColor as N)
    const paint: N = makeup.map ? texture(makeup.map, uv(makeup.map.channel)).rgb.mul(color(makeup.color)) : color(makeup.color)
    m.colorNode = vec4(mix(base.rgb, paint, weightNode(makeup.weight, makeup.weightMap)), base.a)
  }
  if (detail) {
    m.normalNode = detailNormal(detail, materialNormal)
    m.roughnessNode = detailRoughness(detail, materialRoughness)
    if (m.clearcoat > 0) {
      m.clearcoatNormalNode = detailNormal(detail, materialClearcoatNormal)
      m.clearcoatRoughnessNode = detailRoughness(detail, materialClearcoatRoughness)
    }
  }
  m.needsUpdate = true
}
