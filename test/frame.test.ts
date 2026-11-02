import { describe, expect, it } from 'vitest'
import { FRAME_MARGIN, exportSize, fitRect, frameLabel, framedSize, guideRect } from '../src/lib/frame'

describe('fit mode', () => {
  it('a portrait frame in a wide viewport is a centred column, as tall as the viewport', () => {
    const r = fitRect(1600, 900, 4 / 5)
    expect(r.h).toBe(900)
    expect(r.w).toBeCloseTo(720)
    expect(r.x).toBeCloseTo(440)
    expect(r.y).toBe(0)
  })
  it('a wider frame than the viewport is a band, as wide as it', () => {
    const r = fitRect(1600, 900, 2.39)
    expect(r.w).toBe(1600)
    expect(r.h).toBeCloseTo(1600 / 2.39)
    expect(r.y).toBeCloseTo((900 - 1600 / 2.39) / 2)
  })
  it('no frame is the whole viewport', () => {
    expect(fitRect(1600, 900, 0)).toEqual({ x: 0, y: 0, w: 1600, h: 900 })
  })
})

describe('guide mode', () => {
  it('a frame of the view’s own shape is inset by the margin on every side', () => {
    const r = guideRect(16 / 9, 16 / 9)
    expect(r.w).toBeCloseTo(1 / (1 + FRAME_MARGIN))
    expect(r.h).toBeCloseTo(1 / (1 + FRAME_MARGIN))
  })
  it('a portrait frame in a wide view fits its height with the margin, and keeps its shape', () => {
    const view = 16 / 9
    const r = guideRect(view, 4 / 5)
    expect(r.h).toBeCloseTo(1 / (1 + FRAME_MARGIN))
    // its shape on screen: fractions times the view's own
    expect((r.w * view) / r.h).toBeCloseTo(4 / 5)
    expect(r.x + r.w / 2).toBeCloseTo(0.5)
  })
  it('a frame wider than the view fits its width', () => {
    const r = guideRect(4 / 3, 2.39)
    expect(r.w).toBeCloseTo(1 / (1 + FRAME_MARGIN))
    expect((r.w * (4 / 3)) / r.h).toBeCloseTo(2.39)
  })
  it('the frame never leaves the view, whatever the shapes', () => {
    for (const view of [0.5, 9 / 16, 1, 4 / 3, 16 / 9, 3])
      for (const frame of [9 / 16, 4 / 5, 1, 3 / 2, 2.39]) {
        const r = guideRect(view, frame)
        expect(r.x).toBeGreaterThan(0)
        expect(r.y).toBeGreaterThan(0)
        expect(r.x + r.w).toBeLessThan(1)
        expect(r.y + r.h).toBeLessThan(1)
      }
  })
})

describe('the frame’s export size and label', () => {
  it('keeps the viewport’s larger side', () => {
    expect(framedSize({ w: 1920, h: 1080 }, 4 / 5)).toEqual({ w: 1536, h: 1920 })
    expect(framedSize({ w: 1920, h: 1080 }, 16 / 9)).toEqual({ w: 1920, h: 1080 })
    expect(framedSize({ w: 1920, h: 1080 }, 0)).toEqual({ w: 1920, h: 1080 })
  })
  it('names the listed shapes and writes the rest as a ratio', () => {
    expect(frameLabel(4 / 5)).toBe('4:5')
    expect(frameLabel(1.85)).toBe('1.85:1')
  })
})

describe('an export’s size', () => {
  it('past the renderer’s largest side, is scaled down whole and keeps its shape', () => {
    expect(exportSize({ w: 12000, h: 6000 })).toEqual({ w: 8192, h: 4096 })
    expect(exportSize({ w: 3000, h: 9000 })).toEqual({ w: 2731, h: 8192 })
  })
  it('is as asked when it fits, and never below the smallest side', () => {
    expect(exportSize({ w: 1920, h: 1080 })).toEqual({ w: 1920, h: 1080 })
    expect(exportSize({ w: 5, h: 400 })).toEqual({ w: 16, h: 400 })
  })
})
