// Aiming a figure's eyes at a point: both eyeballs converge, a turned and scaled figure still
// hits it, a formula offset is kept underneath, and the bone's own limits hold.

import { describe, expect, it } from 'vitest'
import * as THREE from 'three/webgpu'
import { MorphSet } from '../../src/lib/morphs/MorphSet'
import { PoseRig } from '../../src/lib/pose/PoseRig'
import { buildRig } from '../../src/lib/loaders/dson/skin'

const rot = (min = -80, max = 80) => ['x', 'y', 'z'].map((id) => ({ id, min, max, clamped: true }))

function figure(opts?: { limits?: [number, number]; orientY?: number; order?: string }) {
  const [min, max] = opts?.limits ?? [-80, 80]
  const channels = rot(min, max)
  const eye = (id: string, x: number, order: string, orientY: number) => ({
    id,
    type: 'bone',
    name: id,
    parent: '#head',
    center_point: [
      { id: 'x', value: x },
      { id: 'y', value: 16 },
      { id: 'z', value: 2 },
    ],
    rotation_order: order,
    orientation: [{ id: 'y', value: orientY }],
    rotation: channels,
  })
  const built = buildRig([
    { id: 'hip', type: 'figure', name: 'hip', center_point: [{ id: 'y', value: 0 }], rotation: channels },
    { id: 'head', type: 'bone', name: 'head', parent: '#hip', center_point: [{ id: 'y', value: 15 }], rotation: channels },
    eye('lEye', 3, opts?.order ?? 'XYZ', opts?.orientY ?? 0),
    eye('rEye', -3, 'YZX', -(opts?.orientY ?? 0)),
  ])!
  // the loader stands a figure up in metres and the user can turn the whole model
  const root = new THREE.Group()
  root.scale.setScalar(0.01)
  root.rotation.y = 0.4
  root.add(built.root)
  root.updateMatrixWorld(true)
  const pose = new PoseRig(built, [], new MorphSet())
  return { pose, built, root }
}

/** Angle between the bone's local +Z and the direction to `target`, in radians. */
function gazeError(bone: THREE.Bone, target: THREE.Vector3): number {
  bone.updateWorldMatrix(true, false)
  const at = bone.getWorldPosition(new THREE.Vector3())
  const want = target.clone().sub(at).normalize()
  const gaze = new THREE.Vector3(0, 0, 1).applyQuaternion(bone.getWorldQuaternion(new THREE.Quaternion()))
  return gaze.angleTo(want)
}

describe('aimEyes', () => {
  it('points both eyes at a point while the head is turned', () => {
    const { pose, built } = figure({ orientY: 18 })
    pose.set('head', 'rotation', 'x', 22)
    pose.set('head', 'rotation', 'y', -15)
    const target = new THREE.Vector3(0.4, 0.2, 1.5)
    expect(pose.aimEyes(target)).toBe(2)
    expect(gazeError(built.bones.get('lEye')!, target)).toBeCloseTo(0, 4)
    expect(gazeError(built.bones.get('rEye')!, target)).toBeCloseTo(0, 4)
    // the head was not asked to follow
    expect(pose.posed('head', 'rotation', 'x')).toBe(22)
  })

  it('keeps a formula offset and still lands on the aim', () => {
    const { pose, built } = figure()
    pose.setDriven(new Map([['lEye|rotation|y', 15]]))
    const eye = built.bones.get('lEye')!
    eye.updateWorldMatrix(true, false)
    const target = eye.getWorldPosition(new THREE.Vector3())
    target.add(new THREE.Vector3(0, 0, 1).applyQuaternion(eye.parent!.getWorldQuaternion(new THREE.Quaternion())))
    pose.aimEyes(target)
    // straight ahead is 0, so the dial takes the opposite of the formula's 15°
    expect(pose.posed('lEye', 'rotation', 'y')).toBeCloseTo(-15, 3)
    expect(gazeError(eye, target)).toBeCloseTo(0, 4)
  })

  it('stays inside the bone limits when the point is out of reach', () => {
    const { pose, built } = figure({ limits: [-8, 8] })
    const eye = built.bones.get('lEye')!
    eye.updateWorldMatrix(true, false)
    const ahead = eye.getWorldPosition(new THREE.Vector3())
    // beside the head: a full turn would be far past ±8°
    const target = ahead.clone().add(new THREE.Vector3(1, 0, 0))
    const before = gazeError(eye, target)
    pose.aimEyes(target)
    const pb = pose.get('lEye')!
    for (const a of pb.axes)
      if (a.kind === 'rotation') {
        expect(a.value).toBeGreaterThanOrEqual(-8)
        expect(a.value).toBeLessThanOrEqual(8)
      }
    expect(gazeError(eye, target)).toBeLessThan(before)
  })

  it('does nothing to a figure with no eye bones', () => {
    const channels = rot()
    const built = buildRig([
      { id: 'hip', type: 'figure', name: 'hip', center_point: [{ id: 'y', value: 0 }], rotation: channels },
      { id: 'head', type: 'bone', name: 'head', parent: '#hip', center_point: [{ id: 'y', value: 15 }], rotation: channels },
    ])!
    const pose = new PoseRig(built, [], new MorphSet())
    expect(pose.hasEyes).toBe(false)
    expect(pose.aimEyes(new THREE.Vector3(0, 1, 2))).toBe(0)
    expect(pose.changed).toBe(0)
  })
})
