<script lang="ts">
  // The Scene tab: the scene's props (PropList), the selected one's place and settings
  // (PropInspector), and the nodes inside it as the renderer published them ("nodes/<prop>"). A
  // click on a node selects it; a click in the viewport comes back on the "selection" topic, and on a
  // set it selects the node hit (a lamp, a road), which the gizmo then moves. A node's
  // eye hides it (a set's wall, a car's roof), and the selected node can be moved or put back
  // (node.set), kept in the scene file.
  import { native } from '../lib/state/native.svelte'
  import PropList from './PropList.svelte'
  import PropInspector from './PropInspector.svelte'
  import SelectionInspector from './SelectionInspector.svelte'
  import Section from './ui/Section.svelte'
  import Icon from './ui/Icon.svelte'
  import Vec3Input from './Vec3Input.svelte'
  import { app } from '../lib/state/app.svelte'
  import { frameBatch } from '../lib/frameBatch'
  import { isDaz, type Vec3 } from '../lib/native/props'
  import type { IconName } from '../lib/ui/icons'

  interface SceneNode {
    name: string
    parent: number
    kind: string
    order: number
    depth: number
    /** hidden by node.set */
    hidden?: boolean
    /** hidden from the camera alone by node.set: it still lights and shades the scene */
    offCamera?: boolean
  }
  /** A selected node the Scene tab may change: where it is in its parent (metres, degrees), and whether it shows */
  interface NodeState {
    visible: boolean
    offCamera?: boolean
    t: Vec3
    e: Vec3
    s: Vec3
    edited: boolean
    /** a posable bone or a skinned mesh hides but doesn't move: the Pose tab, or its bones, place it */
    moves: boolean
  }
  interface Selection {
    prop?: string | null
    node?: number | null
    state?: NodeState
  }

  let filter = $state('')
  let showBones = $state(false)

  const selection = $derived(native.topics.get('selection') as Selection | undefined)
  const prop = $derived(native.prop(native.selectedProp))
  const nodes = $derived(prop ? native.propTopic<{ nodes?: Record<string, SceneNode> }>('nodes/', prop.id)?.nodes : undefined)
  const selected = $derived(selection?.prop === prop?.id ? (selection?.node ?? null) : null)

  const rows = $derived.by(() => {
    if (!nodes) return [] as { id: number; node: SceneNode }[]
    const f = filter.trim().toLowerCase()
    return Object.entries(nodes)
      .map(([id, node]) => ({ id: Number(id), node }))
      .filter((r) => (showBones || r.node.kind !== 'bone') && (!f || r.node.name.toLowerCase().includes(f)))
      .sort((a, b) => a.node.order - b.node.order)
  })

  const icons: Record<string, IconName> = { skinned: 'figure', mesh: 'cube', bone: 'pose', group: 'layers', camera: 'camera', light: 'bulb' }

  function select(id: number) {
    if (!prop) return
    native.cmd('select', { prop: prop.id, node: selected === id ? null : id }, { touch: false }).catch(() => {})
  }

  const fail = (e: unknown) => app.notify(String((e as Error).message ?? e), 'error')
  // a figure's root is the prop's own Transform; the rest of a figure's nodes, and a model's, hide
  const canHide = (id: number, node: SceneNode) => node.kind !== 'bone' && !(isDaz(prop?.kind) && node.depth === 0) && id >= 0
  function setHidden(id: number, hidden: boolean) {
    if (!prop) return
    native.cmd('node.set', { prop: prop.id, node: id, visible: hidden ? false : null }).catch(fail)
  }
  // hidden from the camera alone: looked through, and still there for the light
  function setOffCamera(id: number, offCamera: boolean) {
    if (!prop) return
    native.cmd('node.set', { prop: prop.id, node: id, offCamera }).catch(fail)
  }
  // the selected node's fields send at most once a frame, as the prop's Transform does
  const picked = $derived(selected !== null ? selection?.state : undefined)
  const nodeName = $derived(selected !== null ? nodes?.[String(selected)]?.name : undefined)
  const pending = frameBatch<unknown>((latest) => {
    const at = latest.get('at') as { prop: string; node: number } | undefined
    if (!at) return Promise.resolve()
    const transform: Record<string, unknown> = {}
    for (const [key, value] of latest) if (key !== 'at') transform[key] = value
    return native.cmd('node.set', { ...at, transform }).catch(fail)
  })
  $effect(() => () => pending.flush())
  function move(field: 't' | 'e' | 's', v: Vec3) {
    if (!prop || selected === null) return
    pending.push('at', { prop: prop.id, node: selected })
    pending.push(field, v)
  }
</script>

<PropList />

