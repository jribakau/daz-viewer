import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import { FrameLoop, type LoopDriver } from '../src/lib/viewer/frameLoop'

const VSYNC = 16 // ms: fake timers keep whole milliseconds

/** Animation frames at 60 Hz while started. */
function vsync(): LoopDriver & { running: () => boolean } {
  let handle: ReturnType<typeof setInterval> | null = null
  return {
    start(run) {
      if (handle === null) handle = setInterval(run, VSYNC)
    },
    stop() {
      if (handle !== null) clearInterval(handle)
      handle = null
    },
    running: () => handle !== null,
  }
}

beforeEach(() => vi.useFakeTimers())
afterEach(() => vi.useRealTimers())

describe('the frame loop', () => {
  it('runs on every animation frame while the view changes', () => {
    let frames = 0
    const loop = new FrameLoop(() => (frames++, false), vsync(), 200)
    loop.start()
    vi.advanceTimersByTime(1000)
    expect(frames).toBeGreaterThanOrEqual(60)
    expect(frames).toBeLessThanOrEqual(63)
    loop.stop()
  })

  it('wakes a few times a second once the view is idle, not sixty', () => {
    let frames = 0
    let idle = false
    const driver = vsync()
    const loop = new FrameLoop(() => (frames++, idle), driver, 200)
    loop.start()
    vi.advanceTimersByTime(500)
    idle = true
    vi.advanceTimersByTime(100) // the first idle frame hands over to the timer
    expect(driver.running()).toBe(false)
    frames = 0
    vi.advanceTimersByTime(10_000)
    expect(frames).toBe(50) // 5 a second, for ten seconds: about 625 on animation frames
    loop.stop()
  })

  it('goes back to animation frames the moment something wakes it', () => {
    let frames = 0
    const driver = vsync()
    const loop = new FrameLoop(() => (frames++, true), driver, 200)
    loop.start()
    vi.advanceTimersByTime(1000)
    expect(driver.running()).toBe(false)
    frames = 0
    loop.wake()
    expect(driver.running()).toBe(true)
    vi.advanceTimersByTime(VSYNC + 1)
    expect(frames).toBe(1)
    loop.stop()
  })

  it('a change nobody announced is seen within a slow tick, and the loop speeds up', () => {
    let idle = true
    let frames = 0
    const driver = vsync()
    const loop = new FrameLoop(() => (frames++, idle), driver, 200)
    loop.start()
    vi.advanceTimersByTime(1000)
    idle = false
    vi.advanceTimersByTime(250)
    expect(driver.running()).toBe(true)
    frames = 0
    vi.advanceTimersByTime(1000)
    expect(frames).toBeGreaterThanOrEqual(60)
    loop.stop()
  })

  it('waking an awake loop starts nothing twice, and stop ends everything', () => {
    let frames = 0
    const driver = vsync()
    const loop = new FrameLoop(() => (frames++, false), driver, 200)
    loop.start()
    loop.wake()
    loop.wake()
    vi.advanceTimersByTime(1000)
    expect(frames).toBeLessThanOrEqual(63)
    loop.stop()
    frames = 0
    vi.advanceTimersByTime(2000)
    loop.wake()
    vi.advanceTimersByTime(2000)
    expect(frames).toBe(0)
    expect(driver.running()).toBe(false)
  })

  it('stopping from inside a frame leaves no timer behind', () => {
    let loop: FrameLoop
    let frames = 0
    loop = new FrameLoop(() => (frames++, loop.stop(), true), vsync(), 200)
    loop.start()
    vi.advanceTimersByTime(2000)
    expect(frames).toBe(1)
  })

  it('keeps going when a frame throws, on the timer as on animation frames', () => {
    let frames = 0
    let boom = false
    const driver = vsync()
    const loop = new FrameLoop(
      () => {
        frames++
        if (boom) {
          boom = false
          throw new Error('a frame failed')
        }
        return true
      },
      driver,
      200,
    )
    loop.start()
    vi.advanceTimersByTime(500) // asleep on the timer
    expect(driver.running()).toBe(false)
    boom = true
    expect(() => vi.advanceTimersByTime(250)).toThrow('a frame failed')
    // the loop did not die with the frame: it went on, and is asleep on the timer again
    frames = 0
    vi.advanceTimersByTime(1000)
    expect(frames).toBeGreaterThanOrEqual(4)
    loop.stop()
  })
})
