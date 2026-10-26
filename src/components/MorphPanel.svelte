<script lang="ts">
  import { untrack } from 'svelte'
  import { app } from '../lib/state/app.svelte'
  import { morphUi } from '../lib/state/morphUi.svelte'
  import { morphRows, pushRecentMorphs, toggleFavorite, type MorphChannel, type MorphShow } from '../lib/morphList'
  import { native } from '../lib/state/native.svelte'
  import { gridWindow } from './virtualGrid'
  import Slider from './Slider.svelte'
  import PanelTarget from './PanelTarget.svelte'
  import { frameBatch } from '../lib/frameBatch'
  import Icon from './ui/Icon.svelte'

  // What the list and the sliders talk to: the renderer's morphs topic.
  interface MorphSource {
    channels: readonly MorphChannel[]
    weightOf(name: string): number
    get(name: string): number
    setMany(latest: Map<string, number>): void
    resetAll(): void
  }

  interface NativeChannel {
    label: string
    group: string
    value: number
    min: number
    max: number
    weight: number
    order: number
  }

  function nativeSource(): MorphSource | null {
    const topic = native.propTopic<{ figure?: string; channels?: Record<string, NativeChannel> }>('morphs/')
    if (!topic?.figure || !topic.channels) return null
    const figure = topic.figure
    const list = Object.entries(topic.channels)
      .map(([name, c]) => ({ name, ...c }))
      .sort((a, b) => a.order - b.order)
    const weight = new Map(list.map((c) => [c.name, c.weight]))
    const value = new Map(list.map((c) => [c.name, c.value]))
    const channels: MorphChannel[] = list.map((c) => ({ name: c.name, label: c.label, group: c.group, value: c.value, min: c.min, max: c.max }))
    return {
      channels,
      weightOf: (n) => weight.get(n) ?? 0,
      get: (n) => value.get(n) ?? 0,
      setMany(latest) {
        const values: Record<string, number> = {}
        for (const [name, v] of latest) values[name] = v
        native.cmd('morph.set', { figure, values }).catch(() => {})
      },
      resetAll() {
        native.cmd('morph.reset', { figure }).catch(() => {})
      },
    }
  }

  // The list renders only the rows in view (virtualGrid.ts, one column): a figure has thousands of
  // morphs. Every row is ROW px tall, a group's heading included, so the window is plain arithmetic.
  const ROW = 32

  let tick = $state(0)

  const source = $derived.by((): MorphSource | null => {
    void tick
    return nativeSource()
  })

  const rows = $derived(
    source
      ? morphRows(source.channels, (n) => source.weightOf(n), { ...morphUi, favorites: app.settings.morphFavorites, recent: app.settings.morphRecent })
      : [],
  )
  const starred = $derived(new Set(app.settings.morphFavorites))
  const SHOW: [MorphShow, string][] = [
    ['all', 'All'],
    ['favorites', 'Favourites'],
    ['recent', 'Recent'],
  ]

  const total = $derived.by(() => {
    if (!source) return { all: 0, active: 0 }
    const visible = source.channels.filter((c) => !c.hidden)
    return { all: visible.length, active: visible.filter((c) => c.value !== 0 || source.weightOf(c.name) !== 0).length }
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
  let lastQuery = untrack(() => `${morphUi.filter}|${morphUi.onlyActive}|${morphUi.show}`)
  $effect(() => {
    const q = `${morphUi.filter}|${morphUi.onlyActive}|${morphUi.show}`
    if (q === lastQuery) return
    lastQuery = q
    untrack(() => scroller?.scrollTo({ top: 0 }))
  })

  /**
   * The slider's tooltip: its whole label (a long one is cut short beside the slider) and its name;
   * a morph a controller moves says where it is applied, past its own dial.
   */
  function titleOf(name: string, label: string): string {
    const w = source?.weightOf(name) ?? 0
    const dial = source?.get(name) ?? 0
    const what = label && label !== name ? `${label} (${name})` : name
    return Math.abs(w - dial) > 1e-4 ? `${what}: applied at ${w.toFixed(2)} with what drives it` : what
  }

  // slider events arrive faster than frames: the newest value of each morph is applied once per
  // frame, and goes to the front of the recent dials (saved with the settings, which debounce)
  const pending = frameBatch<number>((latest) => {
    source?.setMany(latest)
    const recent = pushRecentMorphs(app.settings.morphRecent, latest.keys())
    if (recent.join('\n') !== app.settings.morphRecent.join('\n')) app.updateSettings({ morphRecent: recent })
    tick++
  })

  function star(name: string) {
    app.updateSettings({ morphFavorites: toggleFavorite(app.settings.morphFavorites, name) })
  }
  // a value still waiting when the panel closes (a tab change) is applied, not lost
  $effect(() => () => pending.flush())

  function set(name: string, v: number) {
    pending.push(name, v)
  }
</script>

<div bind:this={host}>
  {#if !source}
    <PanelTarget id={null} kinds={['figure']} />
    <div class="empty">No figure selected.<br /><span class="muted">Select a DAZ figure in the Scene tab or the viewport.</span></div>
  {:else if total.all === 0}
    <div class="empty">This model has no morph dials.</div>
  {:else}
    <PanelTarget id={native.figure} kinds={['figure']} />
    <div class="section sticky">
      <input type="search" placeholder="Search {total.all} morphs" bind:value={morphUi.filter} />
      <div class="seg show" role="group" aria-label="Which dials">
        {#each SHOW as [value, label] (value)}
          <button class:on={morphUi.show === value} aria-pressed={morphUi.show === value} onclick={() => (morphUi.show = value)}>{label}</button>
        {/each}
      </div>
      <div class="row between">
        <label class="row muted small only"><input type="checkbox" class="switch" bind:checked={morphUi.onlyActive} /> Changed only <span class="tally">{total.active}</span></label>
        <button
          class="ghost reset"
          disabled={total.active === 0}
          title="Every dial back to 0, the character's own shape included: the base figure (Ctrl+Z brings it back)"
          onclick={() => {
            pending.discard()
            source?.resetAll()
            tick++
          }}><Icon name="reset" size={13} />Reset all</button
        >
      </div>
    </div>
    <div bind:this={list} style:padding-top="{win.before}px" style:padding-bottom="{win.after}px">
      {#each rows.slice(win.start, win.end) as row (row.kind === 'group' ? `#${row.group}` : row.ch.name)}
        <div class="vrow" style:height="{ROW}px">
          {#if row.kind === 'group'}
            <h3>{row.group}</h3>
          {:else}
            <div class="dial">
              <button
                class="ghost star"
                class:on={starred.has(row.ch.name)}
                aria-pressed={starred.has(row.ch.name)}
                title={starred.has(row.ch.name) ? 'Remove from favourites' : 'Add to favourites'}
                onclick={() => star(row.ch.name)}><Icon name="star" size={13} fill={starred.has(row.ch.name)} /></button
              >
              <Slider label={row.ch.label} title={titleOf(row.ch.name, row.ch.label)} value={row.ch.value} min={row.ch.min} max={row.ch.max} reset={0} oninput={(v) => set(row.ch.name, v)} />
            </div>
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
    background: rgb(21 24 28 / 0.94);
    backdrop-filter: blur(8px);
    z-index: 2;
  }

  /* every row is ROW tall (set inline): the window is arithmetic. A slider's label never wraps (app.css). */
  .vrow {
    box-sizing: border-box;
    padding: 0 14px 0 8px;
    display: flex;
    flex-direction: column;
    justify-content: center;
  }

  .show {
    margin-bottom: 6px;
  }

  .dial {
    display: flex;
    align-items: center;
    gap: 2px;
  }

  .dial > :global(:last-child) {
    flex: 1;
    min-width: 0;
  }

  .star {
    width: 22px;
    min-height: 22px;
    padding: 0;
    color: var(--faint);
    display: inline-flex;
    align-items: center;
    justify-content: center;
  }

  .star:hover:not(:disabled) {
    color: var(--muted);
  }

  .star.on {
    color: var(--warn);
  }

  .only {
    gap: 6px;
    cursor: pointer;
  }

  .reset {
    min-height: 24px;
    padding: 1px 8px;
    font-size: 12px;
  }

  .vrow h3 {
    margin: 0 0 0 6px;
    font-size: 11px;
    font-weight: 600;
    letter-spacing: 0.06em;
    text-transform: uppercase;
    color: var(--muted);
  }
</style>
