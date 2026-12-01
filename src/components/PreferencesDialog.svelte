<script lang="ts">
  // Preferences: how the app works rather than how the scene looks. Where the DAZ content library is
  // and how items from it are installed and worn, whether the viewport uses an HDR display's range, and
  // the two caches the app keeps on disk: DAZ textures compressed for the GPU, and the shaders RTX
  // compiled for this GPU and driver. Opened
  // from the toolbar's gear, the File menu or Ctrl+, (commands.svelte.ts).
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import { chooseLibraryRoot } from '../lib/actions'
  import { textureCacheInfo, clearTextureCache, setTextureCacheCap, shaderCacheInfo, clearShaderCache, inTauri, type BackgroundIdle } from '../lib/ipc'
  import { open, ask } from '@tauri-apps/plugin-dialog'
  import { trapFocus } from '../lib/trapFocus'
  import Section from './ui/Section.svelte'
  import SelectField from './ui/SelectField.svelte'
  import Switch from './ui/Switch.svelte'
  import Icon from './ui/Icon.svelte'

  const S = $derived(app.settings)

  // compressed texture cache: size on disk (a listing of the folder), refreshed when the dialog opens
  // and when the renderer's loads finish, not on every scene change (a gizmo drag is one per frame)
  let cacheInfo = $state<{ files: number; bytes: number; dir: string } | null>(null)
  const refreshCache = () => textureCacheInfo().then((i) => (cacheInfo = i), () => (cacheInfo = null))
  const working = $derived(!!native.runningJob)
  $effect(() => {
    if (!working) refreshCache()
  })
  async function clearCache() {
    // a file the renderer still has open can't be deleted on Windows: say what was left
    await clearTextureCache().catch((e) => app.notify(`Texture cache: ${(e as Error).message ?? e}`, 'warn', 8000))
    refreshCache()
  }
  const CACHE_GB = [5, 10, 20, 50, 100].map((g) => ({ value: g, label: `${g} GB` }))
  const BACKGROUND_IDLE_OPTIONS: { value: BackgroundIdle; label: string }[] = [
    { value: 'unfocused', label: 'When another window is active' },
    { value: 'minimized', label: 'Only when minimized' },
    { value: 'off', label: 'Never' },
  ]
  // the folder is read when the app starts: until then the cache is where it was
  const cacheMovePending = $derived(!!cacheInfo && (S.textureCacheDir ? !cacheInfo.dir.startsWith(S.textureCacheDir) : cacheInfo.dir.includes('fv-texture-cache')))
  async function setCacheCap(gb: number) {
    app.updateSettings({ textureCacheGb: gb })
    await setTextureCacheCap(gb).catch((e) => app.notify(`Texture cache: ${(e as Error).message ?? e}`, 'error'))
    refreshCache()
  }
  /** Moves the cache to a folder of the user's choosing (null: back beside the library), from the next start. */
  async function moveCache(dir: string | null) {
    if (dir === (S.textureCacheDir ?? null)) return
    const where = dir ? `a folder in ${dir}` : 'beside the library'
    if (!(await ask(`The texture cache moves to ${where} the next time the app starts. What is cached now is cleared, and textures are compressed again as they load.`, { title: 'Move the texture cache', okLabel: 'Move' }))) return
    await clearTextureCache().catch(() => {})
    app.updateSettings({ textureCacheDir: dir })
    refreshCache()
  }
  async function pickCacheDir() {
    const picked = await open({ directory: true, title: 'Folder for the texture cache', defaultPath: S.textureCacheDir ?? undefined })
    if (typeof picked === 'string') await moveCache(picked)
  }
  // the renderer's shader cache: it writes there while it runs, so clearing restarts it
  let shaderCache = $state<{ files: number; bytes: number } | null>(null)
  let clearingShaders = $state(false)
  const refreshShaderCache = () => shaderCacheInfo().then((i) => (shaderCache = i), () => (shaderCache = null))
  refreshShaderCache()
  async function clearShaders() {
    // it restarts the renderer, which closes the scene: what isn't saved is offered back from its crash copy
    const unsaved = native.unsaved ? ' The scene has changes that were not saved; the renderer offers them back when it starts.' : ''
    if (native.props.length && !(await ask(`Clearing the shader cache restarts the renderer, which closes the scene.${unsaved}`, { title: 'Clear the shader cache', kind: 'warning', okLabel: 'Clear and restart' }))) return
    clearingShaders = true
    const { width, height } = native.size
    try {
      await native.stop()
      await clearShaderCache()
    } catch (e) {
      app.notify(`Shader cache: ${(e as Error).message ?? e}`, 'error')
    } finally {
      await native.start(width || 1280, height || 720)
      clearingShaders = false
      refreshShaderCache()
    }
  }

  const gb = (b: number) => (b >= 1e9 ? `${(b / 1e9).toFixed(1)} GB` : `${Math.round(b / 1e6)} MB`)

  // a shader cache being cleared restarts the renderer: the dialog stays until it is back
  const close = () => {
    if (!clearingShaders) app.prefsOpen = false
  }
  function onKey(e: KeyboardEvent) {
    if (e.key === 'Escape') close()
  }
