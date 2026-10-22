// A material preset makes new materials. When they use the images the old ones did and nothing
// baked into those images changed, the renderer takes the new numbers under the old id instead of
// loading the whole scene again.

import { beforeAll, describe, expect, it } from 'vitest'
import * as THREE from 'three/webgpu'
import { RtxSync } from '../../src/lib/rtx/sync'
import { edits } from '../../src/lib/state/edits'
import { buildMaterial, type Channel } from '../../src/lib/loaders/dson/materials'
import { channels, stubTextures } from '../materials/describe'
import { CASES } from '../materials/surfaces'
import type { RtxIdentity } from '../../src/lib/rtx/export'
import type { Viewer } from '../../src/lib/viewer/Viewer'

beforeAll(() => {
  ;(globalThis as { requestAnimationFrame?: unknown }).requestAnimationFrame ??= (f: () => void) => setTimeout(f, 0)
})

const tex = stubTextures()
const settle = () => new Promise((r) => setTimeout(r, 30))
const base = (name: string) => CASES.find((c) => c.name === name)!.ch

/** The case's channels with some values replaced (a preset's numbers), or an image changed. */
function changed(ch: Map<string, Channel>, edits: Record<string, unknown>, image?: Record<string, string>) {
  const out = new Map(ch)
  const norm = (id: string) => id.toLowerCase().replace(/[^a-z0-9]/g, '')
  for (const [id, value] of Object.entries(edits)) out.set(norm(id), { ...(out.get(norm(id)) ?? { image: null }), value } as Channel)
  for (const [id, file] of Object.entries(image ?? {})) out.set(norm(id), { ...(out.get(norm(id)) ?? { value: 1 }), image: file } as Channel)
  return out
}

function setup() {
  const sent: Record<string, unknown>[] = []
  const asked: string[] = []
  const sync = new RtxSync(
    async (tool, args) => {
      if (tool === 'vk_gltf_scene_info') return JSON.stringify({ nodes: [] })
      const ops = args.ops as Record<string, unknown>[]
      sent.push(...ops)
      return JSON.stringify({ results: ops.map(() => ({ ok: true })) })
    },
    (reason) => asked.push(reason),
  )
  const identity: RtxIdentity = { nodes: new Set(), materials: new Set(), geometries: new Set(), vertices: new Map(), sunId: null, floorId: null, floorMaterialId: null }
  const viewer = { model: { root: new THREE.Group() }, animator: { hasClips: false, state: { current: -1 } } } as unknown as Viewer
  return { sync, sent, asked, identity, viewer }
}

const swap = (from: THREE.Material, to: THREE.Material, sameImages = true) => edits.emit({ type: 'swapped', pairs: [{ from, to, sameImages }] })
const setMaterials = (sent: Record<string, unknown>[]) => sent.filter((o) => o.op === 'set_material')

