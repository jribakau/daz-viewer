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
  (`face.neutral`) and applies to the camera only. *Calibrate range* (2026-11-09) watches the person's
  biggest faces for 10 s and keeps the most each value reached (the third highest frame,
  `face.reach`): from then on each value runs from the resting face to that, so a value the tracker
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
  - The upper lip and the smile (`lipOverSmile`): the tracker reads a broad smile's upper lip as
    raised on its own too. A laughing photo read mouthUpperUp 0.90-0.92 beside smiles of 0.95, its lip
    no higher than the smile takes it. Genesis 9's smile lifts the upper lip 2.5 mm at 0.95, and its
    upper-lip unit lifts it 5.9 mm at 1, so both lifted it 7.9 mm and bared the gums. 0.8 of the smile
    on the same side now comes off the upper lip's value (3.4 mm on that photo); a raise with no smile
    keeps all of it. The 0.8 is judged from that one photo.
  - The eyes: each eye's Up-Down and Side-Side controller (both eyes as one on Genesis 3 and 8).
  - The head: Euler angles from the tracker's face matrix. The camera's axes are the subject's own
    (x to their left, y up, z forward), as a DAZ figure's are, so the angles carry over as they are.
    The upper neck takes 40% of the turn, the head the rest, each within its limits.
- **The tracker** (`src/lib/faceTracker.ts`): `@mediapipe/tasks-vision` 1.1.1, the GPU delegate with
  a CPU fallback, loaded on first use. The model is `public/models/face_landmarker.task` (float16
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

- **Hand-made landmark measures** (moderate): from the 478 points, the Genesis 9 units ARKit has no
  value for (brow squeeze, nostril flare, lip compress and roll by the lips' thickness, mouth corner
  tightness), each over the person's resting face and reach.
- **A phone's depth camera** (moderate): Live Link Face on an iPhone with Face ID sends ARKit's own
  values, from a depth camera, at 60 frames a second; a network receiver in the app would feed the
  same mapping.
- **Expression wrinkles** (hard): reading `.dhdm` and applying it on the subdivided figure (the
  renderer already subdivides and refines sparse deltas). It shows on dialled faces too.
- **A solver over all 478 points** (hard): fit every Genesis 9 unit to the points' movement through
  a landmark-to-vertex match per generation and the units' deltas there, a regularised least squares
  each frame. Most room, most risk: sub-pixel jitter and weak depth.

## Left out

- **A phone as the camera.** The tracker runs on the PC; a phone sending ARKit values over the
  network (Live Link Face and the like) would need a receiver in the app. The mapping already takes
  ARKit's names, `tongueOut` included, which MediaPipe doesn't give.
- **Recording a capture as a clip.** Captures aren't saved as pose clips for playback; the face
  stays as it was last.
- **Genesis 1 and 2**, and figures with no face dials face capture knows: the panel says so.
- **Teeth and tongue, cheek hollows, nostril flare**: Genesis 9 has units ARKit doesn't measure.
