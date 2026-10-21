// Orbit controls whose "Smooth motion" glides the same at any frame rate.

import { OrbitControls } from 'three/addons/controls/OrbitControls.js'

/** Share of the remaining orbit and pan motion damping applies per 1/60 s. */
const DAMPING_AT_60FPS = 0.12
/** Longest gap one update accounts for, as the frame loop's clamp: the first move after idling glides too. */
const MAX_STEP = 0.1

/**
 * OrbitControls' damping factor for an update `dt` seconds after the last one. With a fixed
 * factor the remaining motion decays per update, so the glide lasts a fixed number of updates:
 * 0.25 s at 144 fps, 1.2 s at 30 (a busy path tracer). Scaled by the time between updates, it
 * decays at the same rate per second, and the applied steps still add up to the whole move.
 */
export function dampingFactor(dt: number): number {
  return 1 - Math.pow(1 - DAMPING_AT_60FPS, Math.min(Math.max(0, dt), MAX_STEP) * 60)
}

/**
 * OrbitControls with time-based damping. Updates come from the frame loop and also from the
 * pointer handlers, once per mouse event (125 to 1000 a second), so each one damps for the time
 * since the one before: a drag and its glide feel the same whatever the frame rate and the mouse.
 */
export class SmoothOrbitControls extends OrbitControls {
  // OrbitControls' constructor already calls update(), before any field here is set up: hence a
  // method for the clock, and no initial value for `last`
  private last: number | undefined

  /** The clock, in ms; tests replace it. */
  now(): number {
    return performance.now()
  }

  update(deltaTime: number | null = null): boolean {
    const now = this.now()
    this.dampingFactor = dampingFactor(this.last === undefined ? 0 : (now - this.last) / 1000)
    this.last = now
    return super.update(deltaTime)
  }
}
