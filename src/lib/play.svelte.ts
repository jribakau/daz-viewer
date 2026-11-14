// Play mode (the renderer's fv_host_play.cpp): walk about the scene in first person, get into the ship
// and fly it. The viewport's pointer is locked while it runs (Escape gives it back and stops); the keys
// held and the mouse's moves go to the renderer as `play` input events, and its `play` topic says what
// the HUD shows. With no ship in the scene the renderer puts the app's own down ahead.

import { invoke } from '@tauri-apps/api/core'
import { app } from './state/app.svelte'
import { native } from './state/native.svelte'
import { PLAY_KEYS, playKeys, type PlayTopic } from './playKeys'

// keys the browser or the system keeps: the developer tools, full screen
const KEPT = new Set(['F11', 'F12'])

class Play {
  /** Play mode is on: the view is the game's */
  on = $state(false)
  /** The pointer is locked to the view (it isn't after a refused lock: a click on the view takes it) */
  locked = $state(false)
  private el: HTMLElement | null = null
  private held = new Set<string>()
  private dx = 0
  private dy = 0
  private wheelDy = 0
  private frame = 0
  private lastSent = 0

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

  async start() {
    const el = this.el
    if (this.on || !el || !native.base) return
    // the lock is asked for in the key press's or the click's own turn, which a browser requires
    this.lock()
    this.on = true
    document.addEventListener('pointerlockchange', this.onLockChange)
    document.addEventListener('mousemove', this.onMouse)
    window.addEventListener('keydown', this.onKey, true)
    window.addEventListener('keyup', this.onKey, true)
    window.addEventListener('blur', this.onBlur)
    this.frame = requestAnimationFrame(this.tick)
    let ship: string | null = null
    try {
      ship = await invoke<string | null>('vehicle_path', { name: 'scrappy_fighter.glb' })
    } catch {
      ship = null
    }
    try {
      await native.cmd('select', { prop: null }, { touch: false }).catch(() => {})
      await native.cmd('play.start', ship ? { ship } : {})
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
    if (document.pointerLockElement) document.exitPointerLock()
    if (tell) await native.cmd('play.stop').catch(() => {})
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

  private tick = () => {
    if (!this.on) return
    this.send()
    this.frame = requestAnimationFrame(this.tick)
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
    // Losing it to another window keeps play on, until a click on the view takes it again
    if (was && !this.locked)
      setTimeout(() => {
        if (this.on && !this.locked && document.hasFocus()) void this.stop()
      }, 150)
  }
}

export const play = new Play()
