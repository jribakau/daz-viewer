<script lang="ts">
  // The scene's props as an outliner: each under the prop it rides on. A click selects one (as a
  // click on it in the viewport does), a double click renames it, the eye shows or hides it, and a
  // camera's button looks through it. Dragging a row onto another makes it ride on that one; onto
  // the list's empty space, on nothing.
  import { native } from '../lib/state/native.svelte'
  import { app } from '../lib/state/app.svelte'
  import { openDialog } from '../lib/actions'
  import { kindIcon, kindLabel, propRows, ridesOn, type LightType, type PropInfo } from '../lib/native/props'
  import { addCamera, addGroup, addLight, duplicateSelected, removeSelected } from '../lib/native/sceneActions'
  import Section from './ui/Section.svelte'
  import Icon from './ui/Icon.svelte'
  import Menu, { SEP, type MenuEntry } from './ui/Menu.svelte'

  const props = $derived(native.props)
  const rows = $derived(propRows(props))
  const selected = $derived(native.selectedProp)
  const viewCamera = $derived(native.viewCamera)

  const fail = (e: unknown) => app.notify(String((e as Error).message ?? e), 'error')

  let renaming = $state<string | null>(null)
  let draft = $state('')
  let dragged = $state<string | null>(null)
  let over = $state<string | null>(null)

  function select(id: string) {
    native.cmd('select', { prop: selected === id ? null : id }, { touch: false }).catch(() => {})
  }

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

<Section title="Scene" count={rows.length || undefined}>
  {#snippet actions()}
    <button class="ghost icon" disabled={!selected || app.duplicating} onclick={duplicateSelected} title={app.duplicating ? 'Duplicating…' : 'Duplicate the selected prop (Ctrl+D)'} aria-label="Duplicate">
      {#if app.duplicating}<span class="spinner"></span>{:else}<Icon name="copy" size={14} />{/if}
    </button>
    <button class="ghost icon" disabled={!selected} onclick={removeSelected} title="Remove the selected prop from the scene (Delete)" aria-label="Remove"><Icon name="trash" size={14} /></button>
    <Menu items={addMenu} label="Add" variant="primary" align="right" disabled={!native.base}>
      {#snippet trigger()}<Icon name="plus" size={13} stroke={2.4} />Add{/snippet}
    </Menu>
  {/snippet}

  {#if !rows.length}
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
          class:sel={selected === p.id}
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
            <button class="name" onclick={(e) => e.detail < 2 && select(p.id)} ondblclick={() => startRename(p)} onkeydown={(e) => e.key === 'F2' && startRename(p)} title="{p.name} (double-click or F2 to rename)">{p.name}</button>
          {/if}
          {#if p.kind === 'camera'}
            <button class="tool" class:on={viewCamera === p.id} onclick={() => lookThrough(p.id)} title={viewCamera === p.id ? 'Back to the free view' : 'Look through this camera'} aria-label={viewCamera === p.id ? 'Back to the free view' : 'Look through'} aria-pressed={viewCamera === p.id}
              ><Icon name="viewfinder" size={14} /></button
            >
          {/if}
          <button class="tool" class:off={!p.visible} onclick={() => native.cmd('prop.set', { prop: p.id, visible: !p.visible }).catch(fail)} title={p.visible ? 'Hide' : 'Show'} aria-label={p.visible ? `Hide ${p.name}` : `Show ${p.name}`}
            ><Icon name={p.visible ? 'eye' : 'eye-off'} size={14} /></button
          >
        </li>
      {/each}
      <!-- a drop here (on the list, not on a row) is a drop on nothing -->
      <li class="dropzone" class:armed={canDrop(null)}>{canDrop(null) ? 'Drop here to ride on nothing' : 'Drag a prop onto another to make it ride on it'}</li>
    </ul>
  {/if}
</Section>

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
    box-shadow: inset 0 0 0 1px var(--accent-line);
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
