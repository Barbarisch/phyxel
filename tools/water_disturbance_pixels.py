"""Measure debug-9 water disturbances directly from a recorded video.

Unlike ``water_disturbance_scan``, this never runs inside the engine.  It reads the
same red/green/blue pixels the user sees, groups spatially connected high-contrast
signals, intersects their pixels with the known water plane, and emits exact video
frame/time plus world coordinates.  The simulation therefore runs once, normally;
the markers are applied to that same capture afterward.
"""

from __future__ import annotations

import argparse
import json
import math
import pathlib
import subprocess

import numpy as np
from PIL import Image, ImageDraw, ImageFont
from scipy import ndimage as ndi

from water_disturbance_overlay import camera_basis, font, probe_video


CHANNELS = ("physical", "ripple", "flow")
PREFIX = {"physical": "P", "ripple": "R", "flow": "F"}
COLOURS = {
    "physical": (255, 75, 75, 255),
    "ripple": (75, 255, 105, 255),
    "flow": (80, 155, 255, 255),
}


def decoded_frames(video: pathlib.Path, width: int, height: int):
    process = subprocess.Popen([
        "ffmpeg", "-v", "error", "-i", str(video), "-fps_mode", "passthrough",
        "-f", "rawvideo", "-pix_fmt", "rgb24", "-",
    ], stdout=subprocess.PIPE)
    frame_bytes = width * height * 3
    completed = False
    try:
        while True:
            raw = process.stdout.read(frame_bytes)
            if len(raw) != frame_bytes:
                completed = True
                break
            yield raw, np.frombuffer(raw, dtype=np.uint8).reshape(height, width, 3)
    finally:
        process.stdout.close()
        if completed:
            process.wait()
        else:
            process.terminate()
            process.wait()
    if completed and process.returncode:
        raise RuntimeError(f"ffmpeg decoder failed ({process.returncode})")


def frame_timestamps(video: pathlib.Path) -> list[float]:
    raw = subprocess.check_output([
        "ffprobe", "-v", "error", "-select_streams", "v:0", "-show_frames",
        "-show_entries", "frame=best_effort_timestamp_time", "-of", "json", str(video),
    ])
    frames = json.loads(raw)["frames"]
    return [float(frame["best_effort_timestamp_time"]) for frame in frames]


def water_projection(meta: dict, width: int, height: int, radius_m: float):
    pose = meta["pose"]
    forward, right, up = camera_basis(pose)
    yy, xx = np.mgrid[:height, :width]
    tangent = math.tan(math.radians(meta.get("fov_y_deg", 45.0)) * 0.5)
    nx = (2.0 * (xx + 0.5) / width - 1.0) * (width / height) * tangent
    ny = (1.0 - 2.0 * (yy + 0.5) / height) * tangent
    rays = forward + nx[..., None] * right + ny[..., None] * up
    eye = np.array([pose["x"], pose["y"], pose["z"]], dtype=np.float64)
    distance = (float(meta["water_level"]) - eye[1]) / rays[..., 1]
    world = eye + rays * distance[..., None]
    centre = np.asarray(meta["scan"]["centre"], dtype=np.float64)
    mask = ((distance > 0.0) & (np.abs(world[..., 0] - centre[0]) <= radius_m) &
            (np.abs(world[..., 2] - centre[1]) <= radius_m))
    # Editor HUD pixels are not water even though their camera ray meets the plane.
    mask[height - int(round(height * 0.25)):, :int(round(width * 0.26))] = False
    return mask, world[..., 0].astype(np.float32), world[..., 2].astype(np.float32)


def separated_signal(rgb: np.ndarray) -> np.ndarray:
    value = rgb.astype(np.float32)
    return value - value.min(axis=2, keepdims=True)


def high_pass(signal: np.ndarray) -> np.ndarray:
    return signal - ndi.uniform_filter(signal, size=(11, 11, 1), mode="nearest")


def baseline(video: pathlib.Path, width: int, height: int, timestamps: list[float], drop_t: float):
    count = 0
    mean = np.zeros((height, width, 3), dtype=np.float32)
    m2 = np.zeros_like(mean)
    begin = 0.75
    end = max(begin, drop_t - 0.25)
    for frame, (_, rgb) in enumerate(decoded_frames(video, width, height)):
        t = timestamps[frame]
        if t > end:
            break
        if t < begin or frame % 2:
            continue
        value = high_pass(separated_signal(rgb))
        count += 1
        delta = value - mean
        mean += delta / count
        m2 += delta * (value - mean)
    if count < 2:
        raise RuntimeError("not enough pre-drop frames for a baseline")
    return mean, np.sqrt(np.maximum(m2 / (count - 1), 0.0)), count


