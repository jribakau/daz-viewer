<script module lang="ts">
  // which half the Surface section shows, kept across tabs and figures
  let sub = $state<'material' | 'textures'>('material')
</script>

<script lang="ts">
  // The Wardrobe tab: what the figure in use has on, in one place. The list, under Hair, Clothing,
  // Props and Body (wornShelves): show or hide each row, take it off, and for the figure, collision
  // and dForce. A row picked here, or clicked on the figure in the viewport, opens below: keep its
  // textures full, reset it, its colour presets and tint (WornItemSection), how it fits (WornFit), a
  // set's parts, and its surfaces: a shader preset and values (SurfaceShader, SurfaceValues, as the
  // Material tab has them) or a garment's maps, tiling and fabric weave (GarmentMaps, GarmentTiling,
  // GarmentFabric). The body's rows (anatomy, brows, lashes) are listed to show, hide or take off;
  // their surfaces are the Material tab's (wardrobe.ts). Everything goes as wardrobe.* and
  // material.set commands, so undo, scene files and the edited marks follow.
  import { untrack } from 'svelte'
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import { wardrobe } from '../lib/state/wardrobe.svelte'
  import { selectTab } from '../lib/state/tabs.svelte'
  import { surfaceEdits } from '../lib/surfaceEdits'
  import { oneStep } from '../lib/native/oneStep'
  import { isOpen, setOpen } from '../lib/ui/folds'
  import { entryEdited, entryOf, entrySurfaces, isBodyItem, wardrobeCount, wornGroupOf } from '../lib/wardrobe'
  import { clothSwitch, isHair, surfaceGroups, wornEntryState, wornShelves, type WornEntry, type WornPiece, type WornShelf } from '../lib/wornSurfaces'
  import type { MaterialsTopic, SurfaceSelection, WornItemInfo } from '../lib/native/materials'
  import PanelTarget from './PanelTarget.svelte'
  import WornItemSection from './WornItemSection.svelte'
  import WornFit from './WornFit.svelte'
  import SurfaceValues from './SurfaceValues.svelte'
  import SurfaceShader from './SurfaceShader.svelte'
  import SurfaceScope from './SurfaceScope.svelte'
  import GarmentMaps from './GarmentMaps.svelte'
  import GarmentTiling from './GarmentTiling.svelte'
  import GarmentFabric from './GarmentFabric.svelte'
  import Section from './ui/Section.svelte'
  import Switch from './ui/Switch.svelte'
  import Icon from './ui/Icon.svelte'

  interface Dforce {
    enabled: boolean
    active: boolean
    busy: boolean
    mode?: 'settle' | 'live' | 'gpu'
    /** a coarse copy of each garment simulated, its detail riding on it (protocol 30) */
    light?: boolean
  }
  interface Collision {
    enabled: boolean
    busy: boolean
  }

  const figure = $derived(native.figure)
  const prop = $derived(native.prop(figure))
  const items = $derived(native.propTopic<MaterialsTopic>('materials/', figure)?.items ?? {})
  const topic = $derived(native.propTopic<{ items?: Record<string, WornItemInfo>; collision?: Collision }>('wardrobe/', figure))
  const worn = $derived(topic?.items ?? {})
  const collision = $derived(topic?.collision)
  const dforce = $derived(native.propTopic<Dforce>('dforce/', figure))
  const shelves = $derived(wornShelves(worn))
  const groups = $derived(surfaceGroups(items, worn, prop?.name || 'Figure'))
  const selection = $derived(native.topics.get('selection') as SurfaceSelection | undefined)
  const fail = (e: unknown) => app.notify(String((e as Error).message ?? e), 'error', 8000)

  /** The row picked (its first piece, "i:3") and its surface picked ("m:7"). */
  let chosen = $state<string | null>(null)
  let picked = $state<string | null>(null)
  // another figure: its own
  $effect(() => {
    void figure
    untrack(() => (chosen = picked = null))
  })
  // a click on something worn picks its row and the surface hit; selecting a mesh otherwise picks its
  // first worn surface, unless the one picked is on it. A click on the body keeps the row. Only the
  // selection drives this: an edit's materials patch must not move the pick.
  $effect(() => {
    const surface = selection?.surface
    const mesh = selection?.mesh
    if (selection?.prop !== figure) return
    untrack(() => {
      let id = surface && items[surface] ? surface : null
      if (!id && mesh !== undefined && mesh >= 0) {
        if (picked && items[picked]?.meshes.includes(mesh)) return
        id = groups.flatMap((g) => g.ids).find((s) => items[s]?.meshes.includes(mesh) && wornGroupOf(groups, worn, s)) ?? null
      }
      const row = entryOf(shelves, wornGroupOf(groups, worn, id)?.key)
      if (!row) return
      chosen = row.key
      picked = id
    })
  })
  // the Material tab's link on a worn surface
  $effect(() => {
    const r = wardrobe.request
    if (!r || r.prop !== figure) return
    untrack(() => {
      chosen = entryOf(shelves, r.item)?.key ?? null
      picked = r.surface
      wardrobe.request = null
    })
  })

  // the only thing put on needs no picking
  const onlyRow = $derived(wardrobeCount(shelves) === 1 ? (shelves.find((s) => s.key !== 'body')?.entries[0] ?? null) : null)
  const entry = $derived(entryOf(shelves, chosen) ?? onlyRow)
  const body = $derived(!!entry && isBodyItem(entry.pieces[0].item))
  const hair = $derived(!!entry && isHair(entry.pieces[0].item))
  const now = $derived(entry ? wornEntryState(entry) : null)
  const surfaces = $derived(body ? [] : entrySurfaces(groups, entry))
  const surface = $derived(picked && surfaces.includes(picked) ? picked : (surfaces[0] ?? null))
  const current = $derived(surface ? (items[surface] ?? null) : null)
  // a hair has no maps, tiling or weave to change: its surfaces are its values
  const half = $derived(hair ? 'material' : sub)

  // an edit goes to the surface picked, or to every surface of the row, until another row
  let scope = $state<'surface' | 'group'>('surface')
  const surfacesKey = $derived(surfaces.join())
  $effect(() => {
    void surfacesKey
    untrack(() => (scope = 'surface'))
  })
  const targets = $derived(scope === 'group' && surfaces.length > 1 ? surfaces : surface ? [surface] : [])
  const targetItems = $derived(targets.map((id) => items[id]).filter(Boolean))
  const edits = surfaceEdits((on, ids, values) => native.cmd('material.set', { prop: on, material: ids, values }).catch((e) => app.notify(`Could not change ${entry?.label ?? 'the item'}: ${(e as Error).message ?? e}`, 'error', 8000)))
  // what waits when the panel goes still goes, to the surfaces it was made on
  $effect(() => () => edits.flush())
  const edit = (values: Record<string, unknown>) => edits.edit(figure ?? undefined, targets, values)
  // Ctrl+Z puts the edits back
  function resetRow() {
    if (!figure || !surfaces.length) return
    edits.discard()
    native.cmd('material.reset', { prop: figure, material: surfaces }).catch((e) => app.notify(`Could not reset ${entry?.label ?? 'the item'}: ${(e as Error).message ?? e}`, 'error', 8000))
  }
  const changed = $derived(surfaces.some((id) => items[id]?.edited.length))
  const labelOf = (id: string) => items[id]?.name || '(unnamed)'

  // a row's eye, take off and keep full go to each piece of it, as one step of the history
  const onPieces = (label: string, pieces: WornPiece[], cmd: string, args: Record<string, unknown>) =>
    oneStep((c, a) => native.cmd(c, a), label, pieces.map((p) => [cmd, { prop: figure, item: p.id, ...args }]), fail)
  function toggleShown(e: WornEntry) {
    const anyShown = e.pieces.some((p) => p.item.visible)
    onPieces(`${anyShown ? 'Hide' : 'Show'} ${e.label}`, e.pieces.filter((p) => !!p.item.visible === anyShown), 'wardrobe.visible', { visible: !anyShown })
  }
  const takeOff = (e: WornEntry) => onPieces(`Take off ${e.label}`, e.pieces, 'wardrobe.remove', {})
  function toggleKept(e: WornEntry) {
    const anyKept = e.pieces.some((p) => p.item.keepFull)
    onPieces(`${anyKept ? 'Auto' : 'Keep full'}: ${e.label}`, e.pieces.filter((p) => !!p.item.keepFull === anyKept), 'wardrobe.keepFull', { on: !anyKept })
  }

  // a heading folds as a section does; Body, rarely wanted, starts shut
  const shelfId = (shelf: WornShelf) => `wardrobe.${shelf.key}`
  const shelfOpen = (shelf: WornShelf) => isOpen(app.settings.folded, shelfId(shelf), shelf.key !== 'body')
  const foldShelf = (shelf: WornShelf) => app.updateSettings({ folded: setOpen(app.settings.folded, shelfId(shelf), !shelfOpen(shelf), shelf.key !== 'body') })
  const rowEdited = (e: WornEntry) => entryEdited(items, entrySurfaces(groups, e), e)
  const kindOf = (w: WornItemInfo) => (isBodyItem(w) ? 'Body' : isHair(w) ? 'Hair' : w.kind || 'Clothing')
