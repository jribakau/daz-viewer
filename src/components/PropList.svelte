<script lang="ts">
  // The scene's props as an outliner: each under the prop it rides on. A click selects one (as a
  // click on it in the viewport does), Ctrl+click adds or takes one out, Shift+click the rows between;
  // a double click renames it, the eye shows or hides it, a camera's button looks through it, and a
  // right-click opens what can be done to the selection. Dragging a row onto another makes it ride on
  // that one; onto the list's empty space, on nothing. The chips above show one kind, the search box
  // props by name.
  import { native } from '../lib/state/native.svelte'
  import { app } from '../lib/state/app.svelte'
  import { openDialog } from '../lib/actions'
  import { menuItem } from '../lib/commands.svelte'
  import { isDaz, KIND_LABEL, kindIcon, kindLabel, nextSelection, propRows, ridesOn, TREAT_AS, type LightType, type PropInfo, type PropKind } from '../lib/native/props'
  import { addCamera, addGroup, addLight, duplicateSelected, removeSelected } from '../lib/native/sceneActions'
  import Section from './ui/Section.svelte'
  import Icon from './ui/Icon.svelte'
  import Menu, { SEP, type MenuEntry } from './ui/Menu.svelte'
  import ContextMenu, { type ContextEntry } from './ui/ContextMenu.svelte'

  const props = $derived(native.props)
  const selected = $derived(native.selectedProp)
  const chosen = $derived(new Set(native.selectedProps))
  const viewCamera = $derived(native.viewCamera)

  // the chips: each kind in the scene and how many; one chosen shows that kind alone, and search by name
  let only = $state<PropKind | null>(null)
  let search = $state('')
  const kinds = $derived.by(() => {
    const count = new Map<PropKind, number>()
    for (const p of props) count.set(p.kind, (count.get(p.kind) ?? 0) + 1)
    return [...count].sort((a, b) => Object.keys(KIND_LABEL).indexOf(a[0]) - Object.keys(KIND_LABEL).indexOf(b[0]))
  })
  const filtering = $derived(!!only || !!search.trim())
  // filtered, the rows that match, without their tree
  const rows = $derived.by(() => {
    const all = propRows(props)
    if (!filtering) return all
    const words = search.trim().toLowerCase()
    return all.filter((r) => (!only || r.prop.kind === only) && (!words || r.prop.name.toLowerCase().includes(words))).map((r) => ({ ...r, depth: 0 }))
  })
  $effect(() => {
    // a kind no longer in the scene: all again
    if (only && !kinds.some(([k]) => k === only)) only = null
  })

  const fail = (e: unknown) => app.notify(String((e as Error).message ?? e), 'error')

  let renaming = $state<string | null>(null)
  let draft = $state('')
  let dragged = $state<string | null>(null)
  let over = $state<string | null>(null)

  function select(id: string, e?: MouseEvent) {
    const ids = nextSelection(native.selectedProps, id, { ctrl: e?.ctrlKey || e?.metaKey, shift: e?.shiftKey }, rows.map((r) => r.prop.id))
    native.cmd('select', ids.length ? { props: ids } : { prop: null }, { touch: false }).catch(() => {})
  }

  // right-click: on a row not selected, it alone; then what can be done to what is selected
  let menuAt = $state<{ x: number; y: number } | null>(null)
  function openMenu(e: MouseEvent, p: PropInfo) {
    e.preventDefault()
    if (!chosen.has(p.id)) native.cmd('select', { props: [p.id] }, { touch: false }).catch(() => {})
    menuAt = { x: e.clientX, y: e.clientY }
  }
  const menuEntries = $derived.by((): ContextEntry[] => {
    const p = native.prop(selected)
    if (!p) return []
    const several = native.selectedProps.length > 1
    const fromCommand = (id: string, label?: string): ContextEntry => {
      const m = menuItem(id)
      return { ...m, label: label ?? m.label }
    }
    const entries: ContextEntry[] = [
      fromCommand('view.frameSelected', 'Frame'),
      fromCommand('view.isolate', native.solo.length ? 'Show everything' : 'Isolate'),
      fromCommand('edit.hide', native.selectedProps.every((id) => native.prop(id)?.visible) ? 'Hide' : 'Show'),
      fromCommand('edit.hideFromCamera', native.selectedProps.every((id) => native.prop(id)?.offCamera) ? 'Show to the camera' : 'Hide from the camera only'),
      fromCommand('edit.drop', 'Drop to the ground'),
      'sep',
      fromCommand('edit.duplicate', 'Duplicate'),
      fromCommand('edit.group', several ? 'Group' : 'Group it'),
    ]
    if (p.kind === 'group' && !several) entries.push(fromCommand('edit.ungroup'))
    if (!several) entries.push({ label: 'Rename', icon: 'file', keys: 'F2', run: () => startRename(p) })
    entries.push(fromCommand('edit.remove', 'Remove'))
    if (isDaz(p.kind) && !several) {
      entries.push({ heading: 'Treat as' })
      for (const k of TREAT_AS)
        entries.push({ label: KIND_LABEL[k], checked: p.kind === k, run: () => (p.kind === k ? undefined : native.cmd('prop.set', { prop: p.id, kind: k }).catch(fail)) })
    }
    return entries
  })

  function startRename(p: PropInfo) {
    renaming = p.id
    draft = p.name
  }

  function rename(id: string) {
    if (renaming !== id) return
    renaming = null
    const name = draft.trim()
    if (name && name !== native.prop(id)?.name) native.cmd('prop.set', { prop: id, name }).catch(fail)
  }

  function lookThrough(id: string) {
    native.cmd('view.use', { camera: viewCamera === id ? null : id }).catch(fail)
  }

  const addMenu: MenuEntry[] = [
    { label: 'Model or figure file…', icon: 'folder', keys: 'Ctrl+O', run: openDialog },
    { label: 'From the library…', icon: 'library', run: () => app.openLibrary() },
    SEP,
    { label: 'Group', icon: 'group', title: 'An empty group where the view looks: drag props onto it to carry them together', run: addGroup },
    { label: 'Camera from view', icon: 'camera', title: 'A camera where the view is now', run: addCamera },
    SEP,
    { label: 'Point light', icon: 'bulb', run: () => addLight('point' satisfies LightType) },
    { label: 'Spot light', icon: 'spot', run: () => addLight('spot') },
    { label: 'Directional light', icon: 'sun', run: () => addLight('directional') },
  ]

  // onto nothing only what rides on something; onto a prop anything but itself and what rides on it
  function canDrop(target: string | null) {
    if (!dragged || dragged === target) return false
    return target === null ? !!native.prop(dragged)?.parent : !ridesOn(props, target, dragged)
  }

  function drop(target: string | null) {
    const id = dragged
    dragged = over = null
    if (!id || !canDrop(target)) return
    if ((native.prop(id)?.parent ?? null) !== target) native.cmd('prop.set', { prop: id, parent: target }).catch(fail)
  }
