// The sidebar's tabs: what each is, when it is offered, and the count it shows. The sidebar's rail,
// the command palette and the app's start (the tab it was on) all read this.

import { app, type Tab } from './app.svelte'
import { native } from './native.svelte'
import { garments } from '../garments'
import type { WardrobeTopic } from '../native/materials'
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
  { id: 'material', label: 'Material', icon: 'sphere', title: "Surfaces: skin, eyes, hair and a model's materials" },
  { id: 'clothes', label: 'Clothes', icon: 'shirt', title: 'What the figure wears: colours, maps, tiling and fabric' },
  { id: 'morphs', label: 'Morphs', icon: 'sliders', title: "The figure's shape dials" },
  { id: 'pose', label: 'Pose', icon: 'pose', title: 'Bone by bone, and pose presets' },
  { id: 'animation', label: 'Anim', icon: 'film', title: "The scene's animation clips" },
  { id: 'lighting', label: 'Light', icon: 'sun', title: 'What lights the scene: presets, the environment, the sun, the background and ground', world: true },
  { id: 'view', label: 'View', icon: 'viewfinder', title: 'How the camera sees it: the view, lens, exposure, colour and display', world: true },
  { id: 'render', label: 'Render', icon: 'sparkles', title: 'Real-time and RTX quality, geometry, textures, the library', world: true },
]

export const isTab = (id: unknown): id is Tab => TABS.some((t) => t.id === id)

/** Clips in the scene (an imported glTF's). */
export function clipCount(): number {
  return Object.keys((native.topics.animation as { clips?: object } | undefined)?.clips ?? {}).length
}

/** Garments the figure the panels are for wears. */
export function garmentCount(): number {
  return garments(native.propTopic<WardrobeTopic>('wardrobe/')?.items).length
}

/** Morph dials of the figure the panels are for. */
export function morphCount(): number {
  const channels = native.propTopic<{ channels?: Record<string, { helper?: boolean }> }>('morphs/')?.channels
  return channels ? Object.values(channels).filter((c) => !c.helper).length : 0
}

/** Whether a tab is offered now: Pose for a posable figure, Anim with clips, Clothes while a garment is worn. */
export function tabAvailable(id: Tab): boolean {
  if (id === 'pose') return native.anyPosable
  if (id === 'animation') return clipCount() > 0
  if (id === 'clothes') return garmentCount() > 0
  return true
}

/** The count a tab shows, or 0 for none. */
export function tabCount(id: Tab): number {
  if (id === 'morphs') return morphCount()
  if (id === 'animation') return clipCount()
  if (id === 'clothes') return garmentCount()
  return 0
}

/** A tab the person chose: shown, and the one the app opens on next time. */
export function selectTab(id: Tab) {
  app.tab = id
  if (app.settings.sidebarTab !== id) app.updateSettings({ sidebarTab: id })
}
