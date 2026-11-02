// The built-in fabric details: their keys, previews, what each sends and which one a surface shows.

import { readFileSync } from 'node:fs'
import { describe, expect, it } from 'vitest'
import { FABRIC_DIR, FABRICS, fabricOf, fabricPreviewRel, fabricValues } from '../src/lib/fabrics'

describe('fabrics', () => {
  it("has the renderer's keys, in its order", () => {
    expect(FABRICS.map((f) => f.key)).toEqual(['denim', 'canvas', 'linen', 'knit', 'satin', 'corduroy', 'leather'])
    expect(FABRICS.every((f) => f.label && f.title)).toBe(true)
  })

  it('finds a preview where the Rust shell writes it', () => {
    expect(fabricPreviewRel('denim')).toBe('/Runtime/Textures/FigureViewer/Fabrics/v1/denim-preview.png')
  })

  it('sends a fabric alone, keeping the scale and strength, and none as no detail at all', () => {
    expect(fabricValues(FABRICS[0])).toEqual({ fabric: 'denim' })
    expect(fabricValues(null)).toEqual({ fabric: null, fabricScale: null, fabricStrength: null })
  })

  it('knows the fabric a surface has, and none for one it does not know or that is not an edit', () => {
    expect(fabricOf({ fabric: 'knit' }, ['fabric'])).toBe('knit')
    expect(fabricOf({ fabric: 'tweed' }, ['fabric'])).toBeNull()
    expect(fabricOf({ fabric: '' }, ['fabric'])).toBeNull()
    expect(fabricOf({ fabric: 'knit' }, [])).toBeNull()
    expect(fabricOf({}, [])).toBeNull()
  })
})

// The fabric list is written three times: here, in the Rust shell that draws the maps
// (src-tauri/src/fabrics.rs) and in the renderer that measures them (figure/materials/fabric.cpp).
// A key or a folder version changed in one alone would leave the others looking for maps that
// aren't there, so the copies are read and held to this one.
describe('the fabric list, as the shell and the renderer have it', () => {
  // (vitest runs from the repo's root)
  const read = (path: string) => readFileSync(path, 'utf8')
  it('names the same fabrics in the same order', () => {
    const rust = read('src-tauri/src/fabrics.rs').match(/pub const KEYS: \[&str; \d+\] = \[([^\]]*)\]/)?.[1]
    expect(rust?.match(/"([a-z]+)"/g)?.map((k) => k.slice(1, -1))).toEqual(FABRICS.map((f) => f.key))
    const cpp = [...read('native/vk_gltf_renderer/figure/materials/fabric.cpp').matchAll(/Fabric\{"([a-z]+)"/g)].map((m) => m[1])
    expect(cpp).toEqual(FABRICS.map((f) => f.key))
  })
  it('keeps the maps in the same folder', () => {
    expect(read('src-tauri/src/fabrics.rs')).toContain(`pub const DIR: &str = "${FABRIC_DIR.slice(1)}";`)
    expect(read('native/vk_gltf_renderer/figure/materials/fabric.hpp')).toContain(`kFabricDir = "${FABRIC_DIR}/";`)
  })
})
