"""Compares two run.py summaries drape by drape: python -I compare.py <labelA> <labelB>"""
import json
import os
import sys

# summaries live beside this script, in a folder per gate (FV_GATE_DIR: another)
out = os.environ.get('FV_GATE_DIR', os.path.dirname(os.path.abspath(__file__)) + '/g0')
a = json.load(open(f'{out}/summary_{sys.argv[1]}.json'))
b = json.load(open(f'{out}/summary_{sys.argv[2]}.json'))
worst = {}
same, differ = 0, 0
for case in a:
    print(f'== {case}: wall {a[case]["wall"]:.1f} s / {b[case]["wall"]:.1f} s')
    for key, x in a[case]['drapes'].items():
        y = b[case]['drapes'].get(key)
        if key.endswith('/ms'):
            print(f'   {key}: {x:.0f} / {y:.0f} ms')
            continue
        if y is None:
            print('   missing', key)
            continue
        box = max(abs(p - q) for corner in ('min', 'max') for p, q in zip(x['box'][corner], y['box'][corner]))
        row = {'stretchMax': abs(x['stretchMax'] - y['stretchMax']), 'stretchP99': abs(x['stretchP99'] - y['stretchP99']),
               'over1.2': abs(x['stretchOver1.2'] - y['stretchOver1.2']), 'inside': abs(x['insideBody'] - y['insideBody']),
               'hem': abs(x['hemDropCm'] - y['hemDropCm']), 'box': box}
        for k, v in row.items():
            worst[k] = max(worst.get(k, 0), v)
        # the drape's bits (fv_parity's "bits", from step 12): equal means the same to the bit
        if x.get('bits') and y.get('bits'):
            if x['bits'] == y['bits']:
                same += 1
            else:
                differ += 1
                print('   bits differ', key)
        print(f"   {key}: hem {x['hemDropCm']:.2f}/{y['hemDropCm']:.2f}  p99 {x['stretchP99']:.4f}/{y['stretchP99']:.4f}  max {x['stretchMax']:.3f}/{y['stretchMax']:.3f}"
              f"  over1.2 {x['stretchOver1.2']}/{y['stretchOver1.2']}  inside {x['insideBody']}/{y['insideBody']}  box {box:.3f}")
print('worst differences:', {k: round(v, 4) for k, v in worst.items()})
if same or differ:
    print(f'the same to the bit: {same} of {same + differ} drapes')
