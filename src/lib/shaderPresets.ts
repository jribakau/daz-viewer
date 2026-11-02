// A surface's shader in the Wardrobe and Material tabs: which of the library's shader presets (DAZ's
// metals, glass and car paint, a fabric pack's) can go on any surface, by the folder they came in. Each
// goes on through `material.shader`; the renderer says what is on in the surface's `shaderPreset`.
// Pure, so the tests can run it without the renderer or the library store.

import { fileTitle, relKey, type CurrentEyes, type EyeGroup, type EyeTile } from './eyes'
import { displayName, type FileInfo } from './libraryKinds'
import type { Item } from './libraryProducts'
import type { MaterialItem } from './native/materials'

export type ShaderFile = Pick<FileInfo, 'rel' | 'name' | 'meta' | 'dufType' | 'duf'> & { thumb: string | null }

const FOLDER = 'shader presets/'
// Installed with DAZ Studio, and no use here. These set no values: they only switch the shader. Those
// name a shader of their own (an MDL brick, a 3Delight shader, a toon) that the lowering can't read.
const NOT_DRAWN = /^shader presets\/(age of armour|ds defaults|filatoon|shader mixer|omnifreaker)\/|^shader presets\/iray\/(nvidia mdl examples|daz pbrskin|daz volume|omnisurface)\/|\/4-layer uber pbr mdl\.duf$/

/** A preset for whatever surfaces are selected, by its type or the folder it is in. One made for an item is that item's colour (libraryKinds.ts). */
export function isShaderPreset(file: ShaderFile): boolean {
  const rel = relKey(file.rel)
  const compat = file.meta?.compatibilities ?? []
  if (compat.length > 0 && !compat.some((c) => c.toLowerCase().trim() === '/anysurface')) return false
  const type = (file.dufType ?? file.duf?.ty ?? '').toLowerCase()
  if (type === 'wearable' || type === 'scene') return false
  return rel.startsWith(FOLDER) || type === 'preset_shader' || (file.meta?.contentType ?? '').toLowerCase().startsWith('preset/shader')
}

/** A shader preset the renderer can draw. A "!" names a product's bare shader, with nothing set. */
export const isDrawnShader = (file: ShaderFile) => isShaderPreset(file) && !NOT_DRAWN.test(relKey(file.rel)) && !file.name.startsWith('!')

/** A library item that goes through `chooseShader` rather than a plain load: the Library lists shader presets under Utilities. */
export const isShaderItem = (item: Pick<Item, 'isUtility' | 'files'> | undefined | null) => !!item?.isUtility && item.files.length > 0 && item.files.every((f) => relKey(f.file).startsWith(FOLDER))

/** The folder a shader preset came in, as a heading: under the vendor, a pack and the options in it. */
function folderTitle(rel: string): string {
  const parts = rel.replace(/\\/g, '/').split('/').slice(0, -1)
  const inFolder = parts[0]?.toLowerCase() === FOLDER.slice(0, -1) ? parts.slice(1) : parts.slice(-2)
  return (inFolder.length > 1 ? inFolder.slice(1) : inFolder).join(' · ') || 'Shaders'
}

// DAZ's own go first: its metals, glass and plastics suit anything
const FIRST = 'DAZ Uber'

/** The shaders that can go on a surface, by folder, DAZ's own first. */
export function shaderGroups(files: ShaderFile[]): EyeGroup[] {
  const groups = new Map<string, EyeTile[]>()
  for (const f of files) {
    if (!isDrawnShader(f)) continue
    const product = folderTitle(f.rel)
    const name = displayName(f.name)
    const tiles = groups.get(product) ?? []
    tiles.push({ key: relKey(f.rel), name, rel: f.rel, thumb: f.thumb, product, haystack: `${name} ${product}`.toLowerCase(), marked: true })
    groups.set(product, tiles)
  }
  return [...groups.entries()]
    .sort(([a], [b]) => (a === FIRST ? -1 : b === FIRST ? 1 : a.localeCompare(b)))
    .map(([product, tiles]) => ({ key: product, product, tiles: tiles.sort((a, b) => a.name.localeCompare(b.name)) }))
}

/** What a surface's chooser shows: the shader on it with the options over it, or the surface as it came. */
export function currentShader(chosen: MaterialItem['shaderPreset'], groups: EyeGroup[]): CurrentEyes {
  const options = chosen?.options ?? []
  const rel = chosen?.rel ?? options[0] ?? null
  if (!rel) return { own: true, name: 'As it came', thumb: null, product: null, rel: null }
  const tileOf = (of: string) => groups.flatMap((g) => g.tiles).find((t) => t.key === relKey(of))
  const nameOf = (of: string) => tileOf(of)?.name ?? fileTitle(of)
  const tile = tileOf(rel)
  const over = options.filter((o) => relKey(o) !== relKey(rel)).map(nameOf)
  return { own: false, name: nameOf(rel), thumb: tile?.thumb ?? null, product: [tile?.product, ...over].filter(Boolean).join(' · ') || null, rel }
}

/** The tiles pressed besides the shader: the options over it. */
export const shaderOptions = (chosen: MaterialItem['shaderPreset']) => (chosen?.options ?? []).map(relKey)
