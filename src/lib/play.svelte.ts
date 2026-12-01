// Play mode (the renderer's fv_host_play.cpp): walk about the scene in first person, get into the ship
// and fly it. It takes the whole screen: the window goes full screen and the app's panels make way for
// the view (App.svelte), until it stops. The viewport's pointer is locked while it runs (Escape gives it
// back and stops); the keys held and the mouse's moves go to the renderer as `play` input events, and
// its `play` topic says what the HUD shows. B puts a ship down ahead (the app's own when the scene has
// none). X puts the eye off or on (the view's exposure adapting as the walker's eye does), which the
// settings keep for the next play. Started with a DAZ figure (the Anim tab's Walk it), the keys walk that
// figure from behind instead, its gaits mixed by its speed (pose/gait.hpp in the renderer). The game's clock (playClock.ts) runs here: [ and ] step its scale,
// and the sky moves by it, one step of the history however long it runs.

import { invoke } from '@tauri-apps/api/core'
import { getCurrentWindow } from '@tauri-apps/api/window'
import { app } from './state/app.svelte'
import { native } from './state/native.svelte'
import { PLAY_KEYS, playKeys, type PlayTopic } from './playKeys'
import { SKY_STEP_SECONDS, hourAfter, stepScale } from './playClock'
import { clockHour, sunPatch } from './sunPath'

// keys the browser or the system keeps: the developer tools, full screen
const KEPT = new Set(['F11', 'F12'])
// the clock's keys, the app's own (the renderer never hears them)
const SLOWER = 'BracketLeft'
const FASTER = 'BracketRight'
// how long the window takes to go full screen or back: a pointer lock lost meanwhile is no Escape
const RESIZE_MS = 1000

let clocks = 0

class Play {
  /** Play mode is on: the view is the game's */
  on = $state(false)
  /** The pointer is locked to the view (it isn't after a refused lock: a click on the view takes it) */
  locked = $state(false)
  /** The game's time against real time (playClock.ts TIME_SCALES): 0 stopped. Kept from one play to the next. */
  timeScale = $state(0)
  private el: HTMLElement | null = null
  private held = new Set<string>()
  private dx = 0
  private dy = 0
  private wheelDy = 0
  private frame = 0
  private lastSent = 0
  /** When the clock last ran, and the game's seconds it has run that the sky hasn't been moved by yet */
  private ticked = 0
  private owed = 0
  /** The window was full screen before play made it so: it stays so after */
  private wasFullscreen = false
  private resizingUntil = 0

  /** What the renderer says of play mode */
  get topic(): PlayTopic {
    return (native.topics.get('play') as PlayTopic | undefined) ?? { active: false }
  }

  /** The viewport, whose pointer play locks (Viewport.svelte, as it mounts) */
  attach(el: HTMLElement | null) {
    this.el = el
  }

  toggle() {
    if (this.on) void this.stop()
    else void this.start()
  }

  /** Play mode on, on foot where the view is; with `figure` (a DAZ figure's prop), walking it from behind */
  async start(figure?: string) {
    const el = this.el
    if (this.on || !el || !native.base) return
    // the lock is asked for in the key press's or the click's own turn, which a browser requires
    this.lock()
    this.on = true
    void this.fullscreen(true)
    document.addEventListener('pointerlockchange', this.onLockChange)
    document.addEventListener('mousemove', this.onMouse)
    window.addEventListener('keydown', this.onKey, true)
    window.addEventListener('keyup', this.onKey, true)
    window.addEventListener('blur', this.onBlur)
    this.ticked = performance.now()
    this.owed = 0
    // the sky's moves this time are one step of the history
    native.lightingGesture = { id: `clock:${++clocks}`, label: 'Time passes' }
    this.frame = requestAnimationFrame(this.tick)
    let ship: string | null = null
    try {
      ship = await invoke<string | null>('vehicle_path', { name: 'scrappy_fighter.glb' })
    } catch {
      ship = null
    }
    // the cars N puts down when the scene has none: those converted on this machine (local only)
    let cars: string[] = []
    try {
      cars = await invoke<string[]>('car_paths')
    } catch {
      cars = []
    }
    try {
      await native.cmd('select', { prop: null }, { touch: false }).catch(() => {})
      await native.cmd('play.start', { ...(ship ? { ship } : {}), cars, eye: app.settings.playEye, ...(figure ? { figure } : {}) })
    } catch (e) {
      app.notify(`Play: ${(e as Error).message ?? e}`, 'error')
      await this.stop(false)
    }
  }

