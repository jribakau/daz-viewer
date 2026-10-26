<script module lang="ts">
  export type { IconName } from '../../lib/ui/icons'
</script>

<script lang="ts">
  import { ICONS, type IconName, type Shape } from '../../lib/ui/icons'

  interface Props {
    name: IconName
    size?: number
    /** Filled rather than outlined (a star that is on). */
    fill?: boolean
    stroke?: number
    /** Says what it is when nothing beside it does; otherwise hidden from screen readers. */
    label?: string
  }
  let { name, size = 16, fill = false, stroke = 1.8, label }: Props = $props()
  const shapes = $derived(ICONS[name] as Shape[])
</script>

<svg
  class="icon"
  width={size}
  height={size}
  viewBox="0 0 24 24"
  fill={fill ? 'currentColor' : 'none'}
  stroke="currentColor"
  stroke-width={stroke}
  stroke-linecap="round"
  stroke-linejoin="round"
  role={label ? 'img' : undefined}
  aria-label={label}
  aria-hidden={label ? undefined : 'true'}
>
  {#each shapes as s, i (i)}
    {#if s.c}<circle cx={s.c[0]} cy={s.c[1]} r={s.c[2]} />{:else}<path d={s.d} />{/if}
  {/each}
</svg>

<style>
  .icon {
    flex: none;
    display: block;
  }
</style>
