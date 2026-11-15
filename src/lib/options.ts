// What the panels set and the settings file keeps: the Light tab, the ground and the camera's
// exposure and tone, the viewport's display and the Camera tab's lens. The renderer takes them through `lighting.set`,
// `view.set` and `camera.set` (native/lighting.ts, state/native.svelte.ts).
import type { Rgb } from './color'
import { defaultFrame, type FrameOptions } from './frame'
import { neutralMix, type LightMix } from './lightMix'


export type BackgroundMode = 'environment' | 'blurred' | 'color'
/** Where the environment comes from: the built-in studio, an HDRI, the physical sky, a plain colour or none. */
export type EnvSource = 'studio' | 'hdr' | 'sky' | 'plain' | 'none'
/** The season the physical sky's clock puts the sun's arc in (sunPath.ts). */
export type Season = 'summer' | 'equinox' | 'winter'

export interface LightingState {
  envSource: EnvSource
  envName: string
  /** The plain-colour environment. */
  plainColor: string
  envIntensity: number
  envRotation: number // degrees
  background: BackgroundMode
  backgroundColor: string
  backgroundBlur: number
  sunEnabled: boolean
  sunIntensity: number
  sunAzimuth: number // degrees
  sunElevation: number // degrees
  sunColor: string
  sunShadowSoftness: number
  /** The physical sky's clock: the sun-time hour the sun's elevation comes at, null when it never does in the season (sunPath.ts). */
  sunTime: number | null
  sunSeason: Season
  /**
   * The physical sky's moon (protocol 71): shown, and its phase, 0 new, 0.25 first quarter, 0.5 full,
   * 0.75 last quarter. Where it stands follows from the clock (sunPath.ts moonAt); at night, when its
   * light beats the twilight's, it is the sky's light.
   */
  moonEnabled: boolean
  moonPhase: number
  /** The physical sky's stars, the Milky Way and the air's own glow (protocol 72), turned by the clock: what a night without a moon is lit by. */
  nightSky: boolean
  /** Under the physical sky, exposure opens up as the light goes (the sun going down, or off), and the Exposure slider is set on top of that. */
  exposureFollowsSun: boolean
  /**
   * The physical sky's clouds, in three tiers over one another as cloud cover is reported: the low
   * tier's share of the land it shades (0 clear, 1 overcast), its kind and depth in km; the mid
   * tier's altocumulus and the high tier's cirrus, each its own cover (cirrus: the share of the sky
   * it veils); and which arrangement of them all.
   */
  cloudCoverage: number
  cloudThickness: number
  cloudSeed: number
  cloudType: CloudType
  cloudMidCoverage: number
  cloudHighCoverage: number
  /**
   * The wind the clouds drift on, all tiers alike (protocol 68): km/h over the land, 0 they hold
   * still, and where it blows from, degrees, an azimuth as the sun's. While they drift the view stays
   * a moving one and no refined still is made.
   */
  cloudDrift: number
  cloudDriftFrom: number
  /**
   * How far one sees through the physical sky's air, km (protocol 65, the renderer's
   * sky_visibility.hpp): a dark object that far keeps 2% of its contrast. 0 is the atmosphere as it
   * is, about 49 km, a clear day; a summer haze is 10 to 20, under 5 a mist. Hazier air whitens the
   * horizon, widens the glow round the sun, dims it and veils the far land, all as one.
   */
  skyVisibility: number
  /**
   * A thin haze in the air, lit by every light of the scene, under any environment: whether it is on,
   * its visibility in metres (where it leaves 2% of a dark object's contrast) and its glow, how much it
   * scatters forward, the halo round a light seen through it (Henyey-Greenstein g, 0 to 0.9). Uneven
   * (protocol 38): the height in metres it thins over above the floor (0: even through the height),
   * the visibility then being the floor's, and how patchy it is, 0 to 1.
   */
  hazeEnabled: boolean
  hazeVisibility: number
  hazeGlow: number
  hazeHeight: number
  hazePatches: number
  /**
   * Rain falling in the air (protocol 73): on or not, how hard (mm/h: 1 a drizzle, 2.5 light, 7.5
   * heavy, 50 a downpour), the wind at the ground that slants it (m/s; from where the clouds' wind
   * blows from), and whether the drops fall in the view or hold still. Each drop a streak its fall
   * makes over the camera's shutter. Like the haze, the scene's weather: a preset leaves it.
   */
  rainEnabled: boolean
  rainRate: number
  rainWind: number
  rainFalling: boolean
  /**
   * The light mix (protocol 79, lightMix.ts): each group of lights switched, made brighter or dimmer by
   * stops and tinted as a whole. `mixKeep`: a still keeps each group's light apart, so a change shows on
   * a finished still at once with nothing rendered again; off, it starts the still again. Like the haze,
   * the scene's: a preset leaves it.
   */
  mix: LightMix
  mixKeep: boolean
}

