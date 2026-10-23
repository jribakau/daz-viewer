// The texture streamer: the textures it hands the path tracer's atlas are disposed once replaced,
// a texture whose fetch failed isn't fetched again every tick, and screen coverage comes out the
// same through the fast array path as through three's accessors.

import { afterEach, describe, expect, it, vi } from 'vitest'
import * as THREE from 'three/webgpu'
import { TextureStreamer, atlasTexture, releaseAtlasTextures, streamedTextures, trackTexture } from '../../src/lib/viewer/TextureStreamer'

/** A BC7 chain for a `full`-px square texture, from level `from` down. */
function chain(full: number, from: number) {
  const out: { data: Uint8Array; width: number; height: number }[] = []
  for (let s = full >> from; s >= 1; s >>= 1) out.push({ data: new Uint8Array(Math.ceil(s / 4) * Math.ceil(s / 4) * 16), width: s, height: s })
  return out
}

function streamed(name: string, full: number, residentLevel: number) {
  const mips = chain(full, residentLevel)
  const t = new THREE.CompressedTexture(mips as never, mips[0].width, mips[0].height, THREE.RGBA_BPTC_Format)
  t.name = name
  trackTexture(t, (max) => `http://cache.test/${name}?max=${max}`, { width: full, height: full }, 4096)
  return t
}

function setup() {
  const buffer = new THREE.Vector2(1000, 800)
  const renderer = { getDrawingBufferSize: (v: THREE.Vector2) => v.copy(buffer) } as unknown as THREE.WebGPURenderer
  const camera = new THREE.PerspectiveCamera(50, 1.25, 0.01, 100)
  const root = new THREE.Group()
  const streamer = new TextureStreamer(renderer, camera, root, () => {})
  /** Looks at the origin from `dist` along +z. */
  const at = (dist: number) => {
    camera.position.set(0, 0, dist)
    camera.lookAt(0, 0, 0)
    camera.updateMatrixWorld()
    root.updateMatrixWorld(true)
  }
  return { streamer, camera, root, at, buffer }
}

afterEach(() => {
  releaseAtlasTextures()
  vi.unstubAllGlobals()
})

