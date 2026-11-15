import { describe, expect, it } from 'vitest'
import {
  centreOf,
  distanceFromLineKm,
  distanceKm,
  formatLatLon,
  gridStep,
  latLonAt,
  outline,
  panBy,
  pointIn,
  square,
  viewAround,
  wholePlanet,
  zoomAt,
} from '../../src/lib/native/planetMap'

describe('a planet map', () => {
  it('has a latitude and longitude where its pixels are, and the way back', () => {
    const v = viewAround([30, 14], 10, 800, 400)
    expect(centreOf(v)[0]).toBeCloseTo(30)
    expect(centreOf(v)[1]).toBeCloseTo(14)
    // true to shape at its middle: as wide as tall over the cosine there
    expect((v.east - v.west) * Math.cos((30 * Math.PI) / 180)).toBeCloseTo(20)
    const at = latLonAt(v, 800, 400, 123, 321)
    const back = pointIn(v, 800, 400, at)
    expect(back[0]).toBeCloseTo(123)
    expect(back[1]).toBeCloseTo(321)
    const middle = pointIn(v, 800, 400, [30, 14])
    expect(middle[0]).toBeCloseTo(400)
    expect(middle[1]).toBeCloseTo(200)
  })

  it('takes the longitude round where a window runs past 180', () => {
    const v = { west: 170, east: 200, south: -10, north: 10 }
    expect(pointIn(v, 300, 200, [0, -175])[0]).toBeCloseTo(150)
    expect(latLonAt(v, 300, 200, 150, 100)[1]).toBeCloseTo(-175)
  })

  it('never reaches past a pole nor round more than once', () => {
    const north = viewAround([88, 0], 10, 400, 400)
    expect(north.north).toBe(90)
    expect(north.south).toBe(80)
    expect(viewAround([0, 0], 500, 4000, 100).east - viewAround([0, 0], 500, 4000, 100).west).toBe(360)
    const whole = wholePlanet(1000, 400)
    expect([whole.west, whole.east, whole.south, whole.north]).toEqual([-180, 180, -72, 72])
    expect(wholePlanet(400, 400).north).toBe(90)
  })

  it('zooms about the pointer, which stays on the same ground', () => {
    const v = viewAround([10, 20], 40, 1000, 500)
    const under = latLonAt(v, 1000, 500, 700, 150)
    const near = zoomAt(v, 1000, 500, 700, 150, 0.5, 0.01)
    expect(near.north - near.south).toBeCloseTo(20)
    const still = latLonAt(near, 1000, 500, 700, 150)
    expect(still[0]).toBeCloseTo(under[0])
    expect(still[1]).toBeCloseTo(under[1])
    // and no nearer than the least
    expect(zoomAt(near, 1000, 500, 0, 0, 1e-6, 0.01).north - zoomAt(near, 1000, 500, 0, 0, 1e-6, 0.01).south).toBeCloseTo(0.01)
  })

  it('pans as the ground follows the pointer, and squares up again', () => {
    const v = viewAround([0, 0], 20, 400, 200)
    const moved = panBy(v, 400, 200, 100, -50)
    // the ground under (200, 100) is now under (300, 50)
    const before = latLonAt(v, 400, 200, 200, 100)
    const after = latLonAt(moved, 400, 200, 300, 50)
    expect(after[0]).toBeCloseTo(before[0])
    expect(after[1]).toBeCloseTo(before[1])
    // far round, its longitude stays within a turn
    let far = v
    for (let k = 0; k < 50; k++) far = panBy(far, 400, 200, -400, 0)
    expect(Math.abs(centreOf(far)[1])).toBeLessThanOrEqual(180)
    const sq = square(panBy(v, 400, 200, 0, 150), 400, 200)
    expect((sq.east - sq.west) * Math.cos((centreOf(sq)[0] * Math.PI) / 180)).toBeCloseTo(40)
  })

  it('draws a few grid lines whatever the zoom, and writes a place as a file does', () => {
    for (const tall of [180, 60, 10, 1, 0.1]) expect(tall / gridStep(tall)).toBeGreaterThanOrEqual(3.5)
    expect(formatLatLon([30.123456, 14.98765], 0.01)).toBe('[30.12, 14.99]')
    expect(formatLatLon([30.123456, 194.98765], 0.5)).toBe('[30.1, -165.0]')
  })

  it("outlines a region's reach on the sphere: a ring round a point, a band round an arc", () => {
    const R = 100
    const ring = outline([30, 14], [30, 14], 15, R)
    for (const p of ring) expect(distanceKm(p, [30, 14], R)).toBeCloseTo(15, 5)
    const band = outline([38, -12], [-8, 18], 12, R)
    // every point of it its width from the arc, round its ends too
    for (const p of band) expect(distanceFromLineKm(p, [38, -12], [-8, 18], R)).toBeCloseTo(12, 5)
    expect(distanceFromLineKm([38, -12], [38, -12], [-8, 18], R)).toBeCloseTo(0, 9)
    expect(distanceFromLineKm([30, 14], [30, 14], [30, 14], R)).toBeCloseTo(0, 9)
    // its longitudes run on across ±180
    const across = outline([0, 179], [0, 179], 50, R)
    for (let k = 1; k < across.length; k++) expect(Math.abs(across[k][1] - across[k - 1][1])).toBeLessThan(180)
  })
})
