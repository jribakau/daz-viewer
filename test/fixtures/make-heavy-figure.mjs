// Generates a Genesis-sized test library for performance work, without licensed content: a
// figure of about 24,000 vertices (a capsule with eight surfaces, hip and head bones, a UV seam),
// 41 morphs that its character preset applies, and a conforming shirt of about 10,000 vertices.
// Its surfaces carry the maps a Genesis character and outfit do (base colour, normal, bump,
// roughness, translucency): 46 in all, as small PNGs, which the benchmark's texture server
// (bench/texserve-mock.mjs) serves as 4K BC7 chains. The library goes to
// test/fixtures/heavy-library (gitignored), or to the folder given.
//
//   node test/fixtures/make-heavy-figure.mjs [out-dir]
//   then open http://localhost:1420/?library=test/fixtures/heavy-library&load=People/Heavy/Tube%20Figure.duf,People/Heavy/Shirt.duf

import { mkdirSync, writeFileSync } from 'node:fs'
import { dirname, join, resolve } from 'node:path'
import { fileURLToPath } from 'node:url'
import { crc32, deflateSync, gzipSync } from 'node:zlib'

const root = process.argv[2] ? resolve(process.argv[2]) : join(dirname(fileURLToPath(import.meta.url)), 'heavy-library')
const write = (rel, data) => {
  const p = join(root, rel)
  mkdirSync(dirname(p), { recursive: true })
  writeFileSync(p, data)
}
const vec = (x, y, z) => [{ id: 'x', value: x }, { id: 'y', value: y }, { id: 'z', value: z }]

/** A w x h RGB PNG of one colour. */
function png(w, h, [r, g, b]) {
  const chunk = (type, data) => {
    const td = Buffer.concat([Buffer.from(type), data])
    const len = Buffer.alloc(4)
    len.writeUInt32BE(data.length)
    const c = Buffer.alloc(4)
    c.writeUInt32BE(crc32(td))
    return Buffer.concat([len, td, c])
  }
  const raw = Buffer.alloc((w * 3 + 1) * h)
  for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) raw.set([r, g, b], y * (w * 3 + 1) + 1 + x * 3)
  const ihdr = Buffer.alloc(13)
  ihdr.writeUInt32BE(w, 0)
  ihdr.writeUInt32BE(h, 4)
  ihdr.set([8, 2, 0, 0, 0], 8)
  return Buffer.concat([Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]), chunk('IHDR', ihdr), chunk('IDAT', deflateSync(raw)), chunk('IEND', Buffer.alloc(0))])
}

/** The figure's surfaces, by height band from the feet up (cm), as a Genesis figure has. */
const SURFACES = [
  ['Legs', 50],
  ['Hips', 80],
  ['Torso', 110],
  ['Arms', 125],
  ['Neck', 140],
  ['Ears', 150],
  ['Face', 160],
  ['Lips', Infinity],
]
const surfaceAt = (y) => SURFACES.findIndex(([, top]) => y <= top)

