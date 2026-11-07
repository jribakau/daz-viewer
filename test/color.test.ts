// The colour picker's arithmetic: text it reads, HSV both ways (keeping the hue through grey), the
// colour temperatures of the light swatches, the recent colours, and the harmonies on a painter's wheel.

import { describe, expect, it } from 'vitest'
import { EYE_SWATCHES, HARMONY_SCHEMES, LIGHT_SWATCHES, SCLERA_SWATCHES, harmonyRows, hexToHsv, hexToRgb, hsvToHex, kelvinToHex, parseColor, pushRecentColor, rgbHueToRyb, rgbToHex, rybHueToRgb } from '../src/lib/color'

describe('parseColor', () => {
  it('reads short and long hex, with or without #, and rgb()', () => {
    expect(parseColor('#abc')).toBe('#aabbcc')
    expect(parseColor('ABC')).toBe('#aabbcc')
    expect(parseColor('#A0C4FF')).toBe('#a0c4ff')
    expect(parseColor('  a0c4ff ')).toBe('#a0c4ff')
    expect(parseColor('rgb(255, 128, 0)')).toBe('#ff8000')
    expect(parseColor('rgb(1 2 3)')).toBe('#010203')
  })

  it('refuses what is not a colour', () => {
    for (const t of ['#12345', 'xyz', '', '#', '#gggggg', 'rgb(256,0,0)', 'rgb(1,2)', '#1234567']) expect(parseColor(t), t).toBeNull()
  })
})

describe('hex, rgb and hsv', () => {
  it('goes hex to rgb and back, clamping', () => {
    expect(hexToRgb('#ff8000')).toEqual([255, 128, 0])
    expect(rgbToHex([255, 128, 0])).toBe('#ff8000')
    expect(rgbToHex([300, -4, 127.6])).toBe('#ff0080')
  })

  it('round-trips every colour of a seeded sample through HSV', () => {
    let seed = 12345
    const next = () => (seed = (seed * 1103515245 + 12345) % 2 ** 31)
    for (let i = 0; i < 4096; i++) {
      const hex = rgbToHex([next() % 256, next() % 256, next() % 256])
      expect(hsvToHex(hexToHsv(hex)), hex).toBe(hex)
    }
  })

  it('knows the primaries and grey', () => {
    expect(hexToHsv('#ff0000')).toEqual({ h: 0, s: 1, v: 1 })
    expect(hexToHsv('#00ff00')).toEqual({ h: 120, s: 1, v: 1 })
    expect(hexToHsv('#0000ff')).toEqual({ h: 240, s: 1, v: 1 })
    expect(hsvToHex({ h: 0, s: 0, v: 0.5 })).toBe('#808080')
  })

  it('keeps the hue through grey, and the hue and saturation through black', () => {
    const prev = { h: 200, s: 0.7, v: 0.6 }
    expect(hexToHsv('#808080', prev)).toEqual({ h: 200, s: 0, v: 128 / 255 })
    expect(hexToHsv('#000000', prev)).toEqual({ h: 200, s: 0.7, v: 0 })
    expect(hexToHsv('#808080').h).toBe(0)
    // a colour with a hue takes its own
    expect(hexToHsv('#00ff00', prev).h).toBe(120)
  })
})

describe('kelvinToHex', () => {
  it('runs from candle orange to sky blue', () => {
    const [r19, g19, b19] = hexToRgb(kelvinToHex(1900))
    expect(r19).toBeGreaterThan(g19)
    expect(g19).toBeGreaterThan(b19)
    expect(hexToRgb(kelvinToHex(6500)).every((c) => c >= 0xf0)).toBe(true)
    const [r10k, , b10k] = hexToRgb(kelvinToHex(10000))
    expect(b10k).toBeGreaterThanOrEqual(r10k)
  })

  it('gets bluer as it gets hotter', () => {
    let last = -1
    for (let k = 1000; k <= 20000; k += 250) {
      const b = hexToRgb(kelvinToHex(k))[2]
      expect(b, `${k} K`).toBeGreaterThanOrEqual(last)
      last = b
    }
  })
})

