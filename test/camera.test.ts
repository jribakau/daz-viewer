// A physical camera's exposure: aperture, shutter and ISO against the light, calibrated so the
// physical sky's daylight takes the settings a photographer's rules give.
import { describe, expect, it } from 'vitest'
import { CD_PER_UNIT, ISOS, SHUTTERS, cameraExposure, ev100, nearestStop, parseShutter, shutterFor, shutterLabel, shutterLimit } from '../src/lib/camera'
import { skyLight } from '../src/lib/sunPath'

describe('the exposure triangle', () => {
  it('is EV100 as a light meter has it: sunny 16 is about 15', () => {
    expect(ev100(16, 1 / 100, 100)).toBeCloseTo(14.64, 2)
    expect(ev100(1, 1, 100)).toBe(0)
    // a stop on any of the three is one EV
    expect(ev100(2.8, 1 / 250, 100) - ev100(2, 1 / 250, 100)).toBeCloseTo(1, 1)
    expect(ev100(4, 1 / 125, 100) - ev100(4, 1 / 250, 100)).toBeCloseTo(-1, 9)
    expect(ev100(4, 1 / 250, 200) - ev100(4, 1 / 250, 100)).toBeCloseTo(-1, 9)
  })

  it('lets in twice the light a stop', () => {
    const base = cameraExposure(4, 1 / 250, 100)
    expect(cameraExposure(4, 1 / 125, 100) / base).toBeCloseTo(2, 9)
    expect(cameraExposure(4, 1 / 250, 200) / base).toBeCloseTo(2, 9)
    expect(cameraExposure(5.6, 1 / 250, 100) / base).toBeCloseTo(0.51, 2)
  })

  it('puts a white card in full sun near the top at sunny 16', () => {
    // the measured card: 6.6 units of illuminance under the sun overhead, 120,000 lux; white, so
    // its radiance is that over pi. Sunny 16 brings it to about 1: just short of clipping
    const card = 6.6049 / Math.PI
    expect(card * CD_PER_UNIT).toBeCloseTo(120000 / Math.PI, -3)
    expect(card * cameraExposure(16, 1 / 100, 100)).toBeGreaterThan(0.9)
    expect(card * cameraExposure(16, 1 / 100, 100)).toBeLessThan(1.4)
  })

  it('gives back the shutter for an exposure', () => {
    for (const [N, S] of [[2.8, 100], [8, 400], [1.4, 3200]]) expect(cameraExposure(N, shutterFor(0.7, N, S), S)).toBeCloseTo(0.7, 9)
    // the app's daylight at f/2.8, ISO 100 wants about 1/2000 s
    expect(1 / shutterFor(1, 2.8, 100)).toBeGreaterThan(1500)
    expect(1 / shutterFor(1, 2.8, 100)).toBeLessThan(2500)
    expect(skyLight(68)).toBeGreaterThan(1)
  })
})

describe('the dials', () => {
  it('run in third stops from 1/8000 s to 30 s and ISO 50 to 25600', () => {
    expect(SHUTTERS[0]).toBe(1 / 8000)
    expect(SHUTTERS.at(-1)).toBe(30)
    for (let i = 1; i < SHUTTERS.length; i++) expect(SHUTTERS[i]).toBeGreaterThan(SHUTTERS[i - 1])
    expect(ISOS[0]).toBe(50)
    expect(ISOS.at(-1)).toBe(25600)
    expect(shutterLimit(1e-5)).toBe(1 / 8000)
    expect(shutterLimit(100)).toBe(30)
  })

  it('say and read shutter times as a camera does', () => {
    expect(shutterLabel(1 / 250)).toBe('1/250')
    expect(shutterLabel(0.5)).toBe('0.5"')
    expect(shutterLabel(2)).toBe('2"')
    expect(shutterLabel(30)).toBe('30"')
    expect(parseShutter('1/250')).toBeCloseTo(1 / 250, 12)
    expect(parseShutter('250')).toBeCloseTo(1 / 250, 12)
    expect(parseShutter('2"')).toBe(2)
    expect(parseShutter('0.5 s')).toBe(0.5)
    expect(parseShutter('fast')).toBeNaN()
  })

  it('find the nearest stop on a log scale, none for no value', () => {
    expect(SHUTTERS[nearestStop(SHUTTERS, 1 / 1913)]).toBe(1 / 2000)
    expect(ISOS[nearestStop(ISOS, 110)]).toBe(100)
    expect(nearestStop(SHUTTERS, NaN)).toBeNaN()
    expect(nearestStop(ISOS, 0)).toBeNaN()
  })
})
