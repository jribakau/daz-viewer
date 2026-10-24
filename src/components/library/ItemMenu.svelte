<script lang="ts">
  import { SUBS, TABS, type AssetKind } from '../../lib/libraryKinds'
  import type { Item } from '../../lib/libraryProducts'

  // The "…" on an item card: put it on another tab, hide it, or undo what was changed. The
  // change is kept in the overrides file and outlives a rescan.
  let {
    item,
    onmove,
    onhide,
  }: {
    item: Item
    onmove: (item: Item, tab: AssetKind | undefined, sub?: string) => void
    onhide: (item: Item) => void
  } = $props()

  let menu = $state<HTMLDetailsElement>()
  let tab = $state<AssetKind>('other')
  let sub = $state('')
  const subs = $derived(SUBS[tab] ?? [])
  const moved = $derived(item.source === 'user')

  /** Opens on where the item is now. */
  function opened() {
    if (!menu?.open) return
    tab = item.kind
    sub = item.sub
  }

  function close() {
    if (menu) menu.open = false
  }
</script>

<!-- a click in the menu is not a click on the card under it -->
<div class="menu" role="presentation" onclick={(ev) => ev.stopPropagation()} onkeydown={(ev) => ev.key === 'Escape' && close()}>
<details bind:this={menu} ontoggle={opened}>
  <summary aria-label="Change where {item.name} goes" title="Move or hide">…</summary>
  <div class="pop">
    <label>
      Tab
      <select bind:value={tab} onchange={() => (sub = '')}>
        {#each TABS as t (t.id)}<option value={t.id}>{t.label}</option>{/each}
      </select>
    </label>
    {#if subs.length}
      <label>
        Chip
        <select bind:value={sub}>
          <option value="">None</option>
          {#each subs as s (s)}<option value={s}>{s}</option>{/each}
        </select>
      </label>
    {/if}
    <button class="primary" disabled={tab === item.kind && sub === item.sub} onclick={() => { onmove(item, tab, sub); close() }}>Move</button>
    {#if moved}<button onclick={() => { onmove(item, undefined); close() }}>Put back</button>{/if}
    <button onclick={() => { onhide(item); close() }}>Hide</button>
  </div>
</details>
</div>

<style>
  .menu {
    position: absolute;
    top: 8px;
    right: 8px;
    z-index: 2;
  }

  summary {
    list-style: none;
    cursor: pointer;
    padding: 0 6px;
    border-radius: 4px;
    background: var(--panel);
    border: 1px solid var(--line);
    font-size: 12px;
    line-height: 18px;
  }

  summary::-webkit-details-marker {
    display: none;
  }

  .pop {
    position: absolute;
    right: 0;
    top: 22px;
    display: grid;
    gap: 6px;
    width: 180px;
    padding: 8px;
    background: var(--panel);
    border: 1px solid var(--line);
    border-radius: 6px;
    box-shadow: 0 6px 20px rgb(0 0 0 / 0.4);
  }

  label {
    display: grid;
    gap: 2px;
    font-size: 11px;
  }
</style>
