// DSON material definitions: collecting a surface's channels across the files that define and
// override it. An Iray Uber material's parameters live in
// `extra[{ type: "studio/material/uber_iray", channels: [...] }]`, PBRSkin's in a daz_brick
// extra, older shaders in the top-level DSON channels (diffuse, bump, transparency...). The
// merged channels become a Surface (materials/parse/dson.ts) and from that a material.

import type * as THREE from 'three/webgpu'
import { parseRef, type Json } from './parse'
import { norm, parseDsonSurface, type Channel, type TextureGetter } from '../../materials/parse/dson'
import { toRaster } from '../../materials/raster'

export type { Channel, TextureGetter }

/** Every name a channel entry was stored under, so an override finds them without scanning the map. */
const storedAs = new WeakMap<Channel, string[]>()

/** Collects channels from a DSON material definition into a normalised map. Later calls override. */
export function collectChannels(def: Json, into: Map<string, Channel>, images: Map<string, string>, file: string) {
  if (!def) return
  const put = (c: Json) => {
    if (!c) return
    const ch = c.channel ?? c
    const own = [ch.id, ch.label, ch.name].filter(Boolean).map(norm)
    if (!own.length) return
    const prev = own.map((k) => into.get(k)).find(Boolean)
    // an override also replaces the names the earlier channel was stored under: the figure's Iray
    // "diffuse"/"Base Color" channel is overridden by a character's "diffuse"/"Diffuse Color"
    const keys = prev ? [...new Set([...own, ...(storedAs.get(prev) ?? []).filter((k) => into.get(k) === prev)])] : own
    const value = ch.current_value ?? ch.value ?? prev?.value
    let image: string | null = prev?.image ?? null
    if ('image_file' in ch || 'image' in ch) {
      image = null
      if (typeof ch.image_file === 'string' && ch.image_file) image = ch.image_file
      else if (typeof ch.image === 'string' && ch.image) {
        const ref = parseRef(ch.image, file)
        image = (ref && images.get(ref.id)) ?? null
      }
    }
    // one shared object per channel, so a later override can find every name it is stored under
    const entry = { value, image }
    for (const k of keys) into.set(k, entry)
    storedAs.set(entry, keys)
  }
  for (const [k, v] of Object.entries(def)) {
    if (v && typeof v === 'object' && 'channel' in (v as object)) put(v)
    else if (k === 'extra' && Array.isArray(v)) {
      for (const ex of v) for (const c of (ex?.channels ?? []) as Json[]) put(c)
    }
  }
}

/**
 * Identifies the material `buildMaterial` would make from a surface name and its channels, so
 * surfaces that resolve to the same values share one material. Scene files repeat each prop's
 * full material for every copy placed: the Office Lady scene has 2664 of them, 180 distinct.
 */
export function materialKey(name: string, ch: Map<string, Channel>): string {
  const parts = [name]
  for (const [k, c] of ch) parts.push(`${k}=${JSON.stringify(c.value) ?? ''}|${c.image ?? ''}`)
  return parts.join('\n')
}

/**
 * image_library entries map an id to one or more image layers; take the first active layer with
 * a file. Layered images often start with a flat colour layer (Genesis 9's eye normal maps: a
 * flat normal, the sclera map, then the iris map over it), and the layers aren't composited.
 */
export function collectImages(doc: Json, into: Map<string, string>) {
  for (const img of (doc?.image_library ?? []) as Json[]) {
    const layers = (Array.isArray(img?.map) ? img.map : []) as Json[]
    const url = layers.find((l) => l?.active !== false && typeof l?.url === 'string' && l.url)?.url
    if (img?.id && typeof url === 'string') into.set(img.id, url)
  }
}

/** Builds the real-time material for one surface from its merged channels. */
export function buildMaterial(name: string, ch: Map<string, Channel>, tex: TextureGetter): THREE.Material {
  return toRaster(parseDsonSurface(name, ch, tex))
}
