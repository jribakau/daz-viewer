// DSON (DAZ Scene Object Notation) file access. .duf and .dsf files are JSON, optionally
// gzip-compressed, and reference each other with URIs like
//   /data/DAZ%203D/Genesis%209/Base/Genesis9.dsf#Genesis9
// which resolve against the content library root. "#id" alone refers to the same file.
//
// Files are parsed in workers; their bulk numeric tables arrive packed (rows.ts), so code that
// reads vertices, polygons, deltas, weights or UVs goes through rows().

import type { AssetSource } from '../../ipc'
import type { LoadTimer } from '../../perf'
import { parseDson } from '../../workers/dson'
import { putTables } from './rows'

/* eslint-disable @typescript-eslint/no-explicit-any */
export type Json = any

export interface DsonRef {
  /** Library-relative file path without leading slash, e.g. "data/DAZ 3D/Genesis 9/Base/Genesis9.dsf". */
  file: string
  /** Fragment id, decoded. Empty when the URI names a whole file. */
  id: string
}

/** Parses a DSON asset URI, resolving "#id" against `currentFile`. Returns null for scene-local schemes. */
export function parseRef(uri: string, currentFile: string): DsonRef | null {
  if (!uri) return null
  if (/^[a-z]+:/i.test(uri) && !uri.startsWith('/')) return null // name://, file:// etc.
  const hash = uri.indexOf('#')
  const pathPart = hash < 0 ? uri : uri.slice(0, hash)
  const idPart = hash < 0 ? '' : uri.slice(hash + 1)
  const dec = (s: string) => {
    try {
      return decodeURIComponent(s)
    } catch {
      return s
    }
  }
  const file = pathPart ? dec(pathPart).replace(/^\/+/, '') : currentFile
  // ids can carry a property path after '?', e.g. "#Genesis9:?value"
  return { file, id: dec(idPart).split('?')[0] }
}

/** A referenced library file that isn't installed in any content folder. */
export class MissingFileError extends Error {
  constructor(readonly file: string) {
    super(`${file} is not installed`)
  }
}

/**
 * Library definitions (.dsf: figures, morphs, rigs) parsed by earlier loads. Swapping characters
 * re-reads the same Genesis base mesh, and a character's morphs overlap another's; their parsed
 * documents are read-only, so loads share them. Scene and preset files (.duf) are not kept: they
 * are what a user saves again from DAZ Studio. Bounded by size, least recently used out first,
 * and dropped when the library's contents change (clearDsonCache).
 */
const SHARED_LIMIT_BYTES = 256 * 2 ** 20
let sharedLimit = SHARED_LIMIT_BYTES
const shared = new Map<string, { doc: Json; bytes: number }>()
const sharing = new Map<string, Promise<{ doc: Json; bytes: number }>>()
let sharedBytes = 0
let sharedEpoch = 0

const isShareable = (file: string) => /\.dsf$/i.test(file)

/** Forgets every parsed file: the library was installed into, removed from, or pointed elsewhere. */
export function clearDsonCache() {
  shared.clear()
  sharing.clear()
  sharedBytes = 0
  sharedEpoch++
}

/** For tests. */
export function setDsonCacheLimit(bytes = SHARED_LIMIT_BYTES) {
  sharedLimit = bytes
  trimShared()
}

export function dsonCacheBytes() {
  return sharedBytes
}

function trimShared() {
  // a file bigger than the whole budget would evict everything and still not fit
  for (const [key, e] of shared) {
    if (sharedBytes <= sharedLimit) break
    shared.delete(key)
    sharedBytes -= e.bytes
  }
}

export class DsonStore {
  private cache = new Map<string, Promise<Json>>()
  /** Per document and library array, entries by id: scene files carry thousands of materials. */
  private index = new WeakMap<Json, Map<string, Map<string, Json>>>()
  /** Library files that were referenced but not found, in the order first asked for. */
  readonly missing = new Set<string>()

  /** Parse time for a fetch started while one is set, instead of the store's own timer. */
  private pinned?: LoadTimer

  constructor(
    readonly library: AssetSource,
    private readonly timer?: LoadTimer,
  ) {}

  /**
   * Files this store starts fetching before the returned function runs record their parse time
   * on `timer`. A file already cached is not fetched again and adds nothing. Nested calls put
   * the previous timer back. The timer is taken when the fetch starts, so it still counts if
   * the parse finishes after the caller restores the previous one.
   */
  timeOn(timer: LoadTimer): () => void {
    const prev = this.pinned
    this.pinned = timer
    return () => {
      this.pinned = prev
    }
  }

