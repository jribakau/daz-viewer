// Live sync from the viewer to the native RTX renderer. After a scene is exported and loaded,
// edits announced on the edit bus (lib/state/edits.ts) become small operations on the renderer's
// copy of the scene (vk_gltf_edit, see native/vk_gltf_renderer/src/mcp_scene.hpp), addressed by
// the viewer uuids the export wrote into `extras.fvId`. Only what a live edit can't express
// (new material objects, textures, objects added after the export) asks for a full re-export;
// objects taken out are only hidden.
//
// Rate: edits are coalesced per target (latest state wins) and sent as one batch per frame, with
// at most one call in flight, so a slider drag costs one round trip per frame at most.
//
// CPU-morphed vertices (DAZ shapes, joint correctives) go as the vertices that differ from what
// the renderer has: the export's copy (RtxIdentity.vertices), kept up to date as edits are sent.
// A slider or a joint touches a region of the mesh, so this is a small part of the buffer.

import * as THREE from 'three/webgpu'
import { edits, type Edit } from '../state/edits'
import { liveMaterial } from './material'
import { inheritStrand } from './hairAnisotropy'
import { bakedSignature, surfaceFor, toGltf } from './gltf'
import { physicalEmission } from '../loaders/dson/emission'
import { sunRadiusKm, type RtxIdentity } from './export'
import type { Viewer } from '../viewer/Viewer'
import { takeTrace, traceNow } from './trace'

type Op = Record<string, unknown> & { op: string }
type Call = (tool: string, args: Record<string, unknown>) => Promise<string>
/** Posts raw bytes to the renderer (its frame stream's /blob); the blob id, or null when it has no /blob. */
export type Upload = (bytes: Uint8Array) => Promise<number | null>

/**
 * Above this many bytes an array goes ahead of the call as an upload, named in the op as
 * {blob: id}, instead of as base64 inside it. A whole figure's vertices as base64 JSON took about
 * half a second a call (IPC to the host, then two JSON parses in the renderer); posted raw, a few ms.
 */
const BLOB_MIN_BYTES = 64 * 1024

/** Above this many bytes of positions a CPU morph is sent without normals (half the payload). */
const NORMALS_LIMIT = 8 * 1024 * 1024
/**
 * Above this share of vertices changed, the whole buffer goes instead of the changed ones: a
 * listed vertex costs its index on top of its values.
 */
const SPARSE_LIMIT = 0.7

export interface SyncStats {
  calls: number
  ops: number
  failed: number
  lastError: string | null
}

/**
 * The bytes of `a` as base64, which the renderer's JSON tools take. Natively where the webview has
 * Uint8Array.prototype.toBase64 (current WebView2 and Safari): a whole figure's vertices, 2.8 MB,
 * take 1.7 ms instead of 22, at up to one batch a frame while a slider moves.
 */
export function base64(a: Float32Array | Uint32Array): string {
  const u = new Uint8Array(a.buffer, a.byteOffset, a.byteLength) as Uint8Array & { toBase64?(): string }
  if (u.toBase64) return u.toBase64()
  let s = ''
  for (let i = 0; i < u.length; i += 0x8000) s += String.fromCharCode.apply(null, u.subarray(i, i + 0x8000) as unknown as number[])
  return btoa(s)
}

/** An attribute's xyz as one tightly packed Float32Array (no copy when it already is one). */
function packed(attr: THREE.BufferAttribute | THREE.InterleavedBufferAttribute): Float32Array {
  const a = attr as THREE.BufferAttribute
  if (!(attr as THREE.InterleavedBufferAttribute).isInterleavedBufferAttribute && a.array instanceof Float32Array && a.itemSize === 3 && !a.normalized)
    return a.array.length === a.count * 3 ? a.array : a.array.subarray(0, a.count * 3)
  const out = new Float32Array(attr.count * 3)
  for (let i = 0; i < attr.count; i++) {
    out[i * 3] = attr.getX(i)
    out[i * 3 + 1] = attr.getY(i)
    out[i * 3 + 2] = attr.getZ(i)
  }
  return out
}

