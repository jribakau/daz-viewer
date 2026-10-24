<script lang="ts">
  // The scene's props as an outliner: each under the prop it rides on. A click selects one (as a
  // click on it in the viewport does), a double click renames it, the eye shows or hides it, and a
  // camera's button looks through it. Dragging a row onto another makes it ride on that one; onto
  // the list's empty space, on nothing.
  import { native } from '../lib/state/native.svelte'
  import { app } from '../lib/state/app.svelte'
  import { openDialog } from '../lib/actions'
  import { propRows, ridesOn, type LightType, type PropInfo } from '../lib/native/props'
  import { addCamera, addLight, duplicateSelected, removeSelected } from '../lib/native/sceneActions'

  const props = $derived(native.props)
  const rows = $derived(propRows(props))
  const selected = $derived(native.selectedProp)
  const viewCamera = $derived(native.viewCamera)

  const icons: Record<PropInfo['kind'], string> = { figure: '◆', model: '▲', camera: '◎', light: '✦' }
  const fail = (e: unknown) => app.notify(String((e as Error).message ?? e), 'error')

  let renaming = $state<string | null>(null)
  let draft = $state('')
  let menu = $state(false)
  let addEl = $state<HTMLElement>()

  // The Add menu closes on Escape (which then does not go on to deselect, as the toolbar's Escape
  // would) and on a press outside it; the arrow keys move through it.
  function menuKey(e: KeyboardEvent) {
    if (!menu || !addEl) return
    const items = [...addEl.querySelectorAll<HTMLButtonElement>('.menu button')]
    if (e.key === 'Escape') {
      e.preventDefault()
      e.stopImmediatePropagation()
      menu = false
      addEl.querySelector<HTMLButtonElement>('button')?.focus()
    } else if (e.key === 'ArrowDown' || e.key === 'ArrowUp') {
      e.preventDefault()
      e.stopImmediatePropagation()
      const at = items.indexOf(document.activeElement as HTMLButtonElement)
      const next = e.key === 'ArrowDown' ? (at + 1) % items.length : (at <= 0 ? items.length : at) - 1
      items[next]?.focus()
    }
  }
  function menuOutside(e: PointerEvent) {
    if (menu && addEl && !addEl.contains(e.target as Node)) menu = false
  }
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

  function add(what: 'file' | 'library' | 'camera' | LightType) {
    menu = false
    if (what === 'file') void openDialog()
    else if (what === 'library') app.openLibrary()
    else if (what === 'camera') void addCamera()
    else void addLight(what)
  }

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

<svelte:window onkeydowncapture={menuKey} onpointerdowncapture={menuOutside} />

