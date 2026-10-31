import { describe, expect, it } from 'vitest'
import { surfaceEdits } from '../src/lib/surfaceEdits'

type Sent = { prop: string | undefined; ids: string[]; values: Record<string, unknown> }

function rig(answer?: () => Promise<unknown>) {
  const sent: Sent[] = []
  const frames: (() => void)[] = []
  const edits = surfaceEdits(
    (prop, ids, values) => {
      sent.push({ prop, ids, values })
      return answer?.()
    },
    (run) => frames.push(run),
    () => frames.pop(),
  )
  return { edits, sent, frame: () => frames.splice(0).forEach((run) => run()) }
}

describe('surfaceEdits', () => {
  it('sends a frame of changes as one command', () => {
    const { edits, sent, frame } = rig()
    edits.edit('a', ['m:1'], { roughness: 0.2 })
    edits.edit('a', ['m:1'], { roughness: 0.3, specular: 0.5 })
    expect(sent).toEqual([])
    frame()
    expect(sent).toEqual([{ prop: 'a', ids: ['m:1'], values: { roughness: 0.3, specular: 0.5 } }])
  })

  it('sends a change to the surfaces it was made on, when the pick moves within the frame', () => {
    const { edits, sent, frame } = rig()
    edits.edit('a', ['m:1'], { roughness: 0.2 })
    edits.edit('a', ['m:2'], { roughness: 0.9 })
    expect(sent).toEqual([{ prop: 'a', ids: ['m:1'], values: { roughness: 0.2 } }])
    frame()
    expect(sent[1]).toEqual({ prop: 'a', ids: ['m:2'], values: { roughness: 0.9 } })
  })

  it('tells one figure from another with the same surface ids', () => {
    const { edits, sent, frame } = rig()
    edits.edit('a', ['m:1'], { roughness: 0.2 })
    edits.edit('b', ['m:1'], { roughness: 0.9 })
    frame()
    expect(sent.map((s) => s.prop)).toEqual(['a', 'b'])
    expect(sent.map((s) => s.values.roughness)).toEqual([0.2, 0.9])
  })

  it('holds what comes next until the answer, then sends only the newest', async () => {
    let done!: () => void
    const { edits, sent, frame } = rig(() => new Promise<void>((resolve) => (done = resolve)))
    edits.edit('a', ['m:1'], { roughness: 0.1 })
    frame()
    edits.edit('a', ['m:1'], { roughness: 0.2 })
    edits.edit('a', ['m:1'], { roughness: 0.3 })
    frame()
    expect(sent).toHaveLength(1)
    done()
    await Promise.resolve()
    await Promise.resolve()
    frame()
    expect(sent.map((s) => s.values.roughness)).toEqual([0.1, 0.3])
  })

  it('a flush sends what waits, to its own surfaces, and a discard drops it', () => {
    const { edits, sent, frame } = rig()
    edits.edit('a', ['m:1'], { roughness: 0.2 })
    edits.flush()
    expect(sent).toEqual([{ prop: 'a', ids: ['m:1'], values: { roughness: 0.2 } }])
    edits.edit('a', ['m:1'], { roughness: 0.5 })
    edits.discard()
    frame()
    expect(sent).toHaveLength(1)
  })

  it('does nothing with no surfaces', () => {
    const { edits, sent, frame } = rig()
    edits.edit('a', [], { roughness: 0.2 })
    frame()
    expect(sent).toEqual([])
  })
})
