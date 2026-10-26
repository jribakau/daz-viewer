import { describe, expect, it } from 'vitest'
import { scoreCommand, searchCommands } from '../../src/lib/ui/commandSearch'

const LIST = [
  { label: 'Save image', group: 'File', keywords: 'screenshot png' },
  { label: 'Save scene', group: 'File' },
  { label: 'Frame all', group: 'View', keywords: 'fit zoom' },
  { label: 'Point light', group: 'Add', keywords: 'lamp' },
  { label: 'Show or hide the grid', group: 'Display' },
]

describe('command search', () => {
  it('lists every command, in order, for an empty query', () => {
    expect(searchCommands(LIST, '  ').map((c) => c.label)).toEqual(LIST.map((c) => c.label))
  })

  it('needs every word typed, in the label, the group or the keywords', () => {
    expect(searchCommands(LIST, 'save png').map((c) => c.label)).toEqual(['Save image'])
    expect(searchCommands(LIST, 'lamp').map((c) => c.label)).toEqual(['Point light'])
    expect(searchCommands(LIST, 'display grid').map((c) => c.label)).toEqual(['Show or hide the grid'])
    expect(searchCommands(LIST, 'nothing like it')).toEqual([])
  })

  it('puts a label that starts with the query first, then a word that does', () => {
    const list = [
      { label: 'Show or hide the grid', group: 'Display' },
      { label: 'Grid', group: 'Display' },
      { label: 'Backgrid', group: 'Display' },
    ]
    expect(searchCommands(list, 'grid').map((c) => c.label)).toEqual(['Grid', 'Show or hide the grid', 'Backgrid'])
    expect(scoreCommand(list[1], 'gr')).toBeGreaterThan(scoreCommand(list[0], 'gr'))
  })
})
