// Downloads free test assets into samples/ (gitignored): Khronos glTF samples, three.js example
// models (several exported from Blender), and Poly Haven HDRIs. DAZ figures can't be
// redistributed; install Genesis 9 Starter Essentials through DAZ Central instead.
//
//   pnpm samples           download anything missing
//   pnpm samples --force   re-download everything

import { mkdir, writeFile, stat } from 'node:fs/promises'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'

const root = join(dirname(fileURLToPath(import.meta.url)), '..', 'samples')
const force = process.argv.includes('--force')

// pinned so paths don't move under us
const KHRONOS = 'https://raw.githubusercontent.com/KhronosGroup/glTF-Sample-Assets/edc7c9e67c639d230715049ee31f9a96a6babbbe/Models'
const THREE = 'https://raw.githubusercontent.com/mrdoob/three.js/r186/examples/models'
const POLYHAVEN = 'https://dl.polyhaven.org/file/ph-assets/HDRIs/hdr/2k'

const files = [
  // PBR reference: metal, emissive, normal and occlusion maps
  ['khronos/DamagedHelmet.glb', `${KHRONOS}/DamagedHelmet/glTF-Binary/DamagedHelmet.glb`],
  // skinned + animated characters
  ['khronos/CesiumMan.glb', `${KHRONOS}/CesiumMan/glTF-Binary/CesiumMan.glb`],
  ['khronos/Fox.glb', `${KHRONOS}/Fox/glTF-Binary/Fox.glb`],
  // alpha modes: blend, mask, opaque
  ['khronos/AlphaBlendModeTest.glb', `${KHRONOS}/AlphaBlendModeTest/glTF-Binary/AlphaBlendModeTest.glb`],
  // sheen fabric
  ['khronos/SheenChair.glb', `${KHRONOS}/SheenChair/glTF-Binary/SheenChair.glb`],
  // Blender exports from the three.js examples
  ['blender/LittlestTokyo.glb', `${THREE}/gltf/LittlestTokyo.glb`],
  ['blender/Soldier.glb', `${THREE}/gltf/Soldier.glb`],
  ['blender/Michelle.glb', `${THREE}/gltf/Michelle.glb`],
  ['blender/Xbot.glb', `${THREE}/gltf/Xbot.glb`],
  // 52 ARKit blend shapes, KTX2 textures and meshopt compression: exercises the CPU morph path
  ['blender/facecap.glb', `${THREE}/gltf/facecap.glb`],
  // FBX with skinning and animation (Mixamo)
  ['fbx/Samba Dancing.fbx', `${THREE}/fbx/Samba%20Dancing.fbx`],
  // OBJ + MTL + JPG textures
  ['obj/male02/male02.obj', `${THREE}/obj/male02/male02.obj`],
  ['obj/male02/male02.mtl', `${THREE}/obj/male02/male02.mtl`],
  ['obj/male02/01_-_Default1noCulling.JPG', `${THREE}/obj/male02/01_-_Default1noCulling.JPG`],
  ['obj/male02/male-02-1noCulling.JPG', `${THREE}/obj/male02/male-02-1noCulling.JPG`],
  ['obj/male02/orig_02_-_Defaul1noCulling.JPG', `${THREE}/obj/male02/orig_02_-_Defaul1noCulling.JPG`],
  // environments (CC0)
  ['hdri/studio_small_09_2k.hdr', `${POLYHAVEN}/studio_small_09_2k.hdr`],
  ['hdri/kloofendal_48d_partly_cloudy_puresky_2k.hdr', `${POLYHAVEN}/kloofendal_48d_partly_cloudy_puresky_2k.hdr`],
  ['hdri/brown_photostudio_02_2k.hdr', `${POLYHAVEN}/brown_photostudio_02_2k.hdr`],
]

async function exists(p) {
  try {
    return (await stat(p)).size > 0
  } catch {
    return false
  }
}

let ok = 0
let skipped = 0
const failed = []
for (const [rel, url] of files) {
  const out = join(root, rel)
  if (!force && (await exists(out))) {
    skipped++
    continue
  }
  process.stdout.write(`  ${rel} ... `)
  try {
    const res = await fetch(url)
    if (!res.ok) throw new Error(`HTTP ${res.status}`)
    const buf = Buffer.from(await res.arrayBuffer())
    await mkdir(dirname(out), { recursive: true })
    await writeFile(out, buf)
    console.log(`${(buf.length / 1048576).toFixed(1)} MB`)
    ok++
  } catch (e) {
    console.log(`failed (${e.message})`)
    failed.push(rel)
  }
}

console.log(`\nsamples: ${ok} downloaded, ${skipped} already present, ${failed.length} failed -> ${root}`)
if (failed.length) process.exitCode = 1
