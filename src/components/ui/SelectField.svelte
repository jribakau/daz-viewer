<script lang="ts">
  // A choice from a list, on a row with its label: the select takes the control and number columns
  // of a `.field`, so it lines up with the sliders around it. Values are strings, as a select's are;
  // a caller with numbers converts them.
  interface Option {
    value: string | number
    label: string
  }
  interface Props {
    label: string
    value: string | number | null | undefined
    options: readonly Option[]
    onchange: (value: string) => void
    title?: string
    disabled?: boolean
  }
  let { label, value, options, onchange, title, disabled = false }: Props = $props()
</script>

<label class="field" {title}>
  <span>{label}</span>
  <select value={value === null || value === undefined ? '' : String(value)} {disabled} onchange={(e) => onchange(e.currentTarget.value)}>
    {#each options as o (o.value)}<option value={String(o.value)}>{o.label}</option>{/each}
  </select>
</label>

<style>
  select {
    grid-column: 2 / 4;
    width: 100%;
  }
</style>
