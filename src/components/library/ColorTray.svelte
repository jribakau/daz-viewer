<script lang="ts">
  import Icon from '../ui/Icon.svelte'
  import type { Item, Variant } from '../../lib/libraryProducts'

  // Every color of one piece, under its card's row: the "+N" a card shows opens it. A click
  // applies the color (wearing the piece first); a right click, where offered, moves it.
  let {
    item,
    onswatch,
    onclose,
    oncontext,
  }: {
    item: Item
    onswatch: (item: Item, variant: Variant, ev: MouseEvent) => void
    onclose: () => void
    oncontext?: (item: Item, variant: Variant, ev: MouseEvent) => void
  } = $props()
</script>

<div class="tray">
  <div class="head">
    <b>{item.name}</b>
    <span class="muted">{item.variants.length.toLocaleString()} colors</span>
    <div class="grow"></div>
    <button class="ghost icon" onclick={onclose} aria-label="Close colors"><Icon name="close" size={14} /></button>
  </div>
  <div class="list">
    {#each item.variants as variant (variant.key)}
      <button
        class="swatch"
        title={variant.name}
        onclick={(ev) => onswatch(item, variant, ev)}
        oncontextmenu={oncontext ? (ev) => { ev.preventDefault(); oncontext(item, variant, ev) } : undefined}
      >
        {#if variant.thumb}<img src={variant.thumb} alt="" loading="lazy" />{:else}<i></i>{/if}
        <span>{variant.name}</span>
      </button>
    {/each}
  </div>
</div>

<style>
  .tray {
    height: 100%;
    display: grid;
    grid-template-rows: auto 1fr;
    gap: 4px;
    padding: 6px 8px;
    border: 1px solid var(--line);
    border-radius: 6px;
    background: var(--bg);
    box-sizing: border-box;
  }

  .head {
    display: flex;
    align-items: center;
    gap: 8px;
    font-size: 12px;
  }

  .grow {
    flex: 1;
  }

  .ghost {
    padding: 0 6px;
  }

  .list {
    display: flex;
    flex-wrap: wrap;
    gap: 4px;
    overflow-y: auto;
    align-content: start;
  }

  .swatch {
    display: grid;
    justify-items: center;
    gap: 2px;
    width: 64px;
    padding: 2px;
    background: transparent;
  }

  .swatch img,
  .swatch i {
    width: 40px;
    height: 40px;
    border-radius: 4px;
    object-fit: cover;
    background: var(--panel);
    border: 1px solid var(--line);
  }

  .swatch span {
    font-size: 10px;
    max-width: 100%;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
</style>
