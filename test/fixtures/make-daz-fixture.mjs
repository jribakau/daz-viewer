// Generates a tiny DAZ content library that exercises the DSON loader without any licensed
// content: a gzip-compressed figure .dsf (two-material box, two bones, skin binding, Iray Uber
// materials), a UV set in its own file with a seam override, a morph .dsf, a texture, and a
// character .duf that overrides a material and applies the morph. A second character turns the
// body into PBRSkin with a tiled detail normal map and makeup.
//
//   node test/fixtures/make-daz-fixture.mjs
//   then open http://localhost:1420/?library=test/fixtures/daz-library&load=People/Test/Box%20Figure.duf
//   (or load=People/Test/Box%20Figure%20PBRSkin.duf)

import { mkdirSync, writeFileSync } from 'node:fs'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'
import { gzipSync, deflateSync } from 'node:zlib'

const root = join(dirname(fileURLToPath(import.meta.url)), 'daz-library')
const write = (rel, data) => {
  const p = join(root, rel)
  mkdirSync(dirname(p), { recursive: true })
  writeFileSync(p, data)
}

// ---- 64x64 checker PNG (no dependencies)
function png(w, h, pixel) {
  const crcTable = Array.from({ length: 256 }, (_, n) => {
    let c = n
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1
    return c >>> 0
  })
  const crc = (buf) => {
    let c = 0xffffffff
    for (const b of buf) c = crcTable[(c ^ b) & 0xff] ^ (c >>> 8)
    return (c ^ 0xffffffff) >>> 0
  }
  const chunk = (type, data) => {
    const len = Buffer.alloc(4)
    len.writeUInt32BE(data.length)
    const td = Buffer.concat([Buffer.from(type), data])
    const c = Buffer.alloc(4)
    c.writeUInt32BE(crc(td))
    return Buffer.concat([len, td, c])
  }
  const raw = Buffer.alloc((w * 3 + 1) * h)
  for (let y = 0; y < h; y++) {
    raw[y * (w * 3 + 1)] = 0
    for (let x = 0; x < w; x++) {
      const [r, g, b] = pixel(x, y)
      const o = y * (w * 3 + 1) + 1 + x * 3
      raw[o] = r
      raw[o + 1] = g
      raw[o + 2] = b
    }
  }
  const ihdr = Buffer.alloc(13)
  ihdr.writeUInt32BE(w, 0)
  ihdr.writeUInt32BE(h, 4)
  ihdr[8] = 8
  ihdr[9] = 2
  return Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk('IHDR', ihdr), chunk('IDAT', deflateSync(raw)), chunk('IEND', Buffer.alloc(0))])
}
write('Runtime/Textures/Test/BoxSkin_D.png', png(64, 64, (x, y) => (((x >> 3) + (y >> 3)) & 1 ? [230, 180, 150] : [200, 140, 115])))
// PBRSkin detail: a tangent-space normal map of round bumps, tiled by the material
write(
  'Runtime/Textures/Test/BoxDetail_NM.png',
  png(32, 32, (x, y) => {
    const dx = (x - 15.5) / 16, dy = (y - 15.5) / 16
    const len = Math.hypot(dx * 0.8, dy * 0.8, 1)
    return [Math.round(((dx * 0.8) / len * 0.5 + 0.5) * 255), Math.round(((dy * 0.8) / len * 0.5 + 0.5) * 255), Math.round((1 / len * 0.5 + 0.5) * 255)]
  }),
)
// PBRSkin makeup: a colour band and its mask
write('Runtime/Textures/Test/BoxMakeup.png', png(64, 64, () => [180, 30, 60]))
write('Runtime/Textures/Test/BoxMakeup_Mask.png', png(64, 64, (x, y) => (y > 24 && y < 40 ? [255, 255, 255] : [0, 0, 0])))

