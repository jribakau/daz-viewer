<script lang="ts">
  // Play mode's heads-up display over the view: a dot to aim with on foot, what F does here, the
  // ship's speed, height and throttle in flight, a car's speed, gear and handbrake, the figure walked and
  // its pace, the game's clock and how fast it runs, and the keys.
  import { play } from '../lib/play.svelte'
  import { carSpeedText, heightText, paceText, playHints, speedText } from '../lib/playKeys'
  import { scaleText } from '../lib/playClock'
  import { clock, clockHour } from '../lib/sunPath'
  import { app } from '../lib/state/app.svelte'

  const t = $derived(play.topic)
  const time = $derived(clock(clockHour(app.lighting)))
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
  {#if t.mode === 'figure'}
    <div class="gauges">
      <div class="gauge"><span class="label">{t.figure ?? 'Figure'}</span><span class="value">{paceText(t.speed ?? 0)}</span></div>
    </div>
  {/if}
  {#if t.mode === 'drive'}
    <div class="gauges">
      <div class="gauge"><span class="label">Speed</span><span class="value">{carSpeedText(t.speed ?? 0)}</span></div>
      <div class="gauge"><span class="label">Gear</span><span class="value">{t.gear ?? 'D'}</span></div>
      {#if t.handbrake}<div class="boost">Handbrake</div>{/if}
      {#if t.boost}<div class="boost">Power</div>{/if}
    </div>
  {/if}
  <div class="clock" title="The game's time: [ slower, ] faster">
    <span class="value">{time}</span>
    <span class="label" class:running={play.timeScale > 0}>{scaleText(play.timeScale)}</span>
  </div>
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
  .clock {
    position: absolute;
    right: 16px;
    top: 14px;
    display: flex;
    align-items: baseline;
    gap: 8px;
    padding: 6px 10px;
    border-radius: 6px;
    background: rgb(0 0 0 / 40%);
  }
  .clock .value {
    font-size: 14px;
  }
  .clock .running {
    opacity: 1;
    color: #ffb347;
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
