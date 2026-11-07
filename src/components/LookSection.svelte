<script lang="ts">
  // View › Look: creative grades over the Image sliders (imageLooks.ts), chosen by eye. A chip shows
  // its look on the picture while the pointer is on it (the renderer's lighting.preview: no step of
  // the history, and a still keeps refining under it), puts it on with a click, and takes it off with
  // a second. Strength is how much of it. Save keeps the picture's whole grade, the sliders folded
  // in, as a look of the person's own; the sliders go back to neutral and the picture stays.
  import { onDestroy } from 'svelte'
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import { IMAGE_LOOKS, LOOK_GROUPS, NEUTRAL_SLIDERS, flattenLook } from '../lib/imageLooks'
  import type { ImageLook } from '../lib/options'
  import Section from './ui/Section.svelte'
  import Slider from './Slider.svelte'
  import Icon from './ui/Icon.svelte'

  const R = $derived(app.raster)
  const active = $derived(R.look?.id ?? null)
  const mine = $derived(app.settings.looks)

  // ---- the look the pointer is on, shown in place of the one on
  let previewing = $state<string | null>(null)

  function preview(l: ImageLook) {
    if (previewing === l.id) return
    previewing = l.id
    // as a click would put it on: all of it, or the one on at its strength
    native.previewLook({ look: l, strength: l.id === active ? R.lookStrength : 1 })
  }

  function endPreview() {
    if (previewing === null) return
    previewing = null
    native.previewLook()
  }

  // the tab left with the pointer on a chip
  onDestroy(() => previewing !== null && native.previewLook())

  // the renderer ends the preview with the set
  function choose(l: ImageLook) {
    previewing = null
    app.setRaster(l.id === active ? { look: null } : { look: l, lookStrength: 1 })
  }

  // ---- the person's own
  // a name being typed for the picture's grade; null while not saving
  let naming = $state<string | null>(null)
  const sameName = (name: string) => mine.find((l) => l.name.trim().toLowerCase() === name.trim().toLowerCase())
  const replaces = $derived(naming !== null && !!sameName(naming))
  // a saved look's delete waits for a second click
  let deleting = $state<string | null>(null)

  // the name offered: a saved look's own, to save over it; after a built-in, the person's version of it
  function startSave() {
    const own = mine.find((l) => l.id === active)
    const name = R.look?.name
    naming = own ? own.name : name ? `My ${name.charAt(0).toLowerCase()}${name.slice(1)}` : `Look ${mine.length + 1}`
  }

  function save() {
    const name = naming?.trim()
    naming = null
    if (!name) return
    const same = sameName(name)
    const look = flattenLook(R, same?.id ?? `mine-${Date.now().toString(36)}`, name)
    app.updateSettings({ looks: same ? mine.map((l) => (l === same ? look : l)) : [...mine, look] })
    // the picture as it is: that look over neutral sliders
    app.setRaster({ ...NEUTRAL_SLIDERS, look, lookStrength: 1 })
  }

  function remove(id: string) {
    app.updateSettings({ looks: mine.filter((l) => l.id !== id) })
    deleting = null
  }

  function focusSelect(el: HTMLInputElement) {
    el.focus()
    el.select()
  }
</script>