</script>

<svelte:window onkeydown={onKey} />

<div class="backdrop" role="presentation" onclick={(e) => e.target === e.currentTarget && close()}>
  <div class="panel" role="dialog" aria-modal="true" aria-label="Preferences" tabindex="-1" use:trapFocus={{ initial: 'button.close' }}>
    <header class="row">
      <span class="badge-icon"><Icon name="settings" size={16} /></span>
      <h2>Preferences</h2>
      <div class="grow"></div>
      <button class="ghost icon close" onclick={close} disabled={clearingShaders} aria-label="Close" title="Close (Esc)"><Icon name="close" size={15} /></button>
    </header>

    <div class="body">
      <Section title="DAZ content library">
        <div class="library">
          <span class="path" class:muted={!S.dazLibraryRoot} title={S.dazLibraryRoot ?? undefined}>{S.dazLibraryRoot ?? 'Not set'}</span>
          <button onclick={chooseLibraryRoot}><Icon name="folder" size={14} />{S.dazLibraryRoot ? 'Change…' : 'Choose…'}</button>
          {#if S.dazLibraryRoot}<button
              onclick={() => {
                app.prefsOpen = false
                app.openLibrary('daz')
              }}>Browse</button
            >{/if}
        </div>
        <p class="hint">Where .duf figures, clothing and their textures are found, besides the installed packages.</p>
        <Switch
          label="Iray materials for 3Delight items"
          title="An older item worn from the Library takes its installed Iray material preset when one keeps its look (the same textures). The Wardrobe's colours put it back as worn"
          checked={S.autoIrayPresets}
          onchange={(on) => app.updateSettings({ autoIrayPresets: on })}
        />
        <Switch
          label="Compress geometry on install"
          title="Plain-text .dsf and .duf files are gzipped as they are installed, at about a quarter of the size. DAZ Studio and this app read them either way. The Library's Packages list can compact what is already installed"
          checked={S.compressInstalls}
          onchange={(on) => app.updateSettings({ compressInstalls: on })}
        />
      </Section>

      <Section title="Display">
        <Switch
          label="HDR viewport"
          title="On a display Windows shows in HDR (Settings › Display › Use HDR), the viewport is shown in HDR: the look stays as it is, and highlights the tone mapping squeezed under white rise towards the display's peak. Its white is Windows' SDR content brightness, as the panels' is. Saved images and exports stay SDR"
          checked={S.hdrDisplay}
          onchange={(on) => {
            app.updateSettings({ hdrDisplay: on })
            native.cmd('params.set', { presentHdr: on }).catch((e) => console.warn('[hdr]', e))
          }}
        />
        <p class="hint">Takes effect only while the display is in HDR mode.</p>
        <SelectField
          label="Idle in the background"
          title="While the window is in the background the renderer slows to a frame a second, so the GPU and CPU are free for other apps. A still that was refining carries on where it stopped once you come back; an export in progress keeps it running at full speed"
          value={S.idleInBackground}
          options={BACKGROUND_IDLE_OPTIONS}
          onchange={(v) => {
            app.updateSettings({ idleInBackground: v as BackgroundIdle })
            native.background.update()
          }}
        />
      </Section>

      {#if cacheInfo}
        <Section title="Texture cache">
          <div class="cache" title="DAZ textures are decoded once, given mipmaps and BC7-compressed, and kept on disk for the renderer.">
            <span>{cacheInfo.files} textures <b>{gb(cacheInfo.bytes)}</b></span>
            {#if cacheInfo.files}<button class="ghost" onclick={clearCache}>Clear</button>{/if}
          </div>
          <SelectField label="Cache size" title="The least recently used textures are deleted when the cache grows past this" value={S.textureCacheGb} options={CACHE_GB} onchange={(v) => setCacheCap(Number(v))} />
          {#if inTauri}
            <div class="cache" title={cacheInfo.dir}>
              <span class="where">{S.textureCacheDir ? `In ${S.textureCacheDir}` : 'Beside the library'}{cacheMovePending ? ' (from the next start)' : ''}</span>
              <button class="ghost" onclick={pickCacheDir}>Move…</button>
              {#if S.textureCacheDir}<button class="ghost" onclick={() => moveCache(null)}>Default</button>{/if}
            </div>
          {/if}
        </Section>
      {/if}

      {#if shaderCache}
        <Section title="Shader cache">
          <div
            class="cache"
            title="Shaders compiled for your GPU and driver, the driver's own among them, kept so RTX starts without compiling them again. The renderer empties the driver's when it fills. Clearing restarts the renderer, which builds them again: about half a minute once."
          >
            <span>RTX shaders <b>{gb(shaderCache.bytes)}</b></span>
            {#if shaderCache.files}<button class="ghost" onclick={clearShaders} disabled={clearingShaders} title="Restarts the renderer">{clearingShaders ? 'Clearing…' : 'Clear'}</button>{/if}
          </div>
        </Section>
      {/if}
    </div>
  </div>
</div>

<style>
  .backdrop {
    z-index: 40;
  }

  .panel {
    display: flex;
    flex-direction: column;
    width: min(520px, 94vw);
    max-height: 88vh;
    background: var(--panel);
    border: 1px solid var(--line-2);
    border-radius: 14px;
    overflow: hidden;
    box-shadow: var(--shadow-2);
    animation: rise-in 0.16s var(--ease);
  }

  /* focused only to hold the keyboard when nothing in it can take the focus */
  .panel:focus {
    outline: none;
  }

  header {
    padding: 12px 14px 12px 16px;
    border-bottom: 1px solid var(--line);
  }

  .badge-icon {
    display: grid;
    place-items: center;
    width: 28px;
    height: 28px;
    border-radius: 8px;
    color: var(--accent);
    background: var(--accent-soft);
  }

  h2 {
    font-size: 15px;
    font-weight: 600;
    margin: 0 10px 0 0;
  }

  .body {
    overflow-y: auto;
    padding-bottom: 6px;
  }

  .cache {
    display: flex;
    align-items: center;
    gap: 6px;
    min-height: 28px;
    color: var(--muted);
  }

  .cache > span {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .cache b {
    margin-left: 4px;
    font-weight: 500;
    color: var(--text);
  }

  .cache button {
    min-height: 22px;
    font-size: 12px;
  }

  .where {
    font-size: 12px;
  }

  .library {
    display: flex;
    align-items: center;
    gap: 6px;
  }

  .path {
    flex: 1;
    min-width: 0;
    padding: 4px 8px;
    background: var(--bg);
    border: 1px solid var(--line);
    border-radius: var(--radius);
    font-size: 12px;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
</style>