/**
 * Vertices whose position or normal differs between `a` and `b` (xyz each). Normals count too: a
 * morph re-welds the normals of vertices next to the ones it moves.
 */
export function changedVertices(aPos: Float32Array, bPos: Float32Array, aNrm: Float32Array | null, bNrm: Float32Array | null): Uint32Array {
  const n = bPos.length / 3
  const out = new Uint32Array(n)
  let count = 0
  const withNormals = !!aNrm && !!bNrm
  for (let v = 0, i = 0; v < n; v++, i += 3) {
    if (aPos[i] !== bPos[i] || aPos[i + 1] !== bPos[i + 1] || aPos[i + 2] !== bPos[i + 2] || (withNormals && (aNrm![i] !== bNrm![i] || aNrm![i + 1] !== bNrm![i + 1] || aNrm![i + 2] !== bNrm![i + 2])))
      out[count++] = v
  }
  return out.slice(0, count)
}

/** Whether two DAZ surfaces bake the same into their images, so one can take the other's place live. */
function sameBakes(a: THREE.Material, b: THREE.Material): boolean {
  const sa = surfaceFor(a)
  const sb = surfaceFor(b)
  if (!sa || !sb) return false
  const sig = (m: THREE.Material, s: NonNullable<typeof sa>) => bakedSignature(toGltf(s, { target: 'rtx', emission: physicalEmission(m) }))
  return sig(a, sa) === sig(b, sb)
}

/** The skin's inverse bind matrices as the export wrote them: bone inverse times bind matrix (GLTFExporter), column-major. */
function skinOp(mesh: THREE.SkinnedMesh): Op {
  const sk = mesh.skeleton
  const out = new Float32Array(sk.bones.length * 16)
  const m = new THREE.Matrix4()
  sk.boneInverses.forEach((inv, i) => m.copy(inv).multiply(mesh.bindMatrix).toArray(out, i * 16))
  return { op: 'set_skin', id: mesh.uuid, inverseBindMatrices: base64(out) }
}

function trs(o: THREE.Object3D): Op {
  if (!o.matrixAutoUpdate) o.matrix.decompose(o.position, o.quaternion, o.scale)
  return {
    op: 'set_node',
    id: o.uuid,
    translation: o.position.toArray(),
    rotation: [o.quaternion.x, o.quaternion.y, o.quaternion.z, o.quaternion.w],
    scale: o.scale.toArray(),
  }
}

export class RtxSync {
  stats: SyncStats = { calls: 0, ops: 0, failed: 0, lastError: null }

  private viewer: Viewer | null = null
  private identity: RtxIdentity | null = null
  /** Latest op per target, built when the batch is sent so it carries the newest state. */
  private pending = new Map<string, () => Op | Op[] | null>()
  private inFlight = false
  private scheduled = false
  private unsubscribe: (() => void) | null = null
  /** The renderer takes the changed vertices only (set_vertices with indices); off for a renderer that predates it. */
  private sparse = true
  /** The renderer takes new inverse bind matrices (set_skin); off for a renderer that predates it, which re-exports instead. */
  private skins = true
  /** Materials that replaced one the renderer has (a preset): viewer uuid -> the id the renderer knows it by. */
  private alias = new Map<string, string>()
  /** The mesh each set_vertices op was made for, to resend it in full when the renderer refuses. */
  private opMesh = new WeakMap<Op, THREE.Mesh>()
  /** Raw uploads for large arrays (set by the RTX session); without it, or once refused, they go as base64. */
  upload: Upload | null = null
  private blobs = true
  /** Edits made while a re-export runs (pause), replayed against the scene it produces. */
  private held: Edit[] | null = null
  /**
   * Between 'adding' and what came of it, edits name objects the renderer doesn't have yet (the
   * item being put on is posed and fitted as it goes): they go with the item instead of asking
   * for a re-export. Kept across pause and attach, since held edits replay in order.
   */
  private adding = false

