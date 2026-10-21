<script lang="ts">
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
    /** Value a double click returns to; defaults to 0 for 0..n ranges. */
    reset?: number
  }

  let { label, value, min = 0, max = 1, step = 0.01, digits = 2, title, unit = '', disabled = false, oninput, onchange, reset }: Props = $props()

  // The number beside the slider is a text field: click it, type a value, Enter or leaving the
  // field applies it (clamped to the slider's range), Escape gives up. Arrow keys step it.
  let editing = $state(false)
  let draft = $state('')
  const shown = $derived(`${value.toFixed(digits)}${unit}`)

  const clamp = (v: number) => Math.min(max, Math.max(min, v))

  function set(v: number) {
    oninput(v)
    onchange?.(v)
  }

  function commit() {
    if (!editing) return
    editing = false
    // accept a comma as the decimal separator, and ignore the unit if it was typed back
    const v = parseFloat(draft.replace(',', '.').replace(unit, ''))
    if (Number.isFinite(v) && v !== value) set(clamp(v))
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
      // Shift steps ten times further
      const by = step * (e.shiftKey ? 10 : 1) * (e.key === 'ArrowUp' ? 1 : -1)
      const v = clamp(+(value + by).toFixed(10))
      set(v)
      draft = v.toFixed(digits)
    }
  }
</script>

<label class="field" {title}>
  <span>{label}</span>
  <input
    type="range"
    {min}
    {max}
    {step}
    {value}
    {disabled}
    oninput={(e) => oninput(+e.currentTarget.value)}
    onchange={(e) => onchange?.(+e.currentTarget.value)}
    ondblclick={() => {
      // double click resets: to `reset` when given, else to 0 for 0..n ranges (morph workflow)
      const to = reset ?? (min === 0 ? 0 : undefined)
      if (to !== undefined) set(to)
    }}
  />
  <input
    class="num"
    type="text"
    inputmode="decimal"
    spellcheck="false"
    aria-label={label}
    {disabled}
    value={editing ? draft : shown}
    onfocus={(e) => {
      editing = true
      draft = value.toFixed(digits)
      const field = e.currentTarget
      // select after the value swap so the whole number is replaced by typing
      requestAnimationFrame(() => field.select())
    }}
    oninput={(e) => (draft = e.currentTarget.value)}
    onblur={commit}
    {onkeydown}
  />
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

  .num:focus {
    color: var(--text);
    background: var(--bg);
    border-color: var(--accent-2);
    outline: none;
  }
</style>
