// The Light tab keeps the physical sky's clock true to the sun's elevation, whatever moved it: a
// drag of Elevation, a time, or the renderer's topic after an undo.
import { beforeEach, describe, expect, it, vi } from 'vitest'

const fake = vi.hoisted(() => ({ native: { cmd: vi.fn(async () => ({})), sendLighting: vi.fn() } }))
vi.mock('../src/lib/state/native.svelte', () => ({ native: fake.native }))
vi.mock('../src/lib/ipc', async (original) => ({
  ...(await original<typeof import('../src/lib/ipc')>()),
  setSettings: async () => {},
}))

import { app } from '../src/lib/state/app.svelte'
import { defaultLighting, defaultRaster } from '../src/lib/options'
import { hourAt, sunAt, sunPatch } from '../src/lib/sunPath'

beforeEach(() => {
  Object.assign(app.lighting, defaultLighting, { envSource: 'sky' })
  Object.assign(app.raster, defaultRaster)
})

describe("the sky's clock in the app", () => {
  it('moves with a dragged elevation, on its side of noon', () => {
    app.setLighting(sunPatch(app.lighting, 9.5))
    expect(app.lighting.sunTime).toBe(9.5)
    app.setLighting({ sunElevation: 20 })
    expect(app.lighting.sunTime).toBeCloseTo(hourAt(20, 'summer', 'morning')!, 9)
  })

  it('stays through a turn of the azimuth', () => {
    app.setLighting(sunPatch(app.lighting, 16))
    app.setLighting({ sunAzimuth: -120 })
    expect(app.lighting.sunTime).toBe(16)
  })

  it("follows the renderer's sun back after an undo", () => {
    app.setLighting(sunPatch(app.lighting, 17))
    const earlier = sunAt(14, 'summer').elevation
    app.syncLighting({ lighting: { sunElevation: earlier }, raster: {}, hdri: undefined, loading: false })
    expect(app.lighting.sunTime).toBeCloseTo(14, 9)
  })

  it('has no time for a sun higher than the season takes it', () => {
    app.setLighting({ sunSeason: 'winter', sunElevation: 50 })
    expect(app.lighting.sunTime).toBeNull()
  })
})
