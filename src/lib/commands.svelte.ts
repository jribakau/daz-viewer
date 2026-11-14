// Every command the app offers by name: the toolbar's File menu, the keyboard and the command
// palette (Ctrl+K) all read this one list, so a command's label, shortcut and whether it can run now
// are said once. A command that can't run now is shown dimmed and its key does nothing.

import { app } from './state/app.svelte'
import { native } from './state/native.svelte'
import { openDialog, openSceneDialog, pickToInstall, saveScene, saveScreenshot } from './actions'
import {
  addCamera,
  addGroup,
  addLight,
  dropSelected,
  duplicateSelected,
  groupSelected,
  lookThrough,
  newScene,
  nudgeSelected,
  nextCamera,
  removeSelection,
  selectAll,
  setTransformMode,
  hiddenFromCamera,
  showAllToCamera,
  toggleSelectionHidden,
  toggleSelectionOffCamera,
  toggleIsolate,
  ungroupSelected,
} from './native/sceneActions'
import { redo, undo, undoHistory } from './undo/history.svelte'
import { TABS, selectTab, tabAvailable } from './state/tabs.svelte'
import type { DisplayMode, ViewName } from './options'
import type { IconName } from './ui/icons'
import { formatBinding, matches, parseBinding, type Binding } from './ui/keys'
import { wipe } from './native/wipe.svelte'
import { play } from './play.svelte'

export interface Command {
  id: string
  label: string
  group: 'File' | 'Edit' | 'Add' | 'View' | 'Display' | 'Panels' | 'Help'
  icon?: IconName
  /** Its shortcuts, as `keys.ts` reads them; the first is the one menus show. */
  keys?: string[]
  /** Shortcuts that work while typing in a field too (the palette's own). */
  globalKeys?: string[]
  /** More words the palette finds it by. */
  keywords?: string
  /** Whether it can run now. */
  enabled?: () => boolean
  run: () => unknown
}

const hasRenderer = () => !!native.base
const hasScene = () => native.props.length > 0
/** A load or a wear is running: clearing, saving or replacing the scene waits for it. */
const working = () => !!app.busy || !!native.runningJob
const selected = () => !!native.selectedProp
/** The move, rotate and scale gizmo shows on a selected prop outside the Pose, Physics, Material and Wardrobe tabs. */
export const gizmoActive = () => selected() && app.tab !== 'pose' && app.tab !== 'physics' && app.tab !== 'material' && app.tab !== 'clothes'

const look = (name: ViewName) => () => native.cmd('camera.view', { name }).catch(() => {})
const display = (mode: DisplayMode) => () => app.setView({ display: mode })

const VIEWS: [ViewName, string, string][] = [
  ['front', 'Front view', '1'],
  ['back', 'Back view', 'Ctrl+1'],
  ['right', 'Right view', '3'],
  ['left', 'Left view', 'Ctrl+3'],
  ['top', 'Top view', '7'],
  ['bottom', 'Bottom view', 'Ctrl+7'],
]

// the arrow keys move along X and Z, Page Up and Down along Y
const NUDGES: [0 | 1 | 2, 1 | -1, string, string][] = [
  [0, -1, 'ArrowLeft', 'left (−X)'],
  [0, 1, 'ArrowRight', 'right (+X)'],
  [2, -1, 'ArrowUp', 'back (−Z)'],
  [2, 1, 'ArrowDown', 'forward (+Z)'],
  [1, 1, 'PageUp', 'up (+Y)'],
  [1, -1, 'PageDown', 'down (−Y)'],
]

const DISPLAYS: [DisplayMode, string][] = [
  ['shaded', 'Shaded'],
  ['clay', 'Clay'],
  ['wireframe', 'Wireframe'],
  ['normals', 'Normals'],
  ['exposure', 'False-colour exposure'],
  ['material', 'Material colours'],
  ['object', 'Object colours'],
  ['density', 'Triangle density'],
  ['facing', 'Back-facing normals'],
  ['time', 'Frame time map'],
  ['samples', 'Still samples map'],
]

