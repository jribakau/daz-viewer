<script lang="ts">
  import { tick } from 'svelte'
  import EditMark from './ui/EditMark.svelte'

  interface Props {
    label: string
    value: number
    min?: number
    max?: number
    step?: number
    digits?: number
    title?: string
    /** Shown after the number, e.g. '×' or '°'. */
    unit?: string
    disabled?: boolean
    /** Each step of a drag. Without it the value goes only on release (a change that cooks a texture). */
    oninput?: (v: number) => void
    onchange?: (v: number) => void
    /** Value a double click on the slider returns to; without it a double click does nothing. */
    reset?: number
    /** A person changed it: marked beside the label. */
    edited?: boolean
    /** Takes the change off (no number to name: the surface's own): the mark's click and the double click. */
    onreset?: () => void
    /** The surfaces it edits don't all have this value: says so in place of the number. */
    mixed?: boolean
    /** The number as the field shows it, in place of `digits` (a clock's 17:30). */
    format?: (v: number) => string
    /** A typed value back to a number, with `format`; NaN when it isn't one. */
    parse?: (text: string) => number
  }

  let { label, value, min = 0, max = 1, step = 0.01, digits = 2, title, unit = '', disabled = false, oninput, onchange, reset, edited = false, onreset, mixed = false, format, parse }: Props = $props()
  const written = (v: number) => (format ? format(v) : v.toFixed(digits))

  // the reset gesture is said where the slider is, not left to be found
  const tip = $derived(onreset ? `${title ? `${title}. ` : ''}Double-click the slider to go back to the surface's own` : reset === undefined ? title : `${title ? `${title}. ` : ''}Double-click the slider to reset to ${written(reset)}${unit}`)

  // The number beside the slider is a text field: click it, type a value, Enter or leaving the
  // field applies it (clamped to the slider's range), Escape gives up. Arrow keys step it.
  let editing = $state(false)
  let selectOnMouseUp = false
  let draft = $state('')
  /** What the field said when it took the focus: leaving it unchanged applies nothing. */
  let focused = ''

  const clamp = (v: number) => Math.min(max, Math.max(min, v))
  // the filled part of the track (app.css): from the start, or from 0 on a range through it (a morph
  // dial, a rotation), to the value dragged to until the caller's comes back (a value the renderer
  // takes arrives a frame or more later). The number follows it too, on a change that goes on release.
  let dragged = $derived(value)
  const shown = $derived(mixed && dragged === value ? 'mixed' : `${written(dragged)}${unit}`)
  const at = (v: number) => (max > min ? ((clamp(v) - min) / (max - min)) * 100 : 0)
  const zero = $derived(min < 0 && max > 0 ? at(0) : 0)
  const from = $derived(`${Math.min(zero, at(dragged))}%`)
  const fill = $derived(`${Math.max(zero, at(dragged))}%`)

  // a typed value outside the range is limited to it, and the field says so for a moment
  let notice = $state<string | null>(null)
  let noticeTimer: ReturnType<typeof setTimeout> | undefined
  function flash(text: string) {
    notice = text
    clearTimeout(noticeTimer)
    noticeTimer = setTimeout(() => (notice = null), 2500)
  }
  $effect(() => () => clearTimeout(noticeTimer))

  function set(v: number) {
    oninput?.(v)
    onchange?.(v)
  }

  function commit() {
    if (!editing) return
    editing = false
    // only looked at: the rounded text is not the value (a light of 0.042 reads 0.04, and would become it)
    if (draft === focused) return
    // accept a comma as the decimal separator, and ignore the unit if it was typed back
    // strict: "4.00abc" is not a number, where parseFloat would read 4
    const text = draft.trim().replace(',', '.')
    const bare = unit.trim() && text.endsWith(unit.trim()) ? text.slice(0, -unit.trim().length).trim() : text
    const v = bare === '' ? NaN : parse ? parse(bare) : Number(bare)
    if (!Number.isFinite(v)) {
      if (draft.trim() && draft.trim() !== shown) flash('Enter a number')
      return
    }
    const limited = clamp(v)
    if (limited !== v) flash(`Limited to ${written(min)}–${written(max)}${unit}`)
    if (limited !== value) set(limited)
  }

  function onkeydown(e: KeyboardEvent) {
    const field = e.currentTarget as HTMLInputElement
    if (e.key === 'Enter') {
      commit()
      field.blur()
    } else if (e.key === 'Escape') {
      editing = false
      field.blur()
    } else if (e.key === 'ArrowUp' || e.key === 'ArrowDown') {
      e.preventDefault()
      // Shift steps ten times further, from the number shown: the value the last step sent may not be back yet
      const by = step * (e.shiftKey ? 10 : 1) * (e.key === 'ArrowUp' ? 1 : -1)
      const typed = draft.trim().replace(',', '.')
      const shown = !editing ? NaN : parse ? parse(typed) : Number(typed)
      const v = clamp(+((Number.isFinite(shown) ? shown : value) + by).toFixed(10))
      // a held key repeats: each step is an input, and the change (a bake, for some) comes on release
      oninput?.(v)
      stepped = v
      draft = written(v)
    }
  }

  let stepped: number | null = null
  function onkeyup(e: KeyboardEvent) {
    if ((e.key === 'ArrowUp' || e.key === 'ArrowDown') && stepped !== null) {
      onchange?.(stepped)
      stepped = null
    }
  }
</script>

<label class="field" title={tip}>
  <span class="marked"><span class="text">{label}</span>{#if edited}<EditMark {onreset} />{/if}</span>
  <input
    type="range"
    {min}
    {max}
    {step}
    {value}
    {disabled}
    style:--from={from}
    style:--fill={fill}
    oninput={(e) => {
      dragged = +e.currentTarget.value
      oninput?.(dragged)
    }}
    onchange={(e) => onchange?.(+e.currentTarget.value)}
    ondblclick={() => {
      // only to a value the panel names: 0 is no default for an opacity or a light's strength
      if (onreset) onreset()
      else if (reset !== undefined) set(reset)
    }}
  />
  <span class="num-wrap">
  <input
    class="num"
    class:limited={!!notice}
    type="text"
    inputmode="decimal"
    spellcheck="false"
    aria-label={label}
    {disabled}
    value={editing ? draft : shown}
    onfocus={async (e) => {
      editing = true
      draft = focused = written(value)
      const field = e.currentTarget
      // select once the value has swapped, so typing replaces the whole number
      await tick()
      field.select()
      selectOnMouseUp = true
    }}
    onmouseup={(e) => {
      // the mouse-up that ends the focusing click would put the caret down and drop the selection
      if (selectOnMouseUp) e.preventDefault()
      selectOnMouseUp = false
    }}
    oninput={(e) => (draft = e.currentTarget.value)}
    onblur={commit}
    {onkeydown}
    {onkeyup}
  />
  {#if notice}<span class="notice" role="status">{notice}</span>{/if}
  </span>
</label>

<style>
  /* reads like the old plain number until hovered or focused */
  .num {
    width: 100%;
    text-align: right;
    font-variant-numeric: tabular-nums;
    color: var(--muted);
    background: transparent;
    border: 1px solid transparent;
    padding: 2px 4px;
  }

  .num:hover:not(:disabled) {
    border-color: var(--line);
    cursor: text;
  }

  .num-wrap {
    position: relative;
  }

  .num:disabled {
    opacity: 0.45;
  }

  .num.limited {
    border-color: var(--error);
  }

  /* under the field, right-aligned with it, over whatever row follows */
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

  .num:focus {
    color: var(--text);
    background: var(--bg);
    border-color: var(--accent-2);
    outline: none;
  }
</style>
