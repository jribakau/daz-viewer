// A material preset names the node it edits by the preset's own node id, which says the loaded
// node's name and parent. A strand hair carries two caps of the same name, the hidden growth cap
// and the visible one under it: each edit has to land on its own cap only.

import { describe, expect, it, vi } from 'vitest'
import * as THREE from 'three/webgpu'

vi.mock('../../src/lib/viewer/Textures', async (orig) => ({
  ...(await orig<object>()),
  createLoadContext: () => ({ settled: async () => {} }),
  downsizeTextures: async () => {},
}))
vi.mock('../../src/lib/loaders/dson/figure', async (orig) => ({ ...(await orig<object>()), textureGetter: () => () => null }))

const { Wardrobe } = await import('../../src/lib/wardrobe/Wardrobe')

function capMesh(): THREE.Mesh {
  const material = new THREE.MeshStandardMaterial()
  material.userData.dsonChannels = new Map()
  const mesh = new THREE.Mesh(new THREE.BufferGeometry(), [material])
  mesh.userData.dsonSurfaces = ['Cap']
  return mesh
}

const group = (name: string, ...children: THREE.Object3D[]) => {
  const g = new THREE.Group()
  g.userData.dsonNode = name
  g.add(...children)
  return g
}

describe('material presets on nodes that share a name', () => {
  it('give each cap its own surface values', async () => {
    const ghost = capMesh()
    const cap = capMesh()
    const figure = group('Genesis9', group('Cap0', ghost, group('Cap0', cap)))
    const wardrobe = Object.create(Wardrobe.prototype) as InstanceType<typeof Wardrobe>
    Object.assign(wardrobe, {
      items: [{ meshes: [ghost, cap], nodeNames: new Set(['Cap0']), morphIds: new Map(), objects: [] }],
      figure: { group: figure, library: null },
      model: { morphs: { setMany() {}, has: () => false }, root: figure },
    })
    const doc = {
      scene: {
        nodes: [
          { id: 'Genesis9', url: 'name://@selection/Genesis9:' },
          { id: 'Cap0', url: 'name://@selection/Cap0:', parent: '#Genesis9' },
          { id: 'Cap0-1', url: 'name://@selection/Cap0:', parent: '#Cap0' },
        ],
        animations: [
          { url: 'Cap0#materials/Cap:?diffuse/value', keys: [[0, [1, 1, 1]]] },
          { url: 'Cap0-1#materials/Cap:?diffuse/value', keys: [[0, [1, 0, 0]]] },
        ],
      },
    }
    await wardrobe.applyPreset(doc, 'Hair Pink.duf', { fallbacks: [], maxTextureSize: 0 } as never)
    const colorOf = (m: THREE.Mesh) => ((m.material as THREE.MeshStandardMaterial[])[0]).color
    expect(colorOf(ghost).g).toBeCloseTo(1, 5)
    expect(colorOf(cap).r).toBeCloseTo(1, 5)
    expect(colorOf(cap).g).toBeCloseTo(0, 5)
  })
})
