import pathlib
import sys


TOOLS = pathlib.Path(__file__).resolve().parents[1] / "tools"
ROOT = TOOLS.parent
sys.path.insert(0, str(TOOLS))

from water_demo_tour import (collect_river_diagnostics, configure_river_controls,
                             configure_river_draw,
                             configure_river_graphics,
                             configure_river_probe_phases,
                             collect_river_probe_dispatch,
                             configure_river_material,
                             configure_river_shading,
                             configure_river_realtime, reset_river_diagnostics,
                             correlate_water_graphics, route_summary, run_river_route,
                             water_call_summary)


class FakeApi:
    def post(self, path, body):
        assert path == "/api/debug/record"
        assert body == {"stop": True}

    def get(self, path):
        assert path == "/api/debug/record?from=0&count=2048"
        return {
            "phase_keys": ["Frame", "Water GPU Collected/Call ID", "Water GPU Collected/Device", "Water GPU Collected/Ticks"],
            "gpu_keys": ["GPU Frame", "GPU Particles"],
            "rows": [
                {"frame_ms": 12.0, "phases": [12.0, 41.0, 2.0, 1.0], "gpu": [8.0, 2.0], "gpu_resolved": True},
                {"frame_ms": 14.0, "phases": [14.0, 42.0, 4.0, 2.0], "gpu": [10.0, 4.0],
                 "gpu_start_ticks": [1000, 1200], "gpu_end_ticks": [2000, 1600], "gpu_resolved": True},
                {"frame_ms": 16.0, "phases": [16.0, 43.0, 6.0, 1.0], "gpu": [None, None], "gpu_resolved": False},
            ],
        }


class FakeDebugApi:
    def __init__(self):
        self.calls = []
        self.gi_probe_phases = 8
        self.gi_probe_batch_groups = 0

    def debug(self, name, body):
        self.calls.append((name, body))
        if name == "gi":
            return {"enabled": body["enabled"], "available": True}
        if name == "shadow":
            return {"mode": body["mode"]}
        if name == "gi_probe":
            if "phases" in body:
                self.gi_probe_phases = body["phases"]
            if "batch_groups" in body:
                self.gi_probe_batch_groups = body["batch_groups"]
            invocations = (55296 + self.gi_probe_phases - 1) // self.gi_probe_phases
            groups = (invocations + 63) // 64
            commands = 1 if self.gi_probe_batch_groups == 0 else (groups + self.gi_probe_batch_groups - 1) // self.gi_probe_batch_groups
            return {
                "phases": self.gi_probe_phases,
                "batch_groups": self.gi_probe_batch_groups,
                "dispatch_invocations": invocations,
                "dispatch_groups": groups,
                "dispatch_commands": commands,
                "last_dispatch_phases": self.gi_probe_phases,
                "last_dispatch_invocations": invocations,
                "last_dispatch_groups": groups,
                "last_dispatch_commands": commands,
                "last_batch_groups": self.gi_probe_batch_groups,
            }
        if name == "water_av_realtime":
            return {"realtime": body["on"], "defer_busy_async": body["defer_busy_async"]}
        if name == "water_render_core":
            if "mode" in body:
                return {"mode": body["mode"]}
            if "debug" in body:
                return {"debug": body["debug"]}
            return {"scatter": body["scatter"], "horizon_guard": body["horizon_guard"]}
        reply = {"enabled": body["enabled"]}
        if "flow_forcing" in body:
            reply["flow_forcing"] = body["flow_forcing"]
        return reply


def test_river_measurement_can_freeze_only_the_water_simulation_for_an_ab_control():
    api = FakeDebugApi()

    state = configure_river_realtime(api, "frozen")

    assert api.calls == [("water_av_realtime", {"on": False, "defer_busy_async": False})]
    assert state == {"requested": "frozen", "realtime": False,
                     "async_defer": "off", "defer_busy_async": False}


def test_river_measurement_can_enable_busy_async_deferral_for_an_ab_candidate():
    api = FakeDebugApi()

    state = configure_river_realtime(api, "active", "active")

    assert api.calls == [("water_av_realtime", {"on": True, "defer_busy_async": True})]
    assert state == {"requested": "active", "realtime": True,
                     "async_defer": "active", "defer_busy_async": True}


