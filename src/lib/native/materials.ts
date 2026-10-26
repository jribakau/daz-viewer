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
}

/** What part of the eye a surface is. `baked` means a change to it cooks a texture, so it applies on release. */
export interface EyeFlags {
  iris: boolean
  sclera: boolean
  baked: boolean
}

export interface MaterialItem {
  name: string
  kind: string
  shader: string
  meshes: number[]
  textures: { label: string; file: string }[]
  values: MaterialValues
  edited: string[]
  translucency?: number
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

/** The skin and makeup a figure has on, as `EyesState` (read the paths as `?? null`). */
export interface SkinState {
  /** The skin preset chosen in the Material tab; null is the character's own. */
  rel: string | null
  /** A material preset that set the skin along with other surfaces, when that came last. */
  preset: string | null
  /** The makeup chosen over it; null is the skin's own. */
  makeup: string | null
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
