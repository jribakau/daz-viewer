// The benchmark's regression gate (bench/gate.mjs): what passes, what fails, and what is only noted.

import { describe, expect, it } from 'vitest'
// @ts-expect-error plain ES module without types
import { IMAGE_LIMITS, judge, snapshotOf } from '../bench/gate.mjs'

type Snap = { metrics: Record<string, number | null>; images: Record<string, string> }
const snap = (metrics: Snap['metrics'], images: Snap['images'] = {}): Snap => ({ metrics, images })
/** Pictures are strings here: equal ones agree, "a|b" differ by what the test says. */
const diff = async (a: string, b: string) => (a === b ? { mean: 0, over: 0 } : { mean: 3, over: 500 })

const run = (base: Snap, cur: Snap, opts = {}) => judge(base, cur, diff, opts) as Promise<{ rows: { key: string; status: string }[]; failures: { key: string }[] }>
const status = (v: { rows: { key: string; status: string }[] }, key: string) => v.rows.find((r) => r.key === key)?.status

describe('gate: time', () => {
  it('passes noise: a small relative change, or a change below the floor', async () => {
    const v = await run(snap({ 'warm/figure.visibleMs': 4800, 'warm/slider x/inputMs.median': 0.4 }), snap({ 'warm/figure.visibleMs': 5400, 'warm/slider x/inputMs.median': 0.9 }))
    expect(v.failures).toEqual([])
  })

  it('fails a load that got clearly slower, and says so for a drag input past its floor', async () => {
    const v = await run(snap({ 'warm/figure.visibleMs': 4800, 'warm/slider x/inputMs.median': 2 }), snap({ 'warm/figure.visibleMs': 7000, 'warm/slider x/inputMs.median': 6 }))
    expect(v.failures.map((f) => f.key).sort()).toEqual(['warm/figure.visibleMs', 'warm/slider x/inputMs.median'])
  })

  it('reports an improvement without failing', async () => {
    const v = await run(snap({ 'warm/figure.visibleMs': 18000 }), snap({ 'warm/figure.visibleMs': 4800 }))
    expect(status(v, 'warm/figure.visibleMs')).toBe('better')
    expect(v.failures).toEqual([])
  })

  it('widens the margins on request, for a noisier machine', async () => {
    const base = snap({ 'warm/figure.visibleMs': 4800 })
    const cur = snap({ 'warm/figure.visibleMs': 6900 })
    expect((await run(base, cur)).failures).toHaveLength(1)
    expect((await run(base, cur, { scale: 2 })).failures).toHaveLength(0)
  })
})

describe('gate: exact numbers', () => {
  it('fails more memory or more bytes served, by a small margin', async () => {
    const v = await run(snap({ 'warm/figure.residentMB': 53.3, 'warm/served.MB': 61.3, 'warm/served.requests': 46 }), snap({ 'warm/figure.residentMB': 61.3, 'warm/served.MB': 61.3, 'warm/served.requests': 47 }))
    expect(status(v, 'warm/figure.residentMB')).toBe('FAIL')
    expect(status(v, 'warm/served.MB')).toBe('ok')
    expect(status(v, 'warm/served.requests')).toBe('FAIL')
  })

  it('fails a page error that was not there', async () => {
    const v = await run(snap({ 'warm/pageErrors': 0 }), snap({ 'warm/pageErrors': 2 }))
    expect(v.failures.map((f) => f.key)).toEqual(['warm/pageErrors'])
  })
})

describe('gate: images', () => {
  it('passes a picture that did not move, fails one that did', async () => {
    const same = await run(snap({}, { 'warm/final': 'a' }), snap({}, { 'warm/final': 'a' }))
    expect(same.failures).toEqual([])
    const moved = await run(snap({}, { 'warm/final': 'a' }), snap({}, { 'warm/final': 'b' }))
    expect(moved.failures.map((f) => f.key)).toEqual(['image warm/final'])
  })

  it('holds the RTX merged and reloaded pictures to each other, whatever the baseline is', async () => {
    const v = await run(snap({}), snap({}, { 'rtx/reloaded': 'a', 'rtx/merged': 'b' }))
    expect(v.failures.map((f) => f.key)).toEqual(['image rtx merged = reloaded'])
  })

  it('has limits tight enough to catch a small wrong region', () => {
    // a 20-pixel patch of one wrong level is the kind of change the first mip-view run found
    expect(IMAGE_LIMITS.over).toBeLessThanOrEqual(20)
    expect(IMAGE_LIMITS.mean).toBeLessThan(0.1)
  })
})

describe('gate: what is only noted', () => {
  it('notes metrics that are new or gone, and fails neither', async () => {
    const v = await run(snap({ 'warm/figure.visibleMs': 1000, 'warm/old': 5 }), snap({ 'warm/figure.visibleMs': 1000, 'warm/new': 5 }))
    expect(status(v, 'warm/old')).toBe('gone')
    expect(status(v, 'warm/new')).toBe('new')
    expect(v.failures).toEqual([])
  })
})

describe('snapshotOf', () => {
  it('takes medians over the runs and the first run’s pictures', () => {
    const r = (visibleMs: number, shot?: string) => ({ figure: { visibleMs }, errors: [], screenshot: shot })
    const s = snapshotOf({ results: { warm: { t: [r(10, 'x'), r(30), r(20)] } }, name: 't', scenarios: ['warm'] })
    expect(s.metrics['warm/figure.visibleMs']).toBe(20)
    expect(s.metrics['warm/pageErrors']).toBe(0)
    expect(s.images['warm/final']).toBe('x')
  })
})
