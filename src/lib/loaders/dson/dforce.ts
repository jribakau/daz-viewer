// dForce on a wearable. The modifier is usually added by the .duf, not the geometry: a scene
// modifier of type studio/modifier/dynamic_simulation on the node, and one
// studio/simulation_settings/dynamic_simulation per surface (its `groups` name the material
// groups). The numbers live on those modifiers' studio_modifier_channels. Some products also
// write the same names onto the material; those override the modifier when present.
//
// Influence weights, when a file has them, are pair rows [vertex, weight] on the dynamic modifier.

import { parseRef, type Json } from './parse'
import { cell, rows } from './rows'
import { norm, type Channel } from '../../materials/parse/dson'

export type DforceKind = 'static' | 'dynamic' | 'addon'

/** Per-vertex cloth settings, one value per cage vertex. */
export interface DforceData {
  kind: DforceKind
  /** Node "Freeze Simulation": a dynamic surface held as a collider. */
  freeze: boolean
  /** Node "Visible in Simulation". */
  visible: boolean
  /** 0 sticks to the skinned vertex, 1 is free. Null means every vertex is free. */
  influence: Float32Array | null
  /** Dynamics Strength × influence, already multiplied. */
  strength: Float32Array
  stretch: Float32Array
  shear: Float32Array
  bend: Float32Array
  buckling: Float32Array
  bucklingRatio: Float32Array
  density: Float32Array
  contraction: Float32Array
  damping: Float32Array
  friction: Float32Array
  offset: Float32Array
  layer: Int16Array
  selfCollide: Uint8Array
  /** 0: the vertex's surfaces are hidden from the simulation. */
  surfaceVisible: Uint8Array
  /** 0: the vertex's surfaces still simulate but neither push nor are pushed ("Collide" off). */
  surfaceCollide: Uint8Array
  /** Polygon loops in cage vertex indices, for stretch edges and quad shear. */
  polyStart: Int32Array
  polyVerts: Int32Array
}

const NODE_TYPE = 'studio/modifier/dynamic_simulation'
const SURFACE_TYPE = 'studio/simulation_settings/dynamic_simulation'

interface Surface {
  visible: boolean
  friction: number
  layer: number
  collide: boolean
  selfCollide: boolean
  offset: number
  strength: number
  stretch: number
  shear: number
  bend: number
  buckling: number
  bucklingRatio: number
  density: number
  contraction: number
  damping: number
}

const DEFAULT_SURFACE: Surface = {
  visible: true,
  friction: 0.4,
  layer: 0,
  collide: true,
  selfCollide: true,
  offset: 0.2,
  strength: 1,
  stretch: 0.8,
  shear: 0.2,
  bend: 0.5,
  buckling: 0.05,
  bucklingRatio: 0.7,
  density: 180,
  contraction: 1,
  damping: 0.1,
}

function parentId(mod: Json): string {
  const p = String(mod?.parent ?? '')
  if (!p.startsWith('#')) return p
  try {
    return decodeURIComponent(p.slice(1))
  } catch {
    return p.slice(1)
  }
}

function extraTypes(mod: Json): string[] {
  return ((mod?.extra ?? []) as Json[]).map((e) => String(e?.type ?? ''))
}

function hasExtra(mod: Json, type: string): boolean {
  return extraTypes(mod).includes(type)
}

/** Channel id -> current value, from studio_modifier_channels and the modifier's own channel. */
function channelMap(mod: Json): Map<string, number | boolean | string> {
  const out = new Map<string, number | boolean | string>()
  const put = (ch: Json) => {
    if (!ch) return
    const c = ch.channel ?? ch
    if (typeof c.id !== 'string') return
    const v = c.current_value ?? c.value
    if (typeof v === 'number' || typeof v === 'boolean' || typeof v === 'string') out.set(c.id, v)
  }
  for (const ex of (mod?.extra ?? []) as Json[]) for (const c of (ex?.channels ?? []) as Json[]) put(c)
  if (mod?.channel) put(mod)
  return out
}

function lookup(scene: Json, geo: Json | null, url: string): Json | null {
  if (!url) return null
  const ref = parseRef(url.startsWith('#') ? url : url, '')
  if (!ref?.id) return null
  for (const doc of [scene, geo]) {
    if (!doc) continue
    const found = ((doc.modifier_library ?? []) as Json[]).find((m) => m?.id === ref.id)
    if (found) return found
  }
  return null
}

