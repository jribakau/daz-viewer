// The physical sky's clock: the sun's arc at 45° north by season, the stops of the day, the time
// kept true to the elevation, and the exposure that opens up as the sun goes down.
import { describe, expect, it } from 'vitest'
import {
  LATITUDE,
  TIME_STOPS,
  TWILIGHT,
  clock,
  dayRange,
  followElevation,
  hourAt,
  parseClock,
  skyLight,
  skyMeter,
  skyShare,
  stopHour,
  sunAt,
  sunExposure,
  sunPatch,
} from '../src/lib/sunPath'
import { defaultLighting, type Season } from '../src/lib/options'

const SEASONS: Season[] = ['summer', 'equinox', 'winter']

describe('the sun by the clock', () => {
  it('stands at noon where the latitude and the season put it, due ahead', () => {
    expect(sunAt(12, 'equinox').elevation).toBeCloseTo(90 - LATITUDE, 6)
    expect(sunAt(12, 'summer').elevation).toBeCloseTo(68.44, 2)
    expect(sunAt(12, 'winter').elevation).toBeCloseTo(21.56, 2)
    for (const s of SEASONS) expect(sunAt(12, s).swing).toBeCloseTo(0, 6)
  })

  it('rises at 6 and sets at 18 at the equinox, square to the noon sun', () => {
    expect(hourAt(0, 'equinox', 'morning')).toBeCloseTo(6, 6)
    expect(hourAt(0, 'equinox', 'afternoon')).toBeCloseTo(18, 6)
    expect(sunAt(6, 'equinox').swing).toBeCloseTo(-90, 6)
    expect(sunAt(18, 'equinox').swing).toBeCloseTo(90, 6)
  })

  it('swings further round in summer than in winter, mirrored about noon', () => {
    const rise = (s: Season) => sunAt(hourAt(0, s, 'morning')!, s).swing
    expect(rise('summer')).toBeLessThan(-110)
    expect(rise('winter')).toBeGreaterThan(-70)
    for (const s of SEASONS) {
      expect(sunAt(9, s).elevation).toBeCloseTo(sunAt(15, s).elevation, 9)
      expect(sunAt(9, s).swing).toBeCloseTo(-sunAt(15, s).swing, 9)
    }
  })

  it('gives back the hour for an elevation, or none past the noon sun', () => {
    for (const s of SEASONS)
      for (const h of [7.25, 10, 14.5, 16.75]) {
        const back = hourAt(sunAt(h, s).elevation, s, h < 12 ? 'morning' : 'afternoon')
        if (sunAt(h, s).elevation >= TWILIGHT) expect(back).toBeCloseTo(h, 6)
      }
    expect(hourAt(30, 'winter', 'afternoon')).toBeNull()
    expect(hourAt(60, 'summer', 'morning')).not.toBeNull()
  })

  it('runs the day from twilight to twilight, longer in summer', () => {
    for (const s of SEASONS) {
      const [first, last] = dayRange(s)
      expect(sunAt(first, s).elevation).toBeCloseTo(TWILIGHT, 6)
      expect(first + last).toBeCloseTo(24, 6)
      for (const stop of TIME_STOPS) {
        expect(stopHour(stop, s)).toBeGreaterThanOrEqual(first)
        expect(stopHour(stop, s)).toBeLessThanOrEqual(last)
      }
    }
    expect(dayRange('summer')[1] - dayRange('summer')[0]).toBeGreaterThan(dayRange('winter')[1] - dayRange('winter')[0] + 5)
  })

  it('has stops in the order of the day, by the hour or by the height', () => {
    for (const s of SEASONS) {
      const hours = TIME_STOPS.map((t) => stopHour(t, s))
      expect([...hours].sort((a, b) => a - b)).toEqual(hours)
    }
    const golden = TIME_STOPS.find((t) => t.id === 'golden')!
    expect(sunAt(stopHour(golden, 'winter'), 'winter').elevation).toBeCloseTo(6, 6)
    expect(stopHour(golden, 'winter')).toBeGreaterThan(12)
  })

  it('reads and writes a clock', () => {
    expect(clock(17.5)).toBe('17:30')
    expect(clock(6.9999)).toBe('7:00')
    expect(clock(9 + 5 / 60)).toBe('9:05')
    expect(parseClock('17:30')).toBe(17.5)
    expect(parseClock(' 6:05 ')).toBeCloseTo(6 + 5 / 60, 9)
    expect(parseClock('17')).toBe(17)
    expect(parseClock('17.25')).toBe(17.25)
    expect(parseClock('17:75')).toBeNaN()
    expect(parseClock('dusk')).toBeNaN()
    expect(parseClock('')).toBeNaN()
  })
})

