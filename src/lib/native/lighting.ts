// The Light tab and the ground and tone options as the native renderer's `lighting.set` patch, and
// its `lighting` topic back into them (native/vk_gltf_renderer/src/fv_lighting.hpp). Units are the
// panel's: the renderer converts. The land round the scene is its own (backdrop.ts).

import { defaultCamera, defaultLighting, type CloudType, type EnvSource, type Grade, type ImageLook, type LightingState, type BackgroundMode, type RasterOptions, type ToneMap } from '../options'
import { foldLook, gradeLook, readLook, sameGrade } from '../imageLooks'
import { completeMix, type MixGroup, type MixLevel } from '../lightMix'
import { latitudeNow, moonPlace, skyShare, skyTurn, sunExposure } from '../sunPath'
import { cameraExposure, shutterFor, shutterLimit } from '../camera'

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
    /** Protocol 65: km one sees through the physical sky's air, 0 the atmosphere's own. */
    skyVisibility?: number
    // read-only: the image in the renderer, its size, and whether one is loading
    name?: string
    size?: [number, number]
    loading?: boolean
    /** read-only: where the HDR's own sun is, as the sun's angles at the current rotation; null without one */
    sun?: { azimuth: number; elevation: number } | null
  }
  sun: { enabled: boolean; intensity: number; azimuth: number; elevation: number; color: string; softness: number }
  /** The physical sky's moon (protocol 71): absent from an older renderer's topic. */
  moon?: { enabled: boolean; azimuth: number; elevation: number; phase: number; light: boolean }
  /** The physical sky's night (protocol 72): absent from an older renderer's topic. */
  night?: { enabled: boolean; siderealTime: number; latitude: number; turn: number }
  /** The physical sky's clouds (protocol 31; the low kind, 32; the mid and high tiers, 34; the wind, 68): absent from an older renderer's topic. */
  clouds?: { coverage: number; thickness: number; seed: number; type?: CloudType; mid?: number; high?: number; drift?: number; driftFrom?: number }
  /** Haze in the air (protocol 36; uneven, 38): absent from an older renderer's topic. */
  haze?: { enabled: boolean; visibility: number; glow: number; height?: number; patches?: number }
  /** The light mix (protocol 79, lightMix.ts): absent from an older renderer's topic. */
  mix?: { keep: boolean } & Partial<Record<MixGroup, MixLevel>>
  /** Rain falling in the air (protocol 73): absent from an older renderer's topic. */
  rain?: { rate: number; wind: number; windFrom: number; shutter: number; falling: boolean }
  ground: { mode: RasterOptions['ground']; height: 'auto' | number; color: string; roughness: number; darkness: number; fade: number; water: number; ripples: number; depth: number; waves: number }
  tonemap: {
    method: ToneMap
    exposure: number
    contrast: number
    saturation: number
    vignette: number
    temperature: number
    tint: number
    /**
     * Protocol 35: whether the renderer opens the exposure for what the physical sky's clouds take from
     * the light (as it measures them at each bake: the camera meters), and of a clear sky's light the
     * share the sky gives rather than the sun (sunPath.ts skyShare). `exposure` stays the app's.
     */
    followClouds?: boolean
    skyShare?: number
    /** Read-only: the light the clouds leave the figure, against a clear sky's (1 clear). */
    cloudLight?: number
    /**
     * Protocol 39: a look over the sliders above, and how much of it: the app sends the raster's
     * grade as it, at 1 (imageLooks.ts gradeLook). A topic's merge patch drops the look when it goes
     * to none: with `lookStrength` there, a look that isn't is none.
     */
    look?: ImageLook | null
    lookStrength?: number
    /** Protocol 40: bloom's share of the light and its star's share of the glow (absent from an older renderer's topic). */
    bloom?: number
    star?: number
    /** Protocol 41: local exposure's lift of the shadows and hold of the highlights (absent from an older renderer's topic). */
    localShadows?: number
    localHighlights?: number
    /** Protocol 43: the Shaped curve's handles (absent from an older renderer's topic). */
    toe?: number
    shoulder?: number
    /** Protocol 63: how fast Neutral's and Shaped's compressed colours go white (absent from an older renderer's topic). */
    highlightsToWhite?: number
    /** Protocol 84: whether the exposure adapts to the view (absent from an older renderer's topic). */
    adapt?: boolean
  }
}

type DeepPartial<T> = { [K in keyof T]?: T[K] extends object ? DeepPartial<T[K]> : T[K] }
export type LightingPatch = DeepPartial<LightingTopic>

