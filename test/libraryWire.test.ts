// What the Library tells the renderer a DAZ object is, and what a card says its click does.

import { describe, expect, it } from 'vitest'
import { addVerb, wireKind } from '../src/lib/libraryWire'

describe('wireKind', () => {
  it('names characters, sets, creatures and vehicles; a plain prop and clothing say nothing', () => {
    expect(wireKind('characters', '', 'People/Genesis 9/Characters/Mirel.duf')).toBe('character')
    expect(wireKind('props', 'Sets', 'Props/Room Set/Room.duf')).toBe('set')
    expect(wireKind('scene', 'Environments', 'Environments/Architecture/XI CAS.duf')).toBe('set')
    expect(wireKind('scene', 'Lights', 'Light Presets/Studio.duf')).toBeUndefined()
    expect(wireKind('props', '', 'Animals/SubDragon/SubDragon.duf')).toBe('creature')
    expect(wireKind('props', '', 'Vehicles/Mercury LXV/Mercury.duf')).toBe('vehicle')
    expect(wireKind('props', '', 'Environments/Props/Bench.duf')).toBe('set')
    expect(wireKind('props', '', 'Props/Chair.duf')).toBeUndefined()
    expect(wireKind('tops', '', 'People/Genesis 9/Clothing/Shirt.duf')).toBeUndefined()
  })
})

describe('addVerb', () => {
  it('adds characters, props and sets, wears clothing and applies presets', () => {
    expect(addVerb({ kind: 'characters', sub: '', role: 'piece' })).toBe('Add')
    expect(addVerb({ kind: 'props', sub: 'Sets', role: 'piece' })).toBe('Add')
    expect(addVerb({ kind: 'scene', sub: 'Environments', role: 'preset' })).toBe('Add')
    expect(addVerb({ kind: 'scene', sub: 'Lights', role: 'preset' })).toBe('Apply')
    expect(addVerb({ kind: 'tops', sub: '', role: 'piece' })).toBe('Wear')
    expect(addVerb({ kind: 'poses', sub: '', role: 'preset' })).toBe('Apply')
  })
})
