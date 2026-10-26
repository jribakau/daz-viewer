import { describe, expect, it } from 'vitest'
import { formatBinding, matches, parseBinding, type KeyPress } from '../../src/lib/ui/keys'

/** A key press as the browser reports it. */
function press(key: string, opts: Partial<KeyPress> = {}): KeyPress {
  return { key, code: opts.code ?? '', ctrlKey: false, metaKey: false, shiftKey: false, altKey: false, ...opts }
}

const hits = (binding: string, e: KeyPress) => matches(parseBinding(binding), e)

describe('keyboard bindings', () => {
  it('reads modifiers and the key', () => {
    expect(parseBinding('Ctrl+Shift+Z')).toEqual({ key: 'z', ctrl: true, shift: true, alt: false })
    expect(parseBinding('Esc')).toEqual({ key: 'Escape', ctrl: false, shift: false, alt: false })
    expect(parseBinding('Numpad5').key).toBe('Numpad5')
  })

  it('matches modifiers exactly, so Ctrl+S and Ctrl+Shift+S are two shortcuts', () => {
    const save = press('s', { ctrlKey: true })
    const saveScene = press('S', { ctrlKey: true, shiftKey: true })
    expect(hits('Ctrl+S', save)).toBe(true)
    expect(hits('Ctrl+S', saveScene)).toBe(false)
    expect(hits('Ctrl+Shift+S', saveScene)).toBe(true)
    expect(hits('S', save)).toBe(false)
  })

  it('takes Cmd for Ctrl, and ignores Caps Lock on letters', () => {
    expect(hits('Ctrl+Z', press('z', { metaKey: true }))).toBe(true)
    expect(hits('F', press('F'))).toBe(true)
  })

  it('reads digits from the number row and the numpad, whatever Num Lock makes of the key', () => {
    expect(hits('1', press('1', { code: 'Digit1' }))).toBe(true)
    expect(hits('1', press('End', { code: 'Numpad1' }))).toBe(true)
    expect(hits('Ctrl+1', press('1', { code: 'Digit1', ctrlKey: true }))).toBe(true)
    expect(hits('1', press('!', { code: 'Digit1', shiftKey: true }))).toBe(false)
  })

  it('tells a numpad key from the same digit on the number row', () => {
    expect(hits('Numpad5', press('5', { code: 'Numpad5' }))).toBe(true)
    expect(hits('Numpad5', press('5', { code: 'Digit5' }))).toBe(false)
  })

  it('lets Shift through on a symbol, which needs it to be typed', () => {
    expect(hits('?', press('?', { code: 'Slash', shiftKey: true }))).toBe(true)
    expect(hits('?', press('?', { code: 'Slash', shiftKey: true, ctrlKey: true }))).toBe(false)
  })

  it('matches named keys by name', () => {
    expect(hits('Delete', press('Delete'))).toBe(true)
    expect(hits('Escape', press('Escape'))).toBe(true)
    expect(hits('F1', press('F1'))).toBe(true)
    expect(hits('Delete', press('Backspace'))).toBe(false)
  })

  it('writes bindings the way menus show them', () => {
    expect(formatBinding('Escape')).toBe('Esc')
    expect(formatBinding('Numpad5')).toBe('Numpad 5')
    expect(formatBinding('Ctrl+Shift+S')).toBe('Ctrl+Shift+S')
  })
})
