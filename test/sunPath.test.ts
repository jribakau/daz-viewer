// The physical sky's clock: the sun's arc at 45° north by season, the stops of the day, the time
// kept true to the elevation, and the exposure that opens up as the sun goes down.
import { describe, expect, it } from 'vitest'
import {
  LATITUDE,
  latitudeNow,
  setLatitude,
  TIME_STOPS,
  TWILIGHT,
  clock,
  dayRange,
  followElevation,
  hourAt,
  moonAt,
  moonLightShare,
  moonPhaseName,
  moonPlace,
  NIGHT_GLOW_LIGHT,
  bodiesLight,
  bodyLight,
  setSkyBodies,
  skyBodiesNow,
  parseClock,
  skyTurn,
  skyLight,
  skyMeter,
  skyShare,
  stopHour,
  sunAt,
  sunExposure,
  sunPatch,
} from '../src/lib/sunPath'
import { defaultLighting, type BackdropBody, type Season } from '../src/lib/options'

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
      for (const stop of TIME_STOPS.filter((t) => t.id !== 'night')) {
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
    expect(clock(24)).toBe('0:00')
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

describe("the clock on a planet, at the latitude its figures stand at", () => {
  it('puts the sun where that place has it, south of the equator too, and goes back with no planet', () => {
    setLatitude(-30)
    try {
      expect(latitudeNow()).toBe(-30)
      expect(sunAt(12, 'equinox').elevation).toBeCloseTo(60, 6)
      // the midday sun stands the other way there: half a turn from where it does in the north
      expect(Math.abs(sunAt(12, 'equinox').swing)).toBeCloseTo(180, 6)
      // the clock's summer is the north's: the south's sun is lower then
      expect(sunAt(12, 'summer').elevation).toBeCloseTo(36.56, 2)
      expect(sunAt(12, 'winter').elevation).toBeCloseTo(83.44, 2)
      // the day still has its two twilights
      const [from, to] = dayRange('equinox')
      expect(from).toBeLessThan(12)
      expect(to).toBeGreaterThan(12)
      expect(from + to).toBeCloseTo(24, 6)
    } finally {
      setLatitude(null)
    }
    expect(latitudeNow()).toBe(LATITUDE)
    expect(sunAt(12, 'equinox').elevation).toBeCloseTo(90 - LATITUDE, 6)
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

  it('keeps the time through a change of season, into the night', () => {
    const winter = sunPatch(at(15, 0), 15, 'winter')
    expect(winter).toMatchObject({ sunTime: 15, sunSeason: 'winter' })
    expect(winter.sunElevation).toBeCloseTo(sunAt(15, 'winter').elevation, 9)
    expect(winter.sunAzimuth).toBeCloseTo(sunAt(15, 'winter').swing - sunAt(15, 'summer').swing, 9)
    // 20:30 is past the winter's twilight: night, the sun far under
    const night = sunPatch(at(20.5, 0), 20.5, 'winter')
    expect(night.sunTime).toBe(20.5)
    expect(night.sunElevation).toBeLessThan(-20)
    // the clock runs midnight to midnight
    expect(sunPatch(at(12, 0), 30).sunTime).toBe(24)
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

  it('has none for a sun higher or lower than the season takes it', () => {
    expect(followElevation({ sunAzimuth: 0, sunElevation: 50, sunTime: 14, sunSeason: 'winter' })).toBeNull()
    // a summer night at 45 degrees north goes no deeper than 21.6
    expect(followElevation({ sunAzimuth: 0, sunElevation: -30, sunTime: 23, sunSeason: 'summer' })).toBeNull()
    expect(followElevation({ sunAzimuth: 0, sunElevation: -9, sunTime: 19, sunSeason: 'summer' })).toBeCloseTo(hourAt(-9, 'summer', 'afternoon')!, 9)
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
    expect(4 * sunExposure(sky(-10))).toBeLessThan(1e8)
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

describe('the moon', () => {
  it('goes with the sun when new, and stands opposite it when full', () => {
    for (const s of SEASONS)
      for (const h of [8, 12, 17]) {
        expect(moonAt(h, s, 0).elevation, `${s} ${h}`).toBeCloseTo(sunAt(h, s).elevation, 6)
        expect(moonAt(h, s, 0).swing, `${s} ${h}`).toBeCloseTo(sunAt(h, s).swing, 6)
      }
    // a full moon at the equinox: highest at midnight, as high as the noon sun, where it stood
    expect(moonAt(24, 'equinox', 0.5).elevation).toBeCloseTo(90 - LATITUDE, 6)
    expect(moonAt(24, 'equinox', 0.5).swing).toBeCloseTo(0, 6)
    // it rises at sunset, so it is down at noon
    expect(moonAt(12, 'equinox', 0.5).elevation).toBeLessThan(-40)
  })

  it('is highest at sunset at its first quarter, at dawn at its last', () => {
    expect(moonAt(18, 'equinox', 0.25).swing).toBeCloseTo(0, 6)
    expect(moonAt(6, 'equinox', 0.75).swing).toBeCloseTo(0, 6)
    // a summer's full moon rides low, a winter's high: opposite the sun's season
    expect(moonAt(24, 'summer', 0.5).elevation).toBeLessThan(moonAt(24, 'winter', 0.5).elevation - 40)
  })

  it('gives a tenth of its full light at a quarter, none at new', () => {
    expect(moonLightShare(0)).toBeCloseTo(2.5e-6, 12)
    const q = moonLightShare(90) / moonLightShare(0)
    expect(q).toBeGreaterThan(0.07)
    expect(q).toBeLessThan(0.12)
    expect(moonLightShare(180)).toBe(0)
    expect(moonPhaseName(0)).toBe('New')
    expect(moonPhaseName(0.5)).toBe('Full')
    expect(moonPhaseName(0.3)).toBe('First quarter')
    expect(moonPhaseName(0.99)).toBe('New')
  })

  const night = (hour: number, phase: number, season: Season = 'equinox') => ({
    ...defaultLighting,
    envSource: 'sky' as const,
    sunAzimuth: 20,
    sunElevation: sunAt(hour, season).elevation,
    sunTime: hour,
    sunSeason: season,
    moonEnabled: true,
    moonPhase: phase,
  })

  it('is placed by the clock, turned with the sun, and lights the night', () => {
    const m = moonPlace(night(24, 0.5))!
    expect(m.elevation).toBeCloseTo(45, 6)
    expect(m.phaseAngle).toBeCloseTo(0, 3)
    expect(m.light).toBe(true)
    // the arc turns with the sun's azimuth: a full moon at midnight stands opposite the sun, which is
    // under the north then, where the noon sun stood
    expect(m.azimuth).toBeCloseTo(20 - 180, 6)
    // by day it is below the horizon, and the sun is the light
    expect(moonPlace(night(12, 0.5))!.light).toBe(false)
    // at dusk the twilight outshines it, a little later it takes over
    expect(moonPlace(night(18.2, 0.5))!.light).toBe(false)
    expect(moonPlace(night(20, 0.5))!.light).toBe(true)
    // off, or no physical sky: none
    expect(moonPlace({ ...night(24, 0.5), moonEnabled: false })).toBeNull()
    expect(moonPlace({ ...night(24, 0.5), envSource: 'studio' })).toBeNull()
  })

  it('is metered by its light at night, keeping three stops of the dark', () => {
    const full = night(24, 0.5)
    const k = sunExposure(full)
    // what the figure gets under it, opened up to the studio less three stops
    expect(k * moonLightShare(0) * skyLight(45)).toBeCloseTo(2 ** -3, 2)
    // a moonless night opens it up as far as it goes: there is nothing else to see by yet
    expect(sunExposure({ ...full, moonEnabled: false })).toBeGreaterThan(100 * k)
  })
})

describe('the night sky', () => {
  it("turns with the clock: the sidereal time is the sun's right ascension plus its hour angle", () => {
    // at the spring equinox the sun is at right ascension 0: noon puts 0 on the meridian, midnight 180
    const at = (hour: number, season: Season = 'equinox') => skyTurn({ sunAzimuth: 0, sunElevation: sunAt(hour, season).elevation, sunTime: hour, sunSeason: season })
    expect(at(12).siderealTime).toBeCloseTo(0, 6)
    expect(Math.abs(at(24).siderealTime)).toBeCloseTo(180, 6)
    expect(at(18).siderealTime).toBeCloseTo(90, 6)
    // in summer the sun stands at 6h: the summer's midnight sky is the winter's evening one turned on
    expect(at(24, 'summer').siderealTime).toBeCloseTo(-90, 6)
    // an hour turns it fifteen degrees
    expect(at(21).siderealTime - at(20).siderealTime).toBeCloseTo(15, 6)
  })

  it("turns with the sun's arc round the figure", () => {
    const L = { sunElevation: sunAt(15, 'summer').elevation, sunTime: 15, sunSeason: 'summer' as const }
    expect(skyTurn({ ...L, sunAzimuth: 40 }).turn - skyTurn({ ...L, sunAzimuth: 10 }).turn).toBeCloseTo(30, 6)
    // the meridian's south is where the noon sun stands
    expect(skyTurn({ ...L, sunAzimuth: sunAt(15, 'summer').swing + 25 }).turn).toBeCloseTo(25, 6)
  })

  it('lights a moonless night, so its meter has something to read', () => {
    const night = { ...defaultLighting, envSource: 'sky' as const, sunElevation: -40, sunTime: 24, sunSeason: 'winter' as const, moonEnabled: false }
    const k = sunExposure(night)
    // three stops of the night's dark and two more for a sky that lights the figure as brightly as it shows
    expect(k * NIGHT_GLOW_LIGHT).toBeCloseTo(2 ** -5, 2)
    expect(k).toBeLessThan(1e8)
    // without the night sky there is nothing: the meter opens as far as it goes
    expect(sunExposure({ ...night, nightSky: false })).toBeGreaterThan(10 * k)
  })
})

describe("a planet's other bodies", () => {
  // the giant of the user's sky: 1995 km across the half, 3991 km off, 30 degrees up, tan gas
  const giant: BackdropBody = { radius: 1995, distance: 3991, azimuth: 0, elevation: 30, color: '#c7ab88', kind: 'gas' }
  const albedo = (c: number) => ((c / 255 + 0.055) / 1.055) ** 2.4

  it("gives a far sphere's light: its disk times its face's mean, full with the sun behind the figures", () => {
    const far: BackdropBody = { ...giant, radius: 1, distance: 1000, color: '#808080' }
    const want = albedo(128) * 1e-6 * (0.6 + (0.4 * 2) / 3)
    expect(bodyLight(far, 180, -30, 48) / want).toBeCloseTo(1, 2)
    // a quarter, the sun beside it: less, and a crescent, the sun nearly behind it, far less
    const quarter = bodyLight(far, 90, 0, 48)
    const crescent = bodyLight(far, 0, 60, 48)
    expect(quarter).toBeLessThan(0.5 * want)
    expect(crescent).toBeLessThan(0.1 * quarter)
  })

  it("lights a giant's night as an overcast day, some ten thousand full moons", () => {
    const full = bodyLight(giant, 180, -30)
    // some 9-12% of the sun on a surface facing it (fv_world_light.cpp, test_fv_world_light.cpp)
    expect(full).toBeGreaterThan(0.06)
    expect(full).toBeLessThan(0.15)
    expect(full / 2.5e-6).toBeGreaterThan(1e4)
    // a moon-sized body far off gives a moon's light
    const moon: BackdropBody = { radius: 1737, distance: 384400, azimuth: 0, elevation: 30, color: '#616161', kind: 'rock' }
    expect(Math.log10(bodyLight(moon, 180, -30))).toBeCloseTo(Math.log10(2.5e-6), 0)
    // under the horizon, nothing
    expect(bodiesLight({ sunAzimuth: 180, sunElevation: -30 }, [{ ...giant, elevation: -10 }])).toBe(0)
  })

  it('meters a night under the giant for its light, not for the dark', () => {
    const night = { ...defaultLighting, envSource: 'sky' as const, sunElevation: -40, sunAzimuth: 180, sunTime: 24, sunSeason: 'winter' as const, moonEnabled: false }
    const dark = skyMeter(night, [])
    const lit = skyMeter(night, [giant])
    // the giant's light is the figure's: a hundred thousand times less exposure than the night's glow
    // asks for, about a day's (the night's three stops of dimming take its sixth of the studio's)
    expect(dark.figure / lit.figure).toBeGreaterThan(1e5)
    expect(lit.k).toBe(lit.figure)
    expect(lit.k).toBeLessThan(2)
    // by day it adds next to nothing
    const day = { ...night, sunElevation: 45, sunTime: 12 }
    expect(skyMeter(day, [giant]).k).toBe(skyMeter(day, []).k)
  })

  it("takes the bodies a standing planet's topic gives, none otherwise", () => {
    setSkyBodies([giant])
    expect(skyBodiesNow()).toEqual([giant])
    const night = { ...defaultLighting, envSource: 'sky' as const, sunElevation: -40, sunAzimuth: 180, sunTime: 24, sunSeason: 'winter' as const, moonEnabled: false }
    expect(sunExposure(night)).toBe(skyMeter(night, [giant]).k)
    setSkyBodies(null)
    expect(skyBodiesNow()).toEqual([])
  })
})
