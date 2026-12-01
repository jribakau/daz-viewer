<script lang="ts">
  // The Physics tab: what moves by itself on the figure in use, in one place. Physics mode (a
  // ragdoll whose muscles hold the pose the Pose tab sets; a drag pulls a part, a pin holds one),
  // its cloth (dForce: drapes settled over the pose, with Live and Light cloth marked experimental), its
  // strand hair simulated every frame (Dynamic hair, experimental),
  // its own body (soft flesh, the chest's bounce, contact), and rain on its skin. Each section is the
  // renderer's topic for the figure with its switch on the heading; everything goes as commands, so undo
  // and scene files follow.
  import { native } from '../lib/state/native.svelte'
  import { app } from '../lib/state/app.svelte'
  import { poseUi } from '../lib/state/poseUi.svelte'
  import { frameBatch } from '../lib/frameBatch'
  import Slider from './Slider.svelte'
  import PanelTarget from './PanelTarget.svelte'
  import { isBody } from '../lib/native/props'
  import Icon from './ui/Icon.svelte'
  import Section from './ui/Section.svelte'
  import Switch from './ui/Switch.svelte'

  const figure = $derived(native.body)
  const prop = $derived(native.prop(figure))
  const fail = (what: string) => (e: unknown) => app.notify(`Could not change ${what}: ${(e as Error).message ?? e}`, 'error', 8000)

  // ---- Physics mode (renderer protocols 21, 23, 26)
  interface PhysicsTopic {
    available: boolean
    on: boolean
    awake: boolean
    pulling: boolean
    strength: number
    /** body groups with a Hold of their own */
    parts?: Record<string, number>
    /** every body group the figure's parts are in */
    groups?: string[]
    /** the parts held where they are */
    pins?: { bone: string; label: string; turn: boolean }[]
    gravity: boolean
    letFall: boolean
  }
  const GROUP_ORDER = ['Figure', 'Torso', 'Head & neck', 'Left arm', 'Right arm', 'Left leg', 'Right leg', 'Face', 'Other']
  const physics = $derived(native.propTopic<PhysicsTopic>('physics/', figure))
  const physicsFail = fail('Physics mode')
  function physicsSet(args: Record<string, unknown>) {
    if (figure) native.cmd('physics.set', { prop: figure, ...args }).catch(physicsFail)
  }
  // a slider's drag: the newest value, at most once a frame
  const holdBatch = frameBatch<number>((latest) => (figure ? native.cmd('physics.set', { prop: figure, ...Object.fromEntries(latest) }).catch(physicsFail) : undefined))
  $effect(() => () => holdBatch.flush())
  const partBatch = frameBatch<number>((latest) => (figure ? native.cmd('physics.set', { prop: figure, parts: Object.fromEntries(latest) }).catch(physicsFail) : undefined))
  $effect(() => () => partBatch.flush())
  const bodyGroups = $derived([...(physics?.groups ?? [])].sort((a, b) => GROUP_ORDER.indexOf(a) - GROUP_ORDER.indexOf(b)))
  function unhold(group: string) {
    partBatch.flush()
    physicsSet({ parts: { [group]: null } })
  }
  // a pin holds the picked bone's part (a finger: its hand) where it is now
  const selectedBone = $derived((native.topics.get('selection') as { bone?: string } | undefined)?.bone ?? null)
  const bones = $derived(native.propTopic<{ bones?: Record<string, { label: string }> }>('pose/', figure)?.bones)
  const selectedLabel = $derived(selectedBone ? (bones?.[selectedBone]?.label ?? selectedBone) : null)
  function pin(bone: string, on: boolean) {
    if (figure) native.cmd('physics.pin', { prop: figure, bone, on }).catch(physicsFail)
  }

  // ---- cloth: dForce (renderer protocols 5, 30)
  interface Dforce {
    active: boolean
    enabled: boolean
    busy: boolean
    mode?: 'settle' | 'live' | 'gpu'
    /** a coarse copy of each garment simulated, its detail riding on it */
    light?: boolean
    /** dynamic hair (renderer protocol 90): the strand hair simulated every frame */
    hair?: DforceHair
  }
  interface DforceHair {
    /** the figure wears a strand hair it can move */
    available: boolean
    on: boolean
    /** moving: neither off nor at rest */
    awake: boolean
    /** the pull toward the hair's shape, 1 as tuned */
    stiffness: number
    /** the share of its speed lost every 1/60 s */
    damping: number
    /** how much it clings to the body where it falls near it, 0 to 1 (protocol 92) */
    cling?: number
    /** the share of its strands drawn while it is on, each wider (protocol 91) */
    density?: number
    /** how many of its strands are simulated, the rest following them (protocol 91) */
    strands?: number
  }
  const dforce = $derived(native.propTopic<Dforce>('dforce/', figure))
  const clothFail = fail('the cloth')
  const liveOffered = $derived(!!dforce?.enabled && (native.features.dforceGpu || dforce.mode === 'gpu'))

  // ---- dynamic hair (renderer protocol 90): the strand hair stepped every frame, its roots on the pose and
  // each point drawn back toward its shape, so it trails a move, swings and settles back
  const hair = $derived(dforce?.hair)
  const hairFail = fail('the dynamic hair')
  // its own switch, apart from the cloth's: dForce on or off, the hair moves
  const hairOn = $derived(!!hair?.on)
  const hairBatch = frameBatch<number>((latest) => (figure ? native.cmd('dforce.hair', { prop: figure, ...Object.fromEntries(latest) }).catch(hairFail) : undefined))
  $effect(() => () => hairBatch.flush())

  // ---- soft flesh (renderer protocol 27): the chest, glutes, belly and thighs trail the body's motion
  // and settle back to the skin, and what is worn over them moves with them
  const FLESH_PARTS = [
    { key: 'chest', label: 'Chest', reset: 0.7 },
    { key: 'glutes', label: 'Glutes', reset: 0.6 },
    { key: 'belly', label: 'Belly', reset: 0.3 },
    { key: 'thighs', label: 'Thighs', reset: 0.4 },
  ] as const
  interface FleshTopic {
    available: boolean
    on: boolean
    awake: boolean
    softness: Record<(typeof FLESH_PARTS)[number]['key'], number>
    damping: number
  }
  const flesh = $derived(native.propTopic<FleshTopic>('soft/', figure))
  const fleshFail = fail('the soft flesh')
  // a part's softness goes in `softness`, the damping by itself
  const fleshBatch = frameBatch<number>((latest) => {
    if (!figure) return undefined
    const softness: Record<string, number> = {}
    const args: Record<string, unknown> = { prop: figure }
    for (const [key, v] of latest) {
      if (key === 'damping') args.damping = v
      else softness[key] = v
    }
    if (Object.keys(softness).length) args.softness = softness
    return native.cmd('physics.soft', args).catch(fleshFail)
  })
  $effect(() => () => fleshBatch.flush())

  // ---- the chest's soft bones (renderer protocol 24): a step's bounce and a turn's sway, settling back
  interface BounceTopic {
    available: boolean
    on: boolean
    awake: boolean
    bounce: number
    damping: number
  }
  const bounce = $derived(native.propTopic<BounceTopic>('secondary/', figure))
  const bounceFail = fail('the chest bounce')
  const bounceBatch = frameBatch<number>((latest) => (figure ? native.cmd('physics.secondary', { prop: figure, ...Object.fromEntries(latest) }).catch(bounceFail) : undefined))
  $effect(() => () => bounceBatch.flush())

  // ---- body contact (renderer protocols 20, 29): dents where a prop, another person or its own limbs
  // press in, the flesh around bulging by the volume pushed in
  interface ContactTopic {
    enabled: boolean
    self?: boolean
    busy: boolean
    held?: boolean
    patches: number
    softness: number
    bulge: number
    reach: number
  }
  const contact = $derived(native.propTopic<ContactTopic>('contact/', figure))
  const contactFail = fail('body contact')
  const contactBatch = frameBatch<number>((latest) => (figure ? native.cmd('figure.contact', { prop: figure, ...Object.fromEntries(latest) }).catch(contactFail) : undefined))
  $effect(() => () => contactBatch.flush())

  // ---- rain (renderer protocol 51): drops land on the skin, merge into beads, and the heavy ones run
  // down the way gravity pulls in this pose
  interface RainTopic {
    enabled: boolean
    busy: boolean
    amount: number
    time: number
    dried: number
    seed: number
    beads: number
    tracks: number
    landed: number
    runs: number
    dripped: number
  }
  const rain = $derived(native.propTopic<RainTopic>('rain/', figure))
  const rainFail = fail('the rain')
  const rainBatch = frameBatch<number>((latest) => (figure ? native.cmd('figure.rain', { prop: figure, ...Object.fromEntries(latest) }).catch(rainFail) : undefined))
  $effect(() => () => rainBatch.flush())

  const anything = $derived(!!physics?.available || !!dforce?.active || !!hair?.available || !!flesh?.available || !!bounce?.available || !!contact || !!rain)
