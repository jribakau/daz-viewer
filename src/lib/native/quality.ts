/**
 * What the scene is drawn without to fit GPU memory, from the renderer's topics: the textures it has
 * lowered for now (`memory`) and the worn items drawn with less for now (`wardrobe/<figure>`). The
 * viewport's badge and the Export dialog say it, so a final image never differs without saying so.
 */

export type ReducedQuality = {
  /** Textures below what Max texture size allows, and the long edge of the largest of them. */
  textures: { count: number; largest: number } | null
  /** Items shown with less than they have: what each is called, and what it is drawn with. */
  items: { label: string; reduced: string }[]
  /** Meshes that found no memory anywhere, and aren't in the image. */
  parked: number
  /** All of it in a sentence's words, for a tooltip or a warning. */
  text: string
}

type MemoryTopic = {
  lowered?: number
  largest?: number
  parked?: number
  spilledBytes?: number
  letGoHidden?: number
  settled?: number
  budgetBytes?: number
  usedBytes?: number
  geometryBytes?: number
  textureBytes?: number
  nextToGo?: string
}
type WardrobeTopic = { figure?: string; items?: Record<string, { label?: string; reduced?: string; visible?: boolean }> }
type SceneTopic = { props?: Record<string, unknown> }

/** Null when the scene is drawn with everything it has. */
export function reducedQuality(topics: ReadonlyMap<string, unknown>): ReducedQuality | null {
  const memory = topics.get('memory') as MemoryTopic | undefined
  const textures = memory?.lowered ? { count: memory.lowered, largest: memory.largest ?? 0 } : null
  const props = (topics.get('scene') as SceneTopic | undefined)?.props
  const items: ReducedQuality['items'] = []
  // by key: what reads this follows the wardrobe topics alone, not every dial's patch
  for (const topic of topics.keys()) {
    if (!topic.startsWith('wardrobe/')) continue
    const value = topics.get(topic)
    // a figure taken out of the scene leaves its last topic behind
    if (props && !(topic.slice('wardrobe/'.length) in props)) continue
    for (const item of Object.values((value as WardrobeTopic).items ?? {}))
      if (item.reduced && item.visible !== false) items.push({ label: item.label ?? 'An item', reduced: item.reduced })
  }
  const parked = memory?.parked ?? 0
  if (!textures && !items.length && !parked) return null
  const parts: string[] = []
  if (parked) parts.push(`${parked} ${parked === 1 ? 'mesh' : 'meshes'} not drawn`)
  if (textures) parts.push(`${textures.count} ${textures.count === 1 ? 'texture' : 'textures'} at ${textures.largest} pixels or less`)
  for (const i of items) parts.push(`${i.label} with ${i.reduced}`)
  return { textures, items, parked, text: parts.join('; ') }
}

export type GpuMemoryBar = {
  /** Each a share of the budget, 0 to 1, together at most 1. */
  geometry: number
  textures: number
  /** The frame's targets and what the driver holds for itself: all that isn't the scene. */
  rest: number
  /** In GB to one figure. */
  usedGb: number
  budgetGb: number
  /** Past the budget: what doesn't fit lies in system memory, and frames are slower. */
  over: boolean
  /** What is giving way, a line each. */
  lines: string[]
  /** What gives way next, in a few words; empty when nothing can. */
  next: string
}

/** The Render panel's bar; null until the renderer has said what it holds. */
export function gpuMemoryBar(topics: ReadonlyMap<string, unknown>): GpuMemoryBar | null {
  const m = topics.get('memory') as MemoryTopic | undefined
  if (!m?.budgetBytes) return null
  const budget = m.budgetBytes
  const used = m.usedBytes ?? 0
  const geometry = Math.min((m.geometryBytes ?? 0) / budget, 1)
  const textures = Math.min((m.textureBytes ?? 0) / budget, 1 - geometry)
  const rest = Math.max(Math.min(used / budget, 1) - geometry - textures, 0)
  const lines: string[] = []
  if (m.lowered) lines.push(`${m.lowered} ${m.lowered === 1 ? 'texture' : 'textures'} at ${m.largest ?? 0} pixels or less`)
  if (m.settled) lines.push(`${m.settled} ${m.settled === 1 ? 'item' : 'items'} settled: looks the same, and the first edit waits a moment`)
  if (m.letGoHidden) lines.push(`${m.letGoHidden} hidden ${m.letGoHidden === 1 ? 'item' : 'items'} let go of until shown`)
  const items = reducedQuality(topics)?.items.length ?? 0
  if (items) lines.push(`${items} ${items === 1 ? 'item' : 'items'} with less detail, until there is room`)
  const spilled = pastGpuMemory(topics)
  if (spilled) lines.push(`${spilled} GB in system memory, so frames are slower`)
  if (m.parked) lines.push(`${m.parked} ${m.parked === 1 ? 'mesh' : 'meshes'} not drawn: no memory anywhere`)
  return {
    geometry,
    textures,
    rest,
    usedGb: Math.round(used / 1e8) / 10,
    budgetGb: Math.round(budget / 1e8) / 10,
    over: used > budget,
    lines,
    next: m.nextToGo ?? '',
  }
}

/**
 * What of the scene lies in system memory, in GB to one figure, when anything does: the image is the
 * same and the frames slower, so it isn't a reduction. Null when all of it is on the GPU.
 */
export function pastGpuMemory(topics: ReadonlyMap<string, unknown>): number | null {
  const bytes = (topics.get('memory') as MemoryTopic | undefined)?.spilledBytes ?? 0
  return bytes > 0 ? Math.max(Math.round(bytes / 1e8) / 10, 0.1) : null
}
