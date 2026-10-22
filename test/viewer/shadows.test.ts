// What flags the shadow map for a redraw: poses, visibility and cutouts do; colours, roughness,
// selection and the sun (which flags its own map) don't.

import { describe, expect, it } from 'vitest'
import * as THREE from 'three/webgpu'
import { isAlphaMap, movesShadows, redrawsShadows, shadowKey } from '../../src/lib/viewer/shadows'
import type { Edit } from '../../src/lib/state/edits'

const mat = () => new THREE.MeshStandardMaterial()

describe('edits and shadows', () => {
  const obj = new THREE.Object3D()
  it('says which edits can move a shadow', () => {
    const moves: Edit[] = [
      { type: 'pose', bones: [obj] },
      { type: 'morph', meshes: [] },
      { type: 'visibility', objects: [obj] },
      { type: 'transform', objects: [obj] },
      { type: 'animation' },
      { type: 'removed', objects: [obj] },
      { type: 'added', objects: [obj] },
      { type: 'structure' },
      { type: 'material', materials: [mat()] },
      { type: 'material', materials: [mat()], shadows: true },
    ]
    for (const e of moves) expect(movesShadows(e), e.type).toBe(true)
    expect(movesShadows({ type: 'material', materials: [mat()], shadows: false })).toBe(false)
    expect(movesShadows({ type: 'sun' })).toBe(false)
  })

  it('tells a cutout edit from a colour edit', () => {
    const m = mat()
    const key = shadowKey(m)
    m.color.set('#ff0000')
    m.roughness = 0.2
    m.metalness = 0.5
    m.emissiveIntensity = 3
    m.normalScale.set(2, 2)
    expect(shadowKey(m)).toBe(key)
    const edits: ((x: THREE.MeshStandardMaterial) => void)[] = [
      (x) => (x.opacity = 0.4),
      (x) => (x.alphaTest = 0.5),
      (x) => (x.transparent = true),
      (x) => (x.alphaHash = true),
      (x) => (x.side = THREE.DoubleSide),
      (x) => (x.alphaMap = new THREE.Texture()),
    ]
    for (const edit of edits) {
      const x = mat()
      const before = shadowKey(x)
      edit(x)
      expect(shadowKey(x)).not.toBe(before)
    }
  })

  it('finds a texture that is a material\'s alpha map', () => {
    const alpha = new THREE.Texture()
    const color = new THREE.Texture()
    const root = new THREE.Group()
    root.add(new THREE.Mesh(new THREE.BufferGeometry(), new THREE.MeshStandardMaterial({ map: color })))
    root.add(new THREE.Mesh(new THREE.BufferGeometry(), [mat(), new THREE.MeshStandardMaterial({ alphaMap: alpha })]))
    expect(isAlphaMap(root, alpha)).toBe(true)
    expect(isAlphaMap(root, color)).toBe(false)
  })
})

describe('render requests', () => {
  it('redraw the shadow map by default', () => {
    expect(redrawsShadows({})).toBe(true)
    expect(redrawsShadows({ shadows: true })).toBe(true)
  })
  it('leave it alone for a camera move or a change that does not reach it', () => {
    expect(redrawsShadows({ cameraOnly: true })).toBe(false)
    expect(redrawsShadows({ shadows: false })).toBe(false)
  })
})
