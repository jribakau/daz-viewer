// The axis widget over the native view orients itself from the renderer's camera topic
// (position, target, up): it has to agree with how three orients a camera that looks at a point.

import { describe, expect, it } from 'vitest'
import * as THREE from 'three/webgpu'
import { quatFromLookAt, VIEW_DIRECTIONS, type ViewName } from '../../src/lib/viewer/view'

function threeQuat(position: THREE.Vector3, target: THREE.Vector3, up: THREE.Vector3) {
  const m = new THREE.Matrix4().lookAt(position, target, up)
  return new THREE.Quaternion().setFromRotationMatrix(m)
}

describe('quatFromLookAt', () => {
  const target = new THREE.Vector3(0.1, 1.2, -0.3)
  const up = new THREE.Vector3(0, 1, 0)
  const views: ViewName[] = ['front', 'back', 'left', 'right', 'top', 'bottom', 'threeQuarter']

  for (const view of views) {
    it(`matches three's lookAt for the ${view} view`, () => {
      const position = new THREE.Vector3(...VIEW_DIRECTIONS[view]).normalize().multiplyScalar(2.5).add(target)
      const want = threeQuat(position, target, up)
      const [x, y, z, w] = quatFromLookAt(position.toArray(), target.toArray(), up.toArray())
      // q and -q are the same rotation
      expect(Math.abs(want.dot(new THREE.Quaternion(x, y, z, w)))).toBeCloseTo(1, 9)
    })
  }

  it('looks straight down an up axis the way three does', () => {
    const position = new THREE.Vector3(0, 3, 0)
    const origin = new THREE.Vector3()
    const want = threeQuat(position, origin, up)
    const [x, y, z, w] = quatFromLookAt([0, 3, 0], [0, 0, 0], [0, 1, 0])
    expect(Math.abs(want.dot(new THREE.Quaternion(x, y, z, w)))).toBeCloseTo(1, 9)
  })
})
