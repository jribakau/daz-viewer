// The colour picker's arithmetic: text it reads, HSV both ways (keeping the hue through grey), the
// colour temperatures of the light swatches, and the recent colours.

import { describe, expect, it } from 'vitest'
import { EYE_SWATCHES, LIGHT_SWATCHES, SCLERA_SWATCHES, hexToHsv, hexToRgb, hsvToHex, kelvinToHex, parseColor, pushRecentColor, rgbToHex } from '../src/lib/color'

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
