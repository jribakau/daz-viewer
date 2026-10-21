// Genesis 9 figures leave their eyes, mouth, eyelashes and tear to a post-load script: DAZ
// Studio's Character Addon Loader reads a list from the scene file, loads each add-on onto the
// figure and applies its material preset. The viewer does the same from that list.

/** One add-on: the file that loads it, its DSON node name, and the presets applied to it after. */
export interface PostLoadAddon {
  /** The add-on's figure node, e.g. Genesis9Eyes: a file that already has it doesn't load it again. */
  name: string
  /** Library-relative path of the .duf that loads it. */
  file: string
  /** Library-relative paths of the presets applied once it's on. */
  presets: string[]
}

type Json = Record<string, unknown>

const rel = (p: string) => p.replace(/\\/g, '/').replace(/^\/+/, '')

/** The add-ons a scene file's Character Addon Loader script lists, in its order. */
export function postLoadAddons(doc: unknown): PostLoadAddon[] {
  const extra = ((doc as Json)?.scene as Json | undefined)?.extra
  if (!Array.isArray(extra)) return []
  const out: PostLoadAddon[] = []
  for (const e of extra as Json[]) {
    if (e?.type !== 'scene_post_load_script') continue
    const addons = ((e.settings as Json | undefined)?.PostLoadAddons as Json | undefined)?.value
    if (!addons || typeof addons !== 'object') continue
    for (const a of Object.values(addons as Record<string, Json>)) {
      const v = a?.value as Json | undefined
      if (typeof v?.AssetFile !== 'string') continue
      const presets = Object.values(((v.Presets as Json | undefined)?.value ?? {}) as Record<string, Json>)
        .map((p) => (p?.value as Json | undefined)?.PresetFile)
        .filter((f): f is string => typeof f === 'string' && f.length > 0)
        .map(rel)
      out.push({ name: typeof v.AssetName === 'string' ? v.AssetName : '', file: rel(v.AssetFile), presets })
    }
  }
  return out
}
