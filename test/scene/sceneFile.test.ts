// The scene file: node keys survive duplicate names, material edits round-trip through JSON,
// and a file this version can't read is refused with a reason.

import { describe, expect, it } from 'vitest'
import * as THREE from 'three/webgpu'
import { findNode, nodeKey, parseScene, SCENE_VERSION } from '../../src/lib/scene/sceneFile'
import { applyEdits, editsFromJson, editsToJson, inspectorValues } from '../../src/lib/materials/edits'

function graph() {
  const root = new THREE.Group()
  root.name = 'Figure'
  const hip = new THREE.Group()
  hip.name = 'hip'
  const eyeL = new THREE.Mesh()
  eyeL.name = 'Eye'
  const eyeR = new THREE.Mesh()
  eyeR.name = 'Eye'
  const odd = new THREE.Mesh()
  odd.name = 'a/b #1'
  hip.add(eyeL, eyeR, odd)
  root.add(hip)
  return { root, hip, eyeL, eyeR, odd }
}

describe('node keys', () => {
  it('names the path and numbers same-named siblings', () => {
    const g = graph()
    expect(nodeKey(g.hip, g.root)).toBe('hip')
    expect(nodeKey(g.eyeL, g.root)).toBe('hip/Eye')
    expect(nodeKey(g.eyeR, g.root)).toBe('hip/Eye#1')
    expect(nodeKey(g.root, g.root)).toBe('')
  })

  it('finds every node back, including names with slashes and hashes', () => {
    const g = graph()
    for (const o of [g.hip, g.eyeL, g.eyeR, g.odd, g.root]) expect(findNode(g.root, nodeKey(o, g.root)!)).toBe(o)
    expect(findNode(g.root, 'hip/Nose')).toBeNull()
    expect(findNode(g.root, 'hip/Eye#2')).toBeNull()
  })

  it('returns null for a node outside the root', () => {
    const g = graph()
    expect(nodeKey(new THREE.Group(), g.root)).toBeNull()
  })
})

describe('material edits', () => {
  it('round-trip through JSON and apply back onto a material', () => {
    const m = new THREE.MeshPhysicalMaterial()
    const before = inspectorValues(m)
    const json = editsToJson({ color: new THREE.Color('#ff8040'), roughness: 0.3, alphaMode: 'hash', doubleSided: true, emissive: new THREE.Color('#102030'), clearcoat: 0.5 })
    expect(json).toEqual({ color: '#ff8040', roughness: 0.3, alphaMode: 'hash', doubleSided: true, emissive: '#102030', clearcoat: 0.5 })
    const edits = editsFromJson(JSON.parse(JSON.stringify(json)))
    // no surface behind this material: applied, but nothing recorded
    expect(applyEdits(m, edits)).toBe(false)
    const after = inspectorValues(m)
    expect(after.color.getHexString()).toBe('ff8040')
    expect(after.roughness).toBe(0.3)
    expect(after.alphaMode).toBe('hash')
    expect(after.doubleSided).toBe(true)
    expect(after.emissive.getHexString()).toBe('102030')
    expect(after.clearcoat).toBe(0.5)
    // untouched fields keep their values
    expect(after.metalness).toBe(before.metalness)
    expect(after.opacity).toBe(before.opacity)
  })
})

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
