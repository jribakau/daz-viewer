<script lang="ts">
  import type { AssetPackage } from '../../lib/ipc'

  let {
    packages,
    missing,
    loading,
    scope,
    image,
    onopen,
  }: {
    packages: AssetPackage[]
    missing: Record<string, string[]>
    loading: boolean
    scope: string
    image: (rel: string | null) => string | null
    onopen: (pkg: AssetPackage) => void
  } = $props()

  const plural = (n: number, word: string) => `${n.toLocaleString()} ${word}${n === 1 ? '' : 's'}`
</script>

{#if !packages.length}
  <div class="empty">
    {#if loading}
      Loading…
    {:else}
      <b>No packages installed yet.</b><br />
      Press <b>Install archives…</b> or drop .zip, .rar or .7z product archives onto the window.
    {/if}
  </div>
{:else}
  <div class="packages-list">
    {#each packages as p (p.id)}
      <button class="pkg" class:on={scope === `pkg:${p.id}`} onclick={() => onopen(p)} title={p.source}>
        {#if p.image}
          <img class="pimg" src={image(p.image)} alt="" loading="lazy" />
        {:else}
          <div class="pimg">{p.name.slice(0, 2)}</div>
        {/if}
        <div class="ptext">
          <span class="pname">{p.name}</span>
          <span class="muted small">
            {plural(p.items.length, 'item')} · {plural(p.fileCount, 'file')}
            {#if missing[p.id]?.length}<span class="warn-dot" title="Needs content that isn't installed">●</span>{/if}
          </span>
        </div>
      </button>
    {/each}
  </div>
{/if}

<style>
  .packages-list {
    display: grid;
    gap: 4px;
  }

  .pkg {
    display: grid;
    grid-template-columns: 44px 1fr;
    gap: 8px;
    align-items: center;
    padding: 5px;
    text-align: left;
    white-space: normal;
    background: transparent;
    border-color: transparent;
  }

  .pkg.on {
    background: var(--panel-2);
    border-color: var(--accent-2);
  }

  .pimg {
    width: 44px;
    height: 44px;
    object-fit: cover;
    border-radius: 4px;
    background: var(--bg);
    display: grid;
    place-content: center;
    color: var(--muted);
    font-size: 11px;
  }

  .ptext {
    display: grid;
    min-width: 0;
  }

  .pname {
    font-size: 12px;
    line-height: 1.25;
    overflow: hidden;
    display: -webkit-box;
    -webkit-line-clamp: 2;
    line-clamp: 2;
    -webkit-box-orient: vertical;
  }

  .small {
    font-size: 11px;
  }

  .warn-dot {
    color: var(--warn);
    margin-left: 4px;
  }

  .empty {
    padding: 40px 20px;
    text-align: center;
    line-height: 1.6;
  }
</style>
