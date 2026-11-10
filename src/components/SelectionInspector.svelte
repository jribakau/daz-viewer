<script lang="ts">
  // Several props selected: how many of each kind, and what the Scene tab does to all of them at once.
  // Moving them is the gizmo's (it moves them together about their bottom middle) or Drop's; their
  // own fields are each one's, one at a time.
  import { native } from '../lib/state/native.svelte'
  import { KIND_LABEL, kindIcon, ridesOn, type PropInfo, type PropKind } from '../lib/native/props'
  import { dropSelected, groupSelected, removeSelected, rideOn, toggleHidden, toggleIsolate } from '../lib/native/sceneActions'
  import Section from './ui/Section.svelte'
  import SelectField from './ui/SelectField.svelte'
  import Icon from './ui/Icon.svelte'

  const selected = $derived(native.selectedProps.map((id) => native.prop(id)).filter((p): p is PropInfo => !!p))
  const counts = $derived.by(() => {
    const out = new Map<PropKind, number>()
    for (const p of selected) out.set(p.kind, (out.get(p.kind) ?? 0) + 1)
    return [...out]
  })
  const allShown = $derived(selected.every((p) => p.visible))
  // what all of them can ride on: anything but one of them and what rides on one of them
  const carriers = $derived(native.props.filter((c) => !selected.some((p) => p.id === c.id || ridesOn(native.props, c.id, p.id))))
  const sameCarrier = $derived(selected.every((p) => p.parent === selected[0]?.parent) ? (selected[0]?.parent ?? '') : null)
  const carrierOptions = $derived([
    ...(sameCarrier === null ? [{ value: '-', label: 'Different ones' }] : []),
    { value: '', label: 'Nothing' },
    ...carriers.map((c) => ({ value: c.id, label: c.name })),
  ])
</script>

<div class="section head">
  <span class="kind"><Icon name="layers" size={16} /></span>
  <div class="title">
    <b>{selected.length} selected</b>
    <span class="muted small">{counts.map(([k, n]) => `${n} ${KIND_LABEL[k].toLowerCase()}${n > 1 ? 's' : ''}`).join(', ')}</span>
  </div>
</div>

<Section title="All of them" id="scene.selection">
  <div class="grid">
    <button onclick={dropSelected} title="Each rests on what is under them all, or on the ground (End)"><Icon name="drop" size={13} />Drop</button>
    <button onclick={groupSelected} title="A group at their bottom middle, with them in it (Ctrl+G)"><Icon name="group" size={13} />Group</button>
    <button onclick={() => toggleHidden()} title={allShown ? 'Hide them (H)' : 'Show them (H)'}><Icon name={allShown ? 'eye-off' : 'eye'} size={13} />{allShown ? 'Hide' : 'Show'}</button>
    <button onclick={toggleIsolate} title="Show only them, or everything again (I)"><Icon name="isolate" size={13} />{native.solo.length ? 'Show all' : 'Isolate'}</button>
    <button onclick={removeSelected} title="Remove them from the scene (Delete)"><Icon name="trash" size={13} />Remove</button>
  </div>
  {#if carriers.length}
    <SelectField
      label="Ride on"
      title="Each rides on it, staying where it is in the world, as when dragged onto it in the list"
      value={sameCarrier ?? '-'}
      options={carrierOptions}
      onchange={(v) => v !== '-' && rideOn(v || null)}
    />
  {/if}
  <p class="hint">Ctrl+click in the list, or Ctrl+Shift+click in the viewport, adds or takes out one; the gizmo moves them all.</p>
  <ul class="members">
    {#each selected as p (p.id)}
      <li>
        <span class="ic"><Icon name={kindIcon(p)} size={12} /></span>
        <button class="name" onclick={() => native.cmd('select', { props: [p.id] }, { touch: false }).catch(() => {})} title="Select only {p.name}">{p.name}</button>
      </li>
    {/each}
  </ul>
</Section>

<style>
  .head {
    display: flex;
    align-items: center;
    gap: 10px;
    padding-top: 12px;
  }

  .kind {
    display: grid;
    place-items: center;
    width: 32px;
    height: 32px;
    border-radius: 8px;
    background: var(--panel-2);
    border: 1px solid var(--line);
    flex: none;
    color: var(--muted);
  }

  .title {
    flex: 1;
    min-width: 0;
    display: grid;
  }

  .title b {
    font-weight: 600;
    font-size: 13.5px;
  }

  .grid {
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(96px, 1fr));
    gap: 6px;
    margin-bottom: 8px;
  }

  .grid button {
    justify-content: center;
  }

  .members {
    list-style: none;
    margin: 6px -6px 0;
    padding: 0;
    max-height: 200px;
    overflow-y: auto;
  }

  .members li {
    display: flex;
    align-items: center;
    gap: 4px;
    padding-left: 6px;
    border-radius: var(--radius);
  }

  .members li:hover {
    background: var(--panel-2);
  }

  .ic {
    display: inline-flex;
    color: var(--faint);
  }

  .name {
    flex: 1;
    min-width: 0;
    min-height: 24px;
    padding: 2px 4px;
    background: none;
    border: none;
    text-align: left;
    font-size: 12px;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
</style>
