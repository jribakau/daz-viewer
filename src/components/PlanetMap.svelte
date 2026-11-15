<script lang="ts">
  // The planet's map (World › Planet › Map): the planet as an author reads it, north up, in a window of
  // latitude and longitude the renderer draws (planet.map: the ground in its own colours, shaded, the
  // sea by its depth, lakes, rivers and roads), with what stands on it and what its file says of it
  // drawn over: a grid of latitude and longitude, the features and the regions as the ground they
  // reach, the places (by name where the file gives one), and where the figures stand. Drag to move
  // round, the wheel to come nearer; a click copies the latitude and longitude there as a planet file
  // writes them. Each view is drawn again a moment after it stops changing; until then the last
  // image is stretched to it.
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import { trapFocus } from '../lib/trapFocus'
  import Icon from './ui/Icon.svelte'
  import {
    centreOf,
    distanceFromLineKm,
    formatLatLon,
    gridStep,
    latLonAt,
    outline,
    panBy,
    square,
    viewAround,
    wholePlanet,
    zoomAt,
    type LatLon,
    type MapView,
    type PlanetMap,
  } from '../lib/native/planetMap'

  const RAD = Math.PI / 180

  let w = $state(0)
  let h = $state(0)
  let view = $state<MapView | null>(null)
  let shown = $state<{ view: MapView; url: string } | null>(null)
  let data = $state<PlanetMap | null>(null)
  let error = $state<string | null>(null)
  let loading = $state(false)
  const layers = $state({ grid: true, features: true, regions: true, places: true, rivers: true, roads: true })
  const LAYERS: { key: keyof typeof layers; label: string; hint: string }[] = [
    { key: 'grid', label: 'Grid', hint: 'Lines of latitude and longitude' },
    { key: 'features', label: 'Features', hint: 'What the planet file puts on its land: land, seas, ranges, peaks, basins, plains, each as far as it reaches' },
    { key: 'regions', label: 'Regions', hint: 'Where the planet file says people lived more or less: green more, orange fewer, red none' },
    { key: 'places', label: 'Places', hint: 'The places a road leads to; those the planet file names, by name' },
    { key: 'rivers', label: 'Rivers', hint: 'Rivers, drawn a pixel wide at the least' },
    { key: 'roads', label: 'Roads', hint: 'Roads and tracks, drawn a pixel wide at the least' },
  ]
  let hover = $state<LatLon | null>(null)

  const B = $derived(app.backdrop)
  const title = $derived(B.planet ? (native.planets.find((p) => p.id === B.planet)?.name ?? B.planet) : `Seed ${B.seed}`)
  const radius = $derived(data?.radius ?? B.radius)
  // the nearest: five metres a pixel
  const least = $derived(h > 0 ? ((5 * h) / (radius * 1000)) / RAD : 0.01)
  const tall = $derived(view ? view.north - view.south : 180)
  const degreesAPixel = $derived(h > 0 ? tall / h : 1)
  const metresAPixel = $derived(degreesAPixel * RAD * radius * 1000)

  // the first view once the map's size is known, and the same ground kept as it is resized
  let sized = { w: 0, h: 0 }
  $effect(() => {
    if (w <= 0 || h <= 0) return
    if (!view) view = wholePlanet(w, h)
    else if (sized.w !== w || sized.h !== h) view = viewAround(centreOf(view), view.north - view.south, w, h)
    sized = { w, h }
  })

  // the image of the view, a moment after it last changed; an answer to an older one is dropped
  let asked = 0
  $effect(() => {
    const v = view
    const rivers = layers.rivers
    const roads = layers.roads
    if (!v || w <= 0 || h <= 0) return
    const n = ++asked
    const timer = setTimeout(async () => {
      loading = true
      // as fine as the screen's pixels, up to 2400 across (a few hundred milliseconds of the renderer's)
      const scale = Math.min(window.devicePixelRatio || 1, 2400 / w)
      try {
        const map = await native.cmd<PlanetMap>(
          'planet.map',
          { ...v, width: Math.max(16, Math.round(w * scale)), height: Math.max(16, Math.round(h * scale)), rivers, roads },
          { touch: false },
        )
        if (n !== asked) return
        data = map
        shown = { view: v, url: `data:image/png;base64,${map.image}` }
        error = null
      } catch (e) {
        if (n === asked) error = (e as Error).message
      } finally {
        if (n === asked) loading = false
      }
    }, 120)
    return () => clearTimeout(timer)
  })

  // where the last image lies in this view
  const imageRect = $derived.by(() => {
    if (!shown || !view) return null
    const s = shown.view
    const span = view.east - view.west
    const shift = 360 * Math.round((view.west + view.east - s.west - s.east) / 720)
    return {
      left: ((s.west + shift - view.west) / span) * w,
      top: ((view.north - s.north) / tall) * h,
      width: ((s.east - s.west) / span) * w,
      height: ((s.north - s.south) / tall) * h,
    }
  })

  // a latitude and longitude in the view, its longitude moved by `turn` whole turns (no taking round:
  // a ring's points run on, and is drawn once a turn either side as well)
  const px = (at: LatLon, turn = 0): [number, number] =>
    view ? [((at[1] + 360 * turn - view.west) / (view.east - view.west)) * w, ((view.north - at[0]) / tall) * h] : [0, 0]
  const nearestTurn = (lon: number) => (view ? Math.round(((view.west + view.east) / 2 - lon) / 360) : 0)
  const at = (p: LatLon): [number, number] => px(p, nearestTurn(p[1]))

  function ringPaths(ring: LatLon[]): string[] {
    if (!view || ring.length < 3) return []
    const lons = ring.map((p) => p[1])
    const lo = Math.min(...lons)
    const hi = Math.max(...lons)
    const out: string[] = []
    for (let turn = -1; turn <= 1; turn++)
      if (hi + 360 * turn >= view.west && lo + 360 * turn <= view.east)
        out.push(ring.map((p, k) => `${k ? 'L' : 'M'}${px(p, turn).map((x) => x.toFixed(1)).join(' ')}`).join('') + 'Z')
    return out
  }

  const KIND_COLOUR: Record<string, string> = {
    land: '#d9c58a',
    sea: '#5fb2e8',
    range: '#c9b8a4',
    peak: '#f0e2cf',
    basin: '#7cc3e0',
    plain: '#a8d07a',
  }
  const regionColour = (amount: number) => (amount < 0.35 ? '#ff7a50' : amount < 1 ? '#e0a347' : amount > 1 ? '#57c27a' : '#bdbdbd')

  const features = $derived(
    data && layers.features
      ? data.features.map((f) => ({ ...f, paths: ringPaths(outline(f.from, f.to, f.width, radius)), label: at(midOf(f.from, f.to)) }))
      : [],
  )
  const regions = $derived(
    data && layers.regions
      ? data.regions.map((r) => ({ ...r, paths: ringPaths(outline(r.from, r.to, r.width, radius)), label: at(midOf(r.from, r.to)) }))
      : [],
  )
  function midOf(a: LatLon, b: LatLon): LatLon {
    const lon = b[1] + 360 * Math.round((a[1] - b[1]) / 360)
    return [(a[0] + b[0]) / 2, (a[1] + lon) / 2]
  }

  const grid = $derived.by(() => {
    if (!view || !layers.grid) return { lats: [] as number[], lons: [] as number[], step: 0 }
    const step = gridStep(tall)
    const lats: number[] = []
    for (let l = Math.ceil(view.south / step) * step; l <= view.north + 1e-9; l += step) lats.push(+l.toFixed(6))
    const lons: number[] = []
    // (as far apart on the screen as the latitude's, near enough)
    const lonStep = gridStep(((view.east - view.west) * h) / Math.max(w, 1))
    for (let l = Math.ceil(view.west / lonStep) * lonStep; l <= view.east + 1e-9; l += lonStep) lons.push(+l.toFixed(6))
    return { lats, lons, step }
  })
  const degrees = (x: number) => `${+(((x + 540) % 360) - 180).toFixed(4)}°`

  // what is under the pointer
  const under = $derived(
    hover && data ? data.regions.filter((r) => distanceFromLineKm(hover!, r.from, r.to, radius) < r.width).map((r) => r.name || 'a region') : [],
  )

  // moving round
  let drag: { x: number; y: number; view: MapView; moved: boolean } | null = null
  const local = (e: PointerEvent | WheelEvent) => {
    const r = (e.currentTarget as HTMLElement).getBoundingClientRect()
    return [e.clientX - r.left, e.clientY - r.top] as const
  }
  function down(e: PointerEvent) {
    if (!view || e.button !== 0) return
    const [x, y] = local(e)
    drag = { x, y, view, moved: false }
    ;(e.currentTarget as HTMLElement).setPointerCapture(e.pointerId)
  }
  function move(e: PointerEvent) {
    if (!view) return
    const [x, y] = local(e)
    hover = latLonAt(view, w, h, x, y)
    if (!drag) return
    const dx = x - drag.x
    const dy = y - drag.y
    if (Math.abs(dx) + Math.abs(dy) > 3) drag.moved = true
    if (drag.moved) view = panBy(drag.view, w, h, dx, dy)
  }
  async function up(e: PointerEvent) {
    if (!drag || !view) return
    const moved = drag.moved
    drag = null
    if (moved) {
      view = square(view, w, h)
      return
    }
    const [x, y] = local(e)
    const text = formatLatLon(latLonAt(view, w, h, x, y), degreesAPixel)
    try {
      await navigator.clipboard.writeText(text)
      app.notify(`Copied ${text}: a planet file's place`, 'info', 2500)
    } catch {
      app.notify(`${text} (the clipboard was refused)`, 'warn', 4000)
    }
  }
  function wheel(e: WheelEvent) {
    if (!view) return
    e.preventDefault()
    const [x, y] = local(e)
    view = zoomAt(view, w, h, x, y, Math.exp(e.deltaY * 0.0015), least)
  }
  const zoomBy = (factor: number) => view && (view = zoomAt(view, w, h, w / 2, h / 2, factor, least))
  const showWhole = () => (view = wholePlanet(w, h))
  const showFigures = () => data && (view = viewAround(data.site, (40 / radius) / RAD, w, h))

  const close = () => (app.mapOpen = false)
  function onKey(e: KeyboardEvent) {
    if (e.key === 'Escape') close()
  }
  const km = (m: number) => (m >= 1000 ? `${(m / 1000).toFixed(m >= 10000 ? 0 : 1)} km` : `${Math.round(m)} m`)
