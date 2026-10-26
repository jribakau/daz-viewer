// The Light tab and the Real-time shadow and ground options as the native renderer's `lighting.set`
// patch, and its `lighting` topic back into them (native/vk_gltf_renderer/src/fv_lighting.hpp).
// Units are the panel's: the renderer converts.

import type { EnvSource, LightingState, BackgroundMode, RasterOptions, ToneMap } from '../options'

export interface LightingTopic {
  env: {
    source: EnvSource
    path: string
    intensity: number
    rotation: number
    background: BackgroundMode
    blur: number
    color: string
    plainColor: string
    skyPreset: number
    // read-only: the image in the renderer, its size, and whether one is loading
    name?: string
    size?: [number, number]
    loading?: boolean
    /** read-only: where the HDR's own sun is, as the sun's angles at the current rotation; null without one */
    sun?: { azimuth: number; elevation: number } | null
  }
  sun: { enabled: boolean; intensity: number; azimuth: number; elevation: number; color: string; softness: number; shadows: boolean }
  shadow: { size: number; contactHardening: boolean; bias: number; normalBias: number }
  ground: { mode: RasterOptions['ground']; height: 'auto' | number; color: string; roughness: number; darkness: number; fade: number }
  tonemap: { method: ToneMap; exposure: number; contrast: number; saturation: number; vignette: number; temperature: number; tint: number }
}

type DeepPartial<T> = { [K in keyof T]?: T[K] extends object ? DeepPartial<T[K]> : T[K] }
export type LightingPatch = DeepPartial<LightingTopic>

/** Everything the panels set, as one patch. `hdri` is the HDRI's path; with none, an HDR source falls back to the studio. */
export function lightingPatch(L: LightingState, R: RasterOptions, hdri: string | null): LightingPatch {
  const source: EnvSource = L.envSource === 'hdr' && !hdri ? 'studio' : L.envSource
  return {
    env: {
      source,
      ...(source === 'hdr' ? { path: hdri! } : {}),
      intensity: L.envIntensity,
      rotation: L.envRotation,
      background: L.background,
      blur: L.backgroundBlur,
      color: L.backgroundColor,
      plainColor: L.plainColor,
    },
    sun: {
      enabled: L.sunEnabled,
      intensity: L.sunIntensity,
      azimuth: L.sunAzimuth,
      elevation: L.sunElevation,
      color: L.sunColor,
      softness: L.sunShadowSoftness,
      shadows: R.shadows,
    },
    shadow: { size: R.shadowSize, contactHardening: R.contactHardening },
    ground: { mode: R.ground },
    tonemap: { method: R.toneMap, exposure: R.exposure },
  }
}

export interface TopicValues {
  lighting: Partial<LightingState>
  raster: Partial<RasterOptions>
  /** The HDRI path to remember: a path for an HDR source, null for the studio, undefined to leave it. */
  hdri: string | null | undefined
  loading: boolean
}

/** The topic as panel values; null when it isn't a lighting topic yet. */
export function fromTopic(topic: unknown): TopicValues | null {
  const t = topic as Partial<LightingTopic> | null
  if (!t || typeof t !== 'object' || !t.env || !t.sun || !t.shadow || !t.ground || !t.tonemap) return null
  const { env, sun, shadow, ground, tonemap } = t
  return {
    lighting: {
      envSource: env.source,
      ...(env.name !== undefined ? { envName: env.name } : {}),
      envIntensity: env.intensity,
      envRotation: env.rotation,
      background: env.background,
      backgroundBlur: env.blur,
      backgroundColor: env.color,
      plainColor: env.plainColor,
      sunEnabled: sun.enabled,
      sunIntensity: sun.intensity,
      sunAzimuth: sun.azimuth,
      sunElevation: sun.elevation,
      sunColor: sun.color,
      sunShadowSoftness: sun.softness,
    },
    raster: {
      shadows: sun.shadows,
      shadowSize: shadow.size,
      contactHardening: shadow.contactHardening,
      ground: ground.mode,
      toneMap: tonemap.method,
      exposure: tonemap.exposure,
    },
    hdri: env.source === 'hdr' ? env.path : env.source === 'studio' ? null : undefined,
    loading: !!env.loading,
  }
}

/** The sun angles that aim the Sun at the HDR's own, within the panel's ranges; null when the topic has none. */
export function hdrSunAngles(topic: unknown): { sunAzimuth: number; sunElevation: number } | null {
  const sun = (topic as Partial<LightingTopic> | null)?.env?.sun
  if (!sun) return null
  return { sunAzimuth: Math.max(-180, Math.min(180, sun.azimuth)), sunElevation: Math.max(-10, Math.min(90, sun.elevation)) }
}

/** The Light tab's state as settings keep it: not the environment's name, which comes from what loads. */
export interface SavedLighting {
  light: Partial<LightingState>
  raster: Partial<RasterOptions>
}

export function savedLighting(L: LightingState, R: RasterOptions): SavedLighting {
  const { envName: _name, ...light } = L
  return {
    light,
    raster: { shadows: R.shadows, ground: R.ground, shadowSize: R.shadowSize, contactHardening: R.contactHardening, toneMap: R.toneMap, exposure: R.exposure },
  }
}
