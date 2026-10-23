// Environment and key light. Everything here works in both render modes: the environment is
// always an equirectangular texture (the path tracer can't read PMREM atlases) and the sun is a
// plain DirectionalLight, which the tracer samples with MIS.

import * as THREE from 'three/webgpu'
import { decodeEnvironment } from '../workers/decode'
import { smoothShadowFilter } from './shadowFilter'

export type BackgroundMode = 'environment' | 'blurred' | 'color'
/** Where the environment comes from. This viewer has the studio and HDRIs; the native renderer also has a physical sky, a plain colour and none. */
export type EnvSource = 'studio' | 'hdr' | 'sky' | 'plain' | 'none'

export interface LightingState {
  envSource: EnvSource
  envName: string
  /** The native renderer's plain-colour environment. */
  plainColor: string
  envIntensity: number
  envRotation: number // degrees
  background: BackgroundMode
  backgroundColor: string
  backgroundBlur: number
  sunEnabled: boolean
  sunIntensity: number
  sunAzimuth: number // degrees
  sunElevation: number // degrees
  sunColor: string
  sunShadowSoftness: number
}

/** The settings that move the sun or its shadow; the rest are the environment and background. */
export const SUN_KEYS: readonly (keyof LightingState)[] = ['sunEnabled', 'sunIntensity', 'sunAzimuth', 'sunElevation', 'sunColor', 'sunShadowSoftness']

export const defaultLighting: LightingState = {
  envSource: 'studio',
  envName: 'Studio (built-in)',
  plainColor: '#808080',
  envIntensity: 1,
  envRotation: 0,
  background: 'blurred',
  backgroundColor: '#2a2d33',
  backgroundBlur: 0.35,
  sunEnabled: true,
  sunIntensity: 2.2,
  sunAzimuth: 35,
  sunElevation: 50,
  sunColor: '#fff4e6',
  sunShadowSoftness: 3,
}

/**
 * A soft photo-studio sky: bright overhead softbox, warm key panel, cool rim, dark floor.
 * Float equirect so reflections and the path tracer get real HDR values.
 */
export function createStudioEnvironment(width = 512, height = 256): THREE.DataTexture {
  const data = new Float32Array(width * height * 4)
  const panel = (dirX: number, dirY: number, dirZ: number, x: number, y: number, z: number, size: number) => {
    const d = dirX * x + dirY * y + dirZ * z
    return Math.max(0, (d - (1 - size)) / size) ** 2
  }
  for (let j = 0; j < height; j++) {
    const v = (j + 0.5) / height
    const theta = v * Math.PI // 0 = up
    const y = Math.cos(theta)
    const r = Math.sin(theta)
    for (let i = 0; i < width; i++) {
      const u = (i + 0.5) / width
      const phi = u * Math.PI * 2
      const x = r * Math.cos(phi)
      const z = r * Math.sin(phi)

      // base gradient: grey walls, darker floor, lighter ceiling
      const t = y * 0.5 + 0.5
      let cr = 0.08 + 0.32 * t ** 1.5
      let cg = 0.085 + 0.33 * t ** 1.5
      let cb = 0.095 + 0.35 * t ** 1.5
      if (y < 0) {
        const f = Math.min(1, -y * 4)
        cr = cr * (1 - f) + 0.05 * f
        cg = cg * (1 - f) + 0.05 * f
        cb = cb * (1 - f) + 0.055 * f
      }
      // overhead softbox
      const top = panel(0, 1, 0, x, y, z, 0.12) * 6
      // warm key panel front-right, cool rim back-left
      const key = panel(0.6, 0.35, 0.72, x, y, z, 0.08) * 9
      const rim = panel(-0.7, 0.25, -0.67, x, y, z, 0.06) * 5
      const idx = (j * width + i) * 4
      data[idx] = cr + top + key * 1.0 + rim * 0.75
      data[idx + 1] = cg + top + key * 0.93 + rim * 0.85
      data[idx + 2] = cb + top + key * 0.82 + rim * 1.0
      data[idx + 3] = 1
    }
  }
  const tex = new THREE.DataTexture(data, width, height, THREE.RGBAFormat, THREE.FloatType)
  tex.mapping = THREE.EquirectangularReflectionMapping
  tex.colorSpace = THREE.LinearSRGBColorSpace
  tex.magFilter = THREE.LinearFilter
  tex.minFilter = THREE.LinearFilter
  tex.generateMipmaps = false
  tex.flipY = true
  tex.needsUpdate = true
  tex.name = 'studio'
  return tex
}

export class Lighting {
  readonly sun: THREE.DirectionalLight
  private envTexture: THREE.Texture
  private builtin: THREE.Texture
  state: LightingState = { ...defaultLighting }
  /** Radius of the current model's bounding sphere; drives shadow camera and sun distance. */
  private radius = 1
  private center = new THREE.Vector3()
  /** How far from the centre shadows can land: the floor's radius. */
  private reach = 1
  /** The shadow camera the map was last drawn for; the map is redrawn only when it moves. */
  private shadowKey = ''
  /** Bumped by every environment change, so a load that finishes late doesn't replace a newer choice. */
  private envRequest = 0