  /**
   * `onStructure` is asked for a full re-export when an edit can't be sent live, `onAdd` to send
   * objects that joined the scene (it may pause this sync while it does).
   */
  constructor(
    private call: Call,
    private onStructure: (reason: string) => void,
    private onAdd: (objects: THREE.Object3D[]) => void = () => onStructure('objects were added'),
  ) {}

  /** Starts mirroring edits into the scene the renderer just loaded from `identity`'s export. */
  async attach(viewer: Viewer, identity: RtxIdentity, hiddenIds: string[]) {
    const held = this.held ?? []
    this.detach()
    this.viewer = viewer
    this.identity = identity
    this.blobs = true
    this.unsubscribe = edits.on((e) => this.handle(e))

    // the renderer must know the ids the export wrote; a mismatch means edits would go nowhere
    try {
      const info = JSON.parse(await this.call('vk_gltf_scene_info', {})) as { nodes: { id: string | null }[] }
      const known = new Set(info.nodes.map((n) => n.id).filter(Boolean))
      const missing = [...identity.nodes].filter((id) => !known.has(id)).length
      if (missing) console.warn(`[rtx] ${missing} exported nodes have no id in the renderer`)
    } catch (e) {
      console.warn('[rtx] scene info failed', e)
    }

    for (const id of hiddenIds) this.queue(`vis:${id}`, () => ({ op: 'set_node', id, visible: false }))
    // shapes changed while the scene was exported and loaded: their vertices go now
    viewer.model?.root.traverse((o) => {
      const mesh = o as THREE.Mesh
      if (mesh.isMesh && identity.vertices.has(mesh.geometry.uuid)) this.queue(`verts:${mesh.geometry.uuid}`, () => this.verticesOp(mesh))
    })
    if (viewer.animator.hasClips && viewer.animator.state.current >= 0) this.queue('anim', () => this.animationOp())
    // the export may or may not have caught these: live ones resend the current state, an object
    // taken off is hidden if the export still had it, and a structure change exports again
    for (const e of held) this.handle(e)
    this.schedule()
  }

  detach() {
    this.unsubscribe?.()
    this.unsubscribe = null
    this.pending.clear()
    this.viewer = null
    this.identity = null
    this.held = null
    this.alias.clear()
  }

  /**
   * Stops taking edits while the scene is exported and reloaded (or added to), and keeps the ones
   * made meanwhile for the next attach: a worn item put on or taken off during a reload would
   * otherwise be lost. Ops already queued still go to the scene the renderer has.
   */
  pause() {
    this.unsubscribe?.()
    const held: Edit[] = (this.held = [])
    this.unsubscribe = edits.on((e) => held.push(e))
  }

  /** An edit for an object the renderer doesn't have: expected while adding, else a re-export. */
  private unknown(reason: string): boolean {
    if (!this.adding) this.structure(reason)
    return !this.adding
  }

  // ---------------------------------------------------------------- edits -> ops

