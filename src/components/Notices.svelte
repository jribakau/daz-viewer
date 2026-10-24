<script lang="ts">
  import { app } from '../lib/state/app.svelte'
</script>

<!-- the viewport's bottom right: its bottom left has the loading and renderer messages -->
<div class="notices" role="status" aria-live="polite">
  {#each app.notices as n (n.id)}
    <!-- svelte-ignore a11y_no_static_element_interactions -->
    <div class="notice {n.kind}" onmouseenter={() => app.hold(n.id)} onmouseleave={() => app.release(n.id)}>
      <span>{n.text}</span>
      <button class="ghost" onclick={() => app.dismiss(n.id)} aria-label="Dismiss">✕</button>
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
    gap: 6px;
    max-width: min(520px, calc(100vw - var(--sidebar, 400px) - 28px));
    z-index: 50;
  }

  .notice {
    display: flex;
    align-items: center;
    gap: 8px;
    padding: 7px 4px 7px 12px;
    background: var(--panel);
    border: 1px solid var(--line);
    border-left: 3px solid var(--accent);
    border-radius: var(--radius);
    box-shadow: 0 6px 20px rgb(0 0 0 / 0.35);
  }

  /* a path or a renderer message can be copied for a search or a bug report */
  .notice span {
    flex: 1;
    line-height: 1.4;
    user-select: text;
    overflow-wrap: anywhere;
  }

  .notice.warn {
    border-left-color: var(--warn);
  }

  .notice.error {
    border-left-color: var(--error);
  }

  button {
    padding: 2px 8px;
    color: var(--muted);
  }
</style>