def test_river_measurement_controls_verify_coupling_and_ripples_independently():
    api = FakeDebugApi()

    state = configure_river_controls(api, coupling="off", ripples="active")

    assert api.calls == [
        ("water_coupling", {"enabled": False}),
        ("water_ripples", {"enabled": True, "shape": False}),
    ]
    assert state == {"coupling": False, "ripples": True}


def test_river_measurement_can_disable_only_flow_forcing_for_an_ab_control():
    api = FakeDebugApi()

    state = configure_river_controls(api, coupling="active", ripples="active", flow_forcing="off")

    assert api.calls == [
        ("water_coupling", {"enabled": True}),
        ("water_ripples", {"enabled": True, "shape": False, "flow_forcing": 0.0}),
    ]
    assert state == {"coupling": True, "ripples": True, "flow_forcing": 0.0}


def test_river_measurement_can_disable_only_water_drawing_for_an_ab_control():
    api = FakeDebugApi()

    state = configure_river_draw(api, "off")

    assert api.calls == [("water_render_core", {"mode": "off"})]
    assert state == {"water_draw": "off"}


def test_river_measurement_records_and_verifies_the_gi_load_control():
    api = FakeDebugApi()

    state = configure_river_graphics(api, gi="off")

    assert api.calls == [("gi", {"enabled": False})]
    assert state == {"gi": "off", "gi_available": True}


def test_river_measurement_records_and_verifies_the_scene_shader_bisect_mode():
    api = FakeDebugApi()

    state = configure_river_graphics(api, gi="active", scene_mode=14)

    assert api.calls == [
        ("gi", {"enabled": True}),
        ("shadow", {"mode": 14}),
    ]
    assert state == {
        "gi": "active",
        "gi_available": True,
        "scene_shadow_mode": 14,
    }


def test_river_measurement_records_and_verifies_probe_refresh_phases():
    api = FakeDebugApi()

    state = configure_river_probe_phases(api, 16)

    assert api.calls == [("gi_probe", {"phases": 16, "batch_groups": 8})]
    assert state == {
        "gi_probe_phases": 16,
        "gi_probe_batch_groups": 8,
        "gi_probe_dispatch_invocations": 3456,
        "gi_probe_dispatch_groups": 54,
        "gi_probe_dispatch_commands": 7,
    }


def test_river_measurement_collects_the_actual_recorded_probe_dispatch():
    api = FakeDebugApi()
    configure_river_probe_phases(api, 16)

    state = collect_river_probe_dispatch(api, 16, 8)

    assert api.calls[-1] == ("gi_probe", {})
    assert state == {
        "phases": 16,
        "invocations": 3456,
        "groups": 54,
        "commands": 7,
    }


def test_river_measurement_can_batch_identical_probe_work_for_queue_scheduling():
    api = FakeDebugApi()

    state = configure_river_probe_phases(api, 8, batch_groups=8)

    assert api.calls == [("gi_probe", {"phases": 8, "batch_groups": 8})]
    assert state["gi_probe_dispatch_groups"] == 108
    assert state["gi_probe_dispatch_commands"] == 14


def test_gi_probe_batching_offsets_each_dispatch_without_changing_total_probe_work():
    shader = (ROOT / "shaders" / "gi_probe.comp").read_text(encoding="utf-8")
    source = (ROOT / "engine" / "src" / "graphics" / "GiProbeField.cpp").read_text(encoding="utf-8")

    assert "pc.dispatch.x" in shader
    assert "pc.dispatch.y" in shader
    assert "push.dispatch" in source


def test_gi_probe_gpu_measurement_separates_dispatch_from_the_visibility_barrier():
    source = (ROOT / "engine" / "src" / "graphics" / "RenderCoordinator.cpp").read_text(encoding="utf-8")
    start = source.index('"GI Probes"')
    block = source[start:source.index("// F2.11", start)]

    assert '"Dispatch"' in block
    assert '"Visibility Barrier"' in block
    assert "recordReadBarrier" in block