/** The low tier's kinds of cloud (the renderer's CLOUD_TYPE_* below CLOUD_LOW_TYPE_COUNT). */
export type CloudType = 'cumulus' | 'stratocumulus' | 'stratus'

/** Each low kind's depth from base to tops, in km, as it is put on: the renderer's cloudDefaultThickness. */
export const CLOUD_TYPE_THICKNESS: Record<CloudType, number> = { cumulus: 1.45, stratocumulus: 0.6, stratus: 0.4 }

/**
 * Lighting kept from before the tiers: altocumulus was a kind of the one tier there was (protocol 33),
 * and is the mid tier's now, at the cover it had.
 */
export function cloudsFromBefore<T extends Record<string, unknown>>(light: T): T {
  if (light.cloudType !== 'altocumulus') return light
  const cover = typeof light.cloudCoverage === 'number' ? light.cloudCoverage : 0
  return { ...light, cloudType: 'cumulus', cloudThickness: CLOUD_TYPE_THICKNESS.cumulus, cloudCoverage: 0, cloudMidCoverage: cover }
}

export const defaultLighting: LightingState = {
  envSource: 'studio',
  envName: 'Studio (built-in)',
  plainColor: '#808080',
  envIntensity: 1,
  envRotation: 0,
  background: 'blurred',
  backgroundColor: '#2a2d33',
  backgroundBlur: 0.35,
  sunEnabled: true,
  sunIntensity: 2.2,
  sunAzimuth: 35,
  sunElevation: 50,
  sunColor: '#fff4e6',
  // 20°, a softbox at arm's length, as the portrait presets' key (lighting.ts sunWidth); the
  // physical sky sets its own sun's size
  sunShadowSoftness: 20 / 0.15,
  sunTime: null,
  sunSeason: 'summer',
  moonEnabled: true,
  moonPhase: 0.5,
  nightSky: true,
  exposureFollowsSun: true,
  cloudCoverage: 0,
  cloudThickness: 1.45,
  cloudSeed: 0,
  cloudType: 'cumulus',
  cloudMidCoverage: 0,
  cloudHighCoverage: 0,
  cloudDrift: 0,
  cloudDriftFrom: 90,
  skyVisibility: 0,
  hazeEnabled: false,
  hazeVisibility: 100,
  hazeGlow: 0.7,
  hazeHeight: 0,
  hazePatches: 0,
  rainEnabled: false,
  rainRate: 5,
  rainWind: 2,
  rainFalling: true,
  mix: neutralMix(),
  mixKeep: false,
}

/** The haze of a lighting state: the scene's air, which a set-up put on from the presets leaves as it is. */
export const HAZE_KEYS = ['hazeEnabled', 'hazeVisibility', 'hazeGlow', 'hazeHeight', 'hazePatches'] as const
/** The rain's, the scene's weather as the haze is: a preset leaves them. */
export const RAIN_KEYS = ['rainEnabled', 'rainRate', 'rainWind', 'rainFalling'] as const
/** The light mix's, the scene's as they are: a preset leaves them. */
export const MIX_KEYS = ['mix', 'mixKeep'] as const