/** Definition channels, then the scene instance overrides any it repeats. */
function mergedChannels(instance: Json, scene: Json, geo: Json | null): Map<string, number | boolean | string> {
  const def = lookup(scene, geo, String(instance?.url ?? ''))
  const out = def ? channelMap(def) : new Map<string, number | boolean | string>()
  for (const [k, v] of channelMap(instance)) out.set(k, v)
  return out
}

function num(ch: Map<string, number | boolean | string>, id: string, fallback: number): number {
  const v = ch.get(id)
  return typeof v === 'number' ? v : fallback
}

function flag(ch: Map<string, number | boolean | string>, id: string, fallback: boolean): boolean {
  const v = ch.get(id)
  if (typeof v === 'boolean') return v
  if (typeof v === 'number') return v !== 0
  return fallback
}

function surfaceFrom(ch: Map<string, number | boolean | string>): Surface {
  const d = DEFAULT_SURFACE
  return {
    visible: flag(ch, 'Visible in Simulation', d.visible),
    friction: num(ch, 'Friction', d.friction),
    layer: num(ch, 'Collision Layer', d.layer),
    collide: flag(ch, 'Collide', d.collide),
    selfCollide: flag(ch, 'Self Collide', d.selfCollide),
    offset: num(ch, 'Collision Offset', d.offset),
    strength: num(ch, 'Dynamics Strength', d.strength),
    stretch: num(ch, 'Stretch Stiffness', d.stretch),
    shear: num(ch, 'Shear Stiffness', d.shear),
    bend: num(ch, 'Bend Stiffness', d.bend),
    buckling: num(ch, 'Buckling Stiffness', d.buckling),
    bucklingRatio: num(ch, 'Buckling Ratio', d.bucklingRatio),
    density: num(ch, 'Density', d.density),
    contraction: num(ch, 'Contraction-Expansion Ratio', d.contraction),
    damping: num(ch, 'Damping', d.damping),
  }
}

function kindOf(ch: Map<string, number | boolean | string>): DforceKind {
  const t = num(ch, 'Simulation Object Type', 1)
  if (t === 0) return 'static'
  if (t === 2) return 'addon'
  return 'dynamic'
}

interface NodeSim {
  kind: DforceKind
  freeze: boolean
  visible: boolean
  influence: Float32Array | null
}

function nodeSim(scene: Json, geo: Json | null, nodeId: string, vertexCount: number): NodeSim | null {
  for (const m of (scene?.scene?.modifiers ?? []) as Json[]) {
    if (!hasExtra(m, NODE_TYPE) || parentId(m) !== nodeId) continue
    const ch = mergedChannels(m, scene, geo)
    const def = lookup(scene, geo, String(m.url ?? ''))
    return {
      kind: kindOf(ch),
      freeze: flag(ch, 'Freeze Simulation', false),
      visible: flag(ch, 'Visible in Simulation', true),
      influence: influenceMap(def ?? m, vertexCount),
    }
  }
  return null
}

/** Pair rows [vertex, weight] on an extra whose id or type mentions an influence map. */
function influenceMap(mod: Json, vertexCount: number): Float32Array | null {
  const out = new Float32Array(vertexCount)
  out.fill(1)
  let any = false
  const take = (table: unknown) => {
    const t = rows(table)
    if (!t.count) return
    const width = t.start[1] - t.start[0]
    if (width < 2) return
    for (let i = 0; i < t.count; i++) {
      const v = cell(t, i, 0)
      const w = cell(t, i, 1)
      if (v >= 0 && v < vertexCount && Number.isFinite(w)) {
        out[v] = w
        any = true
      }
    }
  }
  const walk = (node: unknown, label: string) => {
    if (!node || typeof node !== 'object') return
    if (Array.isArray(node)) {
      for (const x of node) walk(x, label)
      return
    }
    const o = node as Json
    const name = `${label} ${o.id ?? ''} ${o.name ?? ''} ${o.type ?? ''}`
    if (/influence/i.test(name) && o.values) take(o.values)
    for (const [k, v] of Object.entries(o)) {
      if (k === 'values' && /influence/i.test(name)) continue
      if (v && typeof v === 'object') walk(v, `${name} ${k}`)
    }
  }
  for (const ex of (mod?.extra ?? []) as Json[]) walk(ex, String(ex?.type ?? ''))
  return any ? out : null
}