describe('pushRecentColor', () => {
  it('puts the newest first, once whatever its case, and keeps a few', () => {
    expect(pushRecentColor(['#111111', '#222222'], '#333333')).toEqual(['#333333', '#111111', '#222222'])
    expect(pushRecentColor(['#111111', '#AABBCC', '#222222'], '#aabbcc')).toEqual(['#aabbcc', '#111111', '#222222'])
    const many = Array.from({ length: 12 }, (_, i) => `#0000${i.toString(16).padStart(2, '0')}`)
    const out = pushRecentColor(many, '#ffffff')
    expect(out).toHaveLength(12)
    expect(out[0]).toBe('#ffffff')
    expect(out).not.toContain('#00000b')
    expect(pushRecentColor(['#111111', '#222222', '#333333'], '#444444', 2)).toEqual(['#444444', '#111111'])
  })
})

describe('swatches', () => {
  it('are colours with names', () => {
    for (const s of [...EYE_SWATCHES, ...SCLERA_SWATCHES, ...LIGHT_SWATCHES]) {
      expect(parseColor(s.color), s.name).toBe(s.color)
      expect(s.name.length).toBeGreaterThan(0)
    }
    expect(LIGHT_SWATCHES[0].name).toBe('Candle 1900 K')
    expect(LIGHT_SWATCHES.at(-1)!.name).toMatch(/10000 K$/)
    expect(SCLERA_SWATCHES[0].color).toBe('#ffffff')
  })
})

describe("harmony on the painter's wheel", () => {
  const hueOf = (hex: string) => hexToHsv(hex).h
  // how far two screen hues are apart, either way round
  const apart = (a: number, b: number) => Math.min(Math.abs(a - b), 360 - Math.abs(a - b))

  it("maps the screen hue to the painter's and back", () => {
    for (let h = 0; h < 360; h += 7.5) expect(rybHueToRgb(rgbHueToRyb(h))).toBeCloseTo(h, 9)
    expect(rgbHueToRyb(0)).toBe(0)
    expect(rgbHueToRyb(60)).toBe(120) // yellow a third of the way round, a primary
    expect(rgbHueToRyb(225)).toBe(240) // blue the third primary
    expect(rgbHueToRyb(-30)).toBeCloseTo(rgbHueToRyb(330), 9)
  })

  it("pairs opposites as a painter's wheel does", () => {
    const opposite = (hex: string) => hueOf(harmonyRows(hex, 'complementary')![0].tones[1].color)
    expect(apart(opposite('#d02020'), 120)).toBeLessThan(4) // red, green
    expect(apart(opposite('#2040d0'), 35)).toBeLessThan(6) // blue, orange
    expect(apart(opposite('#d0d020'), 280)).toBeLessThan(4) // yellow, violet
  })

  it("makes red's triad the other two primaries", () => {
    const [a, b] = harmonyRows('#d02020', 'triadic')!.map((r) => hueOf(r.tones[1].color))
    expect(apart(a, 60)).toBeLessThan(4) // yellow
    expect(apart(b, 225)).toBeLessThan(4) // blue
  })

  it('gives each partner a light, the colour as it is, and a dark', () => {
    const anchor = '#b0562b' // copper
    const { s, v } = hexToHsv(anchor)
    for (const sc of HARMONY_SCHEMES.filter((x) => x.id !== 'mono')) {
      const rows = harmonyRows(anchor, sc.id)!
      expect(rows.map((r) => r.turn)).toEqual(sc.turns)
      for (const r of rows) {
        const [light, mid, dark] = r.tones.map((t) => hexToHsv(t.color))
        expect(light.v).toBeGreaterThan(mid.v)
        expect(light.s).toBeLessThan(mid.s)
        expect(mid.s).toBeCloseTo(s, 1)
        expect(mid.v).toBeCloseTo(v, 1)
        expect(dark.v).toBeLessThan(mid.v * 0.5)
        for (const t of r.tones) expect(parseColor(t.color)).toBe(t.color)
      }
    }
    // the neighbours are near, either side
    const [left, right] = harmonyRows(anchor, 'analogous')!.map((r) => hueOf(r.tones[1].color))
    expect(apart(left, hueOf(anchor))).toBeLessThan(40)
    expect(apart(right, hueOf(anchor))).toBeLessThan(40)
  })

  it("keeps a grey's harmonies to its own lighter and darker", () => {
    expect(harmonyRows('#808080', 'complementary')).toBeNull()
    const mono = harmonyRows('#808080', 'mono')!
    expect(mono).toHaveLength(1)
    const vs = mono[0].tones.map((t) => hexToHsv(t.color).v)
    expect(vs).toEqual([...vs].sort((a, b) => b - a)) // lightest to darkest
    for (const t of mono[0].tones) expect(hexToHsv(t.color).s).toBe(0)
  })
})
