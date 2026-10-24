<script lang="ts">
  // Three numbers on a row (a position, a rotation, a scale): each is a text field, Enter or
  // leaving it applies, Escape gives up, the arrow keys step it (Shift: ten steps). A drag on the
  // axis letter scrubs the value.
  import type { Vec3 } from '../lib/native/props'

  interface Props {
    label: string
    value: Vec3
    step?: number
    digits?: number
    unit?: string
    /** One number for all three (a uniform scale), shown when the three are equal. */
    linked?: boolean
    /** The smallest value taken, typed or scrubbed (a scale above 0). */
    min?: number
    /** Says what the numbers are, on the label. */
    title?: string
    onchange: (v: Vec3) => void
  }

  let { label, value, step = 0.01, digits = 3, unit = '', linked = false, min = -Infinity, title, onchange }: Props = $props()

  const axes = ['X', 'Y', 'Z'] as const
  let editing = $state<number | null>(null)
  let draft = $state('')

  const fmt = (n: number) => (Object.is(Math.round(n * 10 ** digits) / 10 ** digits, -0) ? 0 : Math.round(n * 10 ** digits) / 10 ** digits).toFixed(digits)

  function set(i: number, n: number) {
    if (!Number.isFinite(n)) return
    n = Math.max(min, n)
    const next: Vec3 = linked ? [n, n, n] : [...value]
    if (!linked) next[i] = n
    onchange(next)
  }

  function commit(i: number) {
    if (editing !== i) return
    editing = null
    const text = draft.trim().replace(',', '.')
    const bare = unit && text.endsWith(unit) ? text.slice(0, -unit.length) : text
    const n = bare === '' ? NaN : Number(bare)
    if (Number.isFinite(n) && n !== value[i]) set(i, n)
  }

  function key(e: KeyboardEvent, i: number) {
    if (e.key === 'Enter') (e.currentTarget as HTMLInputElement).blur()
    else if (e.key === 'Escape') {
      editing = null
      ;(e.currentTarget as HTMLInputElement).blur()
    } else if (e.key === 'ArrowUp' || e.key === 'ArrowDown') {
      e.preventDefault()
      // from the number shown: the renderer's answer to the last step may not be back yet
      const shown = editing === i ? Number(draft) : NaN
      const n = Math.max(min, (Number.isFinite(shown) ? shown : value[i]) + (e.key === 'ArrowUp' ? 1 : -1) * step * (e.shiftKey ? 10 : 1))
      // still editing: what is typed next commits on Enter or blur
      draft = fmt(n)
      set(i, n)
    }
  }

  // scrubbing: a pixel is a step, Shift ten
  function scrub(e: PointerEvent, i: number) {
    const el = e.currentTarget as HTMLElement
    el.setPointerCapture(e.pointerId)
    const x0 = e.clientX
    const v0 = value[i]
    const move = (m: PointerEvent) => set(i, v0 + Math.round(m.clientX - x0) * step * (m.shiftKey ? 10 : 1))
    // a drag can also end by losing the pointer (a window switch, a cancelled pen)
    const up = () => {
      el.removeEventListener('pointermove', move)
      el.removeEventListener('pointerup', up)
      el.removeEventListener('pointercancel', up)
      el.removeEventListener('lostpointercapture', up)
    }
    el.addEventListener('pointermove', move)
    el.addEventListener('pointerup', up)
    el.addEventListener('pointercancel', up)
    el.addEventListener('lostpointercapture', up)
  }
</script>

<div class="vec3">
  <span class="label" {title}>{label}</span>
  {#each linked ? [0] : [0, 1, 2] as i (i)}
    <label class="axis">
      <!-- svelte-ignore a11y_no_static_element_interactions -->
      <span class="letter {linked ? '' : axes[i].toLowerCase()}" onpointerdown={(e) => scrub(e, i)} title="Drag to change">{linked ? '⇔' : axes[i]}</span>
      <input
        type="text"
        aria-label={linked ? label : `${label} ${axes[i]}`}
        value={editing === i ? draft : fmt(value[i]) + unit}
        onfocus={(e) => {
          const input = e.currentTarget
          editing = i
          draft = fmt(value[i])
          requestAnimationFrame(() => input.select())
        }}
        oninput={(e) => (draft = e.currentTarget.value)}
        onblur={() => commit(i)}
        onkeydown={(e) => key(e, i)}
      />
    </label>
  {/each}
</div>

<style>
  .vec3 {
    display: grid;
    grid-template-columns: 64px repeat(3, minmax(0, 1fr));
    gap: 4px;
    align-items: center;
    margin: 3px 0;
  }

  .label {
    color: var(--muted);
  }

  .axis {
    display: flex;
    align-items: center;
    background: var(--bg);
    border: 1px solid var(--line);
    border-radius: 4px;
    min-width: 0;
  }

  .axis:focus-within {
    border-color: var(--accent);
  }

  .letter {
    padding: 0 4px;
    font-size: 10px;
    font-weight: 600;
    color: var(--muted);
    cursor: ew-resize;
    user-select: none;
  }

  .letter.x {
    color: #e5616a;
  }

  .letter.y {
    color: #57c27a;
  }

  .letter.z {
    color: #4da3ff;
  }

  input {
    width: 100%;
    min-width: 0;
    border: none !important;
    background: transparent !important;
    padding: 3px 4px 3px 0 !important;
    text-align: right;
    font-variant-numeric: tabular-nums;
  }
</style>
