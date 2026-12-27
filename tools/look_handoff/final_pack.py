"""Final look pack, old look vs the new tier defaults: final_pack.py lab|rav; run from the repo root (engine on 8470, scene ready)."""
import json, os, shutil, subprocess, sys, time, urllib.request
A = 'http://127.0.0.1:8470'
import ctypes
ctypes.windll.kernel32.SetThreadExecutionState(0x80000000 | 0x1 | 0x2)   # keep the laptop and display awake while this runs (the first run died when it slept)
scene = sys.argv[1]
OUT = f'docs/evidence/look/final/{"looklab" if scene == "lab" else "ravenmere"}'
RAW = OUT + '/raw'
os.makedirs(RAW, exist_ok=True)
HEAD = subprocess.check_output(['git', 'rev-parse', '--short', 'HEAD']).decode().strip()
OLD = json.load(open('tools/look_handoff/inputs/old_look_overrides.json'))
GROUND = {'clear': {}, 'overcast': {}, 'mist': {}, 'fog': {}, 'drizzle': {'wetness': 0.5}, 'rain': {'wetness': 1.0, 'puddles': 0.5},
          'storm': {'wetness': 1.0, 'puddles': 0.7}, 'snow': {'snowCover': 0.7}, 'blizzard': {'snowCover': 0.95}}
# config -> (quality body, weather body or None)
CFG = {'old': ({"tier": "60", "clear_overrides": True, "overrides": OLD}, None)}
for t in ('above', '120', '60', '30', 'moonshot'):
    CFG['tier' + t] = ({"tier": t, "clear_overrides": True}, None)
for w, g in GROUND.items():
    CFG['wx_' + w] = ({"tier": "60", "clear_overrides": True}, {"preset": w, "transitionSeconds": 0, "wetness": 0, "puddles": 0, "snowCover": 0, **g})
LABEL = {'old': 'old look (everything off)', 'tierabove': 'tier "above"', 'tier120': 'tier 120', 'tier60': 'tier 60 (the default)',
         'tier30': 'tier 30', 'tiermoonshot': 'moonshot', 'wx_clear': 'tier 60, clear'}

if scene == 'lab':
    POSES = json.load(open('tools/look_handoff/inputs/pack_poses_looklab.json'))
    POSES['sky'] = [-10.0, 34.0, -10.0, 45.0, 12.0]
    WINDOW = 'LookLab'
    main = ['overview', 'sky', 'posts_oblique', 'materials', 'bays', 'grass_low']
    STILLS = {14: {'tier60': main, 'tiermoonshot': main, 'tierabove': ['overview', 'bays'], 'tier120': ['overview', 'bays'], 'tier30': ['overview', 'bays']},
              22: {'tier60': ['overview', 'lamp_bay2', 'glow_3x3'], 'tiermoonshot': ['overview', 'lamp_bay2', 'glow_3x3']}}
    d = json.load(open('tools/look_handoff/inputs/pack_paths_looklab_day.json')); n = json.load(open('tools/look_handoff/inputs/pack_paths_looklab_night.json'))
    wxpath = {"speed": 2.0, "waypoints": [[-12.0, 22.0, -12.0, 20.0, 4.0], [-8.0, 22.0, -12.0, 45.0, 6.0], [-4.0, 22.0, -12.0, 70.0, 4.0]]}
    PATHS = {14: {'posts_walk': d['posts_walk'], 'weather_pan': wxpath}, 22: {'glow_turn': n['glow_turn']}}
    CLIPS = {14: {'posts_walk': ['old', 'tier60', 'tiermoonshot'], 'weather_pan': ['old', 'tier60'] + ['wx_' + w for w in GROUND]}, 22: {'glow_turn': ['old', 'tier60']}}
    PV = 'Look Lab project (hand-built rig via tools/look_lab.py), engine-loaded'
else:
    POSES = json.load(open('tools/look_handoff/inputs/pack_poses_ravenmere.json'))
    WINDOW = 'Ravenmere'
    allp = list(POSES)
    STILLS = {14: {'tier60': allp, 'tiermoonshot': allp, 'wx_storm': ['street_from_west', 'spawn_looking_east'], 'wx_snow': ['street_from_west']},
              22: {'tier60': allp, 'tiermoonshot': ['spawn_looking_east'], 'wx_storm': ['spawn_looking_east']}}
    d = json.load(open('tools/look_handoff/inputs/pack_paths_ravenmere_day.json')); n = json.load(open('tools/look_handoff/inputs/pack_paths_ravenmere_night.json'))
    PATHS = {14: {'street_turn': d['street_turn']}, 22: {'street_walk': n['street_walk']}}
    CLIPS = {14: {'street_turn': ['old', 'tier60', 'tiermoonshot'] + ['wx_' + w for w in GROUND]}, 22: {'street_walk': ['old', 'tier60', 'wx_storm']}}
    PV = 'Ravenmere town scene (private copy of the project), engine-loaded, scene verified before capture'
