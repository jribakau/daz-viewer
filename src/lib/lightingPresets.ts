// Lighting set-ups, each one a whole Lighting panel, in three groups: outdoors (the physical sky at
// a time of day, an overcast HDRI, a stylised night), the studio (the classic one-light portrait
// set-ups, the key being the sun made as wide as a softbox and the built-in studio a dim fill), and
// checks for materials (a hard key, against the light, a furnace). The HDRIs are the samples
// folder's (samples/hdri), found by file name. The person's own set-ups, saved from the panel, are
// kept in the settings (lightPresets) with their HDRI by path.

import { app } from './state/app.svelte'
import { defaultLighting, lookOf, type LightLook, type LightingState, type SavedLightPreset, type Season } from './options'
import { loadHdri } from './actions'
import { TIME_STOPS, stopHour, sunAt } from './sunPath'
import { wrapAzimuth } from './sunDial'
import { widthSoftness } from './native/lighting'

export type PresetGroup = 'Outdoor' | 'Studio' | 'Checks'
export const PRESET_GROUPS: PresetGroup[] = ['Outdoor', 'Studio', 'Checks']

export interface LightingPreset {
  id: string
  label: string
  group: PresetGroup
  /** What the set-up shows, for the menu's tooltip. */
  title: string
  /** Every value of the Light tab (LightLook). */
  lighting: LightLook
  /** A samples HDRI by file name; the environment is then that HDRI. */
  hdri?: string
}

const base = lookOf(defaultLighting)

/** The physical sky with the sun at a stop of the day, standing at `azimuth` around the figure. */
function sky(stop: string, azimuth: number, season: Season = 'summer') {
  const hour = stopHour(TIME_STOPS.find((s) => s.id === stop)!, season)
  return {
    ...base,
    envSource: 'sky' as const,
    background: 'environment' as const,
    sunTime: hour,
    sunSeason: season,
    sunElevation: sunAt(hour, season).elevation,
    sunAzimuth: azimuth,
  }
}

/**
 * A portrait key: the sun as the key light, `width` degrees across as a softbox at arm's length is
 * (a 60 cm box at 1.5 m: 23°), the built-in studio dimmed to a fill, a dark backdrop.
 */
function portrait(azimuth: number, elevation: number, fill: number, backdrop: string, width = 20) {
  return {
    ...base,
    envSource: 'studio' as const,
    envIntensity: fill,
    background: 'color' as const,
    backgroundColor: backdrop,
    sunIntensity: 3,
    sunAzimuth: azimuth,
    sunElevation: elevation,
    sunShadowSoftness: widthSoftness(width),
  }
}