def test_river_measurement_can_replace_only_water_material_shading_for_an_ab_control():
    api = FakeDebugApi()

    state = configure_river_shading(api, "normal")

    assert api.calls == [("water_render_core", {"debug": 1})]
    assert state == {"water_shading": "normal", "water_debug": 1}


def test_river_measurement_can_restore_general_ambient_and_disable_shadows_as_controls():
    api = FakeDebugApi()

    general = configure_river_shading(api, "general-ambient")
    shadows = configure_river_shading(api, "no-shadows")

    assert api.calls == [
        ("water_render_core", {"debug": 10}),
        ("water_render_core", {"debug": 11}),
    ]
    assert general == {"water_shading": "general-ambient", "water_debug": 10}
    assert shadows == {"water_shading": "no-shadows", "water_debug": 11}


def test_water_uses_the_up_facing_gi_receiver_and_keeps_the_old_path_as_a_control():
    shader = (ROOT / "shaders" / "water_common.glsl").read_text(encoding="utf-8")
    light = shader[shader.index("vec3 waterLightAt("):shader.index("vec4 shadeWaterSurface(")]

    assert "debugMode == 10" in light
    assert "? phxAmbient(worldPos, up" in light
    assert ": phxAmbientUp(worldPos" in light


def test_scene_mode_16_isolates_only_the_general_gi_receiver_visibility_marches():
    field = (ROOT / "shaders" / "gi_field.glsl").read_text(encoding="utf-8")
    voxel = (ROOT / "shaders" / "voxel.frag").read_text(encoding="utf-8")

    assert "bool traceVisibility" in field
    assert "traceVisibility && phxSegmentBlocked" in field
    assert "vec3 phxAmbientNoVisibility(" in field
    assert "ubo.debugShadowMode == 16" in voxel
    assert "phxAmbientNoVisibility(" in voxel


def test_scene_mode_20_skips_visibility_only_on_geometric_top_faces():
    voxel = (ROOT / "shaders" / "voxel.frag").read_text(encoding="utf-8")
    route = (ROOT / "tools" / "water_demo_tour.py").read_text(encoding="utf-8")
    editor = (ROOT / "editor" / "src" / "Application.cpp").read_text(encoding="utf-8")
    game_api = (ROOT / "engine" / "src" / "core" / "GameApiService.cpp").read_text(encoding="utf-8")

    assert "ubo.debugShadowMode == 20" in voxel
    assert "Ng.y > 0.999" in voxel
    assert "phxAmbientNoVisibility(" in voxel
    assert "phxAmbient(" in voxel
    assert "<= 20" in route
    assert "choices=range(21)" in route
    assert "std::clamp(cmd.params[\"mode\"].get<int>(), 0, 20)" in editor
    assert "std::clamp(cmd.params.value(\"mode\", 0), 0, 20)" in game_api


def test_short_visibility_segments_cache_one_chunk_address_without_changing_the_fallback():
    occupancy = (ROOT / "shaders" / "occupancy.glsl").read_text(encoding="utf-8")

    assert "phxCubeOccupancyAtBase" in occupancy
    assert "bool oneChunk" in occupancy
    assert "oneChunk ? phxCubeOccupancyAtBase" in occupancy
    assert ": phxCubeOccupancy(cell, occBox)" in occupancy


def test_water_gpu_profile_splits_surface_output_copy_mesh_and_host_readback():
    header = (ROOT / "engine" / "include" / "core" / "water" / "WaterCoreGpu.h").read_text(encoding="utf-8")
    source = (ROOT / "engine" / "src" / "core" / "water" / "WaterCoreGpu.cpp").read_text(encoding="utf-8")
    manager = (ROOT / "engine" / "src" / "core" / "water" / "WaterCoreManager.cpp").read_text(encoding="utf-8")

    for label, name in (("TsSurfaceDrawCopy", "surface_draw_copy"),
                        ("TsSurfaceMesh", "surface_mesh"),
                        ("TsSurfaceHostCopy", "surface_host_copy")):
        assert label in header
        assert f'"{name}"' in manager
        assert f"beginStamp(cmd, vol, {label})" in source
        assert f"stamp(cmd, vol, {label})" in source


