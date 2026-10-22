// Live vertex edits to the RTX renderer: only the vertices that differ from the renderer's copy
// go, the copy follows what was sent, and a renderer that predates sparse edits gets whole buffers.

import { afterEach, beforeAll, describe, expect, it } from 'vitest'
import * as THREE from 'three/webgpu'
import { RtxSync, base64, changedVertices } from '../../src/lib/rtx/sync'
import { canExportPart } from '../../src/lib/rtx/export'
import { edits } from '../../src/lib/state/edits'
import type { RtxIdentity } from '../../src/lib/rtx/export'
import type { Viewer } from '../../src/lib/viewer/Viewer'

beforeAll(() => {
  ;(globalThis as { requestAnimationFrame?: unknown }).requestAnimationFrame ??= (f: () => void) => setTimeout(f, 0)
})

const decode = (s: string, T: typeof Float32Array | typeof Uint32Array) => {
  const bin = atob(s)
  const bytes = new Uint8Array(bin.length)
  for (let i = 0; i < bin.length; i++) bytes[i] = bin.charCodeAt(i)
  return new T(bytes.buffer)
}

function setup(renderer: (op: Record<string, unknown>) => { ok: boolean; error?: string }, n = 1000) {
  const geometry = new THREE.BufferGeometry()
  geometry.setAttribute('position', new THREE.BufferAttribute(new Float32Array(n * 3).map((_, i) => i * 0.01), 3))
  geometry.setAttribute('normal', new THREE.BufferAttribute(new Float32Array(n * 3).fill(0.5), 3))
  const mesh = new THREE.Mesh(geometry)
  const root = new THREE.Group().add(mesh)
  const identity: RtxIdentity = {
    nodes: new Set(),
    materials: new Set(),
    geometries: new Set([geometry.uuid]),
    vertices: new Map([[geometry.uuid, { positions: (geometry.attributes.position.array as Float32Array).slice(), normals: (geometry.attributes.normal.array as Float32Array).slice() }]]),
    sunId: null,
    floorId: null,
    floorMaterialId: null,
  }
  const sent: Record<string, unknown>[] = []
  const sync = new RtxSync(
    async (tool, args) => {
      if (tool === 'vk_gltf_scene_info') return JSON.stringify({ nodes: [] })
      const ops = args.ops as Record<string, unknown>[]
      sent.push(...ops)
      return JSON.stringify({ results: ops.map(renderer) })
    },
    () => {},
  )
  const viewer = { model: { root }, animator: { hasClips: false, state: { current: -1 } } } as unknown as Viewer
  return { mesh, identity, sync, sent, viewer }
}

const settle = () => new Promise((r) => setTimeout(r, 30))

