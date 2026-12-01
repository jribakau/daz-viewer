import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import { BackgroundIdler, IDLE_AFTER_MS, inBackground } from '../src/lib/native/background'
import type { BackgroundIdle } from '../src/lib/ipc'

describe('inBackground', () => {
  it('never idles when off', () => {
    expect(inBackground('off', true, false)).toBe(false)
  })
  it('idles a minimized window in either mode', () => {
    expect(inBackground('minimized', true, false)).toBe(true)
    expect(inBackground('unfocused', true, true)).toBe(true)
  })
  it('idles a visible window without the focus only when unfocused counts', () => {
    expect(inBackground('minimized', false, false)).toBe(false)
    expect(inBackground('unfocused', false, false)).toBe(true)
    expect(inBackground('unfocused', false, true)).toBe(false)
  })
})

describe('BackgroundIdler', () => {
  let sent: boolean[]
  let mode: BackgroundIdle
  let hidden: boolean
  let focused: boolean
  let ready: boolean
  let idler: BackgroundIdler

  beforeEach(() => {
    vi.useFakeTimers()
    sent = []
    mode = 'unfocused'
    hidden = false
    focused = true
    ready = true
    idler = new BackgroundIdler(
      { set: async (on) => void sent.push(on), mode: () => mode, ready: () => ready },
      { hidden: () => hidden, focused: () => focused },
    )
    idler.started()
  })
  afterEach(() => vi.useRealTimers())

  it('tells a started renderer it is in the foreground', () => {
    expect(sent).toEqual([false])
  })

  it('idles only after the window has stayed in the background a while, and wakes at once', () => {
    focused = false
    idler.update()
    vi.advanceTimersByTime(IDLE_AFTER_MS - 1)
    expect(sent).toEqual([false])
    vi.advanceTimersByTime(1)
    expect(sent).toEqual([false, true])
    focused = true
    idler.update()
    expect(sent).toEqual([false, true, false])
  })

  it('does not idle for an Alt+Tab and back', () => {
    focused = false
    idler.update()
    vi.advanceTimersByTime(IDLE_AFTER_MS / 2)
    focused = true
    idler.update()
    vi.advanceTimersByTime(IDLE_AFTER_MS * 2)
    expect(sent).toEqual([false])
  })

  it('stays awake while an export runs, and idles after it if still in the background', () => {
    idler.keepAwake(true)
    hidden = true
    idler.update()
    vi.advanceTimersByTime(IDLE_AFTER_MS * 2)
    expect(sent).toEqual([false])
    idler.keepAwake(false)
    vi.advanceTimersByTime(IDLE_AFTER_MS)
    expect(sent).toEqual([false, true])
  })

  it('wakes a background renderer when an export starts', () => {
    hidden = true
    idler.update()
    vi.advanceTimersByTime(IDLE_AFTER_MS)
    idler.keepAwake(true)
    expect(sent).toEqual([false, true, false])
  })

  it('follows the setting', () => {
    focused = false
    mode = 'minimized'
    idler.update()
    vi.advanceTimersByTime(IDLE_AFTER_MS * 2)
    expect(sent).toEqual([false])
    mode = 'unfocused'
    idler.update()
    vi.advanceTimersByTime(IDLE_AFTER_MS)
    expect(sent).toEqual([false, true])
    mode = 'off'
    idler.update()
    expect(sent).toEqual([false, true, false])
  })

  it('sends nothing before the renderer is up, and tells it on its start', () => {
    ready = false
    sent = []
    idler.started()
    focused = false
    idler.update()
    vi.advanceTimersByTime(IDLE_AFTER_MS)
    expect(sent).toEqual([])
    ready = true
    idler.started()
    vi.advanceTimersByTime(IDLE_AFTER_MS)
    expect(sent).toEqual([true])
  })
})