def test_river_measurement_can_isolate_scatter_lighting_and_horizon_guard_costs():
    api = FakeDebugApi()

    state = configure_river_material(api, scatter="legacy", horizon_guard="off")

    assert api.calls == [("water_render_core", {"scatter": "legacy", "horizon_guard": False})]
    assert state == {"water_scatter": "legacy", "water_horizon_guard": "off"}


class FakeDiagnosticApi:
    def __init__(self):
        self.calls = []

    def debug(self, name, body):
        self.calls.append((name, body))
        if name == "water_av_host_phases":
            return {"frames": 12, "phases": {"ripples.1 surfaceFields (= surf.*)": {"ms_per_frame": 0.4}}}
        if name == "water_ripples":
            return {"enabled": True, "layers": 2, "cells": 99}
        raise AssertionError(name)


def test_river_measurement_collects_existing_deep_ripple_instrumentation():
    api = FakeDiagnosticApi()

    reset_river_diagnostics(api)
    result = collect_river_diagnostics(api)

    assert api.calls == [
        ("water_av_host_phases", {"reset": True}),
        ("water_av_host_phases", {}),
        ("water_ripples", {"shape": False}),
    ]
    assert result["host_phases"]["frames"] == 12
    assert result["ripple_stats"]["layers"] == 2


def test_route_summary_preserves_resolved_gpu_scope_statistics():
    summary = route_summary(FakeApi())

    assert summary["gpu_frames_resolved"] == 2
    assert summary["gpu_frames_pending"] == 1
    assert summary["gpu_phases"]["GPU Frame"]["median_ms"] == 9.0
    assert summary["gpu_phases"]["GPU Particles"]["median_ms"] == 3.0


def test_route_summary_preserves_raw_gpu_scope_intervals_for_cross_queue_attribution():
    summary = route_summary(FakeApi())

    assert summary["gpu_timeline"] == [
        {"row": 1, "scopes": [
            ["GPU Frame", 1000, 2000],
            ["GPU Particles", 1200, 1600],
        ]},
    ]


def test_water_graphics_correlation_names_exact_overlaps_for_each_long_water_call():
    route = {"gpu_timeline": [
        {"row": 0, "scopes": [
            ["GPU Frame", 100, 300],
            ["GI Probes/Dispatch", 100, 200],
            ["Scene Pass", 220, 300],
        ]},
        {"row": 1, "scopes": [
            ["GPU Frame", 320, 420],
            ["GI Probes/Dispatch", 320, 400],
        ]},
    ]}
    calls = [
        {"call_id": 1, "device_ms": 3.0, "device_start_tick": 90, "device_end_tick": 120},
        {"call_id": 2, "device_ms": 10.0, "device_start_tick": 150, "device_end_tick": 250},
        {"call_id": 3, "device_ms": 12.0, "device_start_tick": 330, "device_end_tick": 390},
    ]

    joined = correlate_water_graphics(route, calls, limit=2)

    assert [row["call_id"] for row in joined["worst_device_calls"]] == [3, 2]
    assert joined["worst_device_calls"][0]["scope_overlap_ms"][:2] == [
        [12.0, "GPU Frame"],
        [12.0, "GI Probes/Dispatch"],
    ]
    assert joined["worst_device_calls"][1]["scope_overlap_ms"][:3] == [
        [10.0, "GPU Frame"],
        [5.0, "GI Probes/Dispatch"],
        [3.0, "Scene Pass"],
    ]


