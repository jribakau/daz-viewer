<script lang="ts" generics="T extends { key: string }">
  import type { Snippet } from 'svelte'
  import { fitColumns, placedWindow, rowTop } from '../virtualGrid'

  // One virtual grid. It measures how far it sits below the shared scroller, so a product page
  // can stack several of these in the one scrolling column.
  const CARD_MIN = 120
  const GAP = 10
  const TRAY = 132

  let {
    items,
    scroller,
    openKey = '',
    isOpen,
    tray,
    onclear,
    card,
  }: {
    items: T[]
    scroller?: HTMLElement
    openKey?: string
    /** Which card is open, when that isn't the one whose key is `openKey` (a product holding the open piece). */
    isOpen?: (item: T) => boolean
    /** What the open card shows in a tray under its row: its colors. */
    tray?: Snippet<[T]>
    /** Offered when the list is empty because of the search or a filter. */
    onclear?: () => void
    card: Snippet<[T, string]>
  } = $props()

  let grid = $state<HTMLElement>()
  let gridWidth = $state(0)
  let pitch = $state(0)
  let top = $state(0)
  let viewHeight = $state(0)

  const columns = $derived(fitColumns(gridWidth, CARD_MIN, GAP))
  const estimate = $derived((gridWidth - (columns - 1) * GAP) / columns + 96 + GAP)
  const rowPitch = $derived(pitch || estimate)
  const openIndex = $derived(openKey ? items.findIndex((item) => (isOpen ? isOpen(item) : item.key === openKey)) : -1)
  const trayRow = $derived(tray && openIndex >= 0 ? { afterRow: Math.floor(openIndex / columns), height: TRAY } : undefined)
  const win = $derived(placedWindow(items.length, columns, rowPitch, top, viewHeight, trayRow))

  function cardStyle(index: number): string {
    const col = index % columns
    const width = `((100% - ${(columns - 1) * GAP}px) / ${columns})`
    return `top:${rowTop(Math.floor(index / columns), rowPitch, trayRow)}px;left:calc(${col} * (${width} + ${GAP}px));width:calc(${width})`
  }

  function measure() {
    if (!scroller || !grid) return
    top = scroller.getBoundingClientRect().top - grid.getBoundingClientRect().top
    viewHeight = scroller.clientHeight
    gridWidth = grid.clientWidth
    const rendered = grid.querySelector<HTMLElement>('.item')
    if (rendered) pitch = rendered.offsetHeight + GAP
  }

  $effect(() => {
    const s = scroller
    const g = grid
    if (!s || !g) return
    const ro = new ResizeObserver(measure)
    ro.observe(s)
    ro.observe(g)
    s.addEventListener('scroll', measure, { passive: true })
    measure()
    return () => {
      ro.disconnect()
      s.removeEventListener('scroll', measure)
    }
  })
</script>

<div class="grid" bind:this={grid} style:height="{win.span}px">
  {#each items.slice(win.start, win.end) as item, i (item.key)}
    {@render card(item, cardStyle(win.start + i))}
  {/each}
  {#if tray && trayRow}
    <div class="tray" style="top:{(trayRow.afterRow + 1) * rowPitch}px;height:{TRAY - GAP}px">
      {@render tray(items[openIndex])}
    </div>
  {/if}
  {#if !items.length}<p class="muted none">Nothing matches.{#if onclear} <button class="link" onclick={onclear}>Clear the search and filters</button>{/if}</p>{/if}
</div>

<style>
  .grid {
    position: relative;
  }

  .none {
    position: absolute;
    top: 0;
  }

  .tray {
    position: absolute;
    left: 0;
    right: 0;
  }
</style>