describe('a material preset on the RTX copy', () => {
  it('sends numbers that change only numbers, under the old material id, without a re-export', async () => {
    const t = setup()
    const from = buildMaterial('Shirt', base('Shirt'), tex)
    const to = buildMaterial('Shirt', changed(base('Shirt'), { 'Glossy Roughness': 0.15, 'Base Color': [0.2, 0.4, 0.9] }), tex)
    t.identity.materials.add(from.uuid)
    await t.sync.attach(t.viewer, t.identity, [])
    swap(from, to)
    await settle()
    const ops = setMaterials(t.sent)
    expect(ops).toHaveLength(1)
    expect(ops[0].id).toBe(from.uuid)
    const pbr = (ops[0].material as { pbrMetallicRoughness: { baseColorFactor: number[]; roughnessFactor: number } }).pbrMetallicRoughness
    expect(pbr.roughnessFactor).toBeCloseTo(0.15, 1)
    expect(pbr.baseColorFactor[2]).toBeGreaterThan(pbr.baseColorFactor[0]) // the new, bluer colour
    expect(t.asked).toEqual([])
    t.sync.detach()
  })

  it('sends later edits of the new material under the old id', async () => {
    const t = setup()
    const from = buildMaterial('Shirt', base('Shirt'), tex)
    const to = buildMaterial('Shirt', changed(base('Shirt'), { 'Glossy Roughness': 0.15 }), tex)
    t.identity.materials.add(from.uuid)
    await t.sync.attach(t.viewer, t.identity, [])
    swap(from, to)
    await settle()
    t.sent.length = 0
    edits.emit({ type: 'material', materials: [to] })
    await settle()
    expect(setMaterials(t.sent).map((o) => o.id)).toEqual([from.uuid])
    expect(t.asked).toEqual([])
    t.sync.detach()
  })

  it('asks for a re-export when an image changed', async () => {
    const t = setup()
    const from = buildMaterial('Shirt', base('Shirt'), tex)
    const to = buildMaterial('Shirt', changed(base('Shirt'), {}, { 'Base Color': '/T/OtherShirtD.jpg' }), tex)
    t.identity.materials.add(from.uuid)
    await t.sync.attach(t.viewer, t.identity, [])
    swap(from, to, false)
    await settle()
    expect(t.asked).toHaveLength(1)
    expect(setMaterials(t.sent)).toHaveLength(0)
    t.sync.detach()
  })

  it('asks for a re-export when a number baked into an image changed (bump strength)', async () => {
    const t = setup()
    const from = buildMaterial('Face', base('Face'), tex)
    const to = buildMaterial('Face', changed(base('Face'), { 'Bump Strength': 0.3 }), tex)
    t.identity.materials.add(from.uuid)
    await t.sync.attach(t.viewer, t.identity, [])
    swap(from, to)
    await settle()
    expect(t.asked).toHaveLength(1)
    expect(setMaterials(t.sent)).toHaveLength(0)
    t.sync.detach()
  })

  it('asks for a re-export when the colour is part of a cutout image (hair)', async () => {
    const t = setup()
    const from = buildMaterial('Hair', base('Hair'), tex)
    const to = buildMaterial('Hair', changed(base('Hair'), { 'Base Color': [0.9, 0.1, 0.1] }), tex)
    t.identity.materials.add(from.uuid)
    await t.sync.attach(t.viewer, t.identity, [])
    swap(from, to)
    await settle()
    expect(t.asked).toHaveLength(1)
    t.sync.detach()
  })

  it('asks for a re-export for a material the renderer does not have', async () => {
    const t = setup()
    const from = buildMaterial('Shirt', base('Shirt'), tex)
    const to = buildMaterial('Shirt', changed(base('Shirt'), { 'Glossy Roughness': 0.15 }), tex)
    await t.sync.attach(t.viewer, t.identity, [])
    swap(from, to)
    await settle()
    expect(t.asked).toHaveLength(1)
    t.sync.detach()
  })

  it('takes all or none of a preset that touched several materials', async () => {
    const t = setup()
    const a = buildMaterial('Shirt', base('Shirt'), tex)
    const a2 = buildMaterial('Shirt', changed(base('Shirt'), { 'Glossy Roughness': 0.15 }), tex)
    const b = buildMaterial('Face', base('Face'), tex)
    const b2 = buildMaterial('Face', changed(base('Face'), { 'Bump Strength': 0.3 }), tex)
    t.identity.materials.add(a.uuid)
    t.identity.materials.add(b.uuid)
    await t.sync.attach(t.viewer, t.identity, [])
    edits.emit({
      type: 'swapped',
      pairs: [
        { from: a, to: a2, sameImages: true },
        { from: b, to: b2, sameImages: true },
      ],
    })
    await settle()
    expect(t.asked).toHaveLength(1)
    expect(setMaterials(t.sent)).toHaveLength(0)
    t.sync.detach()
  })

  it('forgets the replacements when the scene is exported again', async () => {
    const t = setup()
    const from = buildMaterial('Shirt', base('Shirt'), tex)
    const to = buildMaterial('Shirt', changed(base('Shirt'), { 'Glossy Roughness': 0.15 }), tex)
    t.identity.materials.add(from.uuid)
    await t.sync.attach(t.viewer, t.identity, [])
    swap(from, to)
    await settle()
    // the export that follows names materials by their own uuids
    const fresh = { ...t.identity, materials: new Set([to.uuid]) }
    await t.sync.attach(t.viewer, fresh, [])
    t.sent.length = 0
    edits.emit({ type: 'material', materials: [to] })
    await settle()
    expect(setMaterials(t.sent).map((o) => o.id)).toEqual([to.uuid])
    t.sync.detach()
  })
})
