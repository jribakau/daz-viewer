// Copies the Draco and Basis (KTX2) decoders from the installed three.js into public/vendor so
// the app can load compressed glTF offline. Runs on postinstall.
import { cpSync, existsSync, mkdirSync } from 'node:fs'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'

const root = join(dirname(fileURLToPath(import.meta.url)), '..')
const threeDir = join(root, 'node_modules/three')

const copies = [
  [join(threeDir, 'examples/jsm/libs/draco/gltf'), join(root, 'public/vendor/draco')],
  [join(threeDir, 'examples/jsm/libs/basis'), join(root, 'public/vendor/basis')],
]

for (const [from, to] of copies) {
  if (!existsSync(from)) {
    console.warn(`copy-decoders: ${from} not found, skipping`)
    continue
  }
  mkdirSync(to, { recursive: true })
  cpSync(from, to, { recursive: true })
  console.log(`copy-decoders: ${to}`)
}
