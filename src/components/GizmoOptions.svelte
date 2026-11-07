<script lang="ts">
  // The viewport bar's gizmo options beside Move, Rotate and Scale: its handles along the world's axes
  // or the selected prop's own (X), and snapping (Shift+X), a drag going in whole steps from where it
  // started. Saved with the view settings (app.setView), sent to the renderer's view.set.
  import { app } from '../lib/state/app.svelte'
  import Dropdown from './ui/Dropdown.svelte'
  import Switch from './ui/Switch.svelte'
  import Icon from './ui/Icon.svelte'

  const V = $derived(app.settings.view)
  const local = $derived(V.space === 'local')

  function step(key: 'move' | 'rotate' | 'scale', value: number) {
    if (Number.isFinite(value) && value > 0) app.setView({ snapSteps: { ...V.snapSteps, [key]: value } })
  }
</script>

<button
  class="space"
  class:on={local}
  aria-pressed={local}
  onclick={() => app.setView({ space: local ? 'world' : 'local' })}
  title={local ? "The gizmo along the prop's own axes, turned with it. Click for the world's (X)" : "The gizmo along the world's axes. Click for the prop's own (X)"}
  >{local ? 'Local' : 'World'}</button
>
<Dropdown label="Snap" variant="ghost" title={V.snap ? `Snapping: moves of ${V.snapSteps.move} m, turns of ${V.snapSteps.rotate}°, scale by ${V.snapSteps.scale} (Shift+X)` : 'Snapping off (Shift+X): the gizmo moves freely'}>
  {#snippet trigger()}<span class="magnet" class:on={V.snap}><Icon name="magnet" size={15} /></span>{/snippet}
  <Switch label="Snap" title="A drag goes in whole steps from where it started (Shift+X)" checked={V.snap} onchange={(on) => app.setView({ snap: on })} />
  <label class="row">
    <span>Move</span>
    <input type="number" min="0.001" step="0.01" value={V.snapSteps.move} onchange={(e) => step('move', e.currentTarget.valueAsNumber)} /><span class="unit">m</span>
  </label>
  <label class="row">
    <span>Rotate</span>
    <input type="number" min="0.5" max="180" step="1" value={V.snapSteps.rotate} onchange={(e) => step('rotate', e.currentTarget.valueAsNumber)} /><span class="unit">°</span>
  </label>
  <label class="row">
    <span>Scale</span>
    <input type="number" min="0.001" max="10" step="0.01" value={V.snapSteps.scale} onchange={(e) => step('scale', e.currentTarget.valueAsNumber)} /><span class="unit"></span>
  </label>
</Dropdown>

<style>
  .space {
    min-width: 52px;
    min-height: 26px;
    padding: 2px 8px;
    font-size: 12px;
    background: none;
    border-color: transparent;
    color: var(--muted);
  }

  .space.on {
    color: var(--accent);
  }

  .magnet {
    display: inline-flex;
    color: var(--muted);
  }

  .magnet.on {
    color: var(--accent);
  }

  .row {
    display: grid;
    grid-template-columns: 1fr 84px 14px;
    align-items: center;
    gap: 6px;
    margin-top: 6px;
    font-size: 12px;
  }

  .row input {
    width: 100%;
    text-align: right;
  }

  .unit {
    color: var(--muted);
  }
</style>