describe('moving the clock', () => {
  const at = (hour: number, azimuth: number, season: Season = 'summer') => ({
    sunAzimuth: azimuth,
    sunElevation: sunAt(hour, season).elevation,
    sunTime: hour,
    sunSeason: season,
  })

  it('carries the sun along its arc, which keeps its place around the figure', () => {
    const afternoon = sunPatch(at(12, 30), 15)
    expect(afternoon.sunTime).toBe(15)
    expect(afternoon.sunElevation).toBeCloseTo(sunAt(15, 'summer').elevation, 9)
    expect(afternoon.sunAzimuth).toBeCloseTo(30 + sunAt(15, 'summer').swing, 9)
    const back = sunPatch(afternoon, 12)
    expect(back.sunAzimuth).toBeCloseTo(30, 9)
  })

  it('from a sun placed by hand, only raises or lowers it', () => {
    const p = sunPatch({ sunAzimuth: -100, sunElevation: 80, sunTime: null, sunSeason: 'summer' }, 18)
    expect(p.sunAzimuth).toBe(-100)
    expect(p.sunElevation).toBeCloseTo(sunAt(18, 'summer').elevation, 9)
  })

  it('keeps the time through a change of season, within the shorter day', () => {
    const winter = sunPatch(at(15, 0), 15, 'winter')
    expect(winter).toMatchObject({ sunTime: 15, sunSeason: 'winter' })
    expect(winter.sunElevation).toBeCloseTo(sunAt(15, 'winter').elevation, 9)
    expect(winter.sunAzimuth).toBeCloseTo(sunAt(15, 'winter').swing - sunAt(15, 'summer').swing, 9)
    // 20:30 is past the winter's twilight
    expect(sunPatch(at(20.5, 0), 20.5, 'winter').sunTime).toBeCloseTo(dayRange('winter')[1], 9)
  })

  it('wraps the azimuth into the slider', () => {
    const p = sunPatch(at(12, 170), 18)
    expect(p.sunAzimuth).toBeGreaterThanOrEqual(-180)
    expect(p.sunAzimuth).toBeLessThan(180)
  })
})

describe('the time read off the elevation', () => {
  it('stays while it matches', () => {
    expect(followElevation({ sunAzimuth: 0, sunElevation: sunAt(16, 'equinox').elevation, sunTime: 16, sunSeason: 'equinox' })).toBe(16)
  })

  it('follows a dragged elevation on its side of noon', () => {
    expect(followElevation({ sunAzimuth: 0, sunElevation: 20, sunTime: 16, sunSeason: 'equinox' })).toBeCloseTo(hourAt(20, 'equinox', 'afternoon')!, 9)
    expect(followElevation({ sunAzimuth: 0, sunElevation: 20, sunTime: 8, sunSeason: 'equinox' })).toBeCloseTo(hourAt(20, 'equinox', 'morning')!, 9)
  })

  it('has none for a sun higher than the season takes it, or under the twilight', () => {
    expect(followElevation({ sunAzimuth: 0, sunElevation: 50, sunTime: 14, sunSeason: 'winter' })).toBeNull()
    expect(followElevation({ sunAzimuth: 0, sunElevation: -9, sunTime: 19, sunSeason: 'summer' })).toBeNull()
  })

  it('finds one for a sun that had none, in the afternoon', () => {
    expect(followElevation({ ...defaultLighting, sunElevation: 30 })).toBeCloseTo(hourAt(30, 'summer', 'afternoon')!, 9)
  })
})

