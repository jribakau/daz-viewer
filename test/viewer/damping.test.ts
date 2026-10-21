// "Smooth motion" feels the same at any frame rate and with any mouse. OrbitControls damps once
// per update, and updates come from the frame loop and from every pointer event; damping each by
// the time since the last, a flick glides the same at 30, 60 or 144 fps (or with uneven frames), a
// drag follows the mouse the same with a 125 Hz or a 1000 Hz mouse, and the whole move arrives.
// With a fixed factor, as OrbitControls has, none of that holds.

import { describe, expect, it } from 'vitest'
import * as THREE from 'three/webgpu'
import { SmoothOrbitControls, dampingFactor } from '../../src/lib/viewer/controls'

type Rotate = { _rotateLeft(a: number): void }

/**
 * The camera's azimuth at `at` seconds, frames `frameDt` apart. `drag` moves the view at a steady
 * rate for its first `secs` seconds, in pointer events `pointerHz` apart that each update as
 * OrbitControls' handlers do; otherwise a quarter-turn flick lands at t = 0.
 */
function run(frameDt: () => number, at: number[], opts: { fixed?: boolean; drag?: { secs: number; pointerHz: number } } = {}) {
  const camera = new THREE.PerspectiveCamera()
  camera.position.set(0, 0, 5)
  const controls = new SmoothOrbitControls(camera)
  controls.enableDamping = true
  let t = 0
  controls.now = () => t * 1000
  if (opts.fixed) controls.update = function (this: SmoothOrbitControls, d: number | null = null) {
    this.dampingFactor = 0.12
    return Object.getPrototypeOf(SmoothOrbitControls.prototype).update.call(this, d)
  }
  controls.update(0)
  const rotate = (a: number) => (controls as unknown as Rotate)._rotateLeft(a)
  if (!opts.drag) rotate(Math.PI / 4)
  const speed = Math.PI / 2 // radians a second while dragging
  let nextFrame = frameDt()
  let nextPointer = opts.drag ? 1 / opts.drag.pointerHz : Infinity
  let lastPointer = 0
  const out: number[] = []
  for (const end of at) {
    while (Math.min(nextFrame, nextPointer) <= end + 1e-12) {
      if (nextPointer <= nextFrame) {
        // the mouse moved since the last pointer event
        t = nextPointer
        rotate(speed * (t - lastPointer))
        lastPointer = t
        controls.update()
        // the last event lands on the drag's end, so all of it is sent
        nextPointer = t >= opts.drag!.secs - 1e-12 ? Infinity : Math.min(t + 1 / opts.drag!.pointerHz, opts.drag!.secs)
      } else {
        t = nextFrame
        controls.update(1 / 60)
        nextFrame = t + frameDt()
      }
    }
    // a frame lands on every sample time, so each run is read where its updates stand at that instant
    t = end
    controls.update(1 / 60)
    out.push(controls.getAzimuthalAngle())
  }
  return out
}

const steady = (fps: number) => () => 1 / fps
let seed = 5
const uneven = () => ((seed = (seed * 16807) % 2147483647) / 2147483647) * 0.03 + 0.002

describe('camera damping', () => {
  it('scales the factor by the time between updates', () => {
    expect(dampingFactor(1 / 60)).toBeCloseTo(0.12, 10)
    expect(1 - dampingFactor(1 / 30)).toBeCloseTo(0.88 ** 2, 10)
    expect(dampingFactor(0)).toBe(0)
    // a long gap (after idling) counts as a tenth of a second
    expect(dampingFactor(5)).toBeCloseTo(dampingFactor(0.1), 10)
  })

  it('glides the same at 30, 60 and 144 fps, and with uneven frames', () => {
    const at = [0.05, 1 / 6, 0.25, 0.5, 1, 3]
    const ref = run(steady(60), at)
    for (const frames of [steady(30), steady(144), uneven]) run(frames, at).forEach((v, i) => expect(v).toBeCloseTo(ref[i], 6))
    expect(Math.abs(ref[0])).toBeGreaterThan(0.1)
    expect(Math.abs(Math.abs(ref.at(-1)!) - Math.PI / 4)).toBeLessThan(1e-4)
    // a fixed factor: at 30 fps the glide lags well behind 144 fps a sixth of a second in
    const slow = run(steady(30), at, { fixed: true })[1]
    const fast = run(steady(144), at, { fixed: true })[1]
    expect(Math.abs(fast) - Math.abs(slow)).toBeGreaterThan(0.2)
  })

  it('follows a drag the same with any mouse and frame rate', () => {
    const at = [0.1, 0.25, 0.5, 0.6, 0.8, 3]
    const drag = (fps: number, pointerHz: number, fixed = false) => run(steady(fps), at, { drag: { secs: 0.5, pointerHz }, fixed })
    const ref = drag(144, 1000)
    for (const [fps, hz] of [[30, 125], [30, 1000], [144, 125], [60, 500]]) {
      // pointer events land at different instants, so within a few hundredths of a radian
      drag(fps, hz).forEach((v, i) => expect(Math.abs(v - ref[i]), `${fps} fps, ${hz} Hz at ${at[i]} s: ${v} vs ${ref[i]}`).toBeLessThan(0.03))
    }
    // the whole drag arrives
    expect(Math.abs(Math.abs(ref.at(-1)!) - (Math.PI / 2) * 0.5)).toBeLessThan(1e-3)
    // a fixed factor damps per mouse event too, so a 1000 Hz mouse lags far less than a 125 Hz one;
    // scaled by time, the two stay several times closer
    const gap = (fixed: boolean) => Math.abs(drag(60, 1000, fixed)[1] - drag(60, 125, fixed)[1])
    expect(gap(true)).toBeGreaterThan(4 * gap(false))
  })
})
