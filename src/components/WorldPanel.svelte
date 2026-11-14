<script lang="ts">
  // The World tab: the land round the scene, out to the horizon, or a small planet under it (the
  // renderer's backdrop). What it is and how its ground lies, what is planted on it, and the air and
  // the wind over it. The floor under the figures, which its own ground takes the place of, is the
  // Light tab's. A planet is bare, so it needs none of the plants and has none of their settings.
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import { cancelKit, checkKit, downloadKit, kit, progressText } from '../lib/native/backdropKit.svelte'
  import { BACKDROP_RANGES as RANGE, needsPlants, nextSeed } from '../lib/native/backdrop'
  import { defaultBackdrop as D, type BackdropKind } from '../lib/options'
  import Slider from './Slider.svelte'
  import Section from './ui/Section.svelte'
  import Switch from './ui/Switch.svelte'

  const B = $derived(app.backdrop)

  const KINDS: { id: BackdropKind; label: string; title: string }[] = [
    { id: 'none', label: 'None', title: 'Nothing beyond the scene but the environment' },
    { id: 'meadow', label: 'Meadow', title: "Grass and flowers round the scene, bushes and firs beyond, and rolling ground out to wooded hills at the horizon. Its own ground takes the floor's place" },
    { id: 'forest', label: 'Forest', title: "A glade in a fir wood that runs to the horizon: ferns, bushes, mossy rocks, stumps and dead wood on a floor of needles. Its own ground takes the floor's place" },
    { id: 'planet', label: 'Planet', title: "A small world under the scene, with land, sea and climate, bare for now: stand on it, or fly up until it is seen whole. Its own ground takes the floor's place" },
  ]
  // land is planted with the downloaded plants; a planet is bare
  const land = $derived(needsPlants(B.kind))
  // whether the plants are there is the app's to know: asked when a backdrop of them is first wanted
  $effect(() => {
    if (land) void checkKit()
  })
  const planted = $derived(native.backdrop)
  // the renderer found no plants in the folder though the app has them listed: they are fetched again
  const needsKit = $derived(land && kit.checked && (!kit.ready || planted.state === 'missing'))
  // the plants are there to plant with: the rest of the tab is about them
  const plantable = $derived(land && !kit.downloading && !needsKit)
  // Mature woods' grown firs: fir_tree_01's 14 m variant and its maps (backdrop_kit.rs), fetched the
  // first time they are asked for; the setting changes once they are there
  const MATURE_MB = 160
  async function setMature(on: boolean) {
    if (on && !kit.mature && !(await downloadKit(true))) return
    app.setBackdrop({ mature: on })
  }
</script>

