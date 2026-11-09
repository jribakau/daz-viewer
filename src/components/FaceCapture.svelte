<script lang="ts">
  // Pose › Face capture: a photo's expression and head turn onto the figure, or the camera's live
  // (lib/state/face.svelte.ts). The camera keeps going on another tab; the preview shows here.
  import Section from './ui/Section.svelte'
  import Slider from './Slider.svelte'
  import Switch from './ui/Switch.svelte'
  import Icon from './ui/Icon.svelte'
  import { faceCapture as fc, faceOf } from '../lib/state/face.svelte'
  import { RIG_LABEL } from '../lib/faceCapture'

  let { figure }: { figure: string } = $props()

  const s = $derived(fc.settings)
  const rig = $derived(faceOf(figure).rig)
  const blocked = $derived(fc.blocked(figure))
  // the camera drives another figure than this panel's
  const elsewhere = $derived(fc.live && fc.figure !== figure)

  let picker = $state<HTMLInputElement | null>(null)
  let preview = $state<HTMLVideoElement | null>(null)

  $effect(() => {
    const v = preview
    const stream = fc.stream
    if (!v) return
    v.srcObject = stream
    if (stream) v.play().catch(() => {})
  })

  function picked(e: Event) {
    const input = e.currentTarget as HTMLInputElement
    const file = input.files?.[0]
    input.value = ''
    if (file) void fc.fromImage(figure, file)
  }
</script>

<Section title="Face capture" id="pose.face" tip="Copy a face's expression and head turn from a photo or the camera onto this figure. The camera's frames stay in the app; only the values go to the figure.">
  <input bind:this={picker} type="file" accept="image/*" hidden onchange={picked} />
  <div class="row buttons">
    <button disabled={!!blocked || fc.busy || fc.live} onclick={() => picker?.click()} title="Read the face in a photo and put its expression on this figure (Ctrl+Z takes it off)">
      <Icon name="image" size={14} />Photo…
    </button>
    {#if fc.live}
      <button class="primary" onclick={() => fc.stop()} title="Stop the camera: the face stays as it was last (Ctrl+Z takes the whole capture off)">
        <Icon name="stop" size={14} />Stop camera
      </button>
    {:else}
      <button disabled={!!blocked || fc.busy} onclick={() => fc.start(figure)} title="The camera's face drives this figure's face live">
        <Icon name="camera" size={14} />Camera
      </button>
    {/if}
    <button class="ghost icon" disabled={!rig || fc.live || fc.busy} onclick={() => fc.clear(figure)} title="The face dials face capture sets back to rest, the head and neck straight (Ctrl+Z brings them back)" aria-label="Clear the face">
      <Icon name="reset" size={14} />
    </button>
  </div>

  {#if fc.live}
    <div class="preview">
      <!-- shown as a mirror shows you; the tracker reads the camera as it is -->
      <video bind:this={preview} muted playsinline></video>
      {#if !fc.seen}<span class="badge">No face</span>{/if}
    </div>
    {#if elsewhere}<p class="muted note">Driving another figure: stop the camera to capture this one.</p>{/if}
    <div class="row neutral">
      <button class="ghost" onclick={() => fc.setNeutral()} disabled={!fc.seen || fc.calibrating > 0} title="Relax your face and look at the screen, then click: this face reads as the figure's resting face">
        <Icon name="check" size={13} />Set neutral face
      </button>
      {#if s.neutral}
        <button class="ghost" onclick={() => fc.set({ neutral: null })} title="Read the camera as it is again">Forget it</button>
      {/if}
    </div>
    <div class="row neutral">
      <button class="ghost" onclick={() => fc.calibrateRange()} disabled={!fc.seen || fc.calibrating > 0} title="For 10 seconds, make your biggest faces: each value is then read over your own range, so small movements show on the figure">
        <Icon name="sliders" size={13} />Calibrate range
      </button>
      {#if s.reach && !fc.calibrating}
        <button class="ghost" onclick={() => fc.set({ reach: null })} title="Read each value as the tracker gives it again">Forget it</button>
      {/if}
    </div>
    {#if fc.calibrating}
      <p class="note calibrating">
        Make your biggest faces, {fc.calibrating} s: smile wide, frown, brows up and down, squint and open your eyes wide, open your jaw, pucker, press your lips, sneer, puff your cheeks, each side alone too.
      </p>
    {/if}
  {/if}

  {#if blocked}
    <p class="muted note">{blocked}</p>
  {:else if fc.status}
    <p class="muted note">{fc.status}</p>
  {:else if rig && !fc.live}
    <p class="muted note">{RIG_LABEL[rig]}</p>
  {/if}

  <Slider label="Strength" value={s.strength} min={0} max={2} step={0.05} reset={1} title="The expression's size: 1 as seen, more to push it" oninput={(v) => fc.set({ strength: v })} />
  <Slider label="Smoothing" value={s.smoothing} min={0} max={1} step={0.05} reset={0.3} title="The camera only: steadier, or quicker to follow (lower keeps brief, small expressions)" oninput={(v) => fc.set({ smoothing: v })} />
  <Switch label="Head turn" checked={s.head} onchange={(on) => fc.set({ head: on })} title="The head and neck turn as the face does" />
  <Switch label="Eyes follow" checked={s.gaze} onchange={(on) => fc.set({ gaze: on })} title="The eyes look where the face's eyes look" />
  <Switch label="Mirror" checked={s.mirror} onchange={(on) => fc.set({ mirror: on })} title="Swap left and right: for a selfie saved mirrored, or to move as your reflection does" />
</Section>

<style>
  .buttons {
    gap: 6px;
    margin-bottom: 6px;
  }

  .buttons button:not(.icon) {
    flex: 1;
  }

  .buttons .icon {
    width: 28px;
  }

  .preview {
    position: relative;
    margin-bottom: 6px;
    border-radius: 6px;
    overflow: hidden;
    background: var(--panel-2);
    aspect-ratio: 4 / 3;
  }

  .preview video {
    display: block;
    width: 100%;
    height: 100%;
    object-fit: cover;
    transform: scaleX(-1);
  }

  .badge {
    position: absolute;
    left: 8px;
    top: 8px;
    padding: 2px 6px;
    border-radius: 4px;
    background: color-mix(in srgb, var(--panel) 80%, transparent);
    font-size: 11px;
  }

  .neutral {
    gap: 4px;
    margin-bottom: 4px;
  }

  .note {
    margin: 2px 0 6px;
    font-size: 12px;
  }

  .calibrating {
    color: var(--accent);
  }
</style>
