<script lang="ts">
  // A colour field: the label, a swatch that opens the picker, and the hex value as a text field (as
  // a Slider's number is). The picker is a popover in the top layer, so the sidebar's scrolling
  // doesn't clip it: a saturation/brightness square, a hue strip, the colour it opened with (a click
  // goes back to it), the hex, an eyedropper for a colour off the render, then the swatches the
  // caller offers, the colours in harmony with one, and the colours used last.
  //
  // Like a Slider, a drag calls `oninput` once a frame and `onchange` on release; a discrete pick
  // calls both. Without `oninput` the picker only previews the colour until the release (the iris,
  // which bakes a texture per change).
  import { tick, untrack } from 'svelte'
  import { app } from '../lib/state/app.svelte'
  import { frameBatch } from '../lib/frameBatch'
  import { HARMONY_SCHEMES, HUELESS, RYB_WHEEL_CSS, harmonyRows, hexToHsv, hsvToHex, parseColor, pushRecentColor, rgbHueToRyb, rybHueToRgb, type Hsv, type Swatch } from '../lib/color'
  import { placePopover } from '../lib/popover'
  import { RECENT_COLORS } from '../lib/ipc'
  import EditMark from './ui/EditMark.svelte'

  interface Props {
    /** With it, a `.field` row (label | swatch | hex), as a Slider is. */
    label?: string
    /** '#rrggbb'; null is no colour (a slashed swatch, an empty hex). */
    value: string | null
    /** Where the picker opens when `value` is null. */
    start?: string
    /** A tooltip on the row, and a note in the picker: "Applied when you let go". */
    title?: string
    swatches?: Swatch[]
    /** The swatches' heading: "Eye colours", "Colour temperature". */
    swatchesLabel?: string
    /** A "Default" button in the picker that goes to this colour. */
    reset?: string
    disabled?: boolean
    oninput?: (hex: string) => void
    onchange?: (hex: string) => void
    /** A person changed it: marked beside the label. */
    edited?: boolean
    /** Takes the change off: the mark's click. */
    onreset?: () => void
  }

  let { label, value, start = '#808080', title, swatches = [], swatchesLabel = 'Swatches', reset, disabled = false, oninput, onchange, edited = false, onreset }: Props = $props()

  const uid = $props.id()
  let button = $state<HTMLButtonElement>()
  let pop = $state<HTMLDivElement>()
  let square = $state<HTMLDivElement>()

  let open = $state(false)
  let place = $state({ left: 0, top: 0, maxHeight: 400 })
  // the picker's own colour, which a topic patch arriving mid-drag must not move
  let hsv = $state<Hsv>({ h: 0, s: 0, v: 0.5 })
  const draft = $derived(hsvToHex(hsv))
  /** The value when the picker opened: the "old" half of the chip. */
  let opened = $state<string | null>(null)
  /** The value when the gesture began; a change that ends where it began is not one. */
  let from: string | null | undefined
  let dragging = $state(false)
  let picking = false

  // the value from outside, between gestures: a patch for an earlier step of a drag must not pull
  // the thumb back. The hue stays where it was through grey and black.
  $effect(() => {
    const v = value ?? start
    untrack(() => {
      if (from !== undefined || hsvToHex(hsv) === v) return
      hsv = hexToHsv(v, $state.snapshot(hsv))
    })
  })

  const batch = frameBatch<string>((latest) => {
    const c = latest.get('c')
    // (a caller that returns its command's answer holds the next colour for it)
    return c ? oninput?.(c) : undefined
  })
  // a colour still waiting when the picker goes is dropped: the caller may be on another surface by
  // then (the Material tab remounts it per surface). Only a drag leaves one waiting.
  $effect(() => () => batch.discard())

  function begin() {
    if (from === undefined) from = value
  }
  /** The colour as it moves: live when the caller takes `oninput`, else only in the picker. */
  function preview(next: Hsv) {
    begin()
    hsv = next
    if (oninput) batch.push('c', hsvToHex(next))
  }
  /** The end of a gesture. */
  function commit() {
    batch.flush()
    const hex = hsvToHex(hsv)
    const was = from
    from = undefined
    if (hex === was) return
    onchange?.(hex)
    app.updateSettings({ recentColors: pushRecentColor(app.settings.recentColors, hex, RECENT_COLORS) })
  }
  /** A discrete pick: a swatch, a typed hex, the eyedropper, the old colour, Default. */
  function set(hex: string) {
    begin()
    preview(hexToHsv(hex, $state.snapshot(hsv)))
    commit()
  }

  // ---- opening and closing

  async function show() {
    if (disabled || !button) return
    opened = value
    hsv = hexToHsv(value ?? start, $state.snapshot(hsv))
    // a hex typed into the picker that closed under it is gone
    if (editing === 'pop') editing = null
    open = true
    await tick()
    if (!pop) return
    pop.showPopover()
    position()
    square?.focus({ preventScroll: true })
  }

  function hide(refocus = false) {
    if (!open) return
    // a gesture still running (a drag on the square or the hue strip, a held arrow key) ends here,
    // with the colour it showed: left open, the value would stop following the panel
    dragging = keyed = false
    if (from !== undefined) commit()
    batch.flush()
    open = false
    if (pop?.matches(':popover-open')) pop.hidePopover()
    // what the panel says now; a picker without oninput previewed a colour the renderer may not have taken
    hsv = hexToHsv(value ?? start, $state.snapshot(hsv))
    if (refocus) button?.focus()
  }

  function position() {
    if (!open || !pop || !button) return
    const r = button.getBoundingClientRect()
    const p = placePopover(r, { w: pop.offsetWidth, h: pop.scrollHeight }, { w: window.innerWidth, h: window.innerHeight })
    place = { left: p.left, top: p.top, maxHeight: p.maxHeight }
  }

  // Escape closes it (and goes no further: not the app's "select nothing"); so does a press
  // outside it, or the focus leaving it. Every picker on a panel listens, so each checks it is the one open.
  function onWindowKey(e: KeyboardEvent) {
    if (!open || picking || e.key !== 'Escape') return
    e.preventDefault()
    e.stopImmediatePropagation()
    hide(true)
  }
  function onWindowPointer(e: PointerEvent) {
    if (!open || picking) return
    const t = e.target as Node
    if (pop?.contains(t) || button?.contains(t)) return
    hide()
  }
  function onFocusOut(e: FocusEvent) {
    const to = e.relatedTarget as Node | null
    // nowhere (a press on the popover's padding) is not leaving; a press outside closes it on its own
    if (!open || picking || !to || pop?.contains(to) || button?.contains(to)) return
    hide()
  }
  // a scroll of the panel under it would leave it floating away from its swatch
  function onWindowScroll(e: Event) {
    if (!open || !button) return
    const t = e.target
    if (t instanceof Node && !pop?.contains(t) && t.contains(button)) hide()
  }

  // ---- the saturation/brightness square

  function fromPointer(e: PointerEvent) {
    const r = square!.getBoundingClientRect()
    const s = Math.min(1, Math.max(0, (e.clientX - r.left) / r.width))
    const v = 1 - Math.min(1, Math.max(0, (e.clientY - r.top) / r.height))
    preview({ h: hsv.h, s, v })
  }
  function squareDown(e: PointerEvent) {
    if (e.button !== 0) return
    square!.setPointerCapture(e.pointerId)
    square!.focus({ preventScroll: true })
    dragging = true
    fromPointer(e)
  }
  function squareMove(e: PointerEvent) {
    if (dragging && square!.hasPointerCapture(e.pointerId)) fromPointer(e)
  }
  function squareUp() {
    if (!dragging) return
    dragging = false
    commit()
  }

  const SQUARE_KEYS = new Set(['ArrowLeft', 'ArrowRight', 'ArrowUp', 'ArrowDown', 'Home', 'End', 'PageUp', 'PageDown'])
  let keyed = false
  function squareKey(e: KeyboardEvent) {
    if (!SQUARE_KEYS.has(e.key)) return
    // handled here only: the app's shortcuts (commands.svelte.ts) listen on the window
    e.preventDefault()
    e.stopPropagation()
    const by = e.shiftKey ? 0.1 : 0.01
    const c = (x: number) => Math.min(1, Math.max(0, +x.toFixed(4)))
    let { s, v } = hsv
    if (e.key === 'ArrowLeft') s = c(s - by)
    else if (e.key === 'ArrowRight') s = c(s + by)
    else if (e.key === 'ArrowUp') v = c(v + by)
    else if (e.key === 'ArrowDown') v = c(v - by)
    else if (e.key === 'PageUp') v = c(v + 0.1)
    else if (e.key === 'PageDown') v = c(v - 0.1)
    else if (e.key === 'Home') s = 0
    else s = 1
    keyed = true
    preview({ h: hsv.h, s, v })
  }
  function squareKeyUp(e: KeyboardEvent) {
    // a held key repeats: each step is an input, and the change comes on release
    if (!SQUARE_KEYS.has(e.key) || !keyed) return
    e.stopPropagation()
    keyed = false
    commit()
  }

  // ---- the hex fields: the row's and the picker's. Enter or leaving applies, Escape gives up.

  let editing = $state<'row' | 'pop' | null>(null)
  let text = $state('')
  let notice = $state<string | null>(null)
  let noticeAt = $state<'row' | 'pop'>('row')
  let noticeTimer: ReturnType<typeof setTimeout> | undefined
  function flash(t: string, at: 'row' | 'pop') {
    notice = t
    noticeAt = at
    clearTimeout(noticeTimer)
    noticeTimer = setTimeout(() => (notice = null), 2500)
  }
  $effect(() => () => clearTimeout(noticeTimer))

  function hexFocus(where: 'row' | 'pop', e: FocusEvent) {
    editing = where
    text = where === 'pop' ? draft : (value ?? '')
    const field = e.currentTarget as HTMLInputElement
    void tick().then(() => field.select())
  }
  function hexCommit() {
    if (!editing) return
    const at = editing
    const was = at === 'pop' ? draft : value
    editing = null
    const t = text.trim()
    if (!t || t.toLowerCase() === was) return
    const hex = parseColor(t)
    if (!hex) return flash('Enter a colour like #a0c4ff', at)
    set(hex)
  }
  function hexKey(e: KeyboardEvent) {
    const field = e.currentTarget as HTMLInputElement
    if (e.key === 'Enter') {
      e.preventDefault()
      hexCommit()
      if (field.closest('[popover]')) square?.focus()
      else field.blur()
    } else if (e.key === 'Escape' && !open) {
      editing = null
      field.blur()
    }
  }

  // ---- the eyedropper: a colour from anywhere on screen, the render among it

  interface EyeDropperLike {
    open(o?: { signal?: AbortSignal }): Promise<{ sRGBHex: string }>
  }
  const Dropper = (globalThis as unknown as { EyeDropper?: new () => EyeDropperLike }).EyeDropper
  /** A colour off the screen, into `use`: this picker's colour, or the harmony's pinned one. */
  async function dropper(use: (hex: string) => void) {
    if (!Dropper) return
    picking = true
    try {
      const got = parseColor((await new Dropper().open()).sRGBHex)
      if (got) use(got)
    } catch (e) {
      if ((e as Error)?.name !== 'AbortError') console.warn('eyedropper', e)
    } finally {
      picking = false
      square?.focus({ preventScroll: true })
    }
  }

  // ---- harmony: the colours that go with one, turned on the painter's wheel (color.ts harmonyRows).
  // The one matched is pinned for every picker (the outfit, taken off the screen), else this picker's
  // colour as it opened, so the swatches stay put while a pick of one changes the colour.
  const pinned = $derived(app.settings.harmonyAnchor)
  const anchor = $derived(pinned ?? opened ?? start)
  const scheme = $derived(HARMONY_SCHEMES.find((x) => x.id === app.settings.harmonyScheme) ?? HARMONY_SCHEMES[0])
  const rows = $derived(harmonyRows(anchor, scheme.id))
  const anchorHsv = $derived(hexToHsv(anchor))
  const anchorRyb = $derived(rgbHueToRyb(anchorHsv.h))
  const hueless = $derived(anchorHsv.s < HUELESS)
  const pin = (hex: string | null) => app.updateSettings({ harmonyAnchor: hex })
  // a point of a scheme's little wheel, painter's degrees from the top, clockwise
  const onWheel = (deg: number) => {
    const a = (deg * Math.PI) / 180
    return { left: `${50 + 31 * Math.sin(a)}%`, top: `${50 - 31 * Math.cos(a)}%` }
  }
  const wheelColor = (ryb: number) => hsvToHex({ h: rybHueToRgb(ryb), s: 0.85, v: 0.95 })

  const recent = $derived(app.settings.recentColors)
  const shown = $derived(value ?? '')
  const pct = (x: number) => `${Math.round(x * 100)}%`
