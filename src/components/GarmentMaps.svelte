<script lang="ts">
  // A garment surface's maps in the Wardrobe tab: a row per slot (base colour, cutout, normal, bump,
  // roughness) with its thumbnail, file, pixel size and bytes, and Replace… (an image picked from
  // disk, copied into the library when it is not in a content folder), Remove and Restore (the
  // surface's own map again). A slot the surface has no map in offers Add…; the surface's other
  // maps (translucency, a detail...) follow as they are. Changes go to the surfaces in `targets`.
  import { MAP_THUMB, imageInfo, replaceMap, setMap, thumbUrl } from '../lib/native/textures'
  import { sizeText, slotRows, type SlotRow, type TextureSlot } from '../lib/textureSlots'
  import { relKey } from '../lib/eyes'
  import type { MaterialItem } from '../lib/native/materials'

  interface Props {
    prop: string
    item: MaterialItem
    /** The surfaces a change goes to. */
    targets: string[]
  }
  let { prop, item, targets }: Props = $props()

  const rows = $derived(slotRows(item))
  const rels = $derived([...new Set(rows.map((r) => r.rel).filter((r) => r))])

  // thumbnails and sizes by relKey, filled as they come
  let thumbs = $state<Record<string, string | null>>({})
  let sizes = $state<Record<string, string | null>>({})
  // each map is asked for once while the panel shows (textures.ts caches the sizes across panels)
  const asked = new Set<string>()
  $effect(() => {
    const wanted = rels.filter((r) => !asked.has(relKey(r)))
    if (!wanted.length) return
    for (const rel of wanted) {
      asked.add(relKey(rel))
      thumbUrl(rel, MAP_THUMB)
        .then((url) => (thumbs[relKey(rel)] = url))
        .catch((e) => console.warn('map thumbnail', e))
    }
    imageInfo(wanted)
      .then((infos) => wanted.forEach((rel, i) => (sizes[relKey(rel)] = infos[i] ? sizeText(infos[i]!) : null)))
      .catch((e) => console.warn('images_info', e))
  })

  /** The slot being changed: the others wait. */
  let busy = $state<string | null>(null)
  async function run(slot: TextureSlot, change: () => Promise<boolean>) {
    if (busy !== null || !targets.length) return
    busy = slot.key
    try {
      await change()
    } finally {
      busy = null
    }
  }
  const replace = (slot: TextureSlot) => run(slot, () => replaceMap(prop, targets, slot))
  const remove = (slot: TextureSlot) => run(slot, () => setMap(prop, targets, slot, ''))
  const restore = (slot: TextureSlot) => run(slot, () => setMap(prop, targets, slot, null))

  const thumbOf = (r: SlotRow) => (r.rel ? (thumbs[relKey(r.rel)] ?? null) : null)
  const sizeOf = (r: SlotRow) => (r.rel ? sizes[relKey(r.rel)] : null)
</script>

<ul class="maps">
  {#each rows as r (r.slot?.key ?? `other:${r.label}:${r.rel}`)}
    {@const going = busy !== null && busy === r.slot?.key}
    <li class:edited={r.edited} aria-busy={going}>
      <span class="pic" class:none={r.state !== 'map'}>
        {#if r.state === 'map' && thumbOf(r)}<img src={thumbOf(r)} alt="" loading="lazy" draggable="false" />{/if}
        {#if going}<span class="spin" aria-hidden="true"></span>{/if}
      </span>
      <span class="text">
        <span class="label" title={r.slot?.title}>{r.label}{r.edited ? ' •' : ''}</span>
        {#if r.state === 'map'}
          <span class="file" title={r.rel || r.file}>{r.file || r.rel.split('/').pop()}</span>
          <span class="muted size">{going ? 'Applying…' : (sizeOf(r) ?? '')}</span>
        {:else if r.state === 'removed'}
          <span class="muted file">{going ? 'Applying…' : 'Removed'}</span>
        {:else}
          <span class="muted file">{going ? 'Applying…' : 'No map'}</span>
        {/if}
      </span>
      {#if r.slot}
        {@const slot = r.slot}
        <span class="acts">
          {#if r.state === 'map'}
            <button onclick={() => replace(slot)} disabled={busy !== null} title="Choose another image for the {slot.label.toLowerCase()} map">Replace…</button>
            <button onclick={() => remove(slot)} disabled={busy !== null} title="Go without a {slot.label.toLowerCase()} map">Remove</button>
          {:else}
            <button onclick={() => replace(slot)} disabled={busy !== null} title="Choose an image for the {slot.label.toLowerCase()} map">Add…</button>
          {/if}
          {#if r.edited}
            <button onclick={() => restore(slot)} disabled={busy !== null} title="Back to the surface's own {slot.label.toLowerCase()} map">Restore</button>
          {/if}
        </span>
      {/if}
    </li>
  {/each}
</ul>

<style>
  .maps {
    list-style: none;
    margin: 0;
    padding: 0;
    display: grid;
    gap: 6px;
  }

  li {
    display: grid;
    grid-template-columns: 48px minmax(0, 1fr) auto;
    align-items: center;
    gap: 8px;
  }

  .pic {
    position: relative;
    width: 48px;
    height: 48px;
    border-radius: 6px;
    border: 1px solid var(--line);
    background: var(--bg);
    overflow: hidden;
  }

  .pic.none {
    border-style: dashed;
  }

  .pic img {
    display: block;
    width: 100%;
    height: 100%;
    object-fit: cover;
  }

  li.edited .pic {
    border-color: var(--accent-2);
  }

  .text {
    display: grid;
    min-width: 0;
    font-size: 11px;
    line-height: 1.35;
  }

  .label {
    color: var(--text);
    font-weight: 600;
  }

  .file,
  .size {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .acts {
    display: flex;
    flex-wrap: wrap;
    justify-content: flex-end;
    gap: 4px;
    max-width: 150px;
  }

  .acts button {
    padding: 2px 7px;
    font-size: 11px;
  }

  .spin {
    position: absolute;
    inset: 12px;
    border-radius: 50%;
    border: 2px solid rgb(255 255 255 / 0.25);
    border-top-color: var(--accent);
    animation: spin 0.8s linear infinite;
  }

  @keyframes spin {
    to {
      transform: rotate(360deg);
    }
  }
</style>