def components_for_frame(rgb: np.ndarray, water_mask: np.ndarray, world_x: np.ndarray,
                         world_z: np.ndarray, base_mean: np.ndarray, base_std: np.ndarray,
                         sources: list[list[float]]):
    hp = high_pass(separated_signal(rgb))
    # Floors are measured 8-bit local contrast, not inferred solver units.  The temporal
    # condition removes the moving sea's pre-drop texture at each pixel; the absolute
    # condition keeps compression noise from becoming a component.
    floors = (24.0, 14.0, 11.0)
    margins = (4.0, 3.0, 3.0)
    min_pixels = (16, 8, 8)
    out = []
    structure = np.ones((3, 3), dtype=np.uint8)
    for channel_index, channel in enumerate(CHANNELS):
        threshold = np.maximum(base_mean[..., channel_index] + 2.5 * base_std[..., channel_index],
                               base_mean[..., channel_index] + margins[channel_index])
        active = (water_mask & (hp[..., channel_index] >= floors[channel_index]) &
                  (hp[..., channel_index] >= threshold))
        labels, count = ndi.label(active, structure)
        if not count:
            continue
        objects = ndi.find_objects(labels)
        sizes = np.bincount(labels.ravel())
        for label_id, box in enumerate(objects, 1):
            if box is None or sizes[label_id] < min_pixels[channel_index]:
                continue
            local = labels[box] == label_id
            ys, xs = np.nonzero(local)
            ys = ys + box[0].start; xs = xs + box[1].start
            strength = hp[ys, xs, channel_index]
            weight = np.maximum(strength, 1.0)
            pixel_x = float(np.average(xs, weights=weight))
            pixel_y = float(np.average(ys, weights=weight))
            wx, wz = world_x[ys, xs], world_z[ys, xs]
            centre_x = float(np.average(wx, weights=weight))
            centre_z = float(np.average(wz, weights=weight))
            peak_at = int(np.argmax(strength))
            distances = [float(math.hypot(centre_x - s[0], centre_z - s[2])) for s in sources]
            out.append({
                "channel": channel,
                "centroid": [centre_x, 0.0, centre_z],
                "peak_world": [float(wx[peak_at]), 0.0, float(wz[peak_at])],
                "bounds_xz": [[float(wx.min()), float(wz.min())], [float(wx.max()), float(wz.max())]],
                "pixel_centroid": [pixel_x, pixel_y],
                "pixel_bounds": [int(xs.min()), int(ys.min()), int(xs.max()), int(ys.max())],
                "pixels": int(sizes[label_id]),
                "peak_pixel_contrast": float(strength[peak_at]),
                "mean_pixel_contrast": float(strength.mean()),
                "source_distances_m": distances,
            })
    return out