// The sun's size: the renderer's softness, 0.15° of the light's width a unit (fv_lighting.cpp
// sunRadiusKm), up to 200, 30°. The panel's slider runs on its square root, so the real sun's half a
// degree is not lost at the start of a track that reaches a softbox.
export const SOFTNESS_MAX = 200
/** The haze's visibility slider, in metres: a smoky room to a city's evening air. */
/**
 * The sky's visibility slider, on a log track (km): a fog to air clearer than a clear day. Its reset
 * is the atmosphere's own (skyVisibility 0), which is about SKY_OWN_VISIBILITY. It stops at a 1 km
 * fog, the least the renderer's lighting takes (the renderer's docs/sky.md, How much air).
 */
export const SKY_HAZIEST = 1
export const SKY_CLEAREST = 200
export const SKY_OWN_VISIBILITY = 49
/** The visibility the slider shows for a skyVisibility, 0 the atmosphere's own. */
export const skyVisibilityShown = (km: number) => (km > 0 ? km : SKY_OWN_VISIBILITY)
export const HAZE_NEAREST = 5
export const HAZE_FARTHEST = 2000
/** A visibility as the slider shows and sets it, to two figures: 7.3, 45, 120, 1500. */
export const visibilityText = (metres: number) => String(Number(metres.toPrecision(2)))
/**
 * The haze's height slider, on a log track: a stage's low fog to a valley's mist, and past its end
 * even through the height (0). heightTrack maps a height to the track and trackHeight back.
 */
export const HAZE_LOWEST = 0.2
export const HAZE_HIGHEST = 50
export const HAZE_EVEN_TRACK = Math.log10(HAZE_HIGHEST) + 0.15
export const heightTrack = (metres: number) => (metres > 0 ? Math.log10(Math.min(Math.max(metres, HAZE_LOWEST), HAZE_HIGHEST)) : HAZE_EVEN_TRACK)
export const trackHeight = (v: number) => (v > Math.log10(HAZE_HIGHEST) + 0.075 ? 0 : Number(visibilityText(10 ** Math.min(v, Math.log10(HAZE_HIGHEST)))))
export const heightText = (metres: number) => (metres > 0 ? `${visibilityText(metres)} m` : 'Even')

/** The light's width in degrees, as the figure sees it, for a softness. */
export const sunWidth = (softness: number) => 0.15 * softness
export const widthSoftness = (degrees: number) => degrees / 0.15
/** The size slider's position (0 to 1) for a softness, and back. */
export const sizeTrack = (softness: number) => Math.sqrt(Math.min(SOFTNESS_MAX, Math.max(0, softness)) / SOFTNESS_MAX)
export const trackSoftness = (t: number) => SOFTNESS_MAX * t * t

/** The highest exposure the renderer takes (fv_lighting.cpp): a moonlit night is some 400,000 times darker than the day. */
const EXPOSURE_MAX = 1e8

type Metered = Parameters<typeof sunExposure>[0]
type Exposing = Pick<RasterOptions, 'exposure' | 'exposureMode' | 'shutter' | 'iso'>

/**
 * What the camera does with the light: `metered`, the exposure the meter asks for (the panel's
 * exposure, times the physical sky's for the light there is; a physical camera always meters), and
 * `exposure`, what it takes: that in simple and auto, auto's shutter within its dial's range; the
 * shutter, ISO and aperture as they are in manual. `shutter`, the physical camera's.
 *
 * `cloudLight`, the light the renderer says the clouds leave (cloudLightOf), for what the panel
 * shows: the meter reads it wherever it meters. What is sent leaves it at 1, since the renderer
 * gives back what the clouds take itself, on the frame its bake measures them (followsClouds); auto's
 * shutter as shown is then the one it takes, but where the dial runs out, which the renderer's part
 * doesn't know.
 */
export function cameraReading(
  L: Metered,
  R: Exposing,
  aperture: number = defaultCamera.fStop,
  cloudLight = 1,
): { metered: number; exposure: number; shutter: number | null } {
  const clouds = R.exposureMode === 'simple' && !L.exposureFollowsSun ? 1 : cloudLight
  const metered = (R.exposure * sunExposure(R.exposureMode === 'simple' ? L : { ...L, exposureFollowsSun: true })) / clouds
  if (R.exposureMode === 'simple') return { metered, exposure: metered, shutter: null }
  const shutter = R.exposureMode === 'auto' ? shutterLimit(shutterFor(metered, aperture, R.iso)) : R.shutter
  return { metered, exposure: cameraExposure(aperture, shutter, R.iso), shutter }
}

