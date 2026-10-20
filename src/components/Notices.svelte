<script lang="ts">
  import { app } from '../lib/state/app.svelte'
</script>

<!-- the native RTX window covers the viewport, so notices move over the sidebar meanwhile -->
<div class="notices">
  {#each app.notices as n (n.id)}
    <div class="notice {n.kind}">
      <span>{n.text}</span>
      <button class="ghost" onclick={() => app.dismiss(n.id)} aria-label="Dismiss">✕</button>
    </div>
  {/each}
</div>

<style>
  .notices {
    position: fixed;
    left: 14px;
    bottom: 14px;
    display: grid;
    gap: 6px;
    max-width: 520px;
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

  .notice span {
    flex: 1;
    line-height: 1.4;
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
