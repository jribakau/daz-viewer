<script lang="ts">
  // The Scene tab: the scene's props (PropList), the selected one's place and settings
  // (PropInspector), and the nodes inside it as the renderer published them ("nodes/<prop>"). A
  // click on a node selects it; a click in the viewport comes back on the "selection" topic.
  import { native } from '../lib/state/native.svelte'
  import PropList from './PropList.svelte'
  import PropInspector from './PropInspector.svelte'

  interface SceneNode {
    name: string
    parent: number
    kind: string
    order: number
    depth: number
  }
  interface Selection {
    prop?: string | null
    node?: number | null
  }

  let filter = $state('')
  let showBones = $state(false)
  let open = $state(false)

  const selection = $derived(native.topics.selection as Selection | undefined)
  const prop = $derived(native.prop(native.selectedProp))
  const nodes = $derived(prop ? native.propTopic<{ nodes?: Record<string, SceneNode> }>('nodes/', prop.id)?.nodes : undefined)
  const selected = $derived(selection?.prop === prop?.id ? (selection?.node ?? null) : null)

  const rows = $derived.by(() => {
    if (!nodes) return [] as { id: number; node: SceneNode }[]
    const f = filter.trim().toLowerCase()
    return Object.entries(nodes)
      .map(([id, node]) => ({ id: Number(id), node }))
      .filter((r) => (showBones || r.node.kind !== 'bone') && (!f || r.node.name.toLowerCase().includes(f)))
      .sort((a, b) => a.node.order - b.node.order)
  })

  const icons: Record<string, string> = { skinned: '◆', mesh: '▲', bone: '·', group: '▸', camera: '◎', light: '✦' }

  function select(id: number) {
    if (!prop) return
    native.cmd('select', { prop: prop.id, node: selected === id ? null : id }, { touch: false }).catch(() => {})
  }
</script>

<PropList />

{#if prop}
  {#key prop.id}
    <PropInspector {prop} />
  {/key}
  {#if nodes && Object.keys(nodes).length}
    <div class="section">
      <div class="row head">
        <button class="ghost fold" onclick={() => (open = !open)} aria-expanded={open}><h3>{open ? '▾' : '▸'} Nodes <small class="muted">{Object.keys(nodes).length}</small></h3></button>
        {#if open && prop.kind === 'figure'}
          <label class="row muted"><input type="checkbox" bind:checked={showBones} /> Bones</label>
        {/if}
      </div>
      {#if open}
        <input type="search" placeholder="Filter" bind:value={filter} />
        <ul>
          {#each rows as r (r.id)}
            <li class:sel={selected === r.id} style:padding-left="{r.node.depth * 12 + 4}px">
              <button class="ghost name" onclick={() => select(r.id)} title={r.node.name}>
                <span class="icon {r.node.kind}">{icons[r.node.kind] ?? '▸'}</span>{r.node.name}
              </button>
            </li>
          {/each}
        </ul>
      {/if}
    </div>
  {/if}
{:else if native.props.length}
  <p class="muted hint">Select a prop to place it and change its settings: click it here or in the viewport.</p>
{/if}

<style>
  .head {
    justify-content: space-between;
  }

  .fold {
    padding: 0;
  }

  .fold h3 {
    margin: 0;
  }

  .hint {
    padding: 0 12px;
    font-size: 12px;
  }

  input[type='search'] {
    width: 100%;
    margin: 6px 0;
  }

  ul {
    list-style: none;
    margin: 0;
    padding: 0;
  }

  li {
    display: flex;
    align-items: center;
    border-radius: 4px;
  }

  li.sel {
    background: rgb(77 163 255 / 0.15);
  }

  .name {
    flex: 1;
    text-align: left;
    overflow: hidden;
    text-overflow: ellipsis;
    padding: 3px 4px;
  }

  .icon {
    display: inline-block;
    width: 16px;
    color: var(--muted);
  }

  .icon.skinned {
    color: #c58cff;
  }

  .icon.mesh {
    color: var(--accent);
  }
</style>
