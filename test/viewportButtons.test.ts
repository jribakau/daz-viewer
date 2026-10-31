import { describe, expect, it } from 'vitest'
import { buttonChanges, heldButtons } from '../src/lib/viewportButtons'

describe('viewport buttons', () => {
  it('holds nothing without the capture, so a press on the toolbar is not a click on the scene', () => {
    expect(heldButtons(1, false)).toBe(0)
    expect(buttonChanges(0, heldButtons(1, false))).toEqual([])
  })

  it('holds what the capture carries', () => {
    expect(buttonChanges(0, heldButtons(1, true))).toEqual([{ t: 'down', b: 0 }])
    expect(buttonChanges(1, heldButtons(0, true))).toEqual([{ t: 'up', b: 0 }])
  })

  it('sees a second button, which fires no pointerdown of its own', () => {
    expect(buttonChanges(1, 3)).toEqual([{ t: 'down', b: 2 }])
    expect(buttonChanges(3, 2)).toEqual([{ t: 'up', b: 0 }])
    expect(buttonChanges(1, 5)).toEqual([{ t: 'down', b: 1 }])
  })

  it('lets go of a stale right press once the capture is gone, so W A S D are not kept from a text field', () => {
    expect(buttonChanges(2, heldButtons(2, false))).toEqual([{ t: 'up', b: 2 }])
  })
})