def test_water_graphics_correlation_attributes_the_queue_delay_before_device_execution():
    route = {"gpu_timeline": [
        {"row": 0, "scopes": [
            ["GPU Frame", 100, 300],
            ["GI Probes/Dispatch", 100, 200],
            ["Scene Pass", 220, 300],
        ]},
        {"row": 1, "scopes": [
            ["GPU Frame", 320, 420],
            ["GI Probes/Dispatch", 320, 400],
        ]},
    ]}
    calls = [
        {"call_id": 1, "device_ms": 10.0, "device_start_tick": 250, "device_end_tick": 350,
         "queue_calibrated": True, "queue_before_device_calibrated_ms": 15.0},
        {"call_id": 2, "device_ms": 4.0, "device_start_tick": 400, "device_end_tick": 440,
         "queue_calibrated": True, "queue_before_device_calibrated_ms": 8.0},
    ]

    joined = correlate_water_graphics(route, calls, limit=2)

    assert joined["water_calls_with_calibrated_queue_interval"] == 2
    assert joined["worst_queued_calls"] == [
        {
            "call_id": 1, "queue_ms": 15.0, "inferred_submit_tick": 100,
            "device_start_tick": 250, "outside_gpu_frame_ms": 0.0,
            "scope_overlap_ms": [[15.0, "GPU Frame"], [10.0, "GI Probes/Dispatch"], [3.0, "Scene Pass"]],
            "submit_scopes": ["GPU Frame", "GI Probes/Dispatch"],
            "device_start_scopes": ["GPU Frame", "Scene Pass"],
        },
        {
            "call_id": 2, "queue_ms": 8.0, "inferred_submit_tick": 320,
            "device_start_tick": 400, "outside_gpu_frame_ms": 0.0,
            "scope_overlap_ms": [[8.0, "GPU Frame"], [8.0, "GI Probes/Dispatch"]],
            "submit_scopes": ["GPU Frame", "GI Probes/Dispatch"],
            "device_start_scopes": ["GPU Frame"],
        },
    ]
    assert joined["queue_stall_attribution"] == [
        {"graphics_pass": "GI Probes", "samples": 2, "dominant_samples": 2, "queue_overlap_ms": 18.0},
        {"graphics_pass": "Scene Pass", "samples": 1, "dominant_samples": 0, "queue_overlap_ms": 3.0},
    ]
    assert joined["submit_scope_counts"] == [
        {"graphics_pass": "GI Probes", "samples": 2},
    ]
    assert joined["submit_scope_queue_stats"] == [
        {"graphics_pass": "GI Probes", "samples": 2,
         "queue_ms": {"median_ms": 11.5, "p90_ms": 15.0, "p99_ms": 15.0, "max_ms": 15.0}},
    ]


def test_water_graphics_correlation_joins_the_sampled_stage_not_only_the_whole_call():
    route = {"gpu_timeline": [
        {"row": 0, "scopes": [
            ["GPU Frame", 100, 300],
            ["GI Probes/Dispatch", 100, 200],
            ["Scene Pass", 220, 300],
        ]},
        {"row": 1, "scopes": [
            ["GPU Frame", 320, 420],
            ["GI Probes/Dispatch", 320, 400],
        ]},
    ]}
    calls = [
        {"call_id": 1, "device_ms": 3.0, "device_start_tick": 90, "device_end_tick": 120,
         "sampled_stage": "sweeps", "stage_ms": {"sweeps": 1.0},
         "sampled_stage_start_tick": 105, "sampled_stage_end_tick": 115},
        {"call_id": 2, "device_ms": 10.0, "device_start_tick": 150, "device_end_tick": 250,
         "sampled_stage": "sweeps", "stage_ms": {"sweeps": 6.0},
         "sampled_stage_start_tick": 150, "sampled_stage_end_tick": 200},
        {"call_id": 3, "device_ms": 4.0, "device_start_tick": 220, "device_end_tick": 260,
         "sampled_stage": "surface", "stage_ms": {"surface": 2.0},
         "sampled_stage_start_tick": 220, "sampled_stage_end_tick": 240},
        {"call_id": 4, "device_ms": 12.0, "device_start_tick": 320, "device_end_tick": 400,
         "sampled_stage": "surface", "stage_ms": {"surface": 8.0},
         "sampled_stage_start_tick": 320, "sampled_stage_end_tick": 400},
    ]

    joined = correlate_water_graphics(route, calls, limit=4)

    assert [(row["call_id"], row["sampled_stage"]) for row in joined["worst_sampled_stage_calls"][:2]] == [
        (2, "sweeps"), (4, "surface"),
    ]
    assert joined["worst_sampled_stage_calls"][0]["stage_inflation_ratio"] == 1.714
    assert joined["worst_sampled_stage_calls"][0]["scope_overlap_ms"][:2] == [
        [6.0, "GPU Frame"], [6.0, "GI Probes/Dispatch"],
    ]
    assert joined["sampled_stage_stall_attribution"][0] == {
        "graphics_pass": "GI Probes", "samples": 3, "inflated_samples": 2,
        "sampled_excess_ms": 5.5, "overlap_ms": 15.0,
        "stages": ["surface", "sweeps"],
    }


