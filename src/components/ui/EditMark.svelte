<script lang="ts">
  // The mark on a value someone changed. With `onreset` it is also the way back: a click returns the
  // value to the surface's own.
  interface Props {
    onreset?: () => void
  }
  let { onreset }: Props = $props()
</script>

{#if onreset}
  <button
    type="button"
    class="back"
    title="Changed. Click to go back to the surface's own"
    aria-label="Back to the surface's own"
    onclick={(e) => {
      // it sits in the row's label, which would hand the click to the control
      e.preventDefault()
      onreset()
    }}><span class="edit-mark"></span></button>
{:else}
  <span class="edit-mark" title="Changed"></span>
{/if}

<style>
  /* a bigger target than the dot it draws */
  .back {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    flex: none;
    width: 14px;
    height: 14px;
    min-height: 0;
    padding: 0;
    background: none;
    border: none;
  }

  .back:hover:not(:disabled) {
    background: none;
    border: none;
  }

  .back:hover .edit-mark {
    outline: 2px solid var(--accent-line);
    outline-offset: 1px;
  }
</style>
