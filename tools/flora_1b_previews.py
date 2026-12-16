#!/usr/bin/env python3
"""Phase-1b preview set: phyxel_floraforge (core/voxfound/FloraModel) plants at the age where the model reaches each
forge template's measured height, the oak age series, oak decay stages 0-7 and 1-/2-cell leaves, written to
resources/templates_g8/flora_preview/fp_*.voxel (scratch, not committed) + docs/evidence/flora/p1b_preview_set.json.
Decay 5-7 use LogWeathered, which the engine gets in phase 2a: the rig substitutes LogSpruce (stated)."""
import json, math, subprocess, sys
d = json.load(open('resources/tree_growth.json'))
def H(s, a):
    h = d['species'][s]['height']
    if h['model'].startswith('chapman'):
        return h['hmax'] * (1 - math.exp(-h['k'] * a)) ** h['p']
    pts = [(0, 0)] + [(p[0], p[1]) for p in h['points']]
    for (a0, h0), (a1, h1) in zip(pts, pts[1:]):
        if a <= a1: return h0 + (h1 - h0) * (a - a0) / (a1 - a0)
    (a0, h0), (a1, h1) = pts[-2], pts[-1]
    return min(h1 + (a - a1) * (h1 - h0) / (a1 - a0), 40)
def ageFor(s, target):
    lo, hi = 0.0, d['species'][s]['max_lifespan_yr']['value']
    for _ in range(80):
        m = (lo + hi) / 2
        if H(s, m) < target: lo = m
        else: hi = m
    return hi
pairs = [('oak','forge_oak_m',15.0),('birch','forge_birch_l',17.25),('scots_pine','forge_pine_l',20.75),
         ('spruce','forge_spruce_l',16.0),('fir','forge_fir_l',17.0),('maple','forge_autumn_l',17.75),
         ('acacia','forge_acacia_l',15.0),('willow','forge_willow_l',16.25),('kapok','forge_jungle_l',21.75),
         ('coconut_palm','forge_palm_l',13.62),('hazel','forge_bush_m',4.0),('redwood','forge_redwood_xl',49.5)]
out = {'pairs': []}
exe = r'C:/Users/bpete/Documents/GitHub/phyxel-trees/build/Release/phyxel_floraforge.exe'
def run(args, name):
    r = subprocess.run([exe] + args + ['--out', f'resources/templates_g8/flora_preview/{name}.voxel'], capture_output=True, text=True)
    return json.loads(r.stdout)
for s, t, h in pairs:
    a = ageFor(s, h)
    st = run(['--species', s, '--age', f'{a:.3f}', '--seed', '7'], f'fp_{s}')
    out['pairs'].append({'species': s, 'template': t, 'template_H': h, 'age': round(a, 2), 'model': st})
    print(s, t, 'age', round(a, 1), 'H_model', round(st['H_model'], 2), 'H_vox', st['H_voxels'], 'cells', st['cells'], 'ms', round(st['ms_first'], 1))
for a in (5, 10, 20, 40, 80, 200, 500):
    st = run(['--species', 'oak', '--age', str(a), '--seed', '7'], f'fp_oak_age{a}')
    out.setdefault('oak_ages', []).append(st); print('oak age', a, st['H_voxels'], st['cells'])
a_oak = ageFor('oak', 15.0)
for k in range(8):
    st = run(['--species', 'oak', '--age', f'{a_oak:.3f}', '--seed', '7', '--decay', str(k)], f'fp_oak_decay{k}')
    out.setdefault('oak_decay', []).append(st); print('oak decay', k, st['cells'])
for lr in (1, 2):
    st = run(['--species', 'oak', '--age', f'{a_oak:.3f}', '--seed', '7', '--leaf-res', str(lr)], f'fp_oak_leaf{lr}')
    out.setdefault('oak_leafres', []).append(st); print('oak leafres', lr, st['cells'], st['leaf'])
for s in ('bracken','male_fern','foxglove','fly_agaric','saguaro','prickly_pear','barrel_cactus','common_reed','cattail','water_lily','pondweed','giant_kelp'):
    st = run(['--species', s, '--seed', '7', '--depth', '1.5' if s != 'giant_kelp' else '12'], f'fp_{s}')
    out.setdefault('small', []).append(st); print(s, st['H_voxels'], st['cells'])
json.dump(out, open('docs/evidence/flora/p1b_preview_set.json', 'w'), indent=1)