function surfacesFor(scene: Json, geo: Json | null, geomId: string): Map<string, Surface> {
  const out = new Map<string, Surface>()
  for (const m of (scene?.scene?.modifiers ?? []) as Json[]) {
    if (!hasExtra(m, SURFACE_TYPE) || parentId(m) !== geomId) continue
    const groups = (m.groups ?? []) as string[]
    const surface = surfaceFrom(mergedChannels(m, scene, geo))
    for (const g of groups) if (typeof g === 'string') out.set(g, surface)
  }
  return out
}

/** Material channels of the same names, where a product stored them on the surface instead. */
function applyMaterialOverride(surface: Surface, ch: Map<string, Channel> | undefined): Surface {
  if (!ch) return surface
  const n = (name: string, fallback: number) => {
    const c = ch.get(norm(name))
    return typeof c?.value === 'number' ? c.value : fallback
  }
  const b = (name: string, fallback: boolean) => {
    const c = ch.get(norm(name))
    if (typeof c?.value === 'boolean') return c.value
    if (typeof c?.value === 'number') return c.value !== 0
    return fallback
  }
  return {
    visible: b('Visible in Simulation', surface.visible),
    friction: n('Friction', surface.friction),
    layer: n('Collision Layer', surface.layer),
    collide: b('Collide', surface.collide),
    selfCollide: b('Self Collide', surface.selfCollide),
    offset: n('Collision Offset', surface.offset),
    strength: n('Dynamics Strength', surface.strength),
    stretch: n('Stretch Stiffness', surface.stretch),
    shear: n('Shear Stiffness', surface.shear),
    bend: n('Bend Stiffness', surface.bend),
    buckling: n('Buckling Stiffness', surface.buckling),
    bucklingRatio: n('Buckling Ratio', surface.bucklingRatio),
    density: n('Density', surface.density),
    contraction: n('Contraction-Expansion Ratio', surface.contraction),
    damping: n('Damping', surface.damping),
  }
}

/**
 * Whether `nodeId` is a dForce object. Decided before the geometry cache so a dynamic mesh is
 * never the shared copy. Null when the node has no simulation modifier and no surface settings.
 */
export function simulationKind(scene: Json, geo: Json | null, nodeId: string, geomId: string): DforceKind | null {
  const node = nodeSim(scene, geo, nodeId, 0)
  if (node) return node.kind
  if (surfacesFor(scene, geo, geomId).size) return 'dynamic'
  return null
}

/**
 * Per-vertex settings for one geometry instance. `overrides` is the merged material channels of
 * each material group, when the surface was built. Null when the node is not a simulation object.
 */