/**
 * A lighting set-up as a preset keeps it: the Light tab's values, without the environment's name
 * (the renderer reports it), whether exposure follows the sky (the camera's, Camera › Exposure) or
 * the haze (the scene's air, HAZE_KEYS), the rain (RAIN_KEYS) or the light mix (MIX_KEYS).
 */
export type LightLook = Omit<LightingState, 'envName' | 'exposureFollowsSun' | (typeof HAZE_KEYS)[number] | (typeof RAIN_KEYS)[number] | (typeof MIX_KEYS)[number]>

/** The look of a lighting state. */
export function lookOf(L: LightingState): LightLook {
  const {
    envName: _name,
    exposureFollowsSun: _follows,
    hazeEnabled: _haze,
    hazeVisibility: _visibility,
    hazeGlow: _glow,
    hazeHeight: _height,
    hazePatches: _patches,
    rainEnabled: _rain,
    rainRate: _rate,
    rainWind: _wind,
    rainFalling: _falling,
    mix: _mix,
    mixKeep: _mixKeep,
    ...look
  } = L
  return look
}

/** A set-up the person saved from the Light tab's presets: its HDRI by path, when the environment is one. */
export interface SavedLightPreset {
  id: string
  name: string
  lighting: LightLook
  hdri: string | null
}

/** `shaped`: a filmic curve with a toe and a shoulder to set (RasterOptions toe, shoulder; protocol 43). */
export type ToneMap = 'aces' | 'agx' | 'neutral' | 'filmic' | 'shaped'

/**
 * How exposure is set: `simple`, the Exposure slider (times the physical sky's meter); a physical
 * camera, its aperture the lens's f-stop: `auto` picks the shutter from the meter (aperture
 * priority), `manual` takes the shutter and ISO as they are (camera.ts).
 */
export type ExposureMode = 'simple' | 'auto' | 'manual'

/** The kinds of backdrop the renderer plants (fv_backdrop.hpp). */
export type BackdropKind = 'none' | 'meadow' | 'forest' | 'planet'

/**
 * The backdrop: what stands around the scene out to the horizon (the World tab), planted by the
 * renderer from the plants the app downloads (native/backdropKit.svelte.ts). A state of its own, the
 * renderer's `backdrop.set` (protocol 70; native/backdrop.ts); until then it was among the raster
 * options, as `backdrop`, `backdropSeed` and so on, which saved settings and scene files are still
 * read from. A `planet` (protocol 75) is not land round the scene but a small world under it, bare
 * for now, which needs no plants.
 */
export interface BackdropOptions {
  /** Nothing, a meadow with firs round it, a glade in a fir forest, or a small planet. Its own ground takes the floor's place. */
  kind: BackdropKind
  /** Which one: its hills, and where each plant stands. */
  seed: number
  /** Metres across the thick grass, round the scene and round wherever the camera stands. */
  size: number
  /** How thickly it is planted: 1 as designed. */
  density: number
  /** How much the ground rolls and rises to the horizon: 0 flat. */
  relief: number
  /** How many metres of air each metre of its land counts for under the sky, the haze of its distance: 1 none but the air's own. */
  air: number
  /** Grown firs among the near woods' young ones, from plants downloaded only for it. */
  mature: boolean
  /**
   * The wind at the treetops, km/h, 0 still, in which its trees, saplings and bushes sway and its
   * water's waves travel, a planet's sea and lakes too (the view stays a moving one while they do),
   * and where it blows from: degrees, an azimuth as the sun's.
   */
  wind: number
  windFrom: number
  /** A planet's radius, km: its horizon is nearer the smaller it is. */
  radius: number
  /** The share of a planet's surface under the sea, 0 none. */
  sea: number
  /** How a planet's sea runs, 0 still to 1: its swell and the ripples on it (protocol 80). */
  waves: number
  /**
   * What people left on a planet (protocol 82): places, the roads between them, things by the roads
   * and alone in the land. 1 as their catalogue has it, more or fewer by it, 0 none.
   */
  places: number
  /**
   * Which planet it is, when it is one an author made (protocol 83): the id of a planet file, '' a
   * seed's own. Its radius, sea, hills and arrangement are then the file's.
   */
  planet: string
  /** The other bodies in a planet's sky, at most four (protocol 78). */
  bodies: BackdropBody[]
}

