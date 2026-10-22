// A model is shown before its textures arrive; what needs their pixels (the exports, the path
// tracer's atlas) waits on texturesSettled() for every load started so far.

import { describe, expect, it } from 'vitest'
import { createLoadContext, texturesSettled } from '../../src/lib/viewer/Textures'
import type { AssetSource } from '../../src/lib/ipc'

const flush = () => new Promise((r) => setTimeout(r, 0))

describe('texturesSettled', () => {
  it('waits for every load still running, and not for ones started after', async () => {
    const a = createLoadContext({} as AssetSource, [])
    const b = createLoadContext({} as AssetSource, [])
    a.manager.itemStart('a.png')
    b.manager.itemStart('b.png')
    let done = false
    const waited = texturesSettled().then(() => (done = true))
    a.manager.itemEnd('a.png')
    await flush()
    expect(done).toBe(false)
    b.manager.itemEnd('b.png')
    await waited
    expect(done).toBe(true)
    // nothing running: resolves at once
    let idle = false
    await texturesSettled().then(() => (idle = true))
    expect(idle).toBe(true)
  })
})
