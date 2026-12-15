"""WaterCore.md 58.18: the beach slab clip - Coast, the shore band off, a close pose at the waterline; the record drawn with the run's
top read as bottom + water (the rule before, TEST ONLY `water_av_record_draw {level_rule: false}`) and as the water's LEVEL (shipped).
Records each for --seconds, captioned with the record's tops along x = 130.5 (z 694.5..703.5), then joins them side by side.
    python tools/water_slab_clip.py [--seconds 8]
"""
import argparse, json, pathlib, shutil, subprocess, sys, time
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import water_edge_blend_clips as ebc
from water_bench import Api, camera_set
from water_seam_seen import VIEW
from water_sweep_clip import write_srt, record, caption

EV = pathlib.Path(__file__).resolve().parent.parent / "docs" / "evidence" / "water_core_m4"
POSE = {"x": 144.0, "y": 17.8, "z": 691.0, "yaw": 60.0, "pitch": -18.0}
LINE = [[130.5, 694.5 + k] for k in range(10)]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seconds", type=float, default=8.0)
    a = ap.parse_args()
    ff = shutil.which("ffmpeg")
    api = Api("http://127.0.0.1:8109"); api.wait_status(900)
    try: api.debug("editor_panels", {"item_equipper": False, "tool_panels": False})
    except Exception as e: print("editor_panels:", e)
    api.post("/api/debug/water_av_shore_follow", {"on": False})
    camera_set(api, POSE); time.sleep(3.0)
    out = {}
    for tag, on in (("w58_slab_before", False), ("w58_slab_after", True)):
        api.debug("water_av_record_draw", {"level_rule": on})
        api.debug("water_av_record_draw", {"on": False}); time.sleep(1.0); api.debug("water_av_record_draw", {"on": True}); time.sleep(5.0)
        tops = [r.get("record") for r in ebc.probe(api, LINE)]
        above = max((t - 16.0) for t in tops if t is not None)
        out[tag] = {"level_rule": on, "tops": tops, "highest_above_sea_m": round(above, 4)}
        label = ("BEFORE: a run's top read as bottom + water (the rule before)" if not on else "AFTER: a run's top is the water's LEVEL (58.18)") + \
                f"\nthe beach's record, highest {above * 1000:.0f} mm above the 16.0 m sea"
        raw = EV / f"{tag}_raw.mp4"
        record(ff, "WaterBench_Coast", a.seconds, raw).wait()
        srt = EV / f"{tag}.srt"; write_srt(srt, [(0.0, label)], a.seconds)
        x, y, w, h = VIEW
        caption(ff, raw, srt, EV / f"{tag}.mp4", f"{w - w % 2}:{h - h % 2}:{x}:{y}")
        raw.unlink(missing_ok=True)
        print(tag, json.dumps(out[tag]))
    api.debug("water_av_record_draw", {"level_rule": True})   # the shipped rule back
    subprocess.run([ff, "-loglevel", "error", "-y", "-i", str(EV / "w58_slab_before.mp4"), "-i", str(EV / "w58_slab_after.mp4"),
                    "-filter_complex", "[0:v][1:v]hstack=inputs=2", "-c:v", "libx264", "-crf", "20", "-pix_fmt", "yuv420p",
                    str(EV / "w58_slab_side_by_side.mp4")], check=True)
    (EV / "w58_slab.json").write_text(json.dumps(out, indent=1))
    print("wrote", EV / "w58_slab_side_by_side.mp4")


if __name__ == "__main__":
    main()
