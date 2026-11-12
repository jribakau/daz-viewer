// The sidebar's tabs: what each is, when it is offered, and the count it shows. The sidebar's rail,
// the command palette and the app's start (the tab it was on) all read this.

import { app, type Tab } from './app.svelte'
import { native } from './native.svelte'
import { wardrobeCount } from '../wardrobe'
import { wornShelves } from '../wornSurfaces'
import type { WardrobeTopic } from '../native/materials'
import { isBody } from '../native/props'
import type { IconName } from '../ui/icons'

export interface TabDef {
  id: Tab
  label: string
  icon: IconName
  title: string
  /** About the world rather than a prop: listed after a divider. */
  world?: boolean
}

export const TABS: readonly TabDef[] = [
  { id: 'scene', label: 'Scene', icon: 'layers', title: 'The props in the scene, where they stand and their settings' },
  { id: 'material', label: 'Material', icon: 'sphere', title: "Surfaces: a figure's skin, eyes, makeup, brows and lashes, and a model's materials" },
  // its id is still "clothes", as saved settings have it
  { id: 'clothes', label: 'Wardrobe', icon: 'shirt', title: 'What the figure has on: hair, clothing and props, their colours, fit, surfaces and maps' },
  { id: 'morphs', label: 'Morphs', icon: 'sliders', title: "The figure's shape dials" },
  { id: 'pose', label: 'Pose', icon: 'pose', title: 'Bone by bone, and pose presets' },
  { id: 'physics', label: 'Physics', icon: 'atom', title: 'What moves by itself: Physics mode, cloth, soft flesh and body contact' },
  { id: 'animation', label: 'Anim', icon: 'film', title: "The scene's animation: a model's clips, or a DAZ animation played on a figure" },
  { id: 'lighting', label: 'Light', icon: 'sun', title: 'What lights the scene: presets, the environment, the sun, the background and ground', world: true },
  { id: 'world', label: 'World', icon: 'hills', title: 'The land round the scene: a meadow or a forest out to the horizon, its plants, air and wind', world: true },
  { id: 'view', label: 'Camera', icon: 'camera', title: 'The camera you look through: its lens, exposure and colour', world: true },
  { id: 'render', label: 'Render', icon: 'sparkles', title: 'RTX quality, detail, GPU memory', world: true },
]

export const isTab = (id: unknown): id is Tab => TABS.some((t) => t.id === id)

/** Clips in the scene: an imported glTF's, and DAZ animations opened onto figures. */
export function clipCount(): number {
  return Object.keys((native.topics.get('animation') as { clips?: object } | undefined)?.clips ?? {}).length
}

/** What the body the panels are for has on: hair, clothing and props, as the Wardrobe's rows. */
export function wardrobeRows(): number {
  return wardrobeCount(wornShelves(native.propTopic<WardrobeTopic>('wardrobe/')?.items))
}

/** Morph dials of the figure the panels are for. */
export function morphCount(): number {
  const channels = native.propTopic<{ channels?: Record<string, { helper?: boolean }> }>('morphs/')?.channels
  return channels ? Object.values(channels).filter((c) => !c.helper).length : 0
}

/**
 * Whether a tab is offered now: Pose for something posable, Anim with clips or something to animate,
 * Morphs for something with dials, the Wardrobe and Physics for a body (a character or a creature):
 * a set, a car or a chair brings neither.
 */
export function tabAvailable(id: Tab): boolean {
  if (id === 'pose') return native.anyPosable
  if (id === 'animation') return clipCount() > 0 || native.anyPosable
  if (id === 'morphs') return native.props.some((p) => p.morphs)
  if (id === 'clothes' || id === 'physics') return native.props.some(isBody)
  return true
}

/** The count a tab shows, or 0 for none. */
export function tabCount(id: Tab): number {
  if (id === 'morphs') return morphCount()
  if (id === 'animation') return clipCount()
  if (id === 'clothes') return wardrobeRows()
  return 0
}

/** A tab the person chose: shown, and the one the app opens on next time. */
export function selectTab(id: Tab) {
  app.tab = id
  if (app.settings.sidebarTab !== id) app.updateSettings({ sidebarTab: id })
}
