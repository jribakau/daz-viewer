import { describe, expect, it } from 'vitest'
import { figureFit, fileFits, fitsFromCompat, fitsFromFolder, fitsFromName, stripFigureTokens, suits } from '../src/lib/libraryFigures'

describe('figure fits', () => {
  it('reads a People folder', () => {
    expect(fitsFromFolder('People/Genesis 8.1 Female/Clothing/Coat.duf')).toEqual([{ gen: 'g81', gender: 'female' }])
    expect(fitsFromFolder('People/Genesis 8 Female/Hair/Bob.duf')).toEqual([{ gen: 'g8', gender: 'female' }])
    expect(fitsFromFolder('People/Genesis 9/Characters/Mirel.duf')).toEqual([{ gen: 'g9' }])
    expect(fitsFromFolder('People/Genesis 3 Male/Clothing/Shirt.duf')).toEqual([{ gen: 'g3', gender: 'male' }])
    expect(fitsFromFolder('Props/Chair.duf')).toEqual([])
  })

  it('reads a compatibility', () => {
    expect(fitsFromCompat('/Genesis 9/Base')).toEqual({ gen: 'g9' })
    expect(fitsFromCompat('/Genesis 8/Female')).toEqual({ gen: 'g8', gender: 'female' })
    expect(fitsFromCompat('/Genesis 8.1/Female')).toEqual({ gen: 'g81', gender: 'female' })
    expect(fitsFromCompat('/AnySurface')).toBe('neutral')
    expect(fitsFromCompat('/dForce Casual Bow Suit/CBSO Coat')).toBeNull()
  })

  it('reads a name', () => {
    expect(fitsFromName('Moyu Vogue Tall Boots G9')).toEqual([{ gen: 'g9' }])
    expect(fitsFromName('Moyu Vogue Tall Boots G8F')).toEqual([{ gen: 'g8', gender: 'female' }])
    expect(fitsFromName('Boots G8.1F')).toEqual([{ gen: 'g81', gender: 'female' }])
    expect(fitsFromName('Coat for Genesis 9, 8 and 8.1 Female').map((f) => f.gen).sort()).toEqual(['g8', 'g81', 'g9'])
    expect(fitsFromName('Coat for Genesis 9, 8 and 8.1 Female').every((f) => f.gender === 'female')).toBe(true)
  })

  it('prefers the file name, and takes a gender the folder knows', () => {
    expect(fileFits({ rel: 'People/Genesis 8 Female/Clothing/Moyu/Boots G8.duf', name: 'Boots G8' })).toEqual([{ gen: 'g8', gender: 'female' }])
    expect(fileFits({ rel: 'People/Genesis 9/Clothing/Coat.duf', name: 'Coat', meta: { compatibilities: ['/Genesis 9/Base'] } })).toEqual([{ gen: 'g9' }])
    expect(fileFits({ rel: 'Props/Mug.duf', name: 'Mug', meta: { compatibilities: ['/AnySurface'] } })).toEqual([])
  })

  it('strips the generation so two copies share a key', () => {
    expect(stripFigureTokens('Moyu Vogue Tall Boots G9')).toBe(stripFigureTokens('Moyu Vogue Tall Boots G8'))
    expect(stripFigureTokens('Coat for Genesis 9 Female')).toBe('coat')
  })

  it('matches 8 with 8.1 and requires a gender only when both sides know it', () => {
    expect(suits([], { gen: 'g9', gender: 'female' })).toBe(true)
    expect(suits([{ gen: 'g8', gender: 'female' }], { gen: 'g81', gender: 'female' })).toBe(true)
    expect(suits([{ gen: 'g8', gender: 'female' }], { gen: 'g8', gender: 'male' })).toBe(false)
    expect(suits([{ gen: 'g8' }], { gen: 'g8', gender: 'female' })).toBe(true)
    expect(suits([{ gen: 'g9' }], { gen: 'g8', gender: 'female' })).toBe(false)
    expect(suits([{ gen: 'g9' }], null)).toBe(true)
  })

  it("reads a figure prop's generation, else the folder it was opened from", () => {
    expect(figureFit({ generation: 'Genesis 9 Female', source: 'People/Genesis 8 Female/Victoria 8.duf' })).toEqual({ gen: 'g9', gender: 'female' })
    expect(figureFit({ generation: 'Genesis 8.1 Male' })).toEqual({ gen: 'g81', gender: 'male' })
    expect(figureFit({ source: 'People/Genesis 8 Female/Characters/Rachael.duf' })).toEqual({ gen: 'g8', gender: 'female' })
    expect(figureFit({ generation: '', source: 'Props/Chair.duf' })).toBeNull()
    expect(figureFit(null)).toBeNull()
  })
})
