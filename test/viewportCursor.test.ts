import { describe, expect, it } from 'vitest'
import { hoverShown, viewportCursor, type CursorInput } from '../src/lib/viewportCursor'

const rest: CursorInput = { buttons: 0, dragged: false, ctrl: false, shift: false, clickSelects: false, readout: false, canPlace: false, placing: false }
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
  it('is a hand where a click only moves the view, an arrow where it selects', () => {
    expect(cursor({})).toBe('grab')
    expect(cursor({ ctrl: true })).toBe('default')
    expect(cursor({ clickSelects: true })).toBe('default')
  })

  it('keeps the arrow through a press that may be a click, and shows the drag once it moves', () => {
    expect(cursor({ buttons: 1, ctrl: true })).toBe('default')
    expect(cursor({ buttons: 1, ctrl: true, dragged: true })).toBe('all-scroll')
    expect(cursor({ buttons: 1, clickSelects: true })).toBe('default')
    expect(cursor({ buttons: 1, clickSelects: true, dragged: true })).toBe('grabbing')
  })

  it('closes the hand at once where the press can only be a drag', () => {
    expect(cursor({ buttons: 1 })).toBe('grabbing')
    expect(cursor({ buttons: 4 })).toBe('all-scroll')
    expect(cursor({ buttons: 2, clickSelects: true })).toBe('zoom-in')
  })

  it('follows the left button when a second one is held with it', () => {
    expect(cursor({ buttons: 3, dragged: true })).toBe('grabbing')
    expect(cursor({ buttons: 5, ctrl: true, dragged: true })).toBe('all-scroll')
  })

  it('is a crosshair while a click reads a pixel, whatever is held', () => {
    expect(cursor({ readout: true })).toBe('crosshair')
    expect(cursor({ readout: true, ctrl: true })).toBe('crosshair')
    expect(cursor({ readout: true, shift: true, canPlace: true })).toBe('crosshair')
    expect(cursor({ readout: true, buttons: 1, dragged: true })).toBe('grabbing')
  })

  it('shows the move arrows where Shift would slide the selection, and while it does', () => {
    expect(cursor({ shift: true, canPlace: true })).toBe('move')
    expect(cursor({ shift: true })).toBe('grab')
    expect(cursor({ shift: true, ctrl: true, canPlace: true })).toBe('default')
    expect(cursor({ placing: true, buttons: 1 })).toBe('move')
  })
})
