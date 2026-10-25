<script lang="ts">
  import type { AssetPackage } from '../../lib/ipc'

  let {
    packages,
    missing,
    loading,
    scope,
    image,
    busy,
    onopen,
    oncompact,
    onuninstall,
  }: {
    packages: AssetPackage[]
    missing: Record<string, string[]>
    loading: boolean
    scope: string
    image: (rel: string | null) => string | null
    /** An install or a compaction is running. */
    busy: boolean
    onopen: (pkg: AssetPackage) => void
    oncompact: () => void
    onuninstall: (pkg: AssetPackage) => void
  } = $props()

  const plural = (n: number, word: string) => `${n.toLocaleString()} ${word}${n === 1 ? '' : 's'}`
  const size = (b: number) => (b >= 1e9 ? `${(b / 1e9).toFixed(1)} GB` : `${Math.max(1, Math.round(b / 1e6))} MB`)
  const total = $derived(packages.reduce((n, p) => n + p.bytes, 0))
  const unsized = $derived(packages.filter((p) => !p.bytes).length)
</script>

{#if !packages.length}
  <div class="empty">
    {#if loading}
      Loading…
    {:else}
      <b>No packages installed yet.</b><br />
      Press <b>Install archives…</b> or drop product archives (or a folder of them) onto the window.
    {/if}
  </div>
{:else}
  <div class="row head">
    <span class="muted small">
      {plural(packages.length, 'package')}{#if total} · {size(total)} on disk{/if}{#if unsized} · {unsized} not yet measured{/if}
    </span>
    <div class="grow"></div>
    <button onclick={oncompact} disabled={busy} title="Gzip plain geometry in place and make duplicate files one. Nothing that reads the library can tell the difference; DAZ Studio opens the files as before.">Compact library</button>
  </div>
  <div class="packages-list">
    {#each packages as p (p.id)}
      <div class="prow" class:on={scope === `pkg:${p.id}`}>
        <button class="pkg" onclick={() => onopen(p)} title={p.source}>
          {#if p.image}
            <img class="pimg" src={image(p.image)} alt="" loading="lazy" decoding="async" />
          {:else}
            <div class="pimg">{p.name.slice(0, 2)}</div>
          {/if}
          <div class="ptext">
            <span class="pname">{p.name}</span>
            <span class="muted small">
              {plural(p.items.length, 'item')} · {plural(p.fileCount, 'file')}{#if p.bytes} · {size(p.bytes)}{/if}
              {#if missing[p.id]?.length}<span class="warn-dot" title="Needs content that isn't installed">●</span>{/if}
            </span>
          </div>
        </button>
        <button class="ghost small off" disabled={busy} onclick={() => onuninstall(p)} title="Remove {p.name} and its files from the library">Uninstall</button>
      </div>
    {/each}
  </div>
{/if}

<style>
  .head {
    margin-bottom: 8px;
  }

  .grow {
    flex: 1;
  }

  .small {
    font-size: 11px;
  }

  .packages-list {
    display: grid;
    gap: 4px;
  }

  .prow {
    display: grid;
    grid-template-columns: 1fr auto;
    align-items: center;
    gap: 4px;
    border: 1px solid transparent;
    border-radius: 6px;
  }

  .prow.on {
    background: var(--panel-2);
    border-color: var(--accent-2);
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

  .off {
    margin-right: 6px;
    visibility: hidden;
  }

  .prow:hover .off,
  .prow:focus-within .off {
    visibility: visible;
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
