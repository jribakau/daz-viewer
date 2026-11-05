import { describe, expect, it } from 'vitest'
import { viewportMessage } from '../src/lib/viewportMessage'

describe('the viewport message', () => {
  const base = { hung: false, starting: false, busy: false, error: false }

  it('shows the error and its Restart over a job a hung renderer will never finish', () => {
    expect(viewportMessage({ ...base, hung: true, busy: true, error: true })).toBe('error')
    expect(viewportMessage({ ...base, hung: true, starting: true })).toBe('error')
  })

  it('otherwise goes starting, busy, error', () => {
    expect(viewportMessage({ ...base, starting: true, busy: true, error: true })).toBe('starting')
    expect(viewportMessage({ ...base, busy: true, error: true })).toBe('busy')
    expect(viewportMessage({ ...base, error: true })).toBe('error')
    expect(viewportMessage(base)).toBeNull()
  })

  it('says the view is connecting last, behind every other message', () => {
    expect(viewportMessage({ ...base, connecting: true })).toBe('connecting')
    expect(viewportMessage({ ...base, connecting: true, error: true })).toBe('error')
    expect(viewportMessage({ ...base, connecting: true, busy: true })).toBe('busy')
    expect(viewportMessage({ ...base, connecting: true, starting: true })).toBe('starting')
  })
})
