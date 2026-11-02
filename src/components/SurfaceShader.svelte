<script lang="ts">
  // A surface's shader in the Wardrobe and Material tabs: the library's shader presets as a searchable
  // grid by pack (DAZ's metals, glass and car paint; a fabric pack's), each put on the surface picked or
  // on all those being edited together. A whole one replaces the surface, its maps included; a pack's
  // tilings and colours go over it; "As it came" takes it all off. Undo and scene files follow.
  import { library } from '../lib/state/library.svelte'
  import { chooseShader } from '../lib/native/shaders'
  import { currentShader, shaderOptions } from '../lib/shaderPresets'
  import type { MaterialItem } from '../lib/native/materials'
  import PresetChooser from './PresetChooser.svelte'
  import Section from './ui/Section.svelte'

  interface Props {
    prop: string
    /** The surface shown. */
    item: MaterialItem
    /** Every surface a choice goes to, by id. */
    targets: string[]
  }
  let { prop, item, targets }: Props = $props()

  const groups = $derived(library.shaders)
  const now = $derived(currentShader(item.shaderPreset, groups))
</script>

<Section title="Shader" id="material.shader">
  <PresetChooser
    id="shader"
    noun="shaders"
    sub=""
    libraryKind="utilities"
    {now}
    ownCaption="Its own material"
    presetCaption="Shader preset"
    presets={{ fitting: groups, unmarked: [] }}
    also={shaderOptions(item.shaderPreset)}
    ownThumb={null}
    ownLabel="As it came"
    ownHint="This surface's own material, with no shader preset on it"
    figureName={item.name}
    ready={true}
    onpick={(rel) => chooseShader(prop, targets, rel)}
  />
</Section>
