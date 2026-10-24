// The scene file: a file this version reads is filled in where sections are absent, and one it
// can't read is refused with a reason.

import { describe, expect, it } from 'vitest'
import { parseScene, SCENE_VERSION } from '../../src/lib/scene/sceneFile'

describe('parseScene', () => {
  it('reads a current file and fills absent sections', () => {
    const s = parseScene(JSON.stringify({ version: SCENE_VERSION, model: { rel: 'People/Genesis 9/Genesis 9.duf', path: null, libraryRoot: null } }))
    expect(s.model.rel).toBe('People/Genesis 9/Genesis 9.duf')
    expect(s.worn).toEqual([])
    expect(s.morphs).toEqual({})
    expect(s.pose).toEqual([])
    expect(s.nodes).toEqual({})
    expect(s.materials).toEqual({})
  })

  it('refuses other files with a reason', () => {
    expect(() => parseScene('not json')).toThrow(/JSON/)
    expect(() => parseScene('{"asset":{"version":"2.0"}}')).toThrow(/not a Figure Viewer scene/)
    expect(() => parseScene(JSON.stringify({ version: 99, model: { rel: 'x.duf' } }))).toThrow(/version 99/)
  })
})
