<script lang="ts">
  import { onMount } from 'svelte'
  import { app } from '../lib/state/app.svelte'
  import type { AnimState } from '../lib/anim/Animator'

  let st = $state<AnimState | null>(null)

  // the animator lives outside Svelte; mirror its state while this panel is open
  onMount(() => {
    let raf = 0
    const loop = () => {
      const a = app.viewer?.animator.state
      st = a ? { ...a } : null
      raf = requestAnimationFrame(loop)
    }
    loop()
    return () => cancelAnimationFrame(raf)
  })

  const anim = () => app.viewer?.animator

  function play(i: number) {
    if (app.mode === 'pathtrace') app.setMode('raster')
    anim()?.select(i, true)
  }

  function toggle() {
    const a = anim()
    if (!a) return
    if (a.state.playing) a.pause()
    else {
      if (app.mode === 'pathtrace') app.setMode('raster')
      a.play()
    }
  }

  const clip = $derived(st && st.current >= 0 ? st.clips[st.current] : null)
</script>

{#if !app.model}
  <div class="empty">No model loaded.</div>
{:else if !st || st.clips.length === 0}
  <div class="empty">This model has no animations.</div>
{:else}
  <div class="section">
    <h3>Clips</h3>
    <ul>
      {#each st.clips as c, i (i)}
        <li>
          <button class="ghost" class:on={st.current === i} onclick={() => play(i)}>
            <span>{c.name}</span><span class="muted">{c.duration.toFixed(2)} s</span>
          </button>
        </li>
      {/each}
    </ul>
  </div>
  <div class="section">
    <h3>Playback</h3>
    <div class="row">
      <button onclick={toggle}>{st.playing ? 'Pause' : 'Play'}</button>
      <button
        onclick={() => {
          anim()?.stop()
          app.viewer?.invalidateGeometry()
        }}>Rest pose</button
      >
      <label class="row muted"><input type="checkbox" checked={st.loop} onchange={(e) => anim()?.setLoop(e.currentTarget.checked)} /> loop</label>
    </div>
    {#if clip}
      <label class="field">
        <span>Time</span>
        <input
          type="range"
          min="0"
          max={clip.duration}
          step="0.001"
          value={st.time}
          oninput={(e) => {
            anim()?.pause()
            anim()?.seek(+e.currentTarget.value)
            app.viewer?.invalidateGeometry()
          }}
        />
        <output>{st.time.toFixed(2)}</output>
      </label>
    {/if}
    <label class="field">
      <span>Speed</span>
      <input type="range" min="0.1" max="2" step="0.05" value={st.speed} oninput={(e) => anim()?.setSpeed(+e.currentTarget.value)} />
      <output>{st.speed.toFixed(2)}×</output>
    </label>
    <p class="muted small">Pause on a frame, then switch to Path trace to render that pose.</p>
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
