<script lang="ts">
  // Which prop a panel edits, once the scene has more than one it could be: the panels follow the
  // selection (the Scene tab, a click in the viewport).
  import { native } from '../lib/state/native.svelte'

  interface Props {
    /** the prop the panel edits */
    id: string | null
    /** the kinds it could be: only figures for Morphs and Pose */
    kinds: string[]
  }
  let { id, kinds }: Props = $props()

  const candidates = $derived(native.props.filter((p) => kinds.includes(p.kind)))
  const name = $derived(native.prop(id)?.name ?? null)
</script>

{#if candidates.length > 1}
  <div class="target muted">
    <b>{name ?? 'Choose one'}</b>
    <select
      value={name ? id : ''}
      onchange={(e) => e.currentTarget.value && native.cmd('select', { prop: e.currentTarget.value }, { touch: false }).catch(() => {})}
      title={name ? 'Edit another one' : 'Which one to edit'}
    >
      {#if !name}<option value="" disabled>Choose…</option>{/if}
      {#each candidates as p (p.id)}<option value={p.id}>{p.name}</option>{/each}
    </select>
  </div>
{/if}

<style>
  .target {
    display: flex;
    align-items: center;
    gap: 8px;
    padding: 6px 12px;
    border-bottom: 1px solid var(--line);
    font-size: 12px;
  }

  .target b {
    color: var(--text);
    font-weight: 500;
    flex: 1;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  select {
    max-width: 50%;
  }
</style>
