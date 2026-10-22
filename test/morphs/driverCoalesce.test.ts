// Lazy morph files that arrive during a character load re-run the driver once, not once each.

import { describe, expect, it, vi } from 'vitest'
import * as THREE from 'three/webgpu'
import { MorphSet } from '../../src/lib/morphs/MorphSet'

const part = (mesh: THREE.Mesh) => [{ mesh, target: { indices: Int32Array.from([0]), deltas: new Float32Array([0, 0, 1]) }, label: 'x' }]

function setup(files: number) {
  const mesh = new THREE.Mesh(new THREE.BufferGeometry().setAttribute('position', new THREE.BufferAttribute(new Float32Array(9), 3)))
  const morphs = new MorphSet()
  const driver = { update: vi.fn() }
  morphs.driver = driver
  const releases: (() => void)[] = []
  for (let i = 0; i < files; i++) {
    morphs.addLazy(`m${i}`, () => new Promise((resolve) => releases.push(() => resolve(part(mesh) as never))))
  }
  return { morphs, driver, releases }
}

describe('lazy morph files and the driver', () => {
  it('runs once for files that arrive together', async () => {
    const { morphs, driver, releases } = setup(40)
    const loads = Array.from({ length: 40 }, (_, i) => morphs.ensureLoaded(`m${i}`))
    releases.forEach((r) => r())
    await Promise.all(loads)
    expect(driver.update).toHaveBeenCalledTimes(1)
  })

  it('has run before a load it was awaited on resolves', async () => {
    const { morphs, driver, releases } = setup(1)
    const load = morphs.ensureLoaded('m0')
    releases[0]()
    await load
    expect(driver.update).toHaveBeenCalledTimes(1)
  })

  it('runs again, within a bounded time, while loads keep arriving', async () => {
    vi.useFakeTimers()
    try {
      const { morphs, driver, releases } = setup(3)
      const loads = [0, 1, 2].map((i) => morphs.ensureLoaded(`m${i}`))
      releases[0]()
      await vi.advanceTimersByTimeAsync(0)
      expect(driver.update).not.toHaveBeenCalled() // others are still loading
      await vi.advanceTimersByTimeAsync(200)
      expect(driver.update).toHaveBeenCalledTimes(1) // not held until the slowest file
      releases[1]()
      releases[2]()
      await Promise.all(loads)
      expect(driver.update).toHaveBeenCalledTimes(2)
    } finally {
      vi.useRealTimers()
    }
  })
})
