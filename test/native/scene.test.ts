import { beforeEach, describe, expect, it, vi } from 'vitest'
import { neutralMix } from '../../src/lib/lightMix'

// The renderer client and the app as openScene sees them: every command is recorded in order, and a
// load answers with a job that ends with the new prop's id.
const fake = vi.hoisted(() => ({
  sent: [] as { name: string; args: Record<string, unknown> }[],
  native: {
    applySettings: vi.fn(async () => {}),
    setSkin: vi.fn(async () => {}),
    lightingSent: vi.fn(async () => {}),
    backdropSent: vi.fn(async () => {}),
    cmd: vi.fn(),
    waitJob: vi.fn(),
    markSaved: vi.fn(),
    markUnsaved: vi.fn(),
  },
  app: {
    scenePath: 'C:/scenes/before.fvscene' as string | null,
    sceneSubdivision: null as number | null,
    settings: { subdivision: 1 },
    updateSettings: vi.fn(),
    setLighting: vi.fn(),
    setRaster: vi.fn(),
    setBackdrop: vi.fn(),
    setCamera: vi.fn(),
    notify: vi.fn(),
    lightingPreset: null as string | null,
  },
}))
vi.mock('../../src/lib/state/native.svelte', () => ({ native: fake.native }))
vi.mock('../../src/lib/state/app.svelte', () => ({ app: fake.app }))

import { adoptOpenedScene, applyNativeScene, recordProp } from '../../src/lib/native/scene'
import type { SceneFile, SceneProp } from '../../src/lib/scene/sceneFile'
import { identityGrade } from '../../src/lib/options'

const transform = { t: [0, 0, 0], r: [0, 0, 0, 1], e: [0, 0, 0], s: [1, 1, 1] }
const camera = (id: string): SceneProp => ({ id, kind: 'camera', name: id, parent: null, visible: true, transform }) as unknown as SceneProp
const figure: SceneProp = {
  id: 'p:2',
  kind: 'figure',
  name: 'Leyla 9',
  parent: null,
  visible: true,
  transform,
  source: { path: null, rel: 'People/Genesis 9/Characters/Leyla 9.duf', format: 'duf' },
  figure: {
    worn: [
      { label: 'NC Bodysuit', rel: 'People/Outfit/Outfit.duf', visible: true },
      { label: 'NC Boots', rel: 'People/Outfit/Outfit.duf', visible: true },
      { label: 'Hair', rel: 'People/Hair/Hair.duf', visible: true },
    ],
    morphs: {},
    pose: [],
    materials: {},
  },
} as unknown as SceneProp

let nextJob = 0
beforeEach(() => {
  fake.sent.length = 0
  nextJob = 0
  fake.native.cmd.mockReset()
  fake.native.cmd.mockImplementation(async (name: string, args: Record<string, unknown> = {}) => {
    fake.sent.push({ name, args })
    if (name === 'prop.add') return args.kind ? { prop: `n:${args.name}` } : { job: ++nextJob }
    if (name === 'scene.restore') return { job: ++nextJob }
    return { ok: true }
  })
  fake.native.waitJob.mockReset()
  fake.native.waitJob.mockImplementation(async (job: number) => (job === 1 ? { state: 'done', prop: 'n:figure' } : { state: 'done' }))
})

describe('adoptOpenedScene', () => {
  beforeEach(() => {
    fake.app.scenePath = 'C:/scenes/before.fvscene'
    fake.app.notify.mockReset()
    fake.native.markSaved.mockReset()
    fake.native.markUnsaved.mockReset()
  })

  it('makes a scene that came back whole its file\'s, and saved', () => {
    adoptOpenedScene('C:/scenes/a.fvscene', 'a.fvscene', [])
    expect(fake.app.scenePath).toBe('C:/scenes/a.fvscene')
    expect(fake.native.markSaved).toHaveBeenCalledWith({ quiet: true })
    expect(fake.native.markUnsaved).not.toHaveBeenCalled()
  })

  it('keeps one that did not from the file, unsaved, so a save cannot lose what is missing', () => {
    adoptOpenedScene('C:/scenes/a.fvscene', 'a.fvscene', ['Boots: not in the library', 'Hair wasn\'t added: no room'])
    expect(fake.app.scenePath).toBeNull()
    expect(fake.native.markSaved).not.toHaveBeenCalled()
    expect(fake.native.markUnsaved).toHaveBeenCalled()
    expect(fake.app.notify).toHaveBeenCalledWith('a.fvscene opened without 2 things it holds. Save asks for a new name, so that file keeps them.', 'error')
  })
})

