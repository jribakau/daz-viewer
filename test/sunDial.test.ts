// The sun dial's geometry: a plan of the scene from above, the figure's front at the bottom.
import { describe, expect, it } from 'vitest'
import { DIAL_MIN_ELEVATION, dayArc, dayStops, dialAngles, dialPoint, lightFromView, viewAzimuth, wrapAzimuth } from '../src/lib/sunDial'
import { sunAt, sunPatch } from '../src/lib/sunPath'
import type { LightingState } from '../src/lib/options'

describe('the dial', () => {
  it('puts the zenith in the middle, the horizon on the rim, the front at the bottom and +X to the right', () => {
    expect(dialPoint(0, 90).x).toBeCloseTo(0, 12)
    expect(dialPoint(0, 90).y).toBeCloseTo(0, 12)
    expect(dialPoint(0, 0)).toEqual({ x: 0, y: 1 })
    // azimuth 90 is +X (sunDirection: cos el sin az, sin el, cos el cos az)
    expect(dialPoint(90, 0).x).toBeCloseTo(1, 12)
    expect(dialPoint(180, 45).y).toBeCloseTo(-0.5, 12)
    // under the horizon, outside the rim
    expect(Math.hypot(dialPoint(30, -10).x, dialPoint(30, -10).y)).toBeCloseTo(100 / 90, 12)
  })

  it('reads a place back as the angles that put the sun there', () => {
    for (const [az, el] of [[35, 50], [-120, 10], [179, 0.5], [-5, -8]]) {
      const p = dialPoint(az, el)
      const back = dialAngles(p.x, p.y)
      expect(back.azimuth).toBeCloseTo(az, 9)
      expect(back.elevation).toBeCloseTo(el, 9)
    }
  })

  it('keeps a drag past the rim to the lowest elevation, and the azimuth at the very centre', () => {
    expect(dialAngles(0, 3).elevation).toBe(DIAL_MIN_ELEVATION)
    expect(dialAngles(0, 0, 42)).toEqual({ azimuth: 42, elevation: 90 })
  })

  it('wraps angles into −180…180', () => {
    expect(wrapAzimuth(190)).toBe(-170)
    expect(wrapAzimuth(-190)).toBe(170)
    expect(wrapAzimuth(180)).toBe(180)
    expect(wrapAzimuth(720 + 35)).toBe(35)
  })
})

describe('the view on the dial', () => {
  it("is the camera's azimuth around its target, as the sun's", () => {
    expect(viewAzimuth([0, 1.5, 4], [0, 1, 0])).toBeCloseTo(0, 12)
    expect(viewAzimuth([3, 1, 0], [0, 1, 0])).toBeCloseTo(90, 12)
    expect(viewAzimuth([-1, 0, -1], [0, 0, 0])).toBeCloseTo(-135, 12)
    // straight down, or no camera yet: none
    expect(viewAzimuth([0, 5, 0], [0, 0, 0])).toBeNull()
    expect(viewAzimuth(undefined, [0, 0, 0])).toBeNull()
  })

  it('names the light as the picture has it', () => {
    expect(lightFromView(0, 30, 0)).toBe('Front light, 30° up')
    expect(lightFromView(45, 40, 0)).toBe("Three-quarter light from the camera's right, 40° up")
    expect(lightFromView(-90, 10, 0)).toBe("Side light from the camera's left, 10° up")
    expect(lightFromView(130, 1, 0)).toBe("Rim light from the camera's right, 1° up")
    expect(lightFromView(180, 12, 0)).toBe('Back light, 12° up')
    expect(lightFromView(10, 85, 0)).toBe('Overhead, 85° up')
    expect(lightFromView(0, -4, 0)).toBe('Front light, 4° under the horizon')
    // the camera round at the back: the same sun is behind the figure as the picture has it
    expect(lightFromView(0, 30, 180)).toBe('Back light, 30° up')
    // a camera at +X: a sun at 180 is on its right
    expect(lightFromView(180, 30, 90)).toBe("Side light from the camera's right, 30° up")
    expect(lightFromView(45, 40, null)).toBe("Three-quarter light from the figure's right, 40° up")
  })
})

describe("the sky's day on the dial", () => {
  const at = (stop: number, azimuth: number): Pick<LightingState, 'sunAzimuth' | 'sunTime' | 'sunSeason'> => ({ sunAzimuth: azimuth, sunTime: stop, sunSeason: 'summer' })

  it('passes through the sun where it is, twilight to twilight', () => {
    const L = at(17, 70)
    const arc = dayArc(L)!
    expect(arc[0].elevation).toBeCloseTo(-6, 6)
    expect(arc.at(-1)!.elevation).toBeCloseTo(-6, 6)
    // the sun is on the arc: the step at its hour
    const exact = dayArc({ ...L, sunTime: 12 }, 2)!
    expect(exact[1].elevation).toBeCloseTo(sunAt(12, 'summer').elevation, 9)
  })

  it('turns with the azimuth, as the clock does (sunPatch)', () => {
    const L = { ...at(9, 50), sunElevation: sunAt(9, 'summer').elevation }
    const later = sunPatch(L, 15)
    const stop = dayStops(L).find((s) => s.stop.id === 'afternoon')!
    expect(stop.azimuth).toBeCloseTo(later.sunAzimuth, 6)
    expect(stop.elevation).toBeCloseTo(later.sunElevation, 6)
  })

  it('has none for a sun with no time', () => {
    expect(dayArc({ sunAzimuth: 0, sunTime: null, sunSeason: 'summer' })).toBeNull()
    expect(dayStops({ sunAzimuth: 0, sunTime: null, sunSeason: 'winter' })).toEqual([])
  })
})
