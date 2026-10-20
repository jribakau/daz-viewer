<script lang="ts">
  interface Props {
    label: string
    value: number
    min?: number
    max?: number
    step?: number
    digits?: number
    title?: string
    oninput: (v: number) => void
    onchange?: (v: number) => void
    /** Value a double click returns to; defaults to 0 for 0..n ranges. */
    reset?: number
  }

  let { label, value, min = 0, max = 1, step = 0.01, digits = 2, title, oninput, onchange, reset }: Props = $props()
</script>

<label class="field" {title}>
  <span>{label}</span>
  <input
    type="range"
    {min}
    {max}
    {step}
    {value}
    oninput={(e) => oninput(+e.currentTarget.value)}
    onchange={(e) => onchange?.(+e.currentTarget.value)}
    ondblclick={() => {
      // double click resets: to `reset` when given, else to 0 for 0..n ranges (morph workflow)
      const to = reset ?? (min === 0 ? 0 : undefined)
      if (to !== undefined) {
        oninput(to)
        onchange?.(to)
      }
    }}
  />
  <output>{value.toFixed(digits)}</output>
</label>