/** A tube of `rings` x `segments` vertices from y0 to y1, optionally capped with poles; UVs wrap with a seam. */
function tube({ segments, rings, y0, y1, radius, caps, surfaces = () => 0 }) {
  const V = [], P = [], uvs = [], overrides = []
  for (let r = 0; r < rings; r++) {
    const y = y0 + ((y1 - y0) * r) / (rings - 1)
    for (let s = 0; s < segments; s++) {
      const a = (s / segments) * Math.PI * 2
      const rad = radius(y, a)
      V.push([+(Math.cos(a) * rad).toFixed(4), +y.toFixed(4), +(Math.sin(a) * rad).toFixed(4)])
      uvs.push([s / segments, (r + 0.5) / (rings + 1)])
    }
  }
  // the seam: the last column of quads uses its own copies of the first column's UVs (u = 1)
  const seamUv = []
  for (let r = 0; r < rings; r++) {
    seamUv[r] = uvs.length
    uvs.push([1, (r + 0.5) / (rings + 1)])
  }
  const v = (s, r) => r * segments + (s % segments)
  const mat = (r) => surfaces(y0 + ((y1 - y0) * r) / (rings - 1))
  for (let r = 0; r + 1 < rings; r++) {
    for (let s = 0; s < segments; s++) {
      const pi = P.length
      P.push([0, mat(r), v(s, r), v(s, r + 1), v(s + 1, r + 1), v(s + 1, r)])
      if (s === segments - 1) overrides.push([pi, v(0, r + 1), seamUv[r + 1]], [pi, v(0, r), seamUv[r]])
    }
  }
  if (caps) {
    const bottom = V.length
    V.push([0, y0 - 2, 0])
    uvs.push([0.5, 0])
    const top = V.length
    V.push([0, y1 + 2, 0])
    uvs.push([0.5, 1])
    for (let s = 0; s < segments; s++) {
      P.push([0, surfaces(y0), bottom, v(s, 0), v(s + 1, 0)])
      P.push([0, surfaces(y1), top, v(s + 1, rings - 1), v(s, rings - 1)])
    }
  }
  return { V, P, uvs, overrides }
}

/** Weights by height: hip below 130 cm, head above 150 cm, blended between. */
function skin(V, nodeId, geomId) {
  const hip = [], head = []
  V.forEach(([, y], i) => {
    const t = Math.min(1, Math.max(0, (y - 130) / 20))
    if (t < 1) hip.push([i, +(1 - t).toFixed(4)])
    if (t > 0) head.push([i, +t.toFixed(4)])
  })
  return {
    id: 'SkinBinding',
    name: 'SkinBinding',
    parent: `#${geomId}`,
    skin: {
      node: `#${nodeId}`,
      geometry: `#${geomId}`,
      vertex_count: V.length,
      joints: [
        { id: 'hip', node: '#hip', node_weights: { count: hip.length, values: hip } },
        { id: 'head', node: '#head', node_weights: { count: head.length, values: head } },
      ],
    },
  }
}

const bones = (figureId) => [
  { id: 'hip', name: 'hip', label: 'Hip', type: 'bone', parent: `#${figureId}`, rotation_order: 'YZX', center_point: vec(0, 90, 0), end_point: vec(0, 140, 0) },
  { id: 'head', name: 'head', label: 'Head', type: 'bone', parent: '#hip', rotation_order: 'YZX', center_point: vec(0, 145, 0), end_point: vec(0, 170, 0), rotation: [{ id: 'x', label: 'Bend', min: -45, max: 45, value: 0 }, { id: 'y', label: 'Twist', min: -60, max: 60, value: 0 }, { id: 'z', label: 'Side', min: -40, max: 40, value: 0 }] },
]
/** A texture map of the library, written as a small PNG of one colour; returns its path. */
let maps = 0
const map = (name, rgb) => {
  maps++
  write(`Runtime/Textures/Heavy/${name}.png`, png(16, 16, rgb))
  return `/Runtime/Textures/Heavy/${name}.png`
}
const shade = (color, k = 1) => color.map((c) => Math.round(Math.min(1, c * k) * 255))
const ch = (id, type, value, image) => ({ channel: { id, type, value, ...(image ? { image_file: image } : {}) } })

/**
 * An Iray Uber surface with its maps: base colour, normal, bump and roughness, and translucency
 * for skin (`skin`).
 */
const material = (id, geomId, group, color, skin = false) => ({
  id,
  name: id,
  geometry: `#${geomId}`,
  groups: [group],
  diffuse: ch('diffuse', 'color', color, map(`${id}_D`, shade(color))),
  extra: [
    {
      type: 'studio/material/uber_iray',
      channels: [
        ch('Glossy Roughness', 'float', 0.45, map(`${id}_R`, [140, 140, 140])),
        ch('Normal Map', 'float', 1, map(`${id}_NM`, [128, 128, 255])),
        ...(skin
          ? [
              ch('Bump Strength', 'float', 0.3, map(`${id}_B`, [128, 128, 128])),
              ch('Translucency Weight', 'float', 0.5),
              ch('Translucency Color', 'color', [1, 0.6, 0.5], map(`${id}_T`, shade(color, 1.1))),
            ]
          : []),
      ],
    },
  ],
})

