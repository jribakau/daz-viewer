// The built-in fabric details: their keys, previews, what each sends and which one a surface shows.

import { describe, expect, it } from 'vitest'
import { FABRICS, fabricOf, fabricPreviewRel, fabricValues } from '../src/lib/fabrics'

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
