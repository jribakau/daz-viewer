import { describe, expect, it } from 'vitest'
import { isOpen, setOpen } from '../../src/lib/ui/folds'

describe('section folds', () => {
  it('keeps a section open until it is folded, and lists only the folded one', () => {
    expect(isOpen([], 'light.sun')).toBe(true)
    const folded = setOpen([], 'light.sun', false)
    expect(folded).toEqual(['light.sun'])
    expect(isOpen(folded, 'light.sun')).toBe(false)
    expect(setOpen(folded, 'light.sun', true)).toEqual([])
  })

  it('keeps a section that starts shut shut until it is opened, under its own mark', () => {
    expect(isOpen([], 'scene.nodes', false)).toBe(false)
    const opened = setOpen([], 'scene.nodes', true, false)
    expect(opened).toEqual(['+scene.nodes'])
    expect(isOpen(opened, 'scene.nodes', false)).toBe(true)
    // the other kind of section with the same id is not affected
    expect(isOpen(opened, 'scene.nodes')).toBe(true)
    expect(setOpen(opened, 'scene.nodes', false, false)).toEqual([])
  })

  it('changes nothing for a section already as asked', () => {
    expect(setOpen(['a'], 'a', false)).toEqual(['a'])
    expect(setOpen(['a'], 'b', true)).toEqual(['a'])
  })
})
