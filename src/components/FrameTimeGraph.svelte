<script lang="ts">
  // The stats overlay's frame-time graph: the renderer's last frames from /frametimes, polled four
  // times a second. A bar is a frame's start to the next one's (what the loop takes, waits and idle
  // pacing included); the line is the GPU time the profiler measured for it, a few frames late. The
  // scale steps up to the slowest frame shown, with lines at 60 and 30 fps.
  import { native } from '../lib/state/native.svelte'
  import { appendFrames, graphScale, GRAPH_FRAMES, type FrameTimes } from '../lib/frameTimes'

  const HEIGHT = 56

  let canvas = $state<HTMLCanvasElement>()
  let interval = $state<number[]>([])
  let gpu = $state<number[]>([])

  $effect(() => {
    if (!native.base) return
    let since: number | null = null
    let stopped = false
    const poll = async () => {
      const t = await fetch(native.url(since === null ? '/frametimes' : `/frametimes?since=${since}`))
        .then((r) => (r.ok ? (r.json() as Promise<FrameTimes>) : null))
        .catch(() => null)
      if (stopped || !t) return
      // a renderer started again counts from 0: its frames replace the old ones
      const restarted = since !== null && t.next < since
      interval = appendFrames(restarted ? [] : interval, t.interval)
      gpu = appendFrames(restarted ? [] : gpu, t.gpu)
      since = t.next
    }
    void poll()
    const timer = setInterval(poll, 250)
    return () => {
      stopped = true
      clearInterval(timer)
    }
  })

  const scale = $derived(graphScale(interval))
  const last = $derived(interval.length ? interval[interval.length - 1] : 0)
  const slowest = $derived(interval.reduce((m, v) => Math.max(m, v), 0))
  const lastGpu = $derived(gpu.length ? gpu[gpu.length - 1] : 0)
  const ms = (v: number) => (v >= 10 ? v.toFixed(1) : v.toFixed(2))

  $effect(() => {
    const c = canvas
    if (!c) return
    const dpr = window.devicePixelRatio || 1
    const w = GRAPH_FRAMES
    c.width = Math.round(w * dpr)
    c.height = Math.round(HEIGHT * dpr)
    const g = c.getContext('2d')
    if (!g) return
    const css = getComputedStyle(c)
    const color = (name: string) => css.getPropertyValue(name).trim()
    g.setTransform(dpr, 0, 0, dpr, 0, 0)
    g.clearRect(0, 0, w, HEIGHT)
    const y = (v: number) => HEIGHT - (Math.min(v, scale) / scale) * HEIGHT
    // frames fill from the right, the newest last
    const x0 = w - interval.length
    g.fillStyle = color('--muted')
    interval.forEach((v, i) => g.fillRect(x0 + i, y(v), 1, HEIGHT - y(v)))
    g.strokeStyle = color('--accent')
    g.lineWidth = 1
    g.beginPath()
    gpu.forEach((v, i) => (i ? g.lineTo(x0 + i + 0.5, y(v)) : g.moveTo(x0 + i + 0.5, y(v))))
    g.stroke()
    g.strokeStyle = color('--warn')
    g.setLineDash([3, 3])
    for (const line of [1000 / 60, 1000 / 30]) {
      if (line >= scale) continue
      g.beginPath()
      g.moveTo(0, Math.round(y(line)) + 0.5)
      g.lineTo(w, Math.round(y(line)) + 0.5)
      g.stroke()
    }
    g.setLineDash([])
  })
</script>

{#if interval.length}
  <div class="graph">
    <div>frame {ms(last)} ms · slowest {ms(slowest)} · <span class="gpu">GPU {ms(lastGpu)} ms</span> · top {ms(scale)}</div>
    <canvas bind:this={canvas} style:width="{GRAPH_FRAMES}px" style:height="{HEIGHT}px"></canvas>
  </div>
{/if}

<style>
  .graph {
    margin-top: 4px;
  }

  canvas {
    display: block;
    margin-top: 2px;
  }

  .gpu {
    color: var(--accent);
  }
</style>
