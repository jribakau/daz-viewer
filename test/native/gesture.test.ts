import { describe, expect, it } from 'vitest'
import { pressed, released, withGesture } from '../../src/lib/native/gesture'

describe('slider gestures', () => {
  it("gives a slider's edits from press to release one id, and the next press another", () => {
    expect(withGesture('morph.set', { values: {} })).toEqual({ values: {} })
    pressed()
    const first = withGesture('morph.set', { values: {} }).gesture as { id: number }
    expect(first).toEqual({ id: expect.any(Number) })
    expect(withGesture('material.set', {}).gesture).toEqual(first)
    // the Pose tab's Hold
    expect(withGesture('physics.set', { strength: 0.5 }).gesture).toEqual(first)
    // the Shape tab's Bounce
    expect(withGesture('physics.secondary', { bounce: 0.5 }).gesture).toEqual(first)
    // and its soft flesh's, and the rain's
    expect(withGesture('physics.soft', { softness: { chest: 0.5 } }).gesture).toEqual(first)
    expect(withGesture('figure.rain', { amount: 0.8 }).gesture).toEqual(first)
    let frame: (() => void) | null = null
    released((run) => (frame = run))
    // the value batched for the next frame still goes with it
    expect(withGesture('pose.set', {}).gesture).toEqual(first)
    frame!()
    expect(withGesture('pose.set', {})).toEqual({})
    pressed()
    expect((withGesture('morph.set', {}).gesture as { id: number }).id).not.toBe(first.id)
  })

  it('leaves other commands, and a gesture already named, as they are', () => {
    pressed()
    expect(withGesture('prop.set', { prop: 'p:1' })).toEqual({ prop: 'p:1' })
    expect(withGesture('morph.set', { gesture: { id: 'x' } })).toEqual({ gesture: { id: 'x' } })
  })

  it("keeps a new press's gesture when an earlier release's frame comes after it", () => {
    pressed()
    let frame: (() => void) | null = null
    released((run) => (frame = run))
    pressed()
    const now = withGesture('morph.set', {}).gesture
    frame!()
    expect(withGesture('morph.set', {}).gesture).toEqual(now)
  })
})
