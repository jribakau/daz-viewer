import { beforeEach, describe, expect, it, vi } from 'vitest'

// the registry's commands call into the app; here they only need to be told apart
const { ran, mark } = vi.hoisted(() => {
  const ran: string[] = []
  return { ran, mark: (name: string) => () => void ran.push(name) }
})
const state = vi.hoisted(() => ({
  app: { busy: null, tab: 'scene', exportOpen: false, prefsOpen: false, libraryOpen: false, paletteOpen: false, duplicating: false, settings: { view: { grid: true, helpers: true, gizmo: true, stats: false } }, setView: vi.fn(), openLibrary: vi.fn() },
  native: { base: 'http://127.0.0.1:1', props: [{ id: 'p:1' }], selectedProp: 'p:1' as string | null, solo: [] as string[], runningJob: null, viewCamera: null, cmd: vi.fn(async () => ({})) },
}))

vi.mock('../src/lib/state/app.svelte', () => ({ app: state.app }))
vi.mock('../src/lib/state/native.svelte', () => ({ native: state.native }))
vi.mock('../src/lib/actions', () => ({ openDialog: mark('open'), openSceneDialog: mark('openScene'), pickToInstall: mark('install'), saveScene: mark('saveScene'), saveScreenshot: mark('saveImage') }))
vi.mock('../src/lib/native/sceneActions', () => ({
  addCamera: mark('addCamera'),
  addGroup: mark('addGroup'),
  addLight: mark('addLight'),
  dropSelected: mark('drop'),
  toggleIsolate: mark('isolate'),
  selectAll: mark('selectAll'),
  toggleSelectionHidden: mark('hide'),
  groupSelected: mark('group'),
  nudgeSelected: (axis: number, sign: number, fast?: boolean) => void ran.push(`nudge ${axis} ${sign}${fast ? ' far' : ''}`),
  ungroupSelected: mark('ungroup'),
  duplicateSelected: mark('duplicate'),
  lookThrough: mark('lookThrough'),
  newScene: mark('new'),
  nextCamera: mark('nextCamera'),
  removeSelection: mark('remove'),
  renderMode: () => 'raster',
  setRenderMode: mark('renderMode'),
  setTransformMode: mark('transform'),
}))
vi.mock('../src/lib/undo/history.svelte', () => ({ undo: mark('undo'), redo: mark('redo'), undoHistory: { undo: 'Move', redo: null, busy: false } }))
vi.mock('../src/lib/state/tabs.svelte', () => ({ TABS: [{ id: 'scene', label: 'Scene', icon: 'layers', title: '' }], selectTab: mark('tab'), tabAvailable: () => true }))

import { COMMANDS, handleKey, menuItem } from '../src/lib/commands.svelte'
import { parseBinding } from '../src/lib/ui/keys'

/** A key press, as the window would see it, aimed at `tag`. */
function key(k: string, opts: { ctrl?: boolean; shift?: boolean; code?: string; tag?: string; type?: string; repeat?: boolean } = {}) {
  const e = {
    key: k,
    repeat: !!opts.repeat,
    code: opts.code ?? '',
    ctrlKey: !!opts.ctrl,
    metaKey: false,
    shiftKey: !!opts.shift,
    altKey: false,
    target: { tagName: opts.tag ?? 'BODY', type: opts.type },
    preventDefault: vi.fn(),
  }
  handleKey(e as unknown as KeyboardEvent)
  return e
}

describe('a reload', () => {
  it('is stopped, as it would forget the scene is unsaved and wipe undo', () => {
    ran.length = 0
    for (const e of [key('F5'), key('r', { ctrl: true }), key('R', { ctrl: true, shift: true }), key('r', { ctrl: true, tag: 'INPUT' })]) expect(e.preventDefault).toHaveBeenCalled()
    expect(ran).toEqual([])
  })
})