export const COMMANDS: readonly Command[] = [
  // ---- File
  { id: 'file.new', group: 'File', label: 'New scene', icon: 'file-plus', keys: ['Ctrl+N'], keywords: 'clear empty', enabled: () => hasRenderer() && !working(), run: newScene },
  { id: 'file.open', group: 'File', label: 'Open…', icon: 'folder', keys: ['Ctrl+O'], keywords: 'add figure model duf gltf glb obj hdr exr fvscene', enabled: () => !app.busy, run: openDialog },
  { id: 'file.openScene', group: 'File', label: 'Open scene…', icon: 'folder', keywords: 'load fvscene', enabled: () => hasRenderer() && !working(), run: openSceneDialog },
  { id: 'file.save', group: 'File', label: 'Save scene', icon: 'save', keys: ['Ctrl+Shift+S'], keywords: 'fvscene', enabled: () => hasScene() && !working(), run: () => saveScene() },
  { id: 'file.saveAs', group: 'File', label: 'Save scene as…', icon: 'save', keywords: 'fvscene copy', enabled: () => hasScene() && !working(), run: () => saveScene({ as: true }) },
  { id: 'file.saveImage', group: 'File', label: 'Save image', icon: 'image', keys: ['Ctrl+S'], keywords: 'screenshot png frame', enabled: hasRenderer, run: saveScreenshot },
  { id: 'file.export', group: 'File', label: 'Export…', icon: 'export', keys: ['Ctrl+E'], keywords: 'render image resolution glb turntable sequence', enabled: hasRenderer, run: () => (app.exportOpen = true) },
  { id: 'file.library', group: 'File', label: 'Library', icon: 'library', keys: ['L'], keywords: 'browse daz products clothing hair poses', run: () => app.openLibrary() },
  { id: 'file.install', group: 'File', label: 'Install…', icon: 'download', keywords: 'archive zip rar 7z product package folder', run: pickToInstall },
  { id: 'file.preferences', group: 'File', label: 'Preferences…', icon: 'settings', keys: ['Ctrl+,'], keywords: 'settings options content library folder texture shader cache', run: () => (app.prefsOpen = true) },

  // ---- Edit
  { id: 'edit.undo', group: 'Edit', label: 'Undo', icon: 'undo', keys: ['Ctrl+Z'], enabled: () => !!undoHistory.undo && !undoHistory.busy, run: () => undo() },
  { id: 'edit.redo', group: 'Edit', label: 'Redo', icon: 'redo', keys: ['Ctrl+Shift+Z', 'Ctrl+Y'], enabled: () => !!undoHistory.redo && !undoHistory.busy, run: () => redo() },
  { id: 'edit.duplicate', group: 'Edit', label: 'Duplicate the selected prop', icon: 'copy', keys: ['Ctrl+D'], enabled: () => selected() && !app.duplicating, run: duplicateSelected },
  { id: 'edit.remove', group: 'Edit', label: 'Remove the selected prop, or hide the selected part of a set', icon: 'trash', keys: ['Delete'], keywords: 'delete', enabled: selected, run: removeSelection },
  { id: 'edit.deselect', group: 'Edit', label: 'Select nothing', keys: ['Escape'], keywords: 'deselect clear selection', run: () => native.cmd('select', { prop: null }, { touch: false }).catch(() => {}) },
  { id: 'edit.selectAll', group: 'Edit', label: 'Select every prop', keys: ['Ctrl+A'], keywords: 'all selection', enabled: hasScene, run: selectAll },
  { id: 'edit.hide', group: 'Edit', label: 'Hide or show the selection', icon: 'eye-off', keys: ['H'], keywords: 'visible visibility toggle', enabled: selected, run: () => toggleSelectionHidden() },
  {
    id: 'edit.hideFromCamera',
    group: 'Edit',
    label: 'Hide the selection from the camera only, or show it to it again',
    icon: 'camera-off',
    keys: ['Shift+H'],
    keywords: 'cutaway wall see through look through invisible off camera light shadow softbox',
    enabled: selected,
    run: () => toggleSelectionOffCamera(),
  },
  {
    id: 'edit.showAllToCamera',
    group: 'Edit',
    label: 'Show everything hidden from the camera',
    icon: 'camera',
    keywords: 'cutaway wall off camera restore all',
    enabled: () => {
      const hidden = hiddenFromCamera()
      return hidden.props.length + hidden.nodes.length > 0
    },
    run: () => showAllToCamera(),
  },
  { id: 'edit.group', group: 'Edit', label: 'Group the selection', icon: 'group', keys: ['Ctrl+G'], keywords: 'group carrier parent together', enabled: selected, run: groupSelected },
  { id: 'edit.ungroup', group: 'Edit', label: 'Ungroup', icon: 'group', keys: ['Ctrl+Shift+G'], keywords: 'ungroup break apart', enabled: () => native.prop(native.selectedProp)?.kind === 'group', run: ungroupSelected },
  { id: 'edit.move', group: 'Edit', label: 'Move the selected prop', icon: 'move', keys: ['W'], keywords: 'gizmo translate', enabled: gizmoActive, run: () => setTransformMode('move') },
  { id: 'edit.rotate', group: 'Edit', label: 'Rotate the selected prop', icon: 'rotate', keys: ['E'], keywords: 'gizmo turn', enabled: gizmoActive, run: () => setTransformMode('rotate') },
  { id: 'edit.scale', group: 'Edit', label: 'Scale the selected prop', icon: 'scale', keys: ['R'], keywords: 'gizmo size', enabled: gizmoActive, run: () => setTransformMode('scale') },
  { id: 'edit.drop', group: 'Edit', label: 'Drop the selected prop to the ground', icon: 'drop', keys: ['End'], keywords: 'floor rest place snap down land', enabled: selected, run: dropSelected },
  { id: 'edit.space', group: 'Edit', label: "Gizmo along the world's axes or the prop's own", keys: ['X'], keywords: 'local world space axes orientation', run: () => app.setView({ space: app.settings.view.space === 'local' ? 'world' : 'local' }) },
  { id: 'edit.snap', group: 'Edit', label: 'Snap the gizmo on or off', icon: 'magnet', keys: ['Shift+X'], keywords: 'grid steps increment', run: () => app.setView({ snap: !app.settings.view.snap }) },
  ...NUDGES.flatMap(([axis, sign, key, label]): Command[] => [
    { id: `edit.nudge.${key}`, group: 'Edit', label: `Nudge the selection ${label}`, keys: [key], keywords: 'move arrow step snap', enabled: gizmoActive, run: () => nudgeSelected(axis, sign) },
    { id: `edit.nudge.${key}.far`, group: 'Edit', label: `Nudge the selection ${label}, ten steps`, keys: [`Shift+${key}`], keywords: 'move arrow step snap', enabled: gizmoActive, run: () => nudgeSelected(axis, sign, true) },
  ]),

  // ---- Add
  { id: 'add.camera', group: 'Add', label: 'Camera from view', icon: 'camera', keywords: 'add shot', enabled: hasRenderer, run: addCamera },
  { id: 'add.point', group: 'Add', label: 'Point light', icon: 'bulb', keywords: 'add lamp', enabled: hasRenderer, run: () => addLight('point') },
  { id: 'add.spot', group: 'Add', label: 'Spot light', icon: 'spot', keywords: 'add cone', enabled: hasRenderer, run: () => addLight('spot') },
  { id: 'add.directional', group: 'Add', label: 'Directional light', icon: 'sun', keywords: 'add sun parallel', enabled: hasRenderer, run: () => addLight('directional') },
  { id: 'add.group', group: 'Add', label: 'Group', icon: 'group', keywords: 'add empty null folder carrier', enabled: hasRenderer, run: addGroup },

  // ---- View
  {
    id: 'view.play',
    group: 'View',
    label: 'Play: walk about in first person and fly the ship',
    icon: 'gamepad',
    keys: ['P'],
    keywords: 'game first person walk fly ship spaceship pilot fps controller',
    enabled: hasRenderer,
    run: () => play.toggle(),
  },
  { id: 'view.restartRenderer', group: 'View', label: 'Restart the renderer', icon: 'reset', keywords: 'hung stuck frozen', run: () => void native.restart() },
  { id: 'view.frame', group: 'View', label: 'Frame the selection, or everything', icon: 'frame', keys: ['F'], keywords: 'fit zoom focus selection scene', enabled: hasRenderer, run: () => native.cmd('camera.frame', selected() ? { selected: true } : {}).catch(() => {}) },
  { id: 'view.frameAll', group: 'View', label: 'Frame all', icon: 'frame', keys: ['Shift+F'], keywords: 'fit zoom scene', enabled: hasRenderer, run: () => native.cmd('camera.frame').catch(() => {}) },
  { id: 'view.frameSelected', group: 'View', label: 'Frame selected', icon: 'frame', keywords: 'fit zoom selection', enabled: selected, run: () => native.cmd('camera.frame', { selected: true }).catch(() => {}) },
  { id: 'view.isolate', group: 'View', label: 'Isolate the selection, or show everything again', icon: 'isolate', keys: ['I'], keywords: 'solo hide others alone focus', enabled: () => selected() || native.solo.length > 0, run: toggleIsolate },
  ...VIEWS.map(([name, label, key]): Command => ({ id: `view.${name}`, group: 'View', label, keys: [key], keywords: 'camera look', enabled: hasRenderer, run: look(name) })),
  { id: 'view.threeQuarter', group: 'View', label: 'Three-quarter view', keywords: 'camera look', enabled: hasRenderer, run: look('threeQuarter') },
  { id: 'view.nextCamera', group: 'View', label: 'Look through the next camera', icon: 'camera', keys: ['0'], keywords: 'cycle cameras', enabled: hasRenderer, run: nextCamera },
  { id: 'view.free', group: 'View', label: 'Back to the free view', icon: 'viewfinder', keys: ['Numpad5'], keywords: 'perspective camera', enabled: () => !!native.viewCamera, run: () => lookThrough(null) },

  // ---- Display
  ...DISPLAYS.map(([mode, label]): Command => ({ id: `display.${mode}`, group: 'Display', label: `${label} display`, keywords: 'shading mode', run: display(mode) })),
  { id: 'display.wipe', group: 'Display', label: 'Keep this frame and wipe against it, or end the wipe', keywords: 'compare split snapshot before after', enabled: hasRenderer, run: () => (wipe.on ? wipe.end() : wipe.keep()) },
  { id: 'display.grid', group: 'Display', label: 'Show or hide the grid', icon: 'grid', keys: ['G'], keywords: 'floor toggle', run: () => app.setView({ grid: !app.settings.view.grid }) },
  { id: 'display.helpers', group: 'Display', label: 'Show or hide camera and light markers', keywords: 'helpers toggle', run: () => app.setView({ helpers: !app.settings.view.helpers }) },
  { id: 'display.gizmo', group: 'Display', label: 'Show or hide the axis gizmo', keywords: 'toggle orientation', run: () => app.setView({ gizmo: !app.settings.view.gizmo }) },
  { id: 'display.stats', group: 'Display', label: 'Show or hide performance stats', keywords: 'fps gpu toggle', run: () => app.setView({ stats: !app.settings.view.stats }) },

  // ---- Panels
  ...TABS.map((t): Command => ({ id: `panel.${t.id}`, group: 'Panels', label: `${t.label} tab`, icon: t.icon, keywords: `go to panel ${t.title}`, enabled: () => tabAvailable(t.id), run: () => selectTab(t.id) })),

  // ---- Help
  { id: 'help.commands', group: 'Help', label: 'Commands and keyboard shortcuts', icon: 'keyboard', keys: ['Ctrl+K', '?', 'F1'], globalKeys: ['Ctrl+K', 'F1'], keywords: 'palette help keys', run: () => (app.paletteOpen = !app.paletteOpen) },
]

