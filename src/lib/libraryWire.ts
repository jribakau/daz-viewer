// What the Library tells the renderer about a file it opens, and what a card says its click does.
// The renderer reads a DAZ object's kind from the file and its folder (protocol 45); the Library's
// own reading of the product (its content type, its tab) sharpens a prop into a set, a vehicle or a
// creature that the file alone doesn't name.

import type { AssetKind } from './libraryKinds'
import type { DazKind } from './native/props'

/** The kind to send with a load: undefined for a file that isn't an object of its own (clothing, a preset) or reads as a plain prop. */
export function wireKind(kind: AssetKind, sub: string, rel: string): DazKind | undefined {
  const top = rel.replace(/\\/g, '/').replace(/^\/+/, '').split('/')[0]?.toLowerCase() ?? ''
  if (kind === 'characters') return 'character'
  if (kind === 'scene') return sub === 'Environments' || sub === 'Scenes' ? 'set' : undefined
  if (kind !== 'props') return undefined
  if (sub === 'Sets') return 'set'
  if (top === 'animals') return 'creature'
  if (top === 'vehicles') return 'vehicle'
  if (top === 'environments' || top === 'scenes') return 'set'
  return undefined
}

/** A card's verb: a character, a prop or a set is added to the scene, clothing is worn, a preset applied. */
export function addVerb(item: { kind: AssetKind; sub: string; role: 'piece' | 'preset' }): 'Add' | 'Wear' | 'Apply' {
  if (item.kind === 'characters' || item.kind === 'props') return 'Add'
  if (item.kind === 'scene') return item.sub === 'Environments' || item.sub === 'Scenes' ? 'Add' : 'Apply'
  return item.role === 'piece' ? 'Wear' : 'Apply'
}
