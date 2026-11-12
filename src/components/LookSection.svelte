<script lang="ts">
  // View › Look: presets of the Image sliders (imageLooks.ts), creative grades chosen by eye. A chip
  // shows its look on the picture while the pointer is on it (the renderer's lighting.preview: no step
  // of the history, and a still keeps refining under it) and puts its values on the sliders with a
  // click: contrast, saturation, vignette and the grade's groups, not the white balance or tint. A
  // chip is lit while the sliders are at its values; a click on it then takes the look off. Save keeps
  // the sliders as a look of the person's own.
  import { onDestroy } from 'svelte'
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import { IMAGE_LOOKS, LOOK_GROUPS, NO_LOOK, isLookOn, lookOfPicture, lookValues, previewLook } from '../lib/imageLooks'
  import type { ImageLook } from '../lib/options'
  import Section from './ui/Section.svelte'
  import Icon from './ui/Icon.svelte'

  const R = $derived(app.raster)
  const mine = $derived(app.settings.looks)
  // the look the sliders are at: a built-in one, else one of the person's
  const activeLook = $derived(IMAGE_LOOKS.map((p) => p.look).find((l) => isLookOn(R, l)) ?? mine.find((l) => isLookOn(R, l)) ?? null)
  const active = $derived(activeLook?.id ?? null)
  const plain = $derived(isLookOn(R, lookOfPicture(NO_LOOK, '', '')))

  // ---- the look the pointer is on, shown in place of the grade on
  let previewing = $state<string | null>(null)

  function preview(l: ImageLook) {
    if (previewing === l.id) return
    previewing = l.id
    native.previewLook({ look: previewLook(l, R), strength: 1 })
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
    app.setRaster(l.id === active ? NO_LOOK : lookValues(l))
  }

  // ---- the person's own
  // a name being typed for the sliders' look; null while not saving
  let naming = $state<string | null>(null)
  const sameName = (name: string) => mine.find((l) => l.name.trim().toLowerCase() === name.trim().toLowerCase())
  const replaces = $derived(naming !== null && !!sameName(naming))
  // a saved look's delete waits for a second click
  let deleting = $state<string | null>(null)

  // the name offered: a saved look's own, to save over it; after a built-in, the person's version of it
  function startSave() {
    const own = mine.find((l) => l.id === active)
    const name = activeLook?.name
    naming = own ? own.name : name ? `My ${name.charAt(0).toLowerCase()}${name.slice(1)}` : `Look ${mine.length + 1}`
  }

  function save() {
    const name = naming?.trim()
    naming = null
    if (!name) return
    const same = sameName(name)
    const look = lookOfPicture(R, same?.id ?? `mine-${Date.now().toString(36)}`, name)
    app.updateSettings({ looks: same ? mine.map((l) => (l === same ? look : l)) : [...mine, look] })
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
    {#if !plain}
      <button class="ghost" onclick={() => app.setRaster(NO_LOOK)} title="Take the look off: contrast, saturation, vignette and the grade's groups (Image, below) back to none. White balance, tint, the tone curve and bloom stay">Off</button>
    {/if}
    <button class="ghost" onclick={startSave} title="Keep the look on the Image sliders (contrast, saturation, vignette and the grade's groups) as a look of your own. White balance and tint aren't part of it">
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
  <p class="hint">Point at a look to see it on the picture; a click puts its values on the Image sliders below{activeLook ? `, where ${activeLook.name}'s can be changed` : ''}.</p>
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