export const commandById = (id: string) => COMMANDS.find((c) => c.id === id)

export const canRun = (c: Command) => !c.enabled || c.enabled()

/** A command as a menu's item: its label, icon, first shortcut and whether it can run now. */
export function menuItem(id: string): { label: string; icon?: IconName; keys?: string; disabled: boolean; run: () => void } {
  const c = commandById(id)
  if (!c) throw new Error(`No command ${id}`)
  return { label: c.label, icon: c.icon, keys: c.keys?.[0] ? formatBinding(c.keys[0]) : undefined, disabled: !canRun(c), run: () => runCommand(c) }
}

/** Runs a command if it can run now. */
export function runCommand(c: Command) {
  if (canRun(c)) void c.run()
}

// every binding parsed once, in the list's order: the first command a press matches takes it
const BINDINGS: { c: Command; b: Binding; global: boolean }[] = COMMANDS.flatMap((c) => (c.keys ?? []).map((k) => ({ c, b: parseBinding(k), global: !!c.globalKeys?.includes(k) })))

// the inputs nothing is typed into: focus stays on a slider or a switch after using it
const NOT_TYPED = /^(range|checkbox|radio|color|button|submit|reset|file|image)$/i

/** Whether a key went to a field being typed in, where only the global shortcuts act. */
function isField(e: KeyboardEvent) {
  const target = e.target as (Element & { type?: string; isContentEditable?: boolean }) | null
  switch (target?.tagName) {
    case 'TEXTAREA':
      return true
    case 'INPUT':
      return !NOT_TYPED.test(target.type ?? 'text')
    // a select's letters and arrows choose in it; Ctrl's are not for it
    case 'SELECT':
      return !e.ctrlKey && !e.metaKey
    default:
      return !!target?.isContentEditable
  }
}

