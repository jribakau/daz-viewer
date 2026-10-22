#!/usr/bin/env node
// Load benchmark: the app's real viewer and loaders in headless Chromium (WebGPU on SwiftShader),
// a Genesis-sized synthetic DAZ library (test/fixtures/make-heavy-figure.mjs) and a stand-in for
// the texture cache server (texserve-mock.mjs). Runs the working tree, and with --ref the same
// scenarios against other git refs (each in a worktree), and prints the medians side by side,
// with how far each tree's final image is from the first one's.
//
//   node bench/run.mjs                       # the working tree
//   node bench/run.mjs --ref master          # and master, A/B
//   node bench/run.mjs --scenario cold --repeat 5
//
// Scenarios: `warm` (every map already cooked), `cold` (a first load: each map is cooked, which
// takes the texture server's cook time) and `nocache` (the cache off: source images). Results and
// screenshots go to bench/.out (gitignored). See bench/README.md for what the numbers mean.

import { spawn, execFileSync } from 'node:child_process'
import { cpSync, existsSync, mkdirSync, readFileSync, rmSync, symlinkSync, writeFileSync } from 'node:fs'
import { createServer } from 'node:http'
import { createRequire } from 'node:module'
import { dirname, extname, join, resolve } from 'node:path'
import { fileURLToPath } from 'node:url'
import { startTexserve } from './texserve-mock.mjs'

const repo = resolve(dirname(fileURLToPath(import.meta.url)), '..')
const args = process.argv.slice(2)
const opt = (name, def) => {
  const i = args.indexOf(`--${name}`)
  return i < 0 ? def : args[i + 1]
}
const refs = args.flatMap((a, i) => (a === '--ref' ? [args[i + 1]] : []))
const scenarios = opt('scenario', 'warm,cold').split(',')
const repeat = Number(opt('repeat', '3'))
const outDir = resolve(opt('out', join(repo, 'bench/.out')))
const keepWorktrees = args.includes('--keep')
/** The final images show which mip level each surface samples (see README). */
const mipView = args.includes('--mip-view')

/** Chromium with WebGPU: Playwright from the project, else the one the environment provides. */
function playwright() {
  for (const from of [join(repo, 'package.json'), '/opt/node-tools/node_modules/']) {
    try {
      return createRequire(from)('playwright')
    } catch {
      /* next */
    }
  }
  throw new Error('playwright is not installed (npm i -g playwright, or add it as a dev dependency)')
}

// ---------------------------------------------------------------- fixtures and servers

function serveFolder(dir) {
  const types = { '.duf': 'application/json', '.dsf': 'application/json', '.png': 'image/png', '.json': 'application/json' }
  const server = createServer((req, res) => {
    const path = join(dir, decodeURIComponent(new URL(req.url, 'http://x').pathname))
    if (!path.startsWith(dir) || !existsSync(path)) {
      res.writeHead(404, { 'Access-Control-Allow-Origin': '*' })
      return res.end('not found')
    }
    res.writeHead(200, { 'Content-Type': types[extname(path)] ?? 'application/octet-stream', 'Access-Control-Allow-Origin': '*' })
    res.end(readFileSync(path))
  })
  return new Promise((r) => server.listen(0, '127.0.0.1', () => r({ url: `http://127.0.0.1:${server.address().port}/`, close: () => server.close() })))
}

/** A tree to benchmark: the working tree, or a worktree of `ref` sharing its node_modules. */
function tree(ref) {
  if (!ref) return { name: 'working tree', dir: repo }
  const dir = join(outDir, 'trees', ref.replace(/[^\w.-]+/g, '_'))
  if (!existsSync(dir)) {
    mkdirSync(dirname(dir), { recursive: true })
    execFileSync('git', ['-C', repo, 'worktree', 'add', '--detach', dir, ref], { stdio: 'ignore' })
  }
  if (!existsSync(join(dir, 'node_modules'))) symlinkSync(join(repo, 'node_modules'), join(dir, 'node_modules'))
  return { name: ref, dir, worktree: true }
}

