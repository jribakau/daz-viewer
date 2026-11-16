<script lang="ts">
  // The viewport's performance stats (the viewport bar's Display, Performance stats): the renderer's /stats and
  // /present, polled twice a second. Frames shown a second and frames dropped are counted here, from the frames
  // it presented into the window; the input latency runs from an /input request's arrival to the Present() of
  // the first frame drawn after it (the refresh and the compositor add to it); CPU and GPU are the renderer's
  // profiler sections, averaged over its recent frames. Triangles are what the frame traces: everything shown (the
  // backdrop's ground, plants and places as well as the props), a copy's each time, and the meshes' each once.
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import type { PresentStatus } from '../lib/native/presenter'
  import FrameTimeGraph from './FrameTimeGraph.svelte'

  interface Section {
    name: string
    level: number
    cpu: number
    gpu: number
  }
  interface Stats {
    width: number
    height: number
    idle: boolean
    profile: {
      sections: Section[]
      gpuMemoryMB?: number
      gpuBudgetMB?: number
      traced?: { instances: number; triangles: number; unique: number }
    } | null
  }

  let stats = $state<Stats | null>(null)
  let present = $state<PresentStatus | null>(null)
  let shownFps = $state(0)
  let droppedFps = $state(0)

  $effect(() => {
    if (!native.base) return
    let prev: { at: number; sent: number; dropped: number } | null = null
    let stopped = false
    const json = <T,>(path: string): Promise<T | null> =>
      fetch(native.url(path))
        .then((r) => (r.ok ? r.json() : null))
        .catch(() => null)
    const poll = async () => {
      const [s, p] = await Promise.all([json<Stats>('/stats'), json<PresentStatus>('/present')])
      if (stopped || !s) return
      const now = performance.now()
      const sent = p?.presented ?? 0
      const dropped = p?.dropped ?? 0
      if (prev && now > prev.at) {
        shownFps = ((sent - prev.sent) * 1000) / (now - prev.at)
        droppedFps = ((dropped - prev.dropped) * 1000) / (now - prev.at)
      }
      prev = { at: now, sent, dropped }
      stats = s
      present = p
    }
    void poll()
    const timer = setInterval(poll, 500)
    return () => {
      stopped = true
      clearInterval(timer)
    }
  })

  const sections = $derived((stats?.profile?.sections ?? []).filter((s) => s.level <= 3))
  const frame = $derived(sections.find((s) => s.level === 0))
  const traced = $derived(stats?.profile?.traced)
  const ms = (v: number) => (v >= 10 ? v.toFixed(1) : v.toFixed(2))
  const gb = (mb: number) => (mb / 1024).toFixed(1)
</script>

{#if stats}
  <div class="stats" aria-label="Performance stats">
    <div>
      RTX{#if native.rtxPhase === 'preparing'} · preparing textures{:else if native.rtxPhase === 'refining'} · refining{:else if native.rtxPhase === 'done'} · refined{/if}
      · {stats.idle ? 'idle' : `${shownFps.toFixed(0)} fps`}{#if droppedFps >= 0.5} ({droppedFps.toFixed(0)} dropped/s){/if}
      · {present ? present.width : stats.width}×{present ? present.height : stats.height}
    </div>
    <div>
      {#if frame}GPU {ms(frame.gpu)} ms · CPU {ms(frame.cpu)} ms · {/if}input → present {present?.inputSamples ? `${present.inputMs.toFixed(0)} ms (last ${present.inputMsLast.toFixed(0)})` : '—'}
    </div>
    {#if stats.profile?.gpuBudgetMB}
      <div>GPU memory {gb(stats.profile.gpuMemoryMB ?? 0)} / {gb(stats.profile.gpuBudgetMB)} GB</div>
    {/if}
    {#if traced}
      <div>
        {traced.triangles.toLocaleString()} tris{#if traced.unique !== traced.triangles} ({traced.unique.toLocaleString()} unique){/if}
        · {traced.instances.toLocaleString()} instances
      </div>
    {/if}
    <FrameTimeGraph />
    {#if app.settings.view.statsFunctions && sections.length > 1}
      <table>
        <thead><tr><th></th><th>CPU ms</th><th>GPU ms</th></tr></thead>
        <tbody>
          {#each sections as s, i (i)}
            {#if s.level > 0}
              <tr><td style:padding-left="{(s.level - 1) * 10}px">{s.name}</td><td>{ms(s.cpu)}</td><td>{ms(s.gpu)}</td></tr>
            {/if}
          {/each}
        </tbody>
      </table>
    {/if}
  </div>
{/if}

<style>
  .stats {
    position: absolute;
    right: 10px;
    bottom: 10px;
    max-width: calc(100% - 20px);
    padding: 7px 10px;
    border-radius: var(--radius-lg);
    background: var(--glass);
    border: 1px solid var(--glass-line);
    backdrop-filter: blur(10px);
    color: var(--text);
    font: 11px/1.45 var(--mono);
    pointer-events: none;
    white-space: nowrap;
    overflow: hidden;
  }

  table {
    margin-top: 4px;
    border-collapse: collapse;
  }

  th {
    font-weight: normal;
    opacity: 0.6;
    text-align: right;
  }

  td {
    padding: 0 0 0 12px;
    text-align: right;
  }

  td:first-child {
    text-align: left;
    padding-left: 0;
    max-width: 260px;
    overflow: hidden;
    text-overflow: ellipsis;
  }
</style>
