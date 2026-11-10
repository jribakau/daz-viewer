// The renderer's "materials/<prop>" topic: a figure's or model's surfaces with the values the
// Material tab edits, and for a figure the eyes, skin and makeup it has on. Edits go back as
// `material.set`; another pair of eyes as `material.eyes` (native/eyes.ts), another skin or makeup as
// `material.skin` and `material.makeup` (native/skin.ts).

export interface MaterialValues {
  color: string
  roughness: number
  metalness: number
  opacity: number
  alphaMode: 'opaque' | 'cutout' | 'blend'
  doubleSided: boolean
  normalStrength?: number
  bumpStrength?: number
  /** Skin's micro-relief: its strength, where the surface has it (RTX's walked skin). */
  microDetail?: number
  /** A sweat layer's amount, 0..1, where the surface can take one (a figure's skin). */
  sweat?: number
  specular: number
  clearcoat: number
  clearcoatRoughness: number
  emissive: string
  emissiveIntensity: number
  /** The iris's average colour once recoloured ('#rrggbb', sRGB), baked into the texture; null leaves the iris as painted. */
  irisColor?: string | null
  /** How far the iris goes to `irisColor`, 0..1. */
  irisStrength?: number
  /** A multiply on the white of the eye; null leaves it. */
  scleraColor?: string | null
  /** The surface's average colour moved here ('#rrggbb', sRGB) with its detail kept (a hair's), baked into its map; null leaves it. */
  recolor?: string | null
  /** How far it goes to `recolor`, 0..1. */
  recolorStrength?: number
  /** A skin tone: the figure's body map's mean moved here, every skin surface by the same shift; null leaves it. */
  tone?: string | null
  /** How far it goes to `tone`, 0..1. */
  toneStrength?: number
  /** A makeup layer's colour once changed (a lipstick's), null as its preset made it. Only with `makeup`. */
  makeupColor?: string | null
  /** The makeup's weight, 0..1. Only with `makeup`. */
  makeupWeight?: number
  /** measured skin: how far light spreads under it, times human skin's; only on flesh under measured skin */
  scatterScale?: number
  /** KHR_materials_sheen's colour ('#rrggbb', sRGB); null is no sheen. Figures and models. */
  sheenColor?: string | null
  /** The sheen's roughness, 0..1 (0.5 unless edited). */
  sheenRoughness?: number
  // A figure surface's maps, as edits (protocol 8): a library path ("/Runtime/Textures/..."), "" for
  // no map in that slot, null for the surface's own.
  baseMap?: string | null
  opacityMap?: string | null
  normalMap?: string | null
  bumpMap?: string | null
  roughnessMap?: string | null
  /** Tiles across and down, times the surface's own tiling (1 unless edited). */
  uvScaleU?: number
  uvScaleV?: number
  /** Added to the maps' offset, in UV units (0 unless edited). */
  uvOffsetU?: number
  uvOffsetV?: number
  /** Degrees, counter-clockwise in UV space about the UV origin (0 unless edited). */
  uvRotation?: number
  /** A built-in fabric's weave laid over as a tiled normal and roughness detail (fabrics.ts); "" or null for none. */
  fabric?: string | null
  /** The weave's size, times its natural size (1 unless edited). */
  fabricScale?: number
  /** The weave's normal strength, 0..2 (1 unless edited). */
  fabricStrength?: number
  /** A named metal (materialLooks.ts METALS, protocol 42): its measured edge, and its colour where the colour is neither edited nor a map's; null for none. */
  metal?: string | null
}

/** A map a surface has, as the materials topic lists it. */
export interface TextureEntry {
  /** base, opacity, normal, bump, roughness, translucency, emission, detail, makeup (protocol 8). */
  slot?: string
  /** "Base colour", "Cutout", "Normal"... */
  label: string
  /** The file's name. */
  file: string
  /** The map in use after edits, a library path (its first layer for a layered map); "" when an edit removed it. */
  rel?: string
  /** The slot's map is an edit: replaced or removed. */
  edited?: boolean
}

/** What part of the eye a surface is. `baked` means a change to it cooks a texture, so it applies on release. */
export interface EyeFlags {
  iris: boolean
  sclera: boolean
  baked: boolean
}

/** The "selection" topic as the surface panels read it. */
export interface SurfaceSelection {
  prop?: string | null
  mesh?: number
  /** The surface a click hit ("m:3"). */
  surface?: string
}