  private handle(e: Edit) {
    const id = this.identity
    const viewer = this.viewer
    if (!id || !viewer) return
    switch (e.type) {
      case 'material':
        for (const m of e.materials) {
          const rid = this.alias.get(m.uuid) ?? m.uuid
          if (!id.materials.has(rid)) {
            if (this.unknown(`material ${m.name} is new`)) return
            continue
          }
          this.queue(`mat:${rid}`, () => ({ op: 'set_material', id: rid, material: liveMaterial(m) }))
        }
        break
      case 'swapped': {
        // a preset made new materials. Where the images are the same and nothing baked into them
        // changed, the renderer takes the new numbers under the old material's id
        const live = e.pairs.map((p) => ({ ...p, rid: this.alias.get(p.from.uuid) ?? p.from.uuid })).filter((p) => id.materials.has(p.rid))
        if (live.length !== e.pairs.length || !live.every((p) => p.sameImages && sameBakes(p.from, p.to))) {
          this.adding = false
          this.structure('a material preset changed images')
          return
        }
        for (const p of live) {
          this.alias.set(p.to.uuid, p.rid)
          // same meshes, so the cards' direction carries over; the strength comes from the preset
          inheritStrand(p.from, p.to)
          this.queue(`mat:${p.rid}`, () => ({ op: 'set_material', id: p.rid, material: liveMaterial(p.to) }))
        }
        break
      }
      case 'visibility':
        for (const o of e.objects) {
          if (!id.nodes.has(o.uuid)) {
            if (this.unknown(`${o.name} was not exported`)) return
            continue
          }
          this.queue(`vis:${o.uuid}`, () => ({ op: 'set_node', id: o.uuid, visible: o.visible }))
        }
        break
      case 'transform':
      case 'pose':
        for (const o of e.type === 'pose' ? e.bones : e.objects) {
          if (!id.nodes.has(o.uuid)) {
            if (this.unknown(`${o.name} was not exported`)) return
            continue
          }
          this.queue(`trs:${o.uuid}`, () => trs(o))
        }
        break
      case 'morph':
        for (const mesh of e.meshes) {
          const g = mesh.geometry
          if (!id.geometries.has(g.uuid)) {
            if (this.unknown(`${mesh.name} was not exported`)) return
            continue
          }
          // GPU morph targets go as weights; CPU morphs (DAZ) as the new vertex positions
          if (g.morphAttributes.position?.length && mesh.morphTargetInfluences)
            this.queue(`morph:${g.uuid}`, () => ({ op: 'set_morph_weights', id: g.uuid, weights: [...mesh.morphTargetInfluences!] }))
          else this.queue(`verts:${g.uuid}`, () => this.verticesOp(mesh))
        }
        break
      case 'skins':
        if (!this.skins) {
          this.structure('the renderer cannot take new inverse bind matrices')
          return
        }
        for (const mesh of e.meshes) {
          if (!id.nodes.has(mesh.uuid)) {
            // a worn item still to be merged is exported with its own bind
            if (this.unknown(`${mesh.name} was not exported`)) return
            continue
          }
          this.queue(`skin:${mesh.uuid}`, () => skinOp(mesh))
        }
        break
      case 'animation':
        this.queue('anim', () => this.animationOp())
        break
      case 'sun':
        if (id.sunId) this.queue('sun', () => this.sunOps())
        break
      case 'floor':
        if (id.floorId) {
          const floor = viewer.scene.getObjectByName('Floor')
          if (floor) this.queue(`vis:${id.floorId}`, () => ({ op: 'set_node', id: id.floorId, visible: floor.visible }))
        }
        break
      case 'removed':
        // hidden rather than deleted: the renderer keeps its copy until the next export drops it.
        // An object the export never had was added since, and the re-export that asked for is
        // still to come, without it.
        for (const o of e.objects) if (id.nodes.has(o.uuid)) this.queue(`vis:${o.uuid}`, () => ({ op: 'set_node', id: o.uuid, visible: false }))
        break
      case 'adding':
        this.adding = true
        return
      case 'added': {
        this.adding = false
        // ones a re-export since already carried are there
        const fresh = e.objects.filter((o) => !id.nodes.has(o.uuid))
        if (fresh.length) this.onAdd(fresh)
        break
      }
      case 'structure':
        this.adding = false
        this.structure('structure changed')
        return
    }
    this.schedule()
  }

  /** Every such edit is passed on: the caller debounces, so a drag that keeps asking ends in one re-export. */
  private structure(reason: string) {
    this.onStructure(reason)
  }

