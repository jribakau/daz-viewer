# Face capture

## The idea

Figure Viewer's figures can be posed and dressed, but their faces stay still unless someone dials
every expression by hand. Face capture copies a face onto the selected figure: from a photo, or live
from an ordinary camera, no depth sensor needed. A face tracker (Google's MediaPipe Face Landmarker)
runs inside the app on the PC. For each image it gives the 52 standard ARKit expression values and
the head's rotation. Those values come from FACS, the facial action vocabulary that Genesis 8.1 and
Genesis 9 faces are rigged with, so most of them land one to one on a dial the figure already has.
Genesis 3 and 8 get a rougher match through their expression dials.

The camera's frames and the photo stay in the app; only the values go to the renderer, through the
same commands the sliders use (`morph.set`, `pose.set`). A photo, or a camera session from start to
stop, is one step of the history: Ctrl+Z takes the whole capture off. The capture transfers
expressions only, never a person's facial identity.

## What is built (2026-11-09)

- **Pose › Face capture** (`src/components/FaceCapture.svelte`): *Photo…* reads one image, *Camera*
  drives the face live until *Stop camera*, the reset button puts the face dials at rest and the head
  straight. Strength (the expression's size, 0 to 2), Smoothing (the camera's 1€ filter), Head turn,
  Eyes follow, Mirror (swap left and right: a selfie saved mirrored). *Set neutral face* while the
  camera runs reads the person's relaxed face as the figure's resting one; it is kept in the settings
  (`face.neutral`, with the face's aligned points the fit reads against) and applies to the camera only. *Calibrate range* (2026-11-09) watches the person's
  biggest faces for 10 s and keeps the most each value reached (the third highest frame,
  `face.range`; before the fit it was `face.reach`, the network's values alone, and is no longer read): from then on each value runs from the resting face to that, so a value the tracker
  reads small still moves its dial all the way. A value moved less than 0.12 while calibrating, and
  where the eyes look, are not stretched. The camera keeps going on other tabs; it asks for 1280×720
  at up to 60 frames a second.
- **The mapping** (`src/lib/faceCapture.ts`, pure, `test/faceCapture.test.ts`): a figure's face is
  told by its dials (the morphs topic's names: `facs_bs_JawOpen` Genesis 9, `facs_bs_*_div2`
  Genesis 8.1, `eCTRL*` Genesis 3 and 8). Each rig's table lists every dial it sets and the values
  that make it; every dial is sent each frame, so a face that relaxes goes back to rest. The names
  are file stems, checked against the installed library when the test finds one.
  - Genesis 9: the `facs_bs_` units, and the `facs_ctrl_` controllers where ARKit has one value for
    what Genesis 9 splits (pucker, funnel, rolls, shrugs, press, eye wide).
  - Genesis 8.1: the `_div2` shapes, and the `facs_jnt_` joint units for the eyelids and jaw. Those
    were hidden as correctives until now (`dson::hiddenMorph`); they are DAZ's own Pose Controls
    dials, so they now show in the Morphs tab too.
  - Genesis 3 and 8: `eCTRL` dials, signed by DAZ's convention (the first word of "Up-Down" is
    positive; "Side-Side" is positive toward the figure's right). No dimples, shrugs or mouth close.
  - The upper lip and the smile (`lipOverSmile`, now only when there is no fit): the tracker reads a
    broad smile's upper lip as raised on its own too. A laughing photo read mouthUpperUp 0.90-0.92
    beside smiles of 0.95, its lip no higher than the smile takes it. Genesis 9's smile lifts the upper
    lip 2.5 mm at 0.95, and its upper-lip unit lifts it 5.9 mm at 1, so both lifted it 7.9 mm and bared
    the gums. 0.8 of the smile on the same side comes off the upper lip's value. It also took a snarl's
    raise away (the network reads a snarl's spread corners as a smile); the fit has neither problem.
  - Genesis 9 also gets the fit's units ARKit lacks: the brows squeezed (`facs_bs_BrowSqueeze`) and the
    nose's bridge wrinkled, which pulls the brows' inner ends down (`facs_bs_NoseSneerUpper`). Genesis
    8.1 has neither: the bridge goes half to its brow-down, half to its sneer. Genesis 3 and 8 get
    `eCTRLBrowSqueeze` and their per-side inner brows.
  - The eyes: each eye's Up-Down and Side-Side controller (both eyes as one on Genesis 3 and 8).
  - The head: Euler angles from the tracker's face matrix. The camera's axes are the subject's own
    (x to their left, y up, z forward), as a DAZ figure's are, so the angles carry over as they are.
    The upper neck takes 40% of the turn, the head the rest, each within its limits.
- **The fit of the points** (2026-11-09, `src/lib/faceFit.ts`, `test/faceFit.test.ts`): MediaPipe's
  network misses faces its own points show plainly, so the brows, mouth and jaw now come from a fit
  of the figure's units to the 468 points (`fuse`); the eyes, the nose's sneer, the jaw's push
  forward and the tongue stay the network's, and a cheek's squint is the more of the two.
  - Each unit's movement of the points was measured on a rendered Genesis 9 (Elena 9, each unit at 1,
    MediaPipe reading the render), its two sides made mirror images: `public/models/face_units.json`,
    written by `scripts/face-units.py` (render, then build; its docstring says what it needs). The
    nose's sneer and the jaw's forward push are left out: they move the points less than the
    tracker's own noise.
  - A face's points are aligned onto MediaPipe's canonical face by its own steady points (Horn's
    quaternion method), then a bounded least squares finds the units, 0 to 2 (real faces go further
    than the figure's units: an angry brow drops about twice Genesis 9's brow-down at 1; the dials
    stop at 1). Units seldom made in earnest (funnel, pucker, rolls, dimples, sideways moves) cost
    five times more, so they don't stand in for a common one; a unit's two sides are tied loosely.
  - The resting face it reads against: the camera's, once *Set neutral face* stores the person's
    points; otherwise (a photo, a camera without one) the canonical face with its lips closed, beside
    the four main ways 14 Genesis 9 characters' resting faces differ, fitted freely within 3 standard
    deviations.
  - The teeth: one photo can't tell a long chin from a dropped jaw by the points. The brightness along
    three lines between the lips can: teeth together are bright from lip to lip, an open jaw is dark
    between. The jaw is held to what the dark share of the lips' gap allows (`jawLimit`).
  - Measured (renders of Victoria 9, a face the units weren't measured on, 12 of the library's JW
    Daily Faces expressions, read by MediaPipe and put back on her): the network's values shrank
    smiles to a closed curve, turned frowns into a pout and lost the surprised mouth's shape; the fit
    brought the smiles, open mouths and frown corners back near the target, against her own resting
    face and against the average one alike. On the angry photo the network read an open jaw (0.40)
    and a smile; the fit reads bared teeth together (lower lip down 1.3, upper lip up 0.3-0.4, the
    bridge wrinkled 0.9-1.0, jaw held at 0.1 by the teeth). On the laughing photo, a broad open smile
    instead of a closed one. Both missed: the cheeks' squint the presets make, which the points barely show.
  - Cost: 0.3-2 ms a frame for the fit, 1 ms to set it up; the units file is 442 KB, read with the model.
- **The tracker** (`src/lib/faceTracker.ts`): `@mediapipe/tasks-vision` 1.1.1, the GPU delegate with
  a CPU fallback, loaded on first use. It hands over the network's values, the 478 points and how
  dark the gap between the lips is (the mouth's box drawn 96 pixels wide). The model is `public/models/face_landmarker.task` (float16
  v1, 3.7 MB, Apache 2.0). The WebView2 asks for the camera itself (the app sets no permission
  handler).
- **The history** (renderer, protocol 54): one gesture id's steps merge whatever command each is,
  under the gesture's `label` (docs/command-journal-plan.md, C2).

## What limits small expressions

Measured from the model files (2026-11-09): the landmark model reads the face as a 256×256 crop and
finds 478 points in 3D, but the blendshape model reads 146 of them in 2D to make its 52 values. The
rest of the points and their depth never reach the expression, and some values rarely come near 1.
The 1€ smoothing keeps 74-83% of a 0.05 twitch lasting 100-150 ms at Smoothing 0.5 and 85-92% at
0.3 (a simulation, 30 frames a second), so it costs a little; a calibrated range makes the same
twitch larger before it is smoothed. On the figure, Genesis 9's expression wrinkles (FACS Details:
brow furrows, crow's feet, nose wrinkles) are HD morphs (`.dhdm`), which the renderer doesn't read,
and their base-resolution part is hidden with them (`_HD2`): a captured face shows no creases.

What would raise it, cheapest first:

- **The fit of the points** (built 2026-11-09, above): the brows, mouth and jaw from all 468 points
  with Genesis 9's own units, brow squeeze and the nose's bridge among them.
- **A phone's depth camera** (moderate): Live Link Face on an iPhone with Face ID sends ARKit's own
  values, from a depth camera, at 60 frames a second; a network receiver in the app would feed the
  same mapping.
- **Expression wrinkles** (hard): reading `.dhdm` and applying it on the subdivided figure (the
  renderer already subdivides and refines sparse deltas). It shows on dialled faces too.
- **More of the face to the fit** (moderate): the eyes (the network's squint reads a G9 render's
  rest as 0.2-0.3), the cheeks' squint, a prior from how the library's expression presets combine units.

## Left out

- **A phone as the camera.** The tracker runs on the PC; a phone sending ARKit values over the
  network (Live Link Face and the like) would need a receiver in the app. The mapping already takes
  ARKit's names, `tongueOut` included, which MediaPipe doesn't give.
- **Recording a capture as a clip.** Captures aren't saved as pose clips for playback; the face
  stays as it was last.
- **Genesis 1 and 2**, and figures with no face dials face capture knows: the panel says so.
- **Teeth and tongue, cheek hollows, nostril flare**: Genesis 9 has units ARKit doesn't measure.
