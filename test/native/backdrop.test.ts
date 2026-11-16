import { describe, expect, it } from 'vitest'
import {
  backdropBodies,
  backdropFromRaster,
  backdropFromTopic,
  backdropLatitude,
  backdropPatch,
  backdropPlaces,
  backdropStanding,
  viewOfPlace,
  readPlanetSpots,
  planetSpotLabel,
  planetGotoArgs,
  needsPlants,
  usesPlants,
  nextSeed,
  readBackdrop,
  withoutBackdrop,
  BACKDROP_SEEDS,
} from '../../src/lib/native/backdrop'
import { defaultBackdrop, defaultBody, defaultRaster, type BackdropOptions } from '../../src/lib/options'

const meadow: BackdropOptions = {
  kind: 'meadow',
  seed: 5,
  size: 80,
  density: 1.5,
  relief: 0.5,
  air: 9,
  mature: true,
  wind: 40,
  windFrom: -30,
  radius: 35,
  sea: 0.3,
  waves: 0.8,
  places: 1.5,
  planet: 'home',
  bodies: [{ radius: 6, distance: 300, azimuth: 35, elevation: 22, color: '#b8b2a8', kind: 'rock' }],
}

describe('the backdrop, a state of its own', () => {
  it('sends everything the panel sets, and reads it back from the topic', () => {
    expect(backdropPatch(meadow)).toEqual(meadow)
    // none is sent as none, so a renderer that has one takes it down
    expect(backdropPatch(defaultBackdrop)).toMatchObject({ kind: 'none' })
    // the renderer's own words about it, state and plants, are not the panel's to keep
    const back = backdropFromTopic({ ...meadow, state: 'ready', plants: 86000 })
    expect(back).toEqual(meadow)
    expect(back).not.toHaveProperty('state')
    expect(back).not.toHaveProperty('plants')
  })

  it('reads nothing from what is no backdrop topic', () => {
    // a renderer from before protocol 70 has no such topic: the panel's stays
    expect(backdropFromTopic(undefined)).toBeNull()
    expect(backdropFromTopic(null)).toBeNull()
    expect(backdropFromTopic({ state: 'off' })).toBeNull()
    expect(backdropFromTopic([])).toBeNull()
  })

  it('says whether it stands and how many plants, off with no topic', () => {
    expect(backdropStanding(undefined)).toEqual({ state: 'off', plants: 0 })
    expect(backdropStanding({ ...meadow, state: 'loading' })).toEqual({ state: 'loading', plants: 0 })
    expect(backdropStanding({ ...meadow, state: 'ready', plants: 86000 })).toEqual({ state: 'ready', plants: 86000 })
    // a planet's places, and a view of the nearest from the figures' side of it
    expect(backdropPlaces(undefined)).toEqual({ settled: 0, nearest: null })
    expect(backdropPlaces({ settled: 12, nearest: null })).toEqual({ settled: 12, nearest: null })
    expect(backdropPlaces({ settled: 12, nearest: { at: [300, 2, 400], radius: 60 } })).toEqual({ settled: 12, nearest: { at: [300, 2, 400], radius: 60 } })
    expect(backdropPlaces({ settled: 12, nearest: { at: [300, 'x', 400], radius: 60 } }).nearest).toBeNull()
    // a place the planet file names comes with its name; anything else for one is none
    expect(backdropPlaces({ settled: 12, nearest: { at: [300, 2, 400], radius: 60, name: 'Hollin' } }).nearest?.name).toBe('Hollin')
    expect(backdropPlaces({ settled: 12, nearest: { at: [300, 2, 400], radius: 60, name: 4 } }).nearest).toEqual({ at: [300, 2, 400], radius: 60 })
    const view = viewOfPlace({ at: [300, 2, 400], radius: 60 })
    expect(view.target).toEqual([300, 6, 400])
    expect(Math.hypot(view.position[0] - 300, view.position[2] - 400)).toBeCloseTo(56)
    expect(Math.hypot(view.position[0], view.position[2])).toBeCloseTo(500 - 56)
    expect(view.position[1]).toBeCloseTo(13.2)
  })

  it('reads a saved one over the defaults, within the ranges the renderer takes', () => {
    expect(readBackdrop(undefined)).toEqual(defaultBackdrop)
    expect(readBackdrop('meadow')).toEqual(defaultBackdrop)
    // one saved before a value was added takes that value's default
    expect(readBackdrop({ kind: 'forest', seed: 3 })).toEqual({ ...defaultBackdrop, kind: 'forest', seed: 3 })
    expect(readBackdrop(meadow)).toEqual(meadow)
    // what makes no sense is left at its default, and a number is held to its range
    expect(readBackdrop({ kind: 'jungle', size: 5000, density: 0, relief: 'steep', air: 99, mature: 1, wind: -5, seed: 2.6 })).toEqual({
      ...defaultBackdrop,
      size: 200,
      density: 0.25,
      air: 20,
      wind: 0,
      seed: 3,
    })
    // where the wind blows from wraps round, as the renderer wraps it
    expect(readBackdrop({ windFrom: 270 }).windFrom).toBe(-90)
    expect(readBackdrop({ windFrom: -450 }).windFrom).toBe(-90)
    // read whole, so nothing of the one before it is left: a file with none takes one down
    expect(readBackdrop({}).kind).toBe('none')
  })

  it('shuffles to the next arrangement, round again at the last the renderer takes', () => {
    expect(nextSeed(1)).toBe(2)
    expect(nextSeed(BACKDROP_SEEDS)).toBe(0)
  })

  it('takes a planet, which needs no plants, its radius and sea held to their ranges', () => {
    expect(readBackdrop({ kind: 'planet', radius: 500, sea: 2 })).toEqual({ ...defaultBackdrop, kind: 'planet', radius: 100, sea: 0.9 })
    expect(readBackdrop({ kind: 'planet', radius: 0 }).radius).toBe(2)
    // its sea's waves too, 0 a still sea
    expect(readBackdrop({ kind: 'planet', waves: 3 }).waves).toBe(1)
    expect(readBackdrop({ kind: 'planet', waves: 0 }).waves).toBe(0)
    expect(readBackdrop({ kind: 'planet' }).waves).toBe(defaultBackdrop.waves)
    // and what people left on it: none at 0, as its catalogue has it when nothing is saved
    expect(readBackdrop({ kind: 'planet', places: 5 }).places).toBe(2)
    expect(readBackdrop({ kind: 'planet', places: 0 }).places).toBe(0)
    expect(readBackdrop({ kind: 'planet' }).places).toBe(1)
    // and which planet, when it is one an author made: a file's id, never a path
    expect(readBackdrop({ kind: 'planet', planet: 'old-world_2' }).planet).toBe('old-world_2')
    expect(readBackdrop({ kind: 'planet', planet: '../home' }).planet).toBe('')
    expect(readBackdrop({ kind: 'planet', planet: 7 }).planet).toBe('')
    expect(readBackdrop({ kind: 'planet' }).planet).toBe('')
    expect(needsPlants('planet')).toBe(false)
    expect(needsPlants('none')).toBe(false)
    expect(needsPlants('meadow')).toBe(true)
    expect(needsPlants('forest')).toBe(true)
    // a planet stands without the plants, and is planted with them when they are there
    expect(usesPlants('planet')).toBe(true)
    expect(usesPlants('meadow')).toBe(true)
    expect(usesPlants('none')).toBe(false)
  })

  it("takes a planet's bodies: at most four, each held to its ranges, what is missing the default's", () => {
    const read = readBackdrop({ kind: 'planet', bodies: [{ radius: 9000, distance: 3, azimuth: 450, elevation: 120, color: 'orange', kind: 'gas' }, {}, 7, {}, {}] })
    expect(read.bodies).toHaveLength(4)
    // no nearer than twice its radius, as the renderer keeps it
    expect(read.bodies[0]).toEqual({ radius: 5000, distance: 10000, azimuth: 90, elevation: 90, color: defaultBody.color, kind: 'gas' })
    expect(read.bodies[1]).toEqual(defaultBody)
    expect(read.bodies[2]).toEqual(defaultBody)
    // none saved is the default's one moon; an empty list is an empty sky
    expect(readBackdrop({ kind: 'planet' }).bodies).toEqual([defaultBody])
    expect(readBackdrop({ kind: 'planet', bodies: [] }).bodies).toEqual([])
    // the patch carries copies, not the panel's own objects
    const patch = backdropPatch(read)
    expect(patch.bodies).toEqual(read.bodies)
    expect(patch.bodies[0]).not.toBe(read.bodies[0])
  })

  it("reads where on a planet the figures stand, which is the topic's to say", () => {
    expect(backdropLatitude({ kind: 'planet', state: 'ready', latitude: -28.5 })).toBe(-28.5)
    expect(backdropLatitude({ kind: 'meadow', state: 'ready', latitude: null })).toBeNull()
    expect(backdropLatitude(undefined)).toBeNull()
    expect(backdropFromTopic({ ...meadow, latitude: 12 })).not.toHaveProperty('latitude')
  })

  it("reads the bodies in a planet's sky from the topic while one stands, each within its range", () => {
    const body = { radius: 1995, distance: 3991, azimuth: -63, elevation: 30, color: '#c7ab88', kind: 'gas' }
    expect(backdropBodies({ kind: 'planet', state: 'ready', latitude: 10, bodies: [body, { ...body, elevation: 200 }] })).toEqual([
      body,
      { ...body, elevation: 90 },
    ])
    expect(backdropBodies({ kind: 'planet', state: 'making', latitude: null, bodies: [body] })).toBeNull()
    expect(backdropBodies(undefined)).toBeNull()
  })
})

