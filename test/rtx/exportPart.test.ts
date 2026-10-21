// The part export (worn items put on in RTX mode): only the given objects go, each a root that
// names its parent in extras.fvParent, which the renderer's vk_gltf_add_scene attaches it under.

import { beforeAll, describe, expect, it } from 'vitest'
import * as THREE from 'three/webgpu'
import { exportScene } from '../../src/lib/rtx/export'
import type { Viewer } from '../../src/lib/viewer/Viewer'

beforeAll(() => {
  // GLTFExporter assembles the GLB with FileReader, which Node doesn't have
  const g = globalThis as { FileReader?: unknown }
  g.FileReader ??= class {
    result: ArrayBuffer | string | null = null
    onloadend: (() => void) | null = null
    readAsArrayBuffer(blob: Blob) {
      void blob.arrayBuffer().then((b) => {
        this.result = b
        this.onloadend?.()
      })
    }
    readAsDataURL(blob: Blob) {
      void blob.arrayBuffer().then((b) => {
        this.result = `data:${blob.type};base64,${Buffer.from(b).toString('base64')}`
        this.onloadend?.()
      })
    }
  }
})

/** The JSON chunk of a GLB. */
function glbJson(glb: ArrayBuffer) {
  const dv = new DataView(glb)
  const len = dv.getUint32(12, true)
  return JSON.parse(new TextDecoder().decode(new Uint8Array(glb, 20, len)))
}

describe('RTX part export', () => {
  it('writes only the item, rooted at its parent, with its skeleton and ids', async () => {
    const root = new THREE.Group()
    const figure = new THREE.Group()
    figure.name = 'Figure'
    const body = new THREE.Mesh(new THREE.BoxGeometry(), new THREE.MeshStandardMaterial({ name: 'Skin' }))
    figure.add(body)
    root.add(figure)

    const item = new THREE.Group()
    item.name = 'Shirt'
    item.position.set(0, 1, 0)
    const bone = new THREE.Bone()
    bone.name = 'ShirtBone'
    const geometry = new THREE.BoxGeometry()
    const n = geometry.attributes.position.count
    geometry.setAttribute('skinIndex', new THREE.Uint16BufferAttribute(new Uint16Array(n * 4), 4))
    geometry.setAttribute('skinWeight', new THREE.Float32BufferAttribute(new Float32Array(n * 4).map((_, i) => (i % 4 ? 0 : 1)), 4))
    const mesh = new THREE.SkinnedMesh(geometry, new THREE.MeshStandardMaterial({ name: 'Cloth' }))
    item.add(bone, mesh)
    mesh.bind(new THREE.Skeleton([bone]))
    const hidden = new THREE.Mesh(new THREE.BoxGeometry(), new THREE.MeshStandardMaterial({ name: 'Lining' }))
    hidden.visible = false
    item.add(hidden)
    figure.add(item)
    root.updateMatrixWorld(true)

    const viewer = {
      model: { root, animations: [] },
      scene: new THREE.Scene(),
      lighting: { sun: new THREE.DirectionalLight(), state: { sunShadowSoftness: 1 } },
      sceneLightsOnly: false,
    } as unknown as Viewer
    const r = await exportScene(viewer, undefined, { objects: [item] })
    const json = glbJson(r.glb)

    // one root, the item, at its local transform under the figure
    const roots = json.scenes[json.scene ?? 0].nodes as number[]
    expect(roots.length).toBe(1)
    const top = json.nodes[roots[0]]
    expect(top.name).toBe('Shirt')
    expect(top.extras).toEqual({ fvId: item.uuid, fvParent: figure.uuid })
    expect(top.translation ?? top.matrix?.slice(12, 15)).toEqual([0, 1, 0])
    // nothing of the figure, the floor or the sun
    const names = json.nodes.map((nd: { name?: string }) => nd.name)
    expect(names).not.toContain('Figure')
    expect(names).not.toContain('Sun')
    expect(json.materials.map((m: { name: string }) => m.name).sort()).toEqual(['Cloth', 'Lining'])
    expect(json.skins).toHaveLength(1)
    // hidden parts go too, to be hidden after the merge
    expect(r.hiddenIds).toEqual([hidden.uuid])
    expect([...r.identity.nodes].sort()).toEqual([item.uuid, bone.uuid, mesh.uuid, hidden.uuid].sort())
    // the export leaves the scene as it was
    expect(item.parent).toBe(figure)
    expect(item.userData).toEqual({})
    expect(hidden.visible).toBe(false)
  })
})
