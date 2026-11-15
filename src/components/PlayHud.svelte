<script lang="ts">
  // Play mode's heads-up display over the view: a dot to aim with on foot, what F does here, the
  // ship's speed, height and throttle in flight, and the keys.
  import { play } from '../lib/play.svelte'
  import { heightText, playHints, speedText } from '../lib/playKeys'

  const t = $derived(play.topic)
  const hints = $derived(playHints(t))
  const throttle = $derived(Math.max(-1, Math.min(1, t.throttle ?? 0)))
</script>

<div class="hud" aria-live="polite">
  {#if t.mode === 'walk'}
    <span class="dot"></span>
  {/if}
  {#if t.mode === 'fly' && t.view === 'chase'}
    <span class="ring"></span>
  {/if}
  {#if !play.locked}
    <div class="prompt">Click the view to take the mouse</div>
  {:else if t.prompt}
    <div class="prompt">{t.prompt}</div>
  {/if}
  {#if t.mode === 'fly'}
    <div class="gauges">
      <div class="gauge"><span class="label">Speed</span><span class="value">{speedText(t.speed ?? 0)}</span></div>
      <div class="gauge"><span class="label">Height</span><span class="value">{heightText(t.height ?? 0)}</span></div>
      <div class="gauge throttle">
        <span class="label">Throttle</span>
        <span class="bar" class:reverse={throttle < 0}><span class="fill" style:width="{Math.abs(throttle) * 100}%"></span></span>
      </div>
      <div class="gauge" title="What full throttle is here: more with more room under and ahead of the ship">
        <span class="label">Full</span><span class="value">{speedText(t.range ?? 0)}</span>
      </div>
      {#if t.boost}<div class="boost">Boost</div>{/if}
    </div>
  {/if}
  {#if hints.length}
    <div class="keys">
      {#each hints as h (h)}<span>{h}</span>{/each}
    </div>
  {/if}
</div>

<style>
  .hud {
    position: absolute;
    inset: 0;
    pointer-events: none;
    color: #f2f2f2;
    font-size: 12px;
    text-shadow: 0 1px 2px rgb(0 0 0 / 80%);
    z-index: 5;
  }
  .dot {
    position: absolute;
    left: 50%;
    top: 50%;
    width: 4px;
    height: 4px;
    margin: -2px 0 0 -2px;
    border-radius: 50%;
    background: rgb(255 255 255 / 85%);
    box-shadow: 0 0 2px rgb(0 0 0 / 80%);
  }
  .ring {
    position: absolute;
    left: 50%;
    top: 46%;
    width: 18px;
    height: 18px;
    margin: -9px 0 0 -9px;
    border: 1.5px solid rgb(255 255 255 / 55%);
    border-radius: 50%;
  }
  .prompt {
    position: absolute;
    left: 50%;
    top: 62%;
    transform: translateX(-50%);
    padding: 6px 12px;
    border-radius: 6px;
    background: rgb(0 0 0 / 45%);
    font-size: 14px;
    font-weight: 600;
    letter-spacing: 0.02em;
    white-space: nowrap;
  }
  .gauges {
    position: absolute;
    left: 16px;
    bottom: 44px;
    display: flex;
    flex-direction: column;
    gap: 4px;
    padding: 8px 10px;
    border-radius: 6px;
    background: rgb(0 0 0 / 40%);
    min-width: 150px;
  }
  .gauge {
    display: flex;
    justify-content: space-between;
    gap: 12px;
  }
  .label {
    opacity: 0.75;
  }
  .value {
    font-variant-numeric: tabular-nums;
    font-weight: 600;
  }
  .throttle {
    align-items: center;
  }
  .bar {
    position: relative;
    width: 80px;
    height: 6px;
    border-radius: 3px;
    background: rgb(255 255 255 / 20%);
    overflow: hidden;
  }
  .fill {
    position: absolute;
    left: 0;
    top: 0;
    bottom: 0;
    background: #ffb347;
  }
  .bar.reverse .fill {
    background: #7fb6ff;
  }
  .boost {
    font-weight: 700;
    color: #ffb347;
    letter-spacing: 0.08em;
    text-transform: uppercase;
  }
  .keys {
    position: absolute;
    left: 50%;
    bottom: 12px;
    transform: translateX(-50%);
    display: flex;
    flex-wrap: wrap;
    justify-content: center;
    gap: 4px 12px;
    max-width: calc(100% - 32px);
    opacity: 0.85;
  }
</style>
