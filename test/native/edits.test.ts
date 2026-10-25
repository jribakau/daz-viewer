import { describe, expect, it } from 'vitest'
import { editsScene, eventEditsScene } from '../../src/lib/native/edits'

describe('editsScene', () => {
  it('counts what a scene file records', () => {
    for (const cmd of ['load', 'wear', 'prop.add', 'prop.set', 'prop.remove', 'prop.duplicate', 'morph.set', 'morph.reset', 'pose.set', 'pose.eyes', 'material.set', 'material.eyes', 'wardrobe.remove', 'wardrobe.collision', 'dforce.enable', 'dforce.mode'])
      expect(editsScene(cmd), cmd).toBe(true)
  })

  it('leaves out selecting, the view, lighting and reads', () => {
    for (const cmd of ['select', 'view.set', 'view.use', 'camera.set', 'camera.frame', 'lighting.set', 'render.mode', 'params.set', 'scene.state', 'scene.clear', 'scene.restore', 'export.glb', 'loading', 'proposal'])
      expect(editsScene(cmd), cmd).toBe(false)
  })
})

describe('eventEditsScene', () => {
  it('takes the gizmo moving props and a bone rotated in the viewport', () => {
    expect(eventEditsScene({ topic: 'scene', kind: 'patch', data: { props: { 'p:1': { transform: {} } } } })).toBe(true)
    expect(eventEditsScene({ topic: 'pose/p:2', kind: 'patch', data: { changed: 3 } })).toBe(true)
  })

  it('leaves out snapshots, the camera looked through and other topics', () => {
    expect(eventEditsScene({ topic: 'scene', kind: 'snapshot', data: { props: {} } })).toBe(false)
    expect(eventEditsScene({ topic: 'scene', kind: 'patch', data: { view: 'p:3' } })).toBe(false)
    expect(eventEditsScene({ topic: 'camera', kind: 'patch', data: { position: [0, 1, 2] } })).toBe(false)
    expect(eventEditsScene({ topic: 'selection', kind: 'patch', data: { prop: 'p:1' } })).toBe(false)
  })
})
