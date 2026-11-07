<script lang="ts" module>
  import type { IconName } from '../../lib/ui/icons'

  export interface ContextItem {
    label: string
    run: () => unknown
    icon?: IconName
    /** The shortcut, as the command registry writes it ("Ctrl+G"). */
    keys?: string
    disabled?: boolean
    title?: string
    /** a choice that is the current one (Treat as › Set) */
    checked?: boolean
  }
  /** A line between groups of items, or a group's heading. */
  export type ContextEntry = ContextItem | 'sep' | { heading: string }
</script>

<script lang="ts">
  // A list of actions at the pointer: the Scene tab's right-click on a prop. It stays inside the
  // window, the arrow keys move through it, Escape and a press outside close it (and go no further:
  // the app's Escape would deselect).
  import Icon from './Icon.svelte'

  interface Props {
    entries: readonly ContextEntry[]
    /** where the pointer was, in the window's pixels */
    at: { x: number; y: number }
    label: string
    onclose: () => void
  }
  let { entries, at, label, onclose }: Props = $props()

  let menu = $state<HTMLElement>()
  let size = $state({ w: 0, h: 0 })
  // inside the window: left of the pointer when there's no room right of it, above when none below
  const place = $derived.by(() => {
    const vw = window.innerWidth, vh = window.innerHeight, m = 6
    const left = at.x + size.w + m > vw ? Math.max(m, at.x - size.w) : at.x
    const top = at.y + size.h + m > vh ? Math.max(m, at.y - size.h) : at.y
    return { left, top, maxHeight: vh - 2 * m }
  })
  const items = () => [...(menu?.querySelectorAll<HTMLButtonElement>('[role^="menuitem"]:not(:disabled)') ?? [])]

  $effect(() => {
    if (!menu) return
    size = { w: menu.offsetWidth, h: menu.offsetHeight }
    queueMicrotask(() => items()[0]?.focus())
  })

  function key(e: KeyboardEvent) {
    if (e.key === 'Escape') {
      e.preventDefault()
      e.stopImmediatePropagation()
      onclose()
    } else if (e.key === 'ArrowDown' || e.key === 'ArrowUp') {
      e.preventDefault()
      e.stopImmediatePropagation()
      const list = items()
      const i = list.indexOf(document.activeElement as HTMLButtonElement)
      list[e.key === 'ArrowDown' ? (i + 1) % list.length : (i <= 0 ? list.length : i) - 1]?.focus()
    } else if (e.key === 'Tab') onclose()
  }

  function outside(e: PointerEvent) {
    if (menu && !menu.contains(e.target as Node)) onclose()
  }

  function run(item: ContextItem) {
    onclose()
    void item.run()
  }
</script>

<svelte:window onkeydowncapture={key} onpointerdowncapture={outside} onblur={onclose} />

<div
  class="menu popover"
  bind:this={menu}
  role="menu"
  aria-label={label}
  tabindex="-1"
  style:left="{place.left}px"
  style:top="{place.top}px"
  style:max-height="{place.maxHeight}px"
  oncontextmenu={(e) => e.preventDefault()}
>
  {#each entries as entry, i (i)}
    {#if entry === 'sep'}
      <hr />
    {:else if 'heading' in entry}
      <div class="heading">{entry.heading}</div>
    {:else}
      <button
        role={entry.checked === undefined ? 'menuitem' : 'menuitemradio'}
        aria-checked={entry.checked}
        disabled={entry.disabled}
        title={entry.title}
        onclick={() => run(entry)}
      >
        <span class="ic">{#if entry.checked}<Icon name="check" size={14} />{:else if entry.icon}<Icon name={entry.icon} size={15} />{/if}</span>
        <span class="label">{entry.label}</span>
        {#if entry.keys}<kbd>{entry.keys}</kbd>{/if}
      </button>
    {/if}
  {/each}
</div>

<style>
  .menu {
    position: fixed;
    z-index: 80;
    display: grid;
    align-content: start;
    min-width: 216px;
    padding: 4px;
    overflow-y: auto;
    animation: rise-in 0.12s var(--ease);
  }

  [role^='menuitem'] {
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

  [role^='menuitem']:hover:not(:disabled),
  [role^='menuitem']:focus-visible {
    background: var(--raised);
    border-color: transparent;
    outline: none;
  }

  .ic {
    display: inline-flex;
    color: inherit;
    opacity: 0.85;
  }

  .label {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .heading {
    padding: 6px 8px 2px;
    font-size: 11px;
    color: var(--muted);
  }

  hr {
    border: none;
    border-top: 1px solid var(--line);
    margin: 4px 6px;
  }
</style>
