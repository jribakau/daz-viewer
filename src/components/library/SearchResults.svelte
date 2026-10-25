<script lang="ts">
  import type { Found, Product } from '../../lib/libraryProducts'
  import CardGrid from './CardGrid.svelte'

  let {
    products,
    items,
    image,
    scroller,
    onopen,
    onwear,
    onclear,
  }: {
    products: Product[]
    items: Found[]
    image: (product: Product) => string | null
    scroller?: HTMLElement
    onopen: (product: Product) => void
    /** A piece found by name is worn, a color applied, from the results. */
    onwear: (found: Found) => void
    onclear?: () => void
  } = $props()

  const rows = $derived(items.map((found, i) => ({ ...found, key: `${found.product.key}:${found.variant?.key ?? found.item?.key ?? i}` })))
</script>

{#if products.length}
  <div class="strip">
    {#each products as product (product.key)}
      {@const src = image(product)}
      <button class="hit" onclick={() => onopen(product)}>
        {#if src}<img {src} alt="" loading="lazy" decoding="async" />{:else}<span class="noimg">{product.name.slice(0, 2)}</span>{/if}
        <span class="name">{product.name}</span>
        <span class="muted small">{product.vendor}</span>
      </button>
    {/each}
  </div>
{/if}
<CardGrid {scroller} items={rows} openKey="" onclear={products.length ? undefined : onclear}>
  {#snippet card(row, style)}
    <div class="item" style={style}>
      <button class="main" title={row.variant ? `Apply ${row.name}` : `Wear ${row.name}`} onclick={() => onwear(row)}>
        {#if row.thumb}<img src={row.thumb} alt="" loading="lazy" />{:else}<div class="noimg">{row.name.slice(0, 2)}</div>{/if}
        <span class="name">{row.name}</span>
      </button>
      <button class="cat muted link" title="Open {row.product.name}" onclick={() => onopen(row.product)}>{row.product.name}</button>
    </div>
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
    max-width: 100%;
    min-width: 0;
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
    gap: 2px;
  }

  .main {
    display: grid;
    gap: 4px;
    /* a promo picture's own width must not widen the card: the square crop is of the column */
    min-width: 0;
    overflow: hidden;
    padding: 6px;
    text-align: left;
    white-space: normal;
    background: transparent;
    border-color: transparent;
  }

  .item:hover .main {
    border-color: var(--line);
  }

  .link {
    padding: 0 6px;
    text-align: left;
    background: none;
    border: none;
  }

  .link:hover {
    color: var(--accent);
    text-decoration: underline;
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
