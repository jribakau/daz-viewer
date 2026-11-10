<script lang="ts">
  // How a row of the Wardrobe sits on the figure: whether it simulates (Cloth, or Gravity on hair:
  // every part of a set that can, as one step of the history), how much shape draped cloth keeps, how
  // much body falling hair keeps (Volume), how skin tight the collider pulls a garment
  // (figure/wardrobe/collider.hpp: in as far as this says, again as the pose changes, over whatever
  // is worn under it), and, for a garment made for another generation, which way it took the figure's
  // shape (docs/wardrobe-plan.md step 4a: the common layer, or the old fit).
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import { frameBatch } from '../lib/frameBatch'
  import { oneStep } from '../lib/native/oneStep'
  import { clothStrength, clothSwitch, keepShape, STRAND_VOLUME, wornEntryState, type WornEntry, type WornPiece } from '../lib/wornSurfaces'
  import Section from './ui/Section.svelte'
  import Slider from './Slider.svelte'
  import Switch from './ui/Switch.svelte'

  interface Props {
    figure: string
    entry: WornEntry
    /** The figure's Collide with body: skin tight needs it. */
    collision: boolean
  }
  let { figure, entry, collision }: Props = $props()

  const fail = (e: unknown) => app.notify(`Could not change ${entry.label}: ${(e as Error).message ?? e}`, 'error', 8000)
  const now = $derived(wornEntryState(entry))
  const sw = $derived(now.able.length ? clothSwitch(now.able[0].item) : null)
  const anyDraped = $derived(now.draped.length > 0)
  // a piece draped as cloth keeps a shape; strands have Volume instead
  const shaped = $derived(now.draped.filter((p) => !p.item.cloth?.strands))
  const tight = $derived(entry.pieces.filter((p) => p.item.collision))
  // made for another generation, where the common fit does something for it: there is a choice of fit
  const fits = $derived(entry.pieces.filter((p) => p.item.fit?.able))
  const many = $derived(entry.pieces.length > 1)
  const named = (label: string, p: WornPiece) => (many ? `${label} · ${p.item.label ?? p.id}` : label)

  // a command for each piece it changes, as one step of the history
  const onPieces = (label: string, pieces: WornPiece[], args: Record<string, unknown>) =>
    oneStep((c, a) => native.cmd(c, a), label, pieces.map((p) => ['wardrobe.cloth', { prop: figure, item: p.id, ...args }]), fail)

  // skin tight follows the drag: the newest amount of each piece, at most once a frame
  const batch = frameBatch<number>((latest) => Promise.all([...latest].map(([item, amount]) => native.cmd('wardrobe.tight', { prop: figure, item, amount }).catch(fail))))
  $effect(() => () => batch.flush())
</script>

{#if sw || tight.length || fits.length}
  <Section title="Fit" id="wardrobe.fit">
    {#if sw}
      <Switch
        label={`${sw.label}${anyDraped && now.draped.length < now.able.length ? ` ${now.draped.length}/${now.able.length}` : ''}`}
        title={many ? `${sw.title}. On a set, every part that can` : sw.title}
        checked={anyDraped}
        onchange={(on) =>
          onPieces(
            `${sw.label} ${on ? 'on' : 'off'}: ${entry.label}`,
            now.able.filter((p) => !!p.item.cloth?.on !== on),
            { on },
          )}
      />
    {/if}
    {#each shaped as p (p.id)}
      {@const cloth = p.item.cloth!}
      <Slider
        label={named('Keep shape', p)}
        title={`Left moves as cloth, right follows the body. ${(cloth.loosest ?? 1) > 1 ? 'A quarter along' : 'The left end'} is as its file has it`}
        value={keepShape(cloth)}
        step={0.05}
        reset={keepShape({ strength: 1, loosest: cloth.loosest })}
        onchange={(keep) => native.cmd('wardrobe.cloth', { prop: figure, item: p.id, strength: clothStrength(keep, cloth.loosest) }).catch(fail)}
      />
    {/each}
    {#if now.strands.length}
      <Slider
        label="Volume"
        title="How much body the hair keeps against gravity: 0 droops the most, 1 stays fullest"
        value={now.strands[0].item.cloth?.volume ?? STRAND_VOLUME}
        step={0.05}
        reset={STRAND_VOLUME}
        onchange={(volume) => onPieces(`Volume: ${entry.label}`, now.strands, { volume })}
      />
    {/if}
    {#each tight as p (p.id)}
      <Slider
        label={named('Skin tight', p)}
        value={p.item.tight ?? 0}
        reset={0}
        disabled={!!p.item.cloth?.on || !collision}
        title="Pulls the garment onto the body: 0 as it was made, 1 on the skin. Fabric hanging more than a few centimetres off stays free, and skin fully under opaque fabric isn't drawn, so it can't show through."
        oninput={(x) => batch.push(p.id, x)}
      />
    {/each}
    {#each fits as p (p.id)}
      <Switch
        label={named('Common fit', p)}
        tag="Experimental"
        title="How a garment made for another figure takes this one's shape and bends with it. On: cloth near the skin keeps the height it had over the body it was made on, and bends as the skin under it does. A Skyrim outfit keeps its fit and takes the bending. Off: the old fit. The item is put on again, which takes a moment."
        checked={!!p.item.fit?.common}
        onchange={(on) => native.cmd('wardrobe.fit', { prop: figure, item: p.id, fit: on ? 'common' : 'old' }).catch(fail)}
      />
    {/each}
    {#if fits.some((p) => p.item.fit?.common && p.item.fit.by === 'old')}
      <p class="hint">The common fit couldn't fit it, so it has the old fit: the note it went on with says why.</p>
    {/if}
    {#if tight.length && !collision}
      <p class="hint">Skin tight needs Collide with body, which is off for this figure.</p>
    {:else if tight.some((p) => p.item.cloth?.on)}
      <p class="hint">Draped by dForce, it fits by the simulation instead of Skin tight.</p>
    {/if}
  </Section>
{/if}
