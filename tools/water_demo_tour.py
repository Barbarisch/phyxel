"""The water demo tour (WaterCore.md §0a, the owner's goal of 2026-12-01, step 5): the water in its final state, one stop per bench, each
recorded from the editor window in Release, captioned, then joined into ONE video with a still per stop.

  1 pond   WaterBench_Creek (8114)      the recorded 2 m pond: wood dropped from 2.5 m - a splash, then the wood floats and rests
  2 lake   WaterBench_RiverCarve (8113) the generated lake: three wood blocks - a patch wakes round them; later it sleeps back
  3 river  WaterBench_RiverFallOn (8115) the generated river, the reach following the viewer: wood dropped drifts downstream
  4 sea    WaterBench_Coast (8109)      the beach, the shore band on (shipped): the swash running up the sand, no water walls

Each bench is launched by the caller (the Release editor, its world restored first) - pass --stop to record one stop.
    python tools/water_demo_tour.py --stop pond
    python tools/water_demo_tour.py --join
"""
import argparse, json, pathlib, shutil, statistics, subprocess, sys, threading, time
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from water_bench import Api, camera_set
from water_seam_seen import VIEW
from water_sweep_clip import write_srt, record, require_capture_quality, capture_quality, STYLE
import water_edge_blend_clips as ebc

EV = pathlib.Path(__file__).resolve().parent.parent / "docs" / "evidence" / "water_demo"
ROOT = pathlib.Path(__file__).resolve().parent.parent
ALLOW_LOW_FPS = False
INTERNAL_CAPTURE = False


class InternalFrameRecorder:
    """Record the engine's own swapchain readback when this session has no desktop handle."""

    def __init__(self, api, ff, seconds, output):
        self.api, self.ff, self.seconds = api, ff, float(seconds)
        self.output = pathlib.Path(output)
        self.stream = self.output.with_suffix(".stream.rgba")
        self.error = None
        self.stats = {}
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _run(self):
        frame_count = 0
        width = height = None
        started = time.monotonic()
        screenshots_dir = (ROOT / "screenshots").resolve()
        try:
            with self.stream.open("wb") as joined:
                while time.monotonic() - started < self.seconds:
                    reply = self.api.get("/api/screenshot?format=rgba", timeout=30)
                    frame_path = (ROOT / reply["path"]).resolve()
                    if frame_path.parent != screenshots_dir or frame_path.suffix != ".rgba":
                        raise RuntimeError(f"unsafe internal frame path: {frame_path}")
                    w, h = int(reply["width"]), int(reply["height"])
                    if width is None:
                        width, height = w, h
                    if (w, h) != (width, height):
                        raise RuntimeError(f"capture extent changed: {(width, height)} -> {(w, h)}")
                    payload = frame_path.read_bytes()
                    expected = width * height * 4
                    if len(payload) != expected:
                        raise RuntimeError(f"short internal frame: {len(payload)} != {expected}")
                    joined.write(payload)
                    frame_path.unlink()
                    frame_count += 1
            elapsed = time.monotonic() - started
            if not frame_count or not width or not height:
                raise RuntimeError("internal capture produced no frames")
            actual_fps = frame_count / elapsed
            subprocess.run([
                self.ff, "-y", "-loglevel", "error", "-f", "rawvideo",
                "-pixel_format", "rgba", "-video_size", f"{width}x{height}",
                "-framerate", f"{actual_fps:.8f}", "-i", str(self.stream),
                "-r", "30",
                "-c:v", "libx264", "-preset", "ultrafast", "-pix_fmt", "yuv420p",
                str(self.output),
            ], check=True)
            self.stats = {"source": "internal_swapchain", "capture_wall_seconds": round(elapsed, 3),
                          "internal_frames": frame_count, "internal_fps": round(actual_fps, 3),
                          "width": width, "height": height}
        except Exception as exc:
            self.error = exc
        finally:
            self.stream.unlink(missing_ok=True)

    def poll(self):
        if self.thread.is_alive():
            return None
        if self.error:
            raise self.error
        return 0

    def wait(self):
        self.thread.join()
        if self.error:
            raise self.error
        return 0


def record_take(api, ff, cap, seconds, output):
    return InternalFrameRecorder(api, ff, seconds, output) if INTERNAL_CAPTURE else record(
        ff, cap["window"], seconds, output)


def checked_capture_quality(ff, clip, expected_seconds):
    """Keep evidence strict by default; an explicitly requested diagnostic take records its failed verdict."""
    try:
        return require_capture_quality(ff, clip, expected_seconds)
    except RuntimeError:
        if not ALLOW_LOW_FPS:
            raise
        probe = pathlib.Path(ff).with_name("ffprobe.exe")
        if not probe.exists(): probe = shutil.which("ffprobe") or "ffprobe"
        result = subprocess.run([str(probe), "-v", "error", "-count_frames", "-select_streams", "v:0",
                                 "-show_entries", "stream=nb_read_frames:format=duration", "-of", "json", str(clip)],
                                capture_output=True, text=True, check=True)
        data = json.loads(result.stdout); stream = data["streams"][0]
        verdict = capture_quality(stream.get("nb_read_frames", 0), data.get("format", {}).get("duration", 0.0), expected_seconds)
        verdict["diagnostic_override"] = True
        return verdict


def caption(ff, raw, srt, out, crop):   # water_sweep_clip's, run in THIS folder
    vf = f"crop={crop},scale=1280:-2,subtitles={srt.name}:force_style='{STYLE}'"
    subprocess.run([ff, "-y", "-loglevel", "error", "-i", raw.name, "-vf", vf, "-c:v", "libx264", "-pix_fmt", "yuv420p", "-crf", "21", out.name],
                   check=True, cwd=str(EV))
STOPS = {
    "pond": ("WaterBench_Creek", 8114, 16.0),
    "lake": ("WaterBench_RiverCarve", 8113, 23.0),
    "river": ("WaterBench_RiverCarve", 8115, 14.0),   # RiverFallOn's window is titled WaterBench_RiverCarve
    "sea": ("WaterBench_Coast", 8109, 12.0),
}