def test_route_summary_joins_each_worst_frame_to_the_collected_water_call():
    summary = route_summary(FakeApi())

    assert summary["worst_frames"][0]["water_call"] == {
        "call_id": 43,
        "device_ms": 6.0,
        "ticks": 1,
    }


def test_route_summary_keeps_the_gpu_scopes_on_the_same_worst_frame_row():
    summary = route_summary(FakeApi())

    row = next(frame for frame in summary["worst_frames"] if frame["row"] == 1)
    assert row["gpu_frame_ms"] == 10.0
    assert row["top_gpu_scopes"] == [[10.0, "GPU Frame"], [4.0, "GPU Particles"]]


def test_route_summary_reports_the_exact_row_of_each_phase_maximum():
    summary = route_summary(FakeApi())

    assert summary["phase_worst_rows"]["Water GPU Collected/Device"] == {
        "row": 2,
        "phase_ms": 6.0,
        "frame_ms": 16.0,
    }


def test_route_summary_splits_frame_cost_by_collected_water_tick_count():
    summary = route_summary(FakeApi())

    assert summary["water_tick_frame_groups"]["1"] == {
        "samples": 2,
        "median_ms": 14.0,
        "p90_ms": 16.0,
        "p99_ms": 16.0,
        "max_ms": 16.0,
    }
    assert summary["water_tick_frame_groups"]["2"]["max_ms"] == 14.0


def test_route_summary_keeps_temporal_buckets_instead_of_averaging_the_whole_route():
    summary = route_summary(FakeApi())

    assert summary["time_windows"]["0-2s"]["frames"] == 3
    assert summary["time_windows"]["0-2s"]["frame_ms"]["median_ms"] == 14.0
    assert summary["time_windows"]["0-2s"]["water_ticks"] == {"1": 2, "2": 1}


def test_capture_free_river_route_keeps_the_same_drop_timing_without_a_recorder():
    events = []
    now = [100.0]

    def sleep(seconds):
        events.append(("sleep", seconds))
        now[0] += seconds

    def dropped():
        events.append(("drop", now[0]))

    run_river_route(14.0, dropped, recorder=None, sleep=sleep, clock=lambda: now[0])

    assert events == [("sleep", 2.0), ("drop", 102.0), ("sleep", 12.0)]


