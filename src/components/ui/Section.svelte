<script lang="ts">
  // A panel's group of controls under a heading. With an `id` the heading folds it, and the app
  // remembers the fold (settings.folded); with a `toggle` the heading carries an on/off switch and
  // the controls show only while it is on (the sun, depth of field). `actions` sit at the
  // heading's right: a Reset, an Add.
  import type { Snippet } from 'svelte'
  import { app } from '../../lib/state/app.svelte'
  import { isOpen, setOpen } from '../../lib/ui/folds'
  import Icon from './Icon.svelte'

  interface Props {
    title: string
    /** Folds, remembered under this id ("light.sun"). Without one the section is always open. */
    id?: string
    /** Drawn shut until opened: a long list that is rarely wanted. */
    closed?: boolean
    /** Beside the title: how many there are. */
    count?: number | string
    /** Says more about the section, on its heading. */
    tip?: string
    toggle?: { checked: boolean; onchange: (on: boolean) => void; label?: string; disabled?: boolean; title?: string }
    actions?: Snippet
    children?: Snippet
  }
  let { title, id, closed = false, count, tip, toggle, actions, children }: Props = $props()

  const open = $derived(!id || isOpen(app.settings.folded, id, !closed))
  const shown = $derived(open && (!toggle || toggle.checked))

  function fold() {
    if (id) app.updateSettings({ folded: setOpen(app.settings.folded, id, !open, !closed) })
  }
</script>

<section class="section" class:shut={!shown}>
  <header>
    <h3 title={id ? undefined : tip}>
      {#if id}
        <button class="fold" onclick={fold} aria-expanded={open} title={tip}>
          <span class="chev" class:open><Icon name="chevron-right" size={12} stroke={2.4} /></span>
          <span class="label">{title}</span>
          {#if count !== undefined && count !== ''}<span class="tally">{count}</span>{/if}
        </button>
      {:else}
        <span class="label">{title}</span>
        {#if count !== undefined && count !== ''}<span class="tally">{count}</span>{/if}
      {/if}
    </h3>
    <div class="end">
      {@render actions?.()}
      {#if toggle}
        <input
          type="checkbox"
          class="switch"
          checked={toggle.checked}
          disabled={toggle.disabled}
          title={toggle.title}
          aria-label={toggle.label ?? title}
          onchange={(e) => toggle.onchange(e.currentTarget.checked)}
        />
      {/if}
    </div>
  </header>
  {#if shown && children}
    <div class="body">{@render children()}</div>
  {/if}
</section>

<style>
  header {
    display: flex;
    align-items: center;
    gap: 8px;
    min-height: 22px;
  }

  .section.shut {
    padding-bottom: 10px;
  }

  h3 {
    flex: 1;
    min-width: 0;
    margin: 0 !important;
  }

  .label {
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .tally {
    flex: none;
  }

  .fold {
    flex: 1;
    min-width: 0;
    display: flex;
    align-items: center;
    gap: 5px;
    min-height: 22px;
    margin-left: -4px;
    padding: 0 4px;
    background: none;
    border: none;
    border-radius: var(--radius-sm);
    font: inherit;
    letter-spacing: inherit;
    text-transform: inherit;
    text-align: left;
  }

  .fold:hover:not(:disabled) {
    background: none;
    color: var(--text);
  }

  .chev {
    display: inline-flex;
    color: var(--faint);
    transition: transform 0.15s var(--ease);
  }

  .chev.open {
    transform: rotate(90deg);
  }

  .end {
    display: flex;
    align-items: center;
    gap: 4px;
  }

  /* a heading's buttons are small: they act on the section, they are not its content */
  .end :global(button) {
    min-height: 24px;
    padding: 1px 8px;
    gap: 4px;
    font-size: 12px;
  }

  .end :global(button.icon) {
    width: 24px;
    padding: 0;
  }

  .body {
    margin-top: 8px;
  }
</style>
