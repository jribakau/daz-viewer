// An idle, settled view draws nothing: there is no once-a-second heartbeat. A job, a capture,
// a tween, an unsettled path trace, or a view that just changed still draws every frame.

import { describe, expect, it, vi } from 'vitest'

vi.mock('../../src/lib/viewer/PathTrace', () => ({ PathTrace: class {} }))

const { Viewer } = await import('../../src/lib/viewer/Viewer')

type IdleView = {
  job: unknown
  pendingCapture: unknown
  tween: unknown
  view: { idle: boolean }
  lastChange: number
  idleNow: boolean
  shouldDraw(now: number, settled: boolean): boolean
}

function viewer(over: Partial<IdleView> = {}) {
  const v = Object.create(Viewer.prototype) as IdleView
  Object.assign(v, { job: null, pendingCapture: null, tween: null, view: { idle: true }, lastChange: 0, idleNow: false }, over)
  return v
}

describe('shouldDraw', () => {
  it('draws nothing while idle and settled, and stays idle', () => {
    const v = viewer()
    expect(v.shouldDraw(10_000, true)).toBe(false)
    expect(v.idleNow).toBe(true)
    expect(v.shouldDraw(20_000, true)).toBe(false)
    expect(v.idleNow).toBe(true)
  })

  it('keeps drawing an unsettled path trace', () => {
    const v = viewer()
    expect(v.shouldDraw(10_000, false)).toBe(true)
    expect(v.idleNow).toBe(false)
  })

  it('keeps drawing for a job, a capture, a tween, an active view and a fresh change', () => {
    expect(viewer({ job: {} }).shouldDraw(10_000, true)).toBe(true)
    expect(viewer({ pendingCapture: () => {} }).shouldDraw(10_000, true)).toBe(true)
    expect(viewer({ tween: {} }).shouldDraw(10_000, true)).toBe(true)
    expect(viewer({ view: { idle: false } }).shouldDraw(10_000, true)).toBe(true)
    const fresh = viewer({ lastChange: 10_000 - 100 })
    expect(fresh.shouldDraw(10_000, true)).toBe(true)
    expect(fresh.idleNow).toBe(false)
  })
})