def draw_measurement(raw: bytes, width: int, height: int, frame: int, t: float,
                     components: list[dict], meta: dict) -> bytes:
    image = Image.frombytes("RGB", (width, height), raw).convert("RGBA")
    overlay = Image.new("RGBA", image.size, (0, 0, 0, 0))
    draw = ImageDraw.Draw(overlay)
    tiny, normal, heading_font = font(12), font(14), font(17)
    counts = {c: 0 for c in CHANNELS}
    ordered = sorted(components, key=lambda c: (c["channel"], min(c["source_distances_m"]),
                                                 -c["peak_pixel_contrast"]))
    for component in ordered:
        channel = component["channel"]
        counts[channel] += 1
        marker = f"{PREFIX[channel]}{counts[channel]}"
        component["marker"] = marker
        colour = COLOURS[channel]
        x0, y0, x1, y1 = component["pixel_bounds"]
        draw.rectangle((x0 - 2, y0 - 2, x1 + 2, y1 + 2), outline=colour, width=2)
        x, y = component["pixel_centroid"]
        draw.ellipse((x - 4, y - 4, x + 4, y + 4), outline=colour, width=2)
    head = (f"PIXEL-MEASURED FRAME {frame}  T {t:6.3f}s  |  "
            f"P {counts['physical']}  R {counts['ripple']}  F {counts['flow']}")
    draw.rounded_rectangle((8, 8, 590, 40), radius=6, fill=(0, 0, 0, 210))
    draw.text((16, 14), head, font=heading_font, fill=(255, 255, 255, 255))
    remote = sorted(ordered, key=lambda c: min(c["source_distances_m"]), reverse=True)[:12]
    if remote:
        for component in remote:
            x, y = component["pixel_centroid"]
            draw.text((x + 5, y - 11), component["marker"], font=tiny,
                      fill=COLOURS[component["channel"]], stroke_width=2,
                      stroke_fill=(0, 0, 0, 255))
        x0, y0 = width - 550, 48
        draw.rounded_rectangle((x0, y0, width - 8, y0 + 18 + 17 * len(remote)), radius=6,
                               fill=(0, 0, 0, 195))
        for i, component in enumerate(remote):
            c = component["centroid"]
            text = (f"{component['marker']:<4} ({c[0]:9.2f},{meta['water_level']:6.2f},{c[2]:9.2f}) "
                    f"d={min(component['source_distances_m']):5.2f}m "
                    f"px={component['peak_pixel_contrast']:4.1f} n={component['pixels']}")
            draw.text((x0 + 8, y0 + 7 + i * 17), text, font=tiny, fill=COLOURS[component["channel"]])
    draw.rounded_rectangle((8, height - 34, 520, height - 8), radius=6, fill=(0, 0, 0, 210))
    draw.text((16, height - 30), "BOXES/MARKERS COME FROM THESE VIDEO PIXELS — NO ENGINE SCANNER",
              font=tiny, fill=(255, 255, 255, 255))
    return Image.alpha_composite(image, overlay).convert("RGB").tobytes()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("video", type=pathlib.Path)
    parser.add_argument("metadata", type=pathlib.Path)
    parser.add_argument("output_video", type=pathlib.Path)
    parser.add_argument("output_json", type=pathlib.Path)
    parser.add_argument("--radius-m", type=float, default=16.0)
    args = parser.parse_args()
    meta = json.loads(args.metadata.read_text(encoding="utf-8"))
    width, height, fps = probe_video(args.video)
    timestamps = frame_timestamps(args.video)
    water_mask, world_x, world_z = water_projection(meta, width, height, args.radius_m)
    base_mean, base_std, baseline_frames = baseline(
        args.video, width, height, timestamps, float(meta["drop_t"]))
    encoder = subprocess.Popen([
        "ffmpeg", "-y", "-v", "error", "-f", "rawvideo", "-pix_fmt", "rgb24",
        "-s", f"{width}x{height}", "-r", f"{fps:.12g}", "-i", "-",
        "-c:v", "libx264", "-preset", "medium", "-crf", "18", "-pix_fmt", "yuv420p", str(args.output_video),
    ], stdin=subprocess.PIPE)
    frames = []
    for frame, (raw, rgb) in enumerate(decoded_frames(args.video, width, height)):
        t = timestamps[frame]
        components = [] if t < float(meta["drop_t"]) else components_for_frame(
            rgb, water_mask, world_x, world_z, base_mean, base_std, meta["drop_points"])
        for component in components:
            component["centroid"][1] = float(meta["water_level"])
            component["peak_world"][1] = float(meta["water_level"])
        frames.append({"frame": frame, "t": t, "components": components})
        encoder.stdin.write(draw_measurement(raw, width, height, frame, t, components, meta))
    encoder.stdin.close(); encoder.wait()
    if encoder.returncode:
        raise RuntimeError(f"ffmpeg encoder failed ({encoder.returncode})")
    payload = {
        "source_video": str(args.video), "metadata": str(args.metadata), "fps": fps,
        "width": width, "height": height, "radius_m": args.radius_m,
        "baseline_frames": baseline_frames, "source_frame_timestamps": timestamps,
        "channels": list(CHANNELS), "frames": frames,
    }
    args.output_json.write_text(json.dumps(payload, indent=1), encoding="utf-8")
    instances = sum(len(f["components"]) for f in frames)
    print(f"wrote {args.output_video} and {args.output_json}: {len(frames)} frames, {instances} component instances")


if __name__ == "__main__":
    main()
