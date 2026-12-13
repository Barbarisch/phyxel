"""Overlay frame-exact water disturbance telemetry on its debug-9 video.

The input JSON is produced by the editor's ``water_disturbance_scan`` route.  It
contains every connected component of the three signals rendered by diagnostic 9:
physical surface slope, ripple-layer slope, and visible solver flow.  This tool
projects each world-space component back onto the matching video frame and writes
an index beside it; the panel gives the coordinate, magnitude, extent, and nearest
drop distance for that index.
"""

from __future__ import annotations

import argparse
import bisect
import json
import math
import pathlib
import subprocess

import numpy as np
from PIL import Image, ImageDraw, ImageFont


COLOURS = {
    "physical": (255, 70, 70, 255),
    "ripple": (70, 255, 100, 255),
    "flow": (80, 150, 255, 255),
}
PREFIX = {"physical": "P", "ripple": "R", "flow": "F"}


def probe_video(path: pathlib.Path) -> tuple[int, int, float]:
    raw = subprocess.check_output([
        "ffprobe", "-v", "error", "-select_streams", "v:0",
        "-show_entries", "stream=width,height,avg_frame_rate", "-of", "json", str(path),
    ])
    stream = json.loads(raw)["streams"][0]
    n, d = (int(v) for v in stream["avg_frame_rate"].split("/"))
    return int(stream["width"]), int(stream["height"]), n / d


def camera_basis(pose: dict) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    yaw, pitch = math.radians(pose["yaw"]), math.radians(pose["pitch"])
    forward = np.array([math.cos(yaw) * math.cos(pitch), math.sin(pitch),
                        math.sin(yaw) * math.cos(pitch)], dtype=float)
    right = np.cross(forward, [0.0, 1.0, 0.0]); right /= np.linalg.norm(right)
    up = np.cross(right, forward)
    return forward, right, up


def project(pose: dict, point: list[float] | tuple[float, float, float], width: int, height: int,
            fov_y: float) -> tuple[float, float] | None:
    forward, right, up = camera_basis(pose)
    eye = np.array([pose["x"], pose["y"], pose["z"]], dtype=float)
    delta = np.asarray(point, dtype=float) - eye
    depth = float(delta @ forward)
    if depth <= 0.05:
        return None
    tangent = math.tan(math.radians(fov_y) * 0.5)
    nx = float(delta @ right) / (depth * tangent * width / height)
    ny = float(delta @ up) / (depth * tangent)
    x, y = (nx + 1.0) * 0.5 * width, (1.0 - ny) * 0.5 * height
    return (x, y) if -100 <= x < width + 100 and -100 <= y < height + 100 else None


def font(size: int) -> ImageFont.FreeTypeFont | ImageFont.ImageFont:
    for name in (r"C:\Windows\Fonts\consola.ttf", r"C:\Windows\Fonts\arial.ttf"):
        if pathlib.Path(name).exists():
            return ImageFont.truetype(name, size)
    return ImageFont.load_default()


