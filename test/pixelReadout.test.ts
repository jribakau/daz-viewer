import { describe, expect, it } from 'vitest'
import { PixelReadout, brightness, candelas, figures, materialRows, srgbHex, stopsFromGrey, type InspectTopic } from '../src/lib/native/pixelReadout.svelte'
import { CD_PER_UNIT } from '../src/lib/camera'

type Sent = { x: number | null; y?: number; w?: number; h?: number }

function rig() {
  const sent: Sent[] = []
  const selects: boolean[] = []
  const readout = new PixelReadout(
    async (args) => void sent.push(args),
    (select) => void selects.push(select),
  )
  return { readout, sent, selects }
}

const reading = (patch: Partial<InspectTopic> = {}): InspectTopic => ({
  x: 320,
  y: 180,
  hit: 'mesh',
  radiance: [0.01, 0.01, 0.01],
  samples: 128,
  moving: false,
  exposed: 0.18,
  baseColor: [0.5, 0.25, 0.1],
  roughness: 0.4,
  metallic: 0,
  ior: 1.5,
  specular: 1,
  transmission: 0,
  emission: [0, 0, 0],
  opacity: 1,
  front: true,
  ...patch,
})

describe('the pixel readout', () => {
  it('turns clicks to readings and back to selecting', () => {
    const { readout, sent, selects } = rig()
    readout.read({ x: 1, y: 2, w: 640, h: 360 }, { x: 1, y: 2 })
    expect(sent).toEqual([]) // off: a click selects, as ever
    readout.start()
    expect(selects).toEqual([false])
    expect(readout.point).toBeNull()
    readout.read({ x: 320, y: 180, w: 640, h: 360 }, { x: 160, y: 90 })
    expect(sent).toEqual([{ x: 320, y: 180, w: 640, h: 360 }])
    expect(readout.point).toEqual({ x: 160, y: 90 })
    readout.end()
    expect(selects).toEqual([false, true])
    expect(sent.at(-1)).toEqual({ x: null })
    expect(readout.point).toBeNull()
  })

  it('shows only a reading of the pixel last asked for', () => {
    const { readout } = rig()
    readout.start()
    readout.read({ x: 320, y: 180, w: 640, h: 360 }, { x: 0, y: 0 })
    expect(readout.current(reading())).toBe(true)
    expect(readout.current(reading({ x: 10 }))).toBe(false) // an earlier click's
    expect(readout.current(null)).toBe(false)
  })

  it('gives brightness in cd/m² and in stops from middle grey', () => {
    expect(candelas([1, 1, 1])).toBeCloseTo(CD_PER_UNIT)
    expect(stopsFromGrey(0.18)).toBeCloseTo(0)
    expect(stopsFromGrey(0.72)).toBeCloseTo(2)
    expect(stopsFromGrey(0)).toBeNull()
    const b = brightness(reading({ radiance: [0.02, 0.02, 0.02], exposed: 0.09 }))
    expect(b.candelas).toBe('360 cd/m²')
    expect(b.stops).toBe('−1.0 stops')
    expect(b.note).toBe('at 128 samples')
    expect(brightness(reading({ moving: true, samples: 1 })).note).toMatch(/moving/)
  })

  it('writes numbers in three figures and colours as sRGB', () => {
    expect(figures(0.012345)).toBe('0.0123')
    expect(figures(1.2345)).toBe('1.23')
    expect(figures(123.45)).toBe('123')
    expect(figures(12345)).toBe('12,345')
    expect(figures(0)).toBe('0')
    expect(srgbHex([1, 1, 1])).toBe('#ffffff')
    expect(srgbHex([0.18, 0.18, 0.18])).toBe('#767676')
    expect(srgbHex([2, -1, 0])).toBe('#ff0000') // clamped
  })

  it('lists what the surface has, and only that', () => {
    const plain = materialRows(reading()).map((r) => r.label)
    expect(plain).toEqual(['Colour', 'Roughness', 'Metal', 'IOR'])
    expect(materialRows(reading())[0].swatch).toBe(srgbHex([0.5, 0.25, 0.1]))
    const glass = materialRows(reading({ transmission: 1, specular: 1 })).map((r) => r.label)
    expect(glass).toContain('Transmission')
    const lamp = materialRows(reading({ emission: [2, 2, 2] }))
    expect(lamp.find((r) => r.label === 'Emission')?.value).toBe(`${figures(2 * CD_PER_UNIT)} cd/m²`)
    const skin = materialRows(reading({ subsurface: [0.9, 0.6, 0.5], clearcoat: 0.5, clearcoatRoughness: 0.2, opacity: 0.5, front: false })).map((r) => r.label)
    expect(skin).toEqual(expect.arrayContaining(['Subsurface', 'Coat', 'Opacity', 'Face']))
    expect(materialRows(reading({ hit: null }))).toEqual([])
  })
})