PV += f'; laptop RTX 1000 Ada; commit {HEAD}'
WX_ONLY = len(sys.argv) > 2 and sys.argv[2] == 'wx'
if WX_ONLY:
    CLIPS = {tod: {path: ['tier60'] + [c for c in cfgs if c.startswith('wx_')] for path, cfgs in v.items() if any(c.startswith('wx_') for c in cfgs)} for tod, v in CLIPS.items()}
    CLIPS = {tod: v for tod, v in CLIPS.items()}
BASE = lambda c: 'tier60' if c.startswith('wx_') else 'old'     # weather is compared against the clear default

def post(route, body):
    r = urllib.request.Request(A + route, data=json.dumps(body).encode(), method='POST')
    return json.load(urllib.request.urlopen(r, timeout=20))

def setcfg(c):
    q, w = CFG[c]
    post('/api/weather', {"reset": True})
    r = post('/api/quality', q)
    if 'error' in r or not r.get('applied', True): print('QUALITY ERROR', c, str(r)[:200])
    if w:
        r = post('/api/weather', w)
        if not r.get('success'): print('WEATHER ERROR', c, str(r)[:200])
    time.sleep(6 if w else 3)

def join(a, b, la, lb, out, crop=True):
    if not (os.path.exists(a) and os.path.exists(b)): print('MISSING', a, b); return
    cmd = [sys.executable, 'tools/look_clip.py', 'join', '--out', out, '--labels', la, lb]
    if crop: cmd += ['--crop', '950:625:245:45']
    subprocess.call(cmd + [a, b], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    print('pair', out, 'OK' if os.path.exists(out) else 'FAILED')

def topmost():
    import ctypes
    sys.path.insert(0, 'tools'); import look_clip
    u = ctypes.windll.user32
    hwnd = u.FindWindowW(None, look_clip.find_window(WINDOW)[0])
    u.ShowWindow(hwnd, 9); u.SetWindowPos(hwnd, -1, 0, 0, 0, 0, 0x0001 | 0x0002 | 0x0040)
    print('topmost hwnd', hwnd)
topmost()
CLIPS_ONLY = len(sys.argv) > 2 and sys.argv[2] in ('clips', 'wx')
lab = lambda c: LABEL.get(c, c.replace('wx_', 'tier 60, '))
for tod in STILLS:
    t = 'day' if tod == 14 else 'night'
    plan = STILLS[tod]
    need = {}
    for c, ps in plan.items():
        need.setdefault(c, set()).update(ps)
        need.setdefault(BASE(c), set()).update(ps)
    for c in ([] if CLIPS_ONLY else ['old'] + [k for k in need if k != 'old']):
        setcfg(c)
        pf = f'{RAW}/poses_{t}_{c}.json'
        json.dump({k: POSES[k] for k in sorted(need[c])}, open(pf, 'w'), indent=1)
        subprocess.call([sys.executable, 'tools/look_capture.py', '--base', A, '--poses', pf, '--tag', f'{c}_{t}', '--out', RAW,
                         '--provenance', f'{PV}; config {c}: {json.dumps(CFG[c])[:300]}', '--time-of-day', str(tod), '--hold-s', '4'],
                        stdout=subprocess.DEVNULL)
    for c, ps in ({} if CLIPS_ONLY else plan).items():
        b = BASE(c)
        for p in ps:
            kind = 'weather' if c.startswith('wx_') else 'still'
            join(f'{RAW}/{b}_{t}_{p}.png', f'{RAW}/{c}_{t}_{p}.png', lab(b), lab(c), f'{OUT}/{kind}_{c.replace("wx_", "").replace("tier", "tier-")}_{t}_{p}.png')
    pfile = f'{RAW}/paths_{t}.json'; json.dump(PATHS[tod], open(pfile, 'w'), indent=1)
    for path, cfgs in CLIPS[tod].items():
        for c in cfgs:
            setcfg(c); topmost()
            base = [sys.executable, 'tools/look_clip.py', 'record', '--base', A, '--window', WINDOW, '--paths', pfile, '--only', path,
                    '--tag', f'{c}_{t}', '--out', RAW, '--time-of-day', str(tod)]
            subprocess.call(base + ['--max-s', '2', '--provenance', 'settle run, discarded'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            time.sleep(5)
            r = subprocess.run(base + ['--provenance', f'{PV}; config {c}'], capture_output=True, text=True)
            if 'NOT KEPT' in r.stdout:
                topmost(); time.sleep(3)
                r = subprocess.run(base + ['--provenance', f'{PV}; config {c}; second try'], capture_output=True, text=True)
            if 'NOT KEPT' in r.stdout:
                bad = f'{RAW}/{c}_{t}_{path}.mp4'
                if os.path.exists(bad): os.remove(bad)
            print('clip', c, t, path, (r.stdout.strip().splitlines() or ['?'])[-1][:160])
        clip = lambda c: f'{RAW}/{c}_{t}_{path}.mp4'
        for c in cfgs[1:]:
            b = BASE(c)
            kind = 'weather' if c.startswith('wx_') else 'video'
            join(clip(b), clip(c), lab(b), lab(c), f'{OUT}/{kind}_{c.replace("wx_", "").replace("tier", "tier-")}_{t}_{path}.mp4', crop=False)
post('/api/weather', {"reset": True}); post('/api/quality', {"tier": "60", "clear_overrides": True})