describe('RTX vertex sync', () => {
  it('lists the vertices whose position or normal changed', () => {
    const a = new Float32Array(12), b = a.slice(), an = new Float32Array(12), bn = an.slice()
    b[4] = 1
    bn[11] = 1
    expect(Array.from(changedVertices(a, b, an, bn))).toEqual([1, 3])
  })

  it('sends only the changed vertices, then nothing when nothing changed', async () => {
    const { mesh, identity, sync, sent, viewer } = setup(() => ({ ok: true }))
    await sync.attach(viewer, identity, [])
    await settle()
    expect(sent.filter((o) => o.op === 'set_vertices')).toEqual([])
    const pos = mesh.geometry.attributes.position.array as Float32Array
    pos[30] += 1
    pos[31 * 3 + 2] -= 2
    ;(mesh.geometry.attributes.normal.array as Float32Array)[40 * 3] = 0.9
    edits.emit({ type: 'morph', meshes: [mesh] })
    await settle()
    const op = sent.find((o) => o.op === 'set_vertices')!
    expect(Array.from(decode(op.indices as string, Uint32Array))).toEqual([10, 31, 40])
    const p = decode(op.positions as string, Float32Array)
    expect(p[0]).toBeCloseTo(pos[30])
    expect(p[3 * 1 + 2]).toBeCloseTo(pos[31 * 3 + 2])
    // the copy follows: the same state again sends nothing
    sent.length = 0
    edits.emit({ type: 'morph', meshes: [mesh] })
    await settle()
    expect(sent.filter((o) => o.op === 'set_vertices')).toEqual([])
    sync.detach()
  })

  it('sends the whole buffer when most of it changed', async () => {
    const { mesh, identity, sync, sent, viewer } = setup(() => ({ ok: true }))
    await sync.attach(viewer, identity, [])
    const pos = mesh.geometry.attributes.position.array as Float32Array
    for (let i = 0; i < pos.length; i++) pos[i] += 0.5
    edits.emit({ type: 'morph', meshes: [mesh] })
    await settle()
    const op = sent.find((o) => o.op === 'set_vertices')!
    expect(op.indices).toBeUndefined()
    expect(decode(op.positions as string, Float32Array).length).toBe(pos.length)
    sync.detach()
  })

  it('uploads large arrays raw and names them in the op, small ones stay inline', async () => {
    const { mesh, identity, sync, sent, viewer } = setup(() => ({ ok: true }), 8000)
    const uploaded = new Map<number, Uint8Array>()
    sync.upload = async (bytes) => {
      const id = uploaded.size + 1
      uploaded.set(id, bytes.slice())
      return id
    }
    await sync.attach(viewer, identity, [])
    const pos = mesh.geometry.attributes.position.array as Float32Array
    for (let i = 0; i < pos.length; i++) pos[i] += 0.5
    edits.emit({ type: 'morph', meshes: [mesh] })
    await settle()
    const whole = sent.find((o) => o.op === 'set_vertices')!
    const blob = (whole.positions as { blob: number }).blob
    expect(new Float32Array(uploaded.get(blob)!.buffer)).toEqual(pos)
    expect(whole.normals).toEqual({ blob: expect.any(Number) })
    // a few vertices: under the threshold, base64 in the call
    pos[0] += 1
    edits.emit({ type: 'morph', meshes: [mesh] })
    await settle()
    const sparse = sent.filter((o) => o.op === 'set_vertices')[1]
    expect(typeof sparse.positions).toBe('string')
    expect(Array.from(decode(sparse.indices as string, Uint32Array))).toEqual([0])
    sync.detach()
  })

  it('goes back to base64 when the renderer takes no uploads', async () => {
    const { mesh, identity, sync, sent, viewer } = setup(() => ({ ok: true }), 8000)
    let posts = 0
    sync.upload = async () => {
      posts++
      return null
    }
    await sync.attach(viewer, identity, [])
    const pos = mesh.geometry.attributes.position.array as Float32Array
    for (let round = 0; round < 2; round++) {
      for (let i = 0; i < pos.length; i++) pos[i] += 0.5
      edits.emit({ type: 'morph', meshes: [mesh] })
      await settle()
    }
    const verts = sent.filter((o) => o.op === 'set_vertices')
    expect(verts.length).toBe(2)
    expect(decode(verts[1].positions as string, Float32Array)).toEqual(pos)
    expect(posts).toBe(2) // positions and normals of the first edit; none after
    sync.detach()
  })

  it('falls back to whole buffers for a renderer without sparse edits', async () => {
    const { mesh, identity, sync, sent, viewer } = setup((op) => (op.indices ? { ok: false, error: 'primitive has 1000 vertices, got 1' } : { ok: true }))
    await sync.attach(viewer, identity, [])
    ;(mesh.geometry.attributes.position.array as Float32Array)[0] = 7
    edits.emit({ type: 'morph', meshes: [mesh] })
    await settle()
    await settle()
    const verts = sent.filter((o) => o.op === 'set_vertices')
    expect(verts.length).toBe(2)
    expect(verts[0].indices).toBeDefined()
    expect(verts[1].indices).toBeUndefined()
    sync.detach()
  })
})

describe('RTX structure sync', () => {
  function scene() {
    const prop = new THREE.Group()
    const root = new THREE.Group().add(prop)
    const identity: RtxIdentity = { nodes: new Set([prop.uuid]), materials: new Set(), geometries: new Set(), vertices: new Map(), sunId: null, floorId: null, floorMaterialId: null }
    const sent: Record<string, unknown>[] = []
    const reasons: string[] = []
    const sync = new RtxSync(
      async (tool, args) => {
        if (tool === 'vk_gltf_scene_info') return JSON.stringify({ nodes: [] })
        const ops = args.ops as Record<string, unknown>[]
        sent.push(...ops)
        return JSON.stringify({ results: ops.map(() => ({ ok: true })) })
      },
      (reason) => reasons.push(reason),
    )
    const viewer = { model: { root }, animator: { hasClips: false, state: { current: -1 } } } as unknown as Viewer
    return { prop, identity, sync, sent, reasons, viewer }
  }

  it('hides an exported object that is taken off instead of exporting again', async () => {
    const { prop, identity, sync, sent, reasons, viewer } = scene()
    await sync.attach(viewer, identity, [])
    // one the export never had needs nothing: the re-export its addition asked for leaves it out
    edits.emit({ type: 'removed', objects: [prop, new THREE.Group()] })
    await settle()
    expect(sent).toEqual([{ op: 'set_node', id: prop.uuid, visible: false }])
    expect(reasons).toEqual([])
    sync.detach()
  })

  it('hands objects put on to onAdd, and expects edits for them until then', async () => {
    const { prop, identity, sent, reasons, viewer } = scene()
    const added: THREE.Object3D[][] = []
    const sync = new RtxSync(
      async (tool, args) => {
        if (tool === 'vk_gltf_scene_info') return JSON.stringify({ nodes: [] })
        const ops = args.ops as Record<string, unknown>[]
        sent.push(...ops)
        return JSON.stringify({ results: ops.map(() => ({ ok: true })) })
      },
      (reason) => reasons.push(reason),
      (objects) => added.push(objects),
    )
    await sync.attach(viewer, identity, [])
    const item = new THREE.Group()
    const bone = new THREE.Bone()
    item.add(bone)
    // the wear poses the item's bones before it is announced: no re-export for them
    edits.emit({ type: 'adding' })
    edits.emit({ type: 'pose', bones: [bone] })
    edits.emit({ type: 'added', objects: [item, prop] })
    await settle()
    expect(reasons).toEqual([])
    // only what the renderer doesn't have
    expect(added).toEqual([[item]])
    // once added, an object it doesn't know asks for a re-export again
    edits.emit({ type: 'pose', bones: [new THREE.Bone()] })
    expect(reasons.length).toBe(1)
    sync.detach()
  })

  it('replays edits made during a reload against the scene it loads', async () => {
    const { prop, identity, sync, sent, reasons, viewer } = scene()
    await sync.attach(viewer, identity, [])
    sync.pause()
    edits.emit({ type: 'removed', objects: [prop] })
    edits.emit({ type: 'structure' })
    await settle()
    expect(sent).toEqual([])
    await sync.attach(viewer, identity, [])
    await settle()
    expect(sent).toEqual([{ op: 'set_node', id: prop.uuid, visible: false }])
    expect(reasons).toEqual(['structure changed'])
    sync.detach()
  })
})

