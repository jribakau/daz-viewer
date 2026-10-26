<script lang="ts">
  // Which prop a panel edits, once the scene has more than one it could be: the panels follow the
  // selection (the Scene tab, a click in the viewport).
  import { native } from '../lib/state/native.svelte'
  import Icon from './ui/Icon.svelte'

  interface Props {
    /** the prop the panel edits */
    id: string | null
    /** the kinds it could be: only figures for Morphs and Pose */
    kinds: string[]
  }
  let { id, kinds }: Props = $props()

  const candidates = $derived(native.props.filter((p) => kinds.includes(p.kind)))
  const target = $derived(native.prop(id))
</script>

{#if candidates.length > 1}
  <div class="target">
    <span class="ic" class:figure={target?.kind === 'figure'}><Icon name={target?.kind === 'model' ? 'cube' : 'figure'} size={14} /></span>
    <span class="muted">Editing</span>
    <select
      value={target ? id : ''}
      onchange={(e) => e.currentTarget.value && native.cmd('select', { prop: e.currentTarget.value }, { touch: false }).catch(() => {})}
      title={target ? 'Edit another one' : 'Which one to edit'}
      aria-label="Which one to edit"
    >
      {#if !target}<option value="" disabled>Choose…</option>{/if}
      {#each candidates as p (p.id)}<option value={p.id}>{p.name}</option>{/each}
    </select>
  </div>
{/if}

<style>
  .target {
    display: flex;
    align-items: center;
    gap: 8px;
    padding: 8px 14px;
    background: var(--panel-2);
    border-bottom: 1px solid var(--line);
    font-size: 12px;
  }

  .ic {
    display: inline-flex;
    color: var(--kind-model);
  }

  .ic.figure {
    color: var(--kind-figure);
  }

  select {
    flex: 1;
    min-width: 0;
    font-weight: 500;
  }
</style>
