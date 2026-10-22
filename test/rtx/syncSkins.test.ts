// Joint centres moved (a height or proportion dial): the renderer gets the skins' new inverse bind
// matrices, as the export would write them, and no re-export is asked for.

import { beforeAll, describe, expect, it } from 'vitest'
import * as THREE from 'three/webgpu'
import { RtxSync } from '../../src/lib/rtx/sync'
import { edits } from '../../src/lib/state/edits'
import type { RtxIdentity } from '../../src/lib/rtx/export'
import type { Viewer } from '../../src/lib/viewer/Viewer'

beforeAll(() => {
  ;(globalThis as { requestAnimationFrame?: unknown }).requestAnimationFrame ??= (f: () => void) => setTimeout(f, 0)
})

const decode = (s: string) => {
  const bin = atob(s)
  const bytes = new Uint8Array(bin.length)
  for (let i = 0; i < bin.length; i++) bytes[i] = bin.charCodeAt(i)
  return new Float32Array(bytes.buffer)
}

function figure() {
  const bones = [0, 1, 2].map((i) => {
    const b = new THREE.Bone()
    b.position.set(0, i, 0)
    return b
  })
  bones[0].add(bones[1])
  bones[1].add(bones[2])
  const geometry = new THREE.BufferGeometry()
  geometry.setAttribute('position', new THREE.BufferAttribute(new Float32Array(9), 3))
  const mesh = new THREE.SkinnedMesh(geometry)
  mesh.add(bones[0])
  mesh.bind(new THREE.Skeleton(bones), new THREE.Matrix4().makeTranslation(0.5, 0, 2))
  const root = new THREE.Group().add(mesh)
  root.updateMatrixWorld(true)
  const identity: RtxIdentity = {
    nodes: new Set([mesh.uuid, ...bones.map((b) => b.uuid)]),
    materials: new Set(),
    geometries: new Set([geometry.uuid]),
    vertices: new Map(),
    sunId: null,
    floorId: null,
    floorMaterialId: null,
  }
  return { mesh, bones, identity, root }
}

function setup(renderer: (op: Record<string, unknown>) => { ok: boolean; error?: string }) {
  const f = figure()
  const sent: Record<string, unknown>[] = []
  const asked: string[] = []
  const sync = new RtxSync(
    async (tool, args) => {
      if (tool === 'vk_gltf_scene_info') return JSON.stringify({ nodes: [] })
      const ops = args.ops as Record<string, unknown>[]
      sent.push(...ops)
      return JSON.stringify({ results: ops.map(renderer) })
    },
    (reason) => asked.push(reason),
  )
  const viewer = { model: { root: f.root }, animator: { hasClips: false, state: { current: -1 } } } as unknown as Viewer
  return { ...f, sync, sent, asked, viewer }
}

const settle = () => new Promise((r) => setTimeout(r, 30))

describe('new inverse bind matrices to the renderer', () => {
  it('sends them as the export writes them, without asking for a re-export', async () => {
    const t = setup(() => ({ ok: true }))
    await t.sync.attach(t.viewer, t.identity, [])
    t.mesh.skeleton.boneInverses[1].makeTranslation(3, -2, 1)
    edits.emit({ type: 'skins', meshes: [t.mesh] })
    await settle()
    const op = t.sent.find((o) => o.op === 'set_skin')!
    expect(op.id).toBe(t.mesh.uuid)
    const want = new Float32Array(48)
    t.mesh.skeleton.boneInverses.forEach((inv, i) => inv.clone().multiply(t.mesh.bindMatrix).toArray(want, i * 16))
    expect(Array.from(decode(op.inverseBindMatrices as string))).toEqual(Array.from(want))
    expect(t.asked).toEqual([])
    t.sync.detach()
  })

  it('sends one op for a burst of edits, with the newest matrices', async () => {
    const t = setup(() => ({ ok: true }))
    await t.sync.attach(t.viewer, t.identity, [])
    for (let k = 1; k <= 5; k++) {
      t.mesh.skeleton.boneInverses[0].makeTranslation(k, 0, 0)
      edits.emit({ type: 'skins', meshes: [t.mesh] })
    }
    await settle()
    const ops = t.sent.filter((o) => o.op === 'set_skin')
    expect(ops).toHaveLength(1)
    expect(decode(ops[0].inverseBindMatrices as string)[12]).toBeCloseTo(5.5, 5) // translation x: 5 + the bind matrix's 0.5
    t.sync.detach()
  })

  it('asks for a re-export for a mesh the renderer does not have', async () => {
    const t = setup(() => ({ ok: true }))
    t.identity.nodes.delete(t.mesh.uuid)
    await t.sync.attach(t.viewer, t.identity, [])
    edits.emit({ type: 'skins', meshes: [t.mesh] })
    await settle()
    expect(t.asked).toHaveLength(1)
    expect(t.sent.filter((o) => o.op === 'set_skin')).toHaveLength(0)
    t.sync.detach()
  })

  it('falls back to a re-export on a renderer that predates the op, and stops sending it', async () => {
    const t = setup((op) => (op.op === 'set_skin' ? { ok: false, error: "unknown op 'set_skin'" } : { ok: true }))
    await t.sync.attach(t.viewer, t.identity, [])
    edits.emit({ type: 'skins', meshes: [t.mesh] })
    await settle()
    expect(t.asked).toHaveLength(1)
    const sentBefore = t.sent.length
    edits.emit({ type: 'skins', meshes: [t.mesh] })
    await settle()
    expect(t.sent.length).toBe(sentBefore)
    expect(t.asked).toHaveLength(2)
    t.sync.detach()
  })

  it('falls back when the renderer refuses the matrices (a different joint count)', async () => {
    const t = setup((op) => (op.op === 'set_skin' ? { ok: false, error: 'got 3 matrices, the skin has 5 joints' } : { ok: true }))
    await t.sync.attach(t.viewer, t.identity, [])
    edits.emit({ type: 'skins', meshes: [t.mesh] })
    await settle()
    expect(t.asked).toHaveLength(1)
    t.sync.detach()
  })
})
