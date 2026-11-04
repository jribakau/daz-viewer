"""Gate G0: per drape and number, the change across builds against the spread within each build.

python -I gate.py pre32,pre32b,pre4 post,postb
The noise floor of a number is the largest difference between two runs of one build (any partition);
the change is the largest difference between a run of the old build and one of the new.
"""
import itertools
import json
import os
import sys

# summaries live beside this script, in a folder per gate (FV_GATE_DIR: another)
out = os.environ.get('FV_GATE_DIR', os.path.dirname(os.path.abspath(__file__)) + '/g0')
old = sys.argv[1].split(',')
new = sys.argv[2].split(',')
runs = {label: json.load(open(f'{out}/summary_{label}.json')) for label in old + new}


def numbers(drape):
    box = drape['box']
    return {'hem': drape['hemDropCm'], 'p99': drape['stretchP99'], 'max': drape['stretchMax'], 'over1.2': drape['stretchOver1.2'],
            'inside': drape['insideBody'], **{f'box{c}{i}': box[c][i] for c in ('min', 'max') for i in range(3)}}


worse = []
times = {}
first = runs[old[0]]
for case in first:
    for key in first[case]['drapes']:
        if key.endswith('/ms'):
            times[f'{case} {key}'] = ([runs[l][case]['drapes'][key] for l in old], [runs[l][case]['drapes'][key] for l in new])
            continue
        vals = {l: numbers(runs[l][case]['drapes'][key]) for l in old + new}
        for metric in vals[old[0]]:
            within = [abs(vals[a][metric] - vals[b][metric]) for group in (old, new) for a, b in itertools.combinations(group, 2)]
            across = [abs(vals[a][metric] - vals[b][metric]) for a in old for b in new]
            noise, change = max(within), max(across)
            if change > noise + 1e-9:
                worse.append((case, key, metric, round(noise, 4), round(change, 4)))
print('over the noise floor (case, drape, number, noise, change):')
for w in worse:
    print('  ', *w)
print(f'{len(worse)} of {sum(len(numbers(d)) for c in first for k, d in first[c]["drapes"].items() if not k.endswith("/ms"))} numbers')
print('settle time, old / new (ms):')
ratios = []
for k, (a, b) in times.items():
    oa = min(x for x, l in zip(a, old) if not l.endswith('4'))
    nb = min(b)
    ratios.append(nb / oa)
    print(f'   {k}: {oa:.0f} / {nb:.0f}  x{nb / oa:.3f}')
print(f'worst ratio x{max(ratios):.3f}, all steps x{sum(min(b) for a, b in times.values()) / sum(min(x for x, l in zip(a, old) if not l.endswith("4")) for a, b in times.values()):.3f}')
