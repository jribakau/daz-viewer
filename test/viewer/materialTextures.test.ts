// Maps that never occupy a material slot still have to be disposed: a PBRSkin detail normal is
// closed over by a shader function, and a skin translucency map is only on the Surface. Both are
// tracked by the streamer from load time. materialTextures is what disposal and the budget walk.

import { afterEach, describe, expect, it, vi } from 'vitest'
import * as THREE from 'three/webgpu'
import type { DetailLayer, MakeupLayer } from '../../src/lib/materials/layers'
import { toRaster } from '../../src/lib/materials/raster'
import type { Surface } from '../../src/lib/materials/surface'
import { disposeObject, materialTextures } from '../../src/lib/viewer/Textures'
import { streamedTextures, trackTexture } from '../../src/lib/viewer/TextureStreamer'

const owned: THREE.Texture[] = []

afterEach(() => {
  for (const t of owned) t.dispose()
  owned.length = 0
})

function tex(name: string) {
  const t = new THREE.Texture()
  t.name = name
  owned.push(t)
  return t
}

/** A streamed texture: dispose must drop it from the registry, which is the streaming budget. */
function streamed(name: string) {
  const t = new THREE.CompressedTexture([{ data: new Uint8Array(16), width: 4, height: 4 }] as never, 4, 4, THREE.RGBA_BPTC_Format)
  t.name = name
  trackTexture(t, (max) => `http://cache.test/${name}?max=${max}`, { width: 1024, height: 1024 }, 4096)
  owned.push(t)
  return t
}

function detail(map: THREE.Texture, weightMap: THREE.Texture | null, roughnessMap: THREE.Texture | null): DetailLayer {
  return { map, mode: 'normal', strength: 1, weight: 1, weightMap, tiles: [4, 4], offset: [0, 0], roughness: 1, roughnessMap }
}

function makeup(map: THREE.Texture | null, weightMap: THREE.Texture | null): MakeupLayer {
  return { color: new THREE.Color(1, 1, 1), map, weight: 0.5, weightMap }
}

function surface(over: Partial<Surface>): Surface {
  return {
    name: 'Face',
    kind: 'skin',
    shader: 'pbrskin',
    base: { color: new THREE.Color(1, 1, 1), map: null },
    opacity: { value: 1, map: null },
    normal: null,
    bump: null,
    glossy: { weight: 1, reflectivity: 0.5, roughness: { value: 0.5, map: null } },
    dual: null,
    metallic: { value: 0, map: null },
    refraction: null,
    topCoat: null,
    emission: null,
    translucency: null,
    detail: null,
    makeup: null,
    ...over,
  }
}

function names(m: THREE.Material) {
  return materialTextures(m).map((t) => t.name).sort()
}

describe('materialTextures', () => {
  it('lists detail, makeup and a skin translucency map that no slot holds', () => {
    const base = tex('base')
    const pores = tex('detail')
    const mask = tex('detail-weight')
    const rough = tex('detail-roughness')
    const paint = tex('makeup')
    const paintMask = tex('makeup-weight')
    const scatter = tex('skin-tint')
    const m = toRaster(
      surface({
        base: { color: new THREE.Color(1, 0.8, 0.7), map: base },
        detail: detail(pores, mask, rough),
        makeup: makeup(paint, paintMask),
        translucency: { weight: 0.5, color: new THREE.Color(1, 0.6, 0.5), map: scatter, reflectanceTint: new THREE.Color(1, 1, 1), subsurface: null },
      }),
    )
    expect(names(m)).toEqual(['base', 'detail', 'detail-roughness', 'detail-weight', 'makeup', 'makeup-weight', 'skin-tint'])
    expect(materialTextures(m).filter((t) => t === base)).toHaveLength(1)
  })

  it('lists a hair translucency tint', () => {
    const base = tex('base')
    const hair = tex('hair-tint')
    const m = toRaster(
      surface({
        kind: 'hair',
        shader: 'iray',
        base: { color: new THREE.Color(0.1, 0.05, 0.02), map: base },
        translucency: { weight: 0.8, color: new THREE.Color(0.4, 0.2, 0.1), map: hair, reflectanceTint: new THREE.Color(1, 1, 1), subsurface: null },
      }),
    )
    expect(names(m)).toEqual(['base', 'hair-tint'])
  })

  it('disposeObject frees those maps once and drops them from the streaming budget', () => {
    const base = streamed('base')
    const pores = streamed('detail')
    const hair = streamed('hair-tint')
    const scatter = streamed('skin-tint')
    const skin = toRaster(
      surface({
        base: { color: new THREE.Color(1, 0.8, 0.7), map: base },
        detail: detail(pores, null, null),
        translucency: { weight: 0.5, color: new THREE.Color(1, 0.6, 0.5), map: scatter, reflectanceTint: new THREE.Color(1, 1, 1), subsurface: null },
      }),
    )
    const strands = toRaster(
      surface({
        kind: 'hair',
        shader: 'iray',
        base: { color: new THREE.Color(0.1, 0.05, 0.02), map: null },
        // the same detail map on a second material: one dispose for the whole model
        detail: detail(pores, null, null),
        translucency: { weight: 0.8, color: new THREE.Color(0.4, 0.2, 0.1), map: hair, reflectanceTint: new THREE.Color(1, 1, 1), subsurface: null },
      }),
    )
    const root = new THREE.Group()
    root.add(new THREE.Mesh(new THREE.BufferGeometry(), skin))
    root.add(new THREE.Mesh(new THREE.BufferGeometry(), strands))
    const gone = vi.fn()
    pores.addEventListener('dispose', gone)

    disposeObject(root)

    expect(gone).toHaveBeenCalledTimes(1)
    const left = streamedTextures().map((t) => t.name)
    expect(left).not.toContain('base')
    expect(left).not.toContain('detail')
    expect(left).not.toContain('hair-tint')
    expect(left).not.toContain('skin-tint')
  })
})
