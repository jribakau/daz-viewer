// DSON parsing off the page: the bulk tables come back packed and read the same as the plain arrays
// they came from; everything else comes back as it was.

import { describe, expect, it } from 'vitest'
import { dsonJobs } from '../../src/lib/workers/dsonJobs'
import { cell, hasRows, putTables, rows, type Rows } from '../../src/lib/loaders/dson/rows'

// eslint-disable-next-line @typescript-eslint/no-explicit-any
const doc: any = {
  file_version: '0.6.0.0',
  geometry_library: [
    {
      id: 'g',
      vertices: { count: 3, values: [[0.1, 2.25, -3], [1e-7, 4, 5], [6, 7, 8.125]] },
      // polygons of different lengths: [group, material, v...]
      polylist: { count: 2, values: [[0, 1, 0, 1, 2], [0, 0, 2, 1, 0, 1]] },
      polygon_material_groups: { values: ['A', 'B'] },
      graft: { vertex_pairs: { values: [[0, 10], [1, 11]] }, hidden_polys: { values: [3, 4] } },
      rigidity: { weights: { values: [[2, 0.5]] }, groups: [{ reference_vertices: { values: [0, 1] } }] },
    },
  ],
  modifier_library: [
    { id: 'm', morph: { deltas: { count: 2, values: [[0, 0.5, -0.25, 1], [2, 1, 2, 3]] } }, formulas: [{ output: '#x?value', operations: [{ op: 'push', val: [0, 1, 0, 0, 0] }] }] },
    { id: 's', skin: { joints: [{ id: 'hip', node_weights: { values: [[0, 1], [1, 0.75]] }, local_weights: { y: { values: [[2, 0.5]] } } }] } },
  ],
  uv_set_library: [{ id: 'uv', uvs: { values: [[0, 0], [0.5, 1]] }, polygon_vertex_indices: [[1, 2, 1]] }],
  // not a place tables are kept: an animation's keys stay plain arrays
  scene: { animations: [{ url: 'name://@selection/hip:?rotation/x/value', keys: [[0, 10], [1, 20]] }] },
}

/** The document as the page gets it from the worker: the rest parsed from text, the tables put back. */
async function viaWorker(input: unknown, gzip = false) {
  let bytes = new TextEncoder().encode(JSON.stringify(input))
  if (gzip) bytes = new Uint8Array(await new Response(new Blob([bytes]).stream().pipeThrough(new CompressionStream('gzip'))).arrayBuffer())
  const { text, tables } = await dsonJobs.parse(bytes)
  const out = JSON.parse(text)
  putTables(out, tables)
  return { out, tables, text }
}

/** A table as plain rows again, to compare with the source. */
const plain = (t: Rows) => Array.from({ length: t.count }, (_, i) => Array.from(t.data.subarray(t.start[i], t.start[i + 1])))

describe('DSON parsing off the page', () => {
  for (const gzip of [false, true])
    it(`packs the bulk tables and reads them back exactly${gzip ? ' (gzip)' : ''}`, async () => {
      const { out, tables, text } = await viaWorker(doc, gzip)
      expect(tables.length).toBe(9)
      // the text the page parses has no table in it
      expect(text).not.toContain('8.125')
      const g = out.geometry_library[0]
      for (const [got, want] of [
        [g.vertices.values, doc.geometry_library[0].vertices.values],
        [g.polylist.values, doc.geometry_library[0].polylist.values],
        [g.graft.vertex_pairs.values, doc.geometry_library[0].graft.vertex_pairs.values],
        [g.rigidity.weights.values, doc.geometry_library[0].rigidity.weights.values],
        [out.modifier_library[0].morph.deltas.values, doc.modifier_library[0].morph.deltas.values],
        [out.modifier_library[1].skin.joints[0].node_weights.values, doc.modifier_library[1].skin.joints[0].node_weights.values],
        [out.modifier_library[1].skin.joints[0].local_weights.y.values, doc.modifier_library[1].skin.joints[0].local_weights.y.values],
        [out.uv_set_library[0].uvs.values, doc.uv_set_library[0].uvs.values],
        [out.uv_set_library[0].polygon_vertex_indices, doc.uv_set_library[0].polygon_vertex_indices],
      ])
        expect(plain(rows(got))).toEqual(want)
      // everything else as it was
      expect(g.polygon_material_groups.values).toEqual(['A', 'B'])
      expect(g.graft.hidden_polys.values).toEqual([3, 4])
      expect(g.rigidity.groups).toEqual(doc.geometry_library[0].rigidity.groups)
      expect(out.modifier_library[0].formulas).toEqual(doc.modifier_library[0].formulas)
      expect(out.scene).toEqual(doc.scene)
    })

  it('returns a file without tables as it came, unparsed', async () => {
    const scene = { scene: { materials: [{ id: 'M', extra: [{ channels: [{ channel: { id: 'x', value: [1, 2, 3] } }] }] }] } }
    const { out, tables, text } = await viaWorker(scene)
    expect(tables).toEqual([])
    expect(text).toBe(JSON.stringify(scene))
    expect(out).toEqual(scene)
  })

  it('reads plain arrays and packed tables the same way', () => {
    const table = [[1, 2, 3], [4], [5, 6]]
    const r = rows(table)
    expect(rows(r)).toBe(r)
    expect(r.count).toBe(3)
    expect(cell(r, 0, 2)).toBe(3)
    // past the end of a row reads NaN, not the next row
    expect(cell(r, 1, 1)).toBeNaN()
    expect(cell(r, 2, 0)).toBe(5)
    expect(rows(undefined).count).toBe(0)
    expect(rows([[1], 'x']).count).toBe(0)
    expect(hasRows(table)).toBe(true)
    expect(hasRows(r)).toBe(true)
    expect(hasRows([])).toBe(false)
    expect(hasRows(undefined)).toBe(false)
  })
})
