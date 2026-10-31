<script lang="ts">
  // A setting that is on or off: its label, and a switch at the row's end, where a slider's number is.
  import EditMark from './EditMark.svelte'

  interface Props {
    label: string
    checked: boolean
    onchange: (on: boolean) => void
    title?: string
    disabled?: boolean
    /** A person changed it: marked beside the label. */
    edited?: boolean
    /** Takes the change off: the mark's click. */
    onreset?: () => void
  }
  let { label, checked, onchange, title, disabled = false, edited = false, onreset }: Props = $props()
</script>

<label class="switch-row" {title} class:disabled>
  <span class="marked"><span class="text">{label}</span>{#if edited}<EditMark {onreset} />{/if}</span>
  <input type="checkbox" class="switch" {checked} {disabled} onchange={(e) => onchange(e.currentTarget.checked)} />
</label>

<style>
  .switch-row {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: 12px;
    min-height: 28px;
    padding: 1px 0;
    cursor: pointer;
  }

  span {
    color: var(--muted);
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .switch-row:hover span {
    color: var(--text);
  }

  .disabled {
    cursor: default;
  }

  .disabled:hover span {
    color: var(--muted);
  }
</style>
