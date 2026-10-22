// The key light's shadow and the environment: the shadow camera reaches every part of the floor at
// any sun height, the shadow map is redrawn only when the sun moves, and a slow environment load
// doesn't replace one chosen after it.

import { describe, expect, it, vi } from 'vitest'
import * as THREE from 'three/webgpu'
import { Lighting } from '../../src/lib/viewer/Lighting'
import { decodeEnvironment } from '../../src/lib/workers/decode'

vi.stubGlobal('location', { search: '' }) // Lighting reads the page's query string
vi.mock('../../src/lib/workers/decode', () => ({ decodeEnvironment: vi.fn() }))

/** A figure-like box: 0.5 wide, 1.8 tall, standing on y = 0 away from the origin. */
const box = new THREE.Box3(new THREE.Vector3(2, 0, -1), new THREE.Vector3(2.5, 1.8, -0.6))

describe('Lighting', () => {
  it('puts the whole floor and model inside the shadow camera, whatever the sun height', () => {
    const lighting = new Lighting(new THREE.Scene())
    const sphere = box.getBoundingSphere(new THREE.Sphere())
    const floor = sphere.radius * 3
    lighting.fitTo(box, floor)
    for (let elevation = -10; elevation <= 90; elevation += 5)
      for (const azimuth of [-150, -45, 0, 60, 135]) {
        lighting.set({ sunElevation: elevation, sunAzimuth: azimuth })
        const sun = lighting.sun
        sun.updateMatrixWorld()
        sun.shadow.updateMatrices(sun)
        const cam = sun.shadow.camera
        const depth = (p: THREE.Vector3) => -p.clone().applyMatrix4(cam.matrixWorldInverse).z
        // the floor's edge, all round, at the box's foot
        for (let a = 0; a < 64; a++) {
          const p = new THREE.Vector3(sphere.center.x + Math.cos((a / 64) * Math.PI * 2) * floor, box.min.y, sphere.center.z + Math.sin((a / 64) * Math.PI * 2) * floor)
          const d = depth(p)
          // past the far plane it would read as lit; on the sun's side of the model nothing can shade it
          expect(d, `floor at elevation ${elevation}, azimuth ${azimuth}`).toBeLessThanOrEqual(cam.far)
        }
        // and every corner of the model, which casts the shadows
        for (let c = 0; c < 8; c++) {
          const p = new THREE.Vector3(c & 1 ? box.max.x : box.min.x, c & 2 ? box.max.y : box.min.y, c & 4 ? box.max.z : box.min.z)
          const v = p.clone().applyMatrix4(cam.matrixWorldInverse)
          expect(-v.z).toBeGreaterThanOrEqual(cam.near)
          expect(-v.z).toBeLessThanOrEqual(cam.far)
          expect(Math.abs(v.x)).toBeLessThanOrEqual(cam.right)
          expect(Math.abs(v.y)).toBeLessThanOrEqual(cam.top)
        }
      }
  })

  it('redraws the shadow map only when the sun moves', () => {
    const lighting = new Lighting(new THREE.Scene())
    lighting.fitTo(box, 3)
    const shadow = lighting.sun.shadow
    shadow.needsUpdate = false
    lighting.set({ envIntensity: 2, envRotation: 40, background: 'color', backgroundColor: '#123456' })
    lighting.set({ sunIntensity: 3, sunColor: '#ffeedd', sunShadowSoftness: 6 })
    expect(shadow.needsUpdate).toBe(false)
    // softness is read when the map is sampled
    expect(shadow.radius).toBe(6)
    lighting.set({ sunAzimuth: 10 })
    expect(shadow.needsUpdate).toBe(true)
    shadow.needsUpdate = false
    lighting.set({ sunElevation: 20 })
    expect(shadow.needsUpdate).toBe(true)
    shadow.needsUpdate = false
    // the model moved: the camera is refitted
    lighting.fitTo(new THREE.Box3(new THREE.Vector3(0, 0, 0), new THREE.Vector3(1, 1, 1)), 3)
    expect(shadow.needsUpdate).toBe(true)
  })

  it('keeps the environment chosen last when an earlier one finishes loading after it', async () => {
    const scene = new THREE.Scene()
    const lighting = new Lighting(scene)
    const made: THREE.DataTexture[] = []
    const pending = new Map<string, (t: THREE.DataTexture) => void>()
    // each file's bytes are its name; its decode finishes when the test says so
    vi.stubGlobal('fetch', async (url: string) => new Response(url))
    vi.mocked(decodeEnvironment).mockImplementation(
      (bytes: ArrayBuffer) =>
        new Promise((resolve) => {
          pending.set(new TextDecoder().decode(bytes), resolve)
        }),
    )
    // a decode starts once its file is fetched
    const finish = async (name: string, t: THREE.DataTexture) => {
      await vi.waitFor(() => expect(pending.has(name)).toBe(true))
      pending.get(name)!(t)
      pending.delete(name)
    }
    try {
      const slow = lighting.loadEnvironment('slow.hdr', 'slow.hdr')
      const fast = lighting.loadEnvironment('fast.hdr', 'fast.hdr')
      const tex = (name: string) => {
        const t = new THREE.DataTexture(new Float32Array(4), 1, 1, THREE.RGBAFormat, THREE.FloatType)
        t.name = name
        made.push(t)
        return t
      }
      await finish('fast.hdr', tex('fast'))
      expect(await fast).toBe(true)
      const late = tex('slow')
      const disposed = vi.fn()
      late.addEventListener('dispose', disposed)
      await finish('slow.hdr', late)
      expect(await slow).toBe(false)
      expect(lighting.state.envName).toBe('fast.hdr')
      expect((scene.environment as THREE.Texture).name).toBe('fast.hdr')
      expect(disposed).toHaveBeenCalled()
      // the built-in studio chosen while a load is pending wins too
      const again = lighting.loadEnvironment('slow.hdr', 'slow.hdr')
      lighting.useBuiltin()
      await finish('slow.hdr', tex('slow again'))
      expect(await again).toBe(false)
      expect(lighting.state.envName).toBe('Studio (built-in)')
    } finally {
      vi.unstubAllGlobals()
    }
  })
})
