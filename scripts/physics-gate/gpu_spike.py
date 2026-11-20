"""Physics-plan step 13a, the GPU cloth spike: replays the cloth jobs (fv_parity's cases/cloth_jobs.json
writes them) on the CPU island and the GPU solvers with fv_cloth_bench, and prints a table: GPU time and
dispatches per simulated frame, and each drape's hem, top, stretch p99 and inside count beside the CPU's.

  python -I gpu_spike.py <jobs dir> <out dir> [--solvers cpu,gpu,cluster] [--cluster 1024] [--jobs a,b]
                         [--rounds 3]

The GPU solvers run `rounds` times, the CPU once; the table takes each GPU time's best round (anything
else on the GPU only adds) and says whether every round's drape was the same to the bit. Run it on an
idle GPU: a game or another renderer makes the times meaningless.
The go/no-go bar (docs/physics-plan.md step 13a): a simulated frame under 8 ms, and parity.
"""
import json
import os
import subprocess
import sys

renderer = 'F:/Games/Projects/3dProjects/3d/native/vk_gltf_renderer'
jobs_dir, out_dir = sys.argv[1], sys.argv[2]
args = sys.argv[3:]


def option(name, default):
    return args[args.index(name) + 1] if name in args else default


solvers = option('--solvers', 'cpu,gpu,cluster').split(',')
sizes = option('--cluster', '1024')
rounds = int(option('--rounds', '1'))
jobs = option('--jobs', 'sitb_standing,sitb_striding,dress_standing,dress_striding').split(',')
gpu_solvers = [s for s in solvers if s != 'cpu']
os.makedirs(out_dir, exist_ok=True)

runs = {job: {} for job in jobs}  # job -> solver key -> list of runs
info = {}
for r in range(rounds):
    for job in jobs:
        which = solvers if r == 0 else gpu_solvers
        # the GPU solvers in turn, a round in one order and the next in the other
        if r % 2:
            which = list(reversed(which))
        out = f'{out_dir}/{job}_{r}.json'
        with open(f'{out_dir}/{job}_{r}.log', 'w') as log:
            subprocess.run([renderer + '/_bin/Release/fv_cloth_bench.exe', f'{jobs_dir}/{job}.job', out, '--solvers', ','.join(which), '--cluster', sizes],
                           stdout=log, stderr=subprocess.STDOUT, timeout=1800)
        d = json.load(open(out))
        info[job] = d
        for key, run in d['runs'].items():
            runs[job].setdefault(key, []).append(run)
    print(f'round {r + 1} of {rounds} done', flush=True)

for job in jobs:
    d = info[job]
    print(f"== {job}: {d['free']} free vertices, {d['rows']} rows, {d.get('device', '')}")
    cpu = runs[job].get('cpu', [None])[0]
    for key, rs in runs[job].items():
        if any(r.get('failed') for r in rs):
            print(f'   {key:12s} failed')
            continue
        r = rs[0]
        if key == 'cpu':
            head = f"   {key:12s} {r['msPerFrame']:6.1f} ms/frame on the CPU" + ' ' * 46
        else:
            best = min(rs, key=lambda x: x['gpuMsPerFrame'])
            same = all([dr['bits'] for dr in x['drapes']] == [dr['bits'] for dr in r['drapes']] for x in rs)
            cut = r.get('cut', {})
            head = (f"   {key:12s} {best['gpuMsPerFrame']:6.2f} ms/frame GPU (collide {best['collideMsPerFrame']:5.2f}, hold {best['holdMsPerFrame']:4.2f})"
                    f" {r['dispatchesPerSubstep']:5.1f} disp/substep {'same' if same else 'DIFFER':6s}"
                    + (f" {cut['clusters']:3d} cl" if cut else '       '))
        drapes = []
        for k, dr in enumerate(r['drapes']):
            ref = cpu['drapes'][k] if cpu and key != 'cpu' else None
            s = f"{dr['mesh'][-10:]}: hem {dr['hemDropCm']:6.2f}"
            if ref:
                s += f" ({dr['hemDropCm'] - ref['hemDropCm']:+.2f})"
            s += f" top {dr.get('topY', 0):6.1f} p99 {dr['stretchP99']:.3f} in {dr['insideBody']}"
            if 'fromCpu' in dr:
                s += f" mean {dr['fromCpu']['meanCm']:.2f}"
            drapes.append(s)
        print(head + ' | ' + ' | '.join(drapes))
json.dump(runs, open(f'{out_dir}/runs.json', 'w'), indent=1)
