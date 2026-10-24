<script lang="ts">
  import type { Found, Product } from '../../lib/libraryProducts'
  import CardGrid from './CardGrid.svelte'

  let {
    products,
    items,
    image,
    scroller,
    onopen,
  }: {
    products: Product[]
    items: Found[]
    image: (product: Product) => string | null
    scroller?: HTMLElement
    onopen: (product: Product) => void
  } = $props()

  const rows = $derived(items.map((found, i) => ({ ...found, key: `${found.product.key}:${found.variant?.key ?? found.item?.key ?? i}` })))
</script>

{#if products.length}
  <div class="strip">
    {#each products as product (product.key)}
      <button class="hit" onclick={() => onopen(product)}>
        {#if image(product)}<img src={image(product)} alt="" />{:else}<span class="noimg">{product.name.slice(0, 2)}</span>{/if}
        <span class="name">{product.name}</span>
        <span class="muted small">{product.vendor}</span>
      </button>
    {/each}
  </div>
{/if}
<CardGrid {scroller} items={rows} openKey="">
  {#snippet card(row, style)}
    <button class="item main" style={style} onclick={() => onopen(row.product)}>
      {#if row.thumb}<img src={row.thumb} alt="" loading="lazy" />{:else}<div class="noimg">{row.name.slice(0, 2)}</div>{/if}
      <span class="name">{row.name}</span>
      <span class="cat muted">{row.product.name}</span>
    </button>
  {/snippet}
</CardGrid>

<style>
  .strip {
    display: flex;
    gap: 8px;
    overflow-x: auto;
  }

  .hit {
    display: grid;
    width: 120px;
    flex: none;
    gap: 4px;
    padding: 6px;
    text-align: left;
    background: transparent;
  }

  .hit img,
  .noimg,
  .main img {
    width: 100%;
    aspect-ratio: 1;
    object-fit: cover;
    border-radius: 4px;
    background: var(--bg);
  }

  .noimg {
    display: grid;
    place-content: center;
    color: var(--muted);
  }

  .item {
    position: absolute;
    display: grid;
    gap: 4px;
    padding: 6px;
    text-align: left;
    white-space: normal;
    background: transparent;
    border-color: transparent;
  }

  .name {
    font-size: 12px;
    line-height: 1.25;
    display: -webkit-box;
    -webkit-box-orient: vertical;
    -webkit-line-clamp: 2;
    line-clamp: 2;
    overflow: hidden;
    height: 2.5em;
  }

  .small,
  .cat {
    font-size: 10px;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
</style>
