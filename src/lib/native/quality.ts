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
  /** All of it in a sentence's words, for a tooltip or a warning. */
  text: string
}

type MemoryTopic = { lowered?: number; largest?: number }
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
  if (!textures && !items.length) return null
  const parts: string[] = []
  if (textures) parts.push(`${textures.count} ${textures.count === 1 ? 'texture' : 'textures'} at ${textures.largest} pixels or less`)
  for (const i of items) parts.push(`${i.label} with ${i.reduced}`)
  return { textures, items, text: parts.join('; ') }
}