</script>

{#if !figure || !prop}
  <PanelTarget id={null} kinds={['figure']} />
  <div class="empty">No figure selected.<br /><span class="muted">Select one in the Scene tab, or click it in the viewport.</span></div>
{:else}
  <PanelTarget id={figure} kinds={['figure']} />
  {@const dressed = wardrobeCount(shelves) > 0}
  <Section title="Worn" count={dressed ? wardrobeCount(shelves) : undefined}>
    {#snippet actions()}
      {#if dressed}<button class="ghost" onclick={() => app.openLibrary()} title="Open the Library: clothing and hair from it go on {prop.name}"><Icon name="plus" size={13} stroke={2.4} />Add</button>{/if}
    {/snippet}
    {#if !dressed}
      <div class="empty">
        {prop.name} wears nothing yet.<br />
        <button class="primary open" onclick={() => app.openLibrary()}><Icon name="library" size={14} />Open the Library</button>
        <br /><span class="muted small">Clothing and hair from it go on {prop.name}.</span>
      </div>
    {/if}
    {#each shelves as shelf (shelf.key)}
      {@const shut = !shelfOpen(shelf)}
      <button class="ghost shelf" aria-expanded={!shut} onclick={() => foldShelf(shelf)}>
        <span class="chev" class:open={!shut}><Icon name="chevron-right" size={12} stroke={2.4} /></span>
        {shelf.title}
        <span class="tally">{shelf.entries.length}</span>
      </button>
      {#if !shut}
        <ul class="worn" aria-label={shelf.title}>
          {#each shelf.entries as e (e.key)}
            {@const s = wornEntryState(e)}
            {@const anyShown = s.shown.length > 0}
            <li class:sel={entry?.key === e.key} class:hidden={!anyShown}>
              <button
                class="ghost icon eye"
                class:partial={anyShown && s.shown.length < e.pieces.length}
                onclick={() => toggleShown(e)}
                title={anyShown && s.shown.length < e.pieces.length ? `${s.shown.length} of ${e.pieces.length} parts shown. Click to hide them all` : anyShown ? 'Hide' : 'Show'}
                aria-label={anyShown ? `Hide ${e.label}` : `Show ${e.label}`}
                aria-pressed={!anyShown}
              >
                <Icon name={anyShown ? 'eye' : 'eye-off'} size={14} />
              </button>
              <button class="name" aria-pressed={entry?.key === e.key} title={e.pieces[0].item.rel || 'From the scene file'} onclick={() => ((chosen = e.key), (picked = null))}>
                <span class="label">{e.label}</span>
                {#if e.pieces.length > 1}<small class="muted">{e.pieces.length} parts</small>{/if}
                {#if s.draped.length}<small class="muted" title="Simulated by dForce">{clothSwitch(s.draped[0].item).label}</small>{/if}
                {#if s.reduced}<small class="reduced" title="Drawn with {s.reduced} to fit GPU memory. The rest comes back by itself when there is room.">Reduced</small>{/if}
                {#if rowEdited(e)}<span class="edit-mark" title="Changed"></span>{/if}
              </button>
              <button class="ghost icon off" onclick={() => takeOff(e)} title="Take off" aria-label="Take off {e.label}"><Icon name="close" size={13} /></button>
            </li>
          {/each}
        </ul>
      {/if}
    {/each}
    {#if collision}
      <Switch
        label={collision.enabled && collision.busy ? 'Collide with body · fitting…' : 'Collide with body'}
        title="Push worn items out of the body where a pose or a shape puts them inside it (DAZ Studio's smoothing modifier). Items dForce drapes collide in the simulation instead"
        checked={collision.enabled}
        onchange={(on) => native.cmd('wardrobe.collision', { prop: figure, on }).catch(fail)}
      />
    {/if}
    {#if dforce?.active}
      <div class="dforce">
        <Switch label="dForce" title="Drape the cloth over the posed body" checked={dforce.enabled} onchange={(on) => native.cmd('dforce.enable', { prop: figure, on }).catch(fail)} />
        {#if dforce.enabled}
          <button class="ghost icon" disabled={dforce.busy} onclick={() => native.cmd('dforce.resimulate', { prop: figure }).catch(fail)} title={dforce.busy ? 'Settling…' : 'Settle the cloth again'} aria-label="Resimulate">
            {#if dforce.busy}<span class="spinner"></span>{:else}<Icon name="reset" size={14} />{/if}
          </button>
        {/if}
      </div>
      {#if dforce.enabled && (native.features.dforceGpu || dforce.mode === 'gpu')}
        <Switch
          label="Live"
          title="Simulate the cloth every frame on the GPU, so it follows a playing clip and a drag. Off: it settles once the pose stops"
          checked={dforce.mode === 'gpu'}
          onchange={(on) => native.cmd('dforce.mode', { prop: figure, mode: on ? 'gpu' : 'settle' }).catch(fail)}
        />
      {/if}
      {#if dforce.enabled}
        <Switch
          label="Light cloth"
          title="Simulate a coarse copy of each garment, its own detail riding on it: it drapes in a fraction of the time and follows a clip faster, but hangs a little stiffer"
          checked={dforce.light === true}
          onchange={(on) => native.cmd('dforce.light', { prop: figure, on }).catch(fail)}
        />
      {/if}
    {/if}
  </Section>

  {#if !entry}
    {#if dressed}<p class="hint note">Pick an item above, or click it on {prop.name} in the viewport.</p>{/if}
  {:else if now}
    {#key entry.key}
      <div class="section item">
        <div class="title">
          <b title={entry.pieces[0].item.rel || entry.label}>{entry.label}</b>
          <span class="muted small">{kindOf(entry.pieces[0].item)}{entry.pieces.length > 1 ? ` · ${entry.pieces.length} parts` : ''}</span>
        </div>
        {#if changed}<button class="ghost" onclick={resetRow} title="Every surface of {entry.label} as it was worn: values, maps, tiling and fabric (Ctrl+Z brings the edits back)"><Icon name="reset" size={13} />Reset</button>{/if}
        <button
          class="ghost keep"
          class:on={now.kept.length > 0}
          aria-pressed={now.kept.length > 0}
          onclick={() => toggleKept(entry)}
          title={now.kept.length ? 'Keep full: short of GPU memory, its textures come down only when nothing else can. Click for Auto.' : 'Auto: its textures come down with the others when GPU memory is short. Click to keep them full.'}
          ><Icon name="star" size={13} fill={now.kept.length > 0} />Keep full</button
        >
      </div>
      {#if body}
        <p class="hint note">Part of the body: <button class="link" onclick={() => selectTab('material')}>its colour and surfaces are in Material</button></p>
      {:else}
        <WornItemSection {prop} pieces={entry.pieces.map((p) => p.id)} worn={entry.pieces[0].item} name={entry.label} {items} {surfaces} />
        <WornFit figure={prop.id} {entry} collision={collision?.enabled !== false} />
        {#if entry.pieces.length > 1}
          <Section title="Parts" id="wardrobe.parts" count={entry.pieces.length}>
            <ul class="worn parts">
              {#each entry.pieces as p (p.id)}
                <li class:hidden={!p.item.visible}>
                  <button
                    class="ghost icon eye"
                    onclick={() => native.cmd('wardrobe.visible', { prop: figure, item: p.id, visible: !p.item.visible }).catch(fail)}
                    title={p.item.visible ? 'Hide' : 'Show'}
                    aria-label={p.item.visible ? `Hide ${p.item.label}` : `Show ${p.item.label}`}
                    aria-pressed={!p.item.visible}
                  >
                    <Icon name={p.item.visible ? 'eye' : 'eye-off'} size={14} />
                  </button>
                  <span class="name static">{p.item.label ?? p.id}{#if p.item.reduced}<small class="reduced" title="Drawn with {p.item.reduced} to fit GPU memory">Reduced</small>{/if}</span>
                  {#if p.item.cloth?.able}
                    {@const sw = clothSwitch(p.item)}
                    <label class="cloth" title={sw.title}>
                      {sw.label}
                      <input type="checkbox" class="switch" checked={p.item.cloth.on} onchange={(ev) => native.cmd('wardrobe.cloth', { prop: figure, item: p.id, on: ev.currentTarget.checked }).catch(fail)} />
                    </label>
                  {/if}
                  <button class="ghost icon off" onclick={() => native.cmd('wardrobe.remove', { prop: figure, item: p.id }).catch(fail)} title="Take off" aria-label="Take off {p.item.label}"><Icon name="close" size={13} /></button>
                </li>
              {/each}
            </ul>
          </Section>
        {/if}
        {#if surfaces.length}
          <Section title="Surface" count={surfaces.length > 1 ? surfaces.length : undefined}>
            {#if surfaces.length > 1}
              <select class="pick" value={surface} onchange={(e) => (picked = e.currentTarget.value)} aria-label="Surface">
                {#each surfaces as id (id)}
                  <option value={id}>{labelOf(id)}{items[id]?.edited.length ? ' •' : ''}</option>
                {/each}
              </select>
              <SurfaceScope bind:scope count={surfaces.length} label="surfaces" names={surfaces.map(labelOf).join(', ')} />
            {:else}
              <p class="hint">{labelOf(surfaces[0])}</p>
            {/if}
            {#if !hair}
              <div class="seg sub" role="tablist" aria-label="Show">
                <button role="tab" aria-selected={sub === 'material'} class:on={sub === 'material'} onclick={() => (sub = 'material')}><Icon name="sphere" size={13} />Material</button>
                <button role="tab" aria-selected={sub === 'textures'} class:on={sub === 'textures'} onclick={() => (sub = 'textures')}><Icon name="image" size={13} />Textures</button>
              </div>
            {/if}
          </Section>
          {#if current}
            {#key surface}
              {#if half === 'material'}
                {#if !current.fibre}<SurfaceShader prop={prop.id} item={current} {targets} />{/if}
                <SurfaceValues item={current} items={targetItems} {edit} />
              {:else}
                <Section title="Maps" id="wardrobe.maps">
                  <GarmentMaps prop={prop.id} item={current} {targets} />
                </Section>
                <GarmentTiling item={current} {edit} />
                <GarmentFabric item={current} {edit} />
              {/if}
            {/key}
          {/if}
        {/if}
      {/if}
    {/key}
  {/if}
{/if}

<style>
  .open {
    margin: 10px 0 6px;
  }

  .small {
    font-size: 11px;
  }

  .pick {
    width: 100%;
  }

  .note {
    padding: 4px 14px;
  }

  .shelf {
    display: flex;
    align-items: center;
    justify-content: flex-start;
    gap: 4px;
    width: 100%;
    min-height: 24px;
    margin-top: 2px;
    padding: 0 2px;
    font-size: 11px;
    font-weight: 600;
    color: var(--muted);
    text-align: left;
  }

  .shelf .tally {
    font-weight: 400;
    opacity: 0.8;
  }

  .chev {
    display: inline-flex;
    flex: none;
    transition: transform 0.12s var(--ease);
  }

  .chev.open {
    transform: rotate(90deg);
  }

  .worn {
    list-style: none;
    margin: 0 0 6px;
    padding: 0;
  }

  .worn li {
    display: flex;
    align-items: center;
    gap: 4px;
    min-height: 30px;
    padding: 0 2px;
    border-radius: var(--radius);
  }

  .worn li:hover {
    background: var(--panel-2);
  }

  .worn li.sel {
    background: var(--accent-soft);
  }

  .worn .icon {
    width: 24px;
    min-height: 24px;
    color: var(--muted);
  }

  .worn .eye:hover,
  .worn .off:hover {
    color: var(--text);
  }

  /* some of a set's parts are shown, not all */
  .worn .eye.partial {
    opacity: 0.6;
  }

  .worn .name {
    flex: 1;
    min-width: 0;
    display: flex;
    align-items: center;
    justify-content: flex-start;
    gap: 6px;
    min-height: 26px;
    padding: 0 4px;
    background: none;
    border: none;
    text-align: left;
    color: var(--text);
  }

  .worn .name:hover:not(:disabled) {
    background: none;
  }

  .worn li.hidden .name {
    color: var(--muted);
  }

  .worn .label,
  .worn .name.static {
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .worn .name small {
    flex: none;
  }

  .worn small.reduced {
    color: var(--accent-text);
  }

  .worn .edit-mark {
    flex: none;
    margin-left: auto;
  }

  .worn .cloth {
    display: inline-flex;
    align-items: center;
    gap: 6px;
    font-size: 11px;
    color: var(--muted);
    white-space: nowrap;
    cursor: pointer;
  }

  .dforce {
    display: flex;
    align-items: center;
    gap: 6px;
  }

  .dforce > :global(.switch-row) {
    flex: 1;
  }

  /* the row picked: its name, and what acts on all of it */
  .item {
    display: flex;
    align-items: center;
    gap: 6px;
    padding-top: 12px;
    padding-bottom: 4px;
    border-top: 1px solid var(--line);
  }

  .item .title {
    flex: 1;
    min-width: 0;
    display: grid;
  }

  .item .title b {
    font-weight: 600;
    font-size: 13.5px;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .item button {
    min-height: 24px;
    padding: 1px 8px;
    gap: 4px;
    font-size: 12px;
  }

  .keep {
    color: var(--muted);
  }

  .keep.on {
    color: var(--accent-text);
  }

  .sub {
    margin-top: 10px;
  }
</style>