def drop(api, x, y, z, n=1, spread=0.7):
    for k in range(n):
        api.debug("spawn_gpu_particle", {"x": x + spread * (k % 3) - spread, "y": y, "z": z + spread * (k // 3), "material": "Wood",
                                         "scale": 1.0 / 3.0, "lifetime": 120.0, "spin": 0.0})


def park_cursor():   # the mouse out of the shot (it sat on the HUD in a take)
    subprocess.run(["powershell", "-NoProfile", "-Command", "Add-Type -AssemblyName System.Windows.Forms; [System.Windows.Forms.Cursor]::Position = New-Object System.Drawing.Point(5, 5)"])


def nvidia_state():
    """GPU load/process evidence for a frame-rate take; a run with another game is invalid."""
    def run(args):
        p = subprocess.run(["nvidia-smi", *args], capture_output=True, text=True)
        return {"returncode": p.returncode, "lines": [x for x in p.stdout.splitlines() if x.strip()],
                "error": p.stderr.strip()}
    return {
        "gpu": run(["--query-gpu=timestamp,utilization.gpu,memory.used,clocks.current.graphics", "--format=csv,noheader"]),
        "processes": run(["--query-compute-apps=pid,process_name,used_memory", "--format=csv,noheader"]),
    }


def summary_stats(values):
    ordered = sorted(values)
    return {"median_ms": round(statistics.median(ordered), 3),
            "p90_ms": round(ordered[min(len(ordered) - 1, int(0.90 * len(ordered)))], 3),
            "p99_ms": round(ordered[min(len(ordered) - 1, int(0.99 * len(ordered)))], 3),
            "max_ms": round(ordered[-1], 3)}


def water_call_summary(reply):
    """Summarize the asynchronous water call log, including its rotating GPU-stage samples."""
    rows = reply.get("rows", [])
    series = {name: [] for name in (
        "device_ms", "submit_to_signal_ms", "in_flight_ms", "wait_ms",
        "queue_before_device_ms", "queue_before_device_inferred_ms",
        "calibration_max_deviation_ms")}
    stages = {}
    copied_entries = [[], [], []]
    list_entries = [[], [], []]
    copied_bytes, list_bytes, efficiencies = [], [], []
    ticks_total, tick_histogram = 0, {}
    sync = {"calls_with_graphics_wait": 0, "graphics_wait_pending_at_submit": 0,
            "water_pending_at_collect": 0, "fence_ready_at_collect": 0}
    for row in rows:
        ticks = row.get("ticks")
        if isinstance(ticks, int) and ticks >= 0:
            ticks_total += ticks
            key = str(ticks)
            tick_histogram[key] = tick_histogram.get(key, 0) + 1
        for name in ("device_ms", "submit_to_signal_ms", "in_flight_ms", "wait_ms"):
            value = row.get(name)
            if isinstance(value, (int, float)): series[name].append(float(value))
        submit = row.get("submit_to_signal_ms")
        device = row.get("device_ms")
        if isinstance(submit, (int, float)) and isinstance(device, (int, float)):
            inferred = max(0.0, float(submit) - float(device))
            series["queue_before_device_inferred_ms"].append(inferred)
            calibrated = row.get("queue_before_device_calibrated_ms") if row.get("queue_calibrated") is True else None
            series["queue_before_device_ms"].append(
                max(0.0, float(calibrated)) if isinstance(calibrated, (int, float)) else inferred)
        deviation = row.get("calibration_max_deviation_ms") if row.get("queue_calibrated") is True else None
        if isinstance(deviation, (int, float)):
            series["calibration_max_deviation_ms"].append(float(deviation))
        for name, value in (row.get("stage_ms") or {}).items():
            if isinstance(value, (int, float)): stages.setdefault(name, []).append(float(value))
        graphics_wait = row.get("graphics_wait_value", 0)
        graphics_counter = row.get("graphics_counter_at_submit", 0)
        if isinstance(graphics_wait, (int, float)) and graphics_wait > 0:
            sync["calls_with_graphics_wait"] += 1
            if not isinstance(graphics_counter, (int, float)) or graphics_counter < graphics_wait:
                sync["graphics_wait_pending_at_submit"] += 1
        water_ready = row.get("water_ready_value", 0)
        water_counter = row.get("water_counter_at_collect", 0)
        if isinstance(water_ready, (int, float)) and water_ready > 0 and (
                not isinstance(water_counter, (int, float)) or water_counter < water_ready):
            sync["water_pending_at_collect"] += 1
        if row.get("fence_ready_at_collect") is True:
            sync["fence_ready_at_collect"] += 1
        copied = row.get("surface_copied_entries")
        actual = row.get("surface_list_entries")
        if (isinstance(copied, list) and isinstance(actual, list) and
                len(copied) == 3 and len(actual) == 3 and
                all(isinstance(v, (int, float)) for v in copied + actual)):
            for i in range(3):
                copied_entries[i].append(float(copied[i]))
                list_entries[i].append(float(actual[i]))
            cb, lb = row.get("surface_copied_bytes"), row.get("surface_list_bytes")
            if isinstance(cb, (int, float)) and isinstance(lb, (int, float)):
                copied_bytes.append(float(cb)); list_bytes.append(float(lb))
                if cb > 0: efficiencies.append(float(lb) / float(cb))
    stage_stats = {}
    for name, values in stages.items():
        stage_stats[name] = {"samples": len(values), **summary_stats(values)}
    surface_lists = None
    if copied_bytes:
        surface_lists = {
            "samples": len(copied_bytes),
            "median_copied_entries": [round(statistics.median(v)) for v in copied_entries],
            "median_list_entries": [round(statistics.median(v)) for v in list_entries],
            "median_copied_bytes": round(statistics.median(copied_bytes)),
            "median_list_bytes": round(statistics.median(list_bytes)),
            "median_efficiency": round(statistics.median(efficiencies), 3),
        }
    detail_keys = (
        "call_id", "t_ms", "device_ms", "device_start_tick", "device_end_tick",
        "submit_to_signal_ms", "in_flight_ms", "wait_ms",
        "queue_before_device_calibrated_ms", "queue_calibrated", "ticks", "substeps", "sweeps",
        "bricks", "step_slots", "awake_columns", "frozen_columns", "moving_columns",
        "settling_columns", "volume_serial", "volume_origin", "volume_dims",
        "full_columns", "step_columns", "dense_columns", "surface_columns",
        "surface_kernel_dispatches", "surface_mesh_dispatches", "surface_mesh_primary_threads",
        "host_surface_writes", "surface_partial", "surface_full_requested", "mesh_full",
        "mesh_full_requested", "output_mesh_full", "level_exchange_applied",
        "dispatches", "barriers", "sampled_stage", "sampled_stage_start_tick",
        "sampled_stage_end_tick", "stage_ms")
    def call_detail(row):
        return {key: row[key] for key in detail_keys if key in row}
    worst_calls = {}
    for metric in ("device_ms", "submit_to_signal_ms", "wait_ms"):
        ranked = sorted((row for row in rows if isinstance(row.get(metric), (int, float))),
                        key=lambda row: float(row[metric]), reverse=True)
        worst_calls[metric] = [call_detail(row) for row in ranked[:20]]
    return {"calls": len(rows), "ticks_total": ticks_total,
            "tick_histogram": tick_histogram,
            "phases": {name: summary_stats(values) for name, values in series.items() if values},
            "stages": stage_stats,
            "sync": sync,
            "surface_lists": surface_lists,
            "worst_calls": worst_calls}


def correlate_water_graphics(route, water_rows, limit=20):
    """Join water compute submissions to simultaneous graphics scopes on the device clock.

    Scope intervals are intentionally reported independently: nested scopes (for example GPU Frame
    and GI Probes/Dispatch) may both overlap one water call. This is attribution evidence, not an
    additive breakdown.
    """
    intervals = []
    for frame in route.get("gpu_timeline", []):
        for scope in frame.get("scopes", []):
            if (isinstance(scope, list) and len(scope) == 3 and
                    isinstance(scope[1], int) and isinstance(scope[2], int) and scope[2] >= scope[1]):
                intervals.append((scope[0], scope[1], scope[2]))
    def overlap_ms(start, end, duration_ms):
        tick_ms = float(duration_ms) / float(end - start)
        overlap = {}
        for name, scope_start, scope_end in intervals:
            ticks = max(0, min(end, scope_end) - max(start, scope_start))
            if ticks:
                overlap[name] = overlap.get(name, 0.0) + ticks * tick_ms
        ranked = sorted(overlap.items(), key=lambda item: -item[1])
        return [[round(ms, 3), name] for name, ms in ranked]

    calls = [row for row in water_rows
             if isinstance(row.get("device_ms"), (int, float)) and
             isinstance(row.get("device_start_tick"), int) and
             isinstance(row.get("device_end_tick"), int) and
             row["device_end_tick"] > row["device_start_tick"]]
    calls.sort(key=lambda row: float(row["device_ms"]), reverse=True)
    joined = []
    for row in calls[:max(0, limit)]:
        start, end = row["device_start_tick"], row["device_end_tick"]
        joined.append({"call_id": row.get("call_id"), "device_ms": round(float(row["device_ms"]), 3),
                       "device_start_tick": start, "device_end_tick": end,
                       "scope_overlap_ms": overlap_ms(start, end, row["device_ms"])})

    # The calibrated queue duration is measured from the host-side vkQueueSubmit to the
    # first device timestamp. Convert it back to the same device-clock interval as the
    # graphics scopes, using this call's timestamp scale. This names what occupied the GPU
    # while a water call was queued; whole-call overlap alone only names what slowed it once
    # it had finally begun.
    queued = []
    queue_attribution = {}
    submit_scope_counts = {}
    submit_scope_queue_values = {}
    for row in water_rows:
        queue_ms = row.get("queue_before_device_calibrated_ms")
        start, end = row.get("device_start_tick"), row.get("device_end_tick")
        device_ms = row.get("device_ms")
        if (row.get("queue_calibrated") is not True or
                not isinstance(queue_ms, (int, float)) or queue_ms < 0 or
                not isinstance(device_ms, (int, float)) or device_ms <= 0 or
                not isinstance(start, int) or not isinstance(end, int) or end <= start):
            continue
        tick_ms = float(device_ms) / float(end - start)
        queue_ticks = max(0, int(round(float(queue_ms) / tick_ms)))
        submit = start - queue_ticks
        overlaps = overlap_ms(submit, start, float(queue_ms)) if queue_ticks else []
        gpu_frame_ms = next((float(ms) for ms, name in overlaps if name == "GPU Frame"), 0.0)
        submit_scopes = [name for name, scope_start, scope_end in intervals
                         if scope_start <= submit < scope_end]
        start_scopes = [name for name, scope_start, scope_end in intervals
                        if scope_start <= start < scope_end]
        submit_roots = {name.split("/", 1)[0] for name in submit_scopes if name != "GPU Frame"}
        for root in submit_roots:
            submit_scope_counts[root] = submit_scope_counts.get(root, 0) + 1
        for root in submit_roots or {"No graphics scope"}:
            submit_scope_queue_values.setdefault(root, []).append(float(queue_ms))
        queued.append({"call_id": row.get("call_id"), "queue_ms": round(float(queue_ms), 3),
                       "inferred_submit_tick": submit, "device_start_tick": start,
                       "outside_gpu_frame_ms": round(max(0.0, float(queue_ms) - gpu_frame_ms), 3),
                       "scope_overlap_ms": overlaps, "submit_scopes": submit_scopes,
                       "device_start_scopes": start_scopes})

        by_root = {}
        for ms, name in overlaps:
            root = name.split("/", 1)[0]
            if root == "GPU Frame": continue
            by_root[root] = max(by_root.get(root, 0.0), float(ms))
        dominant = max(by_root, key=by_root.get) if by_root else None
        for root, ms in by_root.items():
            item = queue_attribution.setdefault(root, {"graphics_pass": root, "samples": 0,
                                                        "dominant_samples": 0, "queue_overlap_ms": 0.0})
            item["samples"] += 1
            item["dominant_samples"] += int(root == dominant)
            item["queue_overlap_ms"] += ms
    queued.sort(key=lambda item: -item["queue_ms"])
    queue_attribution_rows = []
    for item in queue_attribution.values():
        queue_attribution_rows.append({**item, "queue_overlap_ms": round(item["queue_overlap_ms"], 3)})
    queue_attribution_rows.sort(key=lambda item: -item["queue_overlap_ms"])
    submit_scope_rows = [{"graphics_pass": name, "samples": samples}
                         for name, samples in submit_scope_counts.items()]
    submit_scope_rows.sort(key=lambda item: (-item["samples"], item["graphics_pass"]))
    submit_scope_queue_rows = [{"graphics_pass": name, "samples": len(values),
                                "queue_ms": summary_stats(values)}
                               for name, values in submit_scope_queue_values.items()]
    submit_scope_queue_rows.sort(key=lambda item: (-item["queue_ms"]["p90_ms"], item["graphics_pass"]))

    sampled = []
    stage_values = {}
    for row in water_rows:
        name, values = row.get("sampled_stage"), row.get("stage_ms") or {}
        value = values.get(name) if isinstance(values, dict) else None
        start, end = row.get("sampled_stage_start_tick"), row.get("sampled_stage_end_tick")
        if (isinstance(name, str) and isinstance(value, (int, float)) and value >= 0 and
                isinstance(start, int) and isinstance(end, int) and end > start):
            sampled.append((row, name, float(value), start, end))
            stage_values.setdefault(name, []).append(float(value))
    stage_medians = {name: statistics.median(values) for name, values in stage_values.items()}
    sampled_joined = []
    for row, name, value, start, end in sampled:
        baseline = stage_medians[name]
        sampled_joined.append({"call_id": row.get("call_id"), "sampled_stage": name,
                               "stage_ms": round(value, 3), "stage_median_ms": round(baseline, 3),
                               "stage_excess_ms": round(max(0.0, value - baseline), 3),
                               "stage_inflation_ratio": round(value / baseline, 3) if baseline > 0 else None,
                               "sampled_stage_start_tick": start, "sampled_stage_end_tick": end,
                               "scope_overlap_ms": overlap_ms(start, end, value)})
    sampled_joined.sort(key=lambda row: -(row["stage_inflation_ratio"] or 0.0))
    attribution = {}
    for row in sampled_joined:
        by_root = {}
        for ms, name in row["scope_overlap_ms"]:
            root = name.split("/", 1)[0]
            if root == "GPU Frame": continue
            by_root[root] = max(by_root.get(root, 0.0), float(ms))
        root = max(by_root, key=by_root.get) if by_root else "No graphics scope"
        item = attribution.setdefault(root, {"graphics_pass": root, "samples": 0,
                                              "inflated_samples": 0, "sampled_excess_ms": 0.0,
                                              "overlap_ms": 0.0, "stages": set()})
        item["samples"] += 1
        item["overlap_ms"] += by_root.get(root, 0.0)
        excess = float(row["stage_excess_ms"])
        item["sampled_excess_ms"] += excess
        if excess >= 0.05 and (row["stage_inflation_ratio"] or 0.0) >= 1.5:
            item["inflated_samples"] += 1
        item["stages"].add(row["sampled_stage"])
    attribution_rows = []
    for item in attribution.values():
        attribution_rows.append({**item, "sampled_excess_ms": round(item["sampled_excess_ms"], 3),
                                 "overlap_ms": round(item["overlap_ms"], 3),
                                 "stages": sorted(item["stages"])})
    attribution_rows.sort(key=lambda item: -item["sampled_excess_ms"])
    return {"timeline_frames": len(route.get("gpu_timeline", [])),
            "graphics_intervals": len(intervals), "water_calls_with_device_interval": len(calls),
            "water_calls_with_calibrated_queue_interval": len(queued),
            "worst_queued_calls": queued[:max(0, limit)],
            "queue_stall_attribution": queue_attribution_rows,
            "submit_scope_counts": submit_scope_rows,
            "submit_scope_queue_stats": submit_scope_queue_rows,
            "sampled_stage_intervals": len(sampled), "worst_device_calls": joined,
            "worst_sampled_stage_calls": sampled_joined[:max(0, limit)],
            "sampled_stage_stall_attribution": attribution_rows}


def route_summary(api):
    """Stop and summarize the passive per-frame recorder without perturbing the measured route."""
    api.post("/api/debug/record", {"stop": True})
    rows, keys, gpu_keys, at = [], [], [], 0
    while True:
        page = api.get(f"/api/debug/record?from={at}&count=2048")
        if not keys: keys = page.get("phase_keys", [])
        if not gpu_keys: gpu_keys = page.get("gpu_keys", [])
        got = page.get("rows", page.get("frames", []))
        if not got: break
        rows.extend(got); at += len(got)
        if len(got) < 2048: break

    wanted = ("Water CPU/", "Water GPU Collected/", "Water GPU Scheduling/", "Frame", "Update", "Render")
    series = {}
    phase_worst_rows = {}
    for row_index, row in enumerate(rows):
        vals = row.get("phases") or []
        for i, value in enumerate(vals):
            if i >= len(keys) or not isinstance(value, (int, float)): continue
            name = keys[i]
            if any(token in name for token in wanted):
                value = float(value)
                series.setdefault(name, []).append(value)
                prior = phase_worst_rows.get(name)
                if prior is None or value > prior["phase_ms"]:
                    phase_worst_rows[name] = {"row": row_index, "phase_ms": value,
                                              "frame_ms": float(row.get("frame_ms", row.get("dt_ms", row.get("cpu_ms", 0.0))))}
    phases = {name: summary_stats(values) for name, values in series.items() if values}
    water_tick_frames = {}
    if "Water GPU Collected/Ticks" in keys:
        tick_index = keys.index("Water GPU Collected/Ticks")
        for row in rows:
            vals = row.get("phases") or []
            if tick_index >= len(vals) or not isinstance(vals[tick_index], (int, float)): continue
            ticks = int(vals[tick_index])
            if ticks <= 0: continue
            frame_ms = row.get("frame_ms", row.get("dt_ms", row.get("cpu_ms", 0.0)))
            if isinstance(frame_ms, (int, float)): water_tick_frames.setdefault(str(ticks), []).append(float(frame_ms))
    water_tick_frame_groups = {ticks: {"samples": len(values), **summary_stats(values)}
                               for ticks, values in water_tick_frames.items() if values}
    gpu_series = {}
    gpu_resolved = 0
    for row in rows:
        if row.get("gpu_resolved") is True: gpu_resolved += 1
        vals = row.get("gpu") or []
        for i, value in enumerate(vals):
            if i >= len(gpu_keys) or not isinstance(value, (int, float)): continue
            gpu_series.setdefault(gpu_keys[i], []).append(float(value))
    gpu_phases = {name: summary_stats(values) for name, values in gpu_series.items() if values}
    gpu_timeline = []
    for row_index, row in enumerate(rows):
        starts, ends = row.get("gpu_start_ticks") or [], row.get("gpu_end_ticks") or []
        scopes = []
        for i, name in enumerate(gpu_keys):
            if (i < len(starts) and i < len(ends) and isinstance(starts[i], int) and
                    isinstance(ends[i], int) and starts[i] > 0 and ends[i] >= starts[i]):
                scopes.append([name, starts[i], ends[i]])
        if scopes: gpu_timeline.append({"row": row_index, "scopes": scopes})
    time_accum_ms = 0.0
    time_buckets = {}
    tick_key = keys.index("Water GPU Collected/Ticks") if "Water GPU Collected/Ticks" in keys else -1
    device_key = keys.index("Water GPU Collected/Device") if "Water GPU Collected/Device" in keys else -1
    queue_key = keys.index("Water GPU Collected/Queue Before Device") if "Water GPU Collected/Queue Before Device" in keys else -1
    wait_key = keys.index("Water GPU Collected/Fence Wait CPU") if "Water GPU Collected/Fence Wait CPU" in keys else -1
    gpu_frame_key = gpu_keys.index("GPU Frame") if "GPU Frame" in gpu_keys else -1
    for row in rows:
        bucket = int(time_accum_ms // 2000.0)
        label = f"{bucket * 2}-{bucket * 2 + 2}s"
        w = time_buckets.setdefault(label, {"frame": [], "gpu": [], "device": [], "queue": [], "wait": [], "ticks": {}})
        frame_ms = row.get("frame_ms", row.get("dt_ms", row.get("cpu_ms", 0.0)))
        if isinstance(frame_ms, (int, float)):
            frame_ms = float(frame_ms); w["frame"].append(frame_ms); time_accum_ms += frame_ms
        vals, gpu_vals = row.get("phases") or [], row.get("gpu") or []
        if gpu_frame_key >= 0 and gpu_frame_key < len(gpu_vals) and isinstance(gpu_vals[gpu_frame_key], (int, float)):
            w["gpu"].append(float(gpu_vals[gpu_frame_key]))
        for key, name in ((device_key, "device"), (queue_key, "queue"), (wait_key, "wait")):
            if key >= 0 and key < len(vals) and isinstance(vals[key], (int, float)): w[name].append(float(vals[key]))
        if tick_key >= 0 and tick_key < len(vals) and isinstance(vals[tick_key], (int, float)):
            ticks = int(vals[tick_key])
            if ticks > 0: w["ticks"][str(ticks)] = w["ticks"].get(str(ticks), 0) + 1
    time_windows = {}
    for label, w in time_buckets.items():
        item = {"frames": len(w["frame"]), "frame_ms": summary_stats(w["frame"]), "water_ticks": w["ticks"]}
        for source, output in (("gpu", "gpu_frame_ms"), ("device", "water_device_ms"),
                               ("queue", "water_queue_ms"), ("wait", "water_wait_ms")):
            if w[source]: item[output] = summary_stats(w[source])
        time_windows[label] = item
    worst = []
    water_fields = {
        "Water GPU Collected/Call ID": "call_id",
        "Water GPU Collected/Device": "device_ms",
        "Water GPU Collected/Fence Wait CPU": "fence_wait_ms",
        "Water GPU Collected/Submit To Collect Wall": "submit_to_signal_ms",
        "Water GPU Collected/Queue Before Device": "queue_before_device_ms",
        "Water GPU Collected/Ticks": "ticks",
        "Water GPU Collected/Dispatches": "dispatches",
        "Water GPU Collected/Calls": "calls",
    }
    for index, row in enumerate(rows):
        vals = row.get("phases") or []
        gpu_vals = row.get("gpu") or []
        frame_ms = row.get("frame_ms", row.get("dt_ms", row.get("cpu_ms", 0.0)))
        named = sorted(((float(v), keys[i]) for i, v in enumerate(vals)
                        if i < len(keys) and isinstance(v, (int, float)) and v >= 1.0), reverse=True)[:12]
        water_call = {}
        for phase_name, output_name in water_fields.items():
            if phase_name not in keys: continue
            key_index = keys.index(phase_name)
            if key_index >= len(vals) or not isinstance(vals[key_index], (int, float)): continue
            value = float(vals[key_index])
            water_call[output_name] = int(value) if output_name in ("call_id", "ticks", "dispatches", "calls") else value
        named_gpu = sorted(((float(v), gpu_keys[i]) for i, v in enumerate(gpu_vals)
                            if i < len(gpu_keys) and isinstance(v, (int, float))), reverse=True)
        gpu_frame_ms = None
        if "GPU Frame" in gpu_keys:
            gpu_frame_index = gpu_keys.index("GPU Frame")
            if gpu_frame_index < len(gpu_vals) and isinstance(gpu_vals[gpu_frame_index], (int, float)):
                gpu_frame_ms = float(gpu_vals[gpu_frame_index])
        worst.append({"row": index, "frame_ms": frame_ms,
                      "top_phases": [[round(v, 3), name] for v, name in named],
                      "water_call": water_call,
                      "gpu_frame_ms": gpu_frame_ms,
                      "top_gpu_scopes": [[round(v, 3), name] for v, name in named_gpu[:12]]})
    worst.sort(key=lambda row: row["frame_ms"] if isinstance(row["frame_ms"], (int, float)) else 0.0, reverse=True)
    return {"frames": len(rows), "phases": phases,
            "phase_worst_rows": phase_worst_rows,
            "water_tick_frame_groups": water_tick_frame_groups,
            "time_windows": time_windows,
            "gpu_frames_resolved": gpu_resolved,
            "gpu_frames_pending": len(rows) - gpu_resolved,
            "gpu_phases": gpu_phases,
            "gpu_timeline": gpu_timeline,
            "worst_frames": worst[:20]}


def run_river_route(seconds, drop_fn, recorder=None, sleep=time.sleep, clock=time.monotonic):
    """Run the timed part of the river route identically with or without video capture."""
    started = clock()
    sleep(max(0.0, 2.0 - (clock() - started)))
    drop_fn()
    if recorder is not None:
        recorder.wait()
    else:
        sleep(max(0.0, seconds - (clock() - started)))


def configure_river_realtime(api, state, async_defer="off"):
    """Set and verify the solver state used by the river performance A/B."""
    if state not in ("active", "frozen"):
        raise ValueError(f"unknown river realtime state: {state}")
    if async_defer not in ("active", "off"):
        raise ValueError(f"unknown river async-defer state: {async_defer}")
    requested = state == "active"
    requested_defer = async_defer == "active"
    reply = api.debug("water_av_realtime", {"on": requested, "defer_busy_async": requested_defer})
    actual = bool(reply.get("realtime"))
    actual_defer = bool(reply.get("defer_busy_async"))
    if actual != requested or actual_defer != requested_defer:
        raise RuntimeError(f"water_av_realtime requested realtime={requested}, defer={requested_defer}; engine reported {reply}")
    return {"requested": state, "realtime": actual, "async_defer": async_defer,
            "defer_busy_async": actual_defer}


def configure_river_controls(api, coupling="active", ripples="active", flow_forcing=None):
    """Set and verify independent live-water controls used to attribute river cost."""
    if (coupling not in ("active", "off") or ripples not in ("active", "off") or
            flow_forcing not in (None, "active", "off")):
        raise ValueError(f"unknown river controls: coupling={coupling}, ripples={ripples}, flow_forcing={flow_forcing}")
    coupling_on = coupling == "active"
    ripples_on = ripples == "active"
    coupling_reply = api.debug("water_coupling", {"enabled": coupling_on})
    ripple_body = {"enabled": ripples_on, "shape": False}
    if flow_forcing is not None:
        ripple_body["flow_forcing"] = 200.0 if flow_forcing == "active" else 0.0
    ripple_reply = api.debug("water_ripples", ripple_body)
    actual_coupling = bool(coupling_reply.get("enabled"))
    actual_ripples = bool(ripple_reply.get("enabled"))
    if actual_coupling != coupling_on or actual_ripples != ripples_on:
        raise RuntimeError("engine did not apply the requested river measurement controls")
    result = {"coupling": actual_coupling, "ripples": actual_ripples}
    if flow_forcing is not None:
        actual_flow_forcing = float(ripple_reply.get("flow_forcing", -1.0))
        requested_flow_forcing = ripple_body["flow_forcing"]
        if actual_flow_forcing != requested_flow_forcing:
            raise RuntimeError("engine did not apply the requested river flow-forcing control")
        result["flow_forcing"] = actual_flow_forcing
    return result


def configure_river_draw(api, state):
    """Set and verify only the water-surface renderer for a GPU-cost A/B."""
    if state not in ("active", "off"):
        raise ValueError(f"unknown river water-draw state: {state}")
    requested = "mesh" if state == "active" else "off"
    reply = api.debug("water_render_core", {"mode": requested})
    actual = reply.get("mode")
    if actual != requested:
        raise RuntimeError(f"water_render_core requested {requested}, engine reported {actual}")
    return {"water_draw": state}


def configure_river_graphics(api, gi="active", scene_mode=None):
    """Set and verify graphics load controls used to attribute async-water queue delay."""
    if gi not in ("active", "off"):
        raise ValueError(f"unknown river GI state: {gi}")
    requested = gi == "active"
    reply = api.debug("gi", {"enabled": requested})
    actual = bool(reply.get("enabled"))
    if actual != requested:
        raise RuntimeError(f"GI requested {requested}, engine reported {actual}")
    result = {"gi": "active" if actual else "off",
              "gi_available": bool(reply.get("available"))}
    if scene_mode is not None:
        if not 0 <= int(scene_mode) <= 20:
            raise ValueError(f"unknown scene shader bisect mode: {scene_mode}")
        shadow = api.debug("shadow", {"mode": int(scene_mode)})
        actual_mode = int(shadow.get("mode", -1))
        if actual_mode != int(scene_mode):
            raise RuntimeError(f"scene shader mode requested {scene_mode}, engine reported {actual_mode}")
        result["scene_shadow_mode"] = actual_mode
    return result


def configure_river_probe_phases(api, phases, batch_groups=8):
    """Set and verify the GI probe refresh slicing used by the river performance A/B."""
    phases = int(phases)
    if not 1 <= phases <= 32:
        raise ValueError(f"unknown GI probe phase count: {phases}")
    batch_groups = int(batch_groups)
    if not 0 <= batch_groups <= 256:
        raise ValueError(f"unknown GI probe batch size: {batch_groups}")
    reply = api.debug("gi_probe", {"phases": phases, "batch_groups": batch_groups})
    actual = int(reply.get("phases", -1))
    actual_batch = int(reply.get("batch_groups", -1))
    if actual != phases or actual_batch != batch_groups:
        raise RuntimeError(f"GI probe schedule requested phases={phases}, batch={batch_groups}; engine reported {reply}")
    invocations = int(reply.get("dispatch_invocations", -1))
    groups = int(reply.get("dispatch_groups", -1))
    commands = int(reply.get("dispatch_commands", -1))
    if invocations <= 0 or groups <= 0 or commands <= 0:
        raise RuntimeError(f"GI probe dispatch telemetry missing: {reply}")
    return {"gi_probe_phases": actual, "gi_probe_batch_groups": actual_batch,
            "gi_probe_dispatch_invocations": invocations,
            "gi_probe_dispatch_groups": groups,
            "gi_probe_dispatch_commands": commands}


def collect_river_probe_dispatch(api, expected_phases, expected_batch_groups=8):
    """Read back the command most recently recorded, rather than trusting the requested option."""
    reply = api.debug("gi_probe", {})
    actual = int(reply.get("last_dispatch_phases", -1))
    invocations = int(reply.get("last_dispatch_invocations", -1))
    groups = int(reply.get("last_dispatch_groups", -1))
    commands = int(reply.get("last_dispatch_commands", -1))
    actual_batch = int(reply.get("last_batch_groups", -1))
    if (actual != int(expected_phases) or actual_batch != int(expected_batch_groups) or
            invocations <= 0 or groups <= 0 or commands <= 0):
        raise RuntimeError(f"GI probe dispatch requested phases={expected_phases}, batch={expected_batch_groups}; live command reported {reply}")
    return {"phases": actual, "invocations": invocations, "groups": groups, "commands": commands}


def configure_river_shading(api, state):
    """Keep identical water geometry/coverage while replacing only its material for a GPU A/B."""
    debug_by_state = {"full": 0, "normal": 1, "general-ambient": 10, "no-shadows": 11}
    if state not in debug_by_state:
        raise ValueError(f"unknown river water-shading state: {state}")
    requested = debug_by_state[state]
    reply = api.debug("water_render_core", {"debug": requested})
    actual = int(reply.get("debug", -1))
    if actual != requested:
        raise RuntimeError(f"water_render_core debug requested {requested}, engine reported {actual}")
    return {"water_shading": state, "water_debug": actual}


def configure_river_material(api, scatter="lit", horizon_guard="active"):
    """Select existing material stages independently for river GPU-cost attribution."""
    if scatter not in ("lit", "legacy"):
        raise ValueError(f"unknown river water-scatter state: {scatter}")
    if horizon_guard not in ("active", "off"):
        raise ValueError(f"unknown river horizon-guard state: {horizon_guard}")
    requested_guard = horizon_guard == "active"
    reply = api.debug("water_render_core", {"scatter": scatter, "horizon_guard": requested_guard})
    actual_scatter = reply.get("scatter")
    actual_guard = bool(reply.get("horizon_guard"))
    if actual_scatter != scatter or actual_guard != requested_guard:
        raise RuntimeError("engine did not apply the requested river material controls")
    return {"water_scatter": actual_scatter,
            "water_horizon_guard": "active" if actual_guard else "off"}


def reset_river_diagnostics(api):
    """Start the engine's existing deep water host-phase measurement window."""
    api.debug("water_av_host_phases", {"reset": True})


def collect_river_diagnostics(api):
    """Collect detailed ripple/host phases after the passive frame recorder stops."""
    return {
        "host_phases": api.debug("water_av_host_phases", {}),
        "ripple_stats": api.debug("water_ripples", {"shape": False}),
    }


def wait_loaded(api, pts, timeout=300.0):
    t0 = time.time()
    while time.time() - t0 < timeout:
        rows = ebc.probe(api, pts)
        if rows and all(r.get("drawn") is not None for r in rows): return round(time.time() - t0)
        time.sleep(5)
    return None


def stop_pond(api, ff, secs, cap):
    pose = {"x": 14.0, "y": 19.0, "z": 24.0, "yaw": -131.0, "pitch": -26.0}   # ~5 m from the drop, 1 m over the water
    camera_set(api, pose); print("loaded", wait_loaded(api, [[10.5, 18.5], [20.5, 10.5]]))
    api.debug("water_av_realtime", {"on": True})
    t0 = time.time(); raw = cap["raw"]; rec = record(ff, cap["window"], secs, raw)
    time.sleep(2.0)
    drop(api, 10.5, 20.5, 19.5, n=5)   # five wood blocks from 2.5 m over the water: a splash, then they float
    rec.wait()
    return {"pose": pose, "dropped": "5 wood blocks (1/3 m) from 2.5 m over the water at t = 2 s",
            "capture": checked_capture_quality(ff, raw, secs)}


def stop_lake(api, ff, secs, cap):
    """two takes joined: the wake (15 s from the drop), then - once the patch has slept back into the stored lake - 8 s of it asleep"""
    pose = {"x": -2219.0, "y": 92.5, "z": -1331.0, "yaw": -135.0, "pitch": -16.0}
    camera_set(api, pose); print("loaded", wait_loaded(api, [[-2226.5, -1339.5], [-2215.5, -1345.5]]))
    api.debug("water_av_realtime", {"on": True})
    park_cursor()
    wake = EV / "lake_wake_raw.mp4"; rec = record_take(api, ff, cap, 15.0, wake)
    time.sleep(2.0)
    drop(api, -2226.5, 91.5, -1339.5, n=3)   # a patch wakes round them
    t_drop = time.time(); events = []; solver_slept_after = None; seen_patch = False
    while rec.poll() is None:
        patches = [v for v in ebc.volumes(api) if v.get("is_patch")]
        n = len(patches); seen_patch = seen_patch or n > 0
        if solver_slept_after is None and seen_patch and patches and all(v.get("asleep") for v in patches):
            solver_slept_after = round(time.time() - t_drop)
        if not events or events[-1][1] != n: events.append((round(time.time() - t_drop, 1), n))
        time.sleep(1.0)
    rec.wait()
    wake_capture = checked_capture_quality(ff, wake, 15.0)
    if getattr(rec, "stats", None): wake_capture.update(rec.stats)
    returned_after = None
    while time.time() - t_drop < 180.0:
        patches = [v for v in ebc.volumes(api) if v.get("is_patch")]
        n = len(patches); seen_patch = seen_patch or n > 0
        if solver_slept_after is None and seen_patch and patches and all(v.get("asleep") for v in patches):
            solver_slept_after = round(time.time() - t_drop)
        if not events or events[-1][1] != n: events.append((round(time.time() - t_drop, 1), n))
        if seen_patch and n == 0: returned_after = round(time.time() - t_drop); break
        time.sleep(2.0)
    # The returned-water take judges the lake surface, not the test props. Floating blocks cast long
    # underwater shadows in this sun direction; those bands were mistaken for lower water patches in
    # the previous clip even though the pre/post surface fields matched. Remove them only after the
    # patch has returned, so the splash/wake take remains the real three-block path.
    cleared = api.debug("clear_dynamics", {})
    time.sleep(2.0)
    park_cursor()
    asleep = EV / "lake_asleep_raw.mp4"; asleep_rec = record_take(api, ff, cap, 8.0, asleep); asleep_rec.wait()
    asleep_capture = checked_capture_quality(ff, asleep, 8.0)
    if getattr(asleep_rec, "stats", None): asleep_capture.update(asleep_rec.stats)
    x, y, w, h = VIEW
    for raw, srt_text, out in ((wake, CAPTIONS["lake"], "lake_a.mp4"),
                               (asleep, f"2 LAKE - the patch returned to the stored lake {returned_after} s after the drop" if returned_after else
                                        (f"2 LAKE - the solver slept after {solver_slept_after} s; the ripple hand-off had NOT returned the patch by 180 s" if solver_slept_after else
                                         "2 LAKE - the patch solver had NOT slept by 180 s"), "lake_b.mp4")):
        srt = raw.with_suffix(".srt"); write_srt(srt, [(0.0, srt_text)], 15.0)
        caption(ff, raw, srt, EV / out, f"{w - w % 2}:{h - h % 2}:{x}:{y}")
        raw.unlink(missing_ok=True); srt.unlink(missing_ok=True)
    a_path, b_path = (EV / "lake_a.mp4").as_posix(), (EV / "lake_b.mp4").as_posix()
    lst = EV / "lake_list.txt"; lst.write_text(f"file '{a_path}'\nfile '{b_path}'\n")
    subprocess.run([ff, "-loglevel", "error", "-y", "-f", "concat", "-safe", "0", "-i", str(lst), "-c:v", "libx264", "-crf", "20", "-pix_fmt", "yuv420p",
                    str(cap["raw"])], check=True)
    for f in (lst, EV / "lake_a.mp4", EV / "lake_b.mp4"): f.unlink(missing_ok=True)
    cap["precaptioned"] = True
    return {"pose": pose, "dropped": "3 wood blocks at t = 2 s", "patches_over_time_after_drop": events,
            "solver_slept_after_s": solver_slept_after, "returned_to_record_after_s": returned_after,
            "cleared_before_returned_take": cleared,
            "capture": {"wake": wake_capture, "asleep": asleep_capture}}


def stop_river(api, ff, secs, cap, measure_only=False, realtime_state="active",
               coupling_state="active", ripple_state="active", flow_forcing_state="active",
               water_draw_state="active", water_shading_state="full", water_scatter_state="lit",
               water_horizon_guard_state="active", graphics_gi_state="active", scene_mode=0,
               gi_probe_phases=8, gi_probe_batch_groups=8, async_defer_state="off"):
    pose = {"x": -1712.0, "y": 27.0, "z": -1031.0, "yaw": -150.0, "pitch": -24.0}
    camera_set(api, pose); print("loaded", wait_loaded(api, [[-1729.5, -1040.5]]))
    water_simulation = configure_river_realtime(api, realtime_state, async_defer_state)
    water_simulation.update(configure_river_controls(api, coupling_state, ripple_state, flow_forcing_state))
    water_simulation.update(configure_river_draw(api, water_draw_state))
    water_simulation.update(configure_river_graphics(api, graphics_gi_state, scene_mode))
    water_simulation.update(configure_river_probe_phases(api, gi_probe_phases, gi_probe_batch_groups))
    water_simulation.update(configure_river_shading(api, water_shading_state))
    water_simulation.update(configure_river_material(api, water_scatter_state, water_horizon_guard_state))
    time.sleep(5.0)
    gpu_before = nvidia_state()
    if measure_only:
        api.debug("water_av_call_log", {"on": True, "reset": True})
        api.debug("water_gpu_sync", {"reset": True})
        reset_river_diagnostics(api)
    api.post("/api/debug/record", {"start": True, "max_frames": 4096})
    rec = None
    if not measure_only:
        park_cursor()
        rec = record(ff, cap["window"], secs, cap["raw"])
    run_river_route(secs, lambda: drop(api, -1726.5, 22.5, -1040.5, n=3), recorder=rec)
    route = route_summary(api)
    gi_probe_dispatch = collect_river_probe_dispatch(api, gi_probe_phases, gi_probe_batch_groups)
    water_call_reply = api.debug("water_av_call_log", {"on": False}) if measure_only else None
    water_calls = water_call_summary(water_call_reply) if water_call_reply is not None else None
    if water_call_reply is not None:
        route["water_graphics_overlap"] = correlate_water_graphics(route, water_call_reply.get("rows", []))
    gpu_sync = api.debug("water_gpu_sync", {}) if measure_only else None
    diagnostics = collect_river_diagnostics(api) if measure_only else None
    async_deferral = api.debug("water_av_realtime", {}).get("async_deferral") if measure_only else None
    gpu_after = nvidia_state()
    result = {"pose": pose, "dropped": "3 wood blocks into the river at t = 2 s",
              "measurement_mode": "capture-free" if measure_only else "video-captured",
              "water_simulation": water_simulation,
              "gpu_before": gpu_before, "gpu_after": gpu_after, "route": route,
              "gi_probe_dispatch": gi_probe_dispatch}
    if water_calls is not None:
        result["water_calls"] = water_calls
    if gpu_sync is not None:
        result["graphics_water_sync"] = gpu_sync
    if diagnostics is not None:
        result.update(diagnostics)
    if async_deferral is not None:
        result["async_deferral"] = async_deferral
    if not measure_only:
        result["capture"] = checked_capture_quality(ff, cap["raw"], secs)
    return result


def stop_sea(api, ff, secs, cap):
    pose = {"x": 150.0, "y": 18.2, "z": 688.0, "yaw": 60.0, "pitch": -14.0}
    api.post("/api/debug/water_av_shore_follow", {"on": True})
    camera_set(api, pose); print("loaded", wait_loaded(api, [[150.5, 700.5]]))
    t0 = time.time()
    while time.time() - t0 < 30 and not api.post("/api/debug/water_av_shore_follow", {}).get("band_id"): time.sleep(0.5)
    time.sleep(6.0)
    park_cursor(); raw = cap["raw"]; rec = record(ff, cap["window"], secs, raw)
    rec.wait()
    return {"pose": pose, "band": api.post("/api/debug/water_av_shore_follow", {}).get("band_id"),
            "capture": checked_capture_quality(ff, raw, secs)}


CAPTIONS = {
    "pond": "1 POND - the recorded 2 m pond on Creek: wood dropped in splashes, then floats and comes to rest",
    "lake": "2 LAKE - wood dropped on the generated lake: a small patch wakes round the splash, then sleeps back into the stored lake",
    "river": "3 RIVER - the generated river, its near stretch simulated: dropped wood drifts downstream with the current",
    "sea": "4 SEA - the beach on Coast, the shore band on: the swash runs up the sand and blends into the sea; no water walls",
}


def main():
    global ALLOW_LOW_FPS, INTERNAL_CAPTURE
    ap = argparse.ArgumentParser()
    ap.add_argument("--stop", choices=list(STOPS))
    ap.add_argument("--join", action="store_true")
    ap.add_argument("--allow-low-fps", action="store_true",
                    help="produce a diagnostic clip and record the failed quality verdict instead of rejecting it")
    ap.add_argument("--internal-capture", action="store_true",
                    help="record lake evidence from swapchain readbacks when desktop capture is unavailable")
    ap.add_argument("--measure-only", action="store_true",
                    help="run the exact river profiler route without starting video capture")
    ap.add_argument("--river-realtime", choices=("active", "frozen"), default="active",
                    help="river measurement A/B: run the solver or freeze it while preserving the same camera and drop route")
    ap.add_argument("--river-async-defer", choices=("active", "off"), default="off",
                    help="river measurement A/B: retain fixed ticks instead of waiting on a busy async-water fence")
    ap.add_argument("--river-coupling", choices=("active", "off"), default="active",
                    help="river measurement A/B: include or exclude debris/water coupling")
    ap.add_argument("--river-ripples", choices=("active", "off"), default="active",
                    help="river measurement A/B: include or exclude the ripple simulation")
    ap.add_argument("--river-flow-forcing", choices=("active", "off"), default="active",
                    help="river measurement A/B: include or exclude only bed-shear ripple forcing")
    ap.add_argument("--river-water-draw", choices=("active", "off"), default="active",
                    help="river measurement A/B: include or exclude only water-surface drawing")
    ap.add_argument("--river-gi", choices=("active", "off"), default="active",
                    help="river measurement A/B: include or exclude GI to measure async-water queue contention")
    ap.add_argument("--river-scene-mode", type=int, choices=range(21), default=0,
                    help="river measurement A/B: voxel shader bisect mode (0 is the shipped scene)")
    ap.add_argument("--river-gi-phases", type=int, choices=range(1, 33), default=8,
                    help="river measurement A/B: refresh 1/N of GI probes per frame (1..32)")
    ap.add_argument("--river-gi-batch-groups", type=int, choices=range(0, 257), default=8,
                    help="river measurement A/B: max GI workgroups per dispatch (8 shipped; 0 is one command)")
    ap.add_argument("--river-water-shading", choices=("full", "normal", "general-ambient", "no-shadows"), default="full",
                    help="river measurement A/B: full material, normal-color, old general ambient, or no-shadow diagnostic")
    ap.add_argument("--river-water-scatter", choices=("lit", "legacy"), default="lit",
                    help="river measurement A/B: include or exclude shadow/GI lighting of in-scatter")
    ap.add_argument("--river-horizon-guard", choices=("active", "off"), default="active",
                    help="river measurement A/B: include or exclude the downward-reflection guard")
    a = ap.parse_args()
    if a.measure_only and a.stop != "river":
        ap.error("--measure-only requires --stop river")
    if a.internal_capture and a.stop != "lake":
        ap.error("--internal-capture currently requires --stop lake")
    if (a.river_realtime != "active" or a.river_async_defer != "off" or a.river_coupling != "active" or a.river_ripples != "active" or
            a.river_flow_forcing != "active" or a.river_water_draw != "active" or
            a.river_gi != "active" or
            a.river_scene_mode != 0 or
            a.river_gi_phases != 8 or
            a.river_gi_batch_groups != 8 or
            a.river_water_shading != "full" or a.river_water_scatter != "lit" or
            a.river_horizon_guard != "active") and not (a.measure_only and a.stop == "river"):
        ap.error("river A/B controls require --measure-only --stop river")
    ALLOW_LOW_FPS = a.allow_low_fps
    INTERNAL_CAPTURE = a.internal_capture
    ff = shutil.which("ffmpeg")
    EV.mkdir(parents=True, exist_ok=True)
    if a.stop:
        window, port, secs = STOPS[a.stop]
        api = Api(f"http://127.0.0.1:{port}"); api.wait_status(900)
        try: api.debug("editor_panels", {"item_equipper": False, "tool_panels": False})
        except Exception as e: print("editor_panels:", e)
        cap = {"window": window, "raw": EV / f"{a.stop}_raw.mp4"}
        if a.stop == "river":
            info = stop_river(api, ff, secs, cap, measure_only=a.measure_only,
                              realtime_state=a.river_realtime,
                              async_defer_state=a.river_async_defer,
                              coupling_state=a.river_coupling,
                              ripple_state=a.river_ripples,
                              flow_forcing_state=a.river_flow_forcing,
                              water_draw_state=a.river_water_draw,
                              graphics_gi_state=a.river_gi,
                              scene_mode=a.river_scene_mode,
                              gi_probe_phases=a.river_gi_phases,
                              gi_probe_batch_groups=a.river_gi_batch_groups,
                              water_shading_state=a.river_water_shading,
                              water_scatter_state=a.river_water_scatter,
                              water_horizon_guard_state=a.river_horizon_guard)
        else:
            info = {"pond": stop_pond, "lake": stop_lake, "sea": stop_sea}[a.stop](api, ff, secs, cap)
        if a.measure_only:
            out = EV / "river_measurement.json"
            out.write_text(json.dumps(info, indent=1))
            print("river", json.dumps(info))
            return
        if cap.get("precaptioned"):
            cap["raw"].replace(EV / f"{a.stop}.mp4")
        else:
            srt = EV / f"{a.stop}.srt"; write_srt(srt, [(0.0, CAPTIONS[a.stop])], secs)
            x, y, w, h = VIEW
            caption(ff, cap["raw"], srt, EV / f"{a.stop}.mp4", f"{w - w % 2}:{h - h % 2}:{x}:{y}")
            cap["raw"].unlink(missing_ok=True)
        subprocess.run([ff, "-loglevel", "error", "-y", "-ss", str(min(secs - 1.0, 6.0)), "-i", str(EV / f"{a.stop}.mp4"), "-frames:v", "1",
                        str(EV / f"{a.stop}_still.png")], check=True)
        (EV / f"{a.stop}.json").write_text(json.dumps(info, indent=1))
        print(a.stop, json.dumps(info))
    if a.join:
        lst = EV / "tour_list.txt"
        lst.write_text("".join(f"file '{(EV / f'{s}.mp4').as_posix()}'\n" for s in STOPS))
        subprocess.run([ff, "-loglevel", "error", "-y", "-f", "concat", "-safe", "0", "-i", str(lst), "-c:v", "libx264", "-crf", "20", "-pix_fmt", "yuv420p",
                        str(EV / "water_demo_tour.mp4")], check=True)
        lst.unlink()
        print("wrote", EV / "water_demo_tour.mp4")


if __name__ == "__main__":
    main()