// ---- geometry: a 20 x 40 x 20 cm box, split at mid-height so the top can bend
const V = [
  [-10, 0, -10], [10, 0, -10], [10, 0, 10], [-10, 0, 10], // 0-3 bottom
  [-10, 20, -10], [10, 20, -10], [10, 20, 10], [-10, 20, 10], // 4-7 middle ring
  [-10, 40, -10], [10, 40, -10], [10, 40, 10], [-10, 40, 10], // 8-11 top
]
// [group, material, v0..v3]; material 0 = Body (lower), 1 = Head (upper)
const P = [
  [0, 0, 0, 1, 2, 3], // bottom cap (facing down)
  [0, 0, 0, 4, 5, 1], [0, 0, 1, 5, 6, 2], [0, 0, 2, 6, 7, 3], [0, 0, 3, 7, 4, 0], // lower sides
  [0, 1, 4, 8, 9, 5], [0, 1, 5, 9, 10, 6], [0, 1, 6, 10, 11, 7], [0, 1, 7, 11, 8, 4], // upper sides
  [0, 1, 8, 11, 10, 9], // top cap
]

const figureFile = '/data/Test/Box%20Figure/Box%20Figure.dsf'
const uvFile = '/data/Test/Box%20Figure/UV%20Sets/Test/Base/Base.dsf'

const figure = {
  file_version: '0.6.0.0',
  asset_info: { id: figureFile, type: 'figure', contributor: { author: 'fixture' } },
  geometry_library: [
    {
      id: 'BoxFigure-1',
      name: 'BoxFigure',
      label: 'Box Figure',
      type: 'subdivision_surface',
      vertices: { count: V.length, values: V },
      polygon_groups: { count: 1, values: ['Box'] },
      polygon_material_groups: { count: 2, values: ['Body', 'Head'] },
      polylist: { count: P.length, values: P },
      default_uv_set: `${uvFile}#Base`,
    },
  ],
  node_library: [
    { id: 'BoxFigure', name: 'BoxFigure', label: 'Box Figure', type: 'figure', rotation_order: 'YZX', center_point: [{ id: 'x', value: 0 }, { id: 'y', value: 0 }, { id: 'z', value: 0 }] },
    { id: 'hip', name: 'hip', label: 'Hip', type: 'bone', parent: '#BoxFigure', rotation_order: 'YZX', center_point: [{ id: 'x', value: 0 }, { id: 'y', value: 10 }, { id: 'z', value: 0 }], end_point: [{ id: 'x', value: 0 }, { id: 'y', value: 20 }, { id: 'z', value: 0 }] },
    {
      id: 'head',
      name: 'head',
      label: 'Head',
      type: 'bone',
      parent: '#hip',
      rotation_order: 'YZX',
      center_point: [{ id: 'x', value: 0 }, { id: 'y', value: 20 }, { id: 'z', value: 0 }],
      end_point: [{ id: 'x', value: 0 }, { id: 'y', value: 40 }, { id: 'z', value: 0 }],
      rotation: ['x', 'y', 'z'].map((id) => ({ id, label: `Head ${id}`, min: -60, max: 60, clamped: true, value: 0 })),
    },
  ],
  modifier_library: [
    {
      id: 'SkinBinding',
      name: 'SkinBinding',
      parent: '#BoxFigure-1',
      skin: {
        node: '#BoxFigure',
        geometry: '#BoxFigure-1',
        vertex_count: V.length,
        joints: [
          { id: 'hip', node: '#hip', node_weights: { count: 8, values: [[0, 1], [1, 1], [2, 1], [3, 1], [4, 0.5], [5, 0.5], [6, 0.5], [7, 0.5]] } },
          { id: 'head', node: '#head', node_weights: { count: 8, values: [[4, 0.5], [5, 0.5], [6, 0.5], [7, 0.5], [8, 1], [9, 1], [10, 1], [11, 1]] } },
        ],
      },
    },
  ],
  image_library: [{ id: 'BoxSkin_D', name: 'BoxSkin_D', map: [{ url: '/Runtime/Textures/Test/BoxSkin_D.png', label: 'BoxSkin_D' }] }],
  material_library: [
    {
      id: 'Body',
      name: 'Body',
      geometry: '#BoxFigure-1',
      groups: ['Body'],
      diffuse: { channel: { id: 'diffuse', type: 'color', value: [1, 1, 1], image: '#BoxSkin_D' } },
      extra: [
        {
          type: 'studio/material/uber_iray',
          channels: [
            { channel: { id: 'Translucency Weight', label: 'Translucency Weight', type: 'float', value: 0.5 } },
            { channel: { id: 'Translucency Color', label: 'Translucency Color', type: 'color', value: [0.9, 0.35, 0.25] } },
            { channel: { id: 'Glossy Roughness', label: 'Glossy Roughness', type: 'float', value: 0.45 } },
          ],
        },
      ],
    },
    {
      id: 'Head',
      name: 'Head',
      geometry: '#BoxFigure-1',
      groups: ['Head'],
      diffuse: { channel: { id: 'diffuse', type: 'color', value: [0.8, 0.1, 0.1] } },
      extra: [{ type: 'studio/material/uber_iray', channels: [{ channel: { id: 'Metallic Weight', type: 'float', value: 0 } }, { channel: { id: 'Glossy Roughness', type: 'float', value: 0.3 } }] }],
    },
  ],
}
// figure files in real libraries are usually gzip-compressed
write('data/Test/Box Figure/Box Figure.dsf', gzipSync(JSON.stringify(figure)))

