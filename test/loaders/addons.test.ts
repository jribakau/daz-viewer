import { describe, expect, it } from 'vitest'
import { postLoadAddons } from '../../src/lib/loaders/dson/addons'

const addon = (asset: string, file: string, preset?: string) => ({
  type: 'settings',
  value: {
    AssetName: asset,
    AssetFile: file,
    ...(preset ? { Presets: { type: 'settings', value: { Mat: { type: 'settings', value: { PresetFile: preset, SelectAddon: false } } } } } : {}),
  },
})

describe('postLoadAddons', () => {
  it('reads the Character Addon Loader list', () => {
    const doc = {
      scene: {
        extra: [
          { type: 'studio/scene_data/whatever' },
          {
            type: 'scene_post_load_script',
            script: 'data/Daz 3D/Genesis 9/Base/Tools/Utilities/Character Addon Loader.dse',
            settings: {
              PostLoadAddons: {
                type: 'settings',
                value: {
                  'Follower/Attachment/Head/Face/Eyes': addon('Genesis9Eyes', 'data/Daz 3D/Genesis 9/Genesis 9 Eyes/Tools/Script Loads/Genesis 9 Eyes.duf', '/People/Genesis 9/Characters/X/Skin.duf'),
                  'Follower/Attachment/Head/Face/Mouth': addon('Genesis9Mouth', '\\data\\Daz 3D\\Genesis 9\\Genesis 9 Mouth\\Tools\\Script Loads\\Genesis 9 Mouth.duf'),
                  broken: { type: 'settings', value: { AssetName: 'NoFile' } },
                },
              },
              RunOnce: { type: 'bool', value: true },
            },
          },
        ],
      },
    }
    expect(postLoadAddons(doc)).toEqual([
      { name: 'Genesis9Eyes', file: 'data/Daz 3D/Genesis 9/Genesis 9 Eyes/Tools/Script Loads/Genesis 9 Eyes.duf', presets: ['People/Genesis 9/Characters/X/Skin.duf'] },
      { name: 'Genesis9Mouth', file: 'data/Daz 3D/Genesis 9/Genesis 9 Mouth/Tools/Script Loads/Genesis 9 Mouth.duf', presets: [] },
    ])
  })

  it('is empty for files without the script', () => {
    expect(postLoadAddons({ scene: { nodes: [] } })).toEqual([])
    expect(postLoadAddons(null)).toEqual([])
  })
})
