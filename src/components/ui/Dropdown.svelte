<script lang="ts">
  // A button that opens a small panel of controls below it: the viewport's Display. It closes as a
  // Menu does, on Escape (which goes no further: the app's Escape would deselect) or a press outside,
  // but what it holds are settings that stay open while they change, not actions that close it.
  import type { Snippet } from 'svelte'

  interface Props {
    /** What the button shows. */
    trigger: Snippet
    children: Snippet
    label: string
    /** The button's classes ("ghost"). */
    variant?: string
    align?: 'left' | 'right'
    title?: string
  }
  let { trigger, children, label, variant = '', align = 'left', title }: Props = $props()

  let open = $state(false)
  let host = $state<HTMLElement>()
  let button = $state<HTMLButtonElement>()

  function close(refocus = true) {
    open = false
    if (refocus) button?.focus()
  }

  function key(e: KeyboardEvent) {
    if (!open || e.key !== 'Escape') return
    e.preventDefault()
    e.stopImmediatePropagation()
    close()
  }

  function outside(e: PointerEvent) {
    if (open && host && !host.contains(e.target as Node)) close(false)
  }
</script>

<svelte:window onkeydowncapture={key} onpointerdowncapture={outside} />

<div class="dropdown-host" bind:this={host}>
  <button bind:this={button} class={variant} class:active={open} {title} aria-label={label} aria-haspopup="dialog" aria-expanded={open} onclick={() => (open = !open)}>{@render trigger()}</button>
  {#if open}
    <div class="dropdown popover" class:right={align === 'right'} role="dialog" aria-label={label}>
      {@render children()}
    </div>
  {/if}
</div>

<style>
  .dropdown-host {
    position: relative;
  }

  .dropdown {
    position: absolute;
    left: 0;
    top: calc(100% + 4px);
    z-index: 60;
    min-width: 240px;
    padding: 8px 12px;
    animation: rise-in 0.12s var(--ease);
  }

  .dropdown.right {
    left: auto;
    right: 0;
  }
</style>
