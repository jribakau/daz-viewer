"""Runs fv_parity's dForce cases and keeps each drape's numbers, for the physics plan's gates
(docs/physics-plan.md: G0 at step 7, G1 at step 12). Build fv_parity first.

python -I run.py <label>   writes summary_<label>.json, and each case's full result and log, to FV_GATE_DIR
                           (default: g0/ beside this script, which keeps the G0 summaries; point it at a
                           scratch folder for new runs, then copy the summaries you keep)
The G0 noise runs at 4 to 64 blocks (part*) were taken with a block-count override that is gone now.
g1/ keeps step 12's: the solver before its move (pre12h) and after (g1), each drape with its bits, which a
later run that should change nothing can compare against to the bit.
"""
import json
import os
import subprocess
import sys
import time

renderer = 'F:/Games/Projects/3dProjects/3d/native/vk_gltf_renderer'
# summaries live beside this script, in a folder per gate (FV_GATE_DIR: another)
out = os.environ.get('FV_GATE_DIR', os.path.dirname(os.path.abspath(__file__)) + '/g0')
cases = ['dforce_skirt_standing', 'dforce_skirt_striding', 'dforce_dress', 'dforce_cloth']
label = sys.argv[1]
env = dict(os.environ, DAZ_LIBRARY='F:/Games/Projects/3dProjects/3d/assets/daz')
os.makedirs(out, exist_ok=True)
summary = {}
for case in cases:
    res = f'{out}/{case}_{label}.json'
    t0 = time.time()
    with open(f'{out}/{case}_{label}.log', 'w') as log:
        subprocess.run([renderer + '/_bin/Release/fv_parity.exe', f'{renderer}/figure/tools/cases/{case}.json', res, '--root', out], env=env, stdout=log, stderr=subprocess.STDOUT, timeout=900)
    wall = time.time() - t0
    d = json.load(open(res))
    drapes = {}
    for step, body in d.get('dumps', {}).items():
        if isinstance(body, dict) and 'dforce' in body:
            for m in body['dforce']:
                drapes[f"{step}/{m['mesh']}"] = {k: m.get(k) for k in ('stretchMax', 'stretchP99', 'stretchOver1.2', 'insideBody', 'hemDropCm', 'box', 'softSagCm', 'bits')}
            drapes[f'{step}/ms'] = body.get('ms')
    summary[case] = {'wall': wall, 'drapes': drapes}
    print(case, f'{wall:.1f} s', len(drapes), 'entries')
json.dump(summary, open(f'{out}/summary_{label}.json', 'w'), indent=1)