// UVs: one per vertex, plus a seam override so the loader must split a vertex
const uvs = V.map(([x, y]) => [(x + 10) / 20, y / 40])
uvs.push([0.99, 0.5]) // index 12, used by polygon 4 corner vertex 4
write(
  'data/Test/Box Figure/UV Sets/Test/Base/Base.dsf',
  JSON.stringify({
    file_version: '0.6.0.0',
    asset_info: { id: uvFile, type: 'uv_set' },
    uv_set_library: [{ id: 'Base', name: 'Base', label: 'Base', vertex_count: V.length, uvs: { count: uvs.length, values: uvs }, polygon_vertex_indices: [[4, 4, 12]] }],
  }),
)

// morph: pulls the top up 10 cm and widens the middle ring
const morphFile = '/data/Test/Box%20Figure/Morphs/Test/Base/Stretch.dsf'
write(
  'data/Test/Box Figure/Morphs/Test/Base/Stretch.dsf',
  JSON.stringify({
    file_version: '0.6.0.0',
    asset_info: { id: morphFile, type: 'modifier' },
    modifier_library: [
      {
        id: 'Stretch',
        name: 'Stretch',
        parent: `${figureFile}#BoxFigure`,
        channel: { id: 'value', type: 'float', label: 'Stretch', value: 0, min: 0, max: 1, clamped: true },
        morph: {
          vertex_count: V.length,
          deltas: { count: 8, values: [[8, 0, 10, 0], [9, 0, 10, 0], [10, 0, 10, 0], [11, 0, 10, 0], [4, -4, 0, -4], [5, 4, 0, -4], [6, 4, 0, 4], [7, -4, 0, 4]] },
        },
        // the shape moves the head joint up with it, as a body morph's ERC does in DAZ Studio
        formulas: [
          {
            output: `head:${figureFile}#head?center_point/y`,
            operations: [{ op: 'push', url: 'BoxFigure:#Stretch?value' }, { op: 'push', val: 5 }, { op: 'mult' }],
          },
        ],
      },
    ],
  }),
)

// a second morph the character doesn't apply: only discovered by scanning Morphs/, loaded lazily
write(
  'data/Test/Box Figure/Morphs/Test/Base/Taper.dsf',
  JSON.stringify({
    file_version: '0.6.0.0',
    asset_info: { id: '/data/Test/Box%20Figure/Morphs/Test/Base/Taper.dsf', type: 'modifier' },
    modifier_library: [
      {
        id: 'Taper',
        name: 'Taper',
        parent: `${figureFile}#BoxFigure`,
        channel: { id: 'value', type: 'float', label: 'Taper Top', value: 0, min: 0, max: 1 },
        morph: { vertex_count: V.length, deltas: { count: 4, values: [[8, 6, 0, 6], [9, -6, 0, 6], [10, -6, 0, -6], [11, 6, 0, -6]] } },
      },
    ],
  }),
)
// a formula-only controller (no deltas): the loader should drop it after the first use
write(
  'data/Test/Box Figure/Morphs/Test/Base/CTRL Shape.dsf',
  JSON.stringify({ file_version: '0.6.0.0', modifier_library: [{ id: 'CTRL Shape', channel: { id: 'value', type: 'float', value: 0 }, formulas: [] }] }),
)

