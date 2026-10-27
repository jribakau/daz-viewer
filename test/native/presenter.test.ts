import { describe, expect, it } from 'vitest'
import { attachFailure, layoutFor, presentFailure, type PresentStatus } from '../../src/lib/native/presenter'

const status = (over: Partial<PresentStatus>): PresentStatus => ({ state: 'attached', width: 0, height: 0, presented: 0, dropped: 0, skipped: 0, error: null, ...over })

describe('layoutFor', () => {
  const rect = { left: 0, top: 41, width: 800, height: 600 }

  it('places a frame of the viewport size at 1:1', () => {
    expect(layoutFor(rect, 1, { width: 800, height: 600 })).toEqual({ x: 0, y: 41, scaleX: 1, scaleY: 1 })
    expect(layoutFor(rect, 2, { width: 1600, height: 1200 })).toEqual({ x: 0, y: 82, scaleX: 1, scaleY: 1 })
  })

  it('rounds each edge at fractional scales', () => {
    // 41 * 1.25 = 51.25 -> 51; the bottom 641 * 1.25 = 801.25 -> 801: 750 tall
    expect(layoutFor(rect, 1.25, { width: 1000, height: 750 })).toEqual({ x: 0, y: 51, scaleX: 1, scaleY: 1 })
    // 41 * 1.5 = 61.5 -> 62; the bottom 961.5 -> 962: 900 tall
    expect(layoutFor(rect, 1.5, { width: 1200, height: 900 })).toEqual({ x: 0, y: 62, scaleX: 1, scaleY: 1 })
  })

  it('stretches a smaller frame over the viewport', () => {
    // Max resolution capped the frame at half the viewport's device pixels
    const l = layoutFor(rect, 2, { width: 800, height: 600 })
    expect(l.scaleX).toBe(2)
    expect(l.scaleY).toBe(2)
    // a resize on its way: the old frame fills the new viewport
    expect(layoutFor({ ...rect, width: 1000 }, 1, { width: 800, height: 600 }).scaleX).toBe(1.25)
  })

  it('leaves the scale alone for an empty frame or viewport', () => {
    expect(layoutFor(rect, 1, { width: 0, height: 0 })).toEqual({ x: 0, y: 41, scaleX: 1, scaleY: 1 })
    expect(layoutFor({ ...rect, width: 0, height: 0 }, 1, { width: 800, height: 600 })).toEqual({ x: 0, y: 41, scaleX: 1, scaleY: 1 })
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