let nextPort = 5310
async function startVite(t) {
  const page = join(t.dir, '.bench-page')
  rmSync(page, { recursive: true, force: true })
  // the same page for every tree: the one from the working tree
  cpSync(join(repo, 'bench/page'), page, { recursive: true })
  const port = nextPort++
  const proc = spawn(process.execPath, [join(repo, 'node_modules/vite/bin/vite.js'), '--config', join(page, 'vite.config.ts')], {
    cwd: t.dir,
    env: { ...process.env, BENCH_PORT: String(port), NO_PROXY: '*' },
    stdio: ['ignore', 'pipe', 'pipe'],
  })
  let log = ''
  proc.stdout.on('data', (d) => (log += d))
  proc.stderr.on('data', (d) => (log += d))
  const url = `http://127.0.0.1:${port}/.bench-page/index.html`
  for (let i = 0; i < 100; i++) {
    try {
      if ((await fetch(url)).ok) return { url, stop: () => proc.kill(), log: () => log }
    } catch {
      /* not up yet */
    }
    await new Promise((r) => setTimeout(r, 200))
  }
  proc.kill()
  throw new Error(`vite for ${t.name} didn't start:\n${log}`)
}

// ---------------------------------------------------------------- one run

async function runOnce(browser, viteUrl, cfg) {
  const context = await browser.newContext({ viewport: { width: cfg.width, height: cfg.height } })
  const page = await context.newPage()
  const errors = []
  page.on('pageerror', (e) => errors.push(String(e)))
  page.on('console', (m) => m.type() === 'error' && errors.push(m.text()))
  try {
    await page.goto(viteUrl)
    await page.waitForFunction(() => window.benchReady, null, { timeout: 120_000 })
    const result = await page.evaluate((c) => window.bench(c), cfg)
    // closing the context loses the device, and three's pending GPU queries report that: only
    // what went wrong during the run counts
    const errs = [...errors]
    return { ...result, errors: errs }
  } finally {
    await context.close()
  }
}

/** Mean and largest per-channel difference between two PNGs (base64), 0..255. */
async function imageDiff(browser, a, b) {
  const page = await browser.newPage()
  try {
    return await page.evaluate(
      async ([a, b]) => {
        const read = async (s) => {
          const bmp = await createImageBitmap(await (await fetch(`data:image/png;base64,${s}`)).blob())
          const c = new OffscreenCanvas(bmp.width, bmp.height)
          const g = c.getContext('2d')
          g.drawImage(bmp, 0, 0)
          return g.getImageData(0, 0, bmp.width, bmp.height).data
        }
        const [x, y] = await Promise.all([read(a), read(b)])
        if (x.length !== y.length) return { mean: 255, max: 255 }
        let sum = 0
        let max = 0
        for (let i = 0; i < x.length; i++) {
          if (i % 4 === 3) continue
          const d = Math.abs(x[i] - y[i])
          sum += d
          if (d > max) max = d
        }
        return { mean: +(sum / ((x.length / 4) * 3)).toFixed(2), max }
      },
      [a, b],
    )
  } finally {
    await page.close()
  }
}

// ---------------------------------------------------------------- report

const median = (xs) => {
  const s = xs.filter((x) => typeof x === 'number').sort((a, b) => a - b)
  return s.length ? s[Math.floor((s.length - 1) / 2)] : null
}
const get = (o, path) => path.split('.').reduce((v, k) => v?.[k], o)
const METRICS = [
  ['figure.returnedMs', 'figure: loadModel returned'],
  ['figure.visibleMs', 'figure: first frame'],
  ['figure.texturedMs', 'figure: textures in'],
  ['figure.residentMB', 'figure: texture MB at first frame'],
  ['figure.atEnd.residentMB', 'figure: texture MB at the end'],
  ['wear.visibleMs', 'shirt: first frame'],
  ['wear.texturedMs', 'shirt: textures in'],
  ['zoom.texturedMs', 'close-up: textures in'],
  ['zoom.residentMB', 'close-up: texture MB'],
  ['served.MB', 'texture server: MB served'],
  ['served.requests', 'texture server: requests'],
]

function table(rows, trees) {
  const head = ['', ...trees]
  const lines = [head, ...rows]
  const w = head.map((_, i) => Math.max(...lines.map((l) => String(l[i] ?? '').length)))
  return lines.map((l, j) => l.map((c, i) => String(c ?? '–').padEnd(w[i])).join('  ') + (j === 0 ? `\n${w.map((n) => '-'.repeat(n)).join('  ')}` : '')).join('\n')
}

// ---------------------------------------------------------------- main

