import { describe, expect, it } from 'vitest'
import { Wipe } from '../src/lib/native/wipe.svelte'

type Sent = { keep?: boolean; at: number | null }

// A send that answers when told to, as a renderer busy with a frame would
function rig() {
  const sent: Sent[] = []
  const answers: (() => void)[] = []
  const wipe = new Wipe((args) => {
    sent.push(args)
    return new Promise<void>((resolve) => answers.push(resolve))
  })
  const answer = async () => {
    answers.shift()?.()
    await Promise.resolve()
    await Promise.resolve()
  }
  return { wipe, sent, answer }
}

describe('the wipe against a kept frame', () => {
  it('keeps the frame with the divider in the middle, and ends with null', () => {
    const { wipe, sent } = rig()
    wipe.keep()
    expect(wipe.on).toBe(true)
    expect(sent).toEqual([{ keep: true, at: 0.5 }])
    wipe.end()
    expect(wipe.on).toBe(false)
    expect(sent.at(-1)).toEqual({ at: null })
  })

  it('sends one move at a time, the latest next, and none once ended', async () => {
    const { wipe, sent, answer } = rig()
    wipe.keep()
    await answer()
    wipe.move(0.3)
    wipe.move(0.4)
    wipe.move(0.45)
    expect(sent.map((s) => s.at)).toEqual([0.5, 0.3])
    await answer()
    expect(sent.map((s) => s.at)).toEqual([0.5, 0.3, 0.45])
    wipe.move(0.6)
    wipe.end()
    await answer()
    expect(sent.at(-1)).toEqual({ at: null })
    expect(sent.some((s) => s.at === 0.6)).toBe(false)
  })

  it('keeps the divider inside the view, and moves nothing while off', () => {
    const { wipe, sent } = rig()
    wipe.move(0.7)
    expect(sent).toEqual([])
    wipe.keep()
    wipe.move(-1)
    expect(wipe.at).toBe(0)
    wipe.move(3)
    expect(wipe.at).toBe(1)
  })
})
