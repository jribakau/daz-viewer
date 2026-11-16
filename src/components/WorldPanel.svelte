<script lang="ts">
  // The World tab: the land round the scene, out to the horizon, or a small planet under it (the
  // renderer's backdrop). What it is and how its ground lies, what is planted on it, and the air and
  // the wind over it. The floor under the figures, which its own ground takes the place of, is the
  // Light tab's. A planet stands without the plants, bare, and is planted by its climate with them.
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import { cancelKit, checkKit, downloadKit, kit, progressText } from '../lib/native/backdropKit.svelte'
  import { BACKDROP_RANGES as RANGE, MAX_BODIES, needsPlants, nextSeed, planetGotoArgs, planetSpotLabel, readPlanetSpots, usesPlants, viewOfPlace, type PlanetSpot } from '../lib/native/backdrop'
  import { defaultBackdrop as D, defaultBody, type BackdropBody, type BackdropKind, type BodyKind } from '../lib/options'
  import ColorPicker from './ColorPicker.svelte'
  import Icon from './ui/Icon.svelte'
  import Slider from './Slider.svelte'
  import Section from './ui/Section.svelte'
  import Switch from './ui/Switch.svelte'

  const B = $derived(app.backdrop)

  const KINDS: { id: BackdropKind; label: string; title: string }[] = [
    { id: 'none', label: 'None', title: 'Nothing beyond the scene but the environment' },
    { id: 'meadow', label: 'Meadow', title: "Grass and flowers round the scene, bushes and firs beyond, and rolling ground out to wooded hills at the horizon. Its own ground takes the floor's place" },
    { id: 'forest', label: 'Forest', title: "A glade in a fir wood that runs to the horizon: ferns, bushes, mossy rocks, stumps and dead wood on a floor of needles. Its own ground takes the floor's place" },
    { id: 'planet', label: 'Planet', title: "A small world under the scene, with land, sea, rivers, lakes and climate, planted by that climate once the plants are downloaded: stand on it, or fly up until it is seen whole. Its own ground takes the floor's place" },
  ]
  // land is planted with the downloaded plants, and needs them; a planet stands without, bare
  const land = $derived(needsPlants(B.kind))
  const planet = $derived(B.kind === 'planet')
  // whether the plants are there is the app's to know: asked when a backdrop of them is first wanted
  $effect(() => {
    if (usesPlants(B.kind)) void checkKit()
  })
  const planted = $derived(native.backdrop)

  // The bodies in a planet's sky: the list goes to the renderer whole. A radius and a distance run
  // over decades (a rock to a giant, next door to far off), so their sliders are over the exponent.
  const BODY_KINDS: { id: BodyKind; label: string; title: string }[] = [
    { id: 'rock', label: 'Rock', title: 'A moon or a rocky planet: dark plains among bright highlands' },
    { id: 'gas', label: 'Gas', title: 'A gas giant: bands round it' },
  ]
  const setBody = (i: number, patch: Partial<BackdropBody>) => app.setBackdrop({ bodies: B.bodies.map((b, j) => (j === i ? { ...b, ...patch } : b)) })
  const removeBody = (i: number) => app.setBackdrop({ bodies: B.bodies.filter((_, j) => j !== i) })
  // a new one stands a little round from the last, so it isn't hidden behind it
  const addBody = () => app.setBackdrop({ bodies: [...B.bodies, { ...defaultBody, azimuth: ((defaultBody.azimuth + 180 + 50 * B.bodies.length) % 360) - 180 }] })
  const km = (v: number) => (v >= 100 ? v.toFixed(0) : v >= 10 ? v.toFixed(1) : v.toFixed(2))
  const fromKm = (text: string) => Math.log10(parseFloat(text))
  /** How wide it stands in the figures' sky, degrees. */
  const across = (b: BackdropBody) => (2 * Math.asin(Math.min(1, b.radius / b.distance)) * 180) / Math.PI
  // the renderer found no plants in the folder though the app has them listed: they are fetched again
  const needsKit = $derived(land && kit.checked && (!kit.ready || planted.state === 'missing'))
  // the plants are there to plant with: the rest of the tab is about them
  const plantable = $derived(land && !kit.downloading && !needsKit)
  // a planet's: offered, since it stands without them
  const planetNeedsKit = $derived(planet && kit.checked && !kit.ready)
  const planetPlanted = $derived(planet && kit.ready && !kit.downloading)
  // Mature woods' grown firs: fir_tree_01's 14 m variant and its maps (backdrop_kit.rs), fetched the
  // first time they are asked for; the setting changes once they are there
  const MATURE_MB = 160
  async function setMature(on: boolean) {
    if (on && !kit.mature && !(await downloadKit(true))) return
    app.setBackdrop({ mature: on })
  }
  // Go to: the planet's places, asked once it stands and again when it is another planet (a sweep of it
  // for its biomes, under a second); the one picked is kept while the list is the same
  let spots = $state<PlanetSpot[]>([])
  let spotPicked = $state(0)
  let spotsFor = ''
  $effect(() => {
    const key = planet && planted.state === 'ready' ? JSON.stringify([B.planet, B.seed, B.radius, B.sea, B.relief, B.places]) : ''
    if (key === spotsFor) return
    spotsFor = key
    spots = []
    spotPicked = 0
    if (!key) return
    native
      .cmd('planet.places')
      .then((reply) => {
        if (spotsFor === key) spots = readPlanetSpots(reply)
      })
      .catch(() => {})
  })
  function goTo() {
    const p = spots[spotPicked]
    if (p) native.cmd('planet.goto', planetGotoArgs(p), { touch: false }).catch((e) => app.notify(`Go to: ${(e as Error).message ?? e}`, 'warn'))
  }
  // a renderer setting, as the Render tab's are: kept with the app's settings, not the backdrop's
  function setGrassShadows(on: boolean) {
    app.updateSettings({ planetGrassShadows: on })
    native.rtx.applySettings()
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
    {#if native.planets.length}
      <label class="field" title="A planet grown from a seed, or one that was made by hand: its continents, mountain ranges, lakes and plains put where its author wanted them, with the rain, the rivers and everything that grows worked out over that as on any other">
        <span>Planet</span>
        <select class="wide" value={B.planet} onchange={(e) => app.setBackdrop({ planet: e.currentTarget.value })}>
          <option value="">From a seed</option>
          {#each native.planets as p (p.id)}<option value={p.id}>{p.name}</option>{/each}
        </select>
      </label>
    {/if}
    {#if !B.planet}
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
    {/if}
    <Slider
      label="Waves"
      title="How the sea runs: its swell and the ripples on it, 0 a still sea. They shape the sun's glitter on it from above, and under it the bands of light on the sea floor and the shafts in the water"
      value={B.waves}
      min={RANGE.waves[0]}
      max={RANGE.waves[1]}
      step={0.05}
      reset={D.waves}
      onchange={(v) => app.setBackdrop({ waves: v })}
    />
    {#if !B.planet}
    <Slider
      label="Hills"
      title="How high the land stands: hills, and mountains in ranges inland. 0 is flat, with no rivers or lakes. Where the figures stand it is always level"
      value={B.relief}
      min={RANGE.relief[0]}
      max={RANGE.relief[1]}
      step={0.05}
      reset={D.relief}
      onchange={(v) => app.setBackdrop({ relief: v })}
    />
    {/if}
    <Slider
      label="Places"
      title="What people left on it: estates, farms, depots and outposts on level ground, the roads and tracks between them, lamp posts and wrecks along those, ruins and huts alone in the land. 0 is a planet nobody lived on. One place is always a walk from where the figures stand; a place shows from a few kilometres off"
      value={B.places}
      min={RANGE.places[0]}
      max={RANGE.places[1]}
      step={0.1}
      reset={D.places}
      onchange={(v) => app.setBackdrop({ places: v })}
    />
    {#if planted.state === 'ready' && native.places.nearest}
      {@const near = native.places.nearest}
      <div class="field">
        <span>{native.places.settled} places, the nearest{near.name ? `, ${near.name},` : ''} {Math.round(Math.hypot(near.at[0], near.at[2]))} m off</span>
        <button
          class="ghost shuffle"
          title="Moves the view to stand before the place nearest the figures. The roads from it lead to the others"
          onclick={() => native.cmd('camera.goto', { ...viewOfPlace(near), up: [0, 1, 0] }, { touch: false }).catch(() => {})}>Go there</button
        >
      </div>
    {/if}
    {#if spots.length}
      <div class="field">
        <span>Go to</span>
        <select
          class="wide"
          title="Places on the planet: where the figures stand, what its file names (towns, regions, peaks, seas), and the nearest wood, grassland, steppe, desert, tundra, snowfield and beach that it has, with how far each is from the figures"
          value={spotPicked}
          onchange={(e) => (spotPicked = +e.currentTarget.value)}
        >
          {#each spots as p, i (i)}<option value={i}>{planetSpotLabel(p)}</option>{/each}
        </select>
        <button class="ghost shuffle" title="Moves the view there: over it a little and looking north, before a town as Go there stands, or to the figures. While walking in play, the one walking goes" onclick={goTo}>Go</button>
      </div>
    {/if}
    {#if !B.planet}
      <div class="field">
        <span>Arrangement</span>
        <button class="ghost shuffle" title="Another planet: other continents, and another place to stand" onclick={() => app.setBackdrop({ seed: nextSeed(B.seed) })}>Shuffle</button>
      </div>
    {:else}
      <p class="hint">Its size, its sea and its land are the planet's own: {B.radius} km in radius.</p>
    {/if}
    {#if planted.state === 'ready'}
      <button
        class="wide"
        title="The planet from above, north up: its land, seas, rivers, roads and places, and what its planet file puts on it. A click there copies a latitude and longitude, as a planet file writes them"
        onclick={() => (app.mapOpen = true)}><Icon name="map" size={14} />Map</button
      >
    {/if}
    {#if planted.state === 'ready'}<p class="hint">The floor gives way to the planet's own ground. Fly with the right button held and W, A, S, D, E, Q: the higher, the faster, up to orbit and round to the night side. It has no rain or mist yet.</p>{/if}
  {:else if kit.downloading}
    <p class="hint row">
      <span class="spinner"></span>Downloading {kit.downloadingMature ? 'the grown firs' : 'the plants'}: {progressText(kit.done, kit.total, kit.step)}
      <button class="link" onclick={cancelKit}>Cancel</button>
    </p>
  {:else if needsKit}
    {#if kit.stale}
      <p class="hint">The plants need bringing up to date for this version of the app. What is already downloaded is kept: only what is new is fetched.</p>
    {:else}
      <p class="hint">The plants are not part of the app: they are Poly Haven's (free, CC0), about 540 MB to download once.</p>
    {/if}
    {#if kit.error}<p class="hint">The download stopped: {kit.error}. What it fetched is kept.</p>{/if}
    <button class="ghost" onclick={() => downloadKit()} title="Fetch the grass, flowers, ferns, bushes, trees, rocks and ground from polyhaven.com into the app's assets folder">{kit.stale ? 'Update the plants' : 'Download the plants'}</button>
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

{#if B.kind === 'planet'}
  <Section title="Bodies" id="world.bodies">
    <p class="hint">
      Moons and planets in its sky: spheres where they are, lit by the sun. Each has its phase from where the sun stands, goes dark in the planet's shadow, and darkens the
      ground when it passes before the sun. You can fly to one.
    </p>
    {#each B.bodies as body, i (i)}
      <div class="field">
        <span>{body.kind === 'gas' ? 'Giant' : 'Moon'} {i + 1}, {across(body).toFixed(1)}° across</span>
        <button class="link" title="Take it out of the sky" onclick={() => removeBody(i)}>Remove</button>
      </div>
      <div class="seg" role="group" aria-label="Made of">
        {#each BODY_KINDS as k (k.id)}
          <button class:on={body.kind === k.id} aria-pressed={body.kind === k.id} title={k.title} onclick={() => setBody(i, { kind: k.id })}>{k.label}</button>
        {/each}
      </div>
      <Slider
        label="Radius"
        title="From its centre to its surface"
        value={Math.log10(body.radius)}
        min={-1}
        max={3.3}
        step={0.01}
        unit=" km"
        format={(v) => km(10 ** v)}
        parse={fromKm}
        reset={Math.log10(defaultBody.radius)}
        oninput={(v) => setBody(i, { radius: 10 ** v })}
      />
      <Slider
        label="Distance"
        title="From the figures to its centre. Never nearer than twice its radius"
        value={Math.log10(body.distance)}
        min={1}
        max={6}
        step={0.01}
        unit=" km"
        format={(v) => km(10 ** v)}
        parse={fromKm}
        reset={Math.log10(defaultBody.distance)}
        oninput={(v) => setBody(i, { distance: 10 ** v })}
      />
      <Slider
        label="Azimuth"
        unit="°"
        title="Where the figures see it, round them: 0 in front, 90 on their left, as the sun's"
        value={body.azimuth}
        min={-180}
        max={180}
        step={1}
        digits={0}
        reset={defaultBody.azimuth}
        oninput={(v) => setBody(i, { azimuth: v })}
      />
      <Slider
        label="Elevation"
        unit="°"
        title="How high the figures see it above the horizon; below it, it is on the planet's other side"
        value={body.elevation}
        min={-90}
        max={90}
        step={1}
        digits={0}
        reset={defaultBody.elevation}
        oninput={(v) => setBody(i, { elevation: v })}
      />
      <ColorPicker label="Colour" value={body.color} reset={defaultBody.color} oninput={(c) => setBody(i, { color: c })} />
    {/each}
    {#if B.bodies.length < MAX_BODIES}
      <button class="ghost" title="Another moon, to make your own" onclick={addBody}>Add a body</button>
    {:else}
      <p class="hint">A sky holds {MAX_BODIES} bodies.</p>
    {/if}
  </Section>
{/if}

{#snippet wind(title: string, fromTitle: string, live: string)}
  <Slider label="Wind" {title} value={B.wind} min={RANGE.wind[0]} max={RANGE.wind[1]} step={1} digits={0} unit=" km/h" reset={D.wind} oninput={(v) => app.setBackdrop({ wind: v })} />
  {#if B.wind > 0}
    <Slider label="Wind from" title={fromTitle} value={B.windFrom} min={-180} max={180} step={1} digits={0} unit="°" reset={D.windFrom} oninput={(v) => app.setBackdrop({ windFrom: v })} />
    <p class="hint">{live}</p>
  {/if}
{/snippet}

{#if planet}
  <Section title="Plants" id="world.plants">
    {#if kit.downloading}
      <p class="hint row">
        <span class="spinner"></span>Downloading the plants: {progressText(kit.done, kit.total, kit.step)}
        <button class="link" onclick={cancelKit}>Cancel</button>
      </p>
    {:else if planetNeedsKit}
      {#if kit.stale}
        <p class="hint">The planet is bare: the plants need bringing up to date for this version of the app. What is already downloaded is kept: only what is new is fetched.</p>
      {:else}
        <p class="hint">The planet is bare. Its plants are not part of the app: they are Poly Haven's (free, CC0), about 540 MB to download once. With them its climate plants it: fir and pine woods where it is wet, grass and leafy trees, a dry steppe of bushes, lone pines and thorn trees, quiver trees, succulents and boulders in the desert, stones and low bushes in the cold. Its ground takes its grain from them too: soil, needles, rock, sand, snow, dry earth, stones and pebbles.</p>
      {/if}
      {#if kit.error}<p class="hint">The download stopped: {kit.error}. What it fetched is kept.</p>{/if}
      <button class="ghost" onclick={() => downloadKit()} title="Fetch the grass, flowers, ferns, bushes, trees, rocks and ground from polyhaven.com into the app's assets folder">{kit.stale ? 'Update the plants' : 'Download the plants'}</button>
    {:else if planetPlanted}
      <Slider
        label="Size"
        title="How far across the thick grass and the flowers or ferns are, round the figures and round wherever the camera stands; beyond it, thinner grass carries on for a hundred metres or so. Trees, bushes and rocks stand wherever the camera goes"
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
        label="Grass shadows"
        title="The grass's blades shade each other in the sun, darker low in a meadow. Off: they cast no shadows, and a meadow draws faster; the trees' shadows still fall on the grass, and light bouncing between the blades still shades it some"
        checked={app.settings.planetGrassShadows}
        onchange={setGrassShadows}
      />
      {#if planted.state === 'ready' && planted.plants > 0}<p class="hint">{planted.plants.toLocaleString('en-US')} plants round the camera, by the climate there. From far off a wood is the colour of its ground. Nothing sways in the wind yet.</p>{/if}
    {/if}
  </Section>
{/if}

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
    {@render wind(
      "The trees, saplings and bushes sway in it, gusts rolling across the woods, and the waves of water on the ground travel downwind. 20-30 km/h is a breeze in the treetops, 60 a strong wind. The grass stays still",
      "Where the wind blows from, as the sun's azimuth: the trees lean away from it",
      "While the trees sway the view stays live and the still doesn't refine. Set Wind to 0 for a refined still.",
    )}
  </Section>
{/if}

{#if planet}
  <Section title="Wind" id="world.wind">
    {@render wind(
      "The sea's waves and the lakes' travel in it, each at the speed its length gives it: on or off, the wind's strength doesn't change them (Waves does). Nothing on the land sways yet",
      "Where the wind blows from where the figures stand, as the sun's azimuth: the waves there go the other way",
      "While the water moves the view stays live and the still doesn't refine. Set Wind to 0 for a refined still.",
    )}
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
