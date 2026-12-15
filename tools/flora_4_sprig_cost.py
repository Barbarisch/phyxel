#!/usr/bin/env python3
"""Phase 4 dense-forest leaf-sprig render cost -- DIAGNOSIS (docs/TreeSystemPlan.md Progress; owner 2026-12-07: the
forest render cost is a flora task). ONE launch of the stress world (flora_4_stress.py setup: FloraStressLab, Perlin s7
forest, fresh forge-v2 DB, Release, port 8471, the 4 GB memory watchdog), the S1 pose (camera at CX, 80, CZ + 40,
yaw -90, pitch -20), NO re-stamp running. Each variant changes ONE runtime leaf-card knob (/api/debug/foliage), waits
2 s, records 4 s, and is restored before the next. The control is the baseline, recorded first AND last (drift check).

PREDICTION (written before the run): the "VoxFound Sprigs" GPU pass (~190 ms at this pose in the stress runs) is
FILL / OVERDRAW bound -- 4.5 sprigs/m^2 x 5 cards x (0.84 m)^2 ~ 16 alpha-tested card layers per m^2 of crown shell:
  cardSize 0.42 -> 0.21 (1/4 the pixels, same instances): sprig ms falls > 2x
  cardsPerVoxel 5 -> 1 (1/5 instances AND pixels): falls ~ 5x
  radius 512 -> 64 m (distant sprigs dropped): falls by the far share
  enabled false: the pass ~ 0 (the floor of the rest of the frame)
RUN 2 (the lever, 2026-12-07): prepass true -- a depth-only pre-pass, then the lit pass over it (>=, no depth write).
  PREDICTION: run 1 showed ~140 of the ~190 ms scale with card pixel area; if most of that is the LIGHTING of hidden
  card layers, the pre-pass cuts the sprig pass by > 2x. The image is UNCHANGED: wind frozen, two captures with the
  pre-pass off give the noise floor (control), off vs on must differ by no more than that floor.
Provenance: the forest is the engine's forge-v2 generator; the knobs are the renderer's own runtime parameters.
"""
import json
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import flora_4_stress as S  # noqa: E402

call = S.call
LOG = []


def say(s):
    print(s, flush=True)
    LOG.append(s)


def sprig_ms(st):
    for k, v in st.get("slow_gpu_passes_ms", []):
        if "Sprig" in k:
            return v
    return None


def measure(label):
    time.sleep(2.0)
    _, st = S.record(lambda: time.sleep(4.0), max_frames=2000)
    say(f"{label}: p50 {st['p50_ms']} ms, p99 {st['p99_ms']} ms, sprig pass {sprig_ms(st)} ms; gpu {st['slow_gpu_passes_ms']}")
    return st


def shot():
    from PIL import Image
    time.sleep(1.5)
    return Image.open(call("GET", "/api/screenshot")["path"]).convert("RGB")


VIEWPORT = (242, 44, 1197, 672)   # the editor's 3D viewport in its 1600 x 900 capture (audit: the panels diluted %)


def diff(a, b):
    """(mean abs difference per channel 0-255, fraction of viewport pixels > 8, count of viewport pixels > 64)"""
    from PIL import ImageChops
    d = ImageChops.difference(a.crop(VIEWPORT), b.crop(VIEWPORT))
    px = list(d.getdata())
    return (round(sum(sum(p) for p in px) / (3 * len(px)), 3), round(sum(1 for p in px if max(p) > 8) / len(px), 5),
            sum(1 for p in px if max(p) > 64))


def main():
    tag = sys.argv[1] if len(sys.argv) > 1 else "run"
    LOG.append(__doc__.split("PREDICTION")[1].split("Provenance")[0])
    S.setup()
    proc = S.launch()
    res = {}
    try:
        time.sleep(40)
        S.wait()
        call("POST", "/api/flora/growth", {"mode": "scripted"})
        S.wait()
        default = {"enabled": True, "cardSize": 0.42, "cardsPerVoxel": 5, "radius": 512.0, "prepass": True}   # shipped
        res["baseline"] = measure("baseline")
        sweep = [("cardSize 0.21", {"cardSize": 0.21}), ("cardsPerVoxel 1", {"cardsPerVoxel": 1}),
                 ("radius 64 m", {"radius": 64.0}), ("sprigs off", {"enabled": False}), ("PREPASS off", {"prepass": False})]
        if "--quick" in sys.argv:   # the pre-pass A/B only (the knob sweep is recorded in diag1/diag2)
            sweep = [("PREPASS off", {"prepass": False})]
        for name, change in sweep:
            call("POST", "/api/debug/foliage", change)
            res[name] = measure(name)
            call("POST", "/api/debug/foliage", default)
        res["baseline again"] = measure("baseline again (drift control)")
        # the image A/B: wind frozen (sprig sway and the shared field), control pair first
        call("POST", "/api/debug/foliage", {"windStrength": 0.0})
        call("POST", "/api/debug/wind", {"speed": 0.0, "gustiness": 0.0})
        time.sleep(2.0)
        # audit 2026-12-07: symmetric controls -- off/off AND on/on (the scene's own motion), then the cross pairs; a
        # real pre-pass defect (pinholes, dropped edges) shows as cross pairs ABOVE both controls (> 64 counts)
        call("POST", "/api/debug/foliage", {"prepass": False})
        a = shot()
        b = shot()
        call("POST", "/api/debug/foliage", {"prepass": True})
        c = shot()
        c2 = shot()
        call("POST", "/api/debug/foliage", {"prepass": False})
        d = shot()
        res["image"] = {"control off/off": diff(a, b), "control on/on": diff(c, c2), "off vs PREPASS on": diff(b, c),
                        "on vs off again": diff(c2, d)}
        say(f"image A/B (mean abs, fraction > 8/255): {res['image']}")
        for nm, im in (("off1", a), ("off2", b), ("on1", c), ("on2", c2), ("off3", d)):
            im.save(os.path.join(S.A.REPO, "docs", "evidence", "flora", f"p4_sprig_prepass_{tag}_{nm}.png"))
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=30)
        except Exception:
            proc.kill()
    with open(os.path.join(S.A.REPO, "docs", "evidence", "flora", f"p4_sprig_cost_{tag}.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(LOG) + "\n" + json.dumps({k: {kk: v.get(kk) for kk in ("p50_ms", "p99_ms", "slow_gpu_passes_ms")}
                                                    for k, v in res.items()}, indent=1) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