mkdirSync(outDir, { recursive: true })
const libDir = join(outDir, 'library')
execFileSync(process.execPath, [join(repo, 'test/fixtures/make-heavy-figure.mjs'), libDir], { stdio: 'inherit' })
const library = await serveFolder(libDir)
const trees = [tree(null), ...refs.map(tree)]
const { chromium } = playwright()
// WebGPU on SwiftShader. ANGLE on Vulkan (lavapipe) for the GPU process's own GL: with its default
// GL setup the WebGPU device is lost within a few frames of the viewer starting
const browser = await chromium.launch({
  args: ['--enable-unsafe-webgpu', '--use-webgpu-adapter=swiftshader', '--ignore-gpu-blocklist', '--enable-features=Vulkan,VulkanFromANGLE', '--use-angle=vulkan', '--use-vulkan=native'],
})
const tex = await startTexserve()
const results = {}
try {
  for (const t of trees) {
    const vite = await startVite(t)
    try {
      for (const sc of scenarios) {
        for (let i = 0; i < repeat; i++) {
          await fetch(`${tex.origin}/__reset`, { method: 'POST', body: JSON.stringify({ warm: sc === 'warm', pureTint: mipView }) })
          const cfg = {
            library: library.url,
            textureCache: sc === 'nocache' ? null : tex.base,
            figure: 'People/Heavy/Tube Figure.duf',
            wear: 'People/Heavy/Shirt.duf',
            subdivision: 1,
            maxTextureSize: 4096,
            width: 960,
            height: 720,
            screenshot: i === 0,
            mipView,
            zoom: 0.85,
          }
          process.stdout.write(`${t.name} · ${sc} · run ${i + 1}/${repeat} … `)
          const r = await runOnce(browser, vite.url, cfg)
          // a lost device draws nothing from then on: its timings would leave out all GPU work
          if (r.deviceLost) throw new Error(`${t.name} · ${sc}: the WebGPU device was lost at ${r.deviceLost.atMs} ms (${r.deviceLost.message})`)
          const s = await (await fetch(`${tex.origin}/__stats`)).json()
          r.served = { MB: +(s.bytes / 2 ** 20).toFixed(1), requests: s.requests, cooks: s.cooks }
          ;((results[sc] ??= {})[t.name] ??= []).push(r)
          console.log(`first frame ${r.figure?.visibleMs} ms, textures ${r.figure?.texturedMs} ms${r.errors.length ? `, ${r.errors.length} errors` : ''}`)
        }
      }
    } finally {
      vite.stop()
      rmSync(join(t.dir, '.bench-page'), { recursive: true, force: true })
    }
  }

  const names = trees.map((t) => t.name)
  const report = []
  for (const sc of scenarios) {
    const rows = METRICS.map(([path, label]) => [label, ...names.map((n) => median((results[sc]?.[n] ?? []).map((r) => get(r, path))))])
    // accuracy: each tree's images against the first tree's
    for (const [key, label, suffix] of [
      ['screenshot', 'final image vs first tree', ''],
      ['screenshotZoom', 'close-up image vs first tree', '-zoom'],
    ]) {
      const shots = names.map((n) => results[sc]?.[n]?.find((r) => r[key])?.[key])
      const diffs = []
      for (let i = 0; i < names.length; i++) {
        if (!shots[i]) continue
        writeFileSync(join(outDir, `${sc}-${names[i].replace(/[^\w.-]+/g, '_')}${suffix}.png`), Buffer.from(shots[i], 'base64'))
        diffs.push(i === 0 ? 'reference' : shots[0] ? JSON.stringify(await imageDiff(browser, shots[0], shots[i])) : '–')
      }
      rows.push([label, ...diffs])
    }
    const errs = names.map((n) => (results[sc]?.[n] ?? []).reduce((k, r) => k + r.errors.length, 0))
    rows.push(['page errors', ...errs])
    report.push(`\n## ${sc} (median of ${repeat})\n\n${table(rows, names)}`)
  }
  const adapter = Object.values(results)[0] && Object.values(Object.values(results)[0])[0]?.[0]?.adapter
  const text = `# Load benchmark\n\nadapter: ${adapter}\n${report.join('\n')}\n`
  console.log(text)
  for (const sc of Object.values(results))
    for (const runs of Object.values(sc))
      for (const r of runs) {
        delete r.screenshot
        delete r.screenshotZoom
      }
  writeFileSync(join(outDir, 'results.json'), JSON.stringify({ trees: names, scenarios, repeat, results }, null, 1))
  writeFileSync(join(outDir, 'report.md'), text)
} finally {
  await tex.close()
  library.close()
  await browser.close()
  if (!keepWorktrees) for (const t of trees) if (t.worktree) execFileSync('git', ['-C', repo, 'worktree', 'remove', '--force', t.dir], { stdio: 'ignore' })
}
