<script lang="ts">
  import { untrack } from 'svelte'
  import { app } from '../lib/state/app.svelte'
  import { morphUi } from '../lib/state/morphUi.svelte'
  import { morphRows } from '../lib/morphList'
  import { gridWindow } from './virtualGrid'
  import Slider from './Slider.svelte'
  import { frameBatch } from '../lib/frameBatch'
  import { traceInput, traceMorphed } from '../lib/rtx/trace'

  // The list renders only the rows in view (virtualGrid.ts, one column): a figure has thousands of
  // morphs. Every row is ROW px tall, a group's heading included, so the window is plain arithmetic.
  const ROW = 32

  let tick = $state(0)

  const rows = $derived.by(() => {
    void tick
    void app.version
    const set = app.model?.morphs
    if (!set) return []
    return morphRows(set.channels, (n) => set.weightOf(n), morphUi)
  })

  const total = $derived.by(() => {
    void tick
    const set = app.model?.morphs
    if (!set) return { all: 0, active: 0 }
    const visible = set.channels.filter((c) => !c.hidden)
    return { all: visible.length, active: visible.filter((c) => c.value !== 0 || set.weightOf(c.name) !== 0).length }
  })

  let host = $state<HTMLElement>()
  let list = $state<HTMLElement>()
  /** How far the viewport's top is below the list's top edge. */
  let top = $state(0)
  let viewHeight = $state(0)
  const win = $derived(gridWindow(rows.length, 1, ROW, top, viewHeight, 4))

  // the sidebar's body scrolls; this panel is its only child
  const scroller = $derived(host?.parentElement ?? undefined)

  function measure() {
    if (!scroller || !list) return
    top = scroller.getBoundingClientRect().top - list.getBoundingClientRect().top
    viewHeight = scroller.clientHeight
    morphUi.scroll = scroller.scrollTop
  }

  $effect(() => {
    const s = scroller
    if (!s) return
    const ro = new ResizeObserver(measure)
    ro.observe(s)
    s.addEventListener('scroll', measure, { passive: true })
    // back from another tab: where the list was
    s.scrollTop = untrack(() => morphUi.scroll)
    measure()
    return () => {
      ro.disconnect()
      s.removeEventListener('scroll', measure)
    }
  })

  // a new search starts at the top of its results, not on the return to this tab
  let lastQuery = untrack(() => `${morphUi.filter}|${morphUi.onlyActive}`)
  $effect(() => {
    const q = `${morphUi.filter}|${morphUi.onlyActive}`
    if (q === lastQuery) return
    lastQuery = q
    untrack(() => scroller?.scrollTo({ top: 0 }))
  })

  /** The slider's tooltip; a morph a controller moves says where it is applied, past its own dial. */
  function titleOf(name: string): string {
    const w = app.model?.morphs.weightOf(name) ?? 0
    const dial = app.model?.morphs.get(name) ?? 0
    return Math.abs(w - dial) > 1e-4 ? `${name}: applied at ${w.toFixed(2)} with what drives it` : name
  }

  // slider events arrive faster than frames: the newest value of each morph is applied once per frame
  const pending = frameBatch<number>((latest) => {
    app.model?.morphs.setMany(latest)
    traceMorphed()
    tick++
  })
  // a value still waiting when the panel closes (a tab change) is applied, not lost
  $effect(() => () => pending.flush())

  function set(name: string, v: number) {
    traceInput()
    pending.push(name, v)
  }
</script>

<div bind:this={host}>
  {#if !app.model}
    <div class="empty">No model loaded.</div>
  {:else if total.all === 0}
    <div class="empty">This model has no morph targets.<br /><span class="muted">DAZ FBX exports only include morphs selected in the exporter's Morphs tab.</span></div>
  {:else}
    <div class="section sticky">
      <input type="search" placeholder="Search {total.all} morphs" bind:value={morphUi.filter} />
      <div class="row between">
        <label class="row muted"><input type="checkbox" bind:checked={morphUi.onlyActive} /> Active only ({total.active})</label>
        <button
          class="ghost"
          disabled={total.active === 0}
          onclick={() => {
            pending.flush()
            app.model?.morphs.resetAll()
            tick++
          }}>Reset all</button
        >
      </div>
    </div>
    <div bind:this={list} style:padding-top="{win.before}px" style:padding-bottom="{win.after}px">
      {#each rows.slice(win.start, win.end) as row (row.kind === 'group' ? `#${row.group}` : row.ch.name)}
        <div class="vrow" style:height="{ROW}px">
          {#if row.kind === 'group'}
            <h3>{row.group}</h3>
          {:else}
            <Slider label={row.ch.label} title={titleOf(row.ch.name)} value={row.ch.value} min={row.ch.min} max={row.ch.max} oninput={(v) => set(row.ch.name, v)} />
          {/if}
        </div>
      {/each}
    </div>
  {/if}
</div>

<style>
  input[type='search'] {
    width: 100%;
    margin-bottom: 6px;
  }

  .between {
    justify-content: space-between;
  }

  .sticky {
    position: sticky;
    top: 0;
    background: var(--panel);
    z-index: 2;
  }

  /* every row is ROW tall (set inline): the window is arithmetic. A slider's label never wraps (app.css). */
  .vrow {
    box-sizing: border-box;
    padding: 0 12px;
    display: flex;
    flex-direction: column;
    justify-content: center;
  }

  .vrow h3 {
    margin: 0;
    font-size: 11px;
    font-weight: 600;
    letter-spacing: 0.06em;
    text-transform: uppercase;
    color: var(--muted);
  }
</style>