</script>

<svelte:window onkeydowncapture={onWindowKey} onpointerdowncapture={onWindowPointer} onresize={position} onscrollcapture={onWindowScroll} />

{#snippet well()}
  <button
    bind:this={button}
    class="well"
    class:none={value === null}
    class:open
    style:background-color={value ?? undefined}
    {disabled}
    aria-haspopup="dialog"
    aria-expanded={open}
    aria-controls="{uid}-pop"
    aria-label="{label ?? 'Colour'}: {value ?? 'none'}"
    title={label ? undefined : title}
    onclick={() => (open ? hide(true) : show())}
    onfocusout={onFocusOut}
  ></button>
{/snippet}

{#if label}
  <div class="field" {title}>
    <span class="marked"><span class="text">{label}</span>{#if edited}<EditMark {onreset} />{/if}</span>
    {@render well()}
    <span class="hex-wrap">
      <input
        class="hex"
        class:bad={!!notice && noticeAt === 'row'}
        type="text"
        spellcheck="false"
        autocomplete="off"
        maxlength="20"
        aria-label="{label} (hex)"
        placeholder="none"
        {disabled}
        value={editing === 'row' ? text : shown}
        onfocus={(e) => hexFocus('row', e)}
        oninput={(e) => (text = e.currentTarget.value)}
        onblur={hexCommit}
        onkeydown={hexKey}
      />
      {#if notice && noticeAt === 'row'}<span class="notice" role="status">{notice}</span>{/if}
    </span>
  </div>
{:else}
  {@render well()}
{/if}

<!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
<div
  bind:this={pop}
  id="{uid}-pop"
  class="pop"
  popover="manual"
  role="dialog"
  tabindex="-1"
  aria-label="{label ?? 'Colour'} picker"
  style:left="{place.left}px"
  style:top="{place.top}px"
  style:max-height="{place.maxHeight}px"
  onfocusout={onFocusOut}
  onkeydown={(e) => {
    // plain keys stay in the picker: R, G, Delete and the digits are shortcuts on the window
    if (!e.ctrlKey && !e.metaKey && e.key !== 'Escape') e.stopPropagation()
  }}
>
  {#if open}
    <div
      bind:this={square}
      class="square"
      class:dragging
      style:--hue={hsv.h}
      tabindex="0"
      role="slider"
      aria-roledescription="2D slider"
      aria-label="Saturation and brightness"
      aria-valuemin={0}
      aria-valuemax={100}
      aria-valuenow={Math.round(hsv.v * 100)}
      aria-valuetext="Saturation {pct(hsv.s)}, brightness {pct(hsv.v)}"
      onpointerdown={squareDown}
      onpointermove={squareMove}
      onpointerup={squareUp}
      onlostpointercapture={squareUp}
      onkeydown={squareKey}
      onkeyup={squareKeyUp}
    >
      <i class="thumb" style:left={pct(hsv.s)} style:top={pct(1 - hsv.v)} style:background-color={draft}></i>
    </div>

    <input
      class="hue"
      type="range"
      min="0"
      max="359"
      step="1"
      aria-label="Hue"
      style:--hue={hsv.h}
      value={Math.round(hsv.h)}
      oninput={(e) => preview({ ...hsv, h: +e.currentTarget.value })}
      onchange={commit}
    />

    <div class="row now">
      <div class="chip" role="group" aria-label="Before and now">
        <button
          class="was"
          class:none={opened === null}
          style:background-color={opened ?? undefined}
          disabled={opened === null || opened === draft}
          title={opened ? `Back to ${opened}` : 'There was no colour'}
          aria-label={opened ? `Back to ${opened}` : 'No colour before'}
          onclick={() => opened && set(opened)}
        ></button>
        <span class="is" style:background-color={draft} title="Now {draft}"></span>
      </div>
      <input
        class="hex pop-hex"
        class:bad={!!notice && noticeAt === 'pop'}
        type="text"
        spellcheck="false"
        autocomplete="off"
        maxlength="20"
        aria-label="Hex"
        value={editing === 'pop' ? text : draft}
        onfocus={(e) => hexFocus('pop', e)}
        oninput={(e) => (text = e.currentTarget.value)}
        onblur={hexCommit}
        onkeydown={hexKey}
      />
      {#if Dropper}
        <button class="tool" onclick={() => dropper(set)} title="Pick a colour from the screen, the render among it" aria-label="Pick a colour from the screen">
          <svg viewBox="0 0 16 16" width="14" height="14" aria-hidden="true"
            ><path d="M10.6 1.9a1.9 1.9 0 0 1 2.7 0l.8.8a1.9 1.9 0 0 1 0 2.7l-1.6 1.6.6.6-1 1-.6-.6-5.4 5.4H3.4L2 14.8 1.2 14l1.4-1.4V9.9L8 4.5l-.6-.6 1-1 .6.6zM8.9 5.4 3.6 10.7v1.7h1.7l5.3-5.3z" fill="currentColor" /></svg
          >
        </button>
      {/if}
    </div>
    {#if notice && noticeAt === 'pop'}<p class="notice-line" role="status">{notice}</p>{/if}

    {#if swatches.length}
      <div class="group">
        <span class="caption">{swatchesLabel}</span>
        <div class="swatches">
          {#each swatches as s (s.color + s.name)}
            <button class="sw" class:on={s.color === draft} style:background-color={s.color} title="{s.name} ({s.color})" aria-label={s.name} aria-pressed={s.color === draft} onclick={() => set(s.color)}></button>
          {/each}
        </div>
      </div>
    {/if}

    <div class="group harmony">
      <div class="harmony-head">
        <span class="caption">Harmony</span>
        <span class="anchor-tools">
          <span
            class="anchor"
            class:pinned={!!pinned}
            style:background-color={anchor}
            title={pinned ? `Matching ${pinned}, pinned for every colour picker` : `Matching ${anchor}, the colour this picker opened with`}
          ></span>
          {#if pinned}
            <button class="tool mini" onclick={() => pin(null)} title="Unpin {pinned}: each picker matches its own colour again" aria-label="Unpin the colour to match">
              <svg viewBox="0 0 16 16" width="11" height="11" aria-hidden="true"><path d="M4 4l8 8M12 4l-8 8" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" /></svg>
            </button>
          {:else}
            <button class="tool mini" onclick={() => pin(draft)} title="Pin {draft} as the colour to match, in every colour picker" aria-label="Pin this colour to match">
              <svg viewBox="0 0 16 16" width="12" height="12" aria-hidden="true"
                ><path d="M10.2 1.6l4.2 4.2-1.5.5-2.6 2.6.3 3.2-1.3 1.3-2.9-2.9-3.6 3.6-.9-.9 3.6-3.6-2.9-2.9 1.3-1.3 3.2.3 2.6-2.6z" fill="currentColor" /></svg
              >
            </button>
          {/if}
          {#if Dropper}
            <button class="tool mini" onclick={() => dropper(pin)} title="Pin a colour from the screen to match, in every colour picker: the outfit, the hair" aria-label="Pin a colour from the screen to match">
              <svg viewBox="0 0 16 16" width="12" height="12" aria-hidden="true"
                ><path d="M10.6 1.9a1.9 1.9 0 0 1 2.7 0l.8.8a1.9 1.9 0 0 1 0 2.7l-1.6 1.6.6.6-1 1-.6-.6-5.4 5.4H3.4L2 14.8 1.2 14l1.4-1.4V9.9L8 4.5l-.6-.6 1-1 .6.6zM8.9 5.4 3.6 10.7v1.7h1.7l5.3-5.3z" fill="currentColor" /></svg
              >
            </button>
          {/if}
        </span>
      </div>
      <div class="schemes" role="group" aria-label="Harmony">
        {#each HARMONY_SCHEMES as sc (sc.id)}
          {@const own = hueless ? { left: '50%', top: '50%' } : onWheel(anchorRyb)}
          <button class="scheme" class:on={scheme.id === sc.id} aria-pressed={scheme.id === sc.id} title="{sc.name}: {sc.title}" aria-label={sc.name} onclick={() => app.updateSettings({ harmonyScheme: sc.id })}>
            <span class="wheel" style:background={RYB_WHEEL_CSS}></span>
            {#if !hueless}
              {#each sc.turns as t (t)}
                {@const p = onWheel(anchorRyb + t)}
                <i class="dot" style:left={p.left} style:top={p.top} style:background-color={wheelColor(anchorRyb + t)}></i>
              {/each}
            {/if}
            <i class="dot own" style:left={own.left} style:top={own.top} style:background-color={anchor}></i>
          </button>
        {/each}
      </div>
      <span class="muted small">{scheme.name}{pinned ? ', with the pinned colour' : ''}</span>
      {#if rows}
        <div class="tones">
          {#each rows as r (r.turn)}
            <div class="tone-set" role="group" aria-label={r.tones[0].name.split(',')[0]}>
              {#each r.tones as t (t.name)}
                <button class="sw" class:on={t.color === draft} style:background-color={t.color} title="{t.name} ({t.color})" aria-label={t.name} aria-pressed={t.color === draft} onclick={() => set(t.color)}></button>
              {/each}
            </div>
          {/each}
        </div>
      {:else}
        <p class="muted small">A grey has no hue to turn on the wheel: pin a colour to match, or choose Monochrome.</p>
      {/if}
    </div>

    {#if recent.length}
      <div class="group">
        <span class="caption">Recent</span>
        <div class="swatches">
          {#each recent as c (c)}
            <button class="sw" class:on={c === draft} style:background-color={c} title={c} aria-label={c} aria-pressed={c === draft} onclick={() => set(c)}></button>
          {/each}
        </div>
      </div>
    {/if}

    {#if reset || (title && !oninput)}
      <div class="foot">
        {#if title && !oninput}<span class="muted note">{title}</span>{/if}
        {#if reset}<button class="ghost def" disabled={draft === reset} onclick={() => set(reset)} title="Back to {reset}">Default</button>{/if}
      </div>
    {/if}
  {/if}
</div>

<style>
  /* the swatch: the colour, a bar as wide as a slider's track */
  .well {
    display: block;
    width: 100%;
    height: 22px;
    padding: 0;
    border: 1px solid var(--line-2);
    border-radius: var(--radius-sm);
    box-shadow: inset 0 0 0 1px rgb(0 0 0 / 0.25);
    transition: border-color 0.1s, box-shadow 0.1s;
  }

  .well:hover:not(:disabled) {
    border-color: var(--line-hover);
    background-image: linear-gradient(rgb(255 255 255 / 0.06), rgb(255 255 255 / 0.06));
  }

  .well.open {
    border-color: var(--accent);
    box-shadow: inset 0 0 0 1px rgb(0 0 0 / 0.25), 0 0 0 1px var(--accent);
  }

  .well:focus-visible {
    outline: 2px solid var(--accent);
    outline-offset: 1px;
  }

  /* no colour: a slash across, as a swatch with nothing in it */
  .none,
  .none:hover:not(:disabled) {
    background: linear-gradient(to top right, transparent calc(50% - 1px), var(--error) 50%, transparent calc(50% + 1px)), var(--bg);
  }

  .hex-wrap {
    position: relative;
  }

  /* reads like a Slider's number until hovered or focused */
  .hex {
    width: 100%;
    padding: 2px 4px;
    font-size: 12px;
    font-variant-numeric: tabular-nums;
    text-align: right;
    color: var(--muted);
    background: transparent;
    border: 1px solid transparent;
  }

  .hex:hover:not(:disabled) {
    border-color: var(--line-2);
    cursor: text;
  }

  .hex:focus {
    color: var(--text);
    background: var(--bg);
    border-color: var(--accent-2);
    outline: none;
  }

  .hex.bad {
    border-color: var(--error);
  }

  .notice {
    position: absolute;
    top: calc(100% + 3px);
    right: 0;
    z-index: 5;
    padding: 3px 7px;
    white-space: nowrap;
    font-size: 11px;
    color: var(--text);
    background: var(--panel-2);
    border: 1px solid var(--error);
    border-radius: 4px;
    box-shadow: 0 4px 12px rgb(0 0 0 / 0.35);
    pointer-events: none;
  }

  /* ---- the popover */
  .pop {
    position: fixed;
    inset: auto;
    margin: 0;
    width: 232px;
    overflow: auto;
    padding: 10px;
    color: var(--text);
    background: var(--panel-2);
    border: 1px solid var(--line-2);
    border-radius: var(--radius-lg);
    box-shadow: var(--shadow-2);
  }

  .pop:popover-open {
    display: grid;
    gap: 10px;
  }

  .square {
    position: relative;
    height: 140px;
    border-radius: 4px;
    cursor: crosshair;
    touch-action: none;
    background:
      linear-gradient(to top, #000, transparent),
      linear-gradient(to right, #fff, transparent),
      hsl(calc(var(--hue) * 1deg) 100% 50%);
    box-shadow: inset 0 0 0 1px rgb(0 0 0 / 0.3);
  }

  .square:focus-visible {
    outline: 2px solid var(--accent);
    outline-offset: 2px;
  }

  .thumb {
    position: absolute;
    width: 14px;
    height: 14px;
    border-radius: 50%;
    border: 2px solid #fff;
    box-shadow: 0 0 0 1px rgb(0 0 0 / 0.55), 0 1px 3px rgb(0 0 0 / 0.5);
    transform: translate(-50%, -50%);
    pointer-events: none;
  }

  .square.dragging .thumb,
  .square:focus-visible .thumb {
    width: 16px;
    height: 16px;
  }

  .hue {
    -webkit-appearance: none;
    appearance: none;
    height: 12px;
    margin: 0;
    border-radius: 6px;
    background: linear-gradient(to right, #f00 0%, #ff0 16.67%, #0f0 33.33%, #0ff 50%, #00f 66.67%, #f0f 83.33%, #f00 100%);
    box-shadow: inset 0 0 0 1px rgb(0 0 0 / 0.3);
    cursor: pointer;
  }

  /* the rainbow is the input's own background: no track drawn over it (app.css draws one for sliders) */
  .hue::-webkit-slider-runnable-track {
    height: 12px;
    background: none;
  }

  .hue::-webkit-slider-thumb {
    -webkit-appearance: none;
    appearance: none;
    width: 14px;
    height: 14px;
    margin-top: -1px;
    border-radius: 50%;
    border: 2px solid #fff;
    background: hsl(calc(var(--hue) * 1deg) 100% 50%);
    box-shadow: 0 0 0 1px rgb(0 0 0 / 0.55), 0 1px 3px rgb(0 0 0 / 0.5);
  }

  .hue:focus-visible {
    outline: 2px solid var(--accent);
    outline-offset: 2px;
  }

  .now {
    gap: 6px;
  }

  /* before | now, as one chip */
  .chip {
    display: flex;
    flex: none;
    width: 56px;
    height: 26px;
    border: 1px solid var(--line);
    border-radius: 4px;
    overflow: hidden;
  }

  .chip > * {
    flex: 1;
  }

  .was {
    padding: 0;
    border: none;
    border-radius: 0;
  }

  .was:not(:disabled):hover {
    box-shadow: inset 0 0 0 2px rgb(255 255 255 / 0.5);
  }

  .was:disabled {
    opacity: 1;
  }

  .was:focus-visible {
    outline: 2px solid var(--accent);
    outline-offset: -2px;
  }

  .pop-hex {
    flex: 1;
    min-width: 0;
    height: 26px;
    text-align: left;
    color: var(--text);
    background: var(--bg);
    border-color: var(--line);
    border-radius: var(--radius);
  }

  .tool {
    display: grid;
    place-items: center;
    flex: none;
    width: 28px;
    height: 26px;
    padding: 0;
    color: var(--muted);
  }

  .tool:hover:not(:disabled) {
    color: var(--text);
  }

  .notice-line {
    margin: -4px 0 0;
    font-size: 11px;
    color: var(--error);
  }

  .group {
    display: grid;
    gap: 4px;
  }

  .caption {
    font-size: 11px;
    font-weight: 600;
    color: var(--muted);
  }

  .swatches {
    display: flex;
    flex-wrap: wrap;
    gap: 4px;
  }

  .sw {
    width: 20px;
    height: 20px;
    padding: 0;
    border: 1px solid rgb(0 0 0 / 0.35);
    border-radius: 4px;
    box-shadow: inset 0 0 0 1px rgb(255 255 255 / 0.08);
    transition: transform 0.08s;
  }

  .sw:hover:not(:disabled) {
    transform: scale(1.15);
    border-color: rgb(255 255 255 / 0.6);
  }

  .sw.on {
    box-shadow: 0 0 0 2px var(--panel-2), 0 0 0 3px var(--accent);
  }

  .sw:focus-visible {
    outline: 2px solid var(--accent);
    outline-offset: 1px;
  }

  /* ---- harmony */
  .harmony-head {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: 6px;
  }

  .anchor-tools {
    display: flex;
    align-items: center;
    gap: 2px;
  }

  .anchor {
    width: 18px;
    height: 18px;
    margin-right: 2px;
    border: 1px solid rgb(0 0 0 / 0.35);
    border-radius: 50%;
    box-shadow: inset 0 0 0 1px rgb(255 255 255 / 0.08);
  }

  .anchor.pinned {
    box-shadow: 0 0 0 2px var(--panel-2), 0 0 0 3px var(--accent);
  }

  .tool.mini {
    width: 20px;
    height: 20px;
  }

  .schemes {
    display: flex;
    gap: 4px;
  }

  /* a scheme as a little painter's wheel, the colour and its partners as dots on it */
  .scheme {
    position: relative;
    width: 28px;
    height: 28px;
    padding: 0;
    border-radius: 50%;
  }

  .scheme.on {
    border-color: var(--accent);
    box-shadow: 0 0 0 1px var(--accent);
  }

  .wheel {
    position: absolute;
    inset: 3px;
    border-radius: 50%;
    opacity: 0.55;
    mask: radial-gradient(circle, transparent 48%, #000 52%);
  }

  .scheme.on .wheel,
  .scheme:hover .wheel {
    opacity: 0.9;
  }

  .dot {
    position: absolute;
    width: 6px;
    height: 6px;
    border-radius: 50%;
    border: 1px solid rgb(0 0 0 / 0.6);
    transform: translate(-50%, -50%);
    pointer-events: none;
  }

  .dot.own {
    width: 8px;
    height: 8px;
    border: 1.5px solid #fff;
    box-shadow: 0 0 0 1px rgb(0 0 0 / 0.55);
  }

  .tones {
    display: flex;
    flex-wrap: wrap;
    gap: 4px 8px;
  }

  .tone-set {
    display: flex;
    gap: 3px;
  }

  .small {
    margin: 0;
    font-size: 11px;
    line-height: 1.35;
  }

  .foot {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: 8px;
  }

  .note {
    font-size: 11px;
    line-height: 1.35;
  }

  .def {
    margin-left: auto;
    padding: 2px 8px;
    font-size: 12px;
  }
</style>
