// Normal maps from the texture cache go to the RTX renderer as the viewer cooked them, with
// FV_texture_flip_green on the reference, instead of a green-inverted second cook (`ch=ng`).
// A normal map with a bump map blended on still needs the cook, which inverts green itself.

import { afterEach, beforeAll, describe, expect, it, vi } from 'vitest'
import * as THREE from 'three/webgpu'
import { exportScene } from '../../src/lib/rtx/export'
import { setSurface } from '../../src/lib/materials/surface'
import { parseDsonSurface, type TextureGetter } from '../../src/lib/materials/parse/dson'
import { isStreamed, trackTexture } from '../../src/lib/viewer/TextureStreamer'
import type { Viewer } from '../../src/lib/viewer/Viewer'
import { channels, stubTextures } from '../materials/describe'

beforeAll(() => {
  // GLTFExporter assembles the GLB with FileReader, which Node doesn't have
  const g = globalThis as { FileReader?: unknown }
  g.FileReader ??= class {
    result: ArrayBuffer | null = null
    onloadend: (() => void) | null = null
    readAsArrayBuffer(blob: Blob) {
      void blob.arrayBuffer().then((b) => {
        this.result = b
        this.onloadend?.()
      })
    }
  }
})

afterEach(() => vi.unstubAllGlobals())

function glbJson(glb: ArrayBuffer) {
  const dv = new DataView(glb)
  return JSON.parse(new TextDecoder().decode(new Uint8Array(glb, 20, dv.getUint32(12, true))))
}

/** A texture the streamer knows, served from `http://cache.test/`. */
function streamed(t: THREE.Texture, name: string) {
  t.name = name
  // the resident size the streamer reads; the pixels themselves are never touched here
  t.image = { width: 1024, height: 1024 }
  // <server>/<token>/<root id>/<path>, which cookPath reads back for a bump map's query
  trackTexture(t, (max) => `http://cache.test/token/root/${name}?srgb=0&flip=1&nm=1&max=${max}`, { width: 1024, height: 1024 }, 4096)
  return t
}

/** The parser's texture getter, each texture handed to the streamer the first time it is asked for. */
function streamedTextures(): TextureGetter {
  const textures = stubTextures()
  return (path, srgb, opts) => {
    const t = textures(path, srgb, opts)
    if (t && !isStreamed(t)) streamed(t, path.split('/').pop()!)
    return t
  }
}

/** The texture server: every request answers with a path named after its query. */
function stubCache() {
  const urls: string[] = []
  vi.stubGlobal('fetch', async (url: string) => {
    urls.push(url)
    const u = new URL(url)
    return new Response(`C:/cache/${u.pathname.split('/').pop()}${u.searchParams.get('ch') ? `-${u.searchParams.get('ch')}` : ''}.ktx2`)
  })
  return urls
}

function viewerWith(...meshes: THREE.Mesh[]): Viewer {
  const root = new THREE.Group()
  root.add(...meshes)
  root.updateMatrixWorld(true)
  return {
    model: { root, animations: [] },
    scene: new THREE.Scene(),
    lighting: { sun: new THREE.DirectionalLight(), state: { sunShadowSoftness: 1 } },
    sceneLightsOnly: false,
  } as unknown as Viewer
}

type Info = { index: number; extensions?: Record<string, unknown> }

describe('RTX export normal maps', () => {
  it('references the viewer’s cooked normal map and marks it to flip green', async () => {
    const urls = stubCache()
    const surface = parseDsonSurface('Torso', channels([['Normal Map', 1, '/T/TorsoNM.jpg']]), streamedTextures())
    const skin = new THREE.MeshStandardMaterial({ name: 'Torso' })
    setSurface(skin, surface)
    // a material from another format, its normal map converted by GLTFExporter itself
    const plain = new THREE.MeshStandardMaterial({ name: 'Prop', normalMap: streamed(new THREE.Texture(), 'PropNM.png') })

    const r = await exportScene(viewerWith(new THREE.Mesh(new THREE.BoxGeometry(), skin), new THREE.Mesh(new THREE.BoxGeometry(), plain)))
    const json = glbJson(r.glb)

    // no cook beyond what the viewer asked for
    expect(urls.length).toBeGreaterThan(0)
    for (const url of urls) expect(url).not.toContain('ch=')
    expect(json.extensionsUsed).toContain('FV_texture_flip_green')
    for (const name of ['Torso', 'Prop']) {
      const m = json.materials.find((x: { name: string }) => x.name === name)
      const normal = m.normalTexture as Info
      expect(normal.extensions?.FV_texture_flip_green, name).toEqual({})
      const image = json.images[json.textures[normal.index].extensions.KHR_texture_basisu.source]
      expect(image.uri).toMatch(/NM\.(jpg|png)\.ktx2$/)
    }
  })

  it('still cooks a normal map with a bump map blended on, unmarked', async () => {
    const urls = stubCache()
    const surface = parseDsonSurface(
      'Face',
      channels([
        ['Bump Enable', true],
        ['Normal Map', 1, '/T/FaceNM.jpg'],
        ['Bump Strength', 1, '/T/FaceB.jpg'],
      ]),
      streamedTextures(),
    )
    const skin = new THREE.MeshStandardMaterial({ name: 'Face' })
    setSurface(skin, surface)

    const json = glbJson((await exportScene(viewerWith(new THREE.Mesh(new THREE.BoxGeometry(), skin)))).glb)
    const normal = json.materials[0].normalTexture as Info
    expect(normal.extensions?.FV_texture_flip_green).toBeUndefined()
    expect(urls.some((u) => u.includes('ch=ng') && u.includes('bump='))).toBe(true)
  })
})