// a pose and shape controller (no deltas): nods the head 30° per unit, and drives Taper along a
// spline, which a linear fold can't follow
const knot = (x, y) => ({ op: 'push', val: [x, y, 0, 0, 0] })
write(
  'data/Test/Box Figure/Morphs/Test/Base/CTRL Nod.dsf',
  JSON.stringify({
    file_version: '0.6.0.0',
    asset_info: { id: '/data/Test/Box%20Figure/Morphs/Test/Base/CTRL%20Nod.dsf', type: 'modifier' },
    modifier_library: [
      {
        id: 'CTRL Nod',
        name: 'CTRL Nod',
        parent: `${figureFile}#BoxFigure`,
        channel: { id: 'value', type: 'float', label: 'Nod', value: 0, min: 0, max: 1, clamped: true },
        formulas: [
          { output: `head:${figureFile}#head?rotation/x`, operations: [{ op: 'push', url: 'BoxFigure:#CTRL Nod?value' }, { op: 'push', val: 30 }, { op: 'mult' }] },
          {
            output: 'BoxFigure:/data/Test/Box%20Figure/Morphs/Test/Base/Taper.dsf#Taper?value',
            operations: [{ op: 'push', url: 'BoxFigure:#CTRL Nod?value' }, knot(0, 0), knot(0.5, 0.1), knot(1, 1), { op: 'push', val: 3 }, { op: 'spline_tcb' }],
          },
        ],
      },
    ],
  }),
)

// a joint corrective: follows the head's bend, gated by a "JCMs On" switch, as Genesis figures' are
write(
  'data/Test/Box Figure/Morphs/Test/Base Correctives/pJCMHeadBend.dsf',
  JSON.stringify({
    file_version: '0.6.0.0',
    asset_info: { id: '/data/Test/Box%20Figure/Morphs/Test/Base%20Correctives/pJCMHeadBend.dsf', type: 'modifier' },
    modifier_library: [
      { id: 'JCMs On', name: 'JCMs On', parent: `${figureFile}#BoxFigure`, channel: { id: 'value', type: 'bool', value: true } },
      {
        id: 'pJCMHeadBend',
        name: 'pJCMHeadBend',
        parent: `${figureFile}#BoxFigure`,
        channel: { id: 'value', type: 'float', value: 0, min: 0, max: 1, clamped: true },
        morph: { vertex_count: V.length, deltas: { count: 4, values: [[4, 0, 0, 2], [5, 0, 0, 2], [6, 0, 0, 2], [7, 0, 0, 2]] } },
        formulas: [
          {
            output: 'BoxFigure:#pJCMHeadBend?value',
            operations: [{ op: 'push', url: `head:${figureFile}#head?rotation/x` }, { op: 'push', val: 1 / 30 }, { op: 'mult' }],
          },
          { output: 'BoxFigure:#pJCMHeadBend?value', stage: 'mult', operations: [{ op: 'push', url: 'BoxFigure:#JCMs On?value' }] },
        ],
      },
    ],
  }),
)

// character preset: instance the figure, recolour the head blue, apply the morph at 0.5
write(
  'People/Test/Box Figure.duf',
  JSON.stringify({
    file_version: '0.6.0.0',
    asset_info: { id: '/People/Test/Box%20Figure.duf', type: 'character' },
    scene: {
      nodes: [
        { id: 'BoxFigure', url: `${figureFile}#BoxFigure`, name: 'BoxFigure', label: 'Box Figure', geometries: [{ id: 'BoxFigure-1', url: `${figureFile}#BoxFigure-1` }] },
        { id: 'hip', url: `${figureFile}#hip`, parent: '#BoxFigure' },
      ],
      modifiers: [{ id: 'Stretch', url: `${morphFile}#Stretch`, parent: '#BoxFigure', channel: { id: 'value', current_value: 0.5 } }],
      materials: [
        { id: 'Head', url: `${figureFile}#Head`, geometry: '#BoxFigure-1', groups: ['Head'], diffuse: { channel: { id: 'diffuse', type: 'color', current_value: [0.1, 0.3, 0.9] } } },
      ],
    },
  }),
)
write('People/Test/Box Figure.duf.png', png(32, 32, () => [80, 120, 200]))

