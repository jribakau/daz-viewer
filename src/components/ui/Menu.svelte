<script lang="ts" module>
  import type { IconName } from '../../lib/ui/icons'

  export interface MenuItem {
    label: string
    run: () => unknown
    icon?: IconName
    /** The shortcut, as the command registry writes it ("Ctrl+O"). */
    keys?: string
    disabled?: boolean
    title?: string
  }
  /** A line between groups of items. */
  export const SEP = 'sep' as const
  export type MenuEntry = MenuItem | typeof SEP
</script>

<script lang="ts">
  // A button that drops a list of actions below it: the toolbar's File menu, the Scene tab's Add.
  // The arrow keys move through it, Escape closes it (and goes no further: the app's Escape would
  // deselect), and a press outside closes it.
  import type { Snippet } from 'svelte'
  import Icon from './Icon.svelte'

  interface Props {
    items: readonly MenuEntry[]
    /** What the button shows. */
    trigger: Snippet
    label: string
    /** The button's classes ("primary", "ghost"). */
    variant?: string
    align?: 'left' | 'right'
    disabled?: boolean
    title?: string
  }
  let { items, trigger, label, variant = '', align = 'left', disabled = false, title }: Props = $props()

  let open = $state(false)
  let host = $state<HTMLElement>()
  let button = $state<HTMLButtonElement>()

  const entries = () => [...(host?.querySelectorAll<HTMLButtonElement>('[role="menuitem"]:not(:disabled)') ?? [])]

  function toggle(focusFirst = false) {
    open = !open
    if (open && focusFirst) queueMicrotask(() => entries()[0]?.focus())
  }

  function close(refocus = true) {
    open = false
    if (refocus) button?.focus()
  }

  function key(e: KeyboardEvent) {
    if (!open || !host) return
    if (e.key === 'Escape') {
      e.preventDefault()
      e.stopImmediatePropagation()
      close()
    } else if (e.key === 'ArrowDown' || e.key === 'ArrowUp') {
      e.preventDefault()
      e.stopImmediatePropagation()
      const list = entries()
      const at = list.indexOf(document.activeElement as HTMLButtonElement)
      const next = e.key === 'ArrowDown' ? (at + 1) % list.length : (at <= 0 ? list.length : at) - 1
      list[next]?.focus()
    } else if (e.key === 'Tab') close(false)
  }

  function outside(e: PointerEvent) {
    if (open && host && !host.contains(e.target as Node)) close(false)
  }

  function run(item: MenuItem) {
    close()
    void item.run()
  }
</script>

<svelte:window onkeydowncapture={key} onpointerdowncapture={outside} />

<div class="menu-host" bind:this={host}>
  <button
    bind:this={button}
    class={variant}
    class:active={open}
    {disabled}
    {title}
    aria-label={label}
    aria-haspopup="menu"
    aria-expanded={open}
    onclick={() => toggle()}
    onkeydown={(e) => {
      if ((e.key === 'ArrowDown' || e.key === 'Enter' || e.key === ' ') && !open) {
        e.preventDefault()
        toggle(true)
      }
    }}>{@render trigger()}</button
  >
  {#if open}
    <div class="menu popover" class:right={align === 'right'} role="menu" aria-label={label}>
      {#each items as item, i (i)}
        {#if item === SEP}
          <hr />
        {:else}
          <button role="menuitem" disabled={item.disabled} title={item.title} onclick={() => run(item)}>
            <span class="ic">{#if item.icon}<Icon name={item.icon} size={15} />{/if}</span>
            <span class="label">{item.label}</span>
            {#if item.keys}<kbd>{item.keys}</kbd>{/if}
          </button>
        {/if}
      {/each}
    </div>
  {/if}
</div>

<style>
  .menu-host {
    position: relative;
  }

  button.active {
    background: var(--panel-3);
  }

  .menu {
    position: absolute;
    left: 0;
    top: calc(100% + 4px);
    z-index: 60;
    display: grid;
    min-width: 232px;
    padding: 4px;
    animation: rise-in 0.12s var(--ease);
  }

  .menu.right {
    left: auto;
    right: 0;
  }

  [role='menuitem'] {
    display: grid;
    grid-template-columns: 18px 1fr auto;
    align-items: center;
    gap: 8px;
    padding: 4px 8px;
    min-height: 28px;
    background: transparent;
    border-color: transparent;
    border-radius: var(--radius);
    text-align: left;
  }

  [role='menuitem']:hover:not(:disabled),
  [role='menuitem']:focus-visible {
    background: var(--accent-2);
    border-color: transparent;
    color: white;
    outline: none;
  }

  [role='menuitem']:hover:not(:disabled) kbd,
  [role='menuitem']:focus-visible kbd {
    color: rgb(255 255 255 / 0.85);
    background: transparent;
    border-color: rgb(255 255 255 / 0.3);
  }

  .ic {
    display: inline-flex;
    color: inherit;
    opacity: 0.85;
  }

  .label {
    overflow: hidden;
    text-overflow: ellipsis;
  }

  hr {
    border: none;
    border-top: 1px solid var(--line-2);
    margin: 4px 6px;
  }
</style>