export function buildDforce(scene: Json, geo: Json | null, nodeId: string, geomId: string, geometry: Json, overrides?: Map<string, Map<string, Channel>>): DforceData | null {
  const polys = rows(geometry?.polylist?.values)
  const nv = rows(geometry?.vertices?.values).count
  const groups = (geometry?.polygon_material_groups?.values ?? ['Default']) as string[]
  const node = nodeSim(scene, geo, nodeId, nv)
  const byGroup = surfacesFor(scene, geo, geomId)
  if (!node && !byGroup.size) return null
  const kind = node?.kind ?? 'dynamic'
  const perPoly: Surface[] = []
  for (let pi = 0; pi < polys.count; pi++) {
    const mi = cell(polys, pi, 1)
    const name = groups[mi] ?? groups[0] ?? 'Default'
    perPoly.push(applyMaterialOverride(byGroup.get(name) ?? { ...DEFAULT_SURFACE }, overrides?.get(name)))
  }
  const sum = {
    strength: new Float64Array(nv),
    stretch: new Float64Array(nv),
    shear: new Float64Array(nv),
    bend: new Float64Array(nv),
    buckling: new Float64Array(nv),
    bucklingRatio: new Float64Array(nv),
    density: new Float64Array(nv),
    contraction: new Float64Array(nv),
    damping: new Float64Array(nv),
    friction: new Float64Array(nv),
    offset: new Float64Array(nv),
    layer: new Float64Array(nv),
    self: new Float64Array(nv),
    visible: new Float64Array(nv),
    collide: new Float64Array(nv),
    n: new Int32Array(nv),
  }
  for (let pi = 0; pi < polys.count; pi++) {
    const s = perPoly[pi]
    const row = polys.start[pi]
    const end = polys.start[pi + 1]
    for (let k = row + 2; k < end; k++) {
      const v = polys.data[k]
      if (v < 0 || v >= nv) continue
      sum.n[v]++
      sum.strength[v] += s.strength
      sum.stretch[v] += s.stretch
      sum.shear[v] += s.shear
      sum.bend[v] += s.bend
      sum.buckling[v] += s.buckling
      sum.bucklingRatio[v] += s.bucklingRatio
      sum.density[v] += s.density
      sum.contraction[v] += s.contraction
      sum.damping[v] += s.damping
      sum.friction[v] += s.friction
      sum.offset[v] += s.offset
      sum.layer[v] += s.layer
      sum.self[v] += s.selfCollide ? 1 : 0
      sum.visible[v] = Math.max(sum.visible[v], s.visible ? 1 : 0)
      sum.collide[v] = Math.max(sum.collide[v], s.collide ? 1 : 0)
    }
  }
  const fill = (src: Float64Array, fallback: number) => {
    const a = new Float32Array(nv)
    for (let v = 0; v < nv; v++) a[v] = sum.n[v] ? src[v] / sum.n[v] : fallback
    return a
  }
  const influence = node?.influence ?? null
  const strength = fill(sum.strength, DEFAULT_SURFACE.strength)
  if (influence) for (let v = 0; v < nv; v++) strength[v] *= influence[v]
  const layer = new Int16Array(nv)
  const avgLayer = fill(sum.layer, DEFAULT_SURFACE.layer)
  for (let v = 0; v < nv; v++) layer[v] = Math.round(avgLayer[v])
  const self = new Uint8Array(nv)
  const vis = new Uint8Array(nv)
  const collide = new Uint8Array(nv)
  for (let v = 0; v < nv; v++) {
    self[v] = sum.n[v] ? (sum.self[v] / sum.n[v] >= 0.5 ? 1 : 0) : 1
    vis[v] = sum.n[v] ? (sum.visible[v] > 0 ? 1 : 0) : 1
    collide[v] = sum.n[v] ? (sum.collide[v] > 0 ? 1 : 0) : 1
  }
  const polyStart = new Int32Array(polys.count + 1)
  let cursor = 0
  for (let pi = 0; pi < polys.count; pi++) {
    cursor += polys.start[pi + 1] - polys.start[pi] - 2
    polyStart[pi + 1] = cursor
  }
  const polyVerts = new Int32Array(cursor)
  for (let pi = 0, at = 0; pi < polys.count; pi++) {
    const row = polys.start[pi] + 2
    const end = polys.start[pi + 1]
    for (let k = row; k < end; k++) polyVerts[at++] = polys.data[k]
  }
  return {
    kind,
    freeze: node?.freeze ?? false,
    visible: node?.visible ?? true,
    influence,
    strength,
    stretch: fill(sum.stretch, DEFAULT_SURFACE.stretch),
    shear: fill(sum.shear, DEFAULT_SURFACE.shear),
    bend: fill(sum.bend, DEFAULT_SURFACE.bend),
    buckling: fill(sum.buckling, DEFAULT_SURFACE.buckling),
    bucklingRatio: fill(sum.bucklingRatio, DEFAULT_SURFACE.bucklingRatio),
    density: fill(sum.density, DEFAULT_SURFACE.density),
    contraction: fill(sum.contraction, DEFAULT_SURFACE.contraction),
    damping: fill(sum.damping, DEFAULT_SURFACE.damping),
    friction: fill(sum.friction, DEFAULT_SURFACE.friction),
    offset: fill(sum.offset, DEFAULT_SURFACE.offset),
    layer,
    selfCollide: self,
    surfaceVisible: vis,
    surfaceCollide: collide,
    polyStart,
    polyVerts,
  }
}

/**
 * Whether the settings cover any polygons. Strand hair carries a simulation modifier on polylines
 * alone; the settle has no constraints for those, so it neither drapes nor collides with them.
 */
export function hasPolygons(d: DforceData): boolean {
  return d.polyStart.length > 1
}

/** A mesh the settle should drape, rather than only collide with. */
export function isSimulated(d: DforceData | undefined | null): boolean {
  return !!d && hasPolygons(d) && d.visible && !d.freeze && (d.kind === 'dynamic' || d.kind === 'addon')
}
