<script lang="ts">
  // The eye presets to choose from, as pictures: the character's own first, then the presets made
  // for this figure by product, then (muted, folded) the ones that name no figure. A worn piece's
  // colours use it too, with their own wording for the first tile. The tile on now is
  // pressed; the one going on shows a spinner and the others wait. The arrow keys move between tiles.
  import type { EyeGroup } from '../lib/eyes'
  import { countTiles, relKey } from '../lib/eyes'

  interface Props {
    fitting: EyeGroup[]
    unmarked: EyeGroup[]
    /** `relKey` of the eyes on now; null is the character's own. */
    current: string | null
    /** `relKey`s also on, over that one: a shader's options. */
    also?: string[]
    /** `relKey` of the eyes going on, 'own' for the character's own, or null. */
    busy: string | null
    ownThumb: string | null
    disabled?: boolean
    /** The first tile, which picks null: "Character's own" for eyes. */
    ownLabel?: string
    ownHint?: string
    onpick: (rel: string | null) => void
  }

  let { fitting, unmarked, current, also = [], busy, ownThumb, disabled = false, ownLabel = "Character's own", ownHint = 'The eyes the character came with', onpick }: Props = $props()

  let box = $state<HTMLElement>()
  const unmarkedCount = $derived(countTiles(unmarked))

  /** The tile in the next row (or column) that is nearest the one with the focus. */
  function onkeydown(e: KeyboardEvent) {
    if (!box || !['ArrowLeft', 'ArrowRight', 'ArrowUp', 'ArrowDown', 'Home', 'End'].includes(e.key)) return
    const tiles = [...box.querySelectorAll<HTMLButtonElement>('button.tile')].filter((t) => t.getClientRects().length > 0)
    const at = tiles.indexOf(document.activeElement as HTMLButtonElement)
    if (at < 0) return
    e.preventDefault()
    e.stopPropagation()
    let next = at
    if (e.key === 'ArrowLeft') next = Math.max(0, at - 1)
    else if (e.key === 'ArrowRight') next = Math.min(tiles.length - 1, at + 1)
    else if (e.key === 'Home') next = 0
    else if (e.key === 'End') next = tiles.length - 1
    else {
      const from = tiles[at].getBoundingClientRect()
      const down = e.key === 'ArrowDown'
      let best = -1
      let bestScore = Infinity
      tiles.forEach((t, i) => {
        const r = t.getBoundingClientRect()
        const dy = down ? r.top - from.top : from.top - r.top
        if (dy < 4) return
        const score = dy * 10 + Math.abs(r.left - from.left)
        if (score < bestScore) {
          bestScore = score
          best = i
        }
      })
      if (best >= 0) next = best
    }
    tiles[next]?.focus()
    tiles[next]?.scrollIntoView({ block: 'nearest' })
  }
</script>

