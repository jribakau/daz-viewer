import { describe, it, expect, vi, beforeEach } from 'vitest'
import { existsSync } from 'node:fs'
import { join } from 'node:path'

const state = vi.hoisted(() => ({
  lighting: {} as Record<string, unknown>,
  settings: { hdri: 'C:/old.hdr' as string | null, lightPresets: [] as unknown[] },
  preset: null as string | null,
  hdris: [] as { name: string; path: string }[],
  loaded: [] as string[],
  notices: [] as string[],
}))
vi.mock('../src/lib/state/app.svelte', () => ({
  app: {
    get hdris() {
      return state.hdris
    },
    get lighting() {
      return state.lighting
    },
    get settings() {
      return state.settings
    },
    get lightingPreset() {
      return state.preset
    },
    set lightingPreset(id: string | null) {
      state.preset = id
    },
    setLighting: (p: Record<string, unknown>) => Object.assign(state.lighting, p),
    updateSettings: (p: Partial<typeof state.settings>) => Object.assign(state.settings, p),
    notify: (text: string) => state.notices.push(text),
  },
}))
vi.mock('../src/lib/actions', () => ({
  loadHdri: (path: string) => {
    state.loaded.push(path)
    state.lighting.envSource = 'hdr'
  },
}))

import { LIGHTING_PRESETS, PRESET_GROUPS, activePreset, applyLightingPreset, deleteLightingPreset, lookMatches, presetName, saveLightingPreset } from '../src/lib/lightingPresets'
import { HAZE_KEYS, MIX_KEYS, RAIN_KEYS, defaultLighting, type LightingState, type SavedLightPreset } from '../src/lib/options'
import { followElevation } from '../src/lib/sunPath'
import { sunWidth } from '../src/lib/native/lighting'

beforeEach(() => {
  state.lighting = { ...defaultLighting }
  state.settings.hdri = 'C:/old.hdr'
  state.settings.lightPresets = []
  state.preset = null
  state.hdris = []
  state.loaded = []
  state.notices = []
})

describe('lighting presets', () => {
  it('set every panel value, so one never keeps a value from the last', () => {
    const keys = Object.keys(defaultLighting)
      .filter((k) => k !== 'envName' && k !== 'exposureFollowsSun' && !(HAZE_KEYS as readonly string[]).includes(k) && !(RAIN_KEYS as readonly string[]).includes(k) && !(MIX_KEYS as readonly string[]).includes(k))
      .sort()
    for (const p of LIGHTING_PRESETS) expect(Object.keys(p.lighting).sort(), p.id).toEqual(keys)
  })

  it("leave the haze as it is: the scene's air, not the set-up's", () => {
    Object.assign(state.lighting, { hazeEnabled: true, hazeVisibility: 25, hazeGlow: 0.4 })
    applyLightingPreset('studio')
    expect(state.lighting).toMatchObject({ envSource: 'studio', hazeEnabled: true, hazeVisibility: 25, hazeGlow: 0.4 })
  })

  // samples/ is the owner's own folder, not in the repo
  it.skipIf(!existsSync(join('samples', 'hdri')))('name HDRIs the samples folder has', () => {
    for (const p of LIGHTING_PRESETS) if (p.hdri) expect(existsSync(join('samples', 'hdri', p.hdri)), p.hdri).toBe(true)
  })

  it('back to the built-in studio forgets the HDRI', () => {
    state.lighting.envSource = 'hdr'
    applyLightingPreset('studio')
    expect(state.lighting.envSource).toBe('studio')
    expect(state.settings.hdri).toBeNull()
  })

  it('open their HDRI by file name, in any case and either slash', () => {
    state.hdris = [{ name: 'brown', path: 'F:\\x\\samples\\hdri\\Brown_Photostudio_02_2k.HDR' }]
    applyLightingPreset('photostudio')
    expect(state.loaded).toEqual(['F:\\x\\samples\\hdri\\Brown_Photostudio_02_2k.HDR'])
    expect(state.lighting).toMatchObject({ envSource: 'hdr', background: 'blurred', sunEnabled: false })
  })

  it('without their HDRI keep the environment and say so', () => {
    state.lighting.envSource = 'plain'
    applyLightingPreset('overcast')
    expect(state.loaded).toEqual([])
    expect(state.lighting.envSource).toBe('plain')
    expect(state.lighting.sunEnabled).toBe(false)
    expect(state.notices).toHaveLength(1)
  })

  it('a sky or a plain colour leaves the HDRI setting for the panel', () => {
    applyLightingPreset('golden')
    expect(state.lighting).toMatchObject({ envSource: 'sky', sunAzimuth: 70 })
    expect(state.lighting.sunElevation).toBeCloseTo(6, 9)
    expect(state.settings.hdri).toBe('C:/old.hdr')
  })

  it('come in their groups, each one in one, under its own id', () => {
    for (const p of LIGHTING_PRESETS) expect(PRESET_GROUPS, p.id).toContain(p.group)
    for (const g of PRESET_GROUPS) expect(LIGHTING_PRESETS.some((p) => p.group === g), g).toBe(true)
    expect(new Set(LIGHTING_PRESETS.map((p) => p.id)).size).toBe(LIGHTING_PRESETS.length)
  })

  it('light the studio and a portrait with a key as wide as a softbox, the checks with a hard one', () => {
    const at = (id: string) => LIGHTING_PRESETS.find((p) => p.id === id)!.lighting
    for (const id of ['studio', 'rembrandt', 'loop', 'split', 'butterfly']) expect(sunWidth(at(id).sunShadowSoftness), id).toBeGreaterThanOrEqual(10)
    for (const id of ['key', 'rim']) expect(sunWidth(at(id).sunShadowSoftness), id).toBeLessThan(1)
  })

  it("put the physical sky's sun on its clock, from dawn's side of noon to dusk's", () => {
    const skies = LIGHTING_PRESETS.filter((p) => p.lighting.envSource === 'sky')
    expect(skies.map((p) => p.id)).toEqual(['noon', 'morning', 'golden', 'sunset', 'blue', 'cloudy', 'shade'])
    for (const p of skies) expect(followElevation(p.lighting), p.id).toBe(p.lighting.sunTime)
    const at = (id: string) => LIGHTING_PRESETS.find((p) => p.id === id)!.lighting
    expect(at('blue').sunElevation).toBeCloseTo(-4, 9)
    expect(at('sunset').sunTime!).toBeGreaterThan(at('golden').sunTime!)
  })
})

