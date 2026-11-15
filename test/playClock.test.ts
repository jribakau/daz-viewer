import { describe, expect, it } from 'vitest'
import { TIME_SCALES, hourAfter, scaleText, stepScale } from '../src/lib/playClock'
import { clockHour, sunAt, sunPatch } from '../src/lib/sunPath'

describe('play clock', () => {
  it('steps its scale slower and faster, held at the ends', () => {
    expect(stepScale(0, 1)).toBe(1)
    expect(stepScale(1, 1)).toBe(10)
    expect(stepScale(60, -1)).toBe(10)
    expect(stepScale(0, -1)).toBe(0)
    expect(stepScale(TIME_SCALES[TIME_SCALES.length - 1], 1)).toBe(3600)
    // a scale between two steps goes to the next one that way
    expect(stepScale(30, 1)).toBe(60)
    expect(stepScale(30, -1)).toBe(10)
  })

  it('runs the hour on, round the clock past midnight', () => {
    expect(hourAfter(12, 3600)).toBeCloseTo(13)
    expect(hourAfter(23.5, 3600)).toBeCloseTo(0.5)
    expect(hourAfter(6, 24 * 3600)).toBeCloseTo(6)
    expect(hourAfter(0.25, -3600)).toBeCloseTo(23.25)
  })

  it('says its scale as the HUD shows it', () => {
    expect(scaleText(0)).toBe('Stopped')
    expect(scaleText(1)).toBe('Real time')
    expect(scaleText(3600)).toBe('×3,600')
  })

  it('moves the sun along its arc, and over midnight without a jump in its heading', () => {
    const L = { sunAzimuth: 30, sunElevation: sunAt(18, 'summer').elevation, sunTime: 18, sunSeason: 'summer' as const }
    const later = sunPatch(L, hourAfter(clockHour(L), 1800))
    expect(later.sunTime).toBeCloseTo(18.5)
    expect(later.sunElevation).toBeLessThan(L.sunElevation)
    // the arc's heading moves on as smoothly through midnight as either side of it
    const before = { ...L, ...sunPatch(L, 23.9) }
    const after = sunPatch(before, hourAfter(23.9, 720))
    const turn = (a: number, b: number) => ((((b - a + 180) % 360) + 360) % 360) - 180
    const across = Math.abs(turn(before.sunAzimuth, after.sunAzimuth))
    const beside = Math.abs(turn(sunPatch(L, 23.7).sunAzimuth, sunPatch(L, 23.9).sunAzimuth))
    expect(after.sunTime).toBeCloseTo(0.1)
    expect(across).toBeLessThan(2 * beside + 1e-6)
  })
})
