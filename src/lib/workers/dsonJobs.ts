// DSON files parsed off the page: decompressed, decoded and parsed here, their bulk tables taken
// out and packed into typed arrays (loaders/dson/rows.ts). The page gets the tables as data and the
// small rest of the document as JSON text, and puts them back together (DsonStore).

import { takeTables, type Rows } from '../loaders/dson/rows'

/** The sections bulk tables live in (rows.ts). */
const TABLE_LIBRARIES = ['"geometry_library"', '"modifier_library"', '"uv_set_library"']

/** gzip-compressed (as figure files usually are) or plain JSON bytes -> the tables, the rest as text, and the time spent. */
async function parse(bytes: Uint8Array): Promise<{ text: string; tables: Rows[]; ms: number }> {
  const t = performance.now()
  if (bytes[0] === 0x1f && bytes[1] === 0x8b) {
    const stream = new Blob([bytes as BlobPart]).stream().pipeThrough(new DecompressionStream('gzip'))
    bytes = new Uint8Array(await new Response(stream).arrayBuffer())
  }
  const text = new TextDecoder().decode(bytes)
  // a file with nowhere to keep tables (a scene, a material preset) goes back as it came, unparsed
  if (!TABLE_LIBRARIES.some((k) => text.includes(k))) return { text, tables: [], ms: performance.now() - t }
  const doc = JSON.parse(text)
  const tables = takeTables(doc)
  return { text: tables.length ? JSON.stringify(doc) : text, tables, ms: performance.now() - t }
}

export const dsonJobs = { parse }
export type DsonJobs = typeof dsonJobs