// a character that sets the controller: the head nods, Taper follows the spline, and the corrective
// follows the nod
write(
  'People/Test/Box Figure Nod.duf',
  JSON.stringify({
    file_version: '0.6.0.0',
    asset_info: { id: '/People/Test/Box%20Figure%20Nod.duf', type: 'character' },
    scene: {
      nodes: [
        { id: 'BoxFigure', url: `${figureFile}#BoxFigure`, name: 'BoxFigure', label: 'Box Figure', geometries: [{ id: 'BoxFigure-1', url: `${figureFile}#BoxFigure-1` }] },
        { id: 'hip', url: `${figureFile}#hip`, parent: '#BoxFigure' },
      ],
      modifiers: [{ id: 'CTRL Nod', url: '/data/Test/Box%20Figure/Morphs/Test/Base/CTRL%20Nod.dsf#CTRL%20Nod', parent: '#BoxFigure', channel: { id: 'value', current_value: 0.5 } }],
    },
  }),
)
write('People/Test/Box Figure Nod.duf.png', png(32, 32, () => [120, 200, 80]))

// a PBRSkin body: the shader's own channels (the switches, Specular Lobe 2 Roughness Mult) plus
// a detail normal map tiled 8 x 8 and a makeup band
const tex = (name) => `/Runtime/Textures/Test/${name}.png`
const ch = (id, type, value, image) => ({ channel: { id, label: id, type, current_value: value, ...(image ? { image_file: image } : {}) } })
write(
  'People/Test/Box Figure PBRSkin.duf',
  JSON.stringify({
    file_version: '0.6.0.0',
    asset_info: { id: '/People/Test/Box%20Figure%20PBRSkin.duf', type: 'character' },
    scene: {
      nodes: [
        { id: 'BoxFigure', url: `${figureFile}#BoxFigure`, name: 'BoxFigure', label: 'Box Figure', geometries: [{ id: 'BoxFigure-1', url: `${figureFile}#BoxFigure-1` }] },
        { id: 'hip', url: `${figureFile}#hip`, parent: '#BoxFigure' },
      ],
      materials: [
        {
          id: 'Body',
          url: `${figureFile}#Body`,
          geometry: '#BoxFigure-1',
          groups: ['Body'],
          extra: [
            {
              type: 'studio/material/daz_brick',
              channels: [
                ch('Diffuse Enable', 'bool', true),
                ch('Translucency Enable', 'bool', true),
                ch('Dual Lobe Specular Enable', 'bool', true),
                ch('Dual Lobe Specular Weight', 'float', 0.6),
                ch('Dual Lobe Specular Reflectivity', 'float', 0.5),
                ch('Specular Lobe 1 Roughness', 'float', 0.5),
                ch('Specular Lobe 2 Roughness Mult', 'float', 0.4),
                ch('Dual Lobe Specular Roughness Mult', 'float', 1),
                ch('Dual Lobe Specular Ratio', 'float', 0.15),
                ch('Detail Enable', 'bool', true),
                ch('Detail Weight', 'float', 1),
                ch('Detail Normal Map', 'float', 1, tex('BoxDetail_NM')),
                ch('Detail Normal Map Mode', 'enum', 1),
                ch('Detail Horizontal Tiles', 'float', 8),
                ch('Detail Vertical Tiles', 'float', 8),
                ch('Detail Specular Roughness Mult', 'float', 0.8),
                ch('Makeup Enable', 'bool', true),
                ch('Makeup Weight', 'float', 1, tex('BoxMakeup_Mask')),
                ch('Makeup Base Color', 'color', [1, 1, 1], tex('BoxMakeup')),
              ],
            },
          ],
        },
      ],
    },
  }),
)
write('People/Test/Box Figure PBRSkin.duf.png', png(32, 32, () => [200, 120, 110]))

console.log(`fixture written to ${root}`)