{#if native.selectedProps.length > 1}
  <SelectionInspector />
{:else if prop}
  {#key prop.id}
    <PropInspector {prop} />
  {/key}
  {#if nodes && Object.keys(nodes).length}
    <Section title="Nodes" id="scene.nodes" closed count={Object.keys(nodes).length}>
      <div class="row filter">
        <input type="search" placeholder="Filter nodes" bind:value={filter} />
        {#if prop.posable}
          <label class="row muted small"><input type="checkbox" class="switch" bind:checked={showBones} /> Bones</label>
        {/if}
      </div>
      <ul>
        {#each rows as r (r.id)}
          <li class:sel={selected === r.id} class:hidden={r.node.hidden} style:padding-left="{r.node.depth * 14 + 4}px">
            <button class="name" onclick={() => select(r.id)} title={r.node.name}>
              <span class="icon {r.node.kind}"><Icon name={icons[r.node.kind] ?? 'layers'} size={12} /></span><span class="label">{r.node.name}</span>
            </button>
            {#if canHide(r.id, r.node)}
              <button
                class="tool"
                class:off={r.node.offCamera}
                onclick={() => setOffCamera(r.id, !r.node.offCamera)}
                title={r.node.offCamera ? 'Hidden from the camera only: it still lights and shades the scene. Click to show it to the camera again' : 'Hide from the camera only: it still lights and shades the scene'}
                aria-label={r.node.offCamera ? `Show ${r.node.name} to the camera` : `Hide ${r.node.name} from the camera`}
                ><Icon name={r.node.offCamera ? 'camera-off' : 'camera'} size={13} /></button
              >
              <button class="tool" class:off={r.node.hidden} onclick={() => setHidden(r.id, !r.node.hidden)} title={r.node.hidden ? 'Show' : 'Hide'} aria-label={r.node.hidden ? `Show ${r.node.name}` : `Hide ${r.node.name}`}
                ><Icon name={r.node.hidden ? 'eye-off' : 'eye'} size={13} /></button
              >
            {/if}
          </li>
        {/each}
      </ul>
    </Section>
  {/if}
  {#if picked && picked.moves && nodeName}
    {#key selected}
      <Section title={nodeName} id="scene.node">
        {#snippet actions()}
          <button
            class="ghost"
            onclick={() => setHidden(selected!, picked.visible)}
            title={picked.visible ? 'Hide this part (H, or Delete)' : 'Show this part again (H)'}
            ><Icon name={picked.visible ? 'eye-off' : 'eye'} size={13} />{picked.visible ? 'Hide' : 'Show'}</button
          >
          <button
            class="ghost"
            onclick={() => setOffCamera(selected!, !picked.offCamera)}
            title={picked.offCamera ? 'Show this part to the camera again (Shift+H)' : 'Hide this part from the camera only: it still lights and shades the scene (Shift+H)'}
            ><Icon name={picked.offCamera ? 'camera' : 'camera-off'} size={13} />{picked.offCamera ? 'On camera' : 'Off camera'}</button
          >
          <button
            class="ghost"
            disabled={!picked.edited}
            onclick={() => native.cmd('node.set', { prop: prop.id, node: selected, transform: null, visible: null, offCamera: null }).catch(fail)}
            title="Back where its file has it, shown, and to the camera too"><Icon name="reset" size={13} />Put back</button
          >
        {/snippet}
        <Vec3Input label="Position" title="Metres from what it hangs from in the prop" value={picked.t} step={0.01} digits={3} unit="m" onchange={(v) => move('t', v)} />
        <Vec3Input label="Rotation" value={picked.e} step={1} digits={1} unit="°" onchange={(v) => move('e', v)} />
        <Vec3Input label="Scale" value={picked.s} step={0.01} digits={3} min={0.001} onchange={(v) => move('s', v)} />
      </Section>
    {/key}
  {/if}
{:else if native.props.length}
  <p class="hint pick">Select a prop to place it and change its settings: click it here or in the viewport.</p>
{/if}

<style>
  .pick {
    padding: 4px 14px;
  }

  .filter {
    margin-bottom: 6px;
  }

  .filter input {
    flex: 1;
  }

  ul {
    list-style: none;
    margin: 0 -6px;
    padding: 0;
    max-height: 420px;
    overflow-y: auto;
  }

  li {
    display: flex;
    align-items: center;
    border-radius: var(--radius);
  }

  li:hover {
    background: var(--panel-2);
  }

  li.sel {
    background: var(--accent-soft);
  }

  li.hidden .label,
  li.hidden .icon {
    color: var(--muted);
  }

  .tool {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    width: 22px;
    min-height: 22px;
    padding: 0;
    background: none;
    border: none;
    color: var(--faint);
    opacity: 0;
  }

  li:hover .tool,
  li.sel .tool,
  .tool:focus-visible,
  .tool.off {
    opacity: 1;
  }

  .tool.off {
    color: var(--muted);
  }

  .name {
    flex: 1;
    min-width: 0;
    min-height: 24px;
    display: flex;
    align-items: center;
    gap: 6px;
    padding: 2px 6px;
    background: none;
    border: none;
    text-align: left;
    font-size: 12px;
  }

  .label {
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .name:hover:not(:disabled) {
    background: none;
  }

  .icon {
    display: inline-flex;
    color: var(--faint);
  }

  .icon.skinned {
    color: var(--kind-figure);
  }

  .icon.mesh {
    color: var(--kind-model);
  }
</style>