  /** Loads and parses a library file, decompressing gzip transparently. Cached per path. */
  load(file: string): Promise<Json> {
    const key = file.toLowerCase()
    let p = this.cache.get(key)
    if (!p) {
      const timer = this.pinned ?? this.timer
      p = isShareable(file) ? this.loadShared(file, timer) : this.fetchJson(file, timer).then((r) => r.doc)
      this.cache.set(key, p)
    }
    return p
  }

  private async loadShared(file: string, timer?: LoadTimer): Promise<Json> {
    const key = this.library.url(file).toLowerCase()
    const hit = shared.get(key)
    if (hit) {
      // most recently used last
      shared.delete(key)
      shared.set(key, hit)
      return hit.doc
    }
    let p = sharing.get(key)
    if (!p) {
      const epoch = sharedEpoch
      p = this.fetchJson(file, timer)
      sharing.set(key, p)
      p.then(
        (e) => {
          if (sharing.get(key) === p) sharing.delete(key)
          // not if the library changed while it loaded, or the budget has no room for it
          if (epoch !== sharedEpoch || e.bytes > sharedLimit) return
          shared.set(key, e)
          sharedBytes += e.bytes
          trimShared()
        },
        () => {
          if (sharing.get(key) === p) sharing.delete(key)
        },
      )
    }
    return (await p).doc
  }

  private async fetchJson(file: string, timer: LoadTimer | undefined = this.timer): Promise<{ doc: Json; bytes: number }> {
    const res = await fetch(this.library.url(file))
    // a dev server answers unknown paths with its index.html; DSON is never HTML
    if (res.status === 404 || res.headers.get('content-type')?.startsWith('text/html')) {
      this.missing.add(file)
      throw new MissingFileError(file)
    }
    if (!res.ok) throw new Error(`${file}: HTTP ${res.status}`)
    // decompressed and parsed in a worker, which takes the bulk tables out as typed arrays (rows.ts):
    // this thread parses only the rest
    const { text, tables, ms } = await parseDson(new Uint8Array(await res.arrayBuffer()))
    timer?.add('parse in worker', ms)
    const t = performance.now()
    const doc = JSON.parse(text)
    putTables(doc, tables)
    timer?.add('json parse', performance.now() - t)
    let bytes = text.length * 2
    for (const r of tables) bytes += r.data.byteLength + r.start.byteLength
    return { doc, bytes }
  }

  /** The entries of one *_library array by id; the first wins, as with a linear search. */
  private entries(doc: Json, lib: string): Map<string, Json> {
    let byLib = this.index.get(doc)
    if (!byLib) this.index.set(doc, (byLib = new Map()))
    let byId = byLib.get(lib)
    if (!byId) {
      byId = new Map()
      const list = doc[lib]
      if (Array.isArray(list)) for (const e of list) if (e && !byId.has(e.id)) byId.set(e.id, e)
      byLib.set(lib, byId)
    }
    return byId
  }

  /** Finds the library entry a reference points at, searching every *_library array in the file. */
  async resolve(ref: DsonRef, preferLibrary?: string): Promise<{ doc: Json; entry: Json; file: string } | null> {
    const doc = await this.load(ref.file)
    const libs = preferLibrary ? [preferLibrary] : Object.keys(doc).filter((k) => k.endsWith('_library'))
    for (const lib of libs) {
      const entry = this.entries(doc, lib).get(ref.id)
      if (entry) return { doc, entry, file: ref.file }
    }
    if (preferLibrary) return this.resolve(ref)
    return null
  }
}

/** Reads a DSON float channel, preferring the scene's current value. */
export function channelValue(ch: Json, fallback = 0): number {
  if (!ch) return fallback
  const c = ch.channel ?? ch
  const v = c.current_value ?? c.value
  return typeof v === 'number' ? v : fallback
}

/** DSON transform channels are arrays of {id: "x"|"y"|"z", value}. */
export function vec3Channel(arr: Json, fallback: [number, number, number] = [0, 0, 0]): [number, number, number] {
  if (!Array.isArray(arr)) return fallback
  const get = (axis: string, i: number) => {
    const c = arr.find((e: Json) => e.id === axis)
    return c ? (c.current_value ?? c.value ?? fallback[i]) : fallback[i]
  }
  return [get('x', 0), get('y', 1), get('z', 2)]
}