// ---- the figure
const figureFile = '/data/Heavy/Tube Figure/Tube Figure.dsf'
const uvFile = '/data/Heavy/Tube Figure/UV Sets/Base.dsf'
const body = tube({ segments: 160, rings: 150, y0: 4, y1: 166, caps: true, radius: (y, a) => 14 + 3 * Math.sin(y / 9) + 1.5 * Math.cos(a * 3), surfaces: surfaceAt })
write(
  'data/Heavy/Tube Figure/Tube Figure.dsf',
  gzipSync(
    JSON.stringify({
      file_version: '0.6.0.0',
      asset_info: { id: encodeURI(figureFile), type: 'figure' },
      geometry_library: [
        {
          id: 'TubeFigure-1',
          name: 'TubeFigure',
          label: 'Tube Figure',
          type: 'subdivision_surface',
          edge_interpolation_mode: 'edges_only',
          vertices: { count: body.V.length, values: body.V },
          polygon_groups: { count: 1, values: ['Body'] },
          polygon_material_groups: { count: SURFACES.length, values: SURFACES.map(([name]) => name) },
          polylist: { count: body.P.length, values: body.P },
          default_uv_set: `${encodeURI(uvFile)}#Base`,
        },
      ],
      node_library: [{ id: 'TubeFigure', name: 'TubeFigure', label: 'Tube Figure', type: 'figure', rotation_order: 'YZX', center_point: vec(0, 0, 0) }, ...bones('TubeFigure')],
      modifier_library: [skin(body.V, 'TubeFigure', 'TubeFigure-1')],
      material_library: SURFACES.map(([name], i) => material(name, 'TubeFigure-1', name, [0.85 + i * 0.01, 0.65 + i * 0.005, 0.55], true)),
    }),
  ),
)
write(
  'data/Heavy/Tube Figure/UV Sets/Base.dsf',
  JSON.stringify({
    file_version: '0.6.0.0',
    asset_info: { id: encodeURI(uvFile), type: 'uv_set' },
    uv_set_library: [{ id: 'Base', name: 'Base', label: 'Base', vertex_count: body.V.length, uvs: { count: body.uvs.length, values: body.uvs }, polygon_vertex_indices: body.overrides }],
  }),
)

// ---- morphs: one full-body shape and 40 local ones, each a band of rings pushed out
const morphs = []
const morph = (name, deltas) => {
  const file = `/data/Heavy/Tube Figure/Morphs/${name}.dsf`
  write(
    `data/Heavy/Tube Figure/Morphs/${name}.dsf`,
    JSON.stringify({
      file_version: '0.6.0.0',
      asset_info: { id: encodeURI(file), type: 'modifier' },
      modifier_library: [
        {
          id: name,
          name,
          parent: `${encodeURI(figureFile)}#TubeFigure`,
          channel: { id: 'value', type: 'float', label: name, value: 0, min: 0, max: 1 },
          morph: { vertex_count: body.V.length, deltas: { count: deltas.length, values: deltas } },
        },
      ],
    }),
  )
  morphs.push({ name, file })
}
morph('Body Weight', body.V.map(([x, y, z], i) => [i, +(x * 0.15).toFixed(4), 0, +(z * 0.15).toFixed(4)]))
for (let k = 0; k < 40; k++) {
  const lo = 4 + k * 4, hi = lo + 12
  const d = []
  body.V.forEach(([x, y, z], i) => {
    if (y >= lo && y <= hi) {
      const w = Math.sin(((y - lo) / (hi - lo)) * Math.PI) * 0.2
      d.push([i, +(x * w).toFixed(4), 0, +(z * w).toFixed(4)])
    }
  })
  morph(`Band ${String(k).padStart(2, '0')}`, d)
}
write(
  'People/Heavy/Tube Figure.duf',
  JSON.stringify({
    file_version: '0.6.0.0',
    asset_info: { id: '/People/Heavy/Tube%20Figure.duf', type: 'character' },
    scene: {
      nodes: [
        { id: 'TubeFigure', url: `${encodeURI(figureFile)}#TubeFigure`, name: 'TubeFigure', label: 'Tube Figure', geometries: [{ id: 'TubeFigure-1', url: `${encodeURI(figureFile)}#TubeFigure-1` }] },
        { id: 'hip', url: `${encodeURI(figureFile)}#hip`, parent: '#TubeFigure' },
      ],
      modifiers: morphs.map((m) => ({ id: m.name, url: `${encodeURI(m.file)}#${encodeURIComponent(m.name)}`, parent: '#TubeFigure', channel: { id: 'value', current_value: 0.5 } })),
    },
  }),
)