  /**
   * The mesh's vertices for the renderer: the ones that differ from what it has, or all of them
   * when most changed or nothing is known of its copy. Null when nothing changed.
   */
  private verticesOp(mesh: THREE.Mesh): Op | null {
    const g = mesh.geometry
    const positions = packed(g.attributes.position)
    const normals = g.attributes.normal ? packed(g.attributes.normal) : null
    const has = this.identity?.vertices.get(g.uuid)
    let op: Op
    if (this.sparse && has && has.positions.length === positions.length && (!normals || has.normals?.length === normals.length)) {
      const changed = changedVertices(has.positions, positions, has.normals, normals)
      if (!changed.length) return null
      // past the limit, or too many to carry their normals: the whole buffer
      if (changed.length > (positions.length / 3) * SPARSE_LIMIT || (normals && changed.length * 12 > NORMALS_LIMIT)) op = this.wholeOp(g.uuid, positions, normals)
      else {
        const pos = new Float32Array(changed.length * 3)
        const nrm = normals ? new Float32Array(changed.length * 3) : null
        changed.forEach((v, k) => {
          for (let c = 0; c < 3; c++) {
            pos[k * 3 + c] = has.positions[v * 3 + c] = positions[v * 3 + c]
            if (nrm) nrm[k * 3 + c] = has.normals![v * 3 + c] = normals![v * 3 + c]
          }
        })
        op = { op: 'set_vertices', id: g.uuid, indices: changed, positions: pos }
        if (nrm) op.normals = nrm
      }
    } else op = this.wholeOp(g.uuid, positions, normals)
    this.opMesh.set(op, mesh)
    return op
  }

  /** Every vertex, which also becomes what the renderer is known to have. */
  private wholeOp(uuid: string, positions: Float32Array, normals: Float32Array | null): Op {
    const op: Op = { op: 'set_vertices', id: uuid, positions }
    const sendNormals = !!normals && positions.byteLength <= NORMALS_LIMIT
    if (sendNormals) op.normals = normals!
    const has = this.identity?.vertices.get(uuid)
    // normals that don't go keep whatever the renderer had, so the copy is only known when they do
    if (has && (sendNormals || !normals)) this.identity!.vertices.set(uuid, { positions: positions.slice(), normals: sendNormals ? normals!.slice() : null })
    else this.identity?.vertices.delete(uuid)
    return op
  }

  private animationOp(): Op[] {
    const viewer = this.viewer
    if (!viewer) return []
    const s = viewer.animator.state
    if (s.current < 0) {
      // rest pose: the renderer restores the pose it loaded, then takes the viewer's bones, in
      // case the export happened in the middle of a clip
      const ops: Op[] = [{ op: 'animation', stop: true }]
      const bones = new Set<THREE.Object3D>()
      viewer.model?.root.traverse((o) => {
        const sk = (o as THREE.SkinnedMesh).skeleton
        if ((o as THREE.SkinnedMesh).isSkinnedMesh && sk) for (const b of sk.bones) bones.add(b)
      })
      for (const b of bones) if (this.identity?.nodes.has(b.uuid)) ops.push(trs(b))
      return ops
    }
    const name = viewer.model?.animations[s.current]?.name
    return [{ op: 'animation', clip: name || s.current, time: s.time, play: s.playing, speed: s.speed, loop: s.loop }]
  }

  private sunOps(): Op[] {
    const viewer = this.viewer
    const id = this.identity?.sunId
    if (!viewer || !id) return []
    const sun = viewer.lighting.sun
    sun.updateMatrixWorld()
    // the same orientation the export gave the Sun node: -Z towards the target
    const m = new THREE.Matrix4().lookAt(sun.position, sun.target.position, sun.up)
    const q = new THREE.Quaternion().setFromRotationMatrix(m)
    return [
      {
        op: 'set_light',
        id,
        color: [sun.color.r, sun.color.g, sun.color.b],
        intensity: sun.visible && !viewer.sceneLightsOnly ? sun.intensity : 0,
        radius: sunRadiusKm(viewer.lighting.state.sunShadowSoftness),
      },
      { op: 'set_node', id, translation: sun.position.toArray(), rotation: [q.x, q.y, q.z, q.w] },
    ]
  }

