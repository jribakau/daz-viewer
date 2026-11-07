<script lang="ts">
  import Icon from '../ui/Icon.svelte'
  import { addVerb } from '../../lib/libraryWire'
  import type { AssetKind } from '../../lib/libraryKinds'
  import { TABS } from '../../lib/libraryKinds'
  import { generationLabel, suits, type Fit } from '../../lib/libraryFigures'
  import type { Item, Product, Variant } from '../../lib/libraryProducts'
  import CardGrid from './CardGrid.svelte'
  import ColorTray from './ColorTray.svelte'
  import ItemMenu from './ItemMenu.svelte'

  const PIECE = new Set<AssetKind>(['characters', 'outfits', 'tops', 'bottoms', 'fullbody', 'shoes', 'headwear', 'accessories', 'hair', 'body', 'props'])
  const LATER: AssetKind[] = ['skin', 'shapes', 'poses', 'scene', 'other']

  let {
    product,
    from,
    image,
    scroller,
    worn,
    openKey,
    figure,
    showOthers,
    favorite,
    hidden,
    hiddenRels,
    onback,
    onuninstall,
    onpick,
    onswatch,
    onmore,
    onclosetray,
    onmove,
    onhide,
    onunhide,
    onattach,
    onfavorite,
    onhideproduct,
    ontakeoff,
  }: {
    product: Product
    from: AssetKind | ''
    image: string | null
    scroller?: HTMLElement
    worn: Set<string>
    openKey: string
    figure: Fit | null
    showOthers: boolean
    favorite: boolean
    hidden: boolean
    /** Files of this product the user hid. */
    hiddenRels: string[]
    onback: () => void
    onuninstall: () => void
    onpick: (item: Item, ev?: MouseEvent) => void
    onswatch: (item: Item | undefined, variant: Variant, ev: MouseEvent) => void
    onmore: (item: Item) => void
    onclosetray: () => void
    onmove: (item: Item, tab: AssetKind | undefined, sub?: string) => void
    onhide: (item: Item) => void
    onunhide: (rels: string[]) => void
    /** A color onto the piece holding `pieceRel`, onto the whole set with '', back where the library puts it with undefined. */
    onattach: (variant: Variant, pieceRel: string | undefined) => void
    onfavorite: () => void
    onhideproduct: () => void
    ontakeoff: (item: Item) => void
  } = $props()

  /** The color whose right-click menu is open, and where. */
  let attach = $state<{ variant: Variant; from?: Item; x: number; y: number } | null>(null)
  const wearables = $derived(product.items.filter((i) => i.role === 'piece' && !i.isUtility))
  function openAttach(from: Item | undefined, variant: Variant, ev: MouseEvent) {
    ev.preventDefault()
    ev.stopPropagation()
    attach = { variant, from, x: ev.clientX, y: ev.clientY }
  }
  function attachTo(rel: string | undefined) {
    if (attach) onattach(attach.variant, rel)
    attach = null
  }

  let expanded = $state<Record<string, boolean>>({})
  const label = (id: AssetKind) => TABS.find((t) => t.id === id)?.label ?? id
  const visible = (item: Item) => showOthers || !figure || suits(item.fits, figure)
  const ofKind = (kind: AssetKind) => product.items.filter((item) => item.kind === kind && !item.isUtility && visible(item))

  const first = $derived(from ? ofKind(from) : [])
  const pieces = $derived(
    TABS.map((t) => t.id)
      .filter((id) => PIECE.has(id) && id !== from)
      .map((id) => [id, ofKind(id)] as const)
      .filter(([, items]) => items.length),
  )
  const later = $derived(LATER.filter((id) => id !== from).map((id) => [id, ofKind(id)] as const).filter(([, items]) => items.length))
  const utilities = $derived(product.items.filter((item) => item.isUtility))
  const others = $derived.by(() => {
    if (showOthers || !figure) return []
    const groups = new Map<string, Item[]>()
    for (const item of product.items) {
      if (item.isUtility || visible(item)) continue
      const name = item.fits[0] ? generationLabel(item.fits[0]) : 'another figure'
      const list = groups.get(name) ?? []
      list.push(item)
      groups.set(name, list)
    }
    return [...groups]
  })

  const backLabel = $derived(from ? label(from) : 'All')
</script>

<svelte:window onclick={() => (attach = null)} onkeydown={(ev) => ev.key === 'Escape' && (attach = null)} />

