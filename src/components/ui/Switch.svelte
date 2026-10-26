<script lang="ts">
  // A setting that is on or off: its label, and a switch at the row's end, where a slider's number is.
  interface Props {
    label: string
    checked: boolean
    onchange: (on: boolean) => void
    title?: string
    disabled?: boolean
  }
  let { label, checked, onchange, title, disabled = false }: Props = $props()
</script>

<label class="switch-row" {title} class:disabled>
  <span>{label}</span>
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