describe('openScene', () => {
  it('reports what the renderer could not put back, and what never loaded', async () => {
    fake.native.waitJob.mockImplementation(async (job: number) =>
      job === 1 ? { state: 'done', prop: 'n:figure' } : { state: 'done', problems: ["Hair wasn't added: no room"] },
    )
    expect(await applyNativeScene({ version: 2, props: [figure] } as unknown as SceneFile)).toEqual(["Hair wasn't added: no room"])
    fake.native.waitJob.mockImplementation(async () => {
      throw new Error('it needs about 2 GB')
    })
    expect(await applyNativeScene({ version: 2, props: [figure] } as unknown as SceneFile)).toEqual(['Leyla 9: it needs about 2 GB'])
  })

  it("restores a figure as soon as it is in, before the scene's parents, order and transforms", async () => {
    await applyNativeScene({ version: 2, props: [camera('p:1'), figure, camera('p:3')] } as unknown as SceneFile)
    const names = fake.sent.map((c) => c.name)
    const restore = names.indexOf('scene.restore')
    expect(restore).toBeGreaterThan(-1)
    expect(fake.sent[restore].args.prop).toBe('n:figure')
    expect(restore).toBeLessThan(names.indexOf('scene.order'))
    expect(names.filter((n) => n === 'scene.restore')).toHaveLength(1)
  })

  it('sets the view and the skin model while the figure is still being restored', async () => {
    let restored!: () => void
    fake.native.waitJob.mockImplementation(async (job: number) => {
      if (job === 1) return { state: 'done', prop: 'n:figure' }
      await new Promise<void>((resolve) => (restored = resolve))
      return { state: 'done' }
    })
    const free = { position: [0, 1, 3], target: [0, 1, 0], lens: { focalLength: 50 } }
    fake.native.setSkin.mockClear()
    const opening = applyNativeScene({ version: 2, props: [figure], view: { free, active: null }, render: { rtxSkinMode: 'measured' } } as unknown as SceneFile)
    await vi.waitFor(() => expect(fake.native.setSkin).toHaveBeenCalled())
    expect(fake.sent.map((c) => c.name)).toContain('camera.goto')
    let done = false
    void opening.then(() => (done = true))
    await Promise.resolve()
    expect(done).toBe(false)
    restored()
    await opening
  })

  it("asks the figure's load to read its worn files, each once", async () => {
    await applyNativeScene({ version: 2, props: [figure] } as unknown as SceneFile)
    const add = fake.sent.find((c) => c.name === 'prop.add')!
    expect(add.args).toMatchObject({ rel: 'People/Genesis 9/Characters/Leyla 9.duf', prefetch: ['People/Outfit/Outfit.duf', 'People/Hair/Hair.duf'] })
  })

  it("restores a figure's tattoos and shaders from the file, and records them from the renderer", async () => {
    const tattoos = [{ rel: 'Arm.duf', on: false, opacity: 0.5 }]
    const shaders = { Shirt: { rel: 'Shader Presets/Iray/DAZ Uber/Metal - Gold.duf', options: [] } }
    const dressed = { ...figure, figure: { ...figure.figure!, tattoos, shaders } } as SceneProp
    await applyNativeScene({ version: 2, props: [dressed] } as unknown as SceneFile)
    expect(fake.sent.find((c) => c.name === 'scene.restore')!.args).toMatchObject({ tattoos, shaders })

    fake.native.cmd.mockResolvedValueOnce({ source: { rel: 'a.duf' }, worn: [], morphs: {}, pose: [], materials: {}, tattoos, shaders })
    const recorded = await recordProp({ id: 'p:2', kind: 'character', name: 'a', parent: null, visible: true, transform } as never)
    expect(recorded.figure).toMatchObject({ tattoos, shaders })
  })

  it("restores a figure's Physics mode from the file, and records it from the renderer", async () => {
    const physics = { on: true, strength: 0.5, gravity: true, letFall: false, physical: { 'head/rotation/x': 4 } }
    const secondary = { on: true, bounce: 0.6, damping: 0.3 }
    const soft = { on: true, softness: { chest: 0.8, thighs: 0.1 }, damping: 0.4 }
    const ragdoll = { ...figure, figure: { ...figure.figure!, physics, secondary, soft } } as SceneProp
    await applyNativeScene({ version: 2, props: [ragdoll] } as unknown as SceneFile)
    expect(fake.sent.find((c) => c.name === 'scene.restore')!.args).toMatchObject({ physics, secondary, soft })

    fake.native.cmd.mockResolvedValueOnce({ source: { rel: 'a.duf' }, worn: [], morphs: {}, pose: [], materials: {}, physics, secondary, soft })
    const recorded = await recordProp({ id: 'p:2', kind: 'character', name: 'a', parent: null, visible: true, transform } as never)
    expect(recorded.figure).toMatchObject({ physics, secondary, soft })
  })

  it("sends a DAZ object's kind with its add and its restore; a version 2 'figure' leaves it to the renderer", async () => {
    const set = { ...figure, id: 'p:3', kind: 'set', name: 'XI CAS', source: { path: null, rel: 'Environments/XI CAS.duf', format: 'duf' } } as SceneProp
    await applyNativeScene({ version: 3, props: [set] } as unknown as SceneFile)
    expect(fake.sent.find((c) => c.name === 'prop.add')!.args).toMatchObject({ rel: 'Environments/XI CAS.duf', kind: 'set' })
    expect(fake.sent.find((c) => c.name === 'scene.restore')!.args).toMatchObject({ kind: 'set' })

    fake.sent.length = 0
    nextJob = 0
    await applyNativeScene({ version: 2, props: [figure] } as unknown as SceneFile)
    expect(fake.sent.find((c) => c.name === 'prop.add')!.args).not.toHaveProperty('kind')
    expect(fake.sent.find((c) => c.name === 'scene.restore')!.args).not.toHaveProperty('kind')
  })

  it('makes a group at once, as it does a camera, before what rides on it is placed', async () => {
    const group = { id: 'p:5', kind: 'group', name: 'Lights', parent: null, visible: true, transform } as unknown as SceneProp
    const lamp = { ...camera('p:6'), parent: 'p:5' } as SceneProp
    await applyNativeScene({ version: 3, props: [group, lamp] } as unknown as SceneFile)
    const adds = fake.sent.filter((c) => c.name === 'prop.add')
    expect(adds[0].args).toMatchObject({ kind: 'group', name: 'Lights' })
    const parenting = fake.sent.findIndex((c) => c.name === 'prop.set' && 'parent' in c.args)
    expect(parenting).toBeGreaterThan(fake.sent.indexOf(adds[0]))
  })

  it("gives a lamp its link lists in the scene's ids, once every prop is in", async () => {
    const chair = { id: 'p:3', kind: 'group', name: 'Chair', parent: null, visible: true, transform } as unknown as SceneProp
    const light = { type: 'point', color: '#ffffff', intensity: 20, radius: 0.05, inner: 0, outer: 0.78, litMode: 'only', litProps: ['p:3', 'p:9'], shadowMode: 'except', shadowProps: ['p:3'] }
    const lamp = { id: 'p:7', kind: 'light', name: 'Rim', parent: null, visible: true, transform, light } as unknown as SceneProp
    await applyNativeScene({ version: 3, props: [lamp, chair] } as unknown as SceneFile)
    // made with its modes and without the file's ids, which are no prop's here yet
    const made = fake.sent.find((c) => c.name === 'prop.add' && c.args.kind === 'light')!
    const placed = (made.args.place as { light: Record<string, unknown> }).light
    expect(placed).toMatchObject({ litMode: 'only', shadowMode: 'except' })
    expect(placed).not.toHaveProperty('litProps')
    expect(placed).not.toHaveProperty('shadowProps')
    // then the lists, a prop that is not in the file left out
    const linked = fake.sent.find((c) => c.name === 'prop.set' && 'light' in c.args)!
    expect(linked.args).toEqual({ prop: 'n:Rim', light: { litProps: ['n:Chair'], shadowProps: ['n:Chair'] } })
    expect(fake.sent.indexOf(linked)).toBeGreaterThan(fake.sent.findLastIndex((c) => c.name === 'prop.add'))
    // a lamp that lists nothing is sent nothing more
    fake.sent.length = 0
    await applyNativeScene({ version: 3, props: [{ ...lamp, light: { ...light, litMode: 'all', litProps: [], shadowProps: [] } }] } as unknown as SceneFile)
    expect(fake.sent.some((c) => c.name === 'prop.set' && 'light' in c.args)).toBe(false)
  })

  it('records a prop hidden from the camera alone, and places it so again', async () => {
    fake.native.cmd.mockResolvedValueOnce({ source: { rel: 'Props/Softbox.duf' }, worn: [], morphs: {}, pose: [], materials: {} })
    const recorded = await recordProp({ id: 'p:4', kind: 'prop', name: 'Softbox', parent: null, visible: true, offCamera: true, transform } as never)
    expect(recorded.offCamera).toBe(true)
    fake.native.cmd.mockResolvedValueOnce({ source: { rel: 'Props/Chair.duf' }, worn: [], morphs: {}, pose: [], materials: {} })
    const seen = await recordProp({ id: 'p:5', kind: 'prop', name: 'Chair', parent: null, visible: true, transform } as never)
    expect('offCamera' in seen).toBe(false)

    fake.sent.length = 0
    const softbox = { ...figure, id: 'p:3', kind: 'prop', name: 'Softbox', offCamera: true, source: { path: null, rel: 'Props/Softbox.duf', format: 'duf' } } as SceneProp
    await applyNativeScene({ version: 3, props: [softbox] } as unknown as SceneFile)
    expect(fake.sent.find((c) => c.name === 'prop.add')!.args).toMatchObject({ place: { offCamera: true, visible: true } })
  })

  it('records the nodes the renderer says were hidden or moved, and sends them back with the restore', async () => {
    const nodes = { '4': { visible: false } }
    fake.native.cmd.mockResolvedValueOnce({ source: { rel: 'Environments/XI CAS.duf' }, worn: [], morphs: {}, pose: [], materials: {}, nodes })
    const recorded = await recordProp({ id: 'p:4', kind: 'set', name: 'XI CAS', parent: null, visible: true, transform } as never)
    expect(recorded.nodes).toEqual(nodes)

    fake.sent.length = 0
    const set = { ...figure, id: 'p:3', kind: 'set', name: 'XI CAS', nodes, source: { path: null, rel: 'Environments/XI CAS.duf', format: 'duf' } } as SceneProp
    await applyNativeScene({ version: 3, props: [set] } as unknown as SceneFile)
    expect(fake.sent.find((c) => c.name === 'scene.restore')!.args).toMatchObject({ nodes })
  })

  it('records the kind a prop has, and its DAZ part for any DAZ kind', async () => {
    fake.native.cmd.mockResolvedValueOnce({ source: { rel: 'Vehicles/Car.duf' }, worn: [], morphs: {}, pose: [], materials: {} })
    const recorded = await recordProp({ id: 'p:4', kind: 'vehicle', name: 'Car', parent: null, visible: true, transform } as never)
    expect(recorded.kind).toBe('vehicle')
    expect(recorded.source).toMatchObject({ rel: 'Vehicles/Car.duf', format: 'duf' })
    expect(recorded.figure).toBeDefined()
  })

  it('sends no prefetch for a figure that wears nothing', async () => {
    const bare = { ...figure, figure: { ...figure.figure!, worn: [] } } as SceneProp
    await applyNativeScene({ version: 2, props: [bare] } as unknown as SceneFile)
    expect(fake.sent.find((c) => c.name === 'prop.add')!.args).not.toHaveProperty('prefetch')
  })

  it("is one step of the renderer's history, the lighting and the backdrop set in it included", async () => {
    fake.native.lightingSent.mockImplementationOnce(async () => void fake.sent.push({ name: 'lighting sent', args: {} }))
    fake.native.backdropSent.mockImplementationOnce(async () => void fake.sent.push({ name: 'backdrop sent', args: {} }))
    await applyNativeScene({ version: 2, props: [figure] } as unknown as SceneFile, { label: 'Open Beach' })
    const names = fake.sent.map((c) => c.name)
    expect(fake.sent[0]).toEqual({ name: 'history.begin', args: { label: 'Open Beach', open: true } })
    expect(names.at(-1)).toBe('history.end')
    expect(names.at(-2)).toBe('backdrop sent')
    expect(names.at(-3)).toBe('lighting sent')
    expect(names).not.toContain('history.clear')
  })

  it("puts a prop back on its figure's bone after its parent, before where it stands", async () => {
    const hat = { ...camera('p:3'), parent: 'p:2', bone: 'head' } as SceneProp
    await applyNativeScene({ version: 2, props: [figure, hat] } as unknown as SceneFile)
    const sets = fake.sent.filter((c) => c.name === 'prop.set' && c.args.prop === 'n:p:3').map((c) => c.args)
    expect(sets[0]).toEqual({ prop: 'n:p:3', parent: 'n:figure' })
    expect(sets[1]).toEqual({ prop: 'n:p:3', bone: 'head' })
    expect(sets[2]).toHaveProperty('transform')
  })

  it('sets the mode, the look and the view before anything is loaded, and keeps that view', async () => {
    const free = { position: [0, 1, 3], target: [0, 1, 0], lens: { focalLength: 50 } }
    fake.native.setSkin.mockImplementationOnce(async () => void fake.sent.push({ name: 'render.mode', args: {} }))
    fake.app.setLighting.mockImplementationOnce(() => void fake.sent.push({ name: 'lighting', args: {} }))
    await applyNativeScene({ version: 2, props: [figure], lighting: {}, view: { free, active: null }, render: { rtxSkinMode: 'measured' } } as unknown as SceneFile)
    const names = fake.sent.map((c) => c.name)
    expect(fake.sent.find((c) => c.name === 'scene.clear')!.args).toEqual({ keepView: true })
    expect(names.indexOf('scene.clear')).toBeLessThan(names.indexOf('render.mode'))
    for (const first of ['render.mode', 'lighting', 'camera.goto']) expect(names.indexOf(first)).toBeLessThan(names.indexOf('prop.add'))
  })

  // a file from before clouds opens under a clear sky, one from before their kinds with cumulus, one
  // from before the tiers with none over the low clouds, one from before haze in clear air
  const clear = {
    mix: neutralMix(),
    mixKeep: false,
    hazeEnabled: false,
    hazeVisibility: 100,
    hazeGlow: 0.7,
    hazeHeight: 0,
    hazePatches: 0,
    cloudCoverage: 0,
    cloudThickness: 1.45,
    cloudSeed: 0,
    cloudType: 'cumulus',
    cloudMidCoverage: 0,
    cloudHighCoverage: 0,
    cloudDrift: 0,
    cloudDriftFrom: 90,
    skyVisibility: 0,
  }

  it('opens a file with haze in its haze, and one from before it in clear air', async () => {
    await applyNativeScene({ version: 2, props: [], lighting: { envSource: 'studio', hazeEnabled: true, hazeVisibility: 30 } } as unknown as SceneFile)
    expect(fake.app.setLighting).toHaveBeenLastCalledWith({ ...clear, envSource: 'studio', hazeEnabled: true, hazeVisibility: 30, exposureFollowsSun: false })
  })

  it("opens a file from before the sky's clock with its exposure as saved, a newer one as it says", async () => {
    await applyNativeScene({ version: 2, props: [], lighting: { envSource: 'sky', sunElevation: 2 } } as unknown as SceneFile)
    expect(fake.app.setLighting).toHaveBeenLastCalledWith({ ...clear, envSource: 'sky', sunElevation: 2, exposureFollowsSun: false })
    await applyNativeScene({ version: 2, props: [], lighting: { envSource: 'sky', exposureFollowsSun: true } } as unknown as SceneFile)
    expect(fake.app.setLighting).toHaveBeenLastCalledWith({ ...clear, envSource: 'sky', exposureFollowsSun: true })
  })

  it('opens a file with clouds under them, and one from before clouds clear', async () => {
    await applyNativeScene({ version: 2, props: [], lighting: { envSource: 'sky', cloudCoverage: 0.6, cloudSeed: 2 } } as unknown as SceneFile)
    expect(fake.app.setLighting).toHaveBeenLastCalledWith({ ...clear, envSource: 'sky', cloudCoverage: 0.6, cloudSeed: 2, exposureFollowsSun: false })
  })

  it('opens altocumulus saved as the one tier there was as the mid tier, at the cover it had', async () => {
    const before = { envSource: 'sky', cloudCoverage: 0.6, cloudType: 'altocumulus', cloudThickness: 0.4 }
    await applyNativeScene({ version: 2, props: [], lighting: before } as unknown as SceneFile)
    expect(fake.app.setLighting).toHaveBeenLastCalledWith({ ...clear, envSource: 'sky', cloudMidCoverage: 0.6, exposureFollowsSun: false })
  })

  it("forgets the preset put on before: the file's lighting is not a change from it", async () => {
    fake.app.lightingPreset = 'golden'
    await applyNativeScene({ version: 2, props: [], lighting: { envSource: 'studio' } } as unknown as SceneFile)
    expect(fake.app.lightingPreset).toBeNull()
  })

  it("opens a file from before the camera's settings simple and neutral, a newer one as it says", async () => {
    await applyNativeScene({ version: 2, props: [], raster: { toneMap: 'aces', exposure: 0.65 } } as unknown as SceneFile)
    expect(fake.app.setRaster).toHaveBeenLastCalledWith({ exposureMode: 'simple', whiteBalance: 6500, tint: 0, contrast: 1, saturation: 1, vignette: 0, groundWater: 0, groundRipples: 0.25, groundDepth: 0.5, groundWaves: 0.4, grade: identityGrade, bloom: 0, star: 0, localShadows: 0, localHighlights: 0, adaptExposure: false, toe: 0.5, shoulder: 0.5, highlightsToWhite: 0.5, toneMap: 'aces', exposure: 0.65 })
    await applyNativeScene({ version: 2, props: [], raster: { whiteBalance: 4000, vignette: 0.2 } } as unknown as SceneFile)
    expect(fake.app.setRaster).toHaveBeenLastCalledWith({ exposureMode: 'simple', whiteBalance: 4000, tint: 0, contrast: 1, saturation: 1, vignette: 0.2, groundWater: 0, groundRipples: 0.25, groundDepth: 0.5, groundWaves: 0.4, grade: identityGrade, bloom: 0, star: 0, localShadows: 0, localHighlights: 0, adaptExposure: false, toe: 0.5, shoulder: 0.5, highlightsToWhite: 0.5 })
  })

  it('opens a file with its grade as the renderer takes it, and folds a look over the sliders from before into them', async () => {
    await applyNativeScene({ version: 2, props: [], raster: { grade: { grain: 3, mono: 0.5 } } } as unknown as SceneFile)
    expect(fake.app.setRaster.mock.lastCall![0].grade).toMatchObject({ grain: 1, mono: 0.5, lift: [0, 0, 0] })
    // a look at 40% over a contrast of 1.2: the picture kept
    await applyNativeScene({ version: 2, props: [], raster: { contrast: 1.2, look: { id: 'mine-1', name: 'Mine', contrast: 7, grain: 0.3 }, lookStrength: 0.4 } } as unknown as SceneFile)
    const R = fake.app.setRaster.mock.lastCall![0]
    expect(R.contrast).toBeCloseTo(1.2 * (1 + (2 - 1) * 0.4), 12)
    expect(R.grade).toMatchObject({ grain: 0.3 * 0.4, lift: [0, 0, 0] })
    expect(R).not.toHaveProperty('look')
    expect(R).not.toHaveProperty('lookStrength')
    await applyNativeScene({ version: 2, props: [], raster: { look: 'noir' } } as unknown as SceneFile)
    expect(fake.app.setRaster.mock.lastCall![0].grade).toEqual(identityGrade)
  })

  it('opens a file from before water on the ground dry, a newer one as wet as it was', async () => {
    await applyNativeScene({ version: 2, props: [], raster: { ground: 'floor' } } as unknown as SceneFile)
    expect(fake.app.setRaster).toHaveBeenLastCalledWith(expect.objectContaining({ ground: 'floor', groundWater: 0, groundRipples: 0.25 }))
    await applyNativeScene({ version: 2, props: [], raster: { groundWater: 0.7, groundRipples: 0 } } as unknown as SceneFile)
    expect(fake.app.setRaster).toHaveBeenLastCalledWith(expect.objectContaining({ groundWater: 0.7, groundRipples: 0 }))
    await applyNativeScene({ version: 2, props: [], raster: { ground: 'water', groundDepth: 1.5, groundWaves: 0.1 } } as unknown as SceneFile)
    expect(fake.app.setRaster).toHaveBeenLastCalledWith(expect.objectContaining({ ground: 'water', groundDepth: 1.5, groundWaves: 0.1 }))
  })

  it('opens a file from before backdrops with none, and one with a backdrop with it, wherever the file has it', async () => {
    const none = { kind: 'none', seed: 1, size: 60, density: 1, relief: 1, air: 6, mature: false, wind: 0, windFrom: 90, radius: 20, sea: 0.55, waves: 0.5, places: 1, planet: '', bodies: [{ radius: 3.5, distance: 150, azimuth: -60, elevation: 30, color: '#9a958e', kind: 'rock' }] }
    await applyNativeScene({ version: 2, props: [], raster: { ground: 'floor' } } as unknown as SceneFile)
    expect(fake.app.setBackdrop).toHaveBeenLastCalledWith(none)
    // not even raster options: the scene on screen before it may have had one, which goes
    await applyNativeScene({ version: 2, props: [] } as unknown as SceneFile)
    expect(fake.app.setBackdrop).toHaveBeenLastCalledWith(none)
    // a file from before the World tab has it among its raster options, which no longer take it
    await applyNativeScene({ version: 2, props: [], raster: { backdrop: 'meadow', backdropSeed: 7, backdropSize: 90 } } as unknown as SceneFile)
    expect(fake.app.setBackdrop).toHaveBeenLastCalledWith({ ...none, kind: 'meadow', seed: 7, size: 90 })
    expect(fake.app.setRaster.mock.lastCall![0]).not.toHaveProperty('backdrop')
    expect(fake.app.setRaster.mock.lastCall![0]).not.toHaveProperty('backdropSeed')
    // a newer one as its own section, which wins over anything left among the raster options
    await applyNativeScene({ version: 3, props: [], raster: { backdrop: 'meadow' }, backdrop: { kind: 'forest', seed: 4, wind: 30 } } as unknown as SceneFile)
    expect(fake.app.setBackdrop).toHaveBeenLastCalledWith({ ...none, kind: 'forest', seed: 4, wind: 30 })
  })

  it('leaves a file with no view to be framed', async () => {
    await applyNativeScene({ version: 2, props: [figure] } as unknown as SceneFile)
    expect(fake.sent.find((c) => c.name === 'scene.clear')!.args).toEqual({})
  })

  it('looks through a saved camera without waiting for the figures', async () => {
    let loaded!: () => void
    fake.native.waitJob.mockImplementation(async () => {
      await new Promise<void>((resolve) => (loaded = resolve))
      return { state: 'done', prop: 'n:figure' }
    })
    const free = { position: [0, 1, 3], target: [0, 1, 0], lens: { focalLength: 50 } }
    const opening = applyNativeScene({ version: 2, props: [figure, camera('p:1')], view: { free, active: 'p:1' } } as unknown as SceneFile)
    await vi.waitFor(() => expect(fake.sent.find((c) => c.name === 'view.use' && c.args.camera === 'n:p:1')).toBeTruthy())
    await vi.waitFor(() => expect(loaded).toBeTruthy())
    fake.native.waitJob.mockImplementation(async () => ({ state: 'done' }))
    loaded()
    await opening
  })

  it('makes a prop where the file has it, with one command, unless it rides on another', async () => {
    const hat = { ...camera('p:3'), parent: 'p:2', name: 'Hat', visible: false } as SceneProp
    await applyNativeScene({ version: 2, props: [figure, camera('p:1'), hat] } as unknown as SceneFile)
    const adds = fake.sent.filter((c) => c.name === 'prop.add').map((c) => c.args.place as Record<string, unknown>)
    const placeOf = (name: string) => adds.find((a) => a.name === name)!
    expect(placeOf('Leyla 9')).toMatchObject({ visible: true, transform: { t: [0, 0, 0] } })
    expect(placeOf('p:1')).toHaveProperty('transform')
    expect(placeOf('Hat')).toMatchObject({ visible: false })
    expect(placeOf('Hat')).not.toHaveProperty('transform')
    const sets = fake.sent.filter((c) => c.name === 'prop.set')
    expect(sets.every((c) => c.args.prop === 'n:Hat')).toBe(true)
  })

  it('ends the step when opening fails', async () => {
    fake.native.applySettings.mockRejectedValueOnce(new Error('gone'))
    await expect(applyNativeScene({ version: 2, props: [figure] } as unknown as SceneFile)).rejects.toThrow('gone')
    expect(fake.sent.map((c) => c.name)).toEqual(['history.begin', 'history.end'])
  })

  it('leaves the Subdivision as it was when the scene there could not be cleared', async () => {
    fake.app.sceneSubdivision = null
    fake.native.applySettings.mockClear()
    fake.native.cmd.mockImplementation(async (name: string, args: Record<string, unknown> = {}) => {
      fake.sent.push({ name, args })
      if (name === 'scene.clear') throw new Error('busy')
      return { ok: true }
    })
    await expect(applyNativeScene({ version: 2, subdivision: 2, props: [figure] } as unknown as SceneFile)).rejects.toThrow('busy')
    expect(fake.app.sceneSubdivision).toBeNull()
    // the file's level went out, and the old one after it
    expect(fake.native.applySettings).toHaveBeenCalledTimes(2)
  })

  it('opens at the file’s Subdivision, and its own commands get past the guard on outside ones', async () => {
    fake.app.sceneSubdivision = null
    await applyNativeScene({ version: 2, subdivision: 2, props: [figure] } as unknown as SceneFile)
    expect(fake.app.sceneSubdivision).toBe(2)
    const own = fake.native.cmd.mock.calls.filter(([name]) => ['history.begin', 'scene.clear', 'prop.add'].includes(name as string))
    expect(own.every((c) => (c[2] as { opening?: boolean } | undefined)?.opening)).toBe(true)
  })
})
