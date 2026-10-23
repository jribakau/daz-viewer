<script lang="ts">
  // The loaded figure as the renderer published it (the "scene" topic): model stats and the node
  // hierarchy. A click selects that node; a click in the viewport comes back on the "selection" topic.
  // What the figure wears, and editing a node's transform, wait for later phases.
  import { native } from '../lib/state/native.svelte'
  import { app } from '../lib/state/app.svelte'

  interface SceneNode {
    name: string
    parent: number
    kind: string
    order: number
    depth: number
  }
  interface SceneStats {
    meshes: number
    triangles: number
    materials: number
    bones: number
    morphs: number
  }
  interface Scene {
    figure?: string
    name?: string
    nodes?: Record<string, SceneNode>
    stats?: SceneStats
    format?: string
  }
  interface Selection {
    node?: number | null
    name?: string
  }

  interface WornItem {
    label: string
    kind: string
    rel: string
    visible: boolean
    own: boolean
  }
  const wardrobe = $derived(((native.topics.wardrobe as { items?: Record<string, WornItem> } | undefined)?.items ?? {}) as Record<string, WornItem>)
  const worn = $derived(Object.entries(wardrobe).map(([id, item]) => ({ id, item })))
  const fail = (e: unknown) => app.notify(String((e as Error).message ?? e), 'error')
  const show = (id: string, visible: boolean) => native.cmd('wardrobe.visible', { item: id, visible }).catch(fail)
  const takeOff = (id: string) => native.cmd('wardrobe.remove', { item: id }).catch(fail)

  interface Dforce {
    enabled: boolean
    active: boolean
    busy: boolean
    draped: number
  }
  const dforce = $derived(native.topics.dforce as unknown as Dforce | undefined)

  let filter = $state('')
  let showBones = $state(false)

  const scene = $derived(native.topics.scene as Scene | undefined)
  const selection = $derived(native.topics.selection as Selection | undefined)
  const selected = $derived(selection?.node ?? null)

  const rows = $derived.by(() => {
    const nodes = scene?.nodes
    if (!nodes) return [] as { id: number; node: SceneNode }[]
    const f = filter.trim().toLowerCase()
    return Object.entries(nodes)
      .map(([id, node]) => ({ id: Number(id), node }))
      .filter((r) => (showBones || r.node.kind !== 'bone') && (!f || r.node.name.toLowerCase().includes(f)))
      .sort((a, b) => a.node.order - b.node.order)
  })

  const icons: Record<string, string> = { skinned: '◆', mesh: '▲', bone: '·', group: '▸' }

  function select(id: number) {
    native.cmd('select', { node: selected === id ? null : id }).catch(() => {})
  }
</script>

{#if !scene?.figure}
  <div class="empty">No figure loaded.<br /><span class="muted">Open a DAZ figure from the library or drop a .duf on the viewport.</span></div>
{:else}
  {#if scene.stats}
    {@const s = scene.stats}
    <div class="section">
      <h3>Model</h3>
      <div class="info">
        <span>Name</span><b>{scene.name}</b>
        <span>Format</span><b>{scene.format ?? 'DUF · DAZ figure'}</b>
        <span>Meshes</span><b>{s.meshes}</b>
        <span>Triangles</span><b>{s.triangles.toLocaleString()}</b>
        <span>Materials</span><b>{s.materials}</b>
        <span>Bones</span><b>{s.bones}</b>
        <span>Morphs</span><b>{s.morphs}</b>
      </div>
    </div>
  {/if}
  {#if worn.length}
    <div class="section">
      <h3>Wardrobe</h3>
      <ul class="worn">
        {#each worn as w (w.id)}
          <li>
            <input type="checkbox" checked={w.item.visible} onchange={(e) => show(w.id, e.currentTarget.checked)} title="Show" />
            <span class="name" title={w.item.rel || 'From the scene file'}>{w.item.label}<small class="muted"> {w.item.kind}</small></span>
            <button class="ghost" onclick={() => takeOff(w.id)} title="Take off">✕</button>
          </li>
        {/each}
      </ul>
      {#if dforce?.active}
        <div class="row">
          <label class="row"><input type="checkbox" checked={dforce.enabled} onchange={(e) => native.cmd('dforce.enable', { on: e.currentTarget.checked }).catch(fail)} /> dForce</label>
          <button class="ghost" disabled={!dforce.enabled || dforce.busy} onclick={() => native.cmd('dforce.resimulate').catch(fail)} title="Settle the cloth again">
            {dforce.busy ? 'Settling…' : 'Resimulate'}
          </button>
        </div>
      {/if}
      <p class="muted small">Open clothing, hair or props from the library to put them on.</p>
    </div>
  {/if}
  <div class="section">
    <div class="row head">
      <h3>Hierarchy</h3>
      <label class="row muted"><input type="checkbox" bind:checked={showBones} /> Bones</label>
    </div>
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
  </div>
{/if}

<style>
  .info {
    display: grid;
    grid-template-columns: 1fr auto;
    gap: 3px 12px;
  }

  .info span {
    color: var(--muted);
  }

  .info b {
    font-weight: 500;
    text-align: right;
  }

  .head {
    justify-content: space-between;
  }

  input[type='search'] {
    width: 100%;
    margin-bottom: 6px;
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

  .worn li {
    gap: 6px;
    padding: 2px 4px;
  }

  .small {
    font-size: 11px;
    margin: 6px 0 0;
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
