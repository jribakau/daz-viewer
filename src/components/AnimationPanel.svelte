<script lang="ts">
  // The clips in the scene (the "animation" topic), each with the prop it moves, and playback of them:
  // one clip plays at a time. A glTF or GLB model brings its own; a DAZ animation (a pose file with keys
  // over time) is opened onto a figure, from the Library or with Import, and can be removed again.
  import { open } from '@tauri-apps/plugin-dialog'
  import { native } from '../lib/state/native.svelte'
  import { app } from '../lib/state/app.svelte'
  import { inTauri } from '../lib/ipc'
  import { loadPath } from '../lib/actions'
  import Slider from './Slider.svelte'
  import { frameBatch } from '../lib/frameBatch'
  import Section from './ui/Section.svelte'
  import Switch from './ui/Switch.svelte'
  import Icon from './ui/Icon.svelte'

  interface Anim {
    clips?: Record<string, { name: string; duration: number; order: number; prop?: string | null; kind?: 'clip' | 'figure' }>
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

  // a DAZ animation onto the figure the panels are for, playing once it's in
  const canImport = $derived(inTauri && native.anyPosable)
  async function importAnimation() {
    const root = app.settings.dazLibraryRoot
    const path = await open({
      title: 'Import a DAZ animation',
      defaultPath: root ? `${root}/People` : undefined,
      filters: [{ name: 'DAZ pose file with keys', extensions: ['duf'] }],
    })
    if (typeof path === 'string') await loadPath(path, { asAnimation: true })
  }
</script>

{#snippet importButton()}
  {#if canImport}
    <button class="ghost" onclick={importAnimation} title="Play a DAZ animation (a .duf pose file with keys over time) on the selected figure"><Icon name="folder" size={13} />Import…</button>
  {/if}
{/snippet}

{#if !clips.length}
  <div class="empty">
    Nothing in the scene has animations.
    {#if canImport}
      <br /><span class="muted">Import a DAZ animation onto the figure, or open one from the Library's Poses with the figure selected.</span>
      <button class="primary import" onclick={importAnimation}><Icon name="folder" size={13} />Import animation…</button>
    {/if}
  </div>
{:else}
  <Section title="Clips" id="anim.clips" count={clips.length} actions={importButton}>
    <ul>
      {#each clips as c (c.id)}
        <li>
          <button class="pick" class:on={anim.current === c.id} aria-pressed={anim.current === c.id} onclick={() => send('select', { clip: c.id, play: true })}>
            <Icon name={anim.current === c.id && anim.playing ? 'pause' : 'play'} size={12} />
            <span class="clip">{c.name}{#if owners && c.prop}<small class="muted"> · {native.prop(c.prop)?.name ?? ''}</small>{/if}</span>
            <span class="len muted">{c.duration.toFixed(2)} s</span>
          </button>
          {#if c.kind === 'figure'}
            <button class="ghost icon remove" onclick={() => send('remove', { clip: c.id })} title="Take this animation off the figure, back to the pose it had before" aria-label="Remove {c.name}"><Icon name="close" size={12} /></button>
          {/if}
        </li>
      {/each}
    </ul>
  </Section>
  <Section title="Playback" id="anim.playback">
    <div class="transport">
      <button class="play" class:primary={!anim.playing} onclick={() => send(anim.playing ? 'pause' : 'play')} aria-label={anim.playing ? 'Pause' : 'Play'}>
        <Icon name={anim.playing ? 'pause' : 'play'} size={14} />{anim.playing ? 'Pause' : 'Play'}
      </button>
      <button onclick={() => send('stop')} title={clip?.kind === 'figure' ? 'Stop, back to the pose the figure had before the animation' : 'Stop, back to the rest pose'}><Icon name="stop" size={13} />Rest pose</button>
    </div>
    {#if clip}
      <Slider label="Time" value={anim.time ?? 0} max={clip.duration} step={0.001} unit=" s" reset={0} oninput={(v) => sliding.push('seek', { time: v })} />
    {/if}
    <Slider label="Speed" value={anim.speed ?? 1} min={0.1} max={2} step={0.05} unit="×" reset={1} oninput={(v) => sliding.push('speed', { speed: v })} />
    <Switch label="Loop" checked={anim.loop ?? true} onchange={(on) => send('loop', { loop: on })} />
    <p class="hint">Pause on a frame and the view refines it to a still.</p>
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

  li {
    display: flex;
    align-items: center;
  }

  li button.pick {
    flex: 1;
    min-width: 0;
    display: flex;
    align-items: center;
    gap: 8px;
    padding: 4px 8px;
    background: transparent;
    border-color: transparent;
    text-align: left;
    color: var(--muted);
  }

  li button.pick:hover:not(:disabled) {
    background: var(--panel-2);
    border-color: transparent;
    color: var(--text);
  }

  li button.pick.on {
    background: var(--accent-soft);
    color: var(--text);
  }

  li button.pick.on :global(.icon) {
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

  .empty .import {
    margin-top: 10px;
  }
</style>
