// The ERC graph: what formula urls name, and how properties evaluate (stages, clamps, chains,
// splines, cycles).

import { describe, expect, it } from 'vitest'
import { ErcGraph, boneKey, keyOf } from '../../src/lib/pose/erc'

const FILE = 'data/Fig/Morphs/A.dsf'
const push = (url: string) => ({ op: 'push', url })
const val = (v: unknown) => ({ op: 'push', val: v })
const mod = (id: string, formulas: unknown[] = [], channel: object = { value: 0 }) => ({ id, channel, formulas })

describe('keyOf', () => {
  it('reads modifier values and bone properties, with or without a node prefix', () => {
    expect(keyOf('Genesis8Female:#FBMHeavy?value', FILE)).toEqual({ key: 'm:FBMHeavy', file: null })
    expect(keyOf('#FBMHeavy?value/value', FILE)).toEqual({ key: 'm:FBMHeavy', file: null })
    expect(keyOf('Genesis8Female:/data/Fig/Morphs/B%20C.dsf#B%20C?value', FILE)).toEqual({ key: 'm:B C', file: 'data/Fig/Morphs/B C.dsf' })
    expect(keyOf('lShldrBend:/data/Fig/Fig.dsf#lShldrBend?rotation/z', FILE)?.key).toBe('b:lShldrBend:rotation/z')
    expect(keyOf('head:/data/Fig/Fig.dsf#head?center_point/y', FILE)?.key).toBe('b:head:center_point/y')
    expect(keyOf('head:#head?scale/general', FILE)?.key).toBe('b:head:scale/general')
  })

  it('ignores what it cannot read', () => {
    expect(keyOf('#x', FILE)).toBeNull()
    expect(keyOf('#x?visible', FILE)).toBeNull()
    expect(keyOf('head:#head?rotation/w', FILE)).toBeNull()
  })

  it('splits bone keys', () => {
    expect(boneKey('b:l:Shldr:rotation/z')).toEqual({ bone: 'l:Shldr', prop: 'rotation', axis: 'z' })
    expect(boneKey('m:x')).toBeNull()
  })
})

describe('ErcGraph', () => {
  it('adds the sum stage to the base and multiplies by the mult stage, then clamps', () => {
    const g = new ErcGraph()
    g.addDoc(
      {
        modifier_library: [
          mod('CTRL', [{ output: '#Out?value', operations: [push('#CTRL?value'), val(2), { op: 'mult' }] }]),
          mod('Gate', [], { value: true }),
          mod('Out', [{ output: '#Out?value', stage: 'mult', operations: [push('#Gate?value')] }], { value: 0, min: 0, max: 1, clamped: true }),
        ],
      },
      FILE,
    )
    const dials: Record<string, number> = { 'm:CTRL': 0.3, 'm:Out': 0.1 }
    let v = g.evaluator((k) => dials[k])
    expect(v('m:Out')).toBeCloseTo((0.1 + 0.6) * 1)
    expect(v('m:Gate')).toBe(1)
    dials['m:CTRL'] = 2
    v = g.evaluator((k) => dials[k])
    expect(v('m:Out')).toBe(1)
    // the switch off: the mult stage zeroes it
    dials['m:Gate'] = 0
    v = g.evaluator((k) => dials[k])
    expect(v('m:Out')).toBe(0)
  })

  it('follows chains across files and bone inputs', () => {
    const g = new ErcGraph()
    g.addDoc({ modifier_library: [mod('JCM', [{ output: '#JCM?value', operations: [push('lShldr:/data/Fig/Fig.dsf#lShldr?rotation/z'), val(-1 / 90), { op: 'mult' }] }])] }, 'data/Fig/Morphs/JCM.dsf')
    g.addDoc({ modifier_library: [mod('Pose', [{ output: 'lShldr:/data/Fig/Fig.dsf#lShldr?rotation/z', operations: [push('#Pose?value'), val(-45), { op: 'mult' }] }])] }, 'data/Fig/Morphs/Pose.dsf')
    const posed: Record<string, number> = { 'b:lShldr:rotation/z': 0, 'm:Pose': 1, 'm:JCM': 0 }
    const v = g.evaluator((k) => posed[k])
    expect(v('b:lShldr:rotation/z')).toBe(-45)
    expect(v('m:JCM')).toBeCloseTo(0.5)
    expect([...g.inputsOf('m:JCM')].sort()).toEqual(['b:lShldr:rotation/z', 'm:Pose'])
    expect(g.fileOf('Pose')).toBe('data/Fig/Morphs/Pose.dsf')
  })

  it('evaluates splines, which a linear fold cannot', () => {
    const g = new ErcGraph()
    const knot = (x: number, y: number) => val([x, y, 0, 0, 0])
    g.addDoc({ modifier_library: [mod('C', [{ output: '#T?value', operations: [push('#C?value'), knot(0, 0), knot(0.5, 0.1), knot(1, 1), val(3), { op: 'spline_linear' }] }])] }, FILE)
    for (const [x, y] of [
      [0, 0],
      [0.25, 0.05],
      [0.5, 0.1],
      [0.75, 0.55],
      [1, 1],
    ])
      expect(g.evaluator((k) => (k === 'm:C' ? x : k === 'm:T' ? 0 : undefined))('m:T')).toBeCloseTo(y)
  })

  it('reads a property in a cycle as its base, and skips formulas with unknown inputs', () => {
    const g = new ErcGraph()
    g.addDoc(
      {
        modifier_library: [
          mod('A', [{ output: '#B?value', operations: [push('#A?value')] }]),
          mod('B', [
            { output: '#A?value', operations: [push('#B?value')] },
            { output: '#B?value', operations: [push('#Missing?value')] },
          ]),
        ],
      },
      FILE,
    )
    const v = g.evaluator((k) => ({ 'm:A': 1, 'm:B': 0 })[k])
    // A = 1 + B; B = 0 + A, where A reads as its base inside the cycle: 1
    expect(v('m:A')).toBe(2)
    expect(v('m:Missing')).toBeUndefined()
  })

  it('registers a file once', () => {
    const g = new ErcGraph()
    const doc = { modifier_library: [mod('A', [{ output: '#B?value', operations: [push('#A?value')] }])] }
    g.addDoc(doc, FILE)
    g.addDoc(doc, FILE.toUpperCase())
    expect(g.evaluator((k) => ({ 'm:A': 1, 'm:B': 0 })[k])('m:B')).toBe(1)
  })
})