<Section title="Look" id="view.look">
  {#snippet actions()}
    {#if R.look}
      <button class="ghost" onclick={() => app.setRaster({ look: null })} title="Take {R.look.name} off: the Image sliders alone">Off</button>
    {/if}
    <button class="ghost" onclick={startSave} title="Keep the picture's grade, the look and the Image sliders, as a look of your own. The sliders go back to neutral; the picture stays">
      <Icon name="plus" size={13} stroke={2.2} />Save
    </button>
  {/snippet}
  {#if naming !== null}
    <form
      class="row naming"
      onsubmit={(e) => {
        e.preventDefault()
        save()
      }}
    >
      <input class="grow" bind:value={naming} aria-label="Look name" use:focusSelect onkeydown={(e) => e.key === 'Escape' && (naming = null)} />
      <button type="submit" class="primary" disabled={!naming.trim()} title={replaces ? 'A look of that name is replaced' : undefined}>{replaces ? 'Replace' : 'Save'}</button>
      <button type="button" class="ghost" onclick={() => (naming = null)}>Cancel</button>
    </form>
  {/if}
  {#each LOOK_GROUPS as g (g)}
    <div class="group">
      <span class="group-name">{g}</span>
      <div class="chips" role="group" aria-label="{g} looks" onpointerleave={endPreview}>
        {#each IMAGE_LOOKS.filter((p) => p.group === g) as p (p.look.id)}
          <button class:on={active === p.look.id} aria-pressed={active === p.look.id} title="{p.title}{active === p.look.id ? '. Click to take it off' : ''}" onpointerenter={() => preview(p.look)} onclick={() => choose(p.look)}>{p.look.name}</button>
        {/each}
      </div>
    </div>
  {/each}
  {#if mine.length}
    <div class="group">
      <span class="group-name">Yours</span>
      <div
        class="chips"
        role="group"
        aria-label="Your looks"
        onpointerleave={() => {
          deleting = null
          endPreview()
        }}
      >
        {#each mine as l (l.id)}
          <span class="mine" class:on={active === l.id}>
            <button class="chip" class:on={active === l.id} aria-pressed={active === l.id} title="{l.name}, a look of yours{active === l.id ? '. Click to take it off' : ''}" onpointerenter={() => preview(l)} onclick={() => choose(l)}>{l.name}</button>
            <button
              class="drop"
              class:confirm={deleting === l.id}
              aria-label="Delete {l.name}"
              title={deleting === l.id ? 'Click again to delete it' : `Delete ${l.name}`}
              onpointerenter={endPreview}
              onclick={() => (deleting === l.id ? remove(l.id) : (deleting = l.id))}
              onblur={() => deleting === l.id && (deleting = null)}><Icon name={deleting === l.id ? 'trash' : 'close'} size={10} stroke={2.4} /></button
            >
          </span>
        {/each}
      </div>
    </div>
  {/if}
  {#if R.look}
    <Slider
      label="Strength"
      title="How much of {R.look.name}, over the Image sliders: 0 none, 100 all of it"
      value={R.lookStrength * 100}
      min={0}
      max={100}
      step={1}
      digits={0}
      unit="%"
      reset={100}
      oninput={(v) => app.setRaster({ lookStrength: v / 100 })}
    />
  {:else}
    <p class="hint">Point at a look to see it on the picture; click to put it on.</p>
  {/if}
</Section>

<style>
  .group {
    display: grid;
    grid-template-columns: 58px minmax(0, 1fr);
    align-items: start;
    gap: 8px;
    margin-bottom: 6px;
  }

  .group-name {
    padding-top: 4px;
    font-size: 11px;
    color: var(--faint);
  }

  .naming {
    margin-bottom: 8px;
  }

  .naming input {
    min-width: 0;
  }

  /* a saved look: its chip and, joined to it, the button that deletes it */
  .mine {
    display: inline-flex;
    align-items: stretch;
  }

  .mine .chip {
    border-top-right-radius: 0;
    border-bottom-right-radius: 0;
    padding-right: 6px;
  }

  .drop {
    min-height: 22px;
    padding: 0 6px 0 4px;
    border-left: none;
    border-top-left-radius: 0;
    border-bottom-left-radius: 0;
    border-top-right-radius: 11px;
    border-bottom-right-radius: 11px;
    color: var(--faint);
  }

  .mine.on .drop {
    background: var(--raised);
    border-color: transparent;
  }

  .drop:hover:not(:disabled) {
    color: var(--text);
  }

  .drop.confirm {
    color: var(--error);
  }
</style>
