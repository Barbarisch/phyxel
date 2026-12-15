"""WaterCore.md §60: the shore's water walls, before and after - Coast (WaterBench_Coast, port 8109), the shore band off, the close
waterline pose of the slab clip. AFTER is recorded live on the running build; BEFORE is the right half of w58_slab_side_by_side.mp4
(the same pose, the build before §60: wet / dry from the whole cube). Joined side by side as w60_walls_side_by_side.mp4.
    python tools/water_walls_clip.py [--seconds 8]
"""
import argparse, pathlib, shutil, subprocess, sys, time
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from water_bench import Api, camera_set
from water_seam_seen import VIEW
from water_sweep_clip import write_srt, record, caption

EV = pathlib.Path(__file__).resolve().parent.parent / "docs" / "evidence" / "water_core_m4"
POSE = {"x": 144.0, "y": 17.8, "z": 691.0, "yaw": 60.0, "pitch": -18.0}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seconds", type=float, default=8.0)
    a = ap.parse_args()
    ff = shutil.which("ffmpeg")
    api = Api("http://127.0.0.1:8109"); api.wait_status(900)
    api.post("/api/debug/water_av_shore_follow", {"on": False})
    camera_set(api, POSE); time.sleep(3.0)
    raw = EV / "w60_walls_after_raw.mp4"
    record(ff, "WaterBench_Coast", a.seconds, raw).wait()
    srt = EV / "w60_walls_after.srt"
    write_srt(srt, [(0.0, "AFTER: the water reads the 1/8 m terrain (WaterCore 60)\nno column with sand under the sea left dry - no water walls")], a.seconds)
    x, y, w, h = VIEW
    caption(ff, raw, srt, EV / "w60_walls_after.mp4", f"{w - w % 2}:{h - h % 2}:{x}:{y}")
    raw.unlink(missing_ok=True)
    before = EV / "w60_walls_before.mp4"
    bsrt = EV / "w60_walls_before.srt"
    write_srt(bsrt, [(0.0, "BEFORE: wet / dry from the whole 1 m cube\nthe water's side faces drawn down to the lower 1/8 m sand - water walls")], a.seconds)
    srt_path = bsrt.as_posix().replace(":", "\\:")
    subprocess.run([ff, "-loglevel", "error", "-y", "-i", str(EV / "w58_slab_side_by_side.mp4"), "-t", str(a.seconds), "-filter:v",
                    f"crop=iw/2:ih:iw/2:0,drawbox=x=0:y=ih-110:w=iw:h=110:color=black:t=fill,subtitles='{srt_path}'",
                    "-c:v", "libx264", "-crf", "20", "-pix_fmt", "yuv420p", str(before)], check=True)
    subprocess.run([ff, "-loglevel", "error", "-y", "-i", str(before), "-i", str(EV / "w60_walls_after.mp4"), "-filter_complex",
                    "[0:v]scale=954:-2[a];[1:v]scale=954:-2[b];[a][b]hstack=inputs=2", "-c:v", "libx264", "-crf", "20", "-pix_fmt", "yuv420p",
                    str(EV / "w60_walls_side_by_side.mp4")], check=True)
    print("wrote", EV / "w60_walls_side_by_side.mp4")


if __name__ == "__main__":
    main()
