<script lang="ts">
  import { app } from '../lib/state/app.svelte'
  import Icon from './ui/Icon.svelte'
</script>

<!-- the viewport's bottom right: its bottom left has the loading and renderer messages -->
<div class="notices" role="status" aria-live="polite">
  {#each app.notices as n (n.id)}
    <!-- svelte-ignore a11y_no_static_element_interactions -->
    <div class="notice {n.kind}" onmouseenter={() => app.hold(n.id)} onmouseleave={() => app.release(n.id)}>
      <span class="ic"><Icon name={n.kind === 'error' ? 'error' : n.kind === 'warn' ? 'warn' : 'info'} size={15} /></span>
      <span class="text">{n.text}</span>
      <button class="ghost icon" onclick={() => app.dismiss(n.id)} aria-label="Dismiss"><Icon name="close" size={13} /></button>
    </div>
  {/each}
</div>

<style>
  .notices {
    position: fixed;
    right: calc(var(--sidebar, 400px) + 14px);
    bottom: 14px;
    display: grid;
    justify-items: end;
    gap: 8px;
    max-width: min(520px, calc(100vw - var(--sidebar, 400px) - 28px));
    z-index: 50;
  }

  .notice {
    display: flex;
    align-items: flex-start;
    gap: 9px;
    padding: 8px 6px 8px 11px;
    background: color-mix(in srgb, var(--panel-2) 94%, transparent);
    border: 1px solid var(--line);
    border-radius: var(--radius-lg);
    box-shadow: var(--shadow-2);
    backdrop-filter: blur(10px);
    animation: rise-in 0.18s var(--ease);
  }

  .ic {
    display: inline-flex;
    margin-top: 2px;
    color: var(--accent);
  }

  .warn .ic {
    color: var(--warn);
  }

  .error {
    border-color: color-mix(in srgb, var(--error) 45%, transparent);
  }

  .error .ic {
    color: var(--error);
  }

  /* a path or a renderer message can be copied for a search or a bug report */
  .text {
    flex: 1;
    padding-top: 1px;
    line-height: 1.45;
    user-select: text;
    overflow-wrap: anywhere;
  }

  button {
    width: 22px;
    min-height: 22px;
    color: var(--muted);
  }
</style>
