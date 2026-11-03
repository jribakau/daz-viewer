<script lang="ts">
  // The clips of the glTF and GLB models in the scene (the "animation" topic), each with the prop it
  // moves, and playback of them: one clip plays at a time.
  import { native } from '../lib/state/native.svelte'
  import { app } from '../lib/state/app.svelte'
  import Slider from './Slider.svelte'
  import { frameBatch } from '../lib/frameBatch'
  import Section from './ui/Section.svelte'
  import Switch from './ui/Switch.svelte'
  import Icon from './ui/Icon.svelte'

  interface Anim {
    clips?: Record<string, { name: string; duration: number; order: number; prop?: string | null }>
    current?: number | null
    playing?: boolean
    time?: number
    speed?: number
    loop?: boolean
  }
  const anim = $derived((native.topics.get('animation') as Anim | undefined) ?? {})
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
    return Promise.all([...latest].map(([cmd, args]) => send(cmd, args)))
  })
  $effect(() => () => sliding.flush())
</script>

{#if !clips.length}
  <div class="empty">Nothing in the scene has animations.</div>
{:else}
  <Section title="Clips" id="anim.clips" count={clips.length}>
    <ul>
      {#each clips as c (c.id)}
        <li>
          <button class:on={anim.current === c.id} aria-pressed={anim.current === c.id} onclick={() => send('select', { clip: c.id, play: true })}>
            <Icon name={anim.current === c.id && anim.playing ? 'pause' : 'play'} size={12} />
            <span class="clip">{c.name}{#if owners && c.prop}<small class="muted"> · {native.prop(c.prop)?.name ?? ''}</small>{/if}</span>
            <span class="len muted">{c.duration.toFixed(2)} s</span>
          </button>
        </li>
      {/each}
    </ul>
  </Section>
  <Section title="Playback" id="anim.playback">
    <div class="transport">
      <button class="play" class:primary={!anim.playing} onclick={() => send(anim.playing ? 'pause' : 'play')} aria-label={anim.playing ? 'Pause' : 'Play'}>
        <Icon name={anim.playing ? 'pause' : 'play'} size={14} />{anim.playing ? 'Pause' : 'Play'}
      </button>
      <button onclick={() => send('stop')} title="Stop, back to the rest pose"><Icon name="stop" size={13} />Rest pose</button>
    </div>
    {#if clip}
      <Slider label="Time" value={anim.time ?? 0} max={clip.duration} step={0.001} unit=" s" reset={0} oninput={(v) => sliding.push('seek', { time: v })} />
    {/if}
    <Slider label="Speed" value={anim.speed ?? 1} min={0.1} max={2} step={0.05} unit="×" reset={1} oninput={(v) => sliding.push('speed', { speed: v })} />
    <Switch label="Loop" checked={anim.loop ?? true} onchange={(on) => send('loop', { loop: on })} />
    <p class="hint">Pause on a frame, then switch to RTX to render that pose.</p>
  </Section>
{/if}

<style>
  ul {
    list-style: none;
    margin: 0 -6px;
    padding: 0;
    display: grid;
    gap: 1px;
  }

  li button {
    width: 100%;
    display: flex;
    align-items: center;
    gap: 8px;
    padding: 4px 8px;
    background: transparent;
    border-color: transparent;
    text-align: left;
    color: var(--muted);
  }

  li button:hover:not(:disabled) {
    background: var(--panel-2);
    border-color: transparent;
    color: var(--text);
  }

  li button.on {
    background: var(--accent-soft);
    color: var(--text);
  }

  li button.on :global(.icon) {
    color: var(--accent);
  }

  .clip {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
    color: var(--text);
  }

  .len {
    font-size: 11px;
    font-variant-numeric: tabular-nums;
  }

  .transport {
    display: flex;
    gap: 6px;
    margin-bottom: 6px;
  }

  .play {
    min-width: 92px;
  }
</style>
