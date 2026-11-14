// Light and shadow linking (renderer protocol 77): what a lamp lights, and what casts its shadows.
// Each is a mode (everything, only the props listed, or all but them) and a list of prop ids, on the
// lamp's `light` (prop.set). A listed prop counts with what rides on it, a group with its members.
import { hasSurfaces, type PropInfo, type PropLight } from './props'

export type LinkMode = 'all' | 'only' | 'except'

export const LINK_MODES: { value: LinkMode; label: string }[] = [
  { value: 'all', label: 'Everything' },
  { value: 'only', label: 'Only…' },
  { value: 'except', label: 'All but…' },
]

/** What a lamp's link can list: whatever takes up room, and groups. Never the lamp itself. */
export function linkable(props: readonly PropInfo[], lamp: string): PropInfo[] {
  return props.filter((p) => p.id !== lamp && (hasSurfaces(p.kind) || p.kind === 'group'))
}

/** `ids` with `id` taken out if it is there, added if not. */
export function toggled(ids: readonly string[] | undefined, id: string): string[] {
  const list = ids ?? []
  return list.includes(id) ? list.filter((i) => i !== id) : [...list, id]
}

/** A light without its link lists: how a scene file's lamp is made, before the props its lists name
 *  have their ids in this scene. Its modes stay. */
export function withoutLinkLists(light: PropLight): PropLight {
  const { litProps: _lit, shadowProps: _shadow, ...rest } = light
  return rest
}

/** A scene file's link lists as this scene's ids (`ids`: the file's id to the scene's), the props
 *  that did not load left out. Null when the light lists nothing. */
export function remappedLinkLists(light: PropLight, ids: ReadonlyMap<string, string>): Pick<PropLight, 'litProps' | 'shadowProps'> | null {
  const map = (list: readonly string[] | undefined) => (list ?? []).map((id) => ids.get(id)).filter((id): id is string => !!id)
  if (!light.litProps?.length && !light.shadowProps?.length) return null
  return { litProps: map(light.litProps), shadowProps: map(light.shadowProps) }
}