  async stop(tell = true) {
    if (!this.on) return
    this.on = false
    this.locked = false
    cancelAnimationFrame(this.frame)
    document.removeEventListener('pointerlockchange', this.onLockChange)
    document.removeEventListener('mousemove', this.onMouse)
    window.removeEventListener('keydown', this.onKey, true)
    window.removeEventListener('keyup', this.onKey, true)
    window.removeEventListener('blur', this.onBlur)
    this.held.clear()
    this.dx = this.dy = this.wheelDy = 0
    // the last of the clock's run goes in the same step of the history
    this.moveSky()
    void native.lightingSent().then(() => {
      if (!this.on) native.lightingGesture = null
    })
    if (document.pointerLockElement) document.exitPointerLock()
    void this.fullscreen(false)
    if (tell) await native.cmd('play.stop').catch(() => {})
  }

  /** The clock a step slower (-1) or faster (1). */
  stepTime(by: 1 | -1) {
    this.moveSky()
    this.timeScale = stepScale(this.timeScale, by)
  }

  /** The window full screen for play, and back as it was after. */
  private async fullscreen(on: boolean) {
    try {
      const w = getCurrentWindow()
      if (on) this.wasFullscreen = await w.isFullscreen()
      if (this.wasFullscreen) return
      this.resizingUntil = performance.now() + RESIZE_MS
      await w.setFullscreen(on)
    } catch (e) {
      console.warn('[play] full screen:', e)
    }
  }

  /** The sky as far on as the clock has run: the sun along its arc, the moon and the stars with it. */
  private moveSky() {
    const seconds = this.owed
    this.owed = 0
    if (!seconds) return
    const L = app.lighting
    app.setLighting(sunPatch(L, hourAfter(clockHour(L), seconds)))
  }

  /** The clock run on to now; the sky moved once it has run far enough to show. */
  private runClock(now: number) {
    const dt = Math.min(0.1, Math.max(0, (now - this.ticked) / 1000))
    this.ticked = now
    if (this.timeScale <= 0) return
    this.owed += dt * this.timeScale
    if (this.owed >= SKY_STEP_SECONDS) this.moveSky()
  }

  /** Takes the pointer again (a click on the view after the lock was refused or lost to another window) */
  lock() {
    const el = this.el
    if (!el || document.pointerLockElement === el) return
    // raw mouse moves, without the system's acceleration, where the webview offers them
    const ask = (options?: object) => (el.requestPointerLock as (o?: object) => Promise<void> | void).call(el, options)
    Promise.resolve()
      .then(() => ask({ unadjustedMovement: true }))
      .catch(() => ask())
      .catch(() => {})
  }

  /** The wheel over the view: the chase camera nearer or further */
  wheel(e: WheelEvent) {
    const scale = e.deltaMode === 1 ? 33 : e.deltaMode === 2 ? 600 : 1
    this.wheelDy += e.deltaY * scale
  }

  private send(force = false) {
    const k = playKeys(this.held)
    const now = performance.now()
    // each frame something moves; the keys held again now and then, so the renderer knows they still are
    if (!force && !this.dx && !this.dy && !this.wheelDy && !(k && now - this.lastSent > 100)) return
    native.sendInput({ t: 'play', k, dx: this.dx, dy: this.dy, wheel: this.wheelDy })
    this.dx = this.dy = this.wheelDy = 0
    this.lastSent = now
  }

  private tick = (now: number) => {
    if (!this.on) return
    this.send()
    this.runClock(now)
    this.keepEye()
    this.frame = requestAnimationFrame(this.tick)
  }

  /** The eye as X left it, for the next play */
  private keepEye() {
    const t = this.topic
    if (t.active && typeof t.eye === 'boolean' && t.eye !== app.settings.playEye) app.updateSettings({ playEye: t.eye })
  }

  private onMouse = (e: MouseEvent) => {
    if (!this.locked) return
    this.dx += e.movementX
    this.dy += e.movementY
  }

  private onKey = (e: KeyboardEvent) => {
    if (KEPT.has(e.code)) return
    if (e.code === 'Escape') {
      if (e.type === 'keydown') void this.stop()
      e.preventDefault()
      e.stopPropagation()
      return
    }
    // every other key is the game's while it runs, not the app's shortcuts
    e.preventDefault()
    e.stopPropagation()
    if ((e.code === SLOWER || e.code === FASTER) && e.type === 'keydown') return this.stepTime(e.code === FASTER ? 1 : -1)
    if (!(e.code in PLAY_KEYS) || e.repeat) return
    if (e.type === 'keydown') this.held.add(e.code)
    else this.held.delete(e.code)
    this.send(true)
  }

  private onBlur = () => {
    this.held.clear()
    this.send(true)
  }

  private onLockChange = () => {
    const was = this.locked
    this.locked = !!this.el && document.pointerLockElement === this.el
    // Escape while locked gives the pointer back (the webview keeps that key to itself): play stops.
    // Losing it to another window keeps play on, until a click on the view takes it again; so does
    // losing it while the window goes full screen, which takes it again if it may
    if (was && !this.locked) {
      if (performance.now() < this.resizingUntil) return this.lock()
      setTimeout(() => {
        if (this.on && !this.locked && document.hasFocus()) void this.stop()
      }, 150)
    }
  }
}

export const play = new Play()