</script>

<Section title="Scene" count={props.length || undefined}>
  {#snippet actions()}
    <button class="ghost icon" disabled={!selected || app.duplicating} onclick={duplicateSelected} title={app.duplicating ? 'Duplicating…' : 'Duplicate the selection (Ctrl+D)'} aria-label="Duplicate">
      {#if app.duplicating}<span class="spinner"></span>{:else}<Icon name="copy" size={14} />{/if}
    </button>
    <button class="ghost icon" disabled={!selected} onclick={removeSelected} title="Remove the selection from the scene (Delete)" aria-label="Remove"><Icon name="trash" size={14} /></button>
    <Menu items={addMenu} label="Add" variant="primary" align="right" disabled={!native.base}>
      {#snippet trigger()}<Icon name="plus" size={13} stroke={2.4} />Add{/snippet}
    </Menu>
  {/snippet}

  {#if props.length > 1}
    <div class="filter">
      <div class="chips" role="group" aria-label="Show one kind">
        {#each kinds as [kind, n] (kind)}
          <button class="chip" class:on={only === kind} aria-pressed={only === kind} onclick={() => (only = only === kind ? null : kind)} title={only === kind ? 'Show every kind' : `Show only ${KIND_LABEL[kind].toLowerCase()}s`}
            ><Icon name={kindIcon({ kind })} size={12} />{n}</button
          >
        {/each}
      </div>
      <input type="search" placeholder="Find a prop" bind:value={search} aria-label="Find a prop by name" />
    </div>
  {/if}
  {#if !props.length}
    <div class="empty">
      The scene is empty.<br /><span class="small">Add characters, props and sets from the library or drop files on the viewport; add cameras, lights and groups with Add.</span>
    </div>
  {:else}
    <!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
    <ul
      class="props"
      class:target={dragged && over === '' && canDrop(null)}
      ondragover={(e) => {
        if (canDrop(null)) {
          e.preventDefault()
          over = ''
        }
      }}
      ondrop={(e) => {
        e.preventDefault()
        drop(null)
      }}
    >
      {#each rows as r (r.prop.id)}
        {@const p = r.prop}
        <li
          class:sel={chosen.has(p.id)}
          class:primary={selected === p.id}
          oncontextmenu={(e) => openMenu(e, p)}
          class:hidden={!p.visible}
          class:target={over === p.id && canDrop(p.id)}
          style:padding-left="{r.depth * 16 + 4}px"
          draggable={renaming !== p.id}
          ondragstart={(e) => {
            dragged = p.id
            e.dataTransfer?.setData('text/plain', p.id)
          }}
          ondragend={() => (dragged = over = null)}
          ondragover={(e) => {
            e.stopPropagation()
            if (canDrop(p.id)) {
              e.preventDefault()
              over = p.id
            }
          }}
          ondrop={(e) => {
            e.preventDefault()
            e.stopPropagation()
            drop(p.id)
          }}
        >
          <span class="kind {p.kind}" title={kindLabel(p)}><Icon name={kindIcon(p)} size={14} /></span>
          {#if renaming === p.id}
            <!-- svelte-ignore a11y_autofocus -->
            <input
              class="rename"
              type="text"
              bind:value={draft}
              autofocus
              onblur={() => rename(p.id)}
              onkeydown={(e) => {
                if (e.key === 'Enter') rename(p.id)
                else if (e.key === 'Escape') renaming = null
              }}
            />
          {:else}
            <button class="name" onclick={(e) => e.detail < 2 && select(p.id, e)} ondblclick={() => startRename(p)} onkeydown={(e) => e.key === 'F2' && startRename(p)} title="{p.name} (double-click or F2 to rename; Ctrl+click to add to the selection, Shift+click for the rows between)">{p.name}</button>
          {/if}
          {#if p.kind === 'camera'}
            <button class="tool" class:on={viewCamera === p.id} onclick={() => lookThrough(p.id)} title={viewCamera === p.id ? 'Back to the free view' : 'Look through this camera'} aria-label={viewCamera === p.id ? 'Back to the free view' : 'Look through'} aria-pressed={viewCamera === p.id}
              ><Icon name="viewfinder" size={14} /></button
            >
          {/if}
          {#if p.offCamera}
            <button
              class="tool"
              class:off={true}
              onclick={() => native.cmd('prop.set', { prop: p.id, offCamera: false }).catch(fail)}
              title="Hidden from the camera only: it still lights and shades the scene. Click to show it to the camera again"
              aria-label={`Show ${p.name} to the camera`}><Icon name="camera-off" size={14} /></button
            >
          {/if}
          <button class="tool" class:off={!p.visible} onclick={() => native.cmd('prop.set', { prop: p.id, visible: !p.visible }).catch(fail)} title={p.visible ? 'Hide' : 'Show'} aria-label={p.visible ? `Hide ${p.name}` : `Show ${p.name}`}
            ><Icon name={p.visible ? 'eye' : 'eye-off'} size={14} /></button
          >
        </li>
      {/each}
      {#if filtering && !rows.length}<li class="none muted small">Nothing here is called that.</li>{/if}
      <!-- a drop here (on the list, not on a row) is a drop on nothing -->
      <li class="dropzone" class:armed={canDrop(null)}>{canDrop(null) ? 'Drop here to ride on nothing' : 'Drag a prop onto another to make it ride on it'}</li>
    </ul>
  {/if}
</Section>

{#if menuAt && menuEntries.length}
  <ContextMenu entries={menuEntries} at={menuAt} label="The selection" onclose={() => (menuAt = null)} />
{/if}

<style>
  .empty {
    padding: 16px 8px;
  }

  .props {
    list-style: none;
    margin: 0 -6px;
    padding: 0 0 2px;
    border-radius: var(--radius);
  }

  .props.target {
    outline: 1px dashed var(--accent);
  }

  li {
    display: flex;
    align-items: center;
    gap: 2px;
    min-height: 30px;
    padding-right: 4px;
    border-radius: var(--radius);
  }

  li:hover {
    background: var(--panel-2);
  }

  li.sel {
    background: var(--accent-soft);
  }

  /* of several selected, the one the gizmo and the panels are on */
  li.sel.primary {
    box-shadow: inset 0 0 0 1px var(--accent-line);
  }

  li.none {
    padding: 6px 10px;
  }

  .filter {
    display: grid;
    gap: 6px;
    margin-bottom: 6px;
  }

  .chips {
    display: flex;
    flex-wrap: wrap;
    gap: 4px;
  }

  .chip {
    display: inline-flex;
    align-items: center;
    gap: 4px;
    min-height: 22px;
    padding: 1px 7px;
    font-size: 11px;
    border-radius: 999px;
    color: var(--muted);
  }

  .chip.on {
    background: var(--accent-soft);
    border-color: var(--accent-line);
    color: var(--text);
  }

  li.target {
    outline: 1px solid var(--accent);
  }

  li.hidden .name,
  li.hidden .kind {
    color: var(--muted);
  }

  /* the place to drop a prop on nothing: as tall as a row */
  li.dropzone {
    margin-top: 4px;
    padding: 6px 10px;
    border: 1px dashed transparent;
    font-size: 11px;
    color: var(--muted);
    line-height: 1.35;
  }

  li.dropzone:hover {
    background: none;
  }

  li.dropzone.armed {
    border-color: var(--line-2);
    color: var(--muted);
  }

  .kind {
    display: inline-flex;
    justify-content: center;
    width: 22px;
    flex: none;
    color: var(--muted);
  }

  .kind.character {
    color: var(--kind-figure);
  }

  .kind.creature {
    color: var(--kind-creature);
  }

  .kind.vehicle {
    color: var(--kind-vehicle);
  }

  .kind.set {
    color: var(--kind-set);
  }

  .kind.prop {
    color: var(--kind-prop);
  }

  .kind.group {
    color: var(--kind-group);
  }

  .kind.model {
    color: var(--kind-model);
  }

  .kind.camera {
    color: var(--kind-camera);
  }

  .kind.light {
    color: var(--kind-light);
  }

  .name {
    flex: 1;
    min-width: 0;
    min-height: 26px;
    padding: 3px 4px;
    background: none;
    border: none;
    text-align: left;
    overflow: hidden;
    text-overflow: ellipsis;
  }

  .name:hover:not(:disabled) {
    background: none;
  }

  .sel .name {
    font-weight: 500;
  }

  .rename {
    flex: 1;
    min-width: 0;
    min-height: 24px;
    padding: 2px 6px;
  }

  .tool {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    width: 24px;
    min-height: 24px;
    padding: 0;
    background: none;
    border: none;
    color: var(--faint);
    opacity: 0;
  }

  /* the row's tools show on hover, on the selection, and while they say something (hidden, looked through) */
  li:hover .tool,
  li.sel .tool,
  .tool:focus-visible,
  .tool.on,
  .tool.off {
    opacity: 1;
  }

  .tool:hover:not(:disabled) {
    background: var(--panel-3);
    color: var(--text);
  }

  .tool.on {
    color: var(--accent);
  }

  .tool.off {
    color: var(--muted);
  }
</style>
