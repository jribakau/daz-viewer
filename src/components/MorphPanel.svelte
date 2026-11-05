<script lang="ts">
  import { tick as updated, untrack } from 'svelte'
  import { app } from '../lib/state/app.svelte'
  import { morphUi } from '../lib/state/morphUi.svelte'
  import { MORPH_TABS, MORPH_TINY_CM, changedSet, changedShapeSliders, dialIsWeak, dialLabel, dialReason, keepDials, morphRows, morphTabs, pushRecentMorphs, scrollShift, toggleFavorite, type Dials, type MorphChannel, type MorphRow, type MorphTab, type TopicDials } from '../lib/morphList'
  import { native } from '../lib/state/native.svelte'
  import { gridWindow } from './virtualGrid'
  import Slider from './Slider.svelte'
  import Switch from './ui/Switch.svelte'
  import PanelTarget from './PanelTarget.svelte'
  import { frameBatch } from '../lib/frameBatch'
  import Icon from './ui/Icon.svelte'
  import Menu, { type MenuEntry } from './ui/Menu.svelte'
  import Section from './ui/Section.svelte'

  const topic = $derived(native.propTopic<{ figure?: string; channels?: TopicDials }>('morphs/'))
  const figure = $derived(topic?.figure && topic.channels ? topic.figure : null)
  // the topic's dials as they are now: every patch is a new object
  const live = $derived(figure ? (topic?.channels ?? null) : null)

  // What each dial is, built again only when a patch changes more than values and weights
  // (keepDials): what is built from the list alone follows `dials` and `changedDials`, not every patch.
  let kept: Dials | null = null
  const dials = $derived(live ? (kept = keepDials(kept, live)) : (kept = null))
  // A dial's weight and value now. The first reads the topic outright and is only for what
  // `changedDials` already follows, so a drag's frames don't list the dials again.
  const weightNow = (n: string) => kept?.live[n]?.weight ?? 0
  const weightOf = (n: string) => live?.[n]?.weight ?? 0
  const valueOf = (n: string) => live?.[n]?.value ?? 0

  let lastChanged: ReadonlySet<string> = new Set()
  const changedDials = $derived(dials && live ? (lastChanged = changedSet(lastChanged, dials.channels, weightOf)) : (lastChanged = new Set()))

  // The list renders only the rows in view (virtualGrid.ts, one column): a figure has thousands of
  // morphs. Every row is ROW px tall, a group's heading included, so the window is plain arithmetic.
  const ROW = 32

  // dials moved in this view stay listed, or one taken back to its default would vanish under the
  // pointer; they go when the view changes
  let held = $state<ReadonlySet<string>>(new Set())

  const tabs = $derived.by(() => {
    void changedDials
    return dials ? morphTabs(dials.channels, weightNow, { showAll: morphUi.showAll, held }) : []
  })
  // the tab left open, or the first with dials when this figure has none in it
  const tab = $derived(tabs.find((t) => t.tab === morphUi.tab) ?? tabs[0])
  const section = $derived.by(() => {
    const picked = tab ? morphUi.sections[tab.tab] : undefined
    return picked && tab?.sections.some((s) => s.section === picked) ? picked : null
  })
  // a search, Changed, Favourites or Recent looks across every tab, so the tabs stand aside
  const acrossTabs = $derived(morphUi.show !== 'all' || morphUi.onlyActive || morphUi.filter.trim() !== '')

  const rows = $derived.by(() => {
    void changedDials
    return dials
      ? morphRows(dials.channels, weightNow, {
          filter: morphUi.filter,
          onlyActive: morphUi.onlyActive,
          show: morphUi.show,
          favorites: app.settings.morphFavorites,
          recent: app.settings.morphRecent,
          tab: tab?.tab,
          section,
          expanded: morphUi.expanded,
          showAll: morphUi.showAll,
          held,
        })
      : []
  })
  const starred = $derived(new Set(app.settings.morphFavorites))

  function openTab(id: MorphTab) {
    morphUi.tab = id
    morphUi.show = 'all'
    morphUi.onlyActive = false
    morphUi.filter = ''
  }

  function pickSection(name: string | null) {
    if (!tab) return
    if (name) morphUi.sections[tab.tab] = name
    else delete morphUi.sections[tab.tab]
  }

  function togglePack(name: string) {
    morphUi.expanded = morphUi.expanded.includes(name) ? morphUi.expanded.filter((n) => n !== name) : [...morphUi.expanded, name]
  }

  const shown = $derived(dials ? dials.channels.filter((c) => !c.hidden) : [])
  const total = $derived({ all: shown.length, active: shown.filter((c) => changedDials.has(c.name)).length })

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

  // what the list is asked to show: asking for something else starts over
  const query = $derived(`${morphUi.filter}|${morphUi.onlyActive}|${morphUi.show}|${morphUi.tab}|${section}|${morphUi.showAll}`)

  // the dial under the pointer, in a drag
  let dragging: string | undefined

  // Rows that come or go while the view stays (the audit landing seconds after the list did) would slide
  // what's in view, and take a dragged dial out of the rows rendered, its slider with it. The window moves
  // in this same update, before the rows are drawn; the scroll follows once they are, set outright as the
  // browser's own scroll anchoring may have moved it by then.
  let drawn: { rows: readonly MorphRow[]; query: string } | null = null
  $effect.pre(() => {
    const next = { rows, query }
    untrack(() => {
      const shift = drawn && drawn.query === next.query ? scrollShift(drawn.rows, next.rows, top, viewHeight, ROW, dragging) : 0
      drawn = next
      if (!shift || !scroller) return
      const target = scroller.scrollTop + shift
      top += shift
      updated().then(() => {
        if (scroller) scroller.scrollTop = target
        measure()
      })
    })
  })

  // a new search starts at the top of its results, not on the return to this tab
  let lastQuery = untrack(() => query)
  $effect(() => {
    const q = query
    if (q === lastQuery) return
    lastQuery = q
    held = new Set()
    untrack(() => scroller?.scrollTo({ top: 0 }))
  })

  /**
   * The slider's tooltip: its whole label (a long one is cut short beside the slider) and its name;
   * a morph a controller moves says where it is applied, past its own dial; and what the dial does.
   */
  function titleOf(ch: MorphChannel): string {
    const { name, label } = ch
    const w = weightOf(name)
    const dial = valueOf(name)
    const what = label && label !== name ? `${label} (${name})` : name
    const applied = Math.abs(w - dial) > 1e-4 ? `${what}: applied at ${w.toFixed(2)} with what drives it` : what
    const reason = dialReason(ch)
    return reason ? `${applied}. ${reason}` : applied
  }

  // slider events arrive faster than frames: the newest value of each morph is applied once per
  // frame, and goes to the front of the recent dials (saved with the settings, which debounce)
  // (to the figure it was set on: another picked before the frame comes doesn't take it)
  // (the renderer's patch brings the values back: nothing here lists the dials again)
  function sendMany(to: string, latest: Map<string, number>) {
    const values: Record<string, number> = {}
    for (const [name, v] of latest) values[name] = v
    return native.cmd('morph.set', { figure: to, values }).catch(() => {})
  }
  let waitingFor: string | null = null
  const pending = frameBatch<number>((latest) => {
    const target = waitingFor ?? figure
    waitingFor = null
    const answer = target ? sendMany(target, latest) : undefined
    const recent = pushRecentMorphs(app.settings.morphRecent, latest.keys())
    if (recent.join('\n') !== app.settings.morphRecent.join('\n')) app.updateSettings({ morphRecent: recent })
    return answer
  })

  function star(name: string) {
    app.updateSettings({ morphFavorites: toggleFavorite(app.settings.morphFavorites, name) })
  }
  // a value still waiting when the panel closes (a tab change) is applied, not lost
  $effect(() => () => pending.flush())

  // body contact (renderer protocol 20): the body dents where a prop or another person presses into
  // it, and bulges around the dent by a share of the volume pushed in; two people split the overlap
  // by their softness. Held at weight 0 while what it meets moves (another figure's ragdoll). `self`
  // (protocol 29): its own parts press on one another too, a kneel's calf on its thigh.
  interface ContactTopic {
    enabled: boolean
    self?: boolean
    busy: boolean
    held?: boolean
    patches: number
    softness: number
    bulge: number
    reach: number
  }
  const contact = $derived(native.propTopic<ContactTopic>('contact/', figure))
  const contactFail = (e: unknown) => app.notify(`Could not change body contact: ${(e as Error).message ?? e}`, 'error', 8000)
  // a slider's drag: the newest value of each setting, at most once a frame
  const contactBatch = frameBatch<number>((latest) => (figure ? native.cmd('figure.contact', { prop: figure, ...Object.fromEntries(latest) }).catch(contactFail) : undefined))
  $effect(() => () => contactBatch.flush())

  // the chest's soft bones (renderer protocol 24): they answer the chest's motion, a step's bounce
  // and a turn's sway, in either mode, and settle back on the pose
  interface SecondaryTopic {
    available: boolean
    on: boolean
    awake: boolean
    bounce: number
    damping: number
  }
  const soft = $derived(native.propTopic<SecondaryTopic>('secondary/', figure))
  const softFail = (e: unknown) => app.notify(`Could not change the soft body: ${(e as Error).message ?? e}`, 'error', 8000)
  const softBatch = frameBatch<number>((latest) => (figure ? native.cmd('physics.secondary', { prop: figure, ...Object.fromEntries(latest) }).catch(softFail) : undefined))
  $effect(() => () => softBatch.flush())

  // soft flesh (renderer protocol 27): the chest, glutes, belly and thighs trail the body's motion and
  // settle back to the skin, and what is worn over them moves with them
  const FLESH_PARTS = [
    { key: 'chest', label: 'Chest', reset: 0.7 },
    { key: 'glutes', label: 'Glutes', reset: 0.6 },
    { key: 'belly', label: 'Belly', reset: 0.3 },
    { key: 'thighs', label: 'Thighs', reset: 0.4 },
  ] as const
  interface FleshTopic {
    available: boolean
    on: boolean
    awake: boolean
    softness: Record<(typeof FLESH_PARTS)[number]['key'], number>
    damping: number
  }
  const flesh = $derived(native.propTopic<FleshTopic>('soft/', figure))
  const fleshFail = (e: unknown) => app.notify(`Could not change the soft flesh: ${(e as Error).message ?? e}`, 'error', 8000)
  // a slider's drag: a part's softness goes in `softness`, the damping by itself
  const fleshBatch = frameBatch<number>((latest) => {
    if (!figure) return undefined
    const softness: Record<string, number> = {}
    const args: Record<string, unknown> = { prop: figure }
    for (const [key, v] of latest) {
      if (key === 'damping') args.damping = v
      else softness[key] = v
    }
    if (Object.keys(softness).length) args.softness = softness
    return native.cmd('physics.soft', args).catch(fleshFail)
  })
  $effect(() => () => fleshBatch.flush())

  function set(name: string, v: number) {
    if (waitingFor && waitingFor !== figure) pending.flush()
    waitingFor = figure
    if (!held.has(name)) held = new Set(held).add(name)
    dragging = name
    pending.push(name, v)
  }

  // read with the topic, as the kept dials' values are written in place
  const movedSliders = $derived(dials && live ? changedShapeSliders(dials.channels) : [])

  // the sliders alone: unlike Reset all, this leaves the character's own dials
  function resetSliders() {
    pending.discard()
    if (figure) sendMany(figure, new Map(movedSliders.map((name): [string, number] => [name, 0])))
  }

  function resetAll() {
    pending.discard()
    if (figure) native.cmd('morph.reset', { figure }).catch(() => {})
    held = new Set()
  }

  const moreItems = $derived.by((): MenuEntry[] => {
    const all: MenuEntry = { label: 'Reset all dials', icon: 'reset', disabled: total.active === 0, title: "Every dial back to its default, the character's own shape included: the base figure (Ctrl+Z brings it back)", run: resetAll }
    if (acrossTabs || tab?.tab !== 'shape') return [all]
    return [{ label: 'Reset these sliders', icon: 'reset', disabled: movedSliders.length === 0, title: 'These sliders back to 0: the character as it loaded (Ctrl+Z brings them back)', run: resetSliders }, all]
  })
