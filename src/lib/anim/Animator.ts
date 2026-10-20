import * as THREE from 'three/webgpu'

export interface AnimState {
  clips: { name: string; duration: number }[]
  current: number
  playing: boolean
  time: number
  speed: number
  loop: boolean
}

export class Animator {
  private mixer: THREE.AnimationMixer | null = null
  private actions: THREE.AnimationAction[] = []
  state: AnimState = { clips: [], current: -1, playing: false, time: 0, speed: 1, loop: true }
  /** Called after every user-visible change: clip, play, pause, stop, seek, speed, loop, clip end. */
  onCommand: (() => void) | null = null

  setModel(root: THREE.Object3D | null, clips: THREE.AnimationClip[]) {
    this.mixer?.stopAllAction()
    if (this.mixer && root) this.mixer.uncacheRoot(root)
    this.mixer = root && clips.length ? new THREE.AnimationMixer(root) : null
    this.actions = this.mixer ? clips.map((c) => this.mixer!.clipAction(c)) : []
    this.state = {
      clips: clips.map((c) => ({ name: c.name || 'Clip', duration: c.duration })),
      current: -1,
      playing: false,
      time: 0,
      speed: 1,
      loop: true,
    }
  }

  get hasClips() {
    return this.actions.length > 0
  }

  select(index: number, play = true) {
    if (!this.mixer) return
    this.actions.forEach((a) => a.stop())
    const a = this.actions[index]
    if (!a) return
    this.state.current = index
    a.reset()
    a.setLoop(this.state.loop ? THREE.LoopRepeat : THREE.LoopOnce, Infinity)
    a.clampWhenFinished = true
    a.play()
    a.paused = !play
    this.state.playing = play
    this.state.time = 0
    this.onCommand?.()
  }

  play() {
    if (this.state.current < 0) return this.select(0, true)
    const a = this.actions[this.state.current]
    if (!a) return
    if (!a.isRunning() && a.time >= a.getClip().duration - 1e-3) a.reset()
    a.paused = false
    a.play()
    this.state.playing = true
    this.onCommand?.()
  }

  pause() {
    const a = this.actions[this.state.current]
    if (a) a.paused = true
    this.state.playing = false
    this.onCommand?.()
  }

  /** Stops playback and returns the model to its bind / rest pose. */
  stop() {
    this.actions.forEach((a) => a.stop())
    this.state.playing = false
    this.state.current = -1
    this.state.time = 0
    this.onCommand?.()
  }

  seek(t: number) {
    const a = this.actions[this.state.current]
    if (!a || !this.mixer) return
    a.time = Math.max(0, Math.min(t, a.getClip().duration))
    this.mixer.update(0)
    this.state.time = a.time
    this.onCommand?.()
  }

  setSpeed(s: number) {
    this.state.speed = s
    this.onCommand?.()
  }

  setLoop(loop: boolean) {
    this.state.loop = loop
    const a = this.actions[this.state.current]
    a?.setLoop(loop ? THREE.LoopRepeat : THREE.LoopOnce, Infinity)
    this.onCommand?.()
  }

  /** Advances playback. Returns true when the pose changed. */
  update(dt: number): boolean {
    if (!this.mixer || !this.state.playing) return false
    this.mixer.update(dt * this.state.speed)
    const a = this.actions[this.state.current]
    if (a) {
      this.state.time = a.time
      if (!a.isRunning() && !this.state.loop) {
        this.state.playing = false
        this.onCommand?.()
      }
    }
    return true
  }
}
