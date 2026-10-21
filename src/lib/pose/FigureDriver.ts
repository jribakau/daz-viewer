// Runs a figure's ERC formulas (erc.ts) against its dials and pose, and applies what they say:
// morph weights to the MorphSet, bone channel offsets and joint centre offsets to the PoseRig.
//
// The graph grows as files load. A dial's file is read when the dial is first set; what its
// formulas write and isn't a channel yet becomes a hidden one, loaded from the file a url names or
// from the Morphs folder, and so on down the chain until nothing new is needed. The joint
// correctives join on the first pose change.

import * as THREE from 'three/webgpu'
import type { Json } from '../loaders/dson/parse'
import type { LazyMorphLoader, LazyMorphPart, MorphDriver, MorphSet } from '../morphs/MorphSet'
import type { PoseRig } from './PoseRig'
import { boneKey, ErcGraph, type Key } from './erc'

/** Where a figure's modifier files come from and how their deltas become targets. */
export interface FigureSource {
  doc(file: string): Promise<Json>
  /** The morph targets of a document's modifiers that carry deltas. */
  targets(doc: Json, file: string): Promise<{ id: string; parts: LazyMorphPart[] }[]>
  /** An installed modifier file by modifier id, when a Morphs folder lists one. */
  find(id: string): string | undefined
}

const POSE_PROPS = new Set(['rotation', 'translation', 'scale'])
const XYZ = new Set(['x', 'y', 'z'])
const EPS = 1e-6

export class FigureDriver implements MorphDriver {
  readonly graph = new ErcGraph()
  rig: PoseRig | null = null
  /** Modifier id -> channel name, where a file's modifier and the channel made for it differ. */
  private alias = new Map<string, string>()
  private idOf = new Map<string, string>()
  /** Joint centre values the figure loaded with (its scene stored the moved centres): offsets count from here. */
  private baseline = new Map<Key, number>()
  private running = false
  private again = false

  constructor(
    private morphs: MorphSet,
    private source: FigureSource,
  ) {}

  /** A loader for a channel whose modifier lives in `file`: its deltas, and its formulas into the graph. */
  loader(file: string, name: string): LazyMorphLoader {
    return async () => {
      const doc = await this.source.doc(file)
      this.graph.addDoc(doc, file)
      const mods = (doc?.modifier_library ?? []) as Json[]
      // the channel is the modifier of its name; a file of one modifier under another name is that one
      const mod = mods.find((m) => m?.id === name) ?? (mods.length === 1 ? mods[0] : undefined)
      if (mod && mod.id !== name) {
        this.alias.set(mod.id, name)
        this.idOf.set(name, mod.id)
      }
      const targets = await this.source.targets(doc, file)
      for (const t of targets) {
        if (t.id === mod?.id || this.morphs.has(t.id)) continue
        // a file's other morphs are driven by its formulas, not dials of their own
        for (const p of t.parts) this.morphs.addCpuTarget(t.id, p.mesh, p.target, { label: p.label, group: 'Driven', hidden: true })
      }
      const parts = targets.find((t) => t.id === mod?.id)?.parts ?? []
      const ch = mod?.channel ?? {}
      const keep = mods.some((m) => Array.isArray(m?.formulas) && m.formulas.length)
      // slider limits as morphsFromDoc sets them, for a controller that has no deltas to say
      const limited = ch.clamped !== false
      const min = typeof ch.min === 'number' && limited ? Math.max(-1, ch.min) : (parts[0]?.min ?? 0)
      const max = typeof ch.max === 'number' && limited ? Math.min(2, ch.max) : (parts[0]?.max ?? 1)
      return { parts, keep, label: ch.label ?? mod?.label, min, max }
    }
  }

  private nameOf(id: string): string {
    return this.alias.get(id) ?? id
  }

  /** A property's value before formulas: a dial, a posed bone channel, 0 for a joint centre's offset. */
  private base(key: Key): number | undefined {
    if (key.startsWith('m:')) return this.morphs.channel(this.nameOf(key.slice(2)))?.value
    const b = boneKey(key)
    if (!b) return undefined
    if (POSE_PROPS.has(b.prop)) return this.rig?.posed(b.bone, b.prop, b.axis)
    return this.rig?.hasBone(b.bone) ? 0 : undefined
  }

  /** Re-evaluates every formula and applies what changed. Re-entrant calls run once more at the end. */
  update() {
    if (this.running) {
      this.again = true
      return
    }
    this.running = true
    try {
      do {
        this.again = false
        this.run()
      } while (this.again)
    } finally {
      this.running = false
    }
  }

  private run() {
    const value = this.graph.evaluator((k) => this.base(k))
    const names = new Set<string>()
    for (const ch of this.morphs.channels) if (ch.value !== 0 || this.morphs.weightOf(ch.name) !== 0) names.add(ch.name)
    const driven = new Map<string, number>()
    const centers = new Map<string, THREE.Vector3>()
    for (const key of this.graph.outputs()) {
      if (key.startsWith('m:')) {
        const id = key.slice(2)
        const name = this.nameOf(id)
        if (!this.morphs.has(name)) {
          // a morph a formula moves that isn't loaded: worth loading once it moves
          const file = this.graph.fileOf(id) ?? this.source.find(id)
          if (!file || !value(key)) continue
          this.morphs.addLazy(name, this.loader(file, name), { group: 'Driven', hidden: true })
        }
        names.add(name)
        continue
      }
      const b = boneKey(key)
      const pb = b && this.rig?.get(b.bone)
      if (!b || !pb) continue
      const v = value(key)
      if (v === undefined) continue
      if (POSE_PROPS.has(b.prop)) {
        const d = v - (this.rig!.posed(pb.id, b.prop, b.axis) ?? 0)
        if (Math.abs(d) > EPS) driven.set(`${pb.id}|${b.prop}|${b.axis}`, d)
      } else if (b.prop === 'center_point' && XYZ.has(b.axis)) {
        const d = v - (this.baseline.get(key) ?? 0)
        if (Math.abs(d) <= EPS) continue
        let c = centers.get(pb.id)
        if (!c) centers.set(pb.id, (c = new THREE.Vector3()))
        c.setComponent(b.axis === 'x' ? 0 : b.axis === 'y' ? 1 : 2, d)
      }
    }
    const weights: [string, number][] = []
    for (const name of names) {
      const w = value(`m:${this.idOf.get(name) ?? name}`) ?? this.morphs.get(name)
      if (Math.abs(w - this.morphs.weightOf(name)) > EPS) weights.push([name, w])
    }
    if (weights.length) this.morphs.applyWeights(weights)
    if (this.rig) {
      this.rig.setDriven(driven)
      this.rig.setCenterOffsets(centers)
      // controllers that bend joints want the correctives as much as posing does
      if (driven.size) void this.rig.loadCorrectivesOnce()
    }
  }

  /**
   * Takes the joint centres the formulas give now as where the figure's skeleton already is: a
   * character's scene file stores its bones at the centres its shape moved them to.
   */
  captureBaseline() {
    const value = this.graph.evaluator((k) => this.base(k))
    this.baseline.clear()
    for (const key of this.graph.outputs()) {
      const b = boneKey(key)
      if (b?.prop !== 'center_point') continue
      const v = value(key)
      if (v) this.baseline.set(key, v)
    }
  }

  /** Waits for every load the formulas asked for, and for the loads those asked for. */
  settled(): Promise<void> {
    return this.morphs.settled()
  }
}
