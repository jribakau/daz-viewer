/**
 * What the scene is drawn without to fit GPU memory, from the renderer's topics: the textures it has
 * lowered for now (`memory`) and the worn items that came in reduced (`wardrobe/<figure>`). The
 * viewport's badge and the Export dialog say it, so a final image never differs without saying so.
 */

export type ReducedQuality = {
  /** Textures below what Max texture size allows, and the long edge of the largest of them. */
  textures: { count: number; largest: number } | null
  /** Items shown with less than they have: what each is called, and what it came in with. */
  items: { label: string; reduced: string }[]
  /** Meshes that found no memory anywhere, and aren't in the image. */
  parked: number
  /** All of it in a sentence's words, for a tooltip or a warning. */
  text: string
}

type MemoryTopic = { lowered?: number; largest?: number; parked?: number; spilledBytes?: number }
type WardrobeTopic = { figure?: string; items?: Record<string, { label?: string; reduced?: string; visible?: boolean }> }
type SceneTopic = { props?: Record<string, unknown> }

/** Null when the scene is drawn with everything it has. */
export function reducedQuality(topics: Record<string, unknown>): ReducedQuality | null {
  const memory = topics.memory as MemoryTopic | undefined
  const textures = memory?.lowered ? { count: memory.lowered, largest: memory.largest ?? 0 } : null
  const props = (topics.scene as SceneTopic | undefined)?.props
  const items: ReducedQuality['items'] = []
  for (const [topic, value] of Object.entries(topics)) {
    if (!topic.startsWith('wardrobe/')) continue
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

/**
 * What of the scene lies in system memory, in GB to one figure, when anything does: the image is the
 * same and the frames slower, so it isn't a reduction. Null when all of it is on the GPU.
 */
export function pastGpuMemory(topics: Record<string, unknown>): number | null {
  const bytes = (topics.memory as MemoryTopic | undefined)?.spilledBytes ?? 0
  return bytes > 0 ? Math.max(Math.round(bytes / 1e8) / 10, 0.1) : null
}
