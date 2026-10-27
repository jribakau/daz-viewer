<script lang="ts">
  import { tick } from 'svelte'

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
    oninput: (v: number) => void
    onchange?: (v: number) => void
    /** Value a double click on the slider returns to; without it a double click does nothing. */
    reset?: number
  }

  let { label, value, min = 0, max = 1, step = 0.01, digits = 2, title, unit = '', disabled = false, oninput, onchange, reset }: Props = $props()

  // the reset gesture is said where the slider is, not left to be found
  const tip = $derived(reset === undefined ? title : `${title ? `${title}. ` : ''}Double-click the slider to reset to ${reset.toFixed(digits)}${unit}`)

  // The number beside the slider is a text field: click it, type a value, Enter or leaving the
  // field applies it (clamped to the slider's range), Escape gives up. Arrow keys step it.
  let editing = $state(false)
  let selectOnMouseUp = false
  let draft = $state('')
  const shown = $derived(`${value.toFixed(digits)}${unit}`)

  const clamp = (v: number) => Math.min(max, Math.max(min, v))
  // the filled part of the track (app.css): from the start, or from 0 on a range through it (a morph
  // dial, a rotation), to the value dragged to until the caller's comes back (a value the renderer
  // takes arrives a frame or more later)
  let dragged = $derived(value)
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
    oninput(v)
    onchange?.(v)
  }

  function commit() {
    if (!editing) return
    editing = false
    // accept a comma as the decimal separator, and ignore the unit if it was typed back
    // strict: "4.00abc" is not a number, where parseFloat would read 4
    const text = draft.trim().replace(',', '.')
    const bare = unit.trim() && text.endsWith(unit.trim()) ? text.slice(0, -unit.trim().length).trim() : text
    const v = bare === '' ? NaN : Number(bare)
    if (!Number.isFinite(v)) {
      if (draft.trim() && draft.trim() !== shown) flash('Enter a number')
      return
    }
    const limited = clamp(v)
    if (limited !== v) flash(`Limited to ${min.toFixed(digits)}–${max.toFixed(digits)}${unit}`)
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
      const shown = editing ? Number(draft.trim().replace(',', '.')) : NaN
      const v = clamp(+((Number.isFinite(shown) ? shown : value) + by).toFixed(10))
      // a held key repeats: each step is an input, and the change (a bake, for some) comes on release
      oninput(v)
      stepped = v
      draft = v.toFixed(digits)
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
  <span>{label}</span>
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
      oninput(dragged)
    }}
    onchange={(e) => onchange?.(+e.currentTarget.value)}
    ondblclick={() => {
      // only to a value the panel names: 0 is no default for an opacity or a light's strength
      if (reset !== undefined) set(reset)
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
      draft = value.toFixed(digits)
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