describe('the command registry', () => {
  beforeEach(() => {
    ran.length = 0
    state.app.exportOpen = state.app.prefsOpen = state.app.libraryOpen = state.app.paletteOpen = false
    state.native.selectedProp = 'p:1'
  })

  it('gives every shortcut to one command only', () => {
    const seen = new Map<string, string>()
    for (const c of COMMANDS)
      for (const k of c.keys ?? []) {
        const b = parseBinding(k)
        const id = `${b.ctrl}|${b.shift}|${b.alt}|${b.key}`
        expect(seen.get(id), `${k} is ${seen.get(id)}'s and ${c.id}'s`).toBeUndefined()
        seen.set(id, c.id)
      }
  })

  it('drops the selection on End and isolates it on I', () => {
    ran.length = 0
    key('End')
    key('i')
    expect(ran).toEqual(['drop', 'isolate'])
  })

  it('nudges along X and Z with the arrows, Y with Page Up and Down, ten steps with Shift, and steps on while held', () => {
    ran.length = 0
    key('ArrowRight')
    key('ArrowUp', { shift: true })
    key('PageDown', { repeat: true })
    expect(ran).toEqual(['nudge 0 1', 'nudge 2 -1 far', 'nudge 1 -1'])
  })

  it('selects all on Ctrl+A, hides on H and groups on Ctrl+G', () => {
    ran.length = 0
    key('a', { ctrl: true })
    key('h')
    key('g', { ctrl: true })
    expect(ran).toEqual(['selectAll', 'hide', 'group'])
  })

  it('has unique ids', () => {
    expect(new Set(COMMANDS.map((c) => c.id)).size).toBe(COMMANDS.length)
  })

  it('runs the command a key is the shortcut of, and keeps the key from the page', () => {
    const e = key('S', { ctrl: true, shift: true })
    expect(ran).toEqual(['saveScene'])
    expect(e.preventDefault).toHaveBeenCalled()
    key('s', { ctrl: true })
    expect(ran).toEqual(['saveScene', 'saveImage'])
  })

  it('runs a held key’s command once, but for undo and redo, which step on', () => {
    key('s', { ctrl: true })
    key('s', { ctrl: true, repeat: true })
    expect(ran).toEqual(['saveImage'])
    key('z', { ctrl: true })
    key('z', { ctrl: true, repeat: true })
    expect(ran).toEqual(['saveImage', 'undo', 'undo'])
  })

  it('leaves keys typed into a field to the field, but for the palette', () => {
    key('z', { ctrl: true, tag: 'INPUT' })
    key('Delete', { tag: 'TEXTAREA' })
    expect(ran).toEqual([])
    key('k', { ctrl: true, tag: 'INPUT' })
    expect(state.app.paletteOpen).toBe(true)
  })

  it('keeps shortcuts working with focus left on a slider, a switch or a select', () => {
    for (const type of ['range', 'checkbox', 'color']) {
      ran.length = 0
      key('s', { ctrl: true, tag: 'INPUT', type })
      expect(ran, type).toEqual(['saveImage'])
    }
    // a number or text box is typed into, and a select takes its own letters
    ran.length = 0
    key('s', { ctrl: true, tag: 'INPUT', type: 'text' })
    key('s', { ctrl: true, tag: 'INPUT', type: 'number' })
    key('Delete', { tag: 'SELECT' })
    expect(ran).toEqual([])
    key('s', { ctrl: true, tag: 'SELECT' })
    expect(ran).toEqual(['saveImage'])
  })

  it("doesn't run a command that can't run now", () => {
    state.native.selectedProp = null
    key('Delete')
    // nothing to redo
    key('y', { ctrl: true })
    expect(ran).toEqual([])
  })

  it('closes the palette on Escape, wherever the focus is in it, and runs nothing else meanwhile', () => {
    state.app.paletteOpen = true
    key('Delete')
    expect(ran).toEqual([])
    key('Escape')
    expect(state.app.paletteOpen).toBe(false)
    expect(state.native.cmd).not.toHaveBeenCalledWith('select', { prop: null }, { touch: false })
  })

  it('leaves the keyboard to the Library, Export and Preferences while they are open', () => {
    for (const open of ['libraryOpen', 'exportOpen', 'prefsOpen'] as const) {
      state.app.libraryOpen = state.app.exportOpen = state.app.prefsOpen = false
      state.app[open] = true
      const e = key('s', { ctrl: true })
      expect(ran, open).toEqual([])
      expect(e.preventDefault, open).not.toHaveBeenCalled()
    }
  })

  it('opens Preferences on Ctrl+,', () => {
    key(',', { ctrl: true })
    expect(state.app.prefsOpen).toBe(true)
  })

  it('makes a menu item of a command: its label, first key as menus write it, and whether it can run', () => {
    const save = menuItem('file.saveImage')
    expect(save).toMatchObject({ label: 'Save image', icon: 'image', keys: 'Ctrl+S', disabled: false })
    save.run()
    expect(ran).toEqual(['saveImage'])
    expect(menuItem('view.free')).toMatchObject({ keys: 'Numpad 5', disabled: true })
    state.native.selectedProp = null
    expect(menuItem('view.frameSelected').disabled).toBe(true)
    expect(() => menuItem('no.such')).toThrow()
  })

  it('reads the view keys from the number row and the numpad', () => {
    key('1', { code: 'Digit1' })
    key('End', { code: 'Numpad1', ctrl: true })
    expect(state.native.cmd).toHaveBeenCalledWith('camera.view', { name: 'front' })
    expect(state.native.cmd).toHaveBeenCalledWith('camera.view', { name: 'back' })
  })
})