<Section title="Backdrop" id="world.backdrop">
  <div class="seg kinds" role="group" aria-label="Backdrop">
    {#each KINDS as k (k.id)}
      <button class:on={B.kind === k.id} aria-pressed={B.kind === k.id} title={k.title} onclick={() => app.setBackdrop({ kind: k.id })}>{k.label}</button>
    {/each}
  </div>
  {#if B.kind === 'none'}
    <p class="hint">Land round the scene, out to the horizon: a meadow among wooded hills, or a glade in a fir forest. Or a small planet to stand on and fly round.</p>
  {:else if B.kind === 'planet'}
    {#if planted.state === 'loading'}<p class="hint row"><span class="spinner"></span>Making the planet…</p>{/if}
    <Slider
      label="Radius"
      title="From the planet's centre to its sea. The smaller it is, the nearer the horizon and the more it curves away underfoot: a few hundred metres off at 20 km, half a kilometre at 100. Its air is a quarter as deep as its radius"
      value={B.radius}
      min={RANGE.radius[0]}
      max={RANGE.radius[1]}
      step={1}
      digits={0}
      unit=" km"
      reset={D.radius}
      onchange={(v) => app.setBackdrop({ radius: v })}
    />
    <Slider
      label="Sea"
      title="The share of the planet under water: 0 is dry land all over. Wherever the sea reaches, the figures stand on land"
      value={B.sea}
      min={RANGE.sea[0]}
      max={RANGE.sea[1]}
      step={0.05}
      reset={D.sea}
      onchange={(v) => app.setBackdrop({ sea: v })}
    />
    <Slider
      label="Hills"
      title="How high the land stands: hills, and mountains in ranges inland. 0 is flat. Where the figures stand it is always level"
      value={B.relief}
      min={RANGE.relief[0]}
      max={RANGE.relief[1]}
      step={0.05}
      reset={D.relief}
      onchange={(v) => app.setBackdrop({ relief: v })}
    />
    <div class="field">
      <span>Arrangement</span>
      <button class="ghost shuffle" title="Another planet: other continents, and another place to stand" onclick={() => app.setBackdrop({ seed: nextSeed(B.seed) })}>Shuffle</button>
    </div>
    {#if planted.state === 'ready'}<p class="hint">The floor gives way to the planet's own ground. Fly with the right button held and W, A, S, D, E, Q: the higher, the faster, up to orbit and round to the night side. It has no clouds, rain or mist yet.</p>{/if}
  {:else if kit.downloading}
    <p class="hint row">
      <span class="spinner"></span>Downloading {kit.downloadingMature ? 'the grown firs' : 'the plants'}: {progressText(kit.done, kit.total, kit.step)}
      <button class="link" onclick={cancelKit}>Cancel</button>
    </p>
  {:else if needsKit}
    {#if kit.stale}
      <p class="hint">The plants need bringing up to date for this version of the app. What is already downloaded is kept, so it is mostly a matter of seconds.</p>
    {:else}
      <p class="hint">The plants are not part of the app: they are Poly Haven's (free, CC0), about 160 MB to download once.</p>
    {/if}
    {#if kit.error}<p class="hint">The download stopped: {kit.error}. What it fetched is kept.</p>{/if}
    <button class="ghost" onclick={() => downloadKit()} title="Fetch the grass, flowers, ferns, bushes, firs, rocks and ground from polyhaven.com into the app's assets folder">{kit.stale ? 'Update the plants' : 'Download the plants'}</button>
  {:else}
    {#if planted.state === 'loading'}<p class="hint row"><span class="spinner"></span>Planting…</p>{/if}
    <Slider
      label="Hills"
      title="How much the ground rolls, and how high it rises toward the horizon: 0 is flat. Where the figures stand it is always level"
      value={B.relief}
      min={RANGE.relief[0]}
      max={RANGE.relief[1]}
      step={0.05}
      reset={D.relief}
      onchange={(v) => app.setBackdrop({ relief: v })}
    />
    <div class="field">
      <span>Arrangement</span>
      <button class="ghost shuffle" title="Other hills, and other places for every plant" onclick={() => app.setBackdrop({ seed: nextSeed(B.seed) })}>Shuffle</button>
    </div>
    {#if planted.state === 'ready'}<p class="hint">{planted.plants.toLocaleString('en-US')} plants. The floor gives way to the {B.kind}'s own ground.</p>{/if}
  {/if}
</Section>

{#if plantable}
  <Section title="Plants" id="world.plants">
    <Slider
      label="Size"
      title="How far across the thick grass and the flowers or ferns are, round the scene and round wherever the camera stands; beyond it, thinner grass carries on. The trees, the rocks and the hills stay where they are. Thick grass further out costs a little of each frame"
      value={B.size}
      min={RANGE.size[0]}
      max={RANGE.size[1]}
      step={5}
      digits={0}
      unit=" m"
      reset={D.size}
      onchange={(v) => app.setBackdrop({ size: v })}
    />
    <Slider label="Density" title="How thickly it is planted: 1 as designed" value={B.density} min={RANGE.density[0]} max={RANGE.density[1]} step={0.05} unit="×" reset={D.density} onchange={(v) => app.setBackdrop({ density: v })} />
    <Switch
      label="Mature woods"
      title={`Old firs of 14 to 21 m among the young ones of the near woods. Each is millions of triangles: frames in the woods take longer, and the first time they are downloaded from Poly Haven (${MATURE_MB} MB)`}
      checked={B.mature}
      onchange={setMature}
    />
    {#if kit.error && !kit.mature}<p class="hint">The grown firs' download stopped: {kit.error}. What it fetched is kept.</p>{/if}
  </Section>

  <Section title="Air and wind" id="world.air">
    <Slider
      label="Distance haze"
      title="How much the air veils the land with distance, under the sky: the far woods and hills go pale and blue, and the clouds' shadows show in the air. Each metre of the land counts as this many metres of air; 1 is the air as it is, through which a wood a few hundred metres off is as sharp and dark as a near one"
      value={B.air}
      min={RANGE.air[0]}
      max={RANGE.air[1]}
      step={0.5}
      digits={1}
      unit="×"
      reset={D.air}
      oninput={(v) => app.setBackdrop({ air: v })}
    />
    <Slider
      label="Wind"
      title="The trees, saplings and bushes sway in it, gusts rolling across the woods. 20-30 km/h is a breeze in the treetops, 60 a strong wind. The grass stays still"
      value={B.wind}
      min={RANGE.wind[0]}
      max={RANGE.wind[1]}
      step={1}
      digits={0}
      unit=" km/h"
      reset={D.wind}
      oninput={(v) => app.setBackdrop({ wind: v })}
    />
    {#if B.wind > 0}
      <Slider
        label="Wind from"
        title="Where the wind blows from, as the sun's azimuth: the trees lean away from it"
        value={B.windFrom}
        min={-180}
        max={180}
        step={1}
        digits={0}
        unit="°"
        reset={D.windFrom}
        oninput={(v) => app.setBackdrop({ windFrom: v })}
      />
      <p class="hint">While the trees sway the view stays live and the still doesn't refine. Set Wind to 0 for a refined still.</p>
    {/if}
  </Section>
{/if}

<style>
  .kinds {
    margin-bottom: 8px;
  }

  .shuffle {
    justify-self: start;
  }
</style>