describe('the preset the panel is at', () => {
  const look = (id: string) => LIGHTING_PRESETS.find((p) => p.id === id)!
  const as = (id: string, patch: Partial<LightingState> = {}): LightingState => ({ ...defaultLighting, ...look(id).lighting, ...patch })

  it('is each built-in, just after it is put on', () => {
    for (const p of LIGHTING_PRESETS) {
      const hdri = p.hdri ? `F:\\samples\\hdri\\${p.hdri.toUpperCase()}` : null
      expect(activePreset(as(p.id), hdri, []), p.id).toBe(p.id)
    }
    // the app's default is the studio
    expect(activePreset(defaultLighting, null, [])).toBe('studio')
  })

  it('goes once a value that shows moves, and not for one that does not', () => {
    expect(activePreset(as('golden', { sunAzimuth: 71 }), null, [])).toBeNull()
    // the sky's clouds show; their depth and arrangement only where there are any
    expect(activePreset(as('noon', { cloudCoverage: 0.2 }), null, [])).toBeNull()
    expect(activePreset(as('cloudy', { cloudSeed: 4 }), null, [])).toBeNull()
    expect(activePreset(as('cloudy', { cloudType: 'stratus' }), null, [])).toBeNull()
    expect(activePreset(as('noon', { cloudType: 'stratus' }), null, [])).toBe('noon')
    // the tiers over the low clouds count too, and the arrangement wherever there are any
    expect(activePreset(as('noon', { cloudHighCoverage: 0.3 }), null, [])).toBeNull()
    expect(activePreset(as('cloudy', { cloudMidCoverage: 0.2 }), null, [])).toBeNull()
    expect(activePreset(as('noon', { cloudSeed: 4, cloudThickness: 3 }), null, [])).toBe('noon')
    // the sky's air shows; an HDR has none
    expect(activePreset(as('noon', { skyVisibility: 12 }), null, [])).toBeNull()
    expect(activePreset(as('rembrandt', { backgroundColor: '#ffffff' }), null, [])).toBeNull()
    // the sky ignores rotation and the sun's own colour; a sun that is off, its strength; an unused background colour
    expect(activePreset(as('golden', { envRotation: 90, sunColor: '#ff0000' }), null, [])).toBe('golden')
    expect(activePreset(as('overcast', { sunIntensity: 9 }), 'x/kloofendal_48d_partly_cloudy_puresky_2k.hdr', [])).toBe('overcast')
    expect(activePreset(as('studio', { backgroundColor: '#123456' }), null, [])).toBe('studio')
    // an azimuth the renderer gives back the other way round is the same
    expect(activePreset(as('rim', { sunAzimuth: -180 }), null, [])).toBe('rim')
    // the time of day under the sky is its season too
    expect(activePreset(as('noon', { sunSeason: 'winter' }), null, [])).toBeNull()
  })

  it('is an HDRI one only on that HDRI', () => {
    expect(activePreset(as('photostudio'), 'C:/other.hdr', [])).toBeNull()
    expect(activePreset(as('photostudio'), null, [])).toBeNull()
  })

  it('does not count whether exposure follows the sky', () => {
    expect(activePreset(as('sunset', { exposureFollowsSun: false }), null, [])).toBe('sunset')
  })
})

