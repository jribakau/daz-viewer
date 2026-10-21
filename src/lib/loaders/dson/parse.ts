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

export class DsonStore {
  private cache = new Map<string, Promise<Json>>()
  /** Per document and library array, entries by id: scene files carry thousands of materials. */
  private index = new WeakMap<Json, Map<string, Map<string, Json>>>()
  /** Library files that were referenced but not found, in the order first asked for. */
  readonly missing = new Set<string>()

  constructor(
    readonly library: AssetSource,
    private readonly timer?: LoadTimer,
  ) {}

  /** Loads and parses a library file, decompressing gzip transparently. Cached per path. */
  load(file: string): Promise<Json> {
    const key = file.toLowerCase()
    let p = this.cache.get(key)
    if (!p) {
      p = this.fetchJson(file)
      this.cache.set(key, p)
    }
    return p
  }

  private async fetchJson(file: string): Promise<Json> {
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
    this.timer?.add('parse in worker', ms)
    const t = performance.now()
    const doc = JSON.parse(text)
    putTables(doc, tables)
    this.timer?.add('json parse', performance.now() - t)
    return doc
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
