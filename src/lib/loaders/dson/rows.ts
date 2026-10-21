// DSON keeps its bulk data as tables of numeric rows: vertices [[x, y, z], ...], polygons
// [[group, material, v0, v1, ...], ...], morph deltas [[vertex, dx, dy, dz], ...], skin and
// rigidity weights [[vertex, weight], ...], UVs and seam overrides. A Genesis figure has hundreds
// of thousands of these little arrays.
//
// Files parsed off the page (workers/dsonJobs.ts) bring those tables packed: one flat typed array
// and the rows' starts, which cross from the worker as a memory copy. The rest of the document
// comes as JSON text for the page to parse: taking a large object graph over from a worker costs
// the page two to three times what parsing it does, so only the tables travel as data. A document
// built in code (tests, fixtures) keeps plain arrays; readers take either through rows().

import type { Json } from './parse'

/** A table of numeric rows, flat: row i is data[start[i]] up to data[start[i + 1]]. */
export interface Rows {
  packed: 'rows'
  count: number
  start: Int32Array
  data: Float64Array
}

const EMPTY: Rows = { packed: 'rows', count: 0, start: new Int32Array(1), data: new Float64Array(0) }

function isRows(v: unknown): v is Rows {
  return !!v && (v as Rows).packed === 'rows'
}

/** Packs an array of number arrays; null when it is anything else, which is left as it is. */
function pack(table: unknown): Rows | null {
  if (!Array.isArray(table)) return null
  let n = 0
  for (const row of table) {
    if (!Array.isArray(row)) return null
    for (const x of row) if (typeof x !== 'number') return null
    n += row.length
  }
  const start = new Int32Array(table.length + 1)
  const data = new Float64Array(n)
  let at = 0
  table.forEach((row: number[], i) => {
    for (const x of row) data[at++] = x
    start[i + 1] = at
  })
  return { packed: 'rows', count: table.length, start, data }
}

/** A table to read: packed as it came, or packed now from plain arrays; empty when missing or not a table. */
export function rows(table: unknown): Rows {
  if (isRows(table)) return table
  return pack(table) ?? EMPTY
}

/** Row i's entry k, or NaN past the end of the row (as reading a short array would give undefined). */
export function cell(t: Rows, i: number, k: number): number {
  const at = t.start[i] + k
  return at < t.start[i + 1] ? t.data[at] : NaN
}

/** Whether a document's table is present with at least one row, packed or not. */
export function hasRows(table: unknown): boolean {
  return isRows(table) ? table.count > 0 : Array.isArray(table) && table.length > 0
}

/**
 * Calls `visit` for every place a DSON document keeps a bulk table: geometry, morphs, skins, UV
 * sets, graft seams and rigidity weights. Only these known places, so tables that other code reads
 * as plain arrays (an animation's keys, a colour) are left alone.
 */
function eachTable(doc: Json, visit: (holder: Json, key: string) => void) {
  const at = (holder: Json, key: string) => {
    if (holder && typeof holder === 'object' && holder[key] !== undefined) visit(holder, key)
  }
  for (const geo of (doc?.geometry_library ?? []) as Json[]) {
    at(geo?.vertices, 'values')
    at(geo?.polylist, 'values')
    at(geo?.graft?.vertex_pairs, 'values')
    at(geo?.rigidity?.weights, 'values')
  }
  for (const mod of (doc?.modifier_library ?? []) as Json[]) {
    at(mod?.morph?.deltas, 'values')
    for (const j of (mod?.skin?.joints ?? []) as Json[]) {
      at(j?.node_weights, 'values')
      at(j?.scale_weights, 'values')
      for (const axis of ['x', 'y', 'z']) at(j?.local_weights?.[axis], 'values')
    }
  }
  for (const uv of (doc?.uv_set_library ?? []) as Json[]) {
    at(uv?.uvs, 'values')
    at(uv, 'polygon_vertex_indices')
  }
}

/** Where a table was taken out of a document for the trip from the worker: its place in the list. */
interface TableRef {
  table: number
}

/**
 * Takes the bulk tables out of a parsed document, packed, leaving a reference to each in its place:
 * the document left is small, and goes to the page as JSON text, which parses faster than the page
 * can take over an object graph from a worker.
 */
export function takeTables(doc: Json): Rows[] {
  const tables: Rows[] = []
  eachTable(doc, (holder, key) => {
    const p = pack(holder[key])
    if (!p) return
    holder[key] = { table: tables.length } satisfies TableRef
    tables.push(p)
  })
  return tables
}

/** Puts the tables takeTables() took back into the document, as packed rows. */
export function putTables(doc: Json, tables: Rows[]): void {
  if (!tables.length) return
  eachTable(doc, (holder, key) => {
    const ref = holder[key] as TableRef
    if (ref && typeof ref.table === 'number' && tables[ref.table]) holder[key] = tables[ref.table]
  })
}