</script>

<svelte:window onkeydown={onKey} />

<div class="backdrop" role="presentation" onclick={(e) => e.target === e.currentTarget && close()}>
  <div class="panel" role="dialog" aria-modal="true" aria-label={`Map of ${title}`} tabindex="-1" use:trapFocus={{ initial: 'button.close' }}>
    <header class="row">
      <span class="badge-icon"><Icon name="map" size={16} /></span>
      <h2>{title}</h2>
      <span class="muted">{radius} km in radius</span>
      <div class="grow"></div>
      <div class="chips" role="group" aria-label="What the map shows">
        {#each LAYERS as l (l.key)}
          <button class:on={layers[l.key]} title={l.hint} aria-pressed={layers[l.key]} onclick={() => (layers[l.key] = !layers[l.key])}>{l.label}</button>
        {/each}
      </div>
      <button class="ghost close icon" onclick={close} aria-label="Close" title="Close (Esc)"><Icon name="close" size={15} /></button>
    </header>

    <div class="map" bind:clientWidth={w} bind:clientHeight={h} onpointerdown={down} onpointermove={move} onpointerup={up} onpointerleave={() => (hover = null)} onwheel={wheel} role="application" aria-label="The map: drag to move, the wheel to come nearer, a click copies the latitude and longitude">
      {#if shown && imageRect}
        <img src={shown.url} alt="" draggable="false" style:left="{imageRect.left}px" style:top="{imageRect.top}px" style:width="{imageRect.width}px" style:height="{imageRect.height}px" />
      {/if}
      {#if view && w > 0}
        <svg width={w} height={h} viewBox="0 0 {w} {h}" aria-hidden="true">
          {#each grid.lats as lat (lat)}
            {@const y = ((view.north - lat) / tall) * h}
            <line class="grid" x1="0" x2={w} y1={y} y2={y} class:equator={lat === 0} />
            <text class="gridlabel" x="4" y={y - 3}>{+lat.toFixed(4)}°</text>
          {/each}
          {#each grid.lons as lon (lon)}
            {@const x = ((lon - view.west) / (view.east - view.west)) * w}
            <line class="grid" x1={x} x2={x} y1="0" y2={h} />
            <text class="gridlabel" x={x + 3} y="12">{degrees(lon)}</text>
          {/each}
          {#each features as f, i (i)}
            {#each f.paths as d, k (k)}<path class="feature" {d} style:stroke={KIND_COLOUR[f.kind] ?? '#ccc'} />{/each}
            <text class="label feature" x={f.label[0]} y={f.label[1]} style:fill={KIND_COLOUR[f.kind] ?? '#ccc'}>{f.name || f.kind}</text>
          {/each}
          {#each regions as r, i (i)}
            {#each r.paths as d, k (k)}<path class="region" {d} style:stroke={regionColour(r.amount)} style:fill={regionColour(r.amount)} />{/each}
            <text class="label" x={r.label[0]} y={r.label[1] + 14} style:fill={regionColour(r.amount)}>{r.name || 'a region'} ×{r.amount}</text>
          {/each}
          {#if data && layers.places}
            {#each data.places as p, i (i)}
              {@const q = at(p.at)}
              {#if q[0] >= -10 && q[0] <= w + 10 && q[1] >= -10 && q[1] <= h + 10}
                <circle class="place" class:named={!!p.name} cx={q[0]} cy={q[1]} r={p.name ? 4 : 2.5}><title>{p.name ? `${p.name}, a ${p.kind}` : `a ${p.kind}`}</title></circle>
                {#if p.name}<text class="label place" x={q[0] + 7} y={q[1] + 4}>{p.name}</text>{/if}
              {/if}
            {/each}
          {/if}
          {#if data}
            {@const s = at(data.site)}
            <g class="site" transform="translate({s[0]} {s[1]})">
              <circle r="7" />
              <path d="M-11 0h-5M11 0h5M0 -11v-5M0 11v5" />
            </g>
            <text class="label site" x={s[0] + 12} y={s[1] - 9}>The figures</text>
          {/if}
        </svg>
      {/if}
      {#if !shown}<p class="state">{error ?? 'Drawing the map…'}</p>{/if}
      <div class="zoom">
        <button class="icon" onclick={() => zoomBy(0.5)} title="Nearer" aria-label="Nearer"><Icon name="plus" size={14} /></button>
        <button class="icon" onclick={() => zoomBy(2)} title="Further" aria-label="Further"><span class="minus">−</span></button>
      </div>
    </div>

    <footer class="row">
      <button onclick={showWhole} title="The whole planet, once round">Whole planet</button>
      <button onclick={showFigures} disabled={!data} title="Forty kilometres round where the figures stand">Round the figures</button>
      {#if loading}<span class="spinner"></span>{/if}
      {#if error && shown}<span class="error-text" title={error}>{error}</span>{/if}
      <div class="grow"></div>
      {#if hover}
        <span class="readout">{formatLatLon(hover, degreesAPixel)}{under.length ? ` · in ${under.join(', ')}` : ''}</span>
      {:else}
        <span class="muted">Drag to move, the wheel to come nearer; a click copies the latitude and longitude</span>
      {/if}
      <span class="muted">{km(metresAPixel)} a pixel</span>
    </footer>
    {#if data?.unplaced.length}
      <p class="unplaced">{#each data.unplaced as u (u)}<span>The file's place {u}</span>{/each}</p>
    {/if}
  </div>
</div>

<style>
  .backdrop {
    z-index: 40;
  }

  .panel {
    display: flex;
    flex-direction: column;
    width: 94vw;
    height: 90vh;
    background: var(--panel);
    border: 1px solid var(--line-2);
    border-radius: 14px;
    overflow: hidden;
    box-shadow: var(--shadow-2);
    animation: rise-in 0.16s var(--ease);
  }

  .panel:focus {
    outline: none;
  }

  header,
  footer {
    gap: 10px;
    padding: 9px 12px 9px 16px;
  }

  header {
    border-bottom: 1px solid var(--line);
  }

  footer {
    border-top: 1px solid var(--line);
    font-size: 12px;
  }

  h2 {
    font-size: 14px;
    margin: 0;
  }

  .badge-icon {
    display: grid;
    place-items: center;
    width: 28px;
    height: 28px;
    border-radius: 8px;
    background: var(--panel-3);
  }

  .map {
    position: relative;
    flex: 1;
    min-height: 0;
    overflow: hidden;
    background: #10202e;
    cursor: crosshair;
    touch-action: none;
    user-select: none;
  }

  .map img {
    position: absolute;
    image-rendering: auto;
    pointer-events: none;
  }

  .map svg {
    position: absolute;
    inset: 0;
    pointer-events: none;
  }

  .grid {
    stroke: rgb(255 255 255 / 0.16);
    stroke-width: 1;
  }

  .grid.equator {
    stroke: rgb(255 255 255 / 0.3);
  }

  .gridlabel {
    fill: rgb(255 255 255 / 0.55);
    font-size: 10px;
  }

  .feature {
    fill: none;
    stroke-width: 1.2;
    stroke-dasharray: 5 4;
    opacity: 0.85;
  }

  .region {
    stroke-width: 1.6;
    fill-opacity: 0.1;
  }

  .label {
    font-size: 11px;
    font-weight: 600;
    paint-order: stroke;
    stroke: rgb(0 0 0 / 0.75);
    stroke-width: 3px;
    text-anchor: middle;
  }

  .label.place,
  .label.site {
    text-anchor: start;
    fill: #fff;
  }

  .place {
    fill: #f2f2f2;
    stroke: rgb(0 0 0 / 0.7);
    stroke-width: 1;
  }

  .place.named {
    fill: #ffd56a;
  }

  .site circle,
  .site path {
    fill: none;
    stroke: var(--accent-text);
    stroke-width: 2;
  }

  .state {
    position: absolute;
    inset: 0;
    display: grid;
    place-items: center;
    margin: 0;
    color: var(--muted);
  }

  .zoom {
    position: absolute;
    right: 10px;
    bottom: 10px;
    display: flex;
    flex-direction: column;
    gap: 4px;
  }

  .zoom button {
    width: 28px;
    height: 28px;
    background: var(--glass);
  }

  .minus {
    font-size: 16px;
    line-height: 1;
  }

  .readout {
    font-family: var(--mono);
  }

  .error-text {
    color: var(--error);
    max-width: 40ch;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .unplaced {
    display: flex;
    flex-direction: column;
    gap: 2px;
    margin: 0;
    padding: 6px 16px 9px;
    color: var(--warn);
    font-size: 12px;
  }
</style>
