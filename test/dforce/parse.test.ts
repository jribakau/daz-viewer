// dForce modifiers as a wearable .duf stores them: a node modifier plus per-surface settings
// whose groups name the material, with a material channel able to override.

import { describe, expect, it } from 'vitest'
import { buildDforce, isSimulated, simulationKind } from '../../src/lib/loaders/dson/dforce'
import { norm, type Channel } from '../../src/lib/materials/parse/dson'

function channels(entries: [string, number | boolean][]) {
  return {
    type: 'studio_modifier_channels',
    channels: entries.map(([id, value]) => ({ channel: { id, type: typeof value === 'boolean' ? 'bool' : 'float', value, current_value: value } })),
  }
}

const quad = {
  vertices: { values: [[0, 0, 0], [1, 0, 0], [1, 1, 0], [0, 1, 0]] },
  polylist: { values: [[0, 0, 0, 1, 2, 3]] },
  polygon_material_groups: { values: ['Skirt'] },
}

function scene(surface: [string, number | boolean][], node: [string, number | boolean][] = [['Simulation Object Type', 1]]) {
  return {
    modifier_library: [
      { id: 'dForce Simulation', extra: [{ type: 'studio/modifier/dynamic_simulation', vertex_count: 4 }, channels(node)] },
      { id: 'DZ__SPS_Skirt', extra: [{ type: 'studio/simulation_settings/dynamic_simulation' }, channels(surface)] },
    ],
    scene: {
      modifiers: [
        { id: 'dForce Simulation', url: '#dForce%20Simulation', parent: '#Skirt', extra: [{ type: 'studio/modifier/dynamic_simulation' }] },
        { id: 'DZ__SPS_Skirt-1', url: '#DZ__SPS_Skirt', parent: '#geometry', groups: ['Skirt'], extra: [{ type: 'studio/simulation_settings/dynamic_simulation' }] },
      ],
    },
  }
}

describe('dForce parse', () => {
  it('reads the node kind and the surface grouped onto the material', () => {
    const doc = scene([
      ['Dynamics Strength', 1],
      ['Stretch Stiffness', 0.4],
      ['Contraction-Expansion Ratio', 0.97],
      ['Collision Layer', 2],
      ['Collision Offset', 0.3],
    ])
    expect(simulationKind(doc, null, 'Skirt', 'geometry')).toBe('dynamic')
    const data = buildDforce(doc, null, 'Skirt', 'geometry', quad)
    expect(data?.kind).toBe('dynamic')
    expect(data?.stretch[0]).toBeCloseTo(0.4)
    expect(data?.contraction[0]).toBeCloseTo(0.97)
    expect(data?.layer[0]).toBe(2)
    expect(data?.offset[0]).toBeCloseTo(0.3)
    expect(data?.strength[0]).toBeCloseTo(1)
  })

  it('multiplies influence weights into the strength', () => {
    const doc = scene([['Dynamics Strength', 1]])
    const mod = doc.modifier_library[0]
    ;(mod.extra as unknown[]).push({ type: 'studio/modifier/dynamic_simulation', id: 'Influence Weights', values: [[0, 0], [1, 0.5]] })
    const data = buildDforce(doc, null, 'Skirt', 'geometry', quad)
    expect(data?.strength[0]).toBeCloseTo(0)
    expect(data?.strength[1]).toBeCloseTo(0.5)
    expect(data?.strength[2]).toBeCloseTo(1)
  })

  it('lets a material channel override the modifier', () => {
    const doc = scene([['Stretch Stiffness', 0.8]])
    const over = new Map<string, Map<string, Channel>>()
    over.set('Skirt', new Map([[norm('Stretch Stiffness'), { value: 0.15, image: null }]]))
    const data = buildDforce(doc, null, 'Skirt', 'geometry', quad, over)
    expect(data?.stretch[0]).toBeCloseTo(0.15)
  })

  it('keeps a surface with Collide off in the simulation', () => {
    const doc = scene([['Collide', false]])
    const data = buildDforce(doc, null, 'Skirt', 'geometry', quad)
    expect(data?.surfaceVisible[0]).toBe(1)
    expect(data?.surfaceCollide[0]).toBe(0)
  })

  it('does not simulate strand hair, which has no polygons', () => {
    const doc = scene([])
    const strands = { vertices: quad.vertices, polyline_list: { values: [[0, 0, 0, 1, 2, 3]] }, polygon_material_groups: quad.polygon_material_groups }
    const data = buildDforce(doc, null, 'Skirt', 'geometry', strands)
    expect(data?.kind).toBe('dynamic')
    expect(isSimulated(data)).toBe(false)
    expect(isSimulated(buildDforce(doc, null, 'Skirt', 'geometry', quad))).toBe(true)
  })

  it('treats a static surface as a collider', () => {
    const doc = scene([], [['Simulation Object Type', 0]])
    expect(simulationKind(doc, null, 'Skirt', 'geometry')).toBe('static')
  })
})