describe('TextureStreamer', () => {
  it('disposes the atlas copies it stops handing out', () => {
    const { streamer, root, at } = setup()
    const tex = streamed('skin', 2048, 0)
    root.add(new THREE.Mesh(new THREE.PlaneGeometry(1, 1), new THREE.MeshStandardMaterial({ map: tex })))
    const measure = () => (streamer as unknown as { measure(): void }).measure()
    // far: the 512 px floor, two levels below what is loaded
    at(10)
    measure()
    const far = atlasTexture(tex)
    expect(far).not.toBe(tex)
    expect((far.mipmaps![0] as { width: number }).width).toBe(512)
    // the same level again: the same copy
    expect(atlasTexture(tex)).toBe(far)
    const farGone = vi.fn()
    far.addEventListener('dispose', farGone)
    // nearer (the plane's bounding sphere has a radius of 0.7): another level, so another copy, and the first one goes
    at(2)
    measure()
    const mid = atlasTexture(tex)
    expect(mid).not.toBe(far)
    expect((mid.mipmaps![0] as { width: number }).width).toBe(1024)
    expect(farGone).toHaveBeenCalled()
    // close up the atlas takes the texture itself, and the copy goes
    const midGone = vi.fn()
    mid.addEventListener('dispose', midGone)
    at(0.3)
    measure()
    expect(atlasTexture(tex)).toBe(tex)
    expect(midGone).toHaveBeenCalled()
    // and when the path tracer is gone, whatever it was given goes too
    at(10)
    measure()
    const last = atlasTexture(tex)
    const lastGone = vi.fn()
    last.addEventListener('dispose', lastGone)
    releaseAtlasTextures()
    expect(lastGone).toHaveBeenCalled()
    tex.dispose()
  })

  it('waits before fetching again a texture whose fetch failed', async () => {
    const fetch = vi.fn(async () => new Response('gone', { status: 500 }))
    vi.stubGlobal('fetch', fetch)
    vi.spyOn(console, 'warn').mockImplementation(() => {})
    const { streamer, root, at } = setup()
    // loaded at 512, wanted at full size close up
    const tex = streamed('lips', 2048, 2)
    root.add(new THREE.Mesh(new THREE.PlaneGeometry(1, 1), new THREE.MeshStandardMaterial({ map: tex })))
    at(0.3)
    const settle = () => new Promise((r) => setTimeout(r, 0))
    streamer.tick(1000)
    await settle()
    expect(fetch).toHaveBeenCalledTimes(1)
    for (let t = 1250; t < 31000; t += 250) {
      streamer.tick(t)
      await settle()
    }
    expect(fetch).toHaveBeenCalledTimes(1)
    streamer.tick(31250)
    await settle()
    expect(fetch).toHaveBeenCalledTimes(2)
    tex.dispose()
  })

  it('raises a quick-started texture for the view, then reports it has nothing left to fetch', async () => {
    // the cache server: the chain from the first level no larger than `max`
    const fetch = vi.fn(async (url: string) => {
      const max = Number(new URL(url).searchParams.get('max'))
      const levels = chain(2048, Math.max(0, Math.log2(2048 / max)))
      const head = 80 + levels.length * 24
      const buf = new Uint8Array(head + levels.reduce((n, l) => n + l.data.length, 0))
      const dv = new DataView(buf.buffer)
      buf.set([0xab, 0x4b, 0x54, 0x58, 0x20, 0x32, 0x30, 0xbb, 0x0d, 0x0a, 0x1a, 0x0a])
      dv.setUint32(12, 145, true)
      dv.setUint32(20, levels[0].width, true)
      dv.setUint32(24, levels[0].height, true)
      dv.setUint32(40, levels.length, true)
      let at = head
      levels.forEach((l, i) => {
        dv.setBigUint64(80 + i * 24, BigInt(at), true)
        dv.setBigUint64(88 + i * 24, BigInt(l.data.length), true)
        at += l.data.length
      })
      return new Response(buf)
    })
    vi.stubGlobal('fetch', fetch)
    const { streamer, root, at } = setup()
    // loaded at the quick 1K, wanted at full size close up
    const tex = streamed('face', 2048, 1)
    root.add(new THREE.Mesh(new THREE.PlaneGeometry(1, 1), new THREE.MeshStandardMaterial({ map: tex })))
    at(0.3)
    const settle = () => new Promise((r) => setTimeout(r, 0))
    streamer.tick(1000)
    expect(streamer.ready(1000)).toBe(false)
    await settle()
    await settle()
    expect((tex.image as { width: number }).width).toBe(2048)
    // a finished fetch plans again on the next frame, not the next tick. The camera has not
    // moved, so the walk is skipped, but the plan still runs and ready() becomes true.
    const walk = vi.spyOn(root, 'traverseVisible')
    const plan = vi.spyOn(streamer as unknown as { plan(now: number): void }, 'plan')
    streamer.tick(1016)
    expect(plan).toHaveBeenCalledTimes(1)
    expect(walk).not.toHaveBeenCalled()
    expect(fetch).toHaveBeenCalledTimes(1)
    expect(streamer.ready(1000)).toBe(true)
    // not before a plan made after the asking time
    expect(streamer.ready(2000)).toBe(false)
    tex.dispose()
  })

  it('is ready with nothing streamed', () => {
    const { streamer } = setup()
    streamer.tick(500)
    expect(streamer.ready(500)).toBe(true)
  })

  it('measures coverage the same through arrays and through accessors', () => {
    const { streamer, root, at } = setup()
    const make = (interleaved: boolean, name: string) => {
      const g = new THREE.SphereGeometry(0.4, 40, 20).toNonIndexed()
      g.clearGroups()
      const n = g.attributes.position.count
      g.addGroup(0, Math.floor(n / 6) * 3, 0)
      g.addGroup(Math.floor(n / 6) * 3, n - Math.floor(n / 6) * 3, 1)
      if (interleaved) {
        // the same data, interleaved: read through three's accessors
        const p = g.attributes.position.array as Float32Array, u = g.attributes.uv.array as Float32Array
        const buf = new THREE.InterleavedBuffer(new Float32Array(n * 5), 5)
        for (let i = 0; i < n; i++) buf.array.set([p[i * 3], p[i * 3 + 1], p[i * 3 + 2], u[i * 2], u[i * 2 + 1]], i * 5)
        g.setAttribute('position', new THREE.InterleavedBufferAttribute(buf, 3, 0))
        g.setAttribute('uv', new THREE.InterleavedBufferAttribute(buf, 2, 3))
      }
      const a = streamed(`${name}-a`, 4096, 0), b = streamed(`${name}-b`, 4096, 0)
      a.repeat.set(3, 3)
      const mesh = new THREE.Mesh(g, [new THREE.MeshStandardMaterial({ map: a }), new THREE.MeshStandardMaterial({ map: b })])
      root.add(mesh)
      return mesh
    }
    make(false, 'fast')
    make(true, 'slow')
    for (const dist of [0.8, 2, 6]) {
      at(dist)
      ;(streamer as unknown as { measure(): void }).measure()
      const want = new Map(streamedTextures().map((t) => [t.name, t.want]))
      for (const k of ['a', 'b']) expect(want.get(`fast-${k}`), `${k} at ${dist}`).toBe(want.get(`slow-${k}`))
    }
  })

  /** A full-detail texture, measured once: further ticks have nothing new to walk for. */
  function settled() {
    const ctx = setup()
    const tex = streamed('skin', 2048, 0)
    ctx.root.add(new THREE.Mesh(new THREE.PlaneGeometry(1, 1), new THREE.MeshStandardMaterial({ map: tex })))
    ctx.at(2)
    const walk = vi.spyOn(ctx.root, 'traverseVisible')
    ctx.streamer.tick(1000)
    expect(walk).toHaveBeenCalledTimes(1)
    walk.mockClear()
    return { ...ctx, tex, walk }
  }

  it('does not walk a settled view again while nothing it measures has changed', () => {
    const { streamer, walk, tex } = settled()
    const plan = vi.spyOn(streamer as unknown as { plan(now: number): void }, 'plan')
    streamer.tick(1250)
    expect(walk).not.toHaveBeenCalled()
    expect(plan).toHaveBeenCalledTimes(1)
    tex.dispose()
  })

  it('walks when the camera, the projection, the buffer, a tracked texture or the scene changes', () => {
    const { streamer, camera, buffer, walk, tex } = settled()
    const again = (now: number, why: string) => {
      walk.mockClear()
      streamer.tick(now)
      expect(walk, why).toHaveBeenCalled()
    }
    camera.position.x += 1
    again(1250, 'camera')
    camera.fov = 20
    camera.updateProjectionMatrix()
    again(1500, 'projection')
    buffer.set(4000, 3200)
    again(1750, 'buffer')
    const extra = streamed('cloth', 2048, 0)
    again(2000, 'tracked texture')
    streamer.noteSceneChange()
    again(2250, 'scene')
    tex.dispose()
    extra.dispose()
  })

  it('plans while a fetch is in flight without walking again', () => {
    const fetch = vi.fn(() => new Promise(() => {}))
    vi.stubGlobal('fetch', fetch)
    const { streamer, root, at } = setup()
    const tex = streamed('face', 2048, 1)
    root.add(new THREE.Mesh(new THREE.PlaneGeometry(1, 1), new THREE.MeshStandardMaterial({ map: tex })))
    at(0.3)
    streamer.tick(1000)
    expect(fetch).toHaveBeenCalledTimes(1)
    const walk = vi.spyOn(root, 'traverseVisible')
    const plan = vi.spyOn(streamer as unknown as { plan(now: number): void }, 'plan')
    streamer.tick(1250)
    expect(plan).toHaveBeenCalledTimes(1)
    expect(walk).not.toHaveBeenCalled()
    expect(streamer.ready(1000)).toBe(false)
    tex.dispose()
  })

  it('measures a larger drawing buffer before it will say the textures are ready', () => {
    vi.stubGlobal('fetch', vi.fn(() => new Promise(() => {})))
    const { streamer, root, at, buffer } = setup()
    // 1024 resident, and at this distance a 800px buffer only wants that much
    const tex = streamed('face', 2048, 1)
    root.add(new THREE.Mesh(new THREE.PlaneGeometry(1, 1), new THREE.MeshStandardMaterial({ map: tex })))
    at(2)
    streamer.tick(1000)
    expect(streamedTextures().find((t) => t.name === 'face')?.want).toBe(1024)
    expect(streamer.ready(1000)).toBe(true)
    buffer.set(4000, 3200)
    const walk = vi.spyOn(root, 'traverseVisible')
    streamer.tick(1250)
    expect(walk).toHaveBeenCalled()
    expect(streamedTextures().find((t) => t.name === 'face')?.want).toBe(2048)
    // a plan that skipped the walk would still be carrying the 1024 target and report ready
    expect(streamer.ready(1000)).toBe(false)
    tex.dispose()
  })
})