/** What a body in a planet's sky is made of: rock with plains and highlands, or banded gas. */
export type BodyKind = 'rock' | 'gas'

/**
 * A moon or a planet in a planet's sky: a sphere where it is, lit by the sun. Its radius and its
 * distance from the figures, km; where the figures see it, degrees as the sun's angles; what it
 * reflects, "#rrggbb".
 */
export interface BackdropBody {
  radius: number
  distance: number
  azimuth: number
  elevation: number
  color: string
  kind: BodyKind
}

/** A new body: a moon 150 km off, five times the size of ours in the sky. */
export const defaultBody: BackdropBody = { radius: 3.5, distance: 150, azimuth: -60, elevation: 30, color: '#9a958e', kind: 'rock' }

export const defaultBackdrop: BackdropOptions = {
  kind: 'none',
  seed: 1,
  size: 60,
  density: 1,
  relief: 1,
  air: 6,
  mature: false,
  wind: 0,
  windFrom: 90,
  radius: 20,
  sea: 0.55,
  waves: 0.5,
  places: 1,
  planet: '',
  bodies: [{ ...defaultBody }],
}

/**
 * The ground's plane, and how the camera takes the light. Named for the Real-time view it also set until
 * 2026-11-02 (its shadow map went with it): the settings file and scene files keep the `raster` key.
 */
export interface RasterOptions {
  /** Under the figures: a lit floor, a body of water over it, a shadow catcher over the background, or none. */
  ground: 'floor' | 'water' | 'catcher' | 'off'
  /** Water on the floor: 0 dry, damp all over by 0.5, puddles from 0.3, 1 a sheet of it. */
  groundWater: number
  /** How rippled the water's surface is, on the floor or in water: 0 still, a mirror, to 1. */
  groundRipples: number
  /** How deep the water stands over the floor in water, metres. */
  groundDepth: number
  /** The water's waves: 0 still to 1 gentle. */
  groundWaves: number
  toneMap: ToneMap
  /** A multiplier: the simple exposure, or the physical camera's compensation in auto. */
  exposure: number
  exposureMode: ExposureMode
  /** The physical camera's shutter time in manual, seconds, and its ISO. */
  shutter: number
  iso: number
  /** The camera's white balance: the colour temperature of light that comes out white, kelvin (6500 neutral). */
  whiteBalance: number
  /** Green (below 0) to magenta (above), the renderer's Δuv off the daylight locus: ±0.03. */
  tint: number
  /** Around mid-grey after the tone curve: 1 as it is. */
  contrast: number
  saturation: number
  /** How much the corners darken: 0 none, 0.5 to black. */
  vignette: number
  /**
   * The rest of the grade, the Image section's grouped sliders past these (warmth, vibrance, tone,
   * colour balance, split toning, black and white, texture, the cheap camera): the identity at
   * identityGrade. A look (View › Look) is a preset of these and of contrast, saturation and vignette.
   */
  grade: Grade
  /**
   * Bloom (protocol 40): the share of the frame's light a lens's glow takes from each pixel and spreads
   * round it, 0 none to 0.25, so a lamp seen head-on glows and the rest of the frame barely changes;
   * and of that glow the share drawn as a star across the aperture's blades (none with a round one).
   */
  bloom: number
  star: number
  /**
   * Local exposure (protocol 41), 0 none to 1 each: how far dark regions of the frame are lifted and
   * bright ones held back toward mid grey, region by region (a region ends where the light jumps), so
   * a figure in a dark room and the lamp beside her both read. Mid-tones within a stop of mid grey
   * stay; texture and detail inside a region keep their contrast.
   */
  localShadows: number
  localHighlights: number
  /**
   * The exposure adapts to the view (protocol 84): metered from the frame, it opens up for a dark view
   * and closes down for a bright one, eased over a second or so as an eye takes to a dark room, on top
   * of the exposure set here. Simple and Auto only: Manual is the camera as you set it.
   */
  adaptExposure: boolean
  /**
   * The Shaped tone curve's handles (protocol 43), 0 to 1 each, read only with `toneMap` 'shaped':
   * how deep the shadows go (0 open, 1 crushed) and how early and gently the highlights roll off into
   * white (0 late, about as Khronos Neutral's; 1 early and gently). Mid grey stays where Neutral puts it.
   */
  toe: number
  shoulder: number
  /**
   * How fast a bright colour goes white as Khronos Neutral or Shaped compresses it (protocol 63), 0 to
   * 1: 0 keeps a lamp's or a neon tube's colour to the top, 0.5 Khronos's own rate, 1 burns it out
   * white as a sensor does. The other curves have their own.
   */
  highlightsToWhite: number
}