/** The exposure the renderer gets (cameraReading), within its range. */
export function sentExposure(L: Metered, R: Exposing, aperture?: number): number {
  return Math.min(EXPOSURE_MAX, Math.max(0.01, cameraReading(L, R, aperture).exposure))
}

/** A shutter for the rain's streaks when the camera has none of its own (simple exposure): video's. */
export const RAIN_SHUTTER = 1 / 60

/**
 * The rain as the renderer takes it (protocol 73): none while off; the wind from where the clouds'
 * blows from; the drops' streaks over the camera's shutter (a physical camera's, as it meters).
 */
export function rainPatch(L: LightingState, R: RasterOptions, aperture?: number): { rate: number; wind: number; windFrom: number; shutter: number; falling: boolean } {
  return {
    rate: L.rainEnabled ? L.rainRate : 0,
    wind: L.rainWind,
    windFrom: L.cloudDriftFrom,
    shutter: cameraReading(L, R, aperture).shutter ?? RAIN_SHUTTER,
    falling: L.rainFalling,
  }
}

/** The physical sky's night as the renderer takes it (protocol 72): its stars, Milky Way and glow, turned by the clock. */
export function nightPatch(L: LightingState): { enabled: boolean; siderealTime: number; latitude: number; turn: number } {
  return { enabled: L.envSource === 'sky' && L.nightSky, ...skyTurn(L), latitude: latitudeNow() }
}

/** The physical sky's moon as the renderer takes it (protocol 71): where the clock puts it, and whether it is the sky's light. */
export function moonPatch(L: LightingState): { enabled: boolean; azimuth: number; elevation: number; phase: number; light: boolean } {
  const m = moonPlace(L)
  return m
    ? { enabled: true, azimuth: m.azimuth, elevation: m.elevation, phase: L.moonPhase, light: m.light }
    : { enabled: false, azimuth: 0, elevation: -90, phase: L.moonPhase, light: false }
}

/**
 * Everything the panels set, as one patch. `hdri` is the HDRI's path; with none, an HDR source falls
 * back to the studio. `aperture`, the view's lens's f-stop, for a physical camera's exposure.
 */
export function lightingPatch(L: LightingState, R: RasterOptions, hdri: string | null, aperture?: number): LightingPatch {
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
      skyVisibility: L.skyVisibility,
    },
    sun: {
      enabled: L.sunEnabled,
      intensity: L.sunIntensity,
      azimuth: L.sunAzimuth,
      elevation: L.sunElevation,
      color: L.sunColor,
      softness: L.sunShadowSoftness,
    },
    moon: moonPatch(L),
    night: nightPatch(L),
    clouds: {
      coverage: L.cloudCoverage,
      thickness: L.cloudThickness,
      seed: L.cloudSeed,
      type: L.cloudType,
      mid: L.cloudMidCoverage,
      high: L.cloudHighCoverage,
      drift: L.cloudDrift,
      driftFrom: L.cloudDriftFrom,
    },
    haze: { enabled: L.hazeEnabled, visibility: L.hazeVisibility, glow: L.hazeGlow, height: L.hazeHeight, patches: L.hazePatches },
    mix: { keep: L.mixKeep, ...completeMix(L.mix) },
    rain: rainPatch(L, R, aperture),
    ground: { mode: R.ground, water: R.groundWater, ripples: R.groundRipples, depth: R.groundDepth, waves: R.groundWaves },
    tonemap: {
      method: R.toneMap,
      exposure: sentExposure(L, R, aperture),
      temperature: R.whiteBalance,
      tint: R.tint,
      contrast: R.contrast,
      saturation: R.saturation,
      vignette: R.vignette,
      followClouds: followsClouds(L, R),
      skyShare: skyShare(L),
      look: gradeLook(R.grade),
      lookStrength: 1,
      bloom: R.bloom,
      star: R.star,
      localShadows: R.localShadows,
      localHighlights: R.localHighlights,
      toe: R.toe,
      shoulder: R.shoulder,
      highlightsToWhite: R.highlightsToWhite,
      // the exposure adapting to the view, on top of the one above: not a manual camera's
      adapt: R.adaptExposure && R.exposureMode !== 'manual',
    },
  }
}

/**
 * Whether the exposure follows the physical sky's clouds: where the camera meters the sky's light (a
 * physical camera in auto, or the simple one following the sky), not a manual one, whose meter only
 * reads them.
 */
export function followsClouds(L: Pick<LightingState, 'envSource' | 'exposureFollowsSun'>, R: Pick<RasterOptions, 'exposureMode'>): boolean {
  return L.envSource === 'sky' && (R.exposureMode === 'auto' || (R.exposureMode === 'simple' && L.exposureFollowsSun))
}