def draw_frame(rgb: bytes, width: int, height: int, video_t: float, payload: dict,
               scan_times: list[float]) -> bytes:
    image = Image.frombytes("RGB", (width, height), rgb).convert("RGBA")
    overlay = Image.new("RGBA", image.size, (0, 0, 0, 0))
    draw = ImageDraw.Draw(overlay)
    small, label, title = font(13), font(16), font(18)

    rows = payload["scan"]["frames"]
    at = bisect.bisect_left(scan_times, video_t)
    choices = [i for i in (at - 1, at) if 0 <= i < len(rows)]
    row_index = min(choices, key=lambda i: abs(scan_times[i] - video_t)) if choices else None
    row = rows[row_index] if row_index is not None else None
    # Do not carry a measurement through a long frame gap or before/after the scan window.
    if row is not None and abs(scan_times[row_index] - video_t) > 0.35:
        row = None

    water_y = payload.get("water_level")
    if water_y is None:
        water_y = payload["drop_points"][0][1]
    for n, source in enumerate(payload.get("drop_points", []), 1):
        q = project(payload["pose"], [source[0], water_y, source[2]], width, height,
                    payload.get("fov_y_deg", 45.0))
        if q:
            x, y = q
            draw.ellipse((x - 10, y - 10, x + 10, y + 10), outline=(255, 235, 40, 255), width=3)
            draw.text((x + 12, y - 10), f"DROP {n}", font=small, fill=(255, 235, 40, 255),
                      stroke_width=2, stroke_fill=(0, 0, 0, 255))

    components = [] if row is None else sorted(
        row["components"], key=lambda c: (c["channel"], min(
            (d["horizontal_m"] for d in c.get("source_distances", [])), default=0.0),
            -c["peak_raw"]),
    )
    counts = {k: 0 for k in COLOURS}
    panel_rows = []
    for component in components:
        channel = component["channel"]
        counts[channel] += 1
        marker = f"{PREFIX[channel]}{counts[channel]}"
        colour = COLOURS[channel]
        centre = component["centroid"]
        q = project(payload["pose"], centre, width, height, payload.get("fov_y_deg", 45.0))
        bounds = component["bounds_xz"]
        corners = [[bounds[0][0], centre[1], bounds[0][1]], [bounds[1][0], centre[1], bounds[0][1]],
                   [bounds[1][0], centre[1], bounds[1][1]], [bounds[0][0], centre[1], bounds[1][1]]]
        polygon = [p for p in (project(payload["pose"], v, width, height,
                                       payload.get("fov_y_deg", 45.0)) for v in corners) if p]
        if len(polygon) == 4:
            draw.line(polygon + [polygon[0]], fill=colour, width=2)
        if q:
            x, y = q
            draw.ellipse((x - 7, y - 7, x + 7, y + 7), outline=colour, width=3)
            draw.line((x - 10, y, x + 10, y), fill=colour, width=2)
            draw.line((x, y - 10, x, y + 10), fill=colour, width=2)
            draw.text((x + 9, y - 18), marker, font=label, fill=colour,
                      stroke_width=2, stroke_fill=(0, 0, 0, 255))
        distance = min((d["horizontal_m"] for d in component.get("source_distances", [])), default=float("nan"))
        span_x = bounds[1][0] - bounds[0][0]
        span_z = bounds[1][1] - bounds[0][1]
        panel_rows.append((colour,
            f"{marker:<3} ({centre[0]:9.2f},{centre[1]:6.2f},{centre[2]:9.2f}) "
            f"d={distance:5.2f}m raw={component['peak_raw']:.5f} "
            f"size={span_x:.2f}x{span_z:.2f}m"))

    sample_video_t = None if row is None else float(row["t"]) + float(payload["scan_video_t"])
    heading = (f"VIDEO {video_t:6.2f}s | SAMPLE {'--' if sample_video_t is None else f'{sample_video_t:6.2f}s'} | "
               f"P {counts['physical']}  R {counts['ripple']}  F {counts['flow']}")
    draw.rounded_rectangle((8, 8, min(width - 8, 610), 42), radius=6, fill=(0, 0, 0, 205))
    draw.text((18, 15), heading, font=title, fill=(255, 255, 255, 255))
    if panel_rows:
        line_h = 17
        panel_w = min(width - 16, 650)
        x0, y0 = width - panel_w - 8, 50
        y1 = min(height - 8, y0 + 12 + line_h * len(panel_rows))
        draw.rounded_rectangle((x0, y0, width - 8, y1), radius=6, fill=(0, 0, 0, 195))
        for i, (colour, text) in enumerate(panel_rows):
            y = y0 + 6 + i * line_h
            if y + line_h > y1: break
            draw.text((x0 + 8, y), text, font=small, fill=colour)
    draw.rounded_rectangle((8, height - 34, 470, height - 8), radius=6, fill=(0, 0, 0, 205))
    draw.text((16, height - 30), "RED/P = PHYSICAL   GREEN/R = RIPPLE   BLUE/F = FLOW",
              font=small, fill=(255, 255, 255, 255))
    return Image.alpha_composite(image, overlay).convert("RGB").tobytes()


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("video", type=pathlib.Path)
    parser.add_argument("telemetry", type=pathlib.Path)
    parser.add_argument("output", type=pathlib.Path)
    args = parser.parse_args()
    payload = json.loads(args.telemetry.read_text(encoding="utf-8"))
    width, height, fps = probe_video(args.video)
    scan_times = [float(f["t"]) + float(payload["scan_video_t"]) for f in payload["scan"]["frames"]]
    decoder = subprocess.Popen([
        "ffmpeg", "-v", "error", "-i", str(args.video), "-f", "rawvideo", "-pix_fmt", "rgb24", "-",
    ], stdout=subprocess.PIPE)
    encoder = subprocess.Popen([
        "ffmpeg", "-y", "-v", "error", "-f", "rawvideo", "-pix_fmt", "rgb24",
        "-s", f"{width}x{height}", "-r", f"{fps:.12g}", "-i", "-",
        "-c:v", "libx264", "-preset", "medium", "-crf", "18", "-pix_fmt", "yuv420p", str(args.output),
    ], stdin=subprocess.PIPE)
    frame_bytes = width * height * 3
    frame = 0
    while True:
        raw = decoder.stdout.read(frame_bytes)
        if len(raw) != frame_bytes:
            break
        encoder.stdin.write(draw_frame(raw, width, height, frame / fps, payload, scan_times))
        frame += 1
    decoder.wait()
    encoder.stdin.close(); encoder.wait()
    if decoder.returncode or encoder.returncode:
        raise SystemExit(f"ffmpeg failed: decode={decoder.returncode}, encode={encoder.returncode}")
    print(f"wrote {args.output} ({frame} frames at {fps:.3f} fps)")


if __name__ == "__main__":
    main()
