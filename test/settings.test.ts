import { describe, expect, it, vi } from 'vitest'

vi.mock('@tauri-apps/api/core', () => ({ Channel: class {}, invoke: vi.fn(), isTauri: () => false }))

import { withDefaults, defaultSettings } from '../src/lib/ipc'
import { RECENT_MORPHS } from '../src/lib/morphList'

describe('stored settings', () => {
  it('starts with no favourite or recent dials', () => {
    expect(withDefaults({}).morphFavorites).toEqual([])
    expect(withDefaults({}).morphRecent).toEqual([])
    expect(defaultSettings.morphFavorites).toEqual([])
  })

  it('keeps the dials it can read, once each, and the recent list short', () => {
    const stored = {
      morphFavorites: ['a', 3, 'b', 'a'],
      morphRecent: [...Array.from({ length: 40 }, (_, i) => `m${i}`), null],
    } as unknown as Parameters<typeof withDefaults>[0]
    const s = withDefaults(stored)
    expect(s.morphFavorites).toEqual(['a', 'b'])
    expect(s.morphRecent).toHaveLength(RECENT_MORPHS)
    expect(s.morphRecent[0]).toBe('m0')
    expect(withDefaults({ morphFavorites: 'x' } as unknown as Parameters<typeof withDefaults>[0]).morphFavorites).toEqual([])
  })
})
