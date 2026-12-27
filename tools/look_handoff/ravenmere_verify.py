import sys, time, json, shutil
from pathlib import Path
import numpy as np
from PIL import Image
sys.path.insert(0, 'tools'); import perf_harness as ph
ph.BASE = 'http://127.0.0.1:8470'
out = Path('docs/evidence/look/smoke/finish/ravenmere'); out.mkdir(parents=True, exist_ok=True); res = {}
def q(ov, tier='60'): return ph.call('POST', '/api/quality', {'tier': tier, 'clear_overrides': True, 'overrides': ov})
def shot(name):
    r = ph.call('GET', '/api/screenshot'); shutil.copy(r.get('path') or r.get('file') or r.get('filename'), out / f'{name}.png')
    return np.asarray(Image.open(out / f'{name}.png').convert('RGB'), dtype=np.float32)
def pose(p): ph.set_pose(p); ph.wait_settled(log=lambda s: None); ph.set_pose(p); time.sleep(4)
def tod(t): ph.call('POST', '/api/daynight/set', {'enabled': True, 'paused': True, 'timeOfDay': t}); time.sleep(12)
street = [-36.0, 19.0, 15.0, 0.0, -8.0]
q({}); tod(14.0); pose(street); shot('day_tier60')
ph.call('POST', '/api/weather', {'preset': 'storm', 'transitionSeconds': 0, 'wetness': 1.0, 'puddles': 0.6}); time.sleep(8); shot('storm_tier60')
pose([-45.0, 26.0, 21.5, 0.0, 12.0]); shot('storm_sky_tier60'); pose(street)
q({}, 'moonshot'); time.sleep(6); a = shot('storm_wet_moonshot')
q({'reflect.environment': False, 'reflect.screen': False, 'reflect.fallback': False}, 'moonshot'); time.sleep(6); b = shot('storm_wet_moonshot_noreflect')
q({'reflect.roughness_max': 0.4}, 'moonshot'); time.sleep(6); c = shot('storm_wet_moonshot_rough04')
pc = lambda x, y: round(float((np.abs(x - y).max(axis=2) > 2).mean() * 100), 2)
res['reflect_on_vs_off_pct'] = pc(a, b); res['roughness_0.6_vs_0.4_pct'] = pc(a, c)
ph.call('POST', '/api/weather', {'reset': True}); q({}); tod(23.0); shot('night_tier60')
res['scene_at_end'] = ph.call('GET', '/api/scene/active').get('id'); tod(14.0)
json.dump(res, open(out / 'rav_verify.json', 'w'), indent=1); print(json.dumps(res))
