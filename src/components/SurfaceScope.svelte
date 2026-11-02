<script lang="ts">
  // Where an edit goes, for the Material and Wardrobe tabs: the surface picked or all of a group.
  interface Props {
    scope: 'surface' | 'group'
    /** How many the group has. */
    count: number
    /** "surfaces", "skin surfaces". */
    label: string
    /** Who they are, on the button's tooltip. */
    names: string
  }
  let { scope = $bindable(), count, label, names }: Props = $props()
</script>

<div class="seg scope" role="radiogroup" aria-label="Apply edits to">
  <button role="radio" aria-checked={scope === 'surface'} class:on={scope === 'surface'} onclick={() => (scope = 'surface')}>This surface</button>
  <button role="radio" aria-checked={scope === 'group'} class:on={scope === 'group'} onclick={() => (scope = 'group')} title={names}>All {count} {label}</button>
</div>

<style>
  .scope {
    margin-top: 8px;
  }
</style>