{#snippet colors(item: Item)}
  <ColorTray {item} onswatch={(i, v, ev) => onswatch(i, v, ev)} onclose={onclosetray} oncontext={(i, v, ev) => openAttach(i, v, ev)} />
{/snippet}

{#snippet items(list: Item[])}
  <CardGrid {scroller} items={list} {openKey} tray={colors}>
    {#snippet card(item, style)}
      {@const wearing = item.files.some((f) => worn.has(f.file.toLowerCase()))}
      <div class="item" class:worn={wearing} class:open={item.key === openKey} style={style}>
        <ItemMenu {item} {onmove} {onhide} />
        {#if wearing}<button class="badge" onclick={() => ontakeoff(item)} title="Take {item.name} off">Wearing ✕</button>{/if}
        <button class="main" onclick={(ev) => onpick(item, ev)} title={wearing ? `Colors of ${item.name}` : `${addVerb(item)} ${item.name}`}>
          {#if item.thumb}<img src={item.thumb} alt="" loading="lazy" decoding="async" />{:else}<div class="noimg">{item.name.slice(0, 2)}</div>{/if}
          <span class="name">{item.name}</span>
          <span class="cat muted">{item.sub || label(item.kind)}</span>
        </button>
        <div class="swatches">
          {#each item.variants.slice(0, 5) as variant (variant.key)}
            <button class="dot" title={variant.name} onclick={(ev) => onswatch(item, variant, ev)} oncontextmenu={(ev) => openAttach(item, variant, ev)}>
              {#if variant.thumb}<img src={variant.thumb} alt="" loading="lazy" decoding="async" />{:else}<i></i>{/if}
            </button>
          {/each}
          {#if item.variants.length > 5}
            <button class="more" onclick={(ev) => { ev.stopPropagation(); onmore(item) }}>+{item.variants.length - 5}</button>
          {/if}
        </div>
      </div>
    {/snippet}
  </CardGrid>
{/snippet}

<div class="page">
  <button class="link back" onclick={onback}>← {backLabel}</button>
  <div class="detail">
    {#if image}<img src={image} alt="" decoding="async" />{/if}
    <div class="dtext">
      <h3>{product.name}</h3>
      <span class="muted small">
        {product.vendor}{#if product.pkg} · {product.pkg.name}{/if}
        {#if product.fits.length} · {product.fits.map((f) => generationLabel(f)).join(', ')}{/if}
      </span>
      {#if product.pkg}<span class="muted small path" title={product.pkg.source}>{product.pkg.source}</span>{/if}
    </div>
    <button class:on={favorite} onclick={onfavorite} title={favorite ? 'Remove from favourites' : 'Keep in favourites'}><Icon name="star" size={14} fill={favorite} />Favourite</button>
    <button onclick={onhideproduct} title={hidden ? 'List it again' : 'Leave it out of the lists'}>{hidden ? 'Unhide' : 'Hide'}</button>
    {#if product.pkg}<button class="danger" onclick={onuninstall}>Uninstall</button>{/if}
  </div>
  <span class="muted small">Right-click a color to put it on another piece. The … on a card moves or hides it. Escape goes back.</span>

  {#if first.length}
    <h4>{label(from as AssetKind)}</h4>
    {@render items(first)}
  {/if}
  {#each pieces as [id, list] (id)}
    <h4>{label(id)}</h4>
    {@render items(list)}
  {/each}
  {#if product.colors.length}
    <h4>Colors for the whole set</h4>
    <div class="colors">
      {#each product.colors as variant (variant.key)}
        <button class="swatch" title={variant.name} onclick={(ev) => onswatch(product.items.find((i) => i.role === 'piece' && !i.isUtility), variant, ev)} oncontextmenu={(ev) => openAttach(undefined, variant, ev)}>
          {#if variant.thumb}<img src={variant.thumb} alt="" />{:else}<i></i>{/if}
          <span>{variant.name}</span>
        </button>
      {/each}
    </div>
  {/if}
  {#each later as [id, list] (id)}
    <h4>{label(id)}</h4>
    {@render items(list)}
  {/each}
  {#each others as [name, list] (name)}
    <button class="link" onclick={() => (expanded[name] = !expanded[name])}>{list.length} items for {name} — {expanded[name] ? 'hide' : 'show'}</button>
    {#if expanded[name]}{@render items(list)}{/if}
  {/each}
  {#if utilities.length}
    <details>
      <summary>Utilities ({utilities.length})</summary>
      {@render items(utilities)}
    </details>
  {/if}
  {#if hiddenRels.length}
    <button class="link" onclick={() => onunhide(hiddenRels)}>{hiddenRels.length === 1 ? '1 hidden file' : `${hiddenRels.length} hidden files`}, show again</button>
  {/if}
</div>

{#if attach}
  <div class="attach" role="menu" tabindex="-1" style="left:{attach.x}px;top:{attach.y}px" onclick={(ev) => ev.stopPropagation()} onkeydown={(ev) => ev.key === 'Escape' && (attach = null)}>
    <span class="muted small">Put {attach.variant.name} on</span>
    {#each wearables as piece (piece.key)}
      <button role="menuitem" disabled={piece === attach.from} onclick={() => attachTo(piece.files[0]?.file)}>{piece.name}</button>
    {/each}
    <button role="menuitem" disabled={!attach.from} onclick={() => attachTo('')}>The whole set</button>
    {#if attach.variant.link === 'user'}<button role="menuitem" onclick={() => attachTo(undefined)}>Where the library puts it</button>{/if}
  </div>
{/if}

<style>
  .page {
    display: grid;
    gap: 12px;
  }

  h4 {
    margin: 4px 0 0;
    font-size: 13px;
  }

  .back {
    justify-self: start;
  }

  .detail {
    display: flex;
    gap: 12px;
    align-items: center;
  }

  .detail img {
    width: 96px;
    height: 96px;
    object-fit: cover;
    border-radius: 6px;
    background: var(--bg);
  }

  .dtext {
    flex: 1;
    display: grid;
    gap: 3px;
    min-width: 0;
  }

  h3 {
    font-size: 15px;
    margin: 0;
  }

  .small {
    font-size: 11px;
  }

  .path {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  button.danger:hover:not(:disabled) {
    border-color: var(--error);
    color: var(--error);
  }

  button.link {
    background: none;
    border: none;
    padding: 0;
    color: var(--accent);
    text-decoration: underline;
    justify-self: start;
  }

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
    background: transparent;
    border-color: transparent;
  }

  .item:hover .main,
  .item.open .main {
    border-color: var(--line);
  }

  .item.worn .main {
    border-color: var(--accent);
  }

  .badge {
    z-index: 2;
    border: none;
    line-height: 1.5;
    position: absolute;
    top: 10px;
    left: 10px;
    padding: 1px 6px;
    border-radius: 4px;
    font-size: 11px;
    background: var(--accent);
    color: #fff;
  }

  .main img,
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
    height: 2.5em;
  }

  .cat {
    font-size: 10px;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .swatches,
  .colors {
    display: flex;
    flex-wrap: wrap;
    gap: 6px;
  }

  .swatches {
    min-height: 22px;
    padding: 0 6px;
    flex-wrap: nowrap;
  }

  .dot,
  .dot i,
  .swatch i {
    background: var(--bg);
    border: 1px solid var(--line);
  }

  .dot,
  .dot i {
    width: 18px;
    height: 18px;
    border-radius: 50%;
    padding: 0;
    overflow: hidden;
    flex: none;
  }

  .dot img,
  .swatch img {
    width: 100%;
    height: 100%;
    object-fit: cover;
  }

  .more {
    padding: 0 4px;
    font-size: 11px;
    color: var(--muted);
    background: none;
    border: none;
  }

  .swatch {
    display: grid;
    justify-items: center;
    gap: 3px;
    width: 72px;
    padding: 4px;
    background: transparent;
  }

  .swatch img,
  .swatch i {
    width: 48px;
    height: 48px;
    border-radius: 4px;
  }

  .swatch span {
    font-size: 10px;
    max-width: 100%;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  details summary {
    cursor: pointer;
    font-size: 13px;
  }

  button.on {
    border-color: var(--accent);
    color: var(--accent);
  }

  .attach {
    position: fixed;
    z-index: 50;
    display: grid;
    gap: 2px;
    min-width: 180px;
    max-height: 60vh;
    overflow-y: auto;
    padding: 6px;
    background: var(--panel);
    border: 1px solid var(--line);
    border-radius: 6px;
    box-shadow: 0 6px 20px rgb(0 0 0 / 0.4);
  }

  .attach button {
    text-align: left;
  }
</style>