</script>

<svelte:window onpointerup={() => (dragging = undefined)} onpointercancel={() => (dragging = undefined)} />

<div bind:this={host}>
  {#if !dials}
    <PanelTarget id={null} kinds={['figure']} />
    <div class="empty">No figure selected.<br /><span class="muted">Select a DAZ figure in the Scene tab or the viewport.</span></div>
  {:else if total.all === 0}
    <div class="empty">This model has no morph dials.</div>
  {:else}
    <PanelTarget id={native.figure} kinds={['figure']} />
    <div class="section sticky">
      <div class="line">
        <input type="search" placeholder="Search {total.all} morphs" bind:value={morphUi.filter} />
        <Menu items={moreItems} label="More" title="More" variant="ghost icon" align="right">
          {#snippet trigger()}<Icon name="more" size={15} />{/snippet}
        </Menu>
      </div>
      <div class="seg tabs" role="tablist" aria-label="Part of the character">
        {#each tabs as t (t.tab)}
          <button
            role="tab"
            class:on={!acrossTabs && tab?.tab === t.tab}
            aria-selected={!acrossTabs && tab?.tab === t.tab}
            title="{MORPH_TABS.find((x) => x.id === t.tab)?.title}: {t.count} dials{t.changed ? `, ${t.changed} changed` : ''}{t.hidden ? `, ${t.hidden} more with Show all` : ''}"
            onclick={() => openTab(t.tab)}
            >{MORPH_TABS.find((x) => x.id === t.tab)?.label}{#if t.changed}<span class="dot" aria-hidden="true"></span>{/if}</button
          >
        {/each}
      </div>
      <div class="line">
        {#if !acrossTabs && tab && tab.sections.length > 1}
          <select class="part" aria-label="Part of {tab.tab}" value={section ?? ''} onchange={(e) => pickSection(e.currentTarget.value || null)}>
            <option value="">All · {tab.count}</option>
            {#each tab.sections as s (s.section)}
              <option value={s.section}>{s.changed ? '● ' : ''}{s.section} · {s.count}</option>
            {/each}
          </select>
        {/if}
        <div class="views" role="group" aria-label="Across every tab">
          <button class="ghost view" class:on={morphUi.onlyActive} aria-pressed={morphUi.onlyActive} aria-label="Changed: {total.active}" title="Changed: every dial that isn't at its default, whichever tab it is in" onclick={() => (morphUi.onlyActive = !morphUi.onlyActive)}><span class="dot" class:off={total.active === 0} aria-hidden="true"></span><span class="tally">{total.active}</span></button>
          <button class="ghost view" class:on={morphUi.show === 'favorites'} aria-pressed={morphUi.show === 'favorites'} aria-label="Favourites" title="Favourites" onclick={() => (morphUi.show = morphUi.show === 'favorites' ? 'all' : 'favorites')}><Icon name="star" size={14} /></button>
          <button class="ghost view" class:on={morphUi.show === 'recent'} aria-pressed={morphUi.show === 'recent'} aria-label="Recent" title="Recent: the dials changed last" onclick={() => (morphUi.show = morphUi.show === 'recent' ? 'all' : 'recent')}><Icon name="clock" size={14} /></button>
          {#if !acrossTabs && tab && (morphUi.showAll || tab.hidden > 0)}
            <button
              class="ghost view"
              class:on={morphUi.showAll}
              aria-pressed={morphUi.showAll}
              aria-label="Show all{tab.hidden ? `: ${tab.hidden} more` : ''}"
              title="Show all: also list the dials that do little or nothing by themselves, under {MORPH_TINY_CM} cm across their range or only with other dials. Search, Changed, Favourites and Recent always list them"
              onclick={() => (morphUi.showAll = !morphUi.showAll)}><Icon name="eye" size={14} />{#if tab.hidden}<span class="tally">{tab.hidden}</span>{/if}</button
            >
          {/if}
        </div>
      </div>
    </div>
    {#if contact}
      <div class="contact">
        <Section
          title={!contact.enabled ? 'Body contact' : contact.held ? 'Body contact · paused' : contact.busy ? 'Body contact · fitting…' : 'Body contact'}
          id="shape.contact"
          closed
          tip="The body dents where a prop, another person or its own limbs press into it, and the flesh around bulges by the volume pushed in. Once the pose stops; while an animation plays or another figure moves by physics, the dents fade out and Soft flesh, when on, dents as it moves"
          toggle={{ checked: contact.enabled, onchange: (on) => native.cmd('figure.contact', { prop: figure, on }).catch(contactFail), title: 'Body contact' }}
        >
          {#if contact.self !== undefined}
            <Switch
              label="Self-contact"
              title="Its own parts press on one another as a prop does: a kneel's calf on its thigh, an arm on the chest. Each gives way by half. The skin either side of a bent joint is left to the joint"
              checked={contact.self}
              onchange={(self) => native.cmd('figure.contact', { prop: figure, self }).catch(contactFail)}
            />
          {/if}
          <Slider label="Bulge" title="How much of the volume a dent pushes in comes back around it: 0 is a dimple only, 1 keeps the body's volume" value={contact.bulge} min={0} max={1} step={0.05} reset={0.7} oninput={(v) => contactBatch.push('bulge', v)} />
          <Slider label="Softness" title="How much of an overlap with another person this body gives way: half each against someone as soft, all of it at 1 against 0. Against a prop it always gives way" value={contact.softness} min={0} max={1} step={0.05} reset={0.5} oninput={(v) => contactBatch.push('softness', v)} />
          <Slider label="Reach" title="How far along the skin the bulge spreads at least; a deep dent spreads three times its depth" value={contact.reach} min={1} max={10} step={0.5} unit=" cm" reset={3} oninput={(v) => contactBatch.push('reach', v)} />
        </Section>
      </div>
    {/if}
    {#if soft?.available}
      <div class="contact">
        <Section
          title="Soft body"
          id="shape.soft"
          closed
          tip="The chest bounces and sways as the body moves, and settles back on the pose. In either mode; still, it shows the pose exactly"
          toggle={{ checked: soft.on, onchange: (on) => native.cmd('physics.secondary', { prop: figure, on }).catch(softFail), title: 'Soft body' }}
        >
          <Slider label="Bounce" title="How loose the chest is: 0 firm, 1 loose" value={soft.bounce} min={0} max={1} step={0.05} reset={0.5} oninput={(v) => softBatch.push('bounce', v)} />
          <Slider label="Damping" title="How soon it settles: 0 keeps swinging, 1 settles at once" value={soft.damping} min={0} max={1} step={0.05} reset={0.3} oninput={(v) => softBatch.push('damping', v)} />
        </Section>
      </div>
    {/if}
    {#if flesh?.available}
      <div class="contact">
        <Section
          title="Soft flesh"
          id="shape.flesh"
          closed
          tip="The flesh itself trails the body's motion and settles back: the chest, the glutes, the belly and the thighs. In either mode; still, the body is exactly its shape. Clothing over it moves with it, and with Body contact on it dents as it moves where props, people or its own limbs press it"
          toggle={{ checked: flesh.on, onchange: (on) => native.cmd('physics.soft', { prop: figure, on }).catch(fleshFail), title: 'Soft flesh' }}
        >
          {#each FLESH_PARTS as part (part.key)}
            <Slider label={part.label} title="How soft the {part.label.toLowerCase()} is: 0 holds it to the body, 1 is loosest" value={flesh.softness[part.key]} min={0} max={1} step={0.05} reset={part.reset} oninput={(v) => fleshBatch.push(part.key, v)} />
          {/each}
          <Slider label="Damping" title="How soon it settles: 0 keeps swinging, 1 settles at once" value={flesh.damping} min={0} max={1} step={0.05} reset={0.3} oninput={(v) => fleshBatch.push('damping', v)} />
        </Section>
      </div>
    {/if}
    {#if rows.length === 0}
      <div class="empty">
        {#if morphUi.filter.trim()}No morph matches "{morphUi.filter.trim()}".
        {:else if morphUi.show === 'favorites'}No favourites yet. Star a dial to keep it here.
        {:else if morphUi.show === 'recent'}No dials changed yet.
        {:else if morphUi.onlyActive}Every dial is at its default.
        {:else}Nothing here for this figure.{/if}
      </div>
    {/if}
    <div bind:this={list} style:padding-top="{win.before}px" style:padding-bottom="{win.after}px">
      {#each rows.slice(win.start, win.end) as row (row.kind === 'group' ? `#${row.group}` : row.ch.name)}
        <div class="vrow" style:height="{ROW}px">
          {#if row.kind === 'group'}
            {#if row.open !== undefined}
              <h3>
                <button class="ghost pack" aria-expanded={row.open} title={row.open ? 'Fold this pack: its changed dials stay' : 'List this pack'} onclick={() => togglePack(row.group)}>
                  <span class="chev" class:open={row.open}><Icon name="chevron-right" size={12} stroke={2.4} /></span>{row.group}<span class="tally">{row.count}</span>
                </button>
              </h3>
            {:else}
              <h3>{row.group}</h3>
            {/if}
          {:else}
            <div class="dial" class:weak={dialIsWeak(row.ch)}>
              <button
                class="ghost star"
                class:on={starred.has(row.ch.name)}
                aria-pressed={starred.has(row.ch.name)}
                title={starred.has(row.ch.name) ? 'Remove from favourites' : 'Add to favourites'}
                onclick={() => star(row.ch.name)}><Icon name="star" size={13} fill={starred.has(row.ch.name)} /></button
              >
              <Slider label={dialLabel(row.ch)} title={titleOf(row.ch)} value={valueOf(row.ch.name)} min={row.ch.min} max={row.ch.max} reset={row.ch.rest ?? 0} oninput={(v) => set(row.ch.name, v)} />
            </div>
          {/if}
        </div>
      {/each}
    </div>
  {/if}
</div>

<style>
  input[type='search'] {
    flex: 1;
  }

  .sticky {
    position: sticky;
    top: 0;
    display: flex;
    flex-direction: column;
    gap: 6px;
    padding: 8px 14px;
    border-bottom: 1px solid var(--line);
    background: color-mix(in srgb, var(--panel) 94%, transparent);
    backdrop-filter: blur(8px);
    z-index: 2;
  }

  .line {
    display: flex;
    align-items: center;
    gap: 6px;
  }

  .contact {
    padding: 0 14px;
    border-bottom: 1px solid var(--line);
  }

  /* every row is ROW tall (set inline): the window is arithmetic. A slider's label never wraps (app.css). */
  .vrow {
    box-sizing: border-box;
    padding: 0 14px 0 8px;
    display: flex;
    flex-direction: column;
    justify-content: center;
  }

  /* one row at the panel's usual width; it wraps only if the panel is narrower */
  .tabs {
    flex-wrap: wrap;
  }

  .tabs > button {
    position: relative;
    padding: 2px 3px;
    font-size: 11.5px;
    white-space: nowrap;
  }

  /* in the corner, so a tab's width doesn't change with it */
  .tabs .dot {
    position: absolute;
    top: 3px;
    right: 1px;
    width: 4px;
    height: 4px;
  }

  .part {
    flex: 1;
    font-size: 12px;
  }

  .views {
    display: flex;
    align-items: center;
    gap: 1px;
    margin-left: auto;
  }

  .view {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    gap: 3px;
    min-width: 26px;
    min-height: 26px;
    padding: 0 4px;
    color: var(--muted);
  }

  .view.on,
  .view.on:hover:not(:disabled) {
    background: var(--raised);
    color: var(--text);
  }

  .view .tally {
    min-width: 0;
    padding: 0;
  }

  /* something in here is changed */
  .dot {
    display: inline-block;
    flex: none;
    width: 6px;
    height: 6px;
    border-radius: 50%;
    background: var(--accent);
  }

  .dot.off {
    background: var(--faint);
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

  /* does little or nothing by itself. Still a dial: a preset may use it */
  .dial.weak > :global(:last-child) {
    opacity: 0.55;
  }

  /* a row of stars says nothing until one is on: the rest wait for the pointer, in their place so labels line up */
  .star {
    width: 22px;
    min-height: 22px;
    padding: 0;
    color: var(--faint);
    display: inline-flex;
    align-items: center;
    justify-content: center;
    opacity: 0;
  }

  .dial:hover .star,
  .star:focus-visible,
  .star.on {
    opacity: 1;
  }

  .star:hover:not(:disabled) {
    color: var(--muted);
  }

  .star.on {
    color: var(--warn);
  }

  .vrow h3 {
    margin: 0 0 0 6px;
    font-size: 12px;
    font-weight: 600;
    color: var(--text);
  }

  /* a heading that folds, no taller than a row */
  .pack {
    display: flex;
    align-items: center;
    gap: 4px;
    width: 100%;
    min-height: 24px;
    padding: 0;
    border-color: transparent;
    background: transparent;
    font: inherit;
    color: inherit;
    text-align: left;
  }

  .chev {
    display: inline-flex;
    color: var(--faint);
    transition: transform 0.15s var(--ease);
  }

  .chev.open {
    transform: rotate(90deg);
  }
</style>