</script>

{#if !figure}
  <PanelTarget id={null} fits={isBody} />
  <div class="empty">No figure selected.<br /><span class="muted">Select a DAZ figure in the Scene tab or the viewport.</span></div>
{:else}
  <PanelTarget id={figure} fits={isBody} />
  {#if physics?.available}
    <Section
      title={physics.on && physics.pulling ? 'Physics mode · pulling' : 'Physics mode'}
      id="physics.ragdoll"
      tip="The figure is a ragdoll. Its muscles hold the pose the Pose tab sets, gravity pulls it, and it can't bend past its joint limits. Off, it keeps the pose it reached"
      toggle={{ checked: physics.on, onchange: (on) => physicsSet({ on }), title: 'Physics mode' }}
    >
      <Switch label="Drag pulls" title="A drag on the body in the viewport pulls the part under the pointer, and it stays where you let go. Off, a click picks a bone, to pin it or turn it with the rings" checked={poseUi.pull} onchange={(on) => (poseUi.pull = on)} />
      <Slider label="Hold" title="How hard the muscles hold the pose: 0 is limp, and the body hangs from the hip; 1 is rigid. Above 0 the pose holds against gravity, and Hold sets how far a pull bends it" value={physics.strength} min={0} max={1} step={0.05} reset={0.8} oninput={(v) => holdBatch.push('strength', v)} />
      {#if bodyGroups.length > 1}
        <details class="parts">
          <summary class="muted small">Hold by part</summary>
          {#each bodyGroups as group (group)}
            {@const own = physics.parts?.[group]}
            <Slider
              label={group}
              title="The {group}'s own Hold, in place of the one above: loose arms swing while a clip moves the rest. Its mark gives it back the figure's Hold"
              value={own ?? physics.strength}
              min={0}
              max={1}
              step={0.05}
              edited={own !== undefined}
              onreset={() => unhold(group)}
              oninput={(v) => partBatch.push(group, v)}
            />
          {/each}
        </details>
      {/if}
      <Switch label="Gravity" title="Gravity pulls the body down; the muscles still hold the pose" checked={physics.gravity} onchange={(gravity) => physicsSet({ gravity })} />
      <Switch label="Let it fall" title="Lets go of the hip, so the whole body falls to the ground and lies there" checked={physics.letFall} onchange={(letFall) => physicsSet({ letFall })} />
      <div class="row between pins">
        <span class="muted small">Pins</span>
        <button
          class="ghost"
          disabled={!selectedBone}
          onclick={() => selectedBone && pin(selectedBone, true)}
          title="Hold the picked part where it is now, turn and all: a hand on a wall, the feet on the floor. With Drag pulls off, a click on the body picks it"
        >
          {selectedLabel ? `Pin ${selectedLabel}` : 'Pin the picked part'}
        </button>
      </div>
      {#each physics.pins ?? [] as p (p.bone)}
        <div class="row between pin">
          <span>{p.label}</span>
          <button class="ghost icon" onclick={() => pin(p.bone, false)} title="Let it go" aria-label="Unpin {p.label}"><Icon name="close" size={12} /></button>
        </div>
      {/each}
    </Section>
  {/if}

  {#if dforce?.active}
    <Section
      title={dforce.enabled && dforce.busy ? 'Cloth · settling…' : 'Cloth'}
      id="physics.cloth"
      tip="dForce: the clothing set to simulate (each garment's Fit, in the Wardrobe tab) drapes over the posed body and settles once the pose stops"
      toggle={{ checked: dforce.enabled, onchange: (on) => native.cmd('dforce.enable', { prop: figure, on }).catch(clothFail), title: 'Cloth (dForce)' }}
    >
      {#snippet actions()}
        {#if dforce.enabled}
          <button class="ghost icon" disabled={dforce.busy} onclick={() => native.cmd('dforce.resimulate', { prop: figure }).catch(clothFail)} title={dforce.busy ? 'Settling…' : 'Settle the cloth again'} aria-label="Settle again">
            {#if dforce.busy}<span class="spinner"></span>{:else}<Icon name="reset" size={14} />{/if}
          </button>
        {/if}
      {/snippet}
      {#if liveOffered}
        <Switch
          label="Live"
          tag="Experimental"
          title="Simulate the cloth every frame on the GPU, so it follows a playing clip and a drag. Experimental: while the body moves, the cloth can show through it (the thighs, the cuffs, the hands), most at large viewport sizes. Off, it settles once the pose stops"
          checked={dforce.mode === 'gpu'}
          onchange={(on) => native.cmd('dforce.mode', { prop: figure, mode: on ? 'gpu' : 'settle' }).catch(clothFail)}
        />
      {/if}
      <Switch
        label="Light cloth"
        tag="Experimental"
        title="Simulate a coarse copy of each garment, its own detail riding on it: it drapes in a fraction of the time and keeps up with a clip, but hangs a little stiffer, and its detail can sink into the body where the copy's faces span a curve"
        checked={dforce.light === true}
        onchange={(on) => native.cmd('dforce.light', { prop: figure, on }).catch(clothFail)}
      />
    </Section>
  {/if}

  {#if hair?.available}
    <Section
      title={hairOn && hair.awake ? 'Dynamic hair · moving' : 'Dynamic hair'}
      id="physics.hair"
      tip="Experimental: the strand hair simulated every frame, as a game's is, so it trails behind when the figure is moved, posed or played, swings and settles back to its style, whether the cloth drapes or not. A few thousand of its strands are simulated and the rest follow them; it rests once it has stopped moving"
      toggle={{ checked: hairOn, onchange: (on) => native.cmd('dforce.hair', { prop: figure, on }).catch(hairFail), title: 'Dynamic hair (experimental)' }}
    >
      <Slider label="Stiffness" title="How hard the hair is pulled back to its shape: low, it swings wide and sags; high, it moves with the head" value={hair.stiffness} min={0.1} max={4} step={0.05} reset={1} oninput={(v) => hairBatch.push('stiffness', v)} />
      <Slider label="Damping" title="How soon it stops swinging: 0 swings on longest, 1 stops at once" value={hair.damping} min={0} max={1} step={0.01} reset={0.03} oninput={(v) => hairBatch.push('damping', v)} />
      {#if hair.cling !== undefined}
        <Slider
          label="Body cling"
          title="How much the hair lies on the body and clothes where it falls within a few centimetres of them, rather than spanning straight from the head over a shoulder or hanging clear of the back: 0 is the strands alone, 1 lies closest"
          value={hair.cling}
          min={0}
          max={1}
          step={0.05}
          reset={0.5}
          oninput={(v) => hairBatch.push('cling', v)}
        />
      {/if}
      {#if hair.density !== undefined}
        <!-- each made again on release: the hair's geometry is built anew -->
        <Slider
          label="Drawn strands"
          title="The share of the hair's strands drawn while Dynamic hair is on, each wider so they cover about as much: fewer is cheaper to draw and to trace, and the whole hair comes back when it is off. The hair is made again when you let go"
          value={hair.density * 100}
          min={10}
          max={100}
          step={5}
          digits={0}
          unit="%"
          reset={50}
          onchange={(v) => native.cmd('dforce.hair', { prop: figure, density: v / 100 }).catch(hairFail)}
        />
      {/if}
      {#if hair.strands !== undefined}
        <Slider
          label="Simulated strands"
          title="How many of the hair's strands are simulated; the rest follow the nearest of them. More swing apart more finely and cost more. It starts again from its style when you let go"
          value={hair.strands}
          min={512}
          max={8192}
          step={256}
          digits={0}
          reset={4096}
          onchange={(v) => native.cmd('dforce.hair', { prop: figure, strands: Math.round(v) }).catch(hairFail)}
        />
      {/if}
    </Section>
  {/if}

  {#if flesh?.available}
    <Section
      title="Soft flesh"
      id="physics.flesh"
      tip="The flesh trails the body's motion and settles back: the chest, the glutes, the belly and the thighs. Still, the body is exactly its shape. Clothing over it moves with it, and with Body contact on it dents as it moves"
      toggle={{ checked: flesh.on, onchange: (on) => native.cmd('physics.soft', { prop: figure, on }).catch(fleshFail), title: 'Soft flesh' }}
    >
      {#each FLESH_PARTS as part (part.key)}
        <Slider label={part.label} title="How soft the {part.label.toLowerCase()} is: 0 holds it to the body, 1 is loosest" value={flesh.softness[part.key]} min={0} max={1} step={0.05} reset={part.reset} oninput={(v) => fleshBatch.push(part.key, v)} />
      {/each}
      <Slider label="Damping" title="How soon it settles: 0 keeps swinging, 1 settles at once" value={flesh.damping} min={0} max={1} step={0.05} reset={0.3} oninput={(v) => fleshBatch.push('damping', v)} />
    </Section>
  {/if}

  {#if bounce?.available}
    <Section
      title="Chest bounce"
      id="physics.bounce"
      tip="The chest's soft bones bounce and sway as the body moves, and settle back on the pose. Still, it shows the pose exactly"
      toggle={{ checked: bounce.on, onchange: (on) => native.cmd('physics.secondary', { prop: figure, on }).catch(bounceFail), title: 'Chest bounce' }}
    >
      <Slider label="Bounce" title="How loose the chest is: 0 firm, 1 loose" value={bounce.bounce} min={0} max={1} step={0.05} reset={0.5} oninput={(v) => bounceBatch.push('bounce', v)} />
      <Slider label="Damping" title="How soon it settles: 0 keeps swinging, 1 settles at once" value={bounce.damping} min={0} max={1} step={0.05} reset={0.3} oninput={(v) => bounceBatch.push('damping', v)} />
    </Section>
  {/if}

  {#if contact}
    <Section
      title={!contact.enabled ? 'Body contact' : contact.held ? 'Body contact · paused' : contact.busy ? 'Body contact · fitting…' : 'Body contact'}
      id="physics.contact"
      tip="The body dents where a prop, another person or its own limbs press into it, and the flesh around bulges by the volume pushed in. Once the pose stops; while a clip plays or another figure moves by physics the dents fade out, and Soft flesh, when on, dents as it moves"
      toggle={{ checked: contact.enabled, onchange: (on) => native.cmd('figure.contact', { prop: figure, on }).catch(contactFail), title: 'Body contact' }}
    >
      {#if contact.self !== undefined}
        <Switch
          label="Self-contact"
          title="Its own parts press on one another as a prop does: a kneel's calf on its thigh, an arm on the chest. Each gives way by half. The skin either side of a bent joint is left to the joint"
          checked={contact.self}
          onchange={(self) => native.cmd('figure.contact', { prop: figure, self }).catch(contactFail)}
        />
      {/if}
      <Slider label="Bulge" title="How much of the volume a dent pushes in comes back around it: 0 is a dimple only, 1 keeps the body's volume" value={contact.bulge} min={0} max={1} step={0.05} reset={0.7} oninput={(v) => contactBatch.push('bulge', v)} />
      <Slider label="Softness" title="How much of an overlap with another person this body gives way: half each against someone as soft, all of it at 1 against 0. Against a prop it always gives way" value={contact.softness} min={0} max={1} step={0.05} reset={0.5} oninput={(v) => contactBatch.push('softness', v)} />
      <Slider label="Reach" title="How far along the skin the bulge spreads at least; a deep dent spreads three times its depth" value={contact.reach} min={1} max={10} step={0.5} unit=" cm" reset={3} oninput={(v) => contactBatch.push('reach', v)} />
    </Section>
  {/if}

  {#if rain}
    <Section
      title={rain.enabled && rain.busy ? 'Rain · falling…' : 'Rain'}
      id="physics.rain"
      tip="Rain on the skin: the drops merge into beads, and the ones too heavy for their slope run down the way gravity pulls in this pose, leaving a wet track; what hangs under a chin or a fingertip drips off. It rains again on each pose once the pose stops; while a clip plays, the drops ride the skin"
      toggle={{ checked: rain.enabled, onchange: (on) => native.cmd('figure.rain', { prop: figure, on }).catch(rainFail), title: 'Rain' }}
    >
      {#snippet actions()}
        {#if rain.enabled}
          <button class="ghost icon" disabled={rain.busy} onclick={() => native.cmd('figure.rain', { prop: figure, seed: rain.seed + 1 }).catch(rainFail)} title={rain.busy ? 'Falling…' : 'New drops: the same rain, landing elsewhere'} aria-label="New drops">
            {#if rain.busy}<span class="spinner"></span>{:else}<Icon name="reset" size={14} />{/if}
          </button>
        {/if}
      {/snippet}
      <Slider label="Amount" title="How hard it rains: a drizzle leaves small beads, a downpour big ones that merge and run" value={rain.amount} min={0.05} max={1} step={0.05} reset={0.6} oninput={(v) => rainBatch.push('amount', v)} />
      <Slider label="Rained for" title="How long it rained: the longer, the more beads merge and run" value={rain.time} min={1} max={120} step={1} unit=" s" reset={30} oninput={(v) => rainBatch.push('time', v)} />
      <Slider label="Dried for" title="How long since it stopped: the tracks go first, then the small beads, then the damp" value={rain.dried} min={0} max={300} step={5} unit=" s" reset={0} oninput={(v) => rainBatch.push('dried', v)} />
      {#if rain.enabled && !rain.busy && rain.landed > 0}
        <div class="muted small">{rain.beads} beads, {rain.runs} runs{rain.dripped ? `, ${rain.dripped} dripped off` : ''}</div>
      {/if}
    </Section>
  {/if}

  {#if !anything}
    <div class="empty">Nothing on {prop?.name ?? 'this figure'} simulates.<br /><span class="muted">Physics mode, soft flesh and contact come with a DAZ figure; cloth with clothing set to simulate.</span></div>
  {/if}
{/if}

<style>
  .parts {
    margin: 6px 0 2px;
  }

  .parts summary {
    cursor: pointer;
    padding: 4px 0;
  }

  .pins {
    margin-top: 8px;
  }

  .pin {
    padding: 2px 0 2px 8px;
  }

  .pin .icon {
    width: 22px;
    min-height: 22px;
  }
</style>