/**
 * A look: the renderer's grade over the Image sliders (protocol 39), and the form a look preset
 * (View › Look, built-in or saved) is kept in: as a preset, its contrast, saturation and vignette are
 * the sliders' values and the rest the raster's `grade` (imageLooks.ts lookValues); its tint is
 * not a preset's. The app sends the raster's grade as the renderer's look, at full strength
 * (imageLooks.ts gradeLook). Every value is the identity at its default (identityLook); the renderer
 * puts it together with the sliders (fv_lighting.cpp grade) and grades in that order after the
 * tone curve: contrast, saturation, black and white, vibrance, shadows/midtones/highlights, lift,
 * gamma and gain, split toning, posterising, vignette, grain. On sRGB values, as a colourist's tools.
 * A look can also be a cheap camera's picture (the Footage looks): its lens bends the image and
 * fringes its colours before the tone curve, its sensor clips the highlights in the curve's place,
 * and its noise comes last.
 */
export interface ImageLook {
  id: string
  name: string
  /** Mireds the white balance moves the picture warmer (below 0 cooler): 20 is a warm filter. */
  warmth: number
  /** Added to the tint: Δuv, ±0.03. */
  tint: number
  /** Multiplying the sliders'. */
  contrast: number
  saturation: number
  /** Saturates what is muted more than what is already strong: -1 to 1. */
  vibrance: number
  /** Added to the slider's. */
  vignette: number
  /** Brighten (above 0) or darken the shadows, midtones and highlights: -1 to 1. */
  shadows: number
  midtones: number
  highlights: number
  /** A channel each: added to the shadows (fading out at white), -0.5 to 0.5. */
  lift: Rgb
  /** Above 1 lighter midtones: 0.2 to 5. */
  gamma: Rgb
  /** Scaling everything, white most: 0 to 2. */
  gain: Rgb
  /** Split toning: the shadows' and the highlights' multipliers, 0 to 2, and where they meet (-0.5 to 0.5). */
  shadowTint: Rgb
  highlightTint: Rgb
  splitBalance: number
  /** 0 colour to 1 black and white, through `monoMix`: the weights of linear R, G, B, a colour filter's. */
  mono: number
  monoMix: Rgb
  /** Levels a channel (under 2 none), and how much of the posterised image. */
  posterize: number
  posterizeMix: number
  /** Film grain: 0 none to 1 heavy. */
  grain: number
  /**
   * A cheap wide lens, 0 to 1 each: `bend`, barrel distortion (the middle larger, straight lines
   * bowed; 1 a fisheye action camera's), and `fringe`, colours split toward the corners. The bend
   * is not drawn while something is drawn over the picture (the selection's outline, the grid, the
   * gizmo), which would sit beside what it marks.
   */
  bend: number
  fringe: number
  /**
   * A small sensor, 0 to 1 each: `clip`, how much of the tone curve's highlights give way to ones
   * that clip a channel at a time, and `noise`, noise that is strongest in the shadows and coloured.
   */
  clip: number
  noise: number
}

