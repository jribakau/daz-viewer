import { describe, it, expect, vi, beforeEach } from 'vitest'
import { existsSync } from 'node:fs'
import { join } from 'node:path'

const state = vi.hoisted(() => ({
  lighting: {} as Record<string, unknown>,
  settings: { hdri: 'C:/old.hdr' as string | null },
  hdris: [] as { name: string; path: string }[],
  loaded: [] as string[],
  notices: [] as string[],
}))
vi.mock('../src/lib/state/app.svelte', () => ({
  app: {
    get hdris() {
      return state.hdris
    },
    setLighting: (p: Record<string, unknown>) => Object.assign(state.lighting, p),
    updateSettings: (p: { hdri: string | null }) => Object.assign(state.settings, p),
    notify: (text: string) => state.notices.push(text),
  },
}))
vi.mock('../src/lib/actions', () => ({
  loadHdri: (path: string) => {
    state.loaded.push(path)
    state.lighting.envSource = 'hdr'
  },
}))

import { LIGHTING_PRESETS, applyLightingPreset } from '../src/lib/lightingPresets'
import { defaultLighting } from '../src/lib/options'

beforeEach(() => {
  state.lighting = { ...defaultLighting }
  state.settings.hdri = 'C:/old.hdr'
  state.hdris = []
  state.loaded = []
  state.notices = []
})

describe('lighting presets', () => {
  it('set every panel value, so one never keeps a value from the last', () => {
    const keys = Object.keys(defaultLighting).filter((k) => k !== 'envName').sort()
    for (const p of LIGHTING_PRESETS) expect(Object.keys(p.lighting).sort(), p.id).toEqual(keys)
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
    expect(state.lighting).toMatchObject({ envSource: 'sky', sunElevation: 6 })
    expect(state.settings.hdri).toBe('C:/old.hdr')
  })
})