  constructor(private scene: THREE.Scene) {
    this.builtin = createStudioEnvironment()
    this.envTexture = this.builtin

    this.sun = new THREE.DirectionalLight(0xffffff, 2)
    this.sun.name = 'Sun'
    this.sun.castShadow = true
    this.sun.shadow.mapSize.set(4096, 4096)
    this.sun.shadow.bias = -0.0002
    this.sun.shadow.normalBias = 0.02
    // smooth through hair, where three's PCF speckles (shadowFilter.ts)
    if (!location.search.includes('pcf')) (this.sun.shadow as THREE.LightShadow & { filterNode?: unknown }).filterNode = smoothShadowFilter
    // the shadow map depends on the scene and the sun, not the camera: the viewer flags it for a
    // redraw when the scene changes (Viewer.requestRender), so orbiting doesn't redraw it
    this.sun.shadow.autoUpdate = false
    scene.add(this.sun)
    scene.add(this.sun.target)
    this.apply()
  }

  /**
   * Loads an HDR or EXR environment, decoded in a worker (an 8K one takes seconds). Resolves false
   * when another choice was made while it loaded.
   */
  async loadEnvironment(url: string, name: string): Promise<boolean> {
    const request = ++this.envRequest
    const res = await fetch(url)
    if (!res.ok) throw new Error(`HTTP ${res.status}`)
    const tex = await decodeEnvironment(await res.arrayBuffer(), name.toLowerCase().endsWith('.exr') ? 'exr' : 'hdr')
    if (request !== this.envRequest) {
      tex.dispose()
      return false
    }
    tex.mapping = THREE.EquirectangularReflectionMapping
    tex.name = name
    if (this.envTexture !== this.builtin) this.envTexture.dispose()
    this.envTexture = tex
    this.state.envName = name
    this.apply()
    return true
  }

  useBuiltin() {
    this.envRequest++
    if (this.envTexture !== this.builtin) this.envTexture.dispose()
    this.envTexture = this.builtin
    this.state.envName = defaultLighting.envName
    this.apply()
  }

  /** Fits the sun and its shadow to `box`; `reach` is how far from its centre shadows can land (the floor). */
  fitTo(box: THREE.Box3, reach = 0) {
    const sphere = box.getBoundingSphere(new THREE.Sphere())
    this.radius = Math.max(sphere.radius, 0.01)
    this.reach = Math.max(reach, this.radius)
    this.center.copy(sphere.center)
    this.apply()
  }

  set(patch: Partial<LightingState>) {
    Object.assign(this.state, patch)
    this.apply()
  }

  apply() {
    const s = this.state
    const scene = this.scene
    scene.environment = this.envTexture
    scene.environmentIntensity = s.envIntensity
    const rot = THREE.MathUtils.degToRad(s.envRotation)
    scene.environmentRotation.set(0, rot, 0)
    scene.backgroundRotation.set(0, rot, 0)

    if (s.background === 'color') {
      scene.background = new THREE.Color(s.backgroundColor)
      scene.backgroundBlurriness = 0
    } else {
      scene.background = this.envTexture
      scene.backgroundBlurriness = s.background === 'blurred' ? s.backgroundBlur : 0
      scene.backgroundIntensity = s.envIntensity
    }

    const sun = this.sun
    sun.visible = s.sunEnabled
    sun.intensity = s.sunIntensity
    sun.color.set(s.sunColor)
    const az = THREE.MathUtils.degToRad(s.sunAzimuth)
    const el = THREE.MathUtils.degToRad(s.sunElevation)
    const dist = this.radius * 4
    sun.position
      .set(Math.cos(el) * Math.sin(az), Math.sin(el), Math.cos(el) * Math.cos(az))
      .multiplyScalar(dist)
      .add(this.center)
    sun.target.position.copy(this.center)
    sun.target.updateMatrixWorld()

    // The shadow camera: wide enough for the model, deep enough for the floor. A receiver past the
    // far plane reads as lit, and with a low sun the floor's far side lies well behind the model:
    // a point on the floor is at most reach x cos(elevation) + radius x |sin(elevation)| beyond the centre.
    const cam = sun.shadow.camera
    const r = this.radius * 1.3
    cam.left = -r
    cam.right = r
    cam.top = r
    cam.bottom = -r
    cam.near = Math.max(0.01, dist - r * 2)
    cam.far = dist + Math.max(r * 2, (this.reach * Math.cos(el) + this.radius * Math.abs(Math.sin(el))) * 1.05)
    cam.updateProjectionMatrix()
    // softness is applied when the map is read, so only a moved camera needs the map redrawn
    sun.shadow.radius = s.sunShadowSoftness
    const key = [sun.position.x, sun.position.y, sun.position.z, cam.left, cam.near, cam.far].join()
    if (key !== this.shadowKey) {
      this.shadowKey = key
      sun.shadow.needsUpdate = true
    }
  }

  dispose() {
    this.builtin.dispose()
    if (this.envTexture !== this.builtin) this.envTexture.dispose()
    this.sun.dispose()
  }
}
