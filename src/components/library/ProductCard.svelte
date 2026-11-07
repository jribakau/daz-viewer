<script lang="ts">
  import type { AssetKind } from '../../lib/libraryKinds'
  import { fitLabel } from '../../lib/libraryFigures'
  import { addVerb } from '../../lib/libraryWire'
  import type { Item, Product } from '../../lib/libraryProducts'

  let {
    product,
    kind,
    image,
    worn,
    open = false,
    style,
    hit,
    onopen,
    onpick,
    onswatch,
    onmore,
    ontakeoff,
  }: {
    product: Product
    /** The category this card is shown in; '' is every category. */
    kind: AssetKind | ''
    image: string | null
    worn: Set<string>
    open?: boolean
    style: string
    /** A swatch whose name matched the search. */
    hit?: (name: string) => boolean
    onopen: (product: Product) => void
    onpick: (item: Item, ev?: MouseEvent) => void
    onswatch: (item: Item, variant: Item['variants'][number], ev: MouseEvent) => void
    onmore: (item: Item) => void
    /** The worn single piece is taken off from its card. */
    ontakeoff?: (item: Item) => void
  } = $props()

  const pieces = $derived(product.items.filter((item) => item.role === 'piece' && !item.isUtility && (!kind || item.kind === kind)))
  const one = $derived(pieces.length === 1 ? pieces[0] : null)
  const wearing = $derived(pieces.some((item) => item.files.some((f) => worn.has(f.file.toLowerCase()))))
  const names = $derived(pieces.map((item) => item.name).slice(0, 3).join(', '))
</script>

<div class="item" class:worn={wearing} class:open style={style}>
  <!-- the picture wears a single piece or opens a set; the name always opens the product's page -->
  <div class="main">
    <button class="pic" onclick={(ev) => (one ? onpick(one, ev) : onopen(product))} title={one ? `${wearing ? 'Colors of' : addVerb(one)} ${one.name}\n${product.name}` : `Open ${product.name}`}>
      {#if image}
        <img src={image} alt="" loading="lazy" decoding="async" />
      {:else}
        <div class="noimg">{product.name.slice(0, 2)}</div>
      {/if}
    </button>
    <button class="name" onclick={() => onopen(product)} title="Open {product.name}">{product.name}</button>
    <span class="cat muted">{kind && names ? names : product.vendor}</span>
    {#if product.fits.length}
      <span class="fits">{product.fits.slice(0, 3).map((f) => fitLabel(f)).join(' ')}</span>
    {/if}
  </div>
  {#if wearing}
    {#if one && ontakeoff}
      <button class="badge" onclick={() => ontakeoff(one)} title="Take {one.name} off">Wearing ✕</button>
    {:else}
      <span class="badge">Wearing</span>
    {/if}
  {/if}
  {#if one}
    <div class="swatches">
      {#each one.variants.slice(0, 5) as variant (variant.key)}
        <button class="dot" class:hit={hit?.(variant.name)} title={variant.name} onclick={(ev) => onswatch(one, variant, ev)}>
          {#if variant.thumb}<img src={variant.thumb} alt="" loading="lazy" />{:else}<i></i>{/if}
        </button>
      {/each}
      {#if one.variants.length > 5}
        <button class="more" title="All colors" onclick={(ev) => { ev.stopPropagation(); onmore(one) }}>+{one.variants.length - 5}</button>
      {/if}
    </div>
  {:else}
    <div class="swatches"></div>
  {/if}
</div>

<style>
  .item {
    position: absolute;
    display: grid;
    gap: 4px;
  }

  .main {
    position: relative;
    display: grid;
    gap: 4px;
    /* a promo picture's own width must not widen the card: the square crop is of the column */
    min-width: 0;
    overflow: hidden;
    padding: 6px;
    text-align: left;
    white-space: normal;
    border: 1px solid transparent;
    border-radius: 6px;
  }

  .pic {
    display: block;
    padding: 0;
    min-width: 0;
    background: transparent;
    border: none;
    border-radius: 4px;
  }

  .item.open .main,
  .item:hover .main {
    border-color: var(--line);
  }

  .item.worn .main {
    border-color: var(--accent);
  }

  .badge {
    position: absolute;
    top: 10px;
    left: 10px;
    padding: 1px 6px;
    border: none;
    border-radius: 4px;
    font-size: 11px;
    line-height: 1.5;
    background: var(--accent);
    color: #fff;
  }

  .pic img,
  .noimg {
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

  .name {
    font-size: 12px;
    line-height: 1.25;
    display: -webkit-box;
    -webkit-box-orient: vertical;
    -webkit-line-clamp: 2;
    line-clamp: 2;
    overflow: hidden;
    overflow-wrap: anywhere;
    height: 2.5em;
    padding: 0;
    text-align: left;
    white-space: normal;
    background: none;
    border: none;
    color: inherit;
  }

  .name:hover {
    text-decoration: underline;
  }

  .cat,
  .fits {
    font-size: 10px;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .swatches {
    display: flex;
    align-items: center;
    gap: 4px;
    min-height: 22px;
    padding: 0 6px;
  }

  .dot,
  .dot i {
    width: 18px;
    height: 18px;
    border-radius: 50%;
    background: var(--bg);
    border: 1px solid var(--line);
    padding: 0;
    overflow: hidden;
    flex: none;
  }

  .dot img {
    width: 100%;
    height: 100%;
    object-fit: cover;
    display: block;
  }

  .dot.hit {
    outline: 2px solid var(--accent);
  }

  .more {
    padding: 0 4px;
    font-size: 11px;
    color: var(--muted);
    background: none;
    border: none;
  }
</style>
