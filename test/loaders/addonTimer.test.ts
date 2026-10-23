// Genesis 9's post-load add-ons used to mark the figure's LoadTimer. Each wear is held open so
// the add-on's own `read file` / `build nodes` marks can be checked before the figure moves on.

import { afterEach, describe, expect, it, vi } from 'vitest'
import type { LoadTimer } from '../../src/lib/perf'

const fixture = vi.hoisted(() => {
  const eyes = 'data/Daz 3D/Genesis 9/Genesis 9 Eyes/Tools/Script Loads/Genesis 9 Eyes.duf'
  const mouth = 'data/Daz 3D/Genesis 9/Genesis 9 Mouth/Tools/Script Loads/Genesis 9 Mouth.duf'
  const figure = 'People/Genesis 9/Genesis 9.duf'
  const doc = {
    scene: {
      extra: [
        {
          type: 'scene_post_load_script',
          settings: {
            PostLoadAddons: {
              type: 'settings',
              value: {
                Eyes: { type: 'settings', value: { AssetName: 'Genesis9Eyes', AssetFile: eyes } },
                Mouth: { type: 'settings', value: { AssetName: 'Genesis9Mouth', AssetFile: mouth } },
              },
            },
          },
        },
      ],
    },
  }
  return { eyes, mouth, figure, text: JSON.stringify(doc) }
})

vi.mock('../../src/lib/workers/dson', () => ({
  parseDson: async () => ({ text: fixture.text, tables: [], ms: 3 }),
}))

vi.mock('@tauri-apps/api/core', () => ({ invoke: vi.fn(async () => undefined), isTauri: () => false, convertFileSrc: (p: string) => p }))
vi.mock('@tauri-apps/plugin-dialog', () => ({ open: vi.fn(), save: vi.fn() }))
// app.svelte imports Viewer for defaultRaster, and Viewer imports the path tracer. oidn-web's
// entry imports `./tza` without an extension, which Node cannot resolve. This test never denoises.
vi.mock('oidn-web', () => ({ initUNetFromURL: () => Promise.resolve(null) }))

const { LoadTimer } = await import('../../src/lib/perf')
const { DsonStore } = await import('../../src/lib/loaders/dson/parse')
const { wearPostLoadAddons } = await import('../../src/lib/actions')

function stageNames(timer: LoadTimer): string[] {
  return (timer as unknown as { stages: [string, number][] }).stages.map(([name]) => name)
}

function totalCount(timer: LoadTimer, name: string): number {
  return (timer as unknown as { totals: Map<string, { count: number }> }).totals.get(name)?.count ?? 0
}

const source = { label: 'lib', dir: null, url: (rel: string) => `http://x/${rel}`, findByName: () => null }

afterEach(() => {
  vi.restoreAllMocks()
  vi.unstubAllGlobals()
})

describe('wearPostLoadAddons timers', () => {
  it('times each add-on on its own and records one add-ons stage on the figure', async () => {
    vi.stubGlobal('fetch', async () => ({ status: 200, ok: true, headers: new Headers(), arrayBuffer: async () => new ArrayBuffer(4) }))
    const lines: string[] = []
    vi.spyOn(console, 'info').mockImplementation((line: unknown) => {
      lines.push(String(line))
    })

    const parent = new LoadTimer('Genesis 9.duf')
    const store = new DsonStore(source, parent)
    type Gate = { rel: string; timer: LoadTimer; parsed: Promise<unknown>; resolve: () => void }
    const calls: Gate[] = []
    const wardrobe = {
      items: [] as { nodeNames: Set<string> }[],
      wear: (rel: string, env: { timer?: LoadTimer; store?: { load(file: string): Promise<unknown> } }) => {
        let resolve!: () => void
        const gate = new Promise<void>((r) => {
          resolve = r
        })
        // the file read loadDson would do, while this add-on's timer is the one in force
        calls.push({ rel, timer: env.timer!, parsed: env.store!.load(rel), resolve })
        return gate.then(() => ({ warnings: [] as string[], textures: Promise.resolve([] as string[]) }))
      },
    }

    const pending = wearPostLoadAddons(wardrobe as never, fixture.figure, {
      source,
      fallbacks: [],
      maxTextureSize: 1024,
      store,
      timer: parent,
      library: source,
    } as never)

    const until = async (n: number) => {
      const deadline = Date.now() + 2000
      while (calls.length < n) {
        if (Date.now() > deadline) throw new Error(`add-on wear ${n} did not start`)
        await new Promise((r) => setTimeout(r, 0))
      }
    }

    await until(1)
    expect(calls[0].rel).toBe(fixture.eyes)
    expect(calls[0].timer).toBeInstanceOf(LoadTimer)
    expect(calls[0].timer).not.toBe(parent)
    calls[0].timer.mark('read file')
    calls[0].timer.mark('build nodes')
    // still inside the deferred wear: those marks are the add-on's, not the figure's
    expect(stageNames(parent)).not.toContain('read file')
    expect(stageNames(parent)).not.toContain('build nodes')
    expect(stageNames(calls[0].timer)).toEqual(['read file', 'build nodes'])
    await calls[0].parsed
    expect(totalCount(calls[0].timer, 'json parse')).toBe(1)
    expect(totalCount(parent, 'json parse')).toBe(1)

    calls[0].resolve()
    await until(2)
    expect(calls[1].rel).toBe(fixture.mouth)
    expect(calls[1].timer).not.toBe(parent)
    expect(calls[1].timer).not.toBe(calls[0].timer)
    calls[1].timer.mark('read file')
    calls[1].timer.mark('build nodes')
    expect(stageNames(parent)).not.toContain('read file')
    expect(stageNames(parent)).not.toContain('build nodes')

    calls[1].resolve()
    await pending

    expect(stageNames(parent)).toEqual(['add-ons'])
    expect(stageNames(calls[0].timer)).toEqual(['read file', 'build nodes'])
    expect(stageNames(calls[1].timer)).toEqual(['read file', 'build nodes'])
    await calls[1].parsed
    expect(totalCount(calls[1].timer, 'json parse')).toBe(1)
    expect(totalCount(parent, 'json parse')).toBe(1)

    const summary = parent.end()
    expect(summary).toContain('add-ons')
    expect(summary).not.toContain('read file')
    expect(summary).not.toContain('build nodes')
    const addonLogs = lines.filter((l) => l.includes('read file') && l.includes('build nodes'))
    expect(addonLogs).toHaveLength(2)
    expect(addonLogs.some((l) => l.includes('Genesis 9 Eyes.duf'))).toBe(true)
    expect(addonLogs.some((l) => l.includes('Genesis 9 Mouth.duf'))).toBe(true)
    expect(lines.some((l) => l.includes('Genesis 9.duf') && (l.includes('read file') || l.includes('build nodes')))).toBe(false)
  })
})
