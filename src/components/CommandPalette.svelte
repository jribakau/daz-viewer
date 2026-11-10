<script lang="ts">
  // The command palette (Ctrl+K, ? or F1): every command by name with its shortcut, found by typing
  // a few letters of it. With nothing typed it is the list of keyboard shortcuts, by group. The arrow
  // keys move, Enter runs, Escape closes. A command that can't run now is listed, dimmed.
  import { tick } from 'svelte'
  import { app } from '../lib/state/app.svelte'
  import { COMMANDS, canRun, runCommand, type Command } from '../lib/commands.svelte'
  import { searchCommands } from '../lib/ui/commandSearch'
  import { formatBinding } from '../lib/ui/keys'
  import { trapFocus } from '../lib/trapFocus'
  import Icon from './ui/Icon.svelte'

  let query = $state('')
  let at = $state(0)
  let list = $state<HTMLElement>()

  const found = $derived(searchCommands(COMMANDS, query))
  // with nothing typed, the groups as headings; a search is one list, best first
  const grouped = $derived(!query.trim())

  $effect(() => {
    void query
    at = 0
  })

  function close() {
    app.paletteOpen = false
  }

  function run(c: Command) {
    if (!canRun(c)) return
    close()
    // after the palette is gone, so a command that opens a dialog gets the focus
    void tick().then(() => runCommand(c))
  }

  function move(by: number) {
    if (!found.length) return
    at = (at + by + found.length) % found.length
    void tick().then(() => list?.querySelector(`[data-i="${at}"]`)?.scrollIntoView({ block: 'nearest' }))
  }

  function key(e: KeyboardEvent) {
    if (e.key === 'ArrowDown') {
      e.preventDefault()
      move(1)
    } else if (e.key === 'ArrowUp') {
      e.preventDefault()
      move(-1)
    } else if (e.key === 'Enter') {
      e.preventDefault()
      const c = found[at]
      if (c) run(c)
    } else if (e.key === 'Escape') {
      e.preventDefault()
      e.stopPropagation()
      close()
    }
  }
</script>

<div class="backdrop top" role="presentation" onclick={(e) => e.target === e.currentTarget && close()}>
  <div class="palette popover" role="dialog" aria-modal="true" aria-label="Commands" tabindex="-1" use:trapFocus={{ initial: 'input' }}>
    <div class="search">
      <Icon name="search" size={16} />
      <!-- svelte-ignore a11y_autofocus -->
      <input
        type="text"
        placeholder="Type a command or search shortcuts…"
        bind:value={query}
        onkeydown={key}
        role="combobox"
        aria-expanded="true"
        aria-controls="palette-list"
        aria-activedescendant={found[at] ? `cmd-${found[at].id}` : undefined}
        autofocus
        spellcheck="false"
      />
      <kbd>Esc</kbd>
    </div>
    <div class="list" id="palette-list" role="listbox" bind:this={list}>
      {#each found as c, i (c.id)}
        {#if grouped && (i === 0 || found[i - 1].group !== c.group)}
          <div class="group" role="presentation">{c.group}</div>
        {/if}
        <button
          id="cmd-{c.id}"
          role="option"
          aria-selected={i === at}
          aria-disabled={!canRun(c)}
          class:on={i === at}
          class:off={!canRun(c)}
          data-i={i}
          tabindex="-1"
          onmousemove={() => (at = i)}
          onclick={() => run(c)}
        >
          <span class="ic">{#if c.icon}<Icon name={c.icon} size={15} />{/if}</span>
          <span class="label">{c.label}</span>
          {#if !grouped}<span class="where">{c.group}</span>{/if}
          <span class="keys">{#each c.keys ?? [] as k (k)}<kbd>{formatBinding(k)}</kbd>{/each}</span>
        </button>
      {:else}
        <div class="none">No command matches “{query.trim()}”</div>
      {/each}
    </div>
    <div class="foot muted">
      <span><kbd>↑</kbd><kbd>↓</kbd> move · <kbd>Enter</kbd> run</span>
      <span>In the view: click to select (Ctrl+click adds or takes out, Ctrl held outlines), Alt+drag to orbit the selection or what is under the pointer, middle-drag to pan, Alt+right-drag or the wheel to dolly (Shift+wheel: toward the pointer), right-drag to look around and with W A S D Q E to fly (Shift faster, wheel sets the speed), double-click a surface to orbit it, F to frame</span>
    </div>
  </div>
</div>

<style>
  .backdrop.top {
    place-items: start center;
    padding-top: 12vh;
    z-index: 70;
  }

  .palette {
    width: min(620px, 92vw);
    max-height: 70vh;
    display: grid;
    grid-template-rows: auto 1fr auto;
    overflow: hidden;
    animation: rise-in 0.14s var(--ease);
  }

  .palette:focus {
    outline: none;
  }

  .search {
    display: flex;
    align-items: center;
    gap: 10px;
    padding: 0 14px;
    border-bottom: 1px solid var(--line);
    color: var(--muted);
  }

  .search input {
    flex: 1;
    min-height: 46px;
    padding: 0;
    background: none;
    border: none;
    font-size: 14px;
    color: var(--text);
  }

  .search input:focus {
    outline: none;
  }

  .list {
    overflow-y: auto;
    padding: 6px;
  }

  .group {
    padding: 10px 10px 4px;
    font-size: 12px;
    font-weight: 600;
    color: var(--muted);
  }

  [role='option'] {
    display: grid;
    grid-template-columns: 20px 1fr auto auto;
    align-items: center;
    gap: 10px;
    width: 100%;
    min-height: 32px;
    padding: 4px 10px;
    background: transparent;
    border: none;
    border-radius: var(--radius);
    text-align: left;
  }

  [role='option']:hover:not(:disabled) {
    background: transparent;
  }

  [role='option'].on {
    background: var(--raised);
  }

  [role='option'].off {
    opacity: 0.45;
    cursor: default;
  }

  .ic {
    display: inline-flex;
    color: var(--muted);
  }

  .on .ic {
    color: var(--accent);
  }

  .label {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .where {
    font-size: 11px;
    color: var(--muted);
  }

  .keys {
    display: flex;
    gap: 4px;
  }

  .none {
    padding: 22px;
    text-align: center;
    color: var(--muted);
  }

  .foot {
    display: flex;
    justify-content: space-between;
    gap: 12px;
    padding: 8px 14px;
    border-top: 1px solid var(--line);
    font-size: 11px;
  }

  .foot > span:first-child {
    flex: none;
    white-space: nowrap;
  }

  .foot kbd {
    margin-right: 2px;
  }
</style>
