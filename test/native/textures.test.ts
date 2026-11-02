import { beforeEach, describe, expect, it, vi } from 'vitest'

// A garment's maps as the Wardrobe tab changes them: the file dialog, the Rust shell's commands, the
// renderer client and the app, faked.
const fake = vi.hoisted(() => ({
  open: vi.fn(),
  importTexture: vi.fn(),
  imagesInfo: vi.fn(),
  ensureFabrics: vi.fn(),
  mountAll: vi.fn(),
  contentDirs: vi.fn(),
  app: { settings: { lastTextureDir: null as string | null }, notify: vi.fn(), updateSettings: vi.fn() },
  native: { cmd: vi.fn(), waitJob: vi.fn() },
}))
vi.mock('@tauri-apps/plugin-dialog', () => ({ open: fake.open }))
vi.mock('../../src/lib/ipc', () => ({
  FolderSource: { mountAll: fake.mountAll },
  importTexture: fake.importTexture,
  imagesInfo: fake.imagesInfo,
  ensureFabrics: fake.ensureFabrics,
  splitPath: (p: string) => {
    const n = p.replace(/\\/g, '/')
    const i = n.lastIndexOf('/')
    return { dir: n.slice(0, i), name: n.slice(i + 1) }
  },
}))
vi.mock('../../src/lib/actions', () => ({ contentDirs: fake.contentDirs }))
vi.mock('../../src/lib/state/app.svelte', () => ({ app: fake.app }))
vi.mock('../../src/lib/state/native.svelte', () => ({ native: fake.native }))

import { fabricsReady, imageInfo, librarySource, pickTexture, replaceMap, resetTextureCaches, setMap, thumbUrl } from '../../src/lib/native/textures'
import { SLOTS } from '../../src/lib/textureSlots'

const base = SLOTS[0]
const normal = SLOTS.find((s) => s.key === 'normal')!
const source = (rootId: string) => ({ rootId, url: (rel: string, size?: number) => `http://model.localhost/${rootId}${rel}?s=${size}` })

beforeEach(() => {
  resetTextureCaches()
  for (const f of [fake.open, fake.importTexture, fake.imagesInfo, fake.ensureFabrics, fake.mountAll, fake.contentDirs, fake.app.notify, fake.app.updateSettings, fake.native.cmd, fake.native.waitJob]) f.mockReset()
  fake.app.settings.lastTextureDir = null
  fake.contentDirs.mockResolvedValue(['C:/assets/daz', 'D:/DAZ'])
  fake.mountAll.mockImplementation(async () => source('r3'))
  fake.native.cmd.mockResolvedValue(null)
})

describe('picking a map', () => {
  it('asks for an image where the last one came from, and remembers its folder', async () => {
    fake.app.settings.lastTextureDir = 'D:/Textures'
    fake.open.mockResolvedValue('E:\\Downloads\\denim.png')
    expect(await pickTexture(base)).toBe('E:/Downloads/denim.png')
    const asked = fake.open.mock.calls[0][0]
    expect(asked).toMatchObject({ multiple: false, defaultPath: 'D:/Textures', title: 'Choose a base colour map' })
    expect(asked.filters[0].extensions).toContain('tga')
    expect(fake.app.updateSettings).toHaveBeenCalledWith({ lastTextureDir: 'E:/Downloads' })
  })

  it('does nothing when the dialog is cancelled', async () => {
    fake.open.mockResolvedValue(null)
    expect(await replaceMap('p:1', ['m:2'], base)).toBe(false)
    expect(fake.app.updateSettings).not.toHaveBeenCalled()
    expect(fake.importTexture).not.toHaveBeenCalled()
    expect(fake.native.cmd).not.toHaveBeenCalled()
  })

  it("copies the picked file into the library through the content folders' root, then sets it", async () => {
    fake.open.mockResolvedValue('E:/Downloads/denim.png')
    fake.importTexture.mockResolvedValue('/Runtime/Textures/FigureViewer/User/0123456789abcdef/denim.png')
    expect(await replaceMap('p:1', ['m:2', 'm:3'], normal)).toBe(true)
    expect(fake.mountAll).toHaveBeenCalledWith(['C:/assets/daz', 'D:/DAZ'])
    expect(fake.importTexture).toHaveBeenCalledWith('E:/Downloads/denim.png', 'r3')
    expect(fake.native.cmd).toHaveBeenCalledWith('material.set', { prop: 'p:1', material: ['m:2', 'm:3'], values: { normalMap: '/Runtime/Textures/FigureViewer/User/0123456789abcdef/denim.png' } })
  })

  it('says why a file could not be used, and sets nothing', async () => {
    fake.open.mockResolvedValue('E:/Downloads/notes.png')
    fake.importTexture.mockRejectedValue(new Error('not an image'))
    expect(await replaceMap('p:1', ['m:2'], base)).toBe(false)
    expect(fake.app.notify).toHaveBeenCalledWith('Could not use notes.png: not an image', 'error', 8000)
    expect(fake.native.cmd).not.toHaveBeenCalled()
  })
})