describe('a backdrop saved among the raster options, before it was its own', () => {
  const old = { ...defaultRaster, backdrop: 'meadow', backdropSeed: 7, backdropSize: 90, backdropWind: 25 }

  it('is found there and read under its own names', () => {
    expect(backdropFromRaster(old)).toEqual({ kind: 'meadow', seed: 7, size: 90, wind: 25 })
    expect(readBackdrop(backdropFromRaster(old))).toEqual({ ...defaultBackdrop, kind: 'meadow', seed: 7, size: 90, wind: 25 })
  })

  it('is none when the options hold none', () => {
    expect(backdropFromRaster(defaultRaster)).toBeNull()
    expect(backdropFromRaster(undefined)).toBeNull()
    // sliders without a kind are no backdrop
    expect(backdropFromRaster({ backdropSize: 90 })).toBeNull()
    expect(readBackdrop(backdropFromRaster({ ground: 'floor' }))).toEqual(defaultBackdrop)
  })

  it('leaves the raster options without it', () => {
    expect(withoutBackdrop(old)).toEqual(defaultRaster)
    expect(withoutBackdrop(defaultRaster)).toEqual(defaultRaster)
  })
})

describe("a planet's Go to", () => {
  const reply = {
    places: [
      { name: 'where the figures stand', kind: 'home', at: [30, 14], distance: 0 },
      { name: 'Hollin', kind: 'place', at: [31, 15.5], distance: 2620.4, site: 3 },
      { name: 'the nearest wood', kind: 'ground', at: [29.2, 13], distance: 21_400 },
      { name: '', kind: 'region', at: [1, 2], distance: 5 },
      { name: 'broken', kind: 'region', at: [1], distance: 5 },
      { name: 'not a number', kind: 'peak', at: [1, Number.NaN], distance: 5 },
      { name: 'a bad site', kind: 'place', at: [1, 2], distance: 700, site: -1 },
    ],
  }

  it('reads the places whole enough to go to, in order', () => {
    const spots = readPlanetSpots(reply)
    expect(spots.map((p) => p.name)).toEqual(['where the figures stand', 'Hollin', 'the nearest wood', 'a bad site'])
    expect(spots[1]).toEqual({ name: 'Hollin', kind: 'place', at: [31, 15.5], distance: 2620.4, site: 3 })
    expect(spots[3].site).toBeUndefined()
    expect(readPlanetSpots(null)).toEqual([])
    expect(readPlanetSpots({ places: 'no' })).toEqual([])
  })

  it('labels them with a capital and how far, but home', () => {
    const [home, hollin, wood, near] = readPlanetSpots(reply)
    expect(planetSpotLabel(home)).toBe('Where the figures stand')
    expect(planetSpotLabel(hollin)).toBe('Hollin · 2.6 km')
    expect(planetSpotLabel(wood)).toBe('The nearest wood · 21 km')
    expect(planetSpotLabel(near)).toBe('A bad site · 700 m')
  })

  it('sends a named place by its site, and anything else by where it is', () => {
    const [home, hollin, wood] = readPlanetSpots(reply)
    expect(planetGotoArgs(hollin)).toEqual({ at: [31, 15.5], kind: 'place', site: 3 })
    expect(planetGotoArgs(wood)).toEqual({ at: [29.2, 13], kind: 'ground' })
    expect(planetGotoArgs(home)).toEqual({ at: [30, 14], kind: 'home' })
  })
})
