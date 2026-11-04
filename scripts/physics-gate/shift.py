"""Whether the new build's drapes are the old ones' kind: for the gate's numbers (hem, stretch p99,
inside count, over-stretched edges) each new run against the old runs' spread (any partition): inside
their range or not, and its shift from their mean in their standard deviations, signed.

python -I shift.py pre32,pre32b,pre4,part4,part8,part16,part32,part64 post,postb
"""
import json
import os
import statistics
import sys

# summaries live beside this script, in a folder per gate (FV_GATE_DIR: another)
out = os.environ.get('FV_GATE_DIR', os.path.dirname(os.path.abspath(__file__)) + '/g0')
old = sys.argv[1].split(',')
new = sys.argv[2].split(',')
runs = {label: json.load(open(f'{out}/summary_{label}.json')) for label in old + new}
key_of = {'hem': 'hemDropCm', 'p99': 'stretchP99', 'inside': 'insideBody', 'over1.2': 'stretchOver1.2'}
inside, total, z = 0, 0, {m: [] for m in key_of}
outside = []
first = runs[old[0]]
for case in first:
    for drape in first[case]['drapes']:
        if drape.endswith('/ms'):
            continue
        for metric, k in key_of.items():
            was = [runs[l][case]['drapes'][drape][k] for l in old]
            lo, hi, mu = min(was), max(was), statistics.mean(was)
            sd = statistics.pstdev(was)
            for l in new:
                v = runs[l][case]['drapes'][drape][k]
                total += 1
                if lo - 1e-9 <= v <= hi + 1e-9:
                    inside += 1
                else:
                    outside.append((case, drape, metric, l, v, lo, hi))
                if sd > 1e-9:
                    z[metric].append((v - mu) / sd)
print(f'{inside} of {total} new numbers inside the old runs\' range ({100 * inside / total:.0f}%; a draw from the same spread lands outside {len(old)} draws\' range {200 / (len(old) + 1):.0f}% of the time)')
for metric, zs in z.items():
    if zs:
        print(f'  {metric}: mean shift {statistics.mean(zs):+.2f} sd over {len(zs)}, largest {max(zs, key=abs):+.2f}')
print('outside:')
for o in outside:
    print('  ', o[0], o[1], o[2], o[3], round(o[4], 4), 'range', round(o[5], 4), round(o[6], 4))
