import { describe, expect, it, vi } from 'vitest'
import { UndoStack, type Step } from '../../src/lib/undo/stack'

function counter() {
  const log: string[] = []
  const step = (label: string, key?: string): Step => ({
    label,
    key,
    undo: async () => void log.push(`undo ${label}`),
    redo: async () => void log.push(`redo ${label}`),
  })
  return { log, step }
}

describe('UndoStack', () => {
  it('undoes and redoes in order', async () => {
    const { log, step } = counter()
    const s = new UndoStack()
    s.push(step('a'))
    s.push(step('b'))
    expect(s.undoLabel).toBe('b')
    await s.undo()
    await s.undo()
    await s.undo()
    expect(log).toEqual(['undo b', 'undo a'])
    expect(s.undoLabel).toBeNull()
    expect(s.redoLabel).toBe('a')
    await s.redo()
    expect(log.at(-1)).toBe('redo a')
    expect(s.undoLabel).toBe('a')
    expect(s.redoLabel).toBe('b')
  })

  it('merges a drag into one step: the first undo, the last redo', async () => {
    let now = 0
    const s = new UndoStack({ now: () => now, mergeMs: 800 })
    const log: string[] = []
    const edit = (v: number): Step => ({ label: 'Move', key: 'k', undo: async () => void log.push(`undo ${v}`), redo: async () => void log.push(`redo ${v}`) })
    s.push(edit(1))
    now = 500
    s.push(edit(2))
    now = 1200
    s.push(edit(3))
    await s.undo()
    expect(log).toEqual(['undo 1'])
    await s.redo()
    expect(log).toEqual(['undo 1', 'redo 3'])
    // past the window, a new step
    now = 3000
    s.push(edit(4))
    await s.undo()
    expect(log.at(-1)).toBe('undo 4')
  })

  it('a new edit drops what was undone, and does not merge into a step after an undo', async () => {
    const { step } = counter()
    let now = 0
    const s = new UndoStack({ now: () => now })
    s.push(step('a', 'k'))
    s.push(step('b'))
    await s.undo()
    expect(s.redoLabel).toBe('b')
    now = 10
    s.push(step('c', 'k'))
    expect(s.redoLabel).toBeNull()
    expect(s.undoLabel).toBe('c')
    await s.undo()
    expect(s.undoLabel).toBe('a')
  })

  it('a step undone and redone does not take the next edit into it', async () => {
    const { step } = counter()
    const s = new UndoStack({ now: () => 0 })
    s.push(step('a', 'k'))
    await s.undo()
    await s.redo()
    s.push(step('b', 'k'))
    expect(s.undoLabel).toBe('b')
    await s.undo()
    expect(s.undoLabel).toBe('a')
  })

  it('forgets a step it was handed back, done or undone, and leaves the others', async () => {
    const { log, step } = counter()
    const changed = vi.fn()
    const s = new UndoStack({ changed })
    s.push(step('a'))
    const b = s.push(step('b'))
    s.push(step('c'))
    changed.mockClear()
    s.drop(b)
    expect(changed).toHaveBeenCalledTimes(1)
    await s.undo()
    await s.undo()
    expect(log).toEqual(['undo c', 'undo a'])
    // already gone: nothing changes
    changed.mockClear()
    s.drop(b)
    expect(changed).not.toHaveBeenCalled()
    const c = s.push(step('d'))
    await s.undo()
    s.drop(c)
    expect(s.redoLabel).toBeNull()
  })

  it('drops a step that fails and says so', async () => {
    const failed = vi.fn()
    const s = new UndoStack({ failed })
    s.push({ label: 'bad', undo: () => Promise.reject(new Error('no')), redo: async () => {} })
    await s.undo()
    expect(failed).toHaveBeenCalledWith('bad', expect.any(Error))
    expect(s.undoLabel).toBeNull()
    expect(s.redoLabel).toBeNull()
  })

  it('runs one undo at a time', async () => {
    const s = new UndoStack()
    const order: string[] = []
    let release!: () => void
    s.push({ label: 'a', undo: async () => void order.push('a'), redo: async () => {} })
    s.push({ label: 'b', undo: () => new Promise<void>((r) => (release = () => (order.push('b'), r()))), redo: async () => {} })
    const first = s.undo()
    const second = s.undo()
    await Promise.resolve()
    expect(order).toEqual([])
    release()
    await first
    await second
    expect(order).toEqual(['b', 'a'])
  })

  it('keeps at most the limit', async () => {
    const { step } = counter()
    const s = new UndoStack({ limit: 2 })
    s.push(step('a'))
    s.push(step('b'))
    s.push(step('c'))
    await s.undo()
    await s.undo()
    expect(s.undoLabel).toBeNull()
    expect(s.redoLabel).toBe('b')
  })

  it('follows ids made again, through a chain', () => {
    const s = new UndoStack()
    s.alias('p:1', 'p:5')
    s.alias('p:5', 'p:9')
    expect(s.resolve('p:1')).toBe('p:9')
    expect(s.resolve('p:2')).toBe('p:2')
    s.alias('p:9', 'p:1')
    // a loop does not hang
    expect(['p:1', 'p:5', 'p:9']).toContain(s.resolve('p:1'))
    s.clear()
    expect(s.resolve('p:1')).toBe('p:1')
  })

  describe('a recovered scene (remap)', () => {
    // a step that sends what it names, as history.svelte's do
    const naming = (sent: string[], s: UndoStack, label: string, ...ids: string[]): Step => ({
      label,
      undo: async () => void sent.push(...ids.map((id) => `${label} ${s.resolve(id)}`)),
      redo: async () => void sent.push(...ids.map((id) => `${label} ${s.resolve(id)}`)),
    })

    it('maps the steps from before once, though the new ids are the old ones swapped', async () => {
      const sent: string[] = []
      const s = new UndoStack()
      s.push(naming(sent, s, 'a', 'p:1', 'p:2'))
      s.remap(new Map([['p:1', 'p:2'], ['p:2', 'p:1']]))
      await s.undo()
      expect(sent).toEqual(['a p:2', 'a p:1'])
    })

    it('leaves the ids of steps after it as they are', async () => {
      const sent: string[] = []
      const s = new UndoStack({ now: () => 0 })
      s.push({ ...naming(sent, s, 'old', 'p:1'), key: 'k' })
      s.remap(new Map([['p:1', 'p:2']]))
      // the same key in the merge window: still a step of its own, of the new renderer
      s.push({ ...naming(sent, s, 'new', 'p:1'), key: 'k' })
      expect(s.resolve('p:1')).toBe('p:1')
      await s.undo()
      await s.undo()
      expect(sent).toEqual(['new p:1', 'old p:2'])
    })

    it('drops a step whose prop the copy lacks instead of reaching the prop that has its id now', async () => {
      const sent: string[] = []
      const failed = vi.fn()
      const s = new UndoStack({ failed })
      s.push(naming(sent, s, 'a', 'p:1'))
      // p:3 was added after the copy was made; the new renderer has a p:3 of its own
      s.push(naming(sent, s, 'b', 'p:3'))
      s.remap(new Map([['p:1', 'p:3']]))
      await s.undo()
      expect(sent).toEqual([])
      expect(failed).toHaveBeenCalledWith('b', expect.any(Error))
      expect(s.redoLabel).toBeNull()
      await s.undo()
      expect(sent).toEqual(['a p:3'])
    })

    it('follows what a step from before makes again into the renderer there is now', async () => {
      const sent: string[] = []
      const s = new UndoStack()
      // undo puts the removed p:4 back; the new renderer gives it p:1, which the copy's p:1 has too
      s.push(naming(sent, s, 'move', 'p:4'))
      s.push({ label: 'remove', undo: async () => s.alias('p:4', 'p:1'), redo: async () => {} })
      s.alias('p:1', 'p:5')
      s.remap(new Map([['p:5', 'p:2']]))
      await s.undo()
      await s.undo()
      expect(sent).toEqual(['move p:1'])
      // the old p:1 is still the copy's
      expect(s.resolve('p:1')).toBe('p:1')
    })

    it('starts afresh on clear', () => {
      const s = new UndoStack()
      s.remap(new Map([['p:1', 'p:2']]))
      s.clear()
      expect(s.resolve('p:1')).toBe('p:1')
    })
  })
})
