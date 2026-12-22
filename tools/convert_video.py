#!/usr/bin/env python3
"""Convert any video ffmpeg reads into the engine's movie format (play_video, core/VideoPlayback.h).

The engine plays MPEG-1 video + MP2 audio in an MPEG program stream (.mpg), decoded by the vendored pl_mpeg.
This tool writes <project>/resources/videos/<name>.mpg.

    python tools/convert_video.py intro.mp4 --project C:/path/MyGame --name intro [--max-width 1280] [--fps 30]
        [--quality 3] [--no-audio] [--overwrite]

Prints one JSON object (success, file, play_video action, ffprobe facts) - the MCP tool convert_video wraps it.
ffmpeg is found on PATH, in PHYXEL_FFMPEG, or in the winget Gyan.FFmpeg package folder.
"""
import argparse
import glob
import json
import os
import re
import shutil
import subprocess
import sys

# MPEG-1 allows only these frame rates.
MPEG1_RATES = [23.976, 24.0, 25.0, 29.97, 30.0, 50.0, 59.94, 60.0]
NAME_RE = re.compile(r"^[A-Za-z0-9_\-]+$")


def find_ffmpeg():
    env = os.environ.get("PHYXEL_FFMPEG")
    if env and os.path.isfile(env):
        return env
    hit = shutil.which("ffmpeg")
    if hit:
        return hit
    local = os.environ.get("LOCALAPPDATA", "")
    for c in sorted(glob.glob(os.path.join(local, "Microsoft", "WinGet", "Packages", "Gyan.FFmpeg*", "*", "bin",
                                           "ffmpeg.exe")), reverse=True):
        return c
    return None


def probe(ffmpeg, path):
    ffprobe = os.path.join(os.path.dirname(ffmpeg), "ffprobe" + (".exe" if ffmpeg.lower().endswith(".exe") else ""))
    if not os.path.isfile(ffprobe):
        ffprobe = shutil.which("ffprobe")
    if not ffprobe:
        return {}
    r = subprocess.run([ffprobe, "-v", "error", "-show_entries",
                        "format=duration:stream=codec_type,codec_name,width,height,r_frame_rate,sample_rate,channels",
                        "-of", "json", path], capture_output=True, text=True)
    if r.returncode != 0:
        return {}
    try:
        return json.loads(r.stdout)
    except ValueError:
        return {}


def rate_of(text):
    try:
        if "/" in text:
            a, b = text.split("/")
            return float(a) / float(b) if float(b) else 0.0
        return float(text)
    except ValueError:
        return 0.0


def nearest_mpeg1_rate(fps):
    return min(MPEG1_RATES, key=lambda r: abs(r - fps)) if fps > 0 else 30.0


def convert(src, project, name, max_width=1280, fps=None, quality=3, audio=True, overwrite=False):
    if not os.path.isfile(src):
        return {"success": False, "error": f"no such file: {src}"}
    if not NAME_RE.match(name or ""):
        return {"success": False, "error": "name must be letters, digits, '_' or '-'"}
    if not os.path.isdir(project):
        return {"success": False, "error": f"no such project folder: {project}"}
    if not (1 <= quality <= 31):
        return {"success": False, "error": "quality is 1 (best, largest) .. 31 (worst)"}
    if not (64 <= max_width <= 4096):
        return {"success": False, "error": "max_width must be 64..4096"}
    ffmpeg = find_ffmpeg()
    if not ffmpeg:
        return {"success": False, "error": "ffmpeg not found (install it, put it on PATH, or set PHYXEL_FFMPEG)"}
    out_dir = os.path.join(project, "resources", "videos")
    out = os.path.join(out_dir, name + ".mpg")
    if os.path.exists(out) and not overwrite:
        return {"success": False, "error": f"{out} exists (pass overwrite)"}
    info = probe(ffmpeg, src)
    streams = info.get("streams", [])
    v = next((s for s in streams if s.get("codec_type") == "video"), None)
    if v is None and info:
        return {"success": False, "error": "the source has no video stream"}
    has_audio = any(s.get("codec_type") == "audio" for s in streams)
    src_fps = rate_of(v.get("r_frame_rate", "0")) if v else 0.0
    out_fps = nearest_mpeg1_rate(fps if fps else src_fps)
    os.makedirs(out_dir, exist_ok=True)
    # Even dimensions (MPEG macroblocks), never upscaled, width capped.
    vf = f"scale='min({max_width},iw)':-2:flags=lanczos,format=yuv420p"
    cmd = [ffmpeg, "-y", "-v", "error", "-i", src, "-vf", vf, "-r", str(out_fps),
           "-c:v", "mpeg1video", "-q:v", str(quality), "-bf", "0"]
    if audio and has_audio:
        cmd += ["-c:a", "mp2", "-b:a", "192k", "-ar", "44100", "-ac", "2"]
    else:
        cmd += ["-an"]
    cmd += ["-f", "mpeg", out]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0 or not os.path.isfile(out):
        return {"success": False, "error": "ffmpeg failed: " + (r.stderr.strip()[-600:] or f"exit {r.returncode}")}
    o = probe(ffmpeg, out)
    ov = next((s for s in o.get("streams", []) if s.get("codec_type") == "video"), {})
    oa = next((s for s in o.get("streams", []) if s.get("codec_type") == "audio"), None)
    return {
        "success": True,
        "file": out,
        "bytes": os.path.getsize(out),
        "width": ov.get("width"),
        "height": ov.get("height"),
        "fps": out_fps,
        "duration_s": round(float(o.get("format", {}).get("duration", 0) or 0), 3),
        "audio": bool(oa),
        "note": None if (audio and has_audio) or not audio else "the source has no audio track",
        "play_video": {"type": "play_video", "file": name + ".mpg"},
    }


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("source")
    ap.add_argument("--project", required=True)
    ap.add_argument("--name", required=True)
    ap.add_argument("--max-width", type=int, default=1280)
    ap.add_argument("--fps", type=float, default=None)
    ap.add_argument("--quality", type=int, default=3)
    ap.add_argument("--no-audio", action="store_true")
    ap.add_argument("--overwrite", action="store_true")
    a = ap.parse_args(argv)
    res = convert(a.source, a.project, a.name, a.max_width, a.fps, a.quality, not a.no_audio, a.overwrite)
    print(json.dumps(res, indent=2))
    return 0 if res.get("success") else 1


if __name__ == "__main__":
    sys.exit(main())