describe('saved presets', () => {
  it('keep the panel under a name, its HDRI by path, and are what the panel is at', () => {
    Object.assign(state.lighting, { envSource: 'hdr', envIntensity: 0.7, sunEnabled: false })
    state.settings.hdri = 'D:/mine/warehouse.exr'
    const id = saveLightingPreset('  Warehouse  ')
    const saved = state.settings.lightPresets as SavedLightPreset[]
    expect(saved).toHaveLength(1)
    expect(saved[0]).toMatchObject({ id, name: 'Warehouse', hdri: 'D:/mine/warehouse.exr' })
    expect(saved[0].lighting).not.toHaveProperty('envName')
    expect(saved[0].lighting).not.toHaveProperty('exposureFollowsSun')
    expect(state.preset).toBe(id)
    expect(presetName(id)).toBe('Warehouse')
    const L = state.lighting as unknown as LightingState
    expect(activePreset(L, 'd:\\mine\\WAREHOUSE.exr', saved)).toBe(id)
    // a saved one is named by its path: another folder's file of that name is not it
    expect(lookMatches(saved[0].lighting, saved[0].hdri, L, 'E:/warehouse.exr')).toBe(false)
  })

  it('replace one of the same name in its place, and keep no HDRI for another environment', () => {
    saveLightingPreset('A')
    const b = saveLightingPreset('B')
    state.lighting.sunAzimuth = -20
    const again = saveLightingPreset('a')
    const saved = state.settings.lightPresets as SavedLightPreset[]
    expect(saved.map((p) => p.name)).toEqual(['a', 'B'])
    expect(saved[0].id).toBe(again)
    expect(saved[0].lighting.sunAzimuth).toBe(-20)
    expect(saved[0].hdri).toBeNull()
    deleteLightingPreset(b)
    expect((state.settings.lightPresets as SavedLightPreset[]).map((p) => p.name)).toEqual(['a'])
  })

  it('put back what they kept, and leave exposure following the sky as it is', () => {
    Object.assign(state.lighting, { envSource: 'sky', sunAzimuth: 12, exposureFollowsSun: false })
    const id = saveLightingPreset('Mine')
    applyLightingPreset('studio')
    expect(state.lighting).toMatchObject({ envSource: 'studio', exposureFollowsSun: false })
    applyLightingPreset(id)
    expect(state.lighting).toMatchObject({ envSource: 'sky', sunAzimuth: 12, exposureFollowsSun: false })
    expect(state.preset).toBe(id)
  })

  it('load their HDRI, or say it has none', () => {
    state.settings.lightPresets = [{ id: 'saved:x', name: 'X', hdri: 'D:/x.hdr', lighting: { ...LIGHTING_PRESETS[0].lighting, envSource: 'hdr' } }]
    applyLightingPreset('saved:x')
    expect(state.loaded).toEqual(['D:/x.hdr'])
    state.settings.lightPresets = [{ id: 'saved:y', name: 'Y', hdri: null, lighting: { ...LIGHTING_PRESETS[0].lighting, envSource: 'hdr' } }]
    state.lighting.envSource = 'plain'
    applyLightingPreset('saved:y')
    expect(state.lighting.envSource).toBe('plain')
    expect(state.notices).toHaveLength(1)
  })
})
