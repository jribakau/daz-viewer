// Where the colour picker opens beside its swatch: below and right-aligned, above when only that
// side has room, inside the window, and scrolling when neither side holds it.

import { describe, expect, it } from 'vitest'
import { placePopover } from '../src/lib/popover'

const viewport = { w: 1200, h: 800 }
const size = { w: 232, h: 300 }
const anchor = (left: number, top: number, w = 100, h = 22) => ({ left, top, right: left + w, bottom: top + h })

describe('placePopover', () => {
  it('opens below, with the right edges lined up', () => {
    const p = placePopover(anchor(900, 100), size, viewport)
    expect(p).toMatchObject({ left: 1000 - 232, top: 126, above: false })
    expect(p.maxHeight).toBeGreaterThanOrEqual(size.h)
  })

  it('flips above near the bottom of the window', () => {
    const p = placePopover(anchor(900, 700), size, viewport)
    expect(p.above).toBe(true)
    expect(p.top).toBe(700 - 4 - 300)
  })

  it('stays inside the window at either edge', () => {
    expect(placePopover(anchor(1150, 100, 60), size, viewport).left).toBe(1200 - 232 - 6)
    expect(placePopover(anchor(0, 100, 40), size, viewport).left).toBe(6)
  })

  it('takes the larger side and scrolls when neither holds it', () => {
    const tall = { w: 232, h: 700 }
    const low = placePopover(anchor(900, 500), tall, viewport)
    expect(low).toMatchObject({ above: true, top: 6, maxHeight: 500 - 4 - 6 })
    const high = placePopover(anchor(900, 200), tall, viewport)
    expect(high).toMatchObject({ above: false, top: 226, maxHeight: 800 - 222 - 4 - 6 })
  })
})
