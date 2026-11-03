<script lang="ts">
  // The Scene tab: the scene's props (PropList), the selected one's place and settings
  // (PropInspector), and the nodes inside it as the renderer published them ("nodes/<prop>"). A
  // click on a node selects it; a click in the viewport comes back on the "selection" topic.
  import { native } from '../lib/state/native.svelte'
  import PropList from './PropList.svelte'
  import PropInspector from './PropInspector.svelte'
  import Section from './ui/Section.svelte'
  import Icon from './ui/Icon.svelte'
  import type { IconName } from '../lib/ui/icons'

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

  const selection = $derived(native.topics.get('selection') as Selection | undefined)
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

  const icons: Record<string, IconName> = { skinned: 'figure', mesh: 'cube', bone: 'pose', group: 'layers', camera: 'camera', light: 'bulb' }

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
    <Section title="Nodes" id="scene.nodes" closed count={Object.keys(nodes).length}>
      <div class="row filter">
        <input type="search" placeholder="Filter nodes" bind:value={filter} />
        {#if prop.kind === 'figure'}
          <label class="row muted small"><input type="checkbox" class="switch" bind:checked={showBones} /> Bones</label>
        {/if}
      </div>
      <ul>
        {#each rows as r (r.id)}
          <li class:sel={selected === r.id} style:padding-left="{r.node.depth * 14 + 4}px">
            <button class="name" onclick={() => select(r.id)} title={r.node.name}>
              <span class="icon {r.node.kind}"><Icon name={icons[r.node.kind] ?? 'layers'} size={12} /></span><span class="label">{r.node.name}</span>
            </button>
          </li>
        {/each}
      </ul>
    </Section>
  {/if}
{:else if native.props.length}
  <p class="hint pick">Select a prop to place it and change its settings: click it here or in the viewport.</p>
{/if}

<style>
  .pick {
    padding: 4px 14px;
  }

  .filter {
    margin-bottom: 6px;
  }

  .filter input {
    flex: 1;
  }

  ul {
    list-style: none;
    margin: 0 -6px;
    padding: 0;
    max-height: 420px;
    overflow-y: auto;
  }

  li {
    display: flex;
    align-items: center;
    border-radius: var(--radius);
  }

  li:hover {
    background: var(--panel-2);
  }

  li.sel {
    background: var(--accent-soft);
  }

  .name {
    flex: 1;
    min-width: 0;
    min-height: 24px;
    display: flex;
    align-items: center;
    gap: 6px;
    padding: 2px 6px;
    background: none;
    border: none;
    text-align: left;
    font-size: 12px;
  }

  .label {
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .name:hover:not(:disabled) {
    background: none;
  }

  .icon {
    display: inline-flex;
    color: var(--faint);
  }

  .icon.skinned {
    color: var(--kind-figure);
  }

  .icon.mesh {
    color: var(--kind-model);
  }
</style>