export const LIGHTING_PRESETS: LightingPreset[] = [
  {
    id: 'noon',
    label: 'Clear noon',
    group: 'Outdoor',
    title: 'The physical sky on a summer noon: the sun at its highest, hard short shadows from above',
    lighting: sky('noon', 30),
  },
  {
    id: 'morning',
    label: 'Morning',
    group: 'Outdoor',
    title: 'The physical sky at 9 on a summer morning: clear light from the side and above',
    lighting: sky('morning', 50),
  },
  {
    id: 'golden',
    label: 'Golden hour',
    group: 'Outdoor',
    title: 'The physical sky with the sun 6° up in the evening: warm, low light and long shadows',
    lighting: sky('golden', 70),
  },
  {
    id: 'sunset',
    label: 'Sunset',
    group: 'Outdoor',
    title: "The sun 1° up behind the figure's shoulder: a red rim against a glowing sky",
    lighting: sky('sunset', 130),
  },
  {
    id: 'blue',
    label: 'Blue hour',
    group: 'Outdoor',
    title: 'After sunset, the sun 4° under the horizon: cool sky light and no shadows',
    lighting: sky('blue', 160),
  },
  {
    id: 'cloudy',
    label: 'Broken cloud',
    group: 'Outdoor',
    title: 'The physical sky on a summer afternoon with cumulus over half of it: the light dims and softens as a cloud crosses the sun',
    lighting: { ...sky('afternoon', 40), cloudCoverage: 0.5 },
  },
  {
    id: 'shade',
    label: 'Open shade',
    group: 'Outdoor',
    title: "The summer afternoon sky's light without the sun, as in a building's shadow: soft, cool and even",
    lighting: { ...sky('afternoon', 40), sunEnabled: false },
  },
  {
    id: 'overcast',
    label: 'Overcast',
    group: 'Outdoor',
    title: 'Soft daylight from a cloudy sky, no sun: skin tone and diffuse colour',
    hdri: 'kloofendal_48d_partly_cloudy_puresky_2k.hdr',
    lighting: { ...base, envSource: 'hdr', envIntensity: 1, background: 'environment', sunEnabled: false },
  },
  {
    id: 'moonlight',
    label: 'Moonlight',
    group: 'Outdoor',
    title: "Stylised night, not the physical sky's: a dim, cold key from the moon and a dark blue fill",
    lighting: {
      ...base,
      envSource: 'plain',
      plainColor: '#141c2e',
      envIntensity: 1,
      background: 'color',
      backgroundColor: '#05070c',
      sunIntensity: 0.6,
      sunColor: '#a9bdff',
      sunAzimuth: -50,
      sunElevation: 35,
      sunShadowSoftness: 1,
    },
  },
  {
    id: 'studio',
    label: 'Studio',
    group: 'Studio',
    title: "The app's default: the built-in studio and a softbox key from the front right",
    lighting: { ...base },
  },
  {
    id: 'photostudio',
    label: 'Photo studio',
    group: 'Studio',
    title: 'A real studio with softboxes, blurred behind: an everyday portrait',
    hdri: 'brown_photostudio_02_2k.hdr',
    lighting: { ...base, envSource: 'hdr', envIntensity: 1, background: 'blurred', backgroundBlur: 0.3, sunEnabled: false },
  },
  {
    id: 'rembrandt',
    label: 'Rembrandt',
    group: 'Studio',
    title: 'The key 45° to the side and 40° up, a dim fill: a lit triangle on the shadowed cheek',
    lighting: portrait(-45, 40, 0.35, '#1b1d21'),
  },
  {
    id: 'loop',
    label: 'Loop',
    group: 'Studio',
    title: "The key 30° to the side and a little up: the nose's shadow loops down toward the cheek",
    lighting: portrait(-30, 30, 0.5, '#202226'),
  },
  {
    id: 'split',
    label: 'Split',
    group: 'Studio',
    title: 'The key straight to the side: one half of the face lit, the other in shadow',
    lighting: portrait(-90, 10, 0.15, '#121315', 12),
  },
  {
    id: 'butterfly',
    label: 'Butterfly',
    group: 'Studio',
    title: 'The key high in front: a small shadow under the nose, the cheekbones drawn out',
    lighting: portrait(0, 50, 0.5, '#202226'),
  },
  {
    id: 'key',
    label: 'Key light, dark',
    group: 'Checks',
    title: 'One hard sun from the front left in a near-black room: highlights, coats and gloss maps',
    lighting: {
      ...base,
      envSource: 'plain',
      plainColor: '#101010',
      envIntensity: 1,
      background: 'color',
      backgroundColor: '#0b0c0e',
      sunIntensity: 4,
      sunAzimuth: -40,
      sunElevation: 25,
      sunShadowSoftness: 1.5,
    },
  },
  {
    id: 'rim',
    label: 'Backlit',
    group: 'Checks',
    title: 'The sun low behind the figure: light through ears, fingers and thin cloth',
    lighting: {
      ...base,
      envSource: 'plain',
      plainColor: '#1c1e22',
      envIntensity: 1,
      background: 'color',
      backgroundColor: '#16181c',
      sunIntensity: 5,
      sunAzimuth: 180,
      sunElevation: 12,
      sunShadowSoftness: 2,
    },
  },
  {
    id: 'furnace',
    label: 'White furnace',
    group: 'Checks',
    title: 'Uniform white light, no sun: a surface that neither gains nor loses energy fades into the background',
    lighting: {
      ...base,
      envSource: 'plain',
      plainColor: '#ffffff',
      envIntensity: 1,
      background: 'color',
      backgroundColor: '#ffffff',
      sunEnabled: false,
    },
  },
]

const slashes = (path: string) => path.replace(/\\/g, '/').toLowerCase()
const fileName = (path: string) => slashes(path).split('/').pop()!

/**
 * Puts a set-up on the Light tab: a built-in preset by its id, or one the person saved
 * (`saved.id`). Whether exposure follows the sky stays as it is: that is the camera's. A built-in's
 * HDRI that isn't in the samples folder leaves the environment as it is, with a notice.
 */