describe('canExportPart', () => {
  const known = (...objects: THREE.Object3D[]): RtxIdentity => ({
    nodes: new Set(objects.map((o) => o.uuid)),
    materials: new Set(),
    geometries: new Set(),
    vertices: new Map(),
    sunId: null,
    floorId: null,
    floorMaterialId: null,
  })

  it('takes an item that brings its own skeleton and hangs from an exported node', () => {
    const figure = new THREE.Group()
    const item = new THREE.Group()
    const bone = new THREE.Bone()
    const mesh = new THREE.SkinnedMesh(new THREE.BufferGeometry(), new THREE.MeshStandardMaterial())
    mesh.bind(new THREE.Skeleton([bone]))
    item.add(bone, mesh)
    figure.add(item)
    expect(canExportPart([item], known(figure))).toBeNull()
  })

  it('refuses what the renderer couldn’t place or would get twice', () => {
    const figure = new THREE.Group()
    const loose = new THREE.Group()
    expect(canExportPart([loose], known(figure))).toMatch(/hangs from nothing/)
    const item = new THREE.Group()
    figure.add(item)
    // skinned to the figure's own bones, which the part doesn't carry
    const figureBone = new THREE.Bone()
    figure.add(figureBone)
    const mesh = new THREE.SkinnedMesh(new THREE.BufferGeometry(), new THREE.MeshStandardMaterial())
    mesh.bind(new THREE.Skeleton([figureBone]))
    item.add(mesh)
    expect(canExportPart([item], known(figure))).toMatch(/bones outside/)
    // a material the scene already has: one id would name two materials
    const shared = new THREE.MeshStandardMaterial()
    const other = new THREE.Group().add(new THREE.Mesh(new THREE.BufferGeometry(), shared))
    figure.add(other)
    const k = known(figure)
    k.materials.add(shared.uuid)
    expect(canExportPart([other], k)).toMatch(/shares material/)
  })
})

describe('base64', () => {
  const proto = Uint8Array.prototype as Uint8Array & { toBase64?(): string }
  const had = Object.getOwnPropertyDescriptor(Uint8Array.prototype, 'toBase64')
  afterEach(() => {
    if (had) Object.defineProperty(Uint8Array.prototype, 'toBase64', had)
    else delete proto.toBase64
  })

  it('encodes the bytes of a view, natively where it can and through btoa where it can’t', () => {
    // a view into a larger buffer, as packed() can return; past btoa's chunk size
    const whole = new Float32Array(30000).map((_, i) => Math.sin(i) * 1000)
    const view = whole.subarray(3, 3 + 3 * 7001)
    const want = Buffer.from(view.buffer, view.byteOffset, view.byteLength).toString('base64')
    delete proto.toBase64
    expect(base64(view)).toBe(want)
    let native = 0
    proto.toBase64 = function (this: Uint8Array) {
      native++
      return Buffer.from(this.buffer, this.byteOffset, this.byteLength).toString('base64')
    }
    expect(base64(view)).toBe(want)
    expect(base64(Uint32Array.of(10, 31, 40))).toBe(Buffer.from(Uint32Array.of(10, 31, 40).buffer).toString('base64'))
    expect(native).toBe(2)
  })
})