<div class="section">
  <div class="row head">
    <h3>Scene</h3>
    <div class="actions">
      <button class="ghost" disabled={!selected || app.duplicating} onclick={duplicateSelected} title="Duplicate the selected prop (Ctrl+D)">{app.duplicating ? 'Duplicating…' : 'Duplicate'}</button>
      <button class="ghost" disabled={!selected} onclick={removeSelected} title="Remove the selected prop from the scene (Delete)">Remove</button>
      <div class="add" bind:this={addEl}>
        <button class="primary" disabled={!native.base} onclick={() => (menu = !menu)} aria-expanded={menu} aria-haspopup="menu">Add ▾</button>
        {#if menu}
          <div class="menu" role="menu">
            <button role="menuitem" onclick={() => add('file')}>Model or figure file…</button>
            <button role="menuitem" onclick={() => add('library')}>From the library…</button>
            <hr />
            <button role="menuitem" onclick={() => add('camera')} title="A camera where the view is now">Camera from view</button>
            <hr />
            <button role="menuitem" onclick={() => add('point')}>Point light</button>
            <button role="menuitem" onclick={() => add('spot')}>Spot light</button>
            <button role="menuitem" onclick={() => add('directional')}>Directional light</button>
          </div>
        {/if}
      </div>
    </div>
  </div>

  {#if !rows.length}
    <div class="empty">
      The scene is empty.<br /><span class="muted">Add figures and models from the library or drop files on the viewport; add cameras and lights with Add.</span>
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
          style:padding-left="{r.depth * 14 + 2}px"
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
          <span class="icon {p.kind}" title={p.kind === 'light' ? `${p.light?.type ?? ''} light` : p.kind}>{icons[p.kind]}</span>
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
            <button class="ghost name" onclick={(e) => e.detail < 2 && select(p.id)} ondblclick={() => startRename(p)} onkeydown={(e) => e.key === 'F2' && startRename(p)} title="{p.name} (double-click or F2 to rename)">{p.name}</button>
          {/if}
          {#if p.kind === 'camera'}
            <button class="ghost tool" class:on={viewCamera === p.id} onclick={() => lookThrough(p.id)} title={viewCamera === p.id ? 'Back to the free view' : 'Look through this camera'}
              >{viewCamera === p.id ? '◉' : '○'}</button
            >
          {/if}
          <button class="ghost tool" class:off={!p.visible} onclick={() => native.cmd('prop.set', { prop: p.id, visible: !p.visible }).catch(fail)} title={p.visible ? 'Hide' : 'Show'}
            >{p.visible ? '👁' : '–'}</button
          >
        </li>
      {/each}
      <!-- a drop here (on the list, not on a row) is a drop on nothing -->
      <li class="dropzone muted small" class:armed={canDrop(null)}>{canDrop(null) ? 'Drop here to ride on nothing' : 'Drag a prop onto another to make it ride on it, or set Rides on below'}</li>
    </ul>
  {/if}
</div>

<style>
  .head {
    justify-content: space-between;
    margin-bottom: 6px;
  }

  .head h3 {
    margin: 0;
  }

  .actions {
    display: flex;
    gap: 2px;
    align-items: center;
  }

  .actions .ghost {
    padding: 3px 6px;
    font-size: 12px;
  }

  .add {
    position: relative;
  }

  .add .primary {
    padding: 3px 10px;
  }

  .menu {
    position: absolute;
    right: 0;
    top: calc(100% + 2px);
    z-index: 5;
    display: grid;
    min-width: 190px;
    padding: 4px;
    background: var(--panel-2);
    border: 1px solid var(--line);
    border-radius: var(--radius);
    box-shadow: 0 6px 18px rgb(0 0 0 / 0.4);
  }

  .menu button {
    text-align: left;
    background: transparent;
    border-color: transparent;
  }

  .menu hr {
    border: none;
    border-top: 1px solid var(--line);
    margin: 3px 0;
    width: 100%;
  }

  .props {
    list-style: none;
    margin: 0;
    padding: 0 0 4px;
    border-radius: 4px;
  }

  .props.target {
    outline: 1px dashed var(--accent);
  }

  li {
    display: flex;
    align-items: center;
    gap: 2px;
    border-radius: 4px;
  }

  /* the place to drop a prop on nothing: visible, as tall as a row */
  li.dropzone {
    margin-top: 4px;
    padding: 6px 8px;
    border: 1px dashed transparent;
    line-height: 1.35;
  }

  li.dropzone.armed {
    border-color: var(--line);
  }

  li.sel {
    background: rgb(77 163 255 / 0.15);
  }

  li.target {
    outline: 1px solid var(--accent);
  }

  li.hidden .name {
    color: var(--muted);
  }

  .name {
    flex: 1;
    min-width: 0;
    text-align: left;
    overflow: hidden;
    text-overflow: ellipsis;
    padding: 3px 4px;
  }

  .rename {
    flex: 1;
    min-width: 0;
    padding: 2px 4px;
  }

  .tool {
    padding: 1px 5px;
    font-size: 12px;
    color: var(--muted);
  }

  .tool.on {
    color: var(--accent);
  }

  .tool.off {
    opacity: 0.6;
  }

  .icon {
    display: inline-block;
    width: 16px;
    text-align: center;
    color: var(--muted);
  }

  .icon.figure {
    color: #c58cff;
  }

  .icon.model {
    color: var(--accent);
  }

  .icon.camera {
    color: var(--ok);
  }

  .icon.light {
    color: var(--warn);
  }

  .small {
    font-size: 11px;
    margin: 4px 0 0;
  }
</style>
