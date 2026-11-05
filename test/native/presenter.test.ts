import { describe, expect, it } from 'vitest'
import { attachOutcome, connect, layoutFor, pendingOutcome, PENDING_POLL_MS, presentFailure, RETRY_FIRST_MS, RETRY_MAX_MS, type AttachAnswer, type PresentStatus } from '../../src/lib/native/presenter'

const status = (over: Partial<PresentStatus>): PresentStatus => ({ state: 'attached', width: 0, height: 0, presented: 0, dropped: 0, skipped: 0, inputMs: 0, inputMsLast: 0, inputSamples: 0, error: null, ...over })

describe('layoutFor', () => {
  const rect = { left: 0, top: 41, width: 800, height: 600 }

  it('is the viewport in device pixels', () => {
    expect(layoutFor(rect, 1)).toEqual({ x: 0, y: 41, width: 800, height: 600 })
    expect(layoutFor(rect, 2)).toEqual({ x: 0, y: 82, width: 1600, height: 1200 })
  })

  it('rounds each edge at fractional scales', () => {
    // 41 * 1.25 = 51.25 -> 51; the bottom 641 * 1.25 = 801.25 -> 801: 750 tall
    expect(layoutFor(rect, 1.25)).toEqual({ x: 0, y: 51, width: 1000, height: 750 })
    // 41 * 1.5 = 61.5 -> 62; the bottom 961.5 -> 962: 900 tall
    expect(layoutFor(rect, 1.5)).toEqual({ x: 0, y: 62, width: 1200, height: 900 })
  })

  it('meets a neighbour without a seam', () => {
    // its right edge rounds as the sidebar's left edge at the same CSS position does
    const l = layoutFor({ left: 0.4, top: 0, width: 100.3, height: 10 }, 1.5)
    expect(l.x + l.width).toBe(Math.round(100.7 * 1.5))
  })
})

describe('presentFailure', () => {
  it('is null while presenting or hidden', () => {
    expect(presentFailure(status({}))).toBeNull()
    expect(presentFailure(status({ state: 'hidden' }))).toBeNull()
    expect(presentFailure(null)).toBeNull()
  })

  it("names the renderer's error once it detached", () => {
    expect(presentFailure(status({ state: 'detached', error: 'Present (device removed) failed' }))).toBe('Present (device removed) failed')
    expect(presentFailure(status({ state: 'detached' }))).toBe('the renderer stopped presenting')
  })
})

describe('attachOutcome', () => {
  it('presents on an ok answer', () => {
    expect(attachOutcome({ ok: true, status: status({}) })).toEqual({ kind: 'presenting' })
  })

  it('waits for one the renderer had no time for yet', () => {
    expect(attachOutcome({ ok: false, pending: true, status: status({ state: 'attaching' }) })).toEqual({ kind: 'pending' })
  })

  it("says why one failed: the renderer's error, or the call's", () => {
    expect(attachOutcome({ ok: false, status: status({ state: 'detached', error: 'no LUID' }) })).toEqual({ kind: 'failed', why: 'no LUID' })
    expect(attachOutcome(null, 'the renderer is older than the app (no /present)')).toEqual({ kind: 'failed', why: 'the renderer is older than the app (no /present)' })
    expect(attachOutcome(null)).toEqual({ kind: 'failed', why: 'no answer' })
  })
})

describe('pendingOutcome', () => {
  it('is still on its way while attaching, or with no answer', () => {
    expect(pendingOutcome(status({ state: 'attaching' }))).toEqual({ kind: 'pending' })
    expect(pendingOutcome(null)).toEqual({ kind: 'pending' })
  })

  it('presents once attached, shown or hidden, and says why when it failed', () => {
    expect(pendingOutcome(status({}))).toEqual({ kind: 'presenting' })
    expect(pendingOutcome(status({ state: 'hidden' }))).toEqual({ kind: 'presenting' })
    expect(pendingOutcome(status({ state: 'detached', error: 'CreateSwapChainForCompositionSurfaceHandle failed' }))).toEqual({
      kind: 'failed',
      why: 'CreateSwapChainForCompositionSurfaceHandle failed',
    })
  })
})

describe('connect', () => {
  /** A renderer whose attach answers come from `answers` in turn, and whose status from `statuses`. */
  function fake(answers: (AttachAnswer | Error)[], statuses: (PresentStatus | null)[] = [], alive = () => true) {
    const log = { attaches: 0, sleeps: [] as number[], troubles: [] as (string | null)[] }
    const run = connect({
      attach: async () => {
        log.attaches++
        const a = answers.shift()
        if (!a) throw new Error('no more answers')
        if (a instanceof Error) throw a.message
        return a
      },
      status: async () => statuses.shift() ?? null,
      sleep: async (ms) => void log.sleeps.push(ms),
      alive,
      trouble: (why) => void log.troubles.push(why),
    })
    return { run, log }
  }

  it('presents at once when the attach takes', async () => {
    const { run, log } = fake([{ ok: true, status: status({}) }])
    expect(await run).toBe(true)
    expect(log).toEqual({ attaches: 1, sleeps: [], troubles: [null] })
  })

  it('waits for a pending attach to land rather than sending another (a start that builds its pipeline)', async () => {
    const attaching = status({ state: 'attaching' })
    const { run, log } = fake([{ ok: false, pending: true, status: attaching }], [attaching, null, attaching, status({})])
    expect(await run).toBe(true)
    expect(log.attaches).toBe(1)
    expect(log.sleeps).toEqual([PENDING_POLL_MS, PENDING_POLL_MS, PENDING_POLL_MS, PENDING_POLL_MS])
  })

  it('tries a failed attach again, a little later each time, until it takes', async () => {
    const failed = { ok: false, status: status({ state: 'detached', error: 'no LUID' }) }
    const { run, log } = fake([failed, new Error('the renderer is not running'), failed, failed, failed, failed, { ok: true, status: status({}) }])
    expect(await run).toBe(true)
    expect(log.attaches).toBe(7)
    expect(log.sleeps).toEqual([RETRY_FIRST_MS, 1000, 2000, 4000, RETRY_MAX_MS, RETRY_MAX_MS])
    expect(log.troubles).toEqual(['no LUID', 'the renderer is not running', 'no LUID', 'no LUID', 'no LUID', 'no LUID', null])
  })

  it('tries again when a pending attach fails as it lands', async () => {
    const { run, log } = fake(
      [{ ok: false, pending: true, status: status({ state: 'attaching' }) }, { ok: true, status: status({}) }],
      [status({ state: 'detached', error: 'device lost' })],
    )
    expect(await run).toBe(true)
    expect(log.attaches).toBe(2)
    expect(log.troubles).toEqual(['device lost', null])
  })

  it('stops when the renderer session ends, presenting or not', async () => {
    let calls = 0
    const { run, log } = fake([{ ok: false, pending: true, status: status({ state: 'attaching' }) }], [], () => calls++ < 3)
    expect(await run).toBe(false)
    expect(log.attaches).toBe(1)
    expect(log.troubles).toEqual([])
  })
})
