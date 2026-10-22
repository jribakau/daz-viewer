# Figure Viewer

A desktop viewer for DAZ Studio figures and Blender models. It has two render modes that share one scene:

- **Real-time**: physically based shading, HDRI lighting, soft shadows, ground-truth ambient occlusion (GTAO), temporal anti-aliasing, and DAZ skin with its translucent share baked into its colour (a subsurface shader for other figures). Runs at display refresh on an RTX 4080.
- **Path trace**: progressive GPU path tracing with Open Image Denoise. It restarts at low resolution when the camera moves, like the Iray preview in DAZ Studio, and finishes a clean 256-sample frame in a few seconds.

Built with Tauri 2, Svelte 5, three.js r186 (`WebGPURenderer`) and [three-gpu-pathtracer](https://github.com/gkjohnson/three-gpu-pathtracer) 0.0.27 (WebGPU backend).

## Run it

```
pnpm install          # also copies the Draco/KTX2 decoders into public/vendor
pnpm samples          # optional: downloads free test models and HDRIs into samples/
pnpm tauri dev        # desktop app with hot reload
pnpm tauri build      # NSIS installer in src-tauri/target/release/bundle/nsis
pnpm check            # TypeScript + Svelte checks
```

Requires WebGPU in the Microsoft Edge WebView2 Runtime, which is standard on current Windows 11. If the app reports that WebGPU is unavailable, update the WebView2 runtime and the GPU driver.

## Formats

| Format | Notes |
|---|---|
| glTF / GLB | Draco, Meshopt and KTX2 supported. Skinning, morph targets, animation, PBR extensions. Best choice for Blender exports. |
| FBX | Built for DAZ Studio exports. Phong materials become PBR; DAZ surfaces get presets for skin, eyes, lashes, nails and hair. Texture paths baked into the file are looked up by name in the model folder and the DAZ library's `Runtime/Textures`. Centimetres are converted to metres. |
| OBJ + MTL | Static meshes with textures. |
| DAZ `.duf` / `.dsf` | Read natively from a DAZ content library: geometry, UV sets, skeleton and skin weights, Iray Uber and PBRSkin materials (including PBRSkin's detail and makeup layers), and morphs. Morphs a character applies load immediately; every other morph installed for the figure appears as a slider and loads on first use. |
| HDR / EXR | Drop or open one to use as the environment. |

Open files with **Open**, drag them onto the window, or pick them in **Library**, which also lists the test models and HDRIs from `pnpm samples`.

## Scenes

**Save scene…** writes a `.fvscene` file (JSON): which model is open and where it came from, what it wears, every morph dial, the pose, node transforms and visibility changed in the Scene tab, material edits, lighting (environment file, intensity, rotation, background, sun), exposure and tone mapping, the camera (position, target, lens, depth of field), the render options and the render mode (real-time, path trace or RTX). **Load scene…**, **Open** and drag-drop read it back: the model loads with the saved subdivision level, the items go on, then dials, pose, edits, lighting and camera are set, and the RTX renderer starts if the scene was saved from it. Files are referred to by path (a DAZ figure also by its content library and library-relative path), so a scene opens on another machine only when its content sits in the same places. Ctrl+Shift+S saves a scene.

## DAZ content

1. Install *Genesis 9 Starter Essentials* (free) with DAZ Central or Daz Install Manager.
2. In the app, press **Library**, select **DAZ library** and choose the library folder. It is the folder that contains `data`, `People` and `Runtime`.
3. Pick a figure or character from the grid.

The **Library** window is one browser for everything: installed packages, the DAZ library folder and the samples, in a single grid with the same search, figure filter and category chips. The sidebar narrows it to one source or one package. Items that are both installed and in the DAZ library folder are listed once.

### Installing product archives

Product archives you downloaded can be installed without DAZ Studio. Press **Library**, then **Install archives…**, or drop .zip, .rar or .7z files onto the window. The Library lists installed packages with their product images, lets you browse their characters, clothing, hair and poses, loads an item on click, and uninstalls packages. It warns when a package needs a base figure that isn't installed, e.g. Genesis 8 Starter Essentials (free from DAZ).

The same installer runs from the command line:

```
pnpm assets install "C:\Downloads\Victoria_8_Pro_Bundle.rar"   # .zip/.rar/.7z or a folder; --dry-run, --force
pnpm assets list
pnpm assets uninstall 43673                                      # id, product name or SKU
```

It unpacks nested archives, installs Install Manager packages (`Manifest.dsx` + `Content/`) and loose library folders, and skips promo images and UV templates. From source, content goes to `assets/daz/` (gitignored); a packaged build uses `%LOCALAPPDATA%\io.github.jribakau.figureviewer\assets`. DAZ files resolve against the installed assets first and then the **DAZ library** folder, so content in either can depend on the other. Extraction uses Windows' built-in `tar.exe` (bsdtar) or 7-Zip. The installer is `src-tauri/src/installer.rs`.

Exporting FBX from DAZ Studio also works. Include morphs in the exporter's Morphs tab if you want sliders.

**Not supported yet** in the native loader: HD morphs, DAZ's smoothing modifier (layered clothing can still poke through the layer above it where it is not simulated), dForce strand hair as round strands (see below), and DAZ Studio instances (node instances and scattered instance groups aren't drawn; the load warns).

Polygon dForce (a Dynamic Surface on clothing, hair cards, a cape or a drape) settles on the current pose. The asset's surface stiffness, density and influence map are read from the wearable, the cage is draped against the posed figure in a background job, and the result is kept as a hidden morph, so skinning and subdivision stay as they are. It runs when the item is worn and again after the pose or shape stops changing. The Scene tab's **dForce** checkbox turns that morph off, and **Resimulate** runs it again. It is this viewer's solver, so a preset reads as the same kind of fabric rather than a frame copied from DAZ Studio. Strand-based hair is not simulated.

dForce strand hair (polylines with an OmniHair material) is drawn as flat ribbons along each strand, at the material's line widths and facing out from the head. Their colour follows OmniHair's melanin and dye mix, read back with a brightness fitted to DAZ's own preset thumbnails, and is averaged from root to tip. A texture on the strands' UV set does not reach the ribbons.

### Dressing a figure

With a DAZ figure open, clothing, hair, anatomy (eyes, mouth, lashes, brows, geografts) and hand props from the Library go **on** the figure instead of replacing it, as in DAZ Studio. The Library filters to the loaded figure's content and marks what it wears; click a worn item again to take it off, or Shift+click to open an item on its own. Dropping or opening a wearable .duf does the same.

- **Fit**: items conform to the figure's skeleton and pose, and bind at the joint centres a character's shape moved. Body morphs carry over to every item: an item's own fitted copy of a morph (same name, which DAZ clothing ships for the base shapes) is used when there is one, otherwise the morph is projected from the closest point on the body. Rigid parts (eyeballs, teeth) move as a block, and geograft seams stay welded while the body polygons they replace are hidden.
- **Adjustments**: an item's own morphs that aren't copies of figure morphs (Loosen Neck, Expand All, hair styles) appear in the Morphs tab, grouped under the item.
- **Presets**: material, shape, property and pose presets apply to whatever they were made for, worn item or figure, without selecting anything first. A colour variant for the pants changes the pants, a hair style changes the hair, a skin MAT changes the figure.
- **Outfits**: a full-outfit file puts on every piece; a piece already worn is replaced by the outfit's copy.
- The Scene tab's **Wearing** list hides or takes off each item, and **Undress** takes off all clothing.

Items made for another figure still go on, with a warning, but don't follow the pose.

### Posing DAZ figures

**Formulas.** DAZ figures wire their dials together with ERC formulas, and the main figure's run as DAZ Studio runs them (`src/lib/pose/erc.ts`, applied by `FigureDriver.ts`): a character preset's controller drives its shape morphs, an expression or hand-pose controller drives morphs and bone rotations, a bone's bend drives its joint correctives, and a body shape moves the joint centres. The formulas' sum and multiply stages, channel limits, splines and chains of controllers are all evaluated. The graph grows as files load: a dial's file is read when the dial is first set, the morphs its formulas move load as hidden channels, and the joint correctives join on the first pose change. A morph that a controller moves keeps its own dial at what you set it to, and its tooltip shows the weight it is applied at. When joint centres move, every skin re-binds at the new centres, worn items included, so bends pivot where the shape put the joint. A character's scene file stores the centres its shape already moved, so offsets count from there. End-point and orientation formulas are not followed, and only the formulas of files loaded so far are known. Worn items' and props' own controllers still fold into their morphs linearly.

Figures opened as `.duf` get a **Pose** tab: a slider for every movable bone channel, with the figure's own limits and labels, grouped by body region. **Load pose…** applies a DAZ pose preset (`.duf`); opening one from the library does the same. Joint corrective morphs follow the bones, as in DAZ Studio. Conforming clothing bones follow the figure's. Pose controller dials in a preset (hand poses, expressions) are set like any dial and bend the bones their formulas name; a dial the figure doesn't have is skipped with a notice. The Scene tab can move, rotate and scale any node of any model.

### Subdivision

**Render › Geometry › Subdivision** smooths DAZ figures and clothing as DAZ Studio does: Catmull-Clark subdivision with OpenSubdiv's rules (sharp boundary edges, UVs kept in place only at UV corners), at level 1 or 2. DAZ Studio renders figures at level 2. It is off by default and applies to the next model you load. Only meshes DSON marks as SubD are subdivided, so strand hair cards and props modelled as polygons keep their shape.

The refined vertices are numbered as OpenSubdiv numbers them, level by level. `test/subdiv` checks positions, quads and UVs against OpenSubdiv's own output on meshes with UV seams, open boundaries, triangles, n-gons, poles, a non-manifold vertex and an edge shared by three faces. Morphs, joint correctives, fitting to the body and rigidity all work on the base mesh and are refined with the same stencils, so they behave exactly as without subdivision.

Differences from DAZ Studio:

- **Skinning:** skin weights are refined like positions, and the subdivided mesh is skinned. DAZ subdivides the posed base mesh instead. The two differ slightly where weights change quickly, such as at bent elbows.
- **Geografts:** the body and a graft are subdivided separately, so a hairline gap can show along the seam.
- **One level for everything:** the per-item SubD level a scene stores is not read.
- **HD morphs** are not loaded, so HD characters lose the detail they add at the higher levels.

The subdivision is `src/lib/subdiv/catmark.ts`. Subdividing a Genesis-sized mesh to level 2 took about 0.6 s in testing, and gives it 16 times the polygons.

### Texture cache

DAZ textures load through a compressed cache. The first time a texture is used, the app decodes it, builds its mipmaps and compresses it to BC7 (normal maps at BC7's slowest, best preset, since the fast one visibly bends normals), then keeps the result on disk in the asset library's `.cache/textures` folder (`assets/.cache/textures` from source, `%LOCALAPPDATA%\io.github.jribakau.figureviewer\assets\.cache\textures` in a packaged build), so it grows on the same drive as the content. Later loads read it straight into the GPU, where it takes a quarter of the memory of an uncompressed texture: the Office Lady scene drops from 4.2 GB of GPU memory to 2.2 GB. Cooking runs in parallel across cores, about 3 s for that scene's textures. Editing a texture file re-cooks it.

**Render › Textures** turns the cache off and shows its size, with a button to clear it. It is capped at 20 GB, dropping the least recently used textures first. Cooked files are served from a loopback HTTP server, because the `model://` protocol moves large files at about a quarter of the speed. Model exports get the original images, not the compressed ones. The cooker is `src-tauri/src/texcache.rs`.

Cached textures are **streamed** within a GPU memory budget shared by everything loaded: **Render › Textures › Texture memory**, by default the graphics card's memory less 4 GB, and at least half of it. A quality level is where a texture's mip chain starts, so a texture can be lowered by dropping its top levels and raised by fetching the longer chain from the cache. Four times a second the viewer works out how much detail each texture needs on screen: the texels per pixel at the nearest point of every visible surface using it. Textures nothing visible uses keep 512 px.

A DAZ figure goes on screen as soon as its geometry and materials are built, without waiting for its textures. Each map starts as a neutral placeholder (light grey colour, flat normals, the material's own factors, hidden cutouts), arrives at 1K and is then raised to what the view needs, one finished fetch after another. Whatever needs the real pixels waits for them: RTX and GLB exports, the path tracer's texture atlas, and saved images, which also have the textures raised for the image's own size first.

- While everything fits, nothing is lowered.
- When memory is over budget, or textures on screen need room, the textures holding the most detail beyond what they need give it back first.
- When even the needed detail doesn't fit, every texture's target drops a level at a time until it does.

The stats overlay shows frames per second, the GPU's time for the last frame (from WebGPU timestamp queries, where the browser offers them) and the page's time to draw one. It also shows texture memory against the budget and how many textures are below the quality their screen size wants. The streamer is `src/lib/viewer/TextureStreamer.ts`.

The other renderers share the budget:

- **Path tracer:** its texture atlas is uncompressed, four times the size, so each texture goes in at the detail the view needs rather than everything that's loaded. When the camera settles on a view that needs more, such as a close-up, the atlas is repacked. On the Office Lady scene the atlas takes 164 MB from the overview, where packing everything loaded would take about 2 GB.
- **RTX:** the glTF it loads points at the cooked KTX2 files, which the renderer reads straight from disk as BC7, so cached textures aren't decoded and re-encoded for it. Where glTF's conventions differ from three.js', the cooker keeps a converted variant: normal maps with green inverted, and roughness maps as metallic-roughness. Only materials that merge two images, alpha into base colour or a separate metalness map, are still decoded.
- The atlas and RTX's copies count against the budget, which is why **Auto** can leave the textures everything but 4 GB of the card.

### Lights in DAZ scenes

Iray lights are glowing surfaces: a lamp's diffuser or a screen with a luminance in cd/m² (or lumens or watts), an emission colour or texture, and a colour temperature. The path tracer and RTX render them at that brightness and are lit by them; RTX samples them directly as area lights. Brightness depends on the scene's camera exposure, so the exposure value and film ISO are read from its Tonemapper Options. A scene set to Iray's **Scene Only** environment, such as the Office Lady night set, renders in the path tracer and RTX without the environment and sun. The real-time view stays a cheap preview: emitters show a plain glow and light nothing, and the Light tab's environment applies as usual. The conversion is `src/lib/loaders/dson/emission.ts`.

## Real-time vs path traced

Both modes share materials, lights and the environment. A few things differ:

- The real-time view shows DAZ skin with its translucent share blended into the base colour by the texture cooker, which matches the RTX view's colour cheaply; backlit glow and subsurface scattering are the path tracers' work. Figures without DAZ surface data get a real-time subsurface shader instead.
- Playing an animation switches back to real-time. Pause on a frame and switch to path trace to render that pose.
- Morph, pose and visibility changes rebuild the path tracer's scene, which takes a moment on large figures.
- Toon "outline shell" meshes are skipped by the path tracer, which would otherwise treat them as walls around the model.

The path tracer stops at the target sample count (Render tab) and then runs the denoiser. Render scale below 1 traces fewer pixels and upscales with FSR 1.

## View, camera and export

The **View** tab has the camera and viewport settings, saved between sessions:

- **Camera**: focal length (35 mm film, fitted to the viewport's long edge) with lens presets, named views, *Frame all* / *Frame selected*, and saved views (position, target and lens).
- **Depth of field**: f-stop, focus on the orbit target or at a fixed distance (*Pick focus point* takes it from a click on the model), and bokeh shape. The path tracer and the RTX renderer render it; the real-time view stays sharp.
- **Navigation**: orbit, zoom and pan speed, smooth motion, zoom to cursor, turntable.
- **Display**: Shaded, Clay, Wire or Normals display, ground grid, axis gizmo (click an axis to look along it), stats overlay and selection box. The render resolution and **Idle when still**, which stops drawing about a second after the view settles (TRAA has converged, or the path tracer has reached its target and denoised), are at the top of the Render tab.

Shortcuts: F frame all, Shift+F frame selected, 1 / 3 / 7 front, right and top (Ctrl for the opposite side), G grid, P path trace, Ctrl+S save image, Ctrl+E export.

**Export…** renders an image at any size (presets up to 4K and posters, or custom; PNG, JPEG or WebP) with the current renderer: real-time after TRAA settles, or path traced to the target sample count and denoised. The grid and selection box are left out. While RTX is showing, it saves the RTX frame. The **Model** tab saves the loaded model as GLB with its current pose, morphs and materials, skeleton, skin weights and animations, for use in Blender and similar tools.

## Layout

```
src/lib/viewer/      Viewer (renderer, raster pipeline, modes), PathTrace (tracer wrapper), Lighting, Textures
src/lib/loaders/     glTF, FBX, OBJ, and dson/ for native DAZ files
src/lib/materials/   PBR conversion, DAZ surface presets, skin material
src/lib/morphs/      MorphSet: GPU morph targets or sparse CPU morphs, and morph followers (worn items)
src/lib/subdiv/      Catmull-Clark subdivision matching OpenSubdiv, for DAZ SubD meshes
src/lib/workers/     Web Workers for heavy work: DSON parsing, mesh building, subdivision, skin and morphs; path tracer BVHs; image decodes
src/lib/wardrobe/    Wardrobe: putting items on a DAZ figure, taking them off, applying presets to them
src/components/      Svelte UI
src-tauri/src/       model:// file protocol, settings, library scan
test/fixtures/       generated mini DAZ library for testing the native loader
```

`PathTrace.ts` is the only module that imports three-gpu-pathtracer, so upstream API changes stay in one file.

Heavy work stays off the page's thread, so the view keeps drawing and the UI keeps answering:

- **Reading DAZ files:** a pool of workers decompresses and parses them. The bulk tables (vertices, polygons, morph deltas, weights, UVs) come back as typed arrays and the small rest as JSON text, so the page parses almost nothing; a scene file with no tables comes back as it was (`src/lib/workers/dsonJobs.ts`, `src/lib/loaders/dson/rows.ts`).
- **Loading DAZ figures:** a mesh worker splits vertices along UV seams, subdivides, welds the first normals, refines skin weights and turns morph deltas into targets. It keeps each mesh's subdivision for later jobs (`src/lib/workers/meshJobs.ts`).
- **Path tracer:** skinned and morphed meshes are baked at the pose, and their tangents made and BVHs built, in a pool of two to four workers while the raster view keeps drawing, and the tracer swaps over when they are done (`src/lib/workers/bvh.ts`). A mesh whose pose, shape and place haven't changed keeps its bake and BVH, so hiding an item, moving a prop or toggling the floor doesn't bake the figure again (`bakeKey`).
- **Morph sliders and posing:** a change adds only the weight differences, re-welds normals around the vertices that moved, and uploads only the changed vertex range (`MorphSet.flush`).
- **Images:** HDR and EXR environments, and TIFF textures (which browsers can't decode), are decoded in a pool of workers; three's loaders would decode them on the page, seconds for an 8K environment (`src/lib/workers/decodeJobs.ts`). Other image formats decode on the browser's own image threads.
- **Worn items:** binding an item to the body for auto-follow runs in the mesh worker too.
- **Shadows:** the sun's shadow map is redrawn only when the scene changes, not when the camera moves.

Still on the page: the path tracer's own scene packing.

## Testing in a browser

`pnpm dev` serves the same UI to Chrome or Edge. Files can be dropped onto the page, and these query parameters load files from the dev server:

```
http://localhost:1420/?load=samples/khronos/DamagedHelmet.glb&mode=pathtrace
http://localhost:1420/?library=test/fixtures/daz-library&load=People/Test/Box%20Figure.duf
```

With `library`, `load` takes several comma-separated files: the first opens, the rest are put on it (wearables) or applied to it (presets).

Regenerate the DAZ fixture with `node test/fixtures/make-daz-fixture.mjs`. For performance work, `node test/fixtures/make-heavy-figure.mjs` writes a Genesis-sized library (a 24,000-vertex figure with 41 morphs and a conforming shirt) to `test/fixtures/heavy-library`, which git ignores:

```
http://localhost:1420/?library=test/fixtures/heavy-library&load=People/Heavy/Tube%20Figure.duf,People/Heavy/Shirt.duf
```

`pnpm test` runs the unit tests under `test/`, one folder per area; `cargo test` in `src-tauri` runs the Rust ones. The subdivision reference (`test/subdiv/reference.json`) comes from OpenSubdiv itself: build `test/subdiv/osdref.cpp` against OpenSubdiv's CPU library and run `OSDREF=/path/to/osdref pnpm vitest run test/subdiv/make-reference.test.ts`.

## Licences

Sample assets downloaded by `pnpm samples` come from the Khronos glTF Sample Assets, the three.js examples and Poly Haven (CC0); see each source for terms. The OIDN weights in `public/oidn` are from Intel Open Image Denoise (Apache 2.0). DAZ content is not redistributable and is never bundled.

## RTX renderer (DLSS Ray Reconstruction)

**RTX**, the third renderer in the toolbar next to Real-time and Path trace, hands the scene to a native Vulkan path tracer: NVIDIA's [vk_gltf_renderer](https://github.com/nvpro-samples/vk_gltf_renderer) with DLSS Ray Reconstruction. It runs headless as a render server and streams its frames into the viewport, so the same orbit controls, dialogs and overlays keep working. While you orbit or edit, Ray Reconstruction gives a clean frame from one sample per pixel; half a second after the view stops it switches to accumulating samples with the OptiX denoiser, like the web path tracer, and sharpens into a converged image (the overlay says **refining**). Its bounces, refining, denoiser, DLSS input size and resolution cap are in the Render tab. Build it once with:

```
pnpm rtx:build
```

RTX is a live editor view. Camera, exposure, environment, viewport size, materials, morphs, poses, visibility, transforms, the sun, the floor and animation playback all update in the RTX frame as you edit, without reloading. Only a new model, a new material object or a texture change re-sends the scene; **Reload RTX** does it by hand. **Save image** saves the RTX frame while it's showing. Details, what our fork changes and the limits are in [native/README.md](native/README.md). The renderer and the DLSS runtime are NVIDIA's, under Apache 2.0 and the NVIDIA DLSS SDK licence.
