<script lang="ts">
  // The clips of the glTF and GLB models in the scene (the "animation" topic), each with the prop it
  // moves, and playback of them: one clip plays at a time.
  import { native } from '../lib/state/native.svelte'
  import { app } from '../lib/state/app.svelte'
  import Slider from './Slider.svelte'
  import { frameBatch } from '../lib/frameBatch'

  interface Anim {
    clips?: Record<string, { name: string; duration: number; order: number; prop?: string | null }>
    current?: number
    playing?: boolean
    time?: number
    speed?: number
    loop?: boolean
  }
  const anim = $derived((native.topics.animation as Anim | undefined) ?? {})
  const clips = $derived(
    Object.entries(anim.clips ?? {})
      .map(([id, c]) => ({ id: Number(id), ...c }))
      .sort((a, b) => a.order - b.order),
  )
  const clip = $derived(clips.find((c) => c.id === anim.current) ?? null)
  // with clips of several props, each says whose it is
  const owners = $derived(new Set(clips.map((c) => c.prop ?? null)).size > 1)
  const send = (cmd: string, args: Record<string, unknown> = {}) => native.cmd(`anim.${cmd}`, args).catch((e) => app.notify(String((e as Error).message ?? e), 'warn'))
  // the scrubber and the speed move faster than frames: the newest of each goes once per frame,
  // not one ordered command per event piling up behind the pointer
  const sliding = frameBatch<Record<string, unknown>>((latest) => {
    for (const [cmd, args] of latest) void send(cmd, args)
  })
  $effect(() => () => sliding.flush())
</script>

{#if !clips.length}
  <div class="empty">Nothing in the scene has animations.</div>
{:else}
  <div class="section">
    <h3>Clips</h3>
    <ul>
      {#each clips as c (c.id)}
        <li>
          <button class="ghost" class:on={anim.current === c.id} onclick={() => send('select', { clip: c.id, play: true })}>
            <span>{c.name}{#if owners && c.prop}<small class="muted"> · {native.prop(c.prop)?.name ?? ''}</small>{/if}</span><span class="muted">{c.duration.toFixed(2)} s</span>
          </button>
        </li>
      {/each}
    </ul>
  </div>
  <div class="section">
    <h3>Playback</h3>
    <div class="row">
      <button onclick={() => send(anim.playing ? 'pause' : 'play')}>{anim.playing ? 'Pause' : 'Play'}</button>
      <button onclick={() => send('stop')}>Rest pose</button>
      <label class="row muted"><input type="checkbox" checked={anim.loop ?? true} onchange={(e) => send('loop', { loop: e.currentTarget.checked })} /> Loop</label>
    </div>
    {#if clip}
      <Slider label="Time" value={anim.time ?? 0} max={clip.duration} step={0.001} unit=" s" reset={0} oninput={(v) => sliding.push('seek', { time: v })} />
    {/if}
    <Slider label="Speed" value={anim.speed ?? 1} min={0.1} max={2} step={0.05} unit="×" reset={1} oninput={(v) => sliding.push('speed', { speed: v })} />
    <p class="muted small">Pause on a frame, then switch to RTX to render that pose.</p>
  </div>
{/if}

<style>
  ul {
    list-style: none;
    margin: 0;
    padding: 0;
  }

  li button {
    width: 100%;
    display: flex;
    justify-content: space-between;
    text-align: left;
  }

  li button.on {
    background: rgb(77 163 255 / 0.15);
  }

  .small {
    font-size: 11px;
  }
</style>
