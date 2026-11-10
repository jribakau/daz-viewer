import { describe, expect, it } from 'vitest'
import { hoverShown, viewportCursor, type CursorInput } from '../src/lib/viewportCursor'

const rest: CursorInput = { buttons: 0, ctrl: false, shift: false, alt: false, readout: false, canPlace: false, placing: false }
const cursor = (s: Partial<CursorInput>) => viewportCursor({ ...rest, ...s })

describe('the hover outline', () => {
  const rests = { ctrl: true, inside: true, buttons: 0, readout: false, placing: false }
  it('shows while Ctrl is held over the view', () => {
    expect(hoverShown(rests)).toBe(true)
    expect(hoverShown({ ...rests, ctrl: false })).toBe(false)
    expect(hoverShown({ ...rests, inside: false })).toBe(false)
  })

  it('goes while a button is down, a click reads a pixel, or the selection slides', () => {
    expect(hoverShown({ ...rests, buttons: 1 })).toBe(false)
    expect(hoverShown({ ...rests, readout: true })).toBe(false)
    expect(hoverShown({ ...rests, placing: true })).toBe(false)
  })
})

describe('viewport cursor', () => {
  it('is an arrow at rest, where a click selects, and a hand with Alt, where a drag moves the camera', () => {
    expect(cursor({})).toBe('default')
    expect(cursor({ ctrl: true })).toBe('default')
    expect(cursor({ alt: true })).toBe('grab')
  })

  it('shows what the drag does: orbit, pan, dolly, look around', () => {
    expect(cursor({ buttons: 1, alt: true })).toBe('grabbing')
    expect(cursor({ buttons: 1 })).toBe('default')
    expect(cursor({ buttons: 4 })).toBe('all-scroll')
    expect(cursor({ buttons: 4, alt: true })).toBe('all-scroll')
    expect(cursor({ buttons: 2, alt: true })).toBe('zoom-in')
    expect(cursor({ buttons: 2 })).toBe('none')
  })

  it('follows the left button when a second one is held with it', () => {
    expect(cursor({ buttons: 3, alt: true })).toBe('grabbing')
    expect(cursor({ buttons: 5, alt: true })).toBe('grabbing')
  })

  it('is a crosshair while a click reads a pixel, but for a camera drag', () => {
    expect(cursor({ readout: true })).toBe('crosshair')
    expect(cursor({ readout: true, buttons: 1 })).toBe('crosshair')
    expect(cursor({ readout: true, shift: true, canPlace: true })).toBe('crosshair')
    expect(cursor({ readout: true, buttons: 1, alt: true })).toBe('grabbing')
  })

  it('shows the move arrows where Shift would slide the selection, and while it does', () => {
    expect(cursor({ shift: true, canPlace: true })).toBe('move')
    expect(cursor({ shift: true })).toBe('default')
    expect(cursor({ shift: true, ctrl: true, canPlace: true })).toBe('default')
    expect(cursor({ placing: true, buttons: 1 })).toBe('move')
  })
})
