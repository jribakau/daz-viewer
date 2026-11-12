import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import { Coalesced } from '../../src/lib/native/coalesce'

// frames run when the test says: a frame's callbacks, in order
let frames: (() => void)[] = []
const frame = () => {
  const run = frames
  frames = []
  for (const f of run) f()
}
const settle = async () => {
  for (let i = 0; i < 10; i++) await Promise.resolve()
}

beforeEach(() => {
  frames = []
  vi.stubGlobal('requestAnimationFrame', (f: () => void) => frames.push(f))
})
afterEach(() => vi.unstubAllGlobals())

/** A sender whose sends the test ends one at a time: what each one saw of `state` as it ran. */
function rig() {
  const r = {
    state: 0,
    live: true,
    seen: [] as number[],
    ends: [] as (() => void)[],
    settled: 0,
    out: null as unknown as Coalesced,
  }
  r.out = new Coalesced(
    () => {
      r.seen.push(r.state)
      return new Promise<void>((done) => r.ends.push(done))
    },
    () => r.live,
    () => r.settled++,
  )
  return r
}

describe('a state on its way to the renderer', () => {
  it("sends a frame's changes as one, with the state as it is then", async () => {
    const r = rig()
    r.state = 1
    r.out.request()
    r.state = 2
    r.out.request()
    r.state = 3
    r.out.request()
    expect(r.seen).toEqual([])
    expect(r.out.sending).toBe(true)
    frame()
    expect(r.seen).toEqual([3])
    r.ends[0]()
    await settle()
    expect(r.out.sending).toBe(false)
    expect(r.settled).toBe(1)
  })

  it('sends a change that comes meanwhile after the one on its way, never two at once', async () => {
    const r = rig()
    r.state = 1
    r.out.request()
    frame()
    r.state = 2
    r.out.request()
    r.state = 3
    r.out.request()
    frame()
    // the first is still out
    expect(r.seen).toEqual([1])
    r.ends[0]()
    await settle()
    expect(r.seen).toEqual([1, 3])
    // still sending: what the renderer says meanwhile is older than the panel
    expect(r.out.sending).toBe(true)
    expect(r.settled).toBe(0)
    r.ends[1]()
    await settle()
    expect(r.out.sending).toBe(false)
    expect(r.settled).toBe(1)
  })

  it('says when the changes so far have gone', async () => {
    const r = rig()
    r.out.request()
    let gone = false
    void r.out.sent().then(() => (gone = true))
    await settle()
    expect(gone).toBe(false)
    frame()
    await settle()
    expect(gone).toBe(false)
    r.ends[0]()
    await settle()
    expect(gone).toBe(true)
    // with nothing on its way, at once
    await r.out.sent()
  })

  it('holds a state for a renderer just started until it is flushed', async () => {
    const r = rig()
    r.state = 7
    r.out.hold()
    // nothing goes by itself, and what the renderer says meanwhile is not copied back
    frame()
    expect(r.seen).toEqual([])
    expect(r.out.sending).toBe(true)
    const flushed = r.out.flush()
    expect(r.seen).toEqual([7])
    r.ends[0]()
    await flushed
    expect(r.out.sending).toBe(false)
  })

  it('drops what was waiting when the renderer stops', async () => {
    const r = rig()
    r.out.request()
    r.out.drop()
    expect(r.out.sending).toBe(false)
    frame()
    await settle()
    expect(r.seen).toEqual([])
    // and one on its way then ends without another after it
    r.out.request()
    frame()
    r.out.request()
    r.out.drop()
    r.ends[0]()
    await settle()
    expect(r.seen).toHaveLength(1)
    expect(r.out.sending).toBe(false)
  })

  it('sends nothing with no renderer', async () => {
    const r = rig()
    r.live = false
    r.out.request()
    frame()
    expect(r.seen).toEqual([])
    expect(r.out.sending).toBe(false)
    await r.out.sent()
  })

  it('stops when the renderer goes while one is on its way', async () => {
    const r = rig()
    r.out.request()
    frame()
    r.out.request()
    r.live = false
    r.ends[0]()
    await settle()
    expect(r.seen).toHaveLength(1)
    expect(r.out.sending).toBe(false)
  })
})
