// A garment's maps in the Wardrobe tab: picking an image on disk for a slot (the folder is
// remembered), making it a library path (the Rust shell copies a file from outside the content
// folders into the assets library) and putting it on the surfaces with `material.set`; and the
// thumbnails and sizes of the maps a surface has, read through the content folders' union root.

import { open } from '@tauri-apps/plugin-dialog'
import { app } from '../state/app.svelte'
import { native } from '../state/native.svelte'
import { contentDirs } from '../actions'
import { ensureFabrics, FolderSource, imagesInfo, importTexture, splitPath, type ImageInfo } from '../ipc'
import { relKey } from '../eyes'
import { TEXTURE_EXTENSIONS, type TextureSlot } from '../textureSlots'

/** The side of a map's thumbnail: a 48 px tile at twice the pixels. */
export const MAP_THUMB = 96

// The content folders as one root, as native.applySettings mounts them: the same folder list gives
// the same id, so it is mounted once per list.
let library: { key: string; source: Promise<FolderSource> } | null = null

/** The content folders' union root; null when there are none. */
export async function librarySource(): Promise<FolderSource | null> {
  const dirs = await contentDirs()
  if (!dirs.length) return null
  const key = dirs.join('\n').toLowerCase()
  if (library?.key !== key) library = { key, source: FolderSource.mountAll(dirs) }
  const mine = library
  try {
    return await mine.source
  } catch (e) {
    // a failed mount is tried again next time
    if (library === mine) library = null
    throw e
  }
}

/** Asks for an image for a slot; its absolute path, or null when nothing was picked. */
export async function pickTexture(slot: TextureSlot): Promise<string | null> {
  const picked = await open({
    multiple: false,
    title: `Choose a ${slot.label.toLowerCase()} map`,
    defaultPath: app.settings.lastTextureDir ?? undefined,
    filters: [{ name: 'Images', extensions: TEXTURE_EXTENSIONS }],
  })
  if (typeof picked !== 'string') return null
  app.updateSettings({ lastTextureDir: splitPath(picked).dir })
  return picked.replace(/\\/g, '/')
}

/**
 * Sets a slot's map on surfaces `ids` of `prop`: a library path, '' for none, null for the surface's
 * own. Resolves true once the renderer took it; false, with a notice saying why, when it refused.
 */
export async function setMap(prop: string, ids: string[], slot: TextureSlot, rel: string | null): Promise<boolean> {
  if (!ids.length) return false
  try {
    const answer = await native.cmd<{ job?: unknown } | null>('material.set', { prop, material: ids, values: { [slot.value]: rel } })
    if (answer?.job !== undefined) await native.waitJob(answer.job)
    return true
  } catch (e) {
    const what = rel === null ? 'restore' : rel === '' ? 'remove' : 'change'
    app.notify(`Could not ${what} the ${slot.label.toLowerCase()} map: ${(e as Error).message ?? e}`, 'error', 8000)
    return false
  }
}

/**
 * Replaces a slot's map with an image the user picks: copied into the library when it is not in a
 * content folder, then set. False when nothing was picked or it failed (with a notice).
 */
export async function replaceMap(prop: string, ids: string[], slot: TextureSlot): Promise<boolean> {
  const path = await pickTexture(slot)
  if (!path) return false
  let rel: string
  try {
    const root = await librarySource()
    rel = await importTexture(path, root?.rootId)
  } catch (e) {
    app.notify(`Could not use ${splitPath(path).name}: ${(e as Error).message ?? e}`, 'error', 8000)
    return false
  }
  return setMap(prop, ids, slot, rel)
}

/** A rel as a path: the topic's rels are percent-encoded as DSON writes them ("My%20Shop"), and url() encodes. */
function plainRel(rel: string): string {
  try {
    return decodeURIComponent(rel)
  } catch {
    return rel
  }
}

/** A thumbnail URL for a library image; null without content folders. */
export async function thumbUrl(rel: string, size = MAP_THUMB): Promise<string | null> {
  if (!rel) return null
  return (await librarySource())?.url(plainRel(rel), size) ?? null
}

// A library file's size doesn't change under its path (an imported map's folder is its content hash)
const sizes = new Map<string, Promise<ImageInfo | null>>()

/** The sizes of library images, in order; null for one that can't be read. Each is asked once. */
export async function imageInfo(rels: string[]): Promise<(ImageInfo | null)[]> {
  const missing = [...new Set(rels.filter((r) => r && !sizes.has(relKey(r))))]
  if (missing.length) {
    const asked = (async () => {
      const root = await librarySource()
      return root ? await imagesInfo(root.rootId, missing) : missing.map(() => null)
    })()
    missing.forEach((rel, i) => {
      const key = relKey(rel)
      const one = asked.then((all) => all[i] ?? null)
      sizes.set(key, one)
      // a failed read is asked again next time
      one.catch(() => sizes.delete(key))
    })
  }
  return Promise.all(rels.map((r) => (r ? (sizes.get(relKey(r)) ?? Promise.resolve(null)).catch(() => null) : Promise.resolve(null))))
}

let fabrics: Promise<void> | null = null

/** Makes sure the built-in fabrics' files are there, once a run (again after a failure). */
export function fabricsReady(): Promise<void> {
  fabrics ??= ensureFabrics().catch((e) => {
    fabrics = null
    throw e
  })
  return fabrics
}

/** Forgets the mounted root and the sizes read: for tests. */
export function resetTextureCaches() {
  library = null
  fabrics = null
  sizes.clear()
}
