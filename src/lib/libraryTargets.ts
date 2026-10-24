// What a library file points at, from what the whole file says (metadata.rs body facts): the item
// folders of the assets it refers to, whether it targets the base figure, and for a material
// preset the surfaces it sets. A color and the piece it recolors refer to the same item folder
// (the piece to its geometry, the color to that item's UV set), which links them without
// matching names. Pure data in, pure data out.

import type { DufFacts } from './ipc'

/** Part of the base figure an asset folder is, or null when it is an item of its own. */
export type FigurePart = 'figure' | 'eyes' | 'lashes' | 'mouth' | 'tear'

/**
 * The base figure's own folders: `data/DAZ 3D/Genesis 9/Base`, `Genesis 8/Female 8_1`,
 * `Genesis/Base`, and its parts (`Genesis 9/Genesis 9 Eyes`, `Genesis 8/Female Eyelashes`).
 * Starter Essentials clothing under `data/DAZ 3D/Genesis 9 Starter Essentials/` is an item.
 */
export function figurePart(ref: string): FigurePart | null {
  const parts = ref.toLowerCase().replace(/\\/g, '/').split('/')
  if (parts[0] !== 'data' || parts[1] !== 'daz 3d' || !/^genesis(?: \d+(?:\.\d)?)?$/.test(parts[2] ?? '') || parts.length < 5) return null
  const folder = parts[3] ?? ''
  if (/^(?:base|female|male)(?: 8_1)?$/.test(folder)) return 'figure'
  const part = /^(?:genesis \d+ |female |male )(eyes|eyelashes|mouth|tear)$/.exec(folder)?.[1]
  if (part === 'eyes') return 'eyes'
  if (part === 'eyelashes') return 'lashes'
  if (part === 'mouth') return 'mouth'
  if (part === 'tear') return 'tear'
  return null
}

const ASSET_SUBFOLDER = /\/(?:uv sets|morphs|tools|projection templates)(?:\/|$)/

/** DAZ's shaders (`data/DAZ 3D/Built-in Content/Daz Iray PBRSkin/PBRSkin.dsf`): what a material uses, not what it recolors. */
const SHADER = /^data\/daz 3d\/(?:built-in content|shaders?)\//

/** The folder of the item an asset belongs to: its geometry's folder, or the folder above its UV sets and morphs. */
export function itemFolder(ref: string): string {
  const l = ref.toLowerCase().replace(/\\/g, '/')
  const m = ASSET_SUBFOLDER.exec(l)
  if (m) return l.slice(0, m.index)
  const at = l.lastIndexOf('/')
  return at < 0 ? l : l.slice(0, at)
}

export interface Target {
  /** Item folders of the assets it refers to, outside the base figure, most referred to first. */
  folders: string[]
  /** It refers to the base figure or one of its parts, and to nothing else. */
  figureOnly: boolean
  /** The figure parts it refers to. */
  parts: FigurePart[]
}

export function targetOf(duf: DufFacts | undefined): Target {
  const folders: string[] = []
  const parts: FigurePart[] = []
  for (const ref of duf?.refs ?? []) {
    if (!ref.toLowerCase().endsWith('.dsf')) continue
    if (SHADER.test(ref.toLowerCase())) continue
    const part = figurePart(ref)
    if (part) {
      if (!parts.includes(part)) parts.push(part)
      continue
    }
    const folder = itemFolder(ref)
    if (!folders.includes(folder)) folders.push(folder)
  }
  return { folders, figureOnly: parts.length > 0 && folders.length === 0, parts }
}

/** "5_Iris", "3_SkinArm" and "EyeMoisture Left" are "iris", "skinarm" and "eyemoistureleft". */
const surface = (s: string) => s.toLowerCase().replace(/^\d+_/, '').replace(/[\s_]+/g, '')

const NAILS = new Set(['fingernails', 'toenails', 'fingernail', 'toenail'])
const LIPS = new Set(['lips', 'lip'])
const MOUTH = new Set(['teeth', 'gums', 'tongue', 'innermouth', 'mouth', 'mouthcavity'])
const EYES = new Set(['irises', 'iris', 'pupils', 'pupil', 'sclera', 'cornea', 'eyemoisture', 'eyemoistureleft', 'eyemoistureright', 'lacrimal', 'lacrimals', 'eyesocket', 'eyereflection', 'eyes', 'eyeleft', 'eyeright', 'tear', 'tears'])
const LASHES = new Set(['eyelashes', 'eyelash'])
const BROWS = new Set(['eyebrows', 'eyebrow'])
/** Skin surfaces that only the figure has. */
const SKIN_ONLY = new Set(['face', 'skinface', 'ears', 'nostrils', 'nostril', 'skintorso', 'skinneck', 'skinhip', 'skinhead', 'skinarm', 'skinforearm', 'skinleg', 'skinfoot', 'skinhand', 'nipple', 'nipples', 'genitalia'])
/** Figure surfaces a garment may also have ("Body", "Legs"). */
const SKIN_SHARED = new Set(['body', 'head', 'arms', 'legs', 'torso', 'neck', 'hips', 'feet', 'hands', 'forearms', 'shoulders'])

const DISTINCT = [NAILS, LIPS, MOUTH, EYES, LASHES, BROWS, SKIN_ONLY]

/** The figure surfaces a preset sets, when it sets nothing else. */
function figureSurfaces(surfaces: string[]): string[] | null {
  const list = surfaces.map(surface).filter(Boolean)
  if (!list.length) return null
  const figure = (s: string) => SKIN_SHARED.has(s) || DISTINCT.some((set) => set.has(s))
  return list.every(figure) ? list : null
}

/**
 * The Skin chip of a material preset that recolors the figure, or '' when it recolors something
 * else. It must set only figure surfaces, refer to no item of its own, and either refer to the
 * figure or set a surface no garment has (nails, irises, lips).
 */
export function figureMaterialSub(duf: DufFacts | undefined): string {
  const target = targetOf(duf)
  if (target.folders.length) return ''
  // a hierarchical preset for the figure's lashes or eyes names nodes, not surfaces
  if (!duf?.surfaces?.length && target.figureOnly) {
    const part = target.parts.find((p) => p !== 'figure')
    return part === 'lashes' ? 'Eyelashes' : part === 'mouth' ? 'Mouth' : part ? 'Eyes' : 'Skin'
  }
  const list = figureSurfaces(duf?.surfaces ?? [])
  if (!list) return ''
  const distinct = list.some((s) => DISTINCT.some((set) => set.has(s)))
  if (!target.figureOnly && !distinct) return ''
  const all = (set: Set<string>) => list.every((s) => set.has(s))
  if (all(NAILS)) return 'Nails'
  if (all(LIPS)) return 'Lips'
  if (all(MOUTH)) return 'Mouth'
  if (all(LASHES)) return 'Eyelashes'
  if (all(BROWS)) return 'Eyebrows'
  if (all(EYES) || (target.parts.length === 1 && target.parts[0] === 'eyes')) return 'Eyes'
  return 'Skin'
}
