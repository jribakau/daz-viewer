// Normal maps are asked for as such (the texture cooker compresses them more carefully): the
// Normal Map channel and a detail layer in normal mode, not its height mode, nor any other map.

import { describe, expect, it } from 'vitest'
import * as THREE from 'three/webgpu'
import { parseDsonSurface, type TextureGetter, type TextureOptions } from '../../src/lib/materials/parse/dson'
import { channels } from './describe'

function requests(entries: [string, unknown, string?][]) {
  const asked = new Map<string, TextureOptions | undefined>()
  const tex: TextureGetter = (path, _srgb, opts) => {
    asked.set(path, opts)
    const t = new THREE.Texture()
    t.name = path
    return t
  }
  parseDsonSurface('Skin', channels(entries), tex)
  return [...asked].filter(([, o]) => o?.normal).map(([p]) => p).sort()
}

const skin: [string, unknown, string?][] = [
  ['Base Color', [1, 1, 1], '/T/Base.jpg'],
  ['Specular Lobe 1 Roughness', 0.5, '/T/Rough.jpg'],
  ['Normal Map', 1, '/T/Face_NM.jpg'],
  ['Bump Strength', 1, '/T/Bump.jpg'],
  ['Detail Enable', true],
  ['Detail Weight', 1, '/T/DetailWeight.jpg'],
  ['Detail Normal Map', 1, '/T/Detail.png'],
  ['Detail Horizontal Tiles', 20],
  ['Detail Vertical Tiles', 20],
]

describe('normal maps', () => {
  it('are asked for as normal maps, and nothing else is', () => {
    expect(requests([...skin, ['Detail Normal Map Mode', 1]])).toEqual(['/T/Detail.png', '/T/Face_NM.jpg'])
  })

  it('leave a detail layer in height mode as a plain map', () => {
    expect(requests([...skin, ['Detail Normal Map Mode', 0]])).toEqual(['/T/Face_NM.jpg'])
  })
})