export const identityLook: ImageLook = {
  id: '',
  name: '',
  warmth: 0,
  tint: 0,
  contrast: 1,
  saturation: 1,
  vibrance: 0,
  vignette: 0,
  shadows: 0,
  midtones: 0,
  highlights: 0,
  lift: [0, 0, 0],
  gamma: [1, 1, 1],
  gain: [1, 1, 1],
  shadowTint: [1, 1, 1],
  highlightTint: [1, 1, 1],
  splitBalance: 0,
  mono: 0,
  monoMix: [0.2126, 0.7152, 0.0722],
  posterize: 0,
  posterizeMix: 1,
  grain: 0,
  bend: 0,
  fringe: 0,
  clip: 0,
  noise: 0,
}

/** The raster's grade past the basic sliders: a look's values but its name and the sliders' own. */
export type Grade = Omit<ImageLook, 'id' | 'name' | 'tint' | 'contrast' | 'saturation' | 'vignette'>

const { id: _id, name: _name, tint: _tint, contrast: _contrast, saturation: _saturation, vignette: _vignette, ...gradeIdentity } = identityLook
export const identityGrade: Grade = gradeIdentity

export const defaultRaster: RasterOptions = {
  ground: 'floor',
  groundWater: 0,
  groundRipples: 0.25,
  // knee-deep on a figure
  groundDepth: 0.5,
  groundWaves: 0.4,
  // hue-preserving: ACES's per-channel curve turns bright skin salmon as red clips first
  toneMap: 'neutral',
  exposure: 1,
  exposureMode: 'simple',
  shutter: 1 / 250,
  iso: 100,
  whiteBalance: 6500,
  tint: 0,
  contrast: 1,
  saturation: 1,
  vignette: 0,
  grade: identityGrade,
  bloom: 0,
  star: 0,
  localShadows: 0,
  localHighlights: 0,
  adaptExposure: false,
  toe: 0.5,
  shoulder: 0.5,
  highlightsToWhite: 0.5,
}

export type DisplayMode = 'shaded' | 'clay' | 'wireframe' | 'normals' | 'exposure' | 'material' | 'object' | 'density' | 'facing' | 'time' | 'samples'

export type ViewName = 'front' | 'back' | 'left' | 'right' | 'top' | 'bottom' | 'threeQuarter'

export interface ViewOptions {
  /** How the view draws surfaces: shaded, or as clay, wire or normals, or the shaded image's exposure in false colour;
   * or a check: a colour for each material or each part of a prop, the mesh's triangle size, where a bump turns away,
   * or how long each pixel took the GPU. */
  display: DisplayMode
  grid: boolean
  /** Axis gizmo in the viewport corner (UI only). */
  gizmo: boolean
  /** Line markers for the props without a mesh: camera frustums, lights. */
  helpers: boolean
  /** Frame rate, CPU and GPU time, input latency and GPU memory over the viewport (UI only). */
  stats: boolean
  /** Those stats' table of CPU and GPU time per renderer function (UI only). */
  statsFunctions: boolean
  /** The aspect ratio the view is composed for, and how the viewport shows it (lib/frame.ts). */
  frame: FrameOptions
  /** The gizmo's handles along the world's axes, or the selected prop's own (the viewport bar's World and Local, X). */
  space: 'world' | 'local'
  /** The gizmo goes in whole steps of `snapSteps` from where a drag starts (Shift+X); the arrow keys nudge by its move step. */
  snap: boolean
  /** metres, degrees, and scale */
  snapSteps: { move: number; rotate: number; scale: number }
}

export const defaultView: ViewOptions = {
  display: 'shaded',
  grid: false,
  gizmo: true,
  helpers: true,
  stats: false,
  statsFunctions: false,
  frame: { ...defaultFrame },
  space: 'world',
  snap: false,
  snapSteps: { move: 0.1, rotate: 15, scale: 0.1 },
}

/** view.set's space and snap, as the view settings have them. */
export const gizmoView = (v: ViewOptions) => ({ space: v.space, snap: v.snap ? v.snapSteps : null })

