import { describe, expect, it } from 'vitest'
import { attachFailure, layoutFor, presentFailure, type PresentStatus } from '../../src/lib/native/presenter'

const status = (over: Partial<PresentStatus>): PresentStatus => ({ state: 'attached', width: 0, height: 0, presented: 0, dropped: 0, skipped: 0, inputMs: 0, inputMsLast: 0, inputSamples: 0, error: null, ...over })

describe('layoutFor', () => {
  const rect = { left: 0, top: 41, width: 800, height: 600 }

  it('is the viewport in device pixels', () => {
    expect(layoutFor(rect, 1)).toEqual({ x: 0, y: 41, width: 800, height: 600 })
    expect(layoutFor(rect, 2)).toEqual({ x: 0, y: 82, width: 1600, height: 1200 })
  })

  it('rounds each edge at fractional scales', () => {
    // 41 * 1.25 = 51.25 -> 51; the bottom 641 * 1.25 = 801.25 -> 801: 750 tall
    expect(layoutFor(rect, 1.25)).toEqual({ x: 0, y: 51, width: 1000, height: 750 })
    // 41 * 1.5 = 61.5 -> 62; the bottom 961.5 -> 962: 900 tall
    expect(layoutFor(rect, 1.5)).toEqual({ x: 0, y: 62, width: 1200, height: 900 })
  })

  it('meets a neighbour without a seam', () => {
    // its right edge rounds as the sidebar's left edge at the same CSS position does
    const l = layoutFor({ left: 0.4, top: 0, width: 100.3, height: 10 }, 1.5)
    expect(l.x + l.width).toBe(Math.round(100.7 * 1.5))
  })
})

describe('presentFailure', () => {
  it('is null while presenting or hidden', () => {
    expect(presentFailure(status({}))).toBeNull()
    expect(presentFailure(status({ state: 'hidden' }))).toBeNull()
    expect(presentFailure(null)).toBeNull()
  })

  it("names the renderer's error once it detached", () => {
    expect(presentFailure(status({ state: 'detached', error: 'Present (device removed) failed' }))).toBe('Present (device removed) failed')
    expect(presentFailure(status({ state: 'detached' }))).toBe('the renderer stopped presenting')
  })
})

describe('attachFailure', () => {
  it('is null for an attach that took', () => {
    expect(attachFailure({ ok: true, status: status({}) })).toBeNull()
  })

  it("names the renderer's or the call's reason", () => {
    expect(attachFailure({ ok: false, status: status({ state: 'detached', error: 'no LUID' }) })).toBe('no LUID')
    expect(attachFailure(null, 'the renderer is older than the app (no /present)')).toBe('the renderer is older than the app (no /present)')
    expect(attachFailure(null)).toBe('no answer')
  })
})