// ---- a conforming shirt: an open tube just outside the torso, with the same bones
const shirtFile = '/data/Heavy/Shirt/Shirt.dsf'
const shirtUvFile = '/data/Heavy/Shirt/UV Sets/Base.dsf'
const shirt = tube({ segments: 160, rings: 64, y0: 70, y1: 140, caps: false, radius: (y, a) => 14 + 3 * Math.sin(y / 9) + 1.5 * Math.cos(a * 3) + 1.2 })
write(
  'data/Heavy/Shirt/Shirt.dsf',
  gzipSync(
    JSON.stringify({
      file_version: '0.6.0.0',
      asset_info: { id: encodeURI(shirtFile), type: 'figure' },
      geometry_library: [
        {
          id: 'Shirt-1',
          name: 'Shirt',
          label: 'Shirt',
          type: 'subdivision_surface',
          vertices: { count: shirt.V.length, values: shirt.V },
          polygon_groups: { count: 1, values: ['Shirt'] },
          polygon_material_groups: { count: 2, values: ['Cloth', 'Collar'] },
          polylist: { count: shirt.P.length, values: shirt.P },
          // UVs, as every textured item has: without them each pixel samples one texel
          default_uv_set: `${encodeURI(shirtUvFile)}#Base`,
        },
      ],
      node_library: [{ id: 'Shirt', name: 'Shirt', label: 'Shirt', type: 'figure', rotation_order: 'YZX', center_point: vec(0, 0, 0) }, ...bones('Shirt')],
      modifier_library: [skin(shirt.V, 'Shirt', 'Shirt-1')],
      material_library: [material('Cloth', 'Shirt-1', 'Cloth', [0.2, 0.3, 0.6]), material('Collar', 'Shirt-1', 'Collar', [0.9, 0.9, 0.9])],
    }),
  ),
)
write(
  'data/Heavy/Shirt/UV Sets/Base.dsf',
  JSON.stringify({
    file_version: '0.6.0.0',
    asset_info: { id: encodeURI(shirtUvFile), type: 'uv_set' },
    uv_set_library: [{ id: 'Base', name: 'Base', label: 'Base', vertex_count: shirt.V.length, uvs: { count: shirt.uvs.length, values: shirt.uvs }, polygon_vertex_indices: shirt.overrides }],
  }),
)
write(
  'People/Heavy/Shirt.duf',
  JSON.stringify({
    file_version: '0.6.0.0',
    asset_info: { id: '/People/Heavy/Shirt.duf', type: 'wearable' },
    scene: {
      nodes: [
        { id: 'Shirt', url: `${encodeURI(shirtFile)}#Shirt`, name: 'Shirt', label: 'Shirt', parent: 'name://@selection', conform_target: 'name://@selection', geometries: [{ id: 'Shirt-1', url: `${encodeURI(shirtFile)}#Shirt-1` }] },
        { id: 'hip', url: `${encodeURI(shirtFile)}#hip`, parent: '#Shirt' },
      ],
    },
  }),
)
console.log(`heavy library written to ${root}: figure ${body.V.length} vertices, shirt ${shirt.V.length}, ${morphs.length} morphs, ${maps} maps`)