export interface CameraOptions {
  /** Lens focal length in mm, with a 35 mm film gauge across the viewport's long edge. */
  focalLength: number
  /** Depth of field in RTX. */
  dof: boolean
  fStop: number
  /** 'target' keeps the orbit target in focus; 'manual' uses `focusDistance`. */
  focusMode: 'target' | 'manual'
  /** Metres from the camera, for manual focus. */
  focusDistance: number
  /** Aperture blades: 0 a round aperture, else 3 to 16 straight blades (the bokeh's shape in RTX). */
  blades: number
  /** Degrees, the first blade's corner from the camera's right toward its up. */
  bladeRotation: number
  /**
   * A flash on the camera: 0 none, else its strength in a spot light's units (20 lights a figure
   * 2.5 m away about as the built-in studio does). A hard white light from just above the lens.
   */
  flash: number
}

export const defaultCamera: CameraOptions = {
  focalLength: 40,
  dof: false,
  fStop: 2.8,
  focusMode: 'target',
  focusDistance: 3,
  blades: 0,
  bladeRotation: 0,
  flash: 0,
}

type Vec3 = readonly [number, number, number]

/**
 * A camera's orientation as an [x, y, z, w] quaternion, from where it is, what it looks at and its
 * up (a camera looks down its -Z).
 */
export function quatFromLookAt(position: Vec3, target: Vec3, up: Vec3): [number, number, number, number] {
  const sub = (a: Vec3, b: Vec3): [number, number, number] => [a[0] - b[0], a[1] - b[1], a[2] - b[2]]
  const cross = (a: Vec3, b: Vec3): [number, number, number] => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
  const len = (a: Vec3) => Math.hypot(a[0], a[1], a[2])
  const norm = (a: Vec3): [number, number, number] => {
    const l = len(a)
    return l === 0 ? [0, 0, 0] : [a[0] / l, a[1] / l, a[2] / l]
  }
  let z = sub(position, target)
  // eye and target in one place: look down -Z
  if (len(z) === 0) z = [z[0], z[1], 1]
  z = norm(z)
  let x = cross(up, z)
  // up parallel to the view: nudge the view off it
  if (len(x) === 0) {
    if (Math.abs(up[2]) === 1) z = [z[0] + 0.0001, z[1], z[2]]
    else z = [z[0], z[1], z[2] + 0.0001]
    z = norm(z)
    x = cross(up, z)
  }
  x = norm(x)
  const y = cross(z, x)
  const [m11, m12, m13] = [x[0], y[0], z[0]]
  const [m21, m22, m23] = [x[1], y[1], z[1]]
  const [m31, m32, m33] = [x[2], y[2], z[2]]
  const trace = m11 + m22 + m33
  if (trace > 0) {
    const s = 0.5 / Math.sqrt(trace + 1)
    return [(m32 - m23) * s, (m13 - m31) * s, (m21 - m12) * s, 0.25 / s]
  }
  if (m11 > m22 && m11 > m33) {
    const s = 2 * Math.sqrt(1 + m11 - m22 - m33)
    return [0.25 * s, (m12 + m21) / s, (m13 + m31) / s, (m32 - m23) / s]
  }
  if (m22 > m33) {
    const s = 2 * Math.sqrt(1 + m22 - m11 - m33)
    return [(m12 + m21) / s, 0.25 * s, (m23 + m32) / s, (m13 - m31) / s]
  }
  const s = 2 * Math.sqrt(1 + m33 - m11 - m22)
  return [(m13 + m31) / s, (m23 + m32) / s, 0.25 * s, (m21 - m12) / s]
}

/** Vertical field of view in degrees for a focal length, given the viewport aspect (w / h). */
export function fovForFocalLength(mm: number, aspect: number): number {
  // a 35 mm film gauge fitted to the long edge
  const filmHeight = 35 / Math.max(aspect, 1)
  return (2 * Math.atan(filmHeight / 2 / mm) * 180) / Math.PI
}