/** The White balance slider's range, kelvin: a candle's or a sodium lamp's light to a blue sky's shade. */
export const WHITE_BALANCE_MIN = 2000
export const WHITE_BALANCE_MAX = 10000
export const TINT_MAX = 0.03

/**
 * The sliders and the grade from the topic's tonemap: its look, at its strength, folded into them (one
 * the app sent is the grade at 1, and comes back as it went). A renderer from before protocol 39 has
 * no looks: the grade is left the panel's. The panel's own grade object while it grades alike, so a
 * sync doesn't replace it.
 */
function gradeFromTopic(tonemap: LightingTopic['tonemap'], now: Grade | undefined): Pick<RasterOptions, 'tint' | 'contrast' | 'saturation' | 'vignette'> & { grade?: Grade } {
  const sliders = { tint: tonemap.tint, contrast: tonemap.contrast, saturation: tonemap.saturation, vignette: tonemap.vignette }
  if (tonemap.lookStrength === undefined) return sliders
  const folded = foldLook(sliders, tonemap.look ? readLook(tonemap.look) : null, tonemap.lookStrength)
  return { ...folded, grade: now && sameGrade(now, folded.grade) ? now : folded.grade }
}

/** The renderer's `render.whiteBalance` (protocol 63): the white balance that makes the frame's light grey. */
export interface WhiteBalanceReading {
  found: boolean
  temperature?: number
  tint?: number
  /** The light was past the renderer's range: the nearest edge. */
  clamped?: boolean
}

/**
 * White balance › Auto: the panel's white balance and tint for the renderer's reading, within the
 * sliders' ranges, and whether that range cut it short; null when the frame had nothing to read.
 */
export function autoWhiteBalance(r: WhiteBalanceReading): { patch: Pick<RasterOptions, 'whiteBalance' | 'tint'>; clamped: boolean } | null {
  if (!r.found || typeof r.temperature !== 'number' || typeof r.tint !== 'number' || !Number.isFinite(r.temperature) || !Number.isFinite(r.tint)) return null
  const whiteBalance = Math.min(WHITE_BALANCE_MAX, Math.max(WHITE_BALANCE_MIN, r.temperature))
  const tint = Math.min(TINT_MAX, Math.max(-TINT_MAX, r.tint))
  return { patch: { whiteBalance, tint }, clamped: !!r.clamped || whiteBalance !== r.temperature || tint !== r.tint }
}

/** The light the renderer says the clouds leave the figure, from its lighting topic (1 clear, or from a renderer before protocol 35). */
export function cloudLightOf(topic: unknown): number {
  const v = (topic as Partial<LightingTopic> | null)?.tonemap?.cloudLight
  return typeof v === 'number' && v > 0 ? v : 1
}

export interface TopicValues {
  lighting: Partial<LightingState>
  raster: Partial<RasterOptions>
  /** The HDRI path to remember: a path for an HDR source, null for the studio, undefined to leave it. */
  hdri: string | null | undefined
  loading: boolean
}

/**
 * The topic as panel values; null when it isn't a lighting topic yet. `now`, the panels as they are
 * (and the view's lens): their exposure stays while it is what the renderer has, else the renderer's
 * comes back without the sky's part (sentExposure), so an undo across the sun's moves gives back the
 * slider it had; a manual camera's comes back as its shutter.
 */
