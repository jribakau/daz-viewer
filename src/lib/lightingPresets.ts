// Lighting set-ups for looking at materials: each one a whole Lighting panel, so a surface can be
// seen under a hard key, against the light, under soft daylight and in a furnace without
// rebuilding the scene. The HDRIs are the samples folder's (samples/hdri), found by file name.

import { app } from './state/app.svelte'
import { defaultLighting, type LightingState } from './options'
import { loadHdri } from './actions'

export interface LightingPreset {
  id: string
  label: string
  /** What the set-up shows, for the menu's tooltip. */
  title: string
  /** Every panel value but the environment's name, which the renderer reports. */
  lighting: Omit<LightingState, 'envName'>
  /** A samples HDRI by file name; the environment is then that HDRI. */
  hdri?: string
}

const base = { ...defaultLighting } as Omit<LightingState, 'envName'> & { envName?: string }
delete base.envName

export const LIGHTING_PRESETS: LightingPreset[] = [
  {
    id: 'studio',
    label: 'Studio',
    title: "The app's default: the built-in studio and a warm sun from the front right",
    lighting: { ...base },
  },
  {
    id: 'key',
    label: 'Key light, dark',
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
    id: 'overcast',
    label: 'Overcast',
    title: 'Soft daylight from a cloudy sky, no sun: skin tone and diffuse colour',
    hdri: 'kloofendal_48d_partly_cloudy_puresky_2k.hdr',
    lighting: { ...base, envSource: 'hdr', envIntensity: 1, background: 'environment', sunEnabled: false },
  },
  {
    id: 'photostudio',
    label: 'Photo studio',
    title: 'A real studio with softboxes, blurred behind: an everyday portrait',
    hdri: 'brown_photostudio_02_2k.hdr',
    lighting: { ...base, envSource: 'hdr', envIntensity: 1, background: 'blurred', backgroundBlur: 0.3, sunEnabled: false },
  },
  {
    id: 'golden',
    label: 'Golden hour',
    title: 'The physical sky with the sun just above the horizon: warm grazing light',
    lighting: {
      ...base,
      envSource: 'sky',
      envIntensity: 1,
      background: 'environment',
      sunIntensity: 3,
      sunAzimuth: 70,
      sunElevation: 6,
    },
  },
  {
    id: 'furnace',
    label: 'White furnace',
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

/** Puts a preset on the Lighting panel. A preset's HDRI that isn't in the samples folder leaves the environment as it is, with a notice. */
export function applyLightingPreset(id: string) {
  const p = LIGHTING_PRESETS.find((x) => x.id === id)
  if (!p) return
  if (!p.hdri) {
    if (p.lighting.envSource === 'studio') app.updateSettings({ hdri: null })
    app.setLighting({ ...p.lighting })
    return
  }
  const want = p.hdri.toLowerCase()
  const hdri = app.hdris.find((h) => h.path.replace(/\\/g, '/').split('/').pop()?.toLowerCase() === want)
  const { envSource: _, ...rest } = p.lighting
  app.setLighting(rest)
  if (hdri) loadHdri(hdri.path)
  else app.notify(`${p.label}: ${p.hdri} isn't in the samples folder, so the environment stays as it was`, 'warn', 9000)
}
