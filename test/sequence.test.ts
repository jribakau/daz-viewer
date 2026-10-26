import { describe, expect, it } from 'vitest'
import { clipTimes, frameFile, runSequence, sequencePlayback, turntableViews, type SequenceHost } from '../src/lib/sequence'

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