describe("the sky's exposure", () => {
  // the sun in front of the figure, the sky behind it: what the figure's light alone meters
  const sky = (sunElevation: number, exposureFollowsSun = true, sunEnabled = true, sunAzimuth = 0) => ({
    envSource: 'sky' as const,
    background: 'environment' as const,
    sunElevation,
    sunAzimuth,
    sunEnabled,
    exposureFollowsSun,
  })

  it('is the measured light, about the studio level by day', () => {
    expect(skyLight(90)).toBeCloseTo(0.6631 / 0.615, 6)
    expect(skyLight(45)).toBeGreaterThan(1)
    // between two measured heights: straight on a log scale
    expect(skyLight(-3)).toBeCloseTo(Math.sqrt(skyLight(-2) * skyLight(-4)), 9)
  })

  it('leaves daylight and every other environment alone', () => {
    for (const e of [90, 60, 30, 15]) expect(sunExposure(sky(e))).toBe(1)
    expect(sunExposure({ ...sky(-4), envSource: 'studio' })).toBe(1)
    expect(sunExposure({ ...sky(0, true, false), envSource: 'hdr' })).toBe(1)
    expect(sunExposure(sky(-4, false))).toBe(1)
  })

  it('meters again in the shade: the sky alone by day, the same once the sun is under', () => {
    for (const e of [90, 45, 20]) {
      expect(skyLight(e, false)).toBeLessThan(skyLight(e) / 2)
      expect(sunExposure(sky(e, true, false)) * skyLight(e, false)).toBeCloseTo(1, 6)
    }
    for (const e of [-1, -3, -6]) expect(skyLight(e, false)).toBeCloseTo(skyLight(e), 9)
    expect(skyLight(0, false)).toBeCloseTo(skyLight(0), 1)
    expect(sunExposure(sky(30, false, false))).toBe(1)
  })

  it('opens up as the sun goes down, keeping some of the dark', () => {
    let last = 1
    for (const e of [10, 6, 4, 2, 1, 0, -1, -2, -4, -6]) {
      const k = sunExposure(sky(e))
      expect(k, `${e}°`).toBeGreaterThan(last)
      last = k
    }
    // at sunset, the studio's level less half a stop; at twilight's end, less two
    expect(sunExposure(sky(0)) * skyLight(0)).toBeCloseTo(2 ** -0.5, 6)
    expect(sunExposure(sky(-6)) * skyLight(-6)).toBeCloseTo(2 ** -2, 6)
    // the blue hour takes hundreds: within the renderer's range, at any Exposure the slider gives
    expect(sunExposure(sky(-4))).toBeGreaterThan(100)
    expect(4 * sunExposure(sky(-10))).toBeLessThan(1e5)
  })

  it('holds back for the glow behind a backlit figure, so the sky behind keeps its colour', () => {
    const behind = (e: number) => skyMeter(sky(e, true, true, 180))
    // straight behind at sunset: the sky behind at the ceiling, the figure darker than it would be metered alone
    for (const e of [1, 0, -2, -4]) {
      const m = behind(e)
      expect(m.k, `${e}°`).toBeLessThan(m.figure)
      expect(m.k, `${e}°`).toBeGreaterThan(1)
    }
    // by day it is never darkened below the plain exposure
    for (const e of [30, 15, 6]) expect(behind(e).k, `${e}°`).toBe(1)
    // more the further behind the sun is, none from the side or the front
    const at = (az: number) => sunExposure(sky(1, true, true, az))
    expect(at(0)).toBe(at(90))
    expect(at(-90)).toBe(skyMeter(sky(1)).figure)
    expect(at(130)).toBeLessThan(at(90))
    expect(at(180)).toBeLessThan(at(130))
    expect(at(-150)).toBeCloseTo(at(150), 9)
  })

  it("keeps the Sunset and Blue hour presets' skies, as measured behind the figure, under the ceiling", () => {
    // the median sky behind a ball seen from the front, at exposure 1 (2026-11-02): before the
    // hold-back the sunset's came to 0.99 at its mean, washed out under ACES
    const sunset = 0.0655 * sunExposure(sky(1, true, true, 130))
    const blue = 0.0054 * sunExposure(sky(-4, true, true, 160))
    expect(sunset).toBeGreaterThan(0.3)
    expect(sunset).toBeLessThan(0.6)
    expect(blue).toBeGreaterThan(0.3)
    expect(blue).toBeLessThan(0.7)
  })

  it('does not hold back with no sky to be seen, a solid backdrop', () => {
    const m = skyMeter({ ...sky(1, true, true, 180), background: 'color' })
    expect(m.k).toBe(m.figure)
  })
})

describe("the sky's share of a clear day's light", () => {
  const at = (sunElevation: number, sunEnabled = true, sunIntensity = 2.2) => ({ sunElevation, sunEnabled, sunIntensity })

  it('is about a third with the sun high, more as it goes down, all of it once it is under or off', () => {
    expect(skyShare(at(90))).toBeCloseTo(0.2171 / 0.6631, 6)
    expect(skyShare(at(10))).toBeGreaterThan(skyShare(at(60)))
    expect(skyShare(at(2))).toBeGreaterThan(skyShare(at(10)))
    expect(skyShare(at(-2))).toBe(1)
    expect(skyShare(at(45, false))).toBe(1)
  })

  it("weighs the sun's part by its strength", () => {
    const d = skyShare(at(45))
    expect(skyShare(at(45, true, 4.4))).toBeCloseTo(d / (d + 2 * (1 - d)), 9)
    expect(skyShare(at(45, true, 0))).toBe(1)
  })
})