export function applyLightingPreset(id: string) {
  const p = LIGHTING_PRESETS.find((x) => x.id === id)
  const saved = p ? undefined : app.settings.lightPresets.find((x) => x.id === id)
  if (!p && !saved) return
  const look = (p ?? saved)!.lighting
  const label = p ? p.label : saved!.name
  app.lightingPreset = id
  if (look.envSource !== 'hdr') {
    if (look.envSource === 'studio') app.updateSettings({ hdri: null })
    app.setLighting({ ...look })
    return
  }
  const want = p?.hdri ?? saved!.hdri
  const hdri = p ? app.hdris.find((h) => fileName(h.path) === want!.toLowerCase())?.path : (saved!.hdri ?? undefined)
  const { envSource: _, ...rest } = look
  app.setLighting(rest)
  if (hdri) loadHdri(hdri)
  else app.notify(`${label}: ${want ? `${want} isn't in the samples folder` : 'it has no HDRI'}, so the environment stays as it was`, 'warn', 9000)
}

const near = (a: number, b: number) => Math.abs(a - b) <= 1e-3 + 1e-4 * Math.abs(b)
const sameColour = (a: string, b: string) => a.toLowerCase() === b.toLowerCase()

/**
 * Whether the Light tab is at a set-up, judged on what shows: the rotation of an environment the
 * sky ignores, the colour of a background not in use or a sun that is off don't count. `hdri`, the
 * environment's path; `want`, the set-up's HDRI (a built-in's by file name, a saved one's by path).
 */
export function lookMatches(look: LightLook, want: string | null | undefined, L: LightingState, hdri: string | null): boolean {
  if (look.envSource !== L.envSource || look.background !== L.background || look.sunEnabled !== L.sunEnabled || !near(L.envIntensity, look.envIntensity)) return false
  const sky = look.envSource === 'sky'
  if (look.envSource === 'hdr' && !(want && hdri && (/[\\/]/.test(want) ? slashes(want) === slashes(hdri) : fileName(hdri) === want.toLowerCase()))) return false
  if (look.envSource === 'plain' && !sameColour(look.plainColor, L.plainColor)) return false
  if (!sky && !near(L.envRotation, look.envRotation)) return false
  if (look.background === 'color' && !sameColour(look.backgroundColor, L.backgroundColor)) return false
  if (look.background === 'blurred' && !near(L.backgroundBlur, look.backgroundBlur)) return false
  // under the sky the sun's place sets the sky's light, the sun on or off
  if (sky || look.sunEnabled) {
    if (Math.abs(wrapAzimuth(L.sunAzimuth - look.sunAzimuth)) > 0.05 || !near(L.sunElevation, look.sunElevation)) return false
  }
  if (sky && look.sunSeason !== L.sunSeason) return false
  // how milky the sky's air is (a set-up from before it has the atmosphere's own)
  if (sky && !near(L.skyVisibility, look.skyVisibility ?? 0)) return false
  // the clouds are the sky's; the low tier's kind and depth count where it has any, the arrangement
  // where any tier has
  if (sky && (!near(L.cloudCoverage, look.cloudCoverage) || !near(L.cloudMidCoverage, look.cloudMidCoverage) || !near(L.cloudHighCoverage, look.cloudHighCoverage)))
    return false
  if (sky && look.cloudCoverage > 0 && (!near(L.cloudThickness, look.cloudThickness) || L.cloudType !== look.cloudType)) return false
  if (sky && look.cloudCoverage + look.cloudMidCoverage + look.cloudHighCoverage > 0 && L.cloudSeed !== look.cloudSeed) return false
  if (look.sunEnabled) {
    if (!near(L.sunIntensity, look.sunIntensity)) return false
    if (!sky && (!sameColour(look.sunColor, L.sunColor) || !near(L.sunShadowSoftness, look.sunShadowSoftness))) return false
  }
  return true
}

/** The set-up the Light tab is at, a built-in's id or a saved one's, the person's first; null for none. */
export function activePreset(L: LightingState, hdri: string | null, saved: readonly SavedLightPreset[]): string | null {
  const mine = saved.find((p) => lookMatches(p.lighting, p.hdri, L, hdri))
  if (mine) return mine.id
  return LIGHTING_PRESETS.find((p) => lookMatches(p.lighting, p.hdri, L, hdri))?.id ?? null
}

/** A set-up's name, built-in or saved; null when it is gone. */
export function presetName(id: string): string | null {
  return LIGHTING_PRESETS.find((p) => p.id === id)?.label ?? app.settings.lightPresets.find((p) => p.id === id)?.name ?? null
}

/**
 * Saves the Light tab as a set-up of the person's, under a name; one of the same name (any case) is
 * replaced in its place. Returns its id.
 */
export function saveLightingPreset(name: string): string {
  const list = app.settings.lightPresets
  const same = list.find((p) => p.name.trim().toLowerCase() === name.trim().toLowerCase())
  const preset: SavedLightPreset = {
    id: same?.id ?? `saved:${Date.now().toString(36)}${Math.random().toString(36).slice(2, 6)}`,
    name: name.trim(),
    lighting: lookOf(app.lighting),
    hdri: app.lighting.envSource === 'hdr' ? app.settings.hdri : null,
  }
  app.updateSettings({ lightPresets: same ? list.map((p) => (p === same ? preset : p)) : [...list, preset] })
  app.lightingPreset = preset.id
  return preset.id
}

/** Deletes a saved set-up. */
export function deleteLightingPreset(id: string) {
  app.updateSettings({ lightPresets: app.settings.lightPresets.filter((p) => p.id !== id) })
  if (app.lightingPreset === id) app.lightingPreset = null
}