  // ---------------------------------------------------------------- batching

  private queue(key: string, build: () => Op | Op[] | null) {
    this.pending.set(key, build)
  }

  private schedule() {
    if (this.scheduled || this.inFlight) return
    this.scheduled = true
    requestAnimationFrame(() => {
      this.scheduled = false
      void this.flush()
    })
  }

  /**
   * The ops' typed arrays (vertex data) in the form the call carries: uploaded and named as
   * {blob: id} when large and the renderer takes uploads, else base64. All uploads start before
   * the first await, so each sends the array as it is now. A failed one goes as base64 of the
   * array by then, newer at worst, which the next diff against the identity's copy covers.
   */
  private async encode(ops: Op[]) {
    const uploads: Promise<void>[] = []
    for (const op of ops)
      for (const [key, v] of Object.entries(op)) {
        if (!(v instanceof Float32Array || v instanceof Uint32Array)) continue
        if (!this.upload || !this.blobs || v.byteLength < BLOB_MIN_BYTES) {
          op[key] = base64(v)
          continue
        }
        uploads.push(
          this.upload(new Uint8Array(v.buffer, v.byteOffset, v.byteLength))
            .catch(() => null)
            .then((id) => {
              // a renderer without /blob (or a failed post): base64 from now on
              if (id === null) this.blobs = false
              op[key] = id === null ? base64(v) : { blob: id }
            }),
        )
      }
    await Promise.all(uploads)
  }

  private async flush() {
    if (this.inFlight) return
    this.inFlight = true
    try {
      while (this.pending.size && this.identity) {
        const builders = [...this.pending.values()]
        this.pending.clear()
        const flushed = traceNow()
        const ops = builders.flatMap((b) => b() ?? [])
        if (!ops.length) continue
        const built = traceNow()
        await this.encode(ops)
        this.stats.calls++
        this.stats.ops += ops.length
        // a dial's latency trace rides along; the renderer logs it with its own stages
        const t = takeTrace()
        const args: Record<string, unknown> = { ops }
        if (t) args.trace = { ...t, flushed, built, sent: traceNow() }
        try {
          const res = JSON.parse(await this.call('vk_gltf_edit', args)) as { results: { ok: boolean; error?: string }[] }
          const failures = res.results.map((r, i) => (r.ok ? null : `${ops[i].op}: ${r.error}`)).filter(Boolean) as string[]
          // a vertex edit that didn't land leaves the renderer's copy unknown: the next goes whole
          res.results.forEach((r, i) => {
            const mesh = r.ok ? undefined : this.opMesh.get(ops[i])
            if (!mesh) return
            this.identity?.vertices.delete(mesh.geometry.uuid)
            // a renderer built before sparse vertex edits reads the listed vertices as the whole mesh
            if (ops[i].indices && /vertices, got/.test(r.error ?? '')) {
              this.sparse = false
              this.queue(`verts:${mesh.geometry.uuid}`, () => this.verticesOp(mesh))
            }
          })
          if (failures.length) {
            this.stats.failed += failures.length
            this.stats.lastError = failures[0]
            console.warn('[rtx] live edit failed', failures)
            // an id the renderer doesn't know: its copy of the scene is out of date
            if (failures.some((f) => /no (node|material|primitive) with id/.test(f))) this.structure(failures[0])
            // new bind matrices the renderer refused (it predates the op, or its skin differs): the export has them
            const skinFailure = failures.find((f) => f.startsWith('set_skin:'))
            if (skinFailure) {
              if (/unknown op/.test(skinFailure)) this.skins = false
              this.structure(skinFailure)
            }
          }
        } catch (e) {
          this.stats.lastError = String(e)
          console.warn('[rtx] live edit call failed', e)
        }
      }
    } finally {
      this.inFlight = false
    }
  }
}