{#snippet tile(rel: string | null, name: string, thumb: string | null, hint: string)}
  {@const key = rel === null ? null : relKey(rel)}
  {@const on = current === key || (key !== null && also.includes(key))}
  {@const going = busy !== null && busy === (key ?? 'own')}
  <button
    class="tile"
    class:on
    class:going
    class:own={rel === null}
    aria-pressed={on}
    aria-disabled={disabled || (busy !== null && !going)}
    aria-busy={going}
    title={hint}
    onclick={() => !disabled && busy === null && !on && onpick(rel)}
  >
    <span class="pic">
      {#if thumb}<img src={thumb} alt="" loading="lazy" draggable="false" />{:else}<i aria-hidden="true">{rel === null ? '◉' : ''}</i>{/if}
      {#if going}<span class="spin" aria-hidden="true"></span>{:else if on}<span class="tick" aria-hidden="true">✓</span>{/if}
    </span>
    <span class="name">{name}</span>
  </button>
{/snippet}

<!-- svelte-ignore a11y_no_static_element_interactions -->
<div class="box" class:disabled bind:this={box} {onkeydown}>
  <div class="tiles">
    {@render tile(null, ownLabel, ownThumb, ownHint)}
  </div>
  {#each fitting as g (g.key)}
    <div class="group">
      <h4 title={g.product}>{g.product}</h4>
      <div class="tiles">
        {#each g.tiles as t (t.key)}{@render tile(t.rel, t.name, t.thumb, `${t.name}\n${t.product}`)}{/each}
      </div>
    </div>
  {/each}
  {#if unmarkedCount}
    <details class="unmarked" open={!fitting.length}>
      <summary title="Presets whose files name no figure: they may be made for another generation">Not marked for a figure ({unmarkedCount.toLocaleString()})</summary>
      {#each unmarked as g (g.key)}
        <div class="group">
          <h4 title={g.product}>{g.product}</h4>
          <div class="tiles">
            {#each g.tiles as t (t.key)}{@render tile(t.rel, t.name, t.thumb, `${t.name}\n${t.product}\nNames no figure: it may be for another generation`)}{/each}
          </div>
        </div>
      {/each}
    </details>
  {/if}
</div>

<style>
  .box {
    max-height: 260px;
    overflow-y: auto;
    padding: 4px;
    border: 1px solid var(--line);
    border-radius: var(--radius);
    background: var(--bg);
  }

  .box.disabled {
    opacity: 0.55;
  }

  .tiles {
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(58px, 1fr));
    gap: 2px;
  }

  /* the product a group is from stays in sight while its tiles scroll under it */
  h4 {
    position: sticky;
    top: -4px;
    z-index: 1;
    margin: 6px 0 2px;
    padding: 3px 2px;
    font-size: 11px;
    font-weight: 600;
    color: var(--muted);
    background: var(--bg);
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .tile {
    display: grid;
    justify-items: center;
    align-content: start;
    gap: 3px;
    min-width: 0;
    padding: 4px 2px;
    background: transparent;
    border: 1px solid transparent;
    border-radius: var(--radius);
  }

  .tile:hover:not([aria-disabled='true']) {
    background: var(--panel-2);
    border-color: var(--line);
  }

  .tile[aria-disabled='true'] {
    cursor: default;
  }

  .tile:focus-visible {
    outline: 2px solid var(--accent);
    outline-offset: -2px;
  }

  .tile.on {
    background: var(--accent-soft);
    border-color: var(--accent-2);
  }

  .pic {
    position: relative;
    width: 44px;
    height: 44px;
  }

  .pic img,
  .pic i {
    display: grid;
    place-items: center;
    width: 100%;
    height: 100%;
    border-radius: 6px;
    object-fit: cover;
    background: var(--panel);
    border: 1px solid var(--line);
    font-style: normal;
    font-size: 18px;
    color: var(--muted);
  }

  .tile.on .pic img,
  .tile.on .pic i {
    border-color: var(--accent);
    box-shadow: 0 0 0 1px var(--accent);
  }

  .tile.going .pic img,
  .tile.going .pic i {
    opacity: 0.45;
  }

  .tick {
    position: absolute;
    right: -3px;
    bottom: -3px;
    display: grid;
    place-items: center;
    width: 16px;
    height: 16px;
    border-radius: 50%;
    font-size: 10px;
    color: white;
    background: var(--accent-2);
    border: 2px solid var(--bg);
  }

  .spin {
    position: absolute;
    inset: 10px;
    border-radius: 50%;
    border: 2px solid rgb(255 255 255 / 0.25);
    border-top-color: var(--accent);
    animation: spin 0.8s linear infinite;
  }

  @keyframes spin {
    to {
      transform: rotate(360deg);
    }
  }

  .name {
    max-width: 100%;
    font-size: 10px;
    line-height: 1.2;
    text-align: center;
    white-space: normal;
    overflow: hidden;
    display: -webkit-box;
    -webkit-line-clamp: 2;
    line-clamp: 2;
    -webkit-box-orient: vertical;
    word-break: break-word;
  }

  .tile.on .name {
    color: var(--text);
    font-weight: 600;
  }

  .unmarked {
    margin-top: 6px;
    border-top: 1px solid var(--line);
    padding-top: 4px;
  }

  .unmarked summary {
    padding: 3px 2px;
    font-size: 11px;
    color: var(--muted);
    cursor: pointer;
  }

  .unmarked summary:hover {
    color: var(--text);
  }

  .unmarked .tile:not(.on) .pic {
    opacity: 0.8;
  }
</style>