def test_water_call_summary_keeps_device_queue_and_rotating_stage_measurements():
    summary = water_call_summary({"rows": [
        {"call_id": 10, "ticks": 1, "device_ms": 3.0, "submit_to_signal_ms": 18.0, "wait_ms": 8.0,
         "queue_calibrated": True, "queue_before_device_calibrated_ms": 13.0, "calibration_max_deviation_ms": 0.02,
         "surface_copied_entries": [100, 100, 100], "surface_list_entries": [80, 0, 2],
         "surface_copied_bytes": 12800, "surface_list_bytes": 2688,
         "in_flight_ms": 9.0,
         "graphics_wait_value": 12, "graphics_counter_at_submit": 12,
         "water_ready_value": 20, "water_counter_at_collect": 19, "fence_ready_at_collect": False,
         "stage_ms": {"sweeps": 1.0}},
        {"call_id": 11, "ticks": 3, "device_ms": 5.0, "submit_to_signal_ms": 22.0, "wait_ms": 10.0,
         "queue_calibrated": True, "queue_before_device_calibrated_ms": 15.0, "calibration_max_deviation_ms": 0.03,
         "surface_copied_entries": [100, 100, 100], "surface_list_entries": [80, 0, 2],
         "surface_copied_bytes": 12800, "surface_list_bytes": 2688,
         "in_flight_ms": 11.0,
         "graphics_wait_value": 13, "graphics_counter_at_submit": 12,
         "water_ready_value": 21, "water_counter_at_collect": 21, "fence_ready_at_collect": True,
         "stage_ms": {"surface copy": 0.5}},
        {"call_id": 12, "ticks": 3, "device_ms": 4.0, "submit_to_signal_ms": 20.0, "wait_ms": 9.0,
         "queue_calibrated": True, "queue_before_device_calibrated_ms": 14.0, "calibration_max_deviation_ms": 0.01,
         "surface_copied_entries": [100, 100, 100], "surface_list_entries": [80, 0, 2],
         "surface_copied_bytes": 12800, "surface_list_bytes": 2688,
         "in_flight_ms": 10.0,
         "stage_ms": {"sweeps": 2.0}},
    ]})

    assert summary["calls"] == 3
    assert summary["ticks_total"] == 7
    assert summary["tick_histogram"] == {"1": 1, "3": 2}
    assert summary["phases"]["device_ms"]["median_ms"] == 4.0
    assert summary["phases"]["in_flight_ms"]["median_ms"] == 10.0
    assert summary["phases"]["queue_before_device_ms"]["median_ms"] == 14.0
    assert summary["phases"]["queue_before_device_inferred_ms"]["median_ms"] == 16.0
    assert summary["phases"]["calibration_max_deviation_ms"]["max_ms"] == 0.03
    assert summary["surface_lists"] == {
        "samples": 3,
        "median_copied_entries": [100, 100, 100],
        "median_list_entries": [80, 0, 2],
        "median_copied_bytes": 12800,
        "median_list_bytes": 2688,
        "median_efficiency": 0.21,
    }
    assert summary["stages"]["sweeps"]["samples"] == 2
    assert summary["stages"]["sweeps"]["median_ms"] == 1.5
    assert summary["sync"] == {
        "calls_with_graphics_wait": 2,
        "graphics_wait_pending_at_submit": 1,
        "water_pending_at_collect": 1,
        "fence_ready_at_collect": 1,
    }
    assert summary["worst_calls"]["device_ms"][0]["call_id"] == 11
    assert summary["worst_calls"]["device_ms"][0]["stage_ms"] == {"surface copy": 0.5}


def test_ripple_gpu_profile_uses_sampled_observation_only_timestamps():
    header = (ROOT / "engine" / "include" / "core" / "water" / "RippleGpu.h").read_text(encoding="utf-8")
    source = (ROOT / "engine" / "src" / "core" / "water" / "RippleGpu.cpp").read_text(encoding="utf-8")
    application = (ROOT / "editor" / "src" / "Application.cpp").read_text(encoding="utf-8")

    assert "kStageSamplePeriod" in header
    assert "m_stageQueries" in header
    assert "vkCmdWriteTimestamp" in source
    assert "Ripple GPU Sample/Whole" in application
    assert "Ripple GPU Sample/Propagation" in application
    assert "Ripple GPU Sample/Slope Limit" in application
    assert "Ripple GPU Sample/Readback" in application


def test_ripple_limiter_splits_the_exact_sixteen_passes_into_smaller_halos():
    shader = (ROOT / "shaders" / "wc_ripple_limit.comp").read_text(encoding="utf-8")
    source = (ROOT / "engine" / "src" / "core" / "water" / "RippleGpu.cpp").read_text(encoding="utf-8")

    assert "const int T = 16, H = 8, S = 32, PASSES = 8;" in shader
    assert "for (int chunk = 0; chunk < 2; ++chunk)" in source


def test_moving_solid_upload_profile_separates_cpu_preparation_from_deferred_gpu_copy():
    source = (ROOT / "engine" / "src" / "core" / "water" / "WaterCoreGpu.cpp").read_text(encoding="utf-8")

    for phase in (
        "solids.4a sync settle",
        "solids.4b active scan",
        "solids.4c low scan",
        "solids.4d host allocation",
        "solids.4e host box write",
        "solids.4f pending state",
        "solids.4g wake columns",
        "solids.4h sync flush",
    ):
        assert phase in source


def test_pressure_window_descriptors_are_bound_for_every_fixed_slot_before_contact():
    application = (ROOT / "editor" / "src" / "Application.cpp").read_text(encoding="utf-8")

    assert "slot < GpuParticlePhysics::PRESSURE_FRAME_SLOTS" in application
    assert "pressureWindowTargets(slot)" in application
    assert "pressureWindowTargetsSet(slot)" in application
