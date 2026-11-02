<script lang="ts">
  // The viewport's performance stats (the viewport bar's Display, Performance stats): the renderer's /stats, polled
  // twice a second. Frames shown a second and frames dropped are counted here, from the stream's
  // totals; the input latency runs from an /input request's arrival to the encode of the first frame
  // drawn after it (the decode and display in this window add a few ms); CPU and GPU are the
  // renderer's profiler sections, averaged over its recent frames. While the renderer presents
  // natively (`presenting`) nothing is encoded: frames shown and dropped come from its /present.
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import type { PresentStatus } from '../lib/native/presenter'
  import FrameTimeGraph from './FrameTimeGraph.svelte'

  let { presenting = false }: { presenting?: boolean } = $props()

  interface Section {
    name: string
    level: number
    cpu: number
    gpu: number
  }
  interface Stats {
    sent: number
    replaced: number
    skipped: number
    width: number
    height: number
    encodeMs: number
    idle: boolean
    inputMs: number
    inputMsLast: number
    inputSamples: number
    profile: { sections: Section[]; gpuMemoryMB?: number; gpuBudgetMB?: number } | null
  }

  let stats = $state<Stats | null>(null)
  let present = $state<PresentStatus | null>(null)
  let shownFps = $state(0)
  let droppedFps = $state(0)

  $effect(() => {
    if (!native.base) return
    // read here, so the poll starts again when presenting starts or stops
    const local = presenting
    let prev: { at: number; sent: number; dropped: number } | null = null
    let stopped = false
    const json = <T,>(path: string): Promise<T | null> =>
      fetch(native.url(path))
        .then((r) => (r.ok ? r.json() : null))
        .catch(() => null)
    const poll = async () => {
      const [s, p] = await Promise.all([json<Stats>('/stats'), local ? json<PresentStatus>('/present') : null])
      if (stopped || !s) return
      const now = performance.now()
      // frames shown: presented natively, or sent down the stream
      const sent = p ? p.presented : s.sent
      const dropped = p ? p.dropped : s.replaced + s.skipped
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
  const mode = $derived((native.topics.render as { mode?: string } | undefined)?.mode === 'rtx' ? 'RTX' : 'Real-time')
  const triangles = $derived(native.props.reduce((n, p) => n + (p.stats?.triangles ?? 0), 0))
  const ms = (v: number) => (v >= 10 ? v.toFixed(1) : v.toFixed(2))
  const gb = (mb: number) => (mb / 1024).toFixed(1)
</script>

{#if stats}
  <div class="stats" aria-label="Performance stats">
    <div>
      {mode}{#if native.rtxPhase === 'preparing'} · preparing textures{:else if native.rtxPhase === 'refining'} · refining{:else if native.rtxPhase === 'done'} · refined{/if}
      · {stats.idle ? 'idle' : `${shownFps.toFixed(0)} fps`}{#if droppedFps >= 0.5} ({droppedFps.toFixed(0)} dropped/s){/if}
      · {present ? present.width : stats.width}×{present ? present.height : stats.height}{#if triangles} · {triangles.toLocaleString()} tris{/if}
    </div>
    <div>
      {#if frame}GPU {ms(frame.gpu)} ms · CPU {ms(frame.cpu)} ms · {/if}{#if present}input → present {present.inputSamples ? `${present.inputMs.toFixed(0)} ms (last ${present.inputMsLast.toFixed(0)})` : '—'}{:else}encode {ms(stats.encodeMs)} ms
      · input → frame {stats.inputSamples ? `${stats.inputMs.toFixed(0)} ms (last ${stats.inputMsLast.toFixed(0)})` : '—'}{/if}
    </div>
    {#if stats.profile?.gpuBudgetMB}
      <div>GPU memory {gb(stats.profile.gpuMemoryMB ?? 0)} / {gb(stats.profile.gpuBudgetMB)} GB</div>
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
