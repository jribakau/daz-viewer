// What the material code makes of each kind of DAZ surface, as snapshots. A change in a snapshot
// is a change in what a renderer gets: intended ones are reviewed and the snapshot updated.

import { describe, expect, it } from 'vitest'
import * as THREE from 'three/webgpu'
import { buildMaterial } from '../../src/lib/loaders/dson/materials'
import { applyDazPresets } from '../../src/lib/materials/daz'
import { describeMaterial, stubTextures } from './describe'
import { CASES } from './surfaces'

describe('DSON materials', () => {
  const tex = stubTextures()
  for (const c of CASES) {
    it(c.name, () => {
      expect(describeMaterial(buildMaterial(c.name, c.ch, tex))).toMatchSnapshot()
    })
  }
})

describe('FBX presets', () => {
  it('gives DAZ surfaces their looks by name', () => {
    const tex = stubTextures()
    const root = new THREE.Group()
    const names = ['Face', 'Torso', 'Cornea', 'EyeMoisture', 'Irises', 'Eyelashes', 'Hair', 'Fingernails', 'Teeth', 'Mouth', 'Pants']
    const mats = names.map((name) => {
      const m = new THREE.MeshPhysicalMaterial({ name, color: 0xddbbaa, roughness: 0.5 })
      m.map = tex(`/T/${name}.jpg`, true)
      if (name === 'Hair' || name === 'Eyelashes') m.alphaMap = tex(`/T/${name}A.jpg`, false)
      m.bumpMap = tex(`/T/${name}B.jpg`, false)
      return m
    })
    root.add(new THREE.Mesh(new THREE.BufferGeometry(), mats))
    const changed = applyDazPresets(root)
    const out = (root.children[0] as THREE.Mesh).material as THREE.Material[]
    expect(changed).toBe(names.length - 1)
    expect(out.map(describeMaterial)).toMatchSnapshot()
  })
})