/**
 * F5 and Ctrl+R, which the webview leaves on: a reload keeps the renderer and its scene and forgets
 * that the scene is unsaved, its undo and its file, so the next close deletes the crash copy unasked.
 */
function isReload(e: KeyboardEvent) {
  return e.key === 'F5' || e.key === 'BrowserRefresh' || (e.ctrlKey && e.key.toLowerCase() === 'r')
}

/** The webview's own right-click menu has Refresh in it (see isReload). A field being typed in keeps its copy and paste. */
export function handleContextMenu(e: MouseEvent) {
  if (!isField(e as unknown as KeyboardEvent)) e.preventDefault()
}

/** A key pressed in the window: runs the command it is the shortcut of. */
export function handleKey(e: KeyboardEvent) {
  if (isReload(e)) {
    e.preventDefault()
    return
  }
  // the export and preferences dialogs and the library own the keyboard while open (the Library's Escape is its own)
  if (app.exportOpen || app.prefsOpen || app.libraryOpen) return
  // the palette takes the keyboard too: its own keys work, the rest wait until it closes
  if (app.paletteOpen && e.key === 'Escape') {
    e.preventDefault()
    app.paletteOpen = false
    return
  }
  const typing = isField(e) || app.paletteOpen
  const hit = BINDINGS.find((x) => (x.global || !typing) && matches(x.b, e))
  if (!hit) return
  e.preventDefault()
  // a key held down runs its command once: R held would flip the renderer back and forth. Undo and
  // redo step on while held, as everywhere.
  if (e.repeat && !repeats(hit.c.id)) return
  runCommand(hit.c)
}

const REPEATS = new Set(['edit.undo', 'edit.redo'])
// a nudge steps on while its key is held, as undo does
const repeats = (id: string) => REPEATS.has(id) || id.startsWith('edit.nudge.')