export interface MaterialItem {
  name: string
  kind: string
  shader: string
  meshes: number[]
  textures: TextureEntry[]
  values: MaterialValues
  edited: string[]
  /** Its colour is in a bake, so a change to it cooks a texture and applies on release. */
  colorBaked?: boolean
  /** A refracting surface looked straight through: its colour can't be seen. */
  colorUnused?: boolean
  /** Strand hair: the path tracer shades the fibre, whose colour isn't the base colour. */
  fibre?: boolean
  /** Strand ribbons draw with it: seen from both sides whatever it says. */
  ribbon?: boolean
  /** What the clearcoat values move: the file's top coat ("coat"), the sharper dual lobe ("tight"), or neither (""): a change adds a coat. */
  coatRole?: string
  /** The values that multiply a map, whose number is a factor. */
  mapped?: string[]
  /** The shader preset chosen for it (`material.shader`): a whole one, null for none, and the options over it. Null or absent when none is on; `edited` lists "shaderPreset" then. */
  shaderPreset?: { rel: string | null; options: string[] } | null
  /** Only on the surfaces of a figure's eyes. */
  eye?: EyeFlags
  /** Only on a surface with a PBRSkin makeup layer; `mapped`: a map gives it its shape. */
  makeup?: { mapped: boolean }
}

/**
 * The eyes a figure has on, published for every figure. A patch drops null keys, so read `rel` and
 * `preset` as `?? null`.
 */
export interface EyesState {
  /** The eye preset chosen in the Material tab (a library path); null is the character's own. */
  rel: string | null
  /** A material preset that set the eyes along with other surfaces (a character's skin), when that came last. */
  preset: string | null
  /** The presets the character's add-ons applied at load: what "Character's own" is. */
  own: string[]
  /** False while the add-ons (Genesis 9's eyes among them) are still going on. */
  ready: boolean
  /** The ids of the eye surfaces; empty for a figure without eyes. */
  surfaces: string[]
}

/** A tattoo on a figure's skin. */
export interface TattooInfo {
  rel: string
  on: boolean
  /** How much of it shows, 0..1. */
  opacity: number
  /** A layered image preset, which can fade; another kind of preset can't. */
  layered: boolean
}

/** The skin and makeup a figure has on, as `EyesState` (read the paths as `?? null`). */
export interface SkinState {
  /** The skin preset chosen in the Material tab; null is the character's own. */
  rel: string | null
  /** A material preset that set the skin along with other surfaces, when that came last. */
  preset: string | null
  /** The makeup chosen over it; null is the skin's own. */
  makeup: string | null
  /** The tattoos on it, bottom up, each its own to hide, fade or take off. */
  tattoos?: TattooInfo[]
  ready: boolean
  /** The surfaces a skin or makeup preset may change: the character's, not its eyes or what it wears. */
  surfaces: string[]
}

/** A worn item as the wardrobe topic has it ("wardrobe/<prop>".items["i:N"]). */
export interface WornItemInfo {
  label?: string
  /** Clothing, Hair, Anatomy, Prop. */
  kind?: string
  rel?: string
  visible?: boolean
  /** Its scene meshes, as a material item lists its own: the surfaces on them are this item's. */
  meshes?: number[]
  /** The colour preset on it (a library path), null for its own; absent, it is as it was worn. */
  color?: string | null
  /** That colour is the installed Iray preset a 3Delight-era item took as it went on, not one chosen. */
  colorAuto?: boolean
  /** It came with the figure's own file. */
  own?: boolean
  /** dForce on this item: whether it has polygons to simulate, whether its file brings settings, whether it drapes now, the dynamics strength set (1 is the file's), and the strength past which nothing changes. */
  cloth?: { able: boolean; native: boolean; on: boolean; strength: number; loosest?: number; strands?: boolean; volume?: number }
  /** Whether the collider keeps it off the body, which is what can make it tighter. */
  collision?: boolean
  /** How skin tight it is, 0 as it was made to 1 on the skin. */
  tight?: number
  /** Made for another generation and refitted: `by` which path ('' for an item made for this figure), whether the common layer can fit it (`able`: there is a choice), and whether it was asked to (`common`). */
  fit?: { by: '' | 'old' | 'common'; able: boolean; common: boolean }
  /** What it came in without to fit GPU memory ("half its strands"); empty: all of it. */
  reduced?: string
  /** Short of GPU memory, its textures come down only when nothing else can. */
  keepFull?: boolean
}

export interface WardrobeTopic {
  figure?: string
  items?: Record<string, WornItemInfo>
}

export interface MaterialsTopic {
  /** The prop the surfaces are on. */
  figure?: string
  items?: Record<string, MaterialItem>
  eyes?: EyesState
  skin?: SkinState
}