export function fromTopic(topic: unknown, now?: { lighting: LightingState; raster: RasterOptions; lens?: { fStop: number } }): TopicValues | null {
  const t = topic as Partial<LightingTopic> | null
  if (!t || typeof t !== 'object' || !t.env || !t.sun || !t.ground || !t.tonemap) return null
  const { env, sun, moon, night, clouds, haze, mix, rain, ground, tonemap } = t
  const sky = {
    envSource: env.source,
    background: env.background,
    sunElevation: sun.elevation,
    sunAzimuth: sun.azimuth,
    sunEnabled: sun.enabled,
    exposureFollowsSun: now?.lighting.exposureFollowsSun ?? true,
    // the moon as it was sent: its place is the clock's, which only the app keeps
    sunTime: now?.lighting.sunTime ?? null,
    sunSeason: now?.lighting.sunSeason ?? defaultLighting.sunSeason,
    moonEnabled: moon?.enabled ?? false,
    moonPhase: moon?.phase ?? now?.lighting.moonPhase ?? defaultLighting.moonPhase,
    nightSky: night?.enabled ?? false,
  }
  const ours = now ? sentExposure(sky, now.raster, now.lens?.fStop) : NaN
  const held = Math.abs(tonemap.exposure - ours) <= 1e-9 * ours
  const manual = !held && now?.raster.exposureMode === 'manual'
  const metering = now && now.raster.exposureMode !== 'simple' ? { ...sky, exposureFollowsSun: true } : sky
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
      ...(env.skyVisibility !== undefined ? { skyVisibility: env.skyVisibility } : {}),
      sunEnabled: sun.enabled,
      sunIntensity: sun.intensity,
      sunAzimuth: sun.azimuth,
      sunElevation: sun.elevation,
      sunColor: sun.color,
      sunShadowSoftness: sun.softness,
      // the moon's switch is the app's: the renderer has it off when it is no physical sky
      ...(moon ? { moonPhase: moon.phase, ...(env.source === 'sky' ? { moonEnabled: moon.enabled } : {}) } : {}),
      // the night's switch is the app's too: off from the renderer when it is no physical sky
      ...(night && env.source === 'sky' ? { nightSky: night.enabled } : {}),
      ...(clouds
        ? {
            cloudCoverage: clouds.coverage,
            cloudThickness: clouds.thickness,
            cloudSeed: clouds.seed,
            cloudType: clouds.type ?? 'cumulus',
            cloudMidCoverage: clouds.mid ?? 0,
            cloudHighCoverage: clouds.high ?? 0,
            cloudDrift: clouds.drift ?? 0,
            cloudDriftFrom: clouds.driftFrom ?? defaultLighting.cloudDriftFrom,
          }
        : {}),
      ...(haze
        ? { hazeEnabled: haze.enabled, hazeVisibility: haze.visibility, hazeGlow: haze.glow, hazeHeight: haze.height ?? 0, hazePatches: haze.patches ?? 0 }
        : {}),
      ...(mix ? { mixKeep: mix.keep, mix: completeMix(mix) } : {}),
      // the rain's rate while off is the app's: the renderer has none
      ...(rain
        ? {
            rainEnabled: rain.rate > 0,
            ...(rain.rate > 0 ? { rainRate: rain.rate } : {}),
            rainWind: rain.wind,
            rainFalling: rain.falling,
          }
        : {}),
    },
    raster: {
      ground: ground.mode,
      // a renderer from before protocol 22 has no water: undefined leaves the panel's
      groundWater: ground.water,
      groundRipples: ground.ripples,
      groundDepth: ground.depth,
      groundWaves: ground.waves,
      toneMap: tonemap.method,
      exposure: held || manual ? now!.raster.exposure : tonemap.exposure / sunExposure(metering),
      ...(manual ? { shutter: (now!.raster.shutter * tonemap.exposure) / ours } : {}),
      whiteBalance: tonemap.temperature,
      ...gradeFromTopic(tonemap, now?.raster.grade),
      // a renderer from before protocol 40 has no bloom: undefined leaves the panel's
      ...(tonemap.bloom !== undefined ? { bloom: tonemap.bloom, star: tonemap.star ?? 0 } : {}),
      // nor, before 41, local exposure
      ...(tonemap.localShadows !== undefined ? { localShadows: tonemap.localShadows, localHighlights: tonemap.localHighlights ?? 0 } : {}),
      // nor, before 43, the Shaped curve's handles
      ...(tonemap.toe !== undefined ? { toe: tonemap.toe, shoulder: tonemap.shoulder ?? 0.5 } : {}),
      // nor, before 63, highlights to white
      ...(tonemap.highlightsToWhite !== undefined ? { highlightsToWhite: tonemap.highlightsToWhite } : {}),
      // nor, before 84, the exposure adapting to the view; and a manual camera keeps the panel's choice,
      // which it does not send
      ...(tonemap.adapt !== undefined && now?.raster.exposureMode !== 'manual' ? { adaptExposure: tonemap.adapt } : {}),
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
    raster: {
      ground: R.ground,
      groundWater: R.groundWater,
      groundRipples: R.groundRipples,
      groundDepth: R.groundDepth,
      groundWaves: R.groundWaves,
      toneMap: R.toneMap,
      exposure: R.exposure,
      exposureMode: R.exposureMode,
      shutter: R.shutter,
      iso: R.iso,
      whiteBalance: R.whiteBalance,
      tint: R.tint,
      contrast: R.contrast,
      saturation: R.saturation,
      vignette: R.vignette,
      grade: R.grade,
      bloom: R.bloom,
      star: R.star,
      localShadows: R.localShadows,
      localHighlights: R.localHighlights,
      adaptExposure: R.adaptExposure,
      toe: R.toe,
      shoulder: R.shoulder,
      highlightsToWhite: R.highlightsToWhite,
    },
  }
}
