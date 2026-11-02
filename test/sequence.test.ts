import { describe, expect, it } from 'vitest'
import { clipTimes, currentClip, disturbsOpen, frameFile, runSequence, sequencePlayback, structuralCommand, turntableViews, type SequenceHost } from '../src/lib/sequence'

const close = (a: number[], b: number[]) => a.forEach((v, i) => expect(v).toBeCloseTo(b[i], 6))

describe('turntable', () => {
  it('starts at the view and turns about the target, keeping its height and distance', () => {
    const views = turntableViews({ position: [0, 1.5, 3], target: [0, 1, 0], up: [0, 1, 0] }, 4)
    expect(views).toHaveLength(4)
    close(views[0].position, [0, 1.5, 3])
    close(views[1].position, [3, 1.5, 0])
    close(views[2].position, [0, 1.5, -3])
    close(views[3].position, [-3, 1.5, 0])
    for (const v of views) {
      close(v.target, [0, 1, 0])
      close(v.up, [0, 1, 0])
    }
  })

  it('turns a tilted up with the view', () => {
    const [, quarter] = turntableViews({ position: [0, 0, 2], target: [0, 0, 0], up: [0, 0.8, 0.6] }, 4)
    close(quarter.up, [0.6, 0.8, 0])
  })
})

describe('clip frames', () => {
  it('spaces the frames from the start and leaves the end out', () => {
    expect(clipTimes(1, 4)).toEqual([0, 0.25, 0.5, 0.75])
    expect(clipTimes(2, 24)).toHaveLength(48)
    expect(clipTimes(0, 30)).toEqual([0])
  })
})

describe('the animation during a sequence', () => {
  it('pauses a playing clip for a turntable too, and plays it again after', () => {
    expect(sequencePlayback('turntable', true)).toEqual({ pause: true, resume: true })
    expect(sequencePlayback('turntable', false)).toEqual({ pause: false, resume: false })
    expect(sequencePlayback('clip', true)).toEqual({ pause: true, resume: true })
    expect(sequencePlayback('clip', false)).toEqual({ pause: true, resume: false })
  })
})

describe('frame files', () => {
  it('numbers from 1, padded to the count', () => {
    expect(frameFile('C:\\out', 'Mirel', 0, 36, 'png')).toBe('C:\\out\\Mirel_0001.png')
    expect(frameFile('/tmp/out/', 'Mirel', 11, 36, 'jpg')).toBe('/tmp/out/Mirel_0012.jpg')
    expect(frameFile('/o', 'b', 0, 12000, 'png')).toBe('/o/b_00001.png')
  })
})

describe('the sequence loop', () => {
  function host(stills: ('done' | 'timeout' | 'cancelled')[]) {
    const log: string[] = []
    const h: SequenceHost = {
      apply: async (i) => void log.push(`apply ${i}`),
      waitStill: async () => stills.shift() ?? 'done',
      save: async (p) => void log.push(`save ${p}`),
    }
    return { h, log }
  }

  it('applies, waits and saves each frame in order, counting the ones saved unrefined', async () => {
    const { h, log } = host(['done', 'timeout', 'done'])
    const r = await runSequence(3, h, (i) => `f${i}`)
    expect(log).toEqual(['apply 0', 'save f0', 'apply 1', 'save f1', 'apply 2', 'save f2'])
    expect(r).toEqual({ saved: 3, unconverged: 1, cancelled: false })
  })

  it('stops at a cancel without saving that frame', async () => {
    const { h, log } = host(['done', 'cancelled'])
    const r = await runSequence(3, h, (i) => `f${i}`)
    expect(log).toEqual(['apply 0', 'save f0', 'apply 1'])
    expect(r).toEqual({ saved: 1, unconverged: 0, cancelled: true })
    const abort = new AbortController()
    abort.abort()
    expect((await runSequence(3, host([]).h, (i) => `f${i}`, abort.signal)).saved).toBe(0)
  })
})

describe('the current clip', () => {
  const clips = { '3': { name: 'walk', duration: 2, order: 1 }, '7': { name: 'idle', duration: 5, order: 0 } }

  it('is the clip the topic names', () => {
    expect(currentClip({ clips, current: 3 })?.name).toBe('walk')
    expect(currentClip({ clips, current: 7 })?.name).toBe('idle')
  })

  it('is the first in display order when the topic names none or one that is gone', () => {
    // ids are not places in the list: clip 0 need not exist
    expect(currentClip({ clips })?.name).toBe('idle')
    expect(currentClip({ clips, current: null })?.name).toBe('idle')
    expect(currentClip({ clips, current: 0 })?.name).toBe('idle')
    expect(currentClip({ clips, current: 12 })?.name).toBe('idle')
  })

  it('falls back to the lowest id without an order, and is null without clips', () => {
    expect(currentClip({ clips: { '5': { duration: 1 }, '2': { duration: 9 } } })?.duration).toBe(9)
    expect(currentClip({ clips: {} })).toBeNull()
    expect(currentClip({ current: 0 })).toBeNull()
    expect(currentClip(undefined)).toBeNull()
  })
})

describe('structural commands during a sequence export (D19)', () => {
  it('refuses what changes the structure of the scene', () => {
    for (const name of ['load', 'prop.add', 'prop.remove', 'prop.duplicate', 'scene.clear', 'scene.order', 'scene.restore', 'wear', 'wardrobe.remove', 'wardrobe.visible'])
      expect(structuralCommand(name)).toBe(true)
    expect(structuralCommand('prop.set', { prop: 'p:1', parent: 'p:2' })).toBe(true)
    expect(structuralCommand('prop.set', { prop: 'p:1', light: { type: 'spot' } })).toBe(true)
  })

  it('lets through what the sequence itself sends and edits in place', () => {
    for (const name of ['camera.goto', 'anim.seek', 'anim.pause', 'anim.play', 'params.set', 'render.status', 'material.set', 'morph.set', 'pose.set'])
      expect(structuralCommand(name)).toBe(false)
    expect(structuralCommand('prop.set', { prop: 'p:1', transform: { t: [0, 1, 0] } })).toBe(false)
    expect(structuralCommand('prop.set', { prop: 'p:1', light: { intensity: 5 } })).toBe(false)
  })
})

describe('what an opening scene refuses from anything else', () => {
  it('refuses structure and a group of the history, which would split the Open', () => {
    expect(disturbsOpen('prop.add')).toBe(true)
    expect(disturbsOpen('history.begin', { label: 'Reset the skin colours' })).toBe(true)
    expect(disturbsOpen('history.end')).toBe(true)
  })

  it('lets an edit in place through', () => {
    for (const name of ['material.set', 'morph.set', 'pose.set', 'camera.set', 'history.undo'])
      expect(disturbsOpen(name)).toBe(false)
  })
})