describe('setting a map', () => {
  it('waits for the bake when the renderer answers with a job', async () => {
    fake.native.cmd.mockResolvedValue({ job: 4 })
    fake.native.waitJob.mockResolvedValue({ state: 'done' })
    expect(await setMap('p:1', ['m:2'], base, '')).toBe(true)
    expect(fake.native.cmd).toHaveBeenCalledWith('material.set', { prop: 'p:1', material: ['m:2'], values: { baseMap: '' } })
    expect(fake.native.waitJob).toHaveBeenCalledWith(4)
  })

  it('says why the renderer refused it', async () => {
    fake.native.cmd.mockRejectedValue(new Error('Chair is a model'))
    expect(await setMap('p:1', ['m:2'], normal, null)).toBe(false)
    expect(fake.app.notify).toHaveBeenCalledWith('Could not restore the normal map: Chair is a model', 'error', 8000)
  })

  it('sends nothing without surfaces', async () => {
    expect(await setMap('p:1', [], base, '')).toBe(false)
    expect(fake.native.cmd).not.toHaveBeenCalled()
  })
})

describe('thumbnails and sizes', () => {
  it('mounts the content folders once per folder list, and again after it changes', async () => {
    expect(await thumbUrl('/Runtime/Textures/a.png')).toBe('http://model.localhost/r3/Runtime/Textures/a.png?s=96')
    await thumbUrl('/Runtime/Textures/b.png')
    expect(fake.mountAll).toHaveBeenCalledTimes(1)
    fake.contentDirs.mockResolvedValue(['C:/assets/daz'])
    await librarySource()
    expect(fake.mountAll).toHaveBeenCalledTimes(2)
  })

  it('gives url() a rel as a path: the topic writes it percent-encoded, as DSON does', async () => {
    expect(await thumbUrl('/Runtime/Textures/My%20Shop/a.png')).toBe('http://model.localhost/r3/Runtime/Textures/My Shop/a.png?s=96')
    expect(await thumbUrl('/Runtime/Textures/100%/a.png')).toBe('http://model.localhost/r3/Runtime/Textures/100%/a.png?s=96')
  })

  it('has no thumbnail without content folders or a path', async () => {
    fake.contentDirs.mockResolvedValue([])
    expect(await thumbUrl('/Runtime/Textures/a.png')).toBeNull()
    expect(await thumbUrl('')).toBeNull()
  })

  it('asks for each size once, the new ones together', async () => {
    const a = { width: 2048, height: 2048, bytes: 5_300_000, format: 'png' }
    const b = { width: 512, height: 512, bytes: 1000, format: 'jpeg' }
    fake.imagesInfo.mockResolvedValueOnce([a, null])
    expect(await imageInfo(['/T/a.png', '/T/missing.png'])).toEqual([a, null])
    expect(fake.imagesInfo).toHaveBeenCalledWith('r3', ['/T/a.png', '/T/missing.png'])
    fake.imagesInfo.mockResolvedValueOnce([b])
    // the same file in another case, with backslashes, is the same file
    expect(await imageInfo(['\\T\\A.png', '/T/b.png', ''])).toEqual([a, b, null])
    expect(fake.imagesInfo).toHaveBeenCalledTimes(2)
    expect(fake.imagesInfo).toHaveBeenLastCalledWith('r3', ['/T/b.png'])
  })

  it('asks again for sizes that failed to come', async () => {
    fake.imagesInfo.mockRejectedValueOnce(new Error('renderer gone'))
    expect(await imageInfo(['/T/a.png'])).toEqual([null])
    await Promise.resolve()
    fake.imagesInfo.mockResolvedValueOnce([{ width: 1, height: 1, bytes: 1, format: 'png' }])
    expect((await imageInfo(['/T/a.png']))[0]?.width).toBe(1)
  })

  it('makes the fabrics once, and again after a failure', async () => {
    fake.ensureFabrics.mockRejectedValueOnce(new Error('disk full')).mockResolvedValue(undefined)
    await expect(fabricsReady()).rejects.toThrow('disk full')
    await fabricsReady()
    await fabricsReady()
    expect(fake.ensureFabrics).toHaveBeenCalledTimes(2)
  })
})
