#!/usr/bin/env python3
"""Private KOTOR module analysis and Phyxel grid-8 walkmesh conversion.

This tool reads a user's own Knights of the Old Republic installation.  It
never writes extracted resources into the Phyxel repository unless the caller
explicitly overrides the safety check.  The generated manifest and voxel
templates are derived from copyrighted game data and are for local use only.

The first pipeline stage deliberately uses room walkmeshes rather than the
render meshes.  Walkmeshes preserve the authored scale, topology, walls, and
traversable surfaces while leaving the visible voxel treatment to Phyxel.

Run with the optional pinned dependency environment:

    uv run --with-requirements tools/kotor/kotor_requirements.txt \
      python tools/kotor/kotor_import.py <kotor-install-dir> --output <kotor-private-dir>/endar_spire
"""

from __future__ import annotations

import argparse
from collections import deque
import hashlib
import json
import math
import os
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Collection, Iterable, Mapping, Sequence


TOOL_VERSION = 96
# Room-template conversion is independently versioned so dialogue/action-only
# importer releases can reuse derivative geometry whose source/layout hashes are
# unchanged. Bump this only when walkmesh/render-shell conversion changes.
TEMPLATE_CACHE_VERSION = 89
VOXELS_PER_METRE = 8
VOXEL_SIZE_METRES = 1.0 / VOXELS_PER_METRE
DEFAULT_MODULES = ("end_m01aa", "end_m01ab")
DEFAULT_VERTICAL_OFFSET_METRES = 32.0
ENCOUNTER_ACTIVATION_MARGIN_METRES = 10.0
SHIP_CEILING_CLEARANCE_CELLS = 24  # 3 m floor-to-ceiling on the grid-8 world
SHIP_PANEL_PERIOD_CELLS = 32       # one original light panel every 4 m
SHIP_FLOOR_SEAM_CELLS = 8          # metre-wide deck-plate rhythm
SHIP_CEILING_BEAM_PERIOD_CELLS = 48  # two-cell rib every 6 m
SHIP_HAZARD_PERIOD_CELLS = 64        # sparse deck marker every 8 m
SHIP_ALARM_PERIOD_CELLS = 64         # sparse red wall strip every 8 m
SHIP_WALL_RIB_PERIOD_CELLS = 40      # structural wall bay every 5 m
SHIP_WALL_CAP_MIN_RISE_CELLS = 12    # cap only an existing >=1.5 m structural wall
SHIP_CEILING_CLEANUP_MIN_RISE_CELLS = 19  # replace source overhead above 2.25 m
SHIP_CEILING_INFILL_MAX_CELLS = 4096  # 64 m2 at grid-8; never bridge an exterior bay
SHIP_EXPLORATION_CAMERA_DISTANCE_METRES = 4.75
SHIP_EXPLORATION_CAMERA_FOV_DEGREES = 50.0
SHIP_EXPLORATION_CAMERA_EYE_HEIGHT_METRES = 0.95
SHIP_EXPLORATION_CAMERA_LATERAL_OFFSET_METRES = 0.0
SHIP_EXPLORATION_CAMERA_RECOVERY_METRES_PER_SECOND = 8.0
RENDER_SHELL_HORIZONTAL_NORMAL_CUTOFF = 0.75
RENDER_SHELL_MAX_TRIANGLE_CANDIDATE_CELLS = 100_000
RENDER_SHELL_MAX_TRIANGLES_PER_ROOM = 100_000
RENDER_SHELL_WALKABLE_CLEARANCE_CELLS = 17  # 2.125 m above the deck surface
RENDER_SHELL_WALKABLE_CLEARANCE_RADIUS_CELLS = 1  # conservative raster overlap
ROOM_PORTAL_ANCHOR_RADIUS_CELLS = 12  # 1.5 m; accepts door pivots beside a clear opening
SHIP_ESCAPE_CONSOLE_WIDTH_METRES = 2.5
SHIP_ESCAPE_CONSOLE_DEPTH_METRES = 0.75
SHIP_ESCAPE_CONSOLE_LATERAL_OFFSET_METRES = 3.0
SHIP_ESCAPE_CONSOLE_INTERACT_OFFSET_METRES = 1.5
SHIP_ESCAPE_CONSOLE_INTERACT_LATERAL_METRES = 0.0
SHIP_ESCAPE_CONSOLE_INTERACT_HALF_EXTENT_METRES = 0.75
SHIP_ESCAPE_HATCH_WIDTH_METRES = 3.0
SHIP_ESCAPE_HATCH_FRONT_OFFSET_METRES = 0.25
SHIP_ESCAPE_SEAT_REAR_OFFSET_METRES = 2.25
SHIP_ESCAPE_SEAT_SURFACE_HEIGHT_METRES = 0.875

# The checked-in clip metadata declares a 0.606383 hit fraction. The former
# coarse micro-voxel blade overlapped the target at 0.323, but that tolerance
# was an artifact of its 1/9 m cells. With the production fine-grid blade, live
# transformed voxel/bone AABBs first overlap the target's forearm at about 0.05.
# Drive the story consequence from the geometry that is actually shipped.
CONFRONTATION_ATTACK_DELAY_SECONDS = 1.35
CONFRONTATION_ATTACK_DURATION_SECONDS = 0.94
CONFRONTATION_ATTACK_HIT_FRACTION = 0.05
CONFRONTATION_ANTAGONIST_RECOVERY_DELAY_SECONDS = (
    CONFRONTATION_ATTACK_DELAY_SECONDS + CONFRONTATION_ATTACK_DURATION_SECONDS + 0.1
)
CONFRONTATION_ANTAGONIST_RECOVERY_CLIP = "idle"
# Keep the actors inside the 1.7 m authored weapon reach while preserving a
# readable gap between their controller centres.  At 0.50 m the measured blade
# hit was real, but the two roughly 0.52 m-wide bodies visibly interpenetrated.
# Live held-item/bone bounds retain head contact at this 0.72 m mark.  The old
# 2.2 m mark produced a correctly timed swing that crossed empty air.
CONFRONTATION_STRIKE_DISTANCE_METRES = 0.72
CONFRONTATION_IMPACT_DELAY_SECONDS = (
    CONFRONTATION_ATTACK_DELAY_SECONDS
    + CONFRONTATION_ATTACK_DURATION_SECONDS * CONFRONTATION_ATTACK_HIT_FRACTION
)
CONFRONTATION_DEATH_DELAY_SECONDS = CONFRONTATION_IMPACT_DELAY_SECONDS
# The packaged humanoid death_back clip is 4.6 seconds. Keep its terminal
# ground pose visible for a full second before cleanup; the previous 4.7-second
# window technically completed the clip but exposed the held frame for only
# about 0.1 seconds.
CONFRONTATION_DEATH_CLIP_SECONDS = 4.6
CONFRONTATION_DEATH_HOLD_SECONDS = 1.0
CONFRONTATION_REMOVE_COMPANION_DELAY_SECONDS = (
    CONFRONTATION_DEATH_DELAY_SECONDS
    + CONFRONTATION_DEATH_CLIP_SECONDS
    + CONFRONTATION_DEATH_HOLD_SECONDS
)
CONFRONTATION_REMOVE_ANTAGONIST_DELAY_SECONDS = (
    CONFRONTATION_REMOVE_COMPANION_DELAY_SECONDS + 0.3
)
CONFRONTATION_RELEASE_CAMERA_DELAY_SECONDS = (
    CONFRONTATION_REMOVE_ANTAGONIST_DELAY_SECONDS + 0.1
)


def template_cache_version(manifest: dict) -> object:
    """Read the split cache version, migrating the last monolithic manifest."""
    return manifest.get("template_cache_version", manifest.get("tool_version"))


# Source placeable records contribute positions/bearings only. The referenced
# Phyxel templates are original checked-in voxel assets, never extracted models.
ORIGINAL_PROP_RULES: tuple[tuple[str, frozenset[str], int], ...] = (
    ("ship_supply_crate", frozenset({
        "footlker001", "footlker003", "metalbox001", "backpack001",
    }), 6),
    ("ship_debris_pile", frozenset({"partpile001"}), 2),
    ("ship_broken_bulkhead_debris", frozenset({"plc_brokndrd"}), 4),
    ("ship_wall_terminal", frozenset({
        "end_comp02", "comppnl002", "plc_comppnl",
    }), 4),
    ("ship_jumpseat", frozenset({"plc_chair2"}), 4),
    ("ship_scorch_plate", frozenset({
        "rsldcrps001", "plc_rsldcrps", "plc_ssldcrps",
    }), 10),
    ("ship_power_conduit", frozenset({"plc_pwrcond"}), 3),
    ("ship_breach_frame", frozenset({"end_explosion"}), 1),
    # Coarse command-station anchors contribute only transform data. The asset
    # is an original Phyxel design and deliberately does not inspect the source
    # model or its dimensions/materials.
    ("ship_command_station", frozenset({"plc_ends"}), 2),
)

Vec3 = tuple[float, float, float]
Cell = tuple[int, int, int]


def _rgba(r: float, g: float, b: float) -> dict[str, float]:
    return {"r": r, "g": g, "b": b, "a": 1.0}


def _stable_style_number(style_key: str) -> int:
    """Return a cross-process deterministic seed for original dressing choices."""

    digest = hashlib.sha256(style_key.encode("utf-8")).digest()
    return int.from_bytes(digest[:8], "big")


def _appearance_box(
    bone: str,
    size: Vec3,
    offset: Vec3,
    color: dict[str, float],
    label: str,
    rotation: Vec3 | None = None,
    shape: str | None = None,
    tip_scale: Vec3 | None = None,
    roughness: float | None = None,
    metallic: float | None = None,
) -> dict[str, object]:
    """Author one original, animation-following character silhouette detail."""

    detail: dict[str, object] = {
        "bone": bone,
        "size": list(size),
        "offset": list(offset),
        "color": color,
        "label": label,
    }
    if rotation is not None:
        detail["rotation"] = list(rotation)
    if shape is not None:
        detail["shape"] = shape
    if tip_scale is not None:
        detail["tipScale"] = list(tip_scale)
    if roughness is not None:
        detail["roughness"] = roughness
    if metallic is not None:
        detail["metallic"] = metallic
    return detail


def _appearance_part(
    size: Vec3,
    offset: Vec3,
    color: dict[str, float],
    label: str,
    roughness: float | None = None,
    metallic: float | None = None,
) -> dict[str, object]:
    part: dict[str, object] = {
        "size": list(size),
        "offset": list(offset),
        "color": color,
        "label": label,
    }
    if roughness is not None:
        part["roughness"] = roughness
    if metallic is not None:
        part["metallic"] = metallic
    return part


def _appearance_cluster(
    bone: str,
    parts: Sequence[dict[str, object]],
    label: str,
    offset: Vec3 = (0.0, 0.0, 0.0),
    rotation: Vec3 | None = None,
    roughness: float | None = None,
    metallic: float | None = None,
) -> dict[str, object]:
    """Author a bounded multi-piece detail under one animated bone group."""

    detail: dict[str, object] = {
        "bone": bone,
        "size": [0.01, 0.01, 0.01],
        "offset": list(offset),
        "color": _rgba(0.0, 0.0, 0.0),
        "label": label,
        "shape": "cluster",
        "parts": list(parts),
    }
    if rotation is not None:
        detail["rotation"] = list(rotation)
    if roughness is not None:
        detail["roughness"] = roughness
    if metallic is not None:
        detail["metallic"] = metallic
    return detail


def ship_crew_appearance(*, companion: bool = False) -> dict[str, object]:
    """Original ship-uniform treatment with an unmistakable local-player read.

    This is authored Phyxel palette/proportion data, not a sampled KOTOR model,
    texture, or costume. The guide retains a cool naval palette, while the local
    player uses a warm flight-suit palette and a high-contrast back identifier.
    Those are the surfaces the attached exploration camera actually sees, so
    the controlled avatar cannot be mistaken for another party NPC.
    """

    torso = _rgba(0.13, 0.22, 0.27) if companion else _rgba(0.30, 0.135, 0.055)
    trim = _rgba(0.32, 0.43, 0.47) if companion else _rgba(0.62, 0.34, 0.10)
    hair = _rgba(0.075, 0.09, 0.085) if companion else _rgba(0.12, 0.075, 0.045)
    utility = _rgba(0.105, 0.135, 0.145) if companion else _rgba(0.115, 0.075, 0.055)
    sleeve = _rgba(0.19, 0.28, 0.32) if companion else _rgba(0.24, 0.12, 0.065)
    boot = _rgba(0.055, 0.075, 0.10)
    pouch_side = 0.19 if companion else -0.19
    return {
        "morphology": "humanoid",
        "skinColor": _rgba(0.72 if companion else 0.78, 0.53 if companion else 0.58, 0.42 if companion else 0.46),
        "torsoColor": torso,
        "armColor": sleeve,
        "legColor": _rgba(0.075, 0.10, 0.13),
        "defaultColor": _rgba(0.46, 0.51, 0.53),
        "roughness": 0.78,
        "metallic": 0.0,
        # A slightly longer-legged, compact-torso profile reads as a person in
        # the follow camera rather than the default diagnostic-box humanoid.
        "bulkScale": 0.96 if companion else 0.90,
        # Keep the generated diagnostic head inside a smaller authored tapered
        # skin shell. This replaces the square silhouette without changing the
        # controller or skeleton used by animation and combat.
        "headScale": 0.78,
        "armLengthScale": 0.99,
        "legLengthScale": 1.04,
        "torsoLengthScale": 0.96,
        "shoulderWidthScale": 0.97,
        "bellyScale": 0.92,
        # Rotated hair, crossed harnesses, and one side-specific utility pouch
        # break the diagnostic-box symmetry while retaining an unarmored crew read.
        "attachments": [
            _appearance_box(
                "Spine2", (0.34, 0.36, 0.20), (0.0, 0.045, 0.0),
                torso, "crew_tunic_shell", None,
                "faceted", (1.12, 1.0, 0.88),
                0.90, 0.0,
            ),
            _appearance_cluster(
                "Spine2",
                (
                    _appearance_part(
                        (0.24, 0.24, 0.045), (0.0, 0.075, 0.055),
                        torso, "crew_chest_panel", 0.88, 0.0,
                    ),
                    _appearance_part(
                        (0.27, 0.040, 0.040), (0.0, 0.185, 0.055),
                        trim, "crew_chest_yoke", 0.34, 0.58,
                    ),
                    _appearance_part(
                        (0.020, 0.23, 0.025), (0.0, 0.060, 0.090),
                        utility, "crew_chest_seam", 0.46, 0.32,
                    ),
                    _appearance_part(
                        (0.055, 0.040, 0.025), (-0.075, 0.125, 0.090),
                        _rgba(0.18, 0.42, 0.52), "crew_service_tab", 0.30, 0.22,
                    ),
                ),
                "crew_uniform_chest",
            ),
            _appearance_cluster(
                "Spine2",
                (
                    _appearance_part(
                        (0.245, 0.24, 0.045), (0.0, 0.075, -0.055),
                        _rgba(0.105, 0.17 if companion else 0.15,
                              0.21 if companion else 0.19),
                        "crew_back_panel", 0.88, 0.0,
                    ),
                    _appearance_part(
                        (0.27, 0.040, 0.040), (0.0, 0.185, -0.055),
                        trim, "crew_back_yoke", 0.34, 0.58,
                    ),
                    _appearance_part(
                        (0.020, 0.23, 0.025), (0.0, 0.060, -0.090),
                        utility, "crew_back_seam", 0.46, 0.32,
                    ),
                ),
                "crew_uniform_back",
            ),
            _appearance_box(
                "Neck", (0.21, 0.045, 0.145), (0.0, -0.020, -0.045),
                trim, "crew_collar", None, None, None, 0.34, 0.58,
            ),
            _appearance_box(
                "Head", (0.225, 0.270, 0.210), (0.0, 0.015, 0.020),
                _rgba(
                    0.72 if companion else 0.78,
                    0.53 if companion else 0.58,
                    0.42 if companion else 0.46,
                ),
                "crew_head_shell", None,
                "rounded", None,
                0.68, 0.0,
            ),
            _appearance_box(
                "Head", (0.215, 0.085, 0.215), (0.0, 0.135, -0.040),
                hair, "crew_hair_crown", (-8.0, 0.0, 0.0),
                "tapered", (0.54, 1.0, 0.64),
                0.94, 0.0,
            ),
            _appearance_box(
                "Head", (0.090, 0.140, 0.045),
                ((-0.060 if companion else 0.060), 0.055, 0.095),
                hair, "crew_hair_sweep",
                (12.0, 0.0, -16.0 if companion else 16.0),
                "tapered", (0.44, 1.0, 0.54),
                0.94, 0.0,
            ),
            _appearance_box(
                "Spine2", (0.045, 0.34, 0.040), (-0.070, 0.02, 0.074),
                trim, "crew_left_harness", (0.0, 0.0, -23.0),
                None, None, 0.44, 0.46,
            ),
            _appearance_box(
                "Spine2", (0.045, 0.34, 0.040), (0.070, 0.02, 0.074),
                trim, "crew_right_harness", (0.0, 0.0, 23.0),
                None, None, 0.44, 0.46,
            ),
            _appearance_cluster(
                "Hips",
                (
                    _appearance_part(
                        (0.30, 0.065, 0.22), (0.0, 0.055, 0.0),
                        utility, "crew_belt", 0.68, 0.10,
                    ),
                    _appearance_part(
                        (0.055, 0.060, 0.025), (0.0, 0.055, -0.122),
                        trim, "crew_belt_buckle", 0.26, 0.72,
                    ),
                    _appearance_part(
                        (0.085, 0.13, 0.08), (pouch_side, 0.0, 0.075),
                        utility, "crew_utility_pouch", 0.76, 0.02,
                    ),
                    _appearance_part(
                        (0.065, 0.025, 0.085), (pouch_side, 0.065, 0.075),
                        trim, "crew_pouch_latch", 0.30, 0.64,
                    ),
                ),
                "crew_utility_belt",
                rotation=(0.0, 0.0, -4.0 if companion else 4.0),
            ),
            _appearance_cluster(
                "Hips",
                (
                    _appearance_part(
                        (0.18, 0.12, 0.025), (0.0, -0.060, 0.125),
                        torso, "crew_front_tunic_hem", 0.90, 0.0,
                    ),
                    _appearance_part(
                        (0.21, 0.11, 0.025), (0.0, -0.055, -0.120),
                        utility, "crew_back_tunic_hem", 0.86, 0.0,
                    ),
                ),
                "crew_tunic_hem",
            ),
            _appearance_box(
                "LeftArm", (0.145, 0.26, 0.145), (0.0, -0.015, 0.0),
                sleeve, "crew_left_upper_sleeve", None,
                "capsule", None, 0.86, 0.0,
            ),
            _appearance_box(
                "RightArm", (0.145, 0.26, 0.145), (0.0, -0.015, 0.0),
                sleeve, "crew_right_upper_sleeve", None,
                "capsule", None, 0.86, 0.0,
            ),
            _appearance_box(
                "LeftForeArm", (0.130, 0.25, 0.130), (0.0, -0.010, 0.0),
                sleeve, "crew_left_lower_sleeve", None,
                "capsule", None, 0.86, 0.0,
            ),
            _appearance_box(
                "RightForeArm", (0.130, 0.25, 0.130), (0.0, -0.010, 0.0),
                sleeve, "crew_right_lower_sleeve", None,
                "capsule", None, 0.86, 0.0,
            ),
            _appearance_box(
                "LeftUpLeg", (0.170, 0.34, 0.170), (0.0, -0.020, 0.0),
                _rgba(0.075, 0.10, 0.13), "crew_left_trouser", None,
                "capsule", None, 0.88, 0.0,
            ),
            _appearance_box(
                "RightUpLeg", (0.170, 0.34, 0.170), (0.0, -0.020, 0.0),
                _rgba(0.075, 0.10, 0.13), "crew_right_trouser", None,
                "capsule", None, 0.88, 0.0,
            ),
            _appearance_box(
                "LeftLeg", (0.150, 0.34, 0.160), (0.0, -0.020, 0.0),
                boot, "crew_left_boot", None,
                "capsule", None, 0.66, 0.04,
            ),
            _appearance_box(
                "RightLeg", (0.150, 0.34, 0.160), (0.0, -0.020, 0.0),
                boot, "crew_right_boot", None,
                "capsule", None, 0.66, 0.04,
            ),
            _appearance_box(
                "LeftForeArm", (0.13, 0.13, 0.13), (0.0, -0.045, 0.0),
                trim, "crew_left_cuff", None,
                "tapered", (0.82, 1.0, 0.82),
                0.40, 0.50,
            ),
            _appearance_box(
                "RightForeArm", (0.13, 0.13, 0.13), (0.0, -0.045, 0.0),
                trim, "crew_right_cuff", None,
                "tapered", (0.82, 1.0, 0.82),
                0.40, 0.50,
            ),
            _appearance_box(
                "LeftLeg", (0.15, 0.16, 0.15), (0.0, -0.10, 0.0),
                boot, "crew_left_boot_top", None,
                "tapered", (0.80, 1.0, 0.86),
                0.64, 0.04,
            ),
            _appearance_box(
                "RightLeg", (0.15, 0.16, 0.15), (0.0, -0.10, 0.0),
                boot, "crew_right_boot_top", None,
                "tapered", (0.80, 1.0, 0.86),
                0.64, 0.04,
            ),
            *([] if companion else [
                _appearance_cluster(
                    "Spine2",
                    (
                        _appearance_part(
                            (0.205, 0.055, 0.028), (0.0, 0.145, -0.128),
                            _rgba(0.82, 0.47, 0.12),
                            "player_back_yoke", 0.34, 0.42,
                        ),
                        _appearance_part(
                            (0.052, 0.225, 0.030), (0.0, 0.035, -0.130),
                            _rgba(0.08, 0.46, 0.62),
                            "player_back_spine", 0.28, 0.34,
                        ),
                        _appearance_part(
                            (0.075, 0.045, 0.032), (-0.080, 0.050, -0.132),
                            _rgba(0.88, 0.64, 0.20),
                            "player_back_rank_tab", 0.30, 0.40,
                        ),
                    ),
                    "player_back_identifier",
                ),
            ]),
            _appearance_cluster(
                "Head",
                (
                    _appearance_part(
                        (0.034, 0.018, 0.012), (-0.052, 0.060, 0.124),
                        hair, "crew_left_eye",
                    ),
                    _appearance_part(
                        (0.034, 0.018, 0.012), (0.052, 0.060, 0.124),
                        hair, "crew_right_eye",
                    ),
                    _appearance_part(
                        (0.043, 0.011, 0.011), (-0.052, 0.090, 0.122),
                        hair, "crew_left_brow",
                    ),
                    _appearance_part(
                        (0.043, 0.011, 0.011), (0.052, 0.090, 0.122),
                        hair, "crew_right_brow",
                    ),
                    _appearance_part(
                        (0.024, 0.052, 0.020), (0.0, 0.004, 0.132),
                        _rgba(0.55, 0.35, 0.27), "crew_nose",
                    ),
                    _appearance_part(
                        (0.052, 0.012, 0.012), (0.0, -0.050, 0.126),
                        _rgba(0.30, 0.12, 0.11), "crew_mouth",
                    ),
                ),
                "crew_face",
                roughness=0.68,
                metallic=0.0,
            ),
        ],
        # Shared bounded foot geometry comes from the engine character-part
        # registry. The per-instance material keeps crew palette ownership in
        # this original study definition without duplicating the geometry.
        "partRefs": [
            {
                "id": "humanoid_soft_boots",
                "material": {
                    "color": boot,
                    "roughness": 0.66,
                    "metallic": 0.04,
                },
            },
        ],
    }


def boarder_appearance() -> dict[str, object]:
    """Original dark armored silhouette shared by the hostile boarding force."""

    armor = _rgba(0.27, 0.055, 0.06)
    armor_dark = _rgba(0.085, 0.095, 0.11)
    visor = _rgba(0.52, 0.10, 0.075)
    return {
        "morphology": "humanoid",
        # Hands remain dark gloves; the declarative head details below now form
        # a separate sealed helmet shell and visor around the base head region.
        "skinColor": armor_dark,
        "torsoColor": armor,
        "armColor": _rgba(0.095, 0.105, 0.12),
        "legColor": _rgba(0.045, 0.05, 0.065),
        "defaultColor": _rgba(0.38, 0.11, 0.10),
        "roughness": 0.38,
        "metallic": 0.58,
        "bulkScale": 1.08,
        "headScale": 0.96,
        "shoulderWidthScale": 1.12,
        "attachments": [
            _appearance_box(
                "Head", (0.30, 0.30, 0.29), (0.0, 0.12, 0.0),
                armor_dark, "boarder_helmet", None,
                "faceted", (0.72, 1.0, 0.78),
            ),
            _appearance_cluster(
                "Head",
                (
                    _appearance_part(
                        (0.255, 0.065, 0.035), (0.0, 0.14, 0.265),
                        visor, "boarder_visor",
                    ),
                    _appearance_part(
                        (0.30, 0.045, 0.045), (0.0, 0.205, 0.235),
                        armor_dark, "boarder_visor_brow",
                    ),
                    _appearance_part(
                        (0.075, 0.12, 0.050), (-0.115, 0.025, 0.235),
                        armor, "boarder_left_cheek",
                    ),
                    _appearance_part(
                        (0.075, 0.12, 0.050), (0.115, 0.025, 0.235),
                        armor, "boarder_right_cheek",
                    ),
                    _appearance_part(
                        (0.16, 0.060, 0.055), (0.0, -0.070, 0.245),
                        armor_dark, "boarder_chin_guard",
                    ),
                ),
                "boarder_helmet_face",
            ),
            _appearance_box(
                "Spine2", (0.36, 0.31, 0.075), (0.0, 0.065, 0.195),
                armor, "boarder_chest_plate", None,
                "faceted", (1.18, 1.0, 0.92),
            ),
            _appearance_cluster(
                "Spine2",
                (
                    _appearance_part(
                        (0.055, 0.25, 0.035), (0.0, 0.065, 0.245),
                        armor_dark, "boarder_sternum_ridge",
                    ),
                    _appearance_part(
                        (0.12, 0.075, 0.040), (-0.17, 0.155, 0.235),
                        armor_dark, "boarder_left_chest_facet",
                    ),
                    _appearance_part(
                        (0.12, 0.075, 0.040), (0.17, 0.155, 0.235),
                        armor_dark, "boarder_right_chest_facet",
                    ),
                    _appearance_part(
                        (0.28, 0.070, 0.040), (0.0, -0.085, 0.225),
                        armor_dark, "boarder_lower_chest_facet",
                    ),
                ),
                "boarder_chest_facets",
            ),
            _appearance_box(
                "Spine1", (0.28, 0.24, 0.18), (0.0, -0.015, 0.015),
                armor_dark, "boarder_abdomen_shell", None,
                "faceted", (1.05, 1.0, 0.92),
                0.42, 0.54,
            ),
            _appearance_box(
                "Spine2", (0.17, 0.12, 0.23), (-0.245, 0.105, 0.10),
                armor_dark, "boarder_left_pauldron", (0.0, 0.0, -8.0),
            ),
            _appearance_box(
                "Spine2", (0.17, 0.12, 0.23), (0.245, 0.105, 0.10),
                armor_dark, "boarder_right_pauldron", (0.0, 0.0, 8.0),
            ),
            _appearance_box(
                "Spine2", (0.27, 0.28, 0.11), (0.0, 0.055, -0.055),
                armor_dark, "boarder_pack",
            ),
            _appearance_box(
                "Spine2", (0.055, 0.36, 0.05), (-0.075, 0.015, 0.238),
                armor_dark, "boarder_left_harness", (0.0, 0.0, -22.0),
            ),
            _appearance_box(
                "Spine2", (0.055, 0.36, 0.05), (0.075, 0.015, 0.238),
                armor_dark, "boarder_right_harness", (0.0, 0.0, 22.0),
            ),
            _appearance_box(
                "Hips", (0.30, 0.10, 0.20), (0.0, 0.055, 0.03),
                armor, "boarder_hip_guard",
            ),
            _appearance_box(
                "RightUpLeg", (0.09, 0.21, 0.08), (0.08, 0.02, 0.02),
                armor_dark, "boarder_holster", (0.0, 0.0, -9.0),
            ),
        ],
    }


def dark_duelist_appearance() -> dict[str, object]:
    """Original high-contrast command-duelist treatment for a story antagonist."""

    appearance = boarder_appearance()
    near_black = _rgba(0.025, 0.035, 0.055)
    hard_black = _rgba(0.012, 0.016, 0.025)
    crimson = _rgba(0.28, 0.025, 0.035)
    visor = _rgba(0.72, 0.055, 0.045)
    appearance.update(
        {
            "skinColor": hard_black,
            "torsoColor": near_black,
            "armColor": near_black,
            "legColor": hard_black,
            "defaultColor": crimson,
            "bulkScale": 1.12,
            "shoulderWidthScale": 1.16,
        }
    )
    for detail in appearance["attachments"]:
        pieces = detail.get("parts", [detail])
        for piece in pieces:
            label = str(piece.get("label", ""))
            if "visor" in label:
                piece["color"] = visor
            elif any(token in label for token in ("plate", "cheek", "hip_guard")):
                piece["color"] = crimson
            else:
                piece["color"] = hard_black
    appearance["attachments"].append(
        _appearance_box(
            "Spine2", (0.32, 0.52, 0.045), (0.0, -0.095, -0.20),
            near_black, "duelist_back_drape", (7.0, 0.0, 0.0),
            "tapered", (0.72, 1.0, 0.82),
        )
    )
    return appearance


def compact_kotor_hud() -> list[dict[str, object]]:
    """Return a restrained exploration HUD for the private KOTOR study.

    The engine default deliberately demonstrates every RPG module.  That makes
    a useful zero-authoring fallback, but its large quest-history panel and
    fantasy currency readout obscure a close third-person interior.  This game
    needs only a compass, player health, the current mission, authored dialogue,
    and a small combat-state banner.
    """

    return [
        {
            "id": "hud_compass",
            "anchor": "TopCenter",
            "offset": [0, 18],
            "size": [360, 42],
            "showBackground": False,
            "visibleWhen": "!combat.inCombat",
            "children": [{
                "type": "compass",
                "id": "compass",
                "bind": "compass.heading",
                "poiBind": "compass.poi",
                "span": 160,
                "size": [350, 32],
            }],
            "autoSize": True,
        },
        {
            "id": "hud_health",
            "anchor": "BottomLeft",
            "offset": [24, -40],
            "size": [250, 30],
            "showBackground": False,
            "visibleWhen": "!dialogue.active",
            "children": [{
                "type": "progressbar",
                "id": "health_bar",
                "label": "HP",
                "bind": "player.health",
                "min": 0,
                "max": 100,
                "value": 100,
                "size": [240, 24],
                "fillColor": [0.72, 0.16, 0.18, 1.0],
                "trackColor": [0.04, 0.05, 0.07, 0.88],
                "borderColor": [0.45, 0.72, 0.80, 1.0],
            }],
            "autoSize": True,
        },
        {
            "id": "hud_objectives",
            "anchor": "TopLeft",
            "offset": [16, 16],
            "size": [260, 100],
            "showBackground": True,
            "visibleWhen": "objectives.activeAny",
            "children": [
                {
                    "type": "label",
                    "id": "obj_title",
                    "text": "MISSION",
                    "scale": 1.1,
                    "size": [240, 20],
                },
                {
                    "type": "repeater",
                    "id": "obj_list",
                    "bind": "objectives.active",
                    "itemSpacing": 2,
                    "size": [240, 0],
                    "item": {
                        "type": "label",
                        "bind": "item.label",
                        "text": "",
                        "scale": 1.0,
                        "size": [240, 20],
                    },
                },
            ],
            "autoSize": True,
            "maxSize": [270, 120],
        },
        {
            "id": "hud_dialogue",
            "modal": True,
            "anchor": "BottomCenter",
            "offset": [0, -20],
            "size": [1000, 190],
            "showBackground": True,
            "visibleWhen": "dialogue.active",
            "children": [
                {
                    "type": "label", "id": "dlg_speaker",
                    "bind": "dialogue.speaker", "text": "", "isTitle": True,
                    "size": [960, 28],
                },
                {
                    "type": "label", "id": "dlg_text",
                    "bind": "dialogue.text", "text": "", "wrapWidth": 960,
                    "size": [960, 56],
                },
                {
                    "type": "repeater", "id": "dlg_choices",
                    "bind": "dialogue.choices", "itemSpacing": 3,
                    "size": [960, 72],
                    "item": {
                        "type": "label", "bind": "item.label", "text": "",
                        "size": [960, 21],
                    },
                },
                {
                    "type": "label", "id": "dlg_hint", "text": "[Enter] Continue",
                    "visibleWhen": "dialogue.waiting", "size": [220, 20],
                },
            ],
            "autoSize": True,
            "maxSize": [1000, 360],
        },
        {
            "id": "hud_combat_banner",
            "anchor": "TopCenter",
            "offset": [0, 12],
            "size": [300, 38],
            "showBackground": True,
            "visibleWhen": "combat.inCombat",
            "children": [{
                "type": "label", "id": "combat_round",
                "bind": "combat.roundText", "text": "COMBAT",
                "scale": 1.1, "size": [280, 22],
            }],
            "autoSize": True,
        },
    ]


@dataclass(frozen=True)
class SurfaceTriangle:
    """A triangle in Phyxel coordinates with its output material."""

    a: Vec3
    b: Vec3
    c: Vec3
    material: str


def kotor_to_phyxel(point: Sequence[float]) -> Vec3:
    """Map KOTOR's Z-up coordinates to Phyxel's Y-up coordinates."""

    return float(point[0]), float(point[2]), float(point[1])


def plan_escape_console(
    source: dict[str, object], *, vertical_offset_metres: float
) -> tuple[dict[str, object], dict[str, dict[str, float]]]:
    """Plan an original console and a clear interaction region from a pod marker.

    The private source record contributes only its centre and cardinalized
    bearing. The original console sits beside the pod opening rather than over
    its centreline; this keeps the boarding path and launch camera clear. The
    interaction region sits 1.5 metres in front of the side console so an
    automation target (and a player) never has to stand inside its collision.
    """

    position = source.get("position_phyxel")
    if not isinstance(position, (list, tuple)) or len(position) != 3:
        raise ValueError("escape-pod source record has no Phyxel position")

    bearing = float(source.get("bearing", 0.0))
    source_quarter = int(round(math.degrees(bearing) / 90.0)) % 4
    # Grid templates face +Z. KOTOR's placeable bearing points into the pod;
    # rotate the console so its face points back into the playable room.
    console_quarter = (source_quarter + 1) % 4
    rotation = console_quarter * 90
    rotated_width = (
        SHIP_ESCAPE_CONSOLE_WIDTH_METRES
        if console_quarter % 2 == 0
        else SHIP_ESCAPE_CONSOLE_DEPTH_METRES
    )
    rotated_depth = (
        SHIP_ESCAPE_CONSOLE_DEPTH_METRES
        if console_quarter % 2 == 0
        else SHIP_ESCAPE_CONSOLE_WIDTH_METRES
    )
    centre_x = float(position[0])
    centre_y = float(position[1]) + vertical_offset_metres
    centre_z = float(position[2])
    base_y = math.ceil(centre_y * VOXELS_PER_METRE) / VOXELS_PER_METRE

    # Local +Z/+X after the switched-world quarter-turn transform.
    front_x, front_z = ((0.0, 1.0), (-1.0, 0.0), (0.0, -1.0), (1.0, 0.0))[
        console_quarter
    ]
    right_x, right_z = ((1.0, 0.0), (0.0, 1.0), (-1.0, 0.0), (0.0, -1.0))[
        console_quarter
    ]

    # Use the camera-left side of the opening. A console centred on the private
    # marker occupied the pod doorway and hid the seated actor from every useful
    # launch angle. This offset is original layout authorship, not source art.
    console_centre_x = centre_x - right_x * SHIP_ESCAPE_CONSOLE_LATERAL_OFFSET_METRES
    console_centre_z = centre_z - right_z * SHIP_ESCAPE_CONSOLE_LATERAL_OFFSET_METRES
    structure = {
        "type": "template",
        "id": "escape_pod_console",
        "template": "ship_escape_console",
        "position": {
            "x": console_centre_x - rotated_width / 2.0,
            "y": base_y,
            "z": console_centre_z - rotated_depth / 2.0,
        },
        "rotation": rotation,
        "snap": False,
    }

    # Stand in front of the relocated console's centre. The source marker can
    # sit over decorative/non-walkable deck geometry; the wider interaction
    # footprint also accommodates the path follower's honest arrival radius.
    interact_x = (
        console_centre_x
        + front_x * SHIP_ESCAPE_CONSOLE_INTERACT_OFFSET_METRES
        - right_x * SHIP_ESCAPE_CONSOLE_INTERACT_LATERAL_METRES
    )
    interact_z = (
        console_centre_z
        + front_z * SHIP_ESCAPE_CONSOLE_INTERACT_OFFSET_METRES
        - right_z * SHIP_ESCAPE_CONSOLE_INTERACT_LATERAL_METRES
    )
    half_extent = SHIP_ESCAPE_CONSOLE_INTERACT_HALF_EXTENT_METRES
    region = {
        "from": {
            "x": interact_x - half_extent,
            "y": base_y - 0.25,
            "z": interact_z - half_extent,
        },
        "to": {
            "x": interact_x + half_extent,
            # Keep the volume around the actor's feet. Definition-driven test
            # clients use the region midpoint as their goal; a tall volume
            # would make that point vertically nearer the console's disconnected
            # top surface than the deck and correctly produce no_path.
            "y": base_y + 1.0,
            "z": interact_z + half_extent,
        },
    }
    return structure, region


def plan_escape_pod_shell(
    source: dict[str, object], *, vertical_offset_metres: float
) -> dict[str, object]:
    """Place an original pod enclosure around the private pod marker.

    The template is centred on the source position, opens in the same direction
    as the launch console, and keeps its entire actor-height approach open.  No
    source model, texture, or pod dimensions are read.
    """

    position = source.get("position_phyxel")
    if not isinstance(position, (list, tuple)) or len(position) != 3:
        raise ValueError("escape-pod source record has no Phyxel position")

    bearing = float(source.get("bearing", 0.0))
    source_quarter = int(round(math.degrees(bearing) / 90.0)) % 4
    console_quarter = (source_quarter + 1) % 4
    centre_x = float(position[0])
    centre_y = float(position[1]) + vertical_offset_metres
    centre_z = float(position[2])
    base_y = math.ceil(centre_y * VOXELS_PER_METRE) / VOXELS_PER_METRE
    return {
        "type": "template",
        "id": "escape_pod_shell",
        "template": "ship_escape_pod_shell",
        "position": {"x": centre_x, "y": base_y, "z": centre_z},
        "rotation": console_quarter * 90,
        "snap": False,
    }


def plan_escape_pod_hatch(
    source: dict[str, object], *, vertical_offset_metres: float
) -> dict[str, object]:
    """Place an original, initially open pressure hatch at the pod entrance.

    The private source contributes only the pod marker position and bearing.
    Hatch dimensions, art, swing, and timing are original Phyxel authorship.
    The template extends along local +X from its hinge, so the placement shifts
    half a hatch-width toward local -X and forward from the shell centre.
    """
    shell = plan_escape_pod_shell(
        source, vertical_offset_metres=vertical_offset_metres,
    )
    rotation = int(shell["rotation"])
    angle = math.radians(rotation)
    right_x, right_z = math.cos(angle), -math.sin(angle)
    front_x, front_z = math.sin(angle), math.cos(angle)
    centre = shell["position"]
    half_width = SHIP_ESCAPE_HATCH_WIDTH_METRES * 0.5
    return {
        "id": "escape_pod_hatch",
        "template": "door_escape_pod_hatch",
        "position": {
            "x": (
                float(centre["x"])
                + front_x * SHIP_ESCAPE_HATCH_FRONT_OFFSET_METRES
                - right_x * half_width
            ),
            "y": float(centre["y"]),
            "z": (
                float(centre["z"])
                + front_z * SHIP_ESCAPE_HATCH_FRONT_OFFSET_METRES
                - right_z * half_width
            ),
        },
        "rotation": rotation,
        "openAngle": 100.0,
        "swingSpeed": 90.0,
        "thickness": 2,
        "open": True,
        "locked": False,
    }


def escape_pod_interior_position(shell: dict[str, object]) -> dict[str, float]:
    """Return the integrated acceleration seat's world-space surface anchor."""
    rotation = int(shell["rotation"])
    angle = math.radians(rotation)
    front_x, front_z = math.sin(angle), math.cos(angle)
    centre = shell["position"]
    return {
        "x": float(centre["x"]) - front_x * SHIP_ESCAPE_SEAT_REAR_OFFSET_METRES,
        # The checked-in grid-8 shell's seat cushion tops at local y=7/8 m.
        "y": float(centre["y"]) + SHIP_ESCAPE_SEAT_SURFACE_HEIGHT_METRES,
        "z": float(centre["z"]) - front_z * SHIP_ESCAPE_SEAT_REAR_OFFSET_METRES,
    }


def escape_pod_launch_camera(shell: dict[str, object]) -> dict[str, object]:
    """Author a clear, actor-led front-opening view of the pod boarding beat.

    The earlier left three-quarter pose sat directly behind the pressure hatch
    when it was open.  A later wide pose technically cleared the hatch but
    aimed at the seat cushion, leaving the actor buried behind the restraint
    silhouette and filling the frame with nearby shell geometry.  Keep the
    lens in the shell's clear central approach, close enough to read the actor,
    and target the seated upper torso until the closing hatch wipes the view.
    """
    rotation = int(shell["rotation"])
    angle = math.radians(rotation)
    right_x, right_z = math.cos(angle), -math.sin(angle)
    front_x, front_z = math.sin(angle), math.cos(angle)
    centre = shell["position"]
    interior = escape_pod_interior_position(shell)
    camera = {
        "x": float(centre["x"]) + right_x * 0.25 + front_x * 2.2,
        "y": float(centre["y"]) + 1.95,
        "z": float(centre["z"]) + right_z * 0.25 + front_z * 2.2,
    }
    target = {
        "x": float(interior["x"]),
        "y": float(interior["y"]) + 1.1,
        "z": float(interior["z"]),
    }
    dx = target["x"] - camera["x"]
    dy = target["y"] - camera["y"]
    dz = target["z"] - camera["z"]
    return {
        "type": "set_camera_pose",
        "position": camera,
        "target": target,
        "yaw": math.degrees(math.atan2(dz, dx)),
        "pitch": math.degrees(math.atan2(dy, math.hypot(dx, dz))),
        "projection": "perspective",
        "fov": 50.0,
        "validation": {
            "solve": True,
            "required": True,
            "max_adjustment": 1.5,
            "max_fov": 65.0,
        },
    }


def confrontation_camera_pose(
    trask_position: dict[str, float], antagonist_position: dict[str, float],
) -> dict[str, object]:
    """Frame two staged actors from the left side of their encounter axis."""
    axis_x = antagonist_position["x"] - trask_position["x"]
    axis_z = antagonist_position["z"] - trask_position["z"]
    axis_length = math.hypot(axis_x, axis_z)
    if axis_length <= 1e-4:
        raise ValueError("confrontation actors must occupy distinct positions")
    axis_x /= axis_length
    axis_z /= axis_length
    midpoint = {
        "x": (trask_position["x"] + antagonist_position["x"]) * 0.5,
        "y": (trask_position["y"] + antagonist_position["y"]) * 0.5,
        "z": (trask_position["z"] + antagonist_position["z"]) * 0.5,
    }
    # The opening ship room has usable floor on the left side of this source-
    # derived axis. A modest forward bias keeps both faces readable instead of
    # producing a perfectly flat profile shot.
    camera = {
        "x": midpoint["x"] - axis_z * 4.5 - axis_x * 0.35,
        "y": midpoint["y"] + 1.6,
        "z": midpoint["z"] + axis_x * 4.5 - axis_z * 0.35,
    }
    target = {
        "x": midpoint["x"],
        "y": midpoint["y"] + 0.9,
        "z": midpoint["z"],
    }
    dx = target["x"] - camera["x"]
    dy = target["y"] - camera["y"]
    dz = target["z"] - camera["z"]
    return {
        "type": "set_camera_pose",
        "position": camera,
        "target": target,
        "actors": ["npc_Trask", "npc_Darth Bandon"],
        "yaw": math.degrees(math.atan2(dz, dx)),
        "pitch": math.degrees(math.atan2(dy, math.hypot(dx, dz))),
        "projection": "perspective",
        "fov": 50.0,
        "validation": {
            "solve": True,
            "required": True,
            "framing_padding": 0.06,
            "max_adjustment": 2.0,
            "max_fov": 65.0,
        },
    }


def confrontation_observer_position(
    trask_position: dict[str, float], antagonist_position: dict[str, float],
    distance: float = 1.8,
) -> dict[str, float]:
    """Place the player on the approach axis without overlapping Trask."""
    axis_x = antagonist_position["x"] - trask_position["x"]
    axis_z = antagonist_position["z"] - trask_position["z"]
    axis_length = math.hypot(axis_x, axis_z)
    if axis_length <= 1e-4:
        raise ValueError("confrontation actors must occupy distinct positions")
    if distance <= 0.0:
        raise ValueError("confrontation observer distance must be positive")
    return {
        "x": trask_position["x"] - axis_x / axis_length * distance,
        "y": trask_position["y"],
        "z": trask_position["z"] - axis_z / axis_length * distance,
    }


def _sub(a: Vec3, b: Vec3) -> Vec3:
    return a[0] - b[0], a[1] - b[1], a[2] - b[2]


def _cross(a: Vec3, b: Vec3) -> Vec3:
    return (
        a[1] * b[2] - a[2] * b[1],
        a[2] * b[0] - a[0] * b[2],
        a[0] * b[1] - a[1] * b[0],
    )


def _dot(a: Vec3, b: Vec3) -> float:
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def triangle_intersects_box(
    triangle: tuple[Vec3, Vec3, Vec3], center: Vec3, half_extent: float
) -> bool:
    """Return whether a triangle overlaps an axis-aligned cube.

    This is the separating-axis test for a triangle and an AABB: three box
    axes, the triangle normal, and the nine edge/box-axis cross products.  It
    is dependency-free and deterministic, unlike relying on a mesh library's
    version-specific voxelizer.
    """

    verts = tuple(_sub(vertex, center) for vertex in triangle)
    edges = (
        _sub(verts[1], verts[0]),
        _sub(verts[2], verts[1]),
        _sub(verts[0], verts[2]),
    )
    box_axes: tuple[Vec3, Vec3, Vec3] = (
        (1.0, 0.0, 0.0),
        (0.0, 1.0, 0.0),
        (0.0, 0.0, 1.0),
    )
    axes: list[Vec3] = list(box_axes)
    axes.append(_cross(edges[0], edges[1]))
    axes.extend(_cross(edge, axis) for edge in edges for axis in box_axes)

    for axis in axes:
        if _dot(axis, axis) < 1.0e-20:
            continue
        projections = tuple(_dot(vertex, axis) for vertex in verts)
        radius = half_extent * (abs(axis[0]) + abs(axis[1]) + abs(axis[2]))
        if min(projections) > radius or max(projections) < -radius:
            return False
    return True


def voxelize_triangles(
    triangles: Iterable[SurfaceTriangle],
    *,
    pitch: float = VOXEL_SIZE_METRES,
) -> dict[Cell, str]:
    """Conservatively voxelize triangle surfaces on the world grid."""

    if pitch <= 0.0:
        raise ValueError("pitch must be positive")
    cells: dict[Cell, str] = {}
    half = pitch * 0.5
    epsilon = pitch * 1.0e-7
    for face in triangles:
        triangle = (face.a, face.b, face.c)
        lows = tuple(
            math.floor((min(vertex[axis] for vertex in triangle) - epsilon) / pitch)
            for axis in range(3)
        )
        highs = tuple(
            math.floor((max(vertex[axis] for vertex in triangle) + epsilon) / pitch)
            for axis in range(3)
        )
        for x in range(lows[0], highs[0] + 1):
            for y in range(lows[1], highs[1] + 1):
                for z in range(lows[2], highs[2] + 1):
                    center = ((x + 0.5) * pitch, (y + 0.5) * pitch, (z + 0.5) * pitch)
                    if triangle_intersects_box(triangle, center, half):
                        # Walkable floor wins where coplanar collision faces disagree.
                        if cells.get((x, y, z)) != "Steel":
                            cells[(x, y, z)] = face.material
    return cells


def clear_render_shell_walkable_volume(
    render_cells: dict[Cell, str],
    walkmesh_cells: dict[Cell, str],
    *,
    clearance_cells: int = RENDER_SHELL_WALKABLE_CLEARANCE_CELLS,
    radius_cells: int = RENDER_SHELL_WALKABLE_CLEARANCE_RADIUS_CELLS,
) -> tuple[dict[Cell, str], int]:
    """Keep private render detail out of the authored walkable volume.

    Render triangles are conservatively rasterized, so a wall plane on the edge
    of a walkmesh can occupy the first traversable column even when the original
    character could pass it. The walkmesh remains the topology authority: for
    every walkable deck column and connected thin interior ledge, remove
    render-only cells through actor height, including a one-cell horizontal
    halo for rasterization/capsule clearance. Geometry outside that small
    volume and all overhead enclosure remain intact.
    """

    if clearance_cells < 1:
        raise ValueError("render-shell clearance must be positive")
    if radius_cells < 0:
        raise ValueError("render-shell clearance radius cannot be negative")

    floors: dict[tuple[int, int], int] = {}
    for (x, y, z), material in walkmesh_cells.items():
        if material == "Steel":
            floors[(x, z)] = max(y, floors.get((x, z), y))
    # Broad, thin non-walkable deck strips are still interior camera/actor
    # volume. Reuse the conservative classifier that supports their ceilings;
    # it rejects tall walls and isolated exterior fragments.
    floors.update(shallow_nonwalkable_roof_supports(walkmesh_cells, floors))

    cleared = dict(render_cells)
    removed = 0
    for (x, z), floor_y in floors.items():
        for dx in range(-radius_cells, radius_cells + 1):
            for dz in range(-radius_cells, radius_cells + 1):
                for y in range(floor_y + 1, floor_y + clearance_cells + 1):
                    if cleared.pop((x + dx, y, z + dz), None) is not None:
                        removed += 1
    return cleared, removed


def classify_room_boundaries(
    room_name: str,
    walkmesh_cells: dict[Cell, str],
    render_shell_cells: dict[Cell, str],
    door_anchors: Sequence[dict[str, object]] = (),
    room_floor_owners: Mapping[Cell, Collection[str]] | None = None,
    *,
    opening_height_cells: int = RENDER_SHELL_WALKABLE_CLEARANCE_CELLS,
    anchor_radius_cells: int = ROOM_PORTAL_ANCHOR_RADIUS_CELLS,
) -> dict[str, object]:
    """Classify unsealed walkmesh edges as authored portals or shell defects.

    The walkmesh owns topology; the private render mesh is used only as evidence
    that a boundary has visible enclosure. Door instances classify nearby gaps
    as intentional without copying door geometry or source render assets.
    Results are componentized and sorted so manifests remain byte-stable.
    """

    if opening_height_cells <= 0 or anchor_radius_cells < 0:
        raise ValueError("room boundary classification bounds are invalid")
    floors: dict[tuple[int, int], int] = {}
    for (x, y, z), material in walkmesh_cells.items():
        if material == "Steel":
            floors[(x, z)] = max(y, floors.get((x, z), y))
    directions = ((-1, 0), (0, -1), (0, 1), (1, 0))
    samples: list[dict[str, object]] = []
    for (x, z), floor_y in sorted(floors.items()):
        for dx, dz in directions:
            if (x + dx, z + dz) in floors:
                continue
            shell_column = any(
                (x + dx, y, z + dz) in render_shell_cells
                for y in range(floor_y, floor_y + opening_height_cells + 1)
            )
            walkmesh_wall = any(
                (x + dx, y, z + dz) in walkmesh_cells
                and walkmesh_cells[(x + dx, y, z + dz)] != "Steel"
                for y in range(floor_y, floor_y + opening_height_cells + 1)
            )
            if shell_column or walkmesh_wall:
                continue
            matched = []
            for anchor in door_anchors:
                cell = anchor.get("cell")
                if not isinstance(cell, (list, tuple)) or len(cell) != 3:
                    continue
                ax, ay, az = (int(value) for value in cell)
                if (
                    abs(ay - floor_y) <= opening_height_cells
                    and (ax - x) ** 2 + (az - z) ** 2 <= anchor_radius_cells ** 2
                ):
                    matched.append(str(anchor.get("id", "door")))
            adjacent_rooms: set[str] = set()
            if room_floor_owners:
                for neighbour_y in range(floor_y - 2, floor_y + 3):
                    adjacent_rooms.update(
                        owner
                        for owner in room_floor_owners.get(
                            (x + dx, neighbour_y, z + dz), ()
                        )
                        if owner != room_name
                    )
            anchor_id = min(matched) if matched else None
            if anchor_id is None and adjacent_rooms:
                anchor_id = "room_join:" + ":".join(
                    sorted({room_name, *adjacent_rooms})
                )
            samples.append({
                "point": (x, floor_y, z),
                "normal": (dx, dz),
                "classification": (
                    "intentional_opening" if anchor_id else "missing_shell_coverage"
                ),
                "anchor": anchor_id,
                "evidence": (
                    "source_door_anchor" if matched
                    else "adjacent_room_floor" if adjacent_rooms
                    else "unmatched_open_walkmesh_edge"
                ),
            })

    remaining = set(range(len(samples)))
    components = []
    while remaining:
        seed = min(remaining, key=lambda index: (
            samples[index]["classification"], samples[index]["anchor"] or "",
            samples[index]["normal"], samples[index]["point"],
        ))
        remaining.remove(seed)
        group = [seed]
        frontier = deque([seed])
        while frontier:
            current = samples[frontier.popleft()]
            cx, _cy, cz = current["point"]
            for candidate in sorted(remaining):
                other = samples[candidate]
                ox, _oy, oz = other["point"]
                if (
                    other["classification"] == current["classification"]
                    and other["anchor"] == current["anchor"]
                    and other["normal"] == current["normal"]
                    and abs(ox - cx) + abs(oz - cz) == 1
                ):
                    remaining.remove(candidate)
                    group.append(candidate)
                    frontier.append(candidate)
        points = [samples[index]["point"] for index in group]
        first = samples[group[0]]
        component = {
            "id": f"{room_name}_boundary_{len(components) + 1:03d}",
            "classification": first["classification"],
            "sample_count": len(points),
            "normal_xz": list(first["normal"]),
            "bounds_cells": {
                "min": [min(p[axis] for p in points) for axis in range(3)],
                "max": [max(p[axis] for p in points) for axis in range(3)],
            },
            "evidence": first["evidence"],
        }
        if first["anchor"]:
            component["portal_anchor"] = first["anchor"]
        components.append(component)

    components.sort(key=lambda item: (
        item["classification"], item.get("portal_anchor", ""),
        item["normal_xz"], item["bounds_cells"]["min"],
    ))
    for index, component in enumerate(components, start=1):
        component["id"] = f"{room_name}_boundary_{index:03d}"
    return {
        "room": room_name,
        "schema": "phyxel.room-boundaries.v1",
        "walkable_floor_columns": len(floors),
        "components": components,
        "intentional_openings": sum(
            item["classification"] == "intentional_opening" for item in components
        ),
        "missing_shell_components": sum(
            item["classification"] == "missing_shell_coverage" for item in components
        ),
    }


def seal_unclassified_room_boundaries(
    walkmesh_cells: dict[Cell, str],
    render_shell_cells: dict[Cell, str],
    door_anchors: Sequence[dict[str, object]] = (),
    room_floor_owners: Mapping[Cell, Collection[str]] | None = None,
    *,
    room_name: str = "",
    opening_height_cells: int = RENDER_SHELL_WALKABLE_CLEARANCE_CELLS,
    anchor_radius_cells: int = ROOM_PORTAL_ANCHOR_RADIUS_CELLS,
) -> tuple[dict[Cell, str], dict[str, int]]:
    """Build a thin interior wall proxy at every non-portal deck edge.

    Source render meshes remain useful exterior evidence, but an isolated room
    cannot depend on its absent neighbour to hide gaps. Door anchors are the
    sole intentional openings. Every other uncovered walkmesh edge receives a
    Metal column outside the traversable floor. The caller applies these cells
    after clearance carving so the proxy cannot be accidentally erased.
    """

    if opening_height_cells <= 0 or anchor_radius_cells < 0:
        raise ValueError("room boundary sealing bounds are invalid")
    floors: dict[tuple[int, int], int] = {}
    for (x, y, z), material in walkmesh_cells.items():
        if material == "Steel":
            floors[(x, z)] = max(y, floors.get((x, z), y))
    directions = ((-1, 0), (0, -1), (0, 1), (1, 0))
    added: dict[Cell, str] = {}
    sealed_edges = 0
    portal_edges = 0
    adjacent_room_edges = 0
    for (x, z), floor_y in sorted(floors.items()):
        for dx, dz in directions:
            if (x + dx, z + dz) in floors:
                continue
            shell_column = any(
                (x + dx, y, z + dz) in render_shell_cells
                for y in range(floor_y, floor_y + opening_height_cells + 1)
            )
            walkmesh_wall = any(
                (x + dx, y, z + dz) in walkmesh_cells
                and walkmesh_cells[(x + dx, y, z + dz)] != "Steel"
                for y in range(floor_y, floor_y + opening_height_cells + 1)
            )
            if shell_column or walkmesh_wall:
                continue
            joins_adjacent_room = False
            if room_floor_owners:
                joins_adjacent_room = any(
                    any(owner != room_name for owner in room_floor_owners.get(
                        (x + dx, neighbour_y, z + dz), ()
                    ))
                    for neighbour_y in range(floor_y - 2, floor_y + 3)
                )
            if joins_adjacent_room:
                adjacent_room_edges += 1
                continue
            is_portal = False
            for anchor in door_anchors:
                cell = anchor.get("cell")
                if not isinstance(cell, (list, tuple)) or len(cell) != 3:
                    continue
                ax, ay, az = (int(value) for value in cell)
                if (abs(ay - floor_y) <= opening_height_cells and
                        (ax - x) ** 2 + (az - z) ** 2 <= anchor_radius_cells ** 2):
                    is_portal = True
                    break
            if is_portal:
                portal_edges += 1
                continue
            sealed_edges += 1
            for y in range(floor_y, floor_y + opening_height_cells + 1):
                cell = (x + dx, y, z + dz)
                if cell not in render_shell_cells and cell not in walkmesh_cells:
                    added[cell] = "Metal"
    return added, {
        "sealed_boundary_edges": sealed_edges,
        "intentional_portal_edges": portal_edges,
        "adjacent_room_edges": adjacent_room_edges,
        "sealed_boundary_cells": len(added),
    }


def build_room_connectivity_report(room_reports: Sequence[dict[str, object]]) -> dict[str, object]:
    """Build deterministic room edges from shared, classified portal anchors."""
    anchor_rooms: dict[str, set[str]] = {}
    missing = []
    for report in room_reports:
        room = str(report.get("room", ""))
        for component in report.get("components", []):
            if component.get("classification") == "intentional_opening":
                anchor = str(component.get("portal_anchor", ""))
                if anchor:
                    anchor_rooms.setdefault(anchor, set()).add(room)
            elif component.get("classification") == "missing_shell_coverage":
                missing.append({"room": room, "component": component.get("id")})
    portals = []
    for anchor, rooms in sorted(anchor_rooms.items()):
        ordered = sorted(rooms)
        portals.append({
            "id": anchor,
            "rooms": ordered,
            "classification": "room_portal" if len(ordered) > 1 else "module_boundary_portal",
        })
    return {
        "schema": "phyxel.room-connectivity.v1",
        "portals": portals,
        "missing_shell_coverage": sorted(missing, key=lambda item: (item["room"], item["component"])),
        "room_edges": [
            {"portal": portal["id"], "from": portal["rooms"][0], "to": portal["rooms"][1]}
            for portal in portals if len(portal["rooms"]) == 2
        ],
    }


def enclosed_floor_holes(
    floors: dict[tuple[int, int], int],
    *,
    max_component_cells: int = SHIP_CEILING_INFILL_MAX_CELLS,
) -> dict[tuple[int, int], int]:
    """Find non-walkable cavities fully enclosed by a room's deck footprint.

    A walkmesh omits the footprint under pillars, consoles, and solid internal
    partitions. Treating "no walkable floor" as "no ceiling" turns each such
    island into a skylight. Flooding empty X/Z cells from a padded exterior
    distinguishes those cavities from real portals and concave room edges.

    Heights propagate inward from the nearest deterministic boundary sample.
    Oversized cavities remain untouched: they are more likely to be an atrium,
    hangar opening, or malformed/modded source than an ordinary ship fixture.
    """

    if not floors or max_component_cells <= 0:
        return {}
    min_x = min(x for x, _ in floors) - 1
    max_x = max(x for x, _ in floors) + 1
    min_z = min(z for _, z in floors) - 1
    max_z = max(z for _, z in floors) + 1
    occupied = set(floors)
    directions = ((-1, 0), (0, -1), (0, 1), (1, 0))

    outside: set[tuple[int, int]] = set()
    frontier: deque[tuple[int, int]] = deque()
    for x in range(min_x, max_x + 1):
        frontier.append((x, min_z))
        frontier.append((x, max_z))
    for z in range(min_z + 1, max_z):
        frontier.append((min_x, z))
        frontier.append((max_x, z))
    while frontier:
        point = frontier.popleft()
        if point in outside or point in occupied:
            continue
        x, z = point
        if x < min_x or x > max_x or z < min_z or z > max_z:
            continue
        outside.add(point)
        for dx, dz in directions:
            frontier.append((x + dx, z + dz))

    remaining = {
        (x, z)
        for x in range(min_x + 1, max_x)
        for z in range(min_z + 1, max_z)
        if (x, z) not in occupied and (x, z) not in outside
    }
    result: dict[tuple[int, int], int] = {}
    while remaining:
        seed = min(remaining)
        component: set[tuple[int, int]] = set()
        frontier = deque([seed])
        while frontier:
            point = frontier.popleft()
            if point not in remaining:
                continue
            remaining.remove(point)
            component.add(point)
            x, z = point
            for dx, dz in directions:
                neighbour = (x + dx, z + dz)
                if neighbour in remaining:
                    frontier.append(neighbour)
        if len(component) > max_component_cells:
            continue

        # Seed every cavity edge from its adjacent deck. Sorted insertion and
        # direction order make equal-distance ties stable across processes.
        heights: dict[tuple[int, int], int] = {}
        frontier = deque()
        for point in sorted(component):
            x, z = point
            adjacent = [
                floors[(x + dx, z + dz)]
                for dx, dz in directions
                if (x + dx, z + dz) in floors
            ]
            if adjacent:
                heights[point] = max(adjacent)
                frontier.append(point)
        while frontier:
            point = frontier.popleft()
            x, z = point
            for dx, dz in directions:
                neighbour = (x + dx, z + dz)
                if neighbour in component and neighbour not in heights:
                    heights[neighbour] = heights[point]
                    frontier.append(neighbour)
        result.update(heights)
    return result


def shallow_nonwalkable_roof_supports(
    cells: dict[Cell, str],
    floors: dict[tuple[int, int], int],
    *,
    max_component_cells: int = SHIP_CEILING_INFILL_MAX_CELLS,
) -> dict[tuple[int, int], int]:
    """Find thin non-walkable deck/ledge surfaces that still need interior roof.

    A room walkmesh contains both walkable faces (``Steel`` in the private
    topology layer) and non-walkable faces (``Metal``). Concave command bays
    include broad, flat non-walkable strips behind structural partitions. They
    are not navigation floor, but treating them as outdoor voids exposes the
    clear sky above an otherwise closed ship interior.

    Only one-to-three-cell-thick Metal columns are candidates; vertical walls
    therefore remain excluded. A bounded four-connected component must touch a
    walkable deck at nearly the same height, which rejects isolated high caps
    and unrelated exterior fragments. Returned heights are surface-local, so
    ramps retain the same roof clearance without adding actor-height collision.
    """

    if not cells or not floors or max_component_cells <= 0:
        return {}
    metal_columns: dict[tuple[int, int], list[int]] = {}
    for (x, y, z), material in cells.items():
        if material == "Metal" and (x, z) not in floors:
            metal_columns.setdefault((x, z), []).append(y)
    candidates = {
        point: max(ys)
        for point, ys in metal_columns.items()
        if max(ys) - min(ys) <= 2
    }
    directions = ((-1, 0), (0, -1), (0, 1), (1, 0))
    remaining = set(candidates)
    result: dict[tuple[int, int], int] = {}
    while remaining:
        seed = min(remaining)
        component: set[tuple[int, int]] = set()
        frontier = deque([seed])
        while frontier:
            point = frontier.popleft()
            if point not in remaining:
                continue
            remaining.remove(point)
            component.add(point)
            x, z = point
            for dx, dz in directions:
                neighbour = (x + dx, z + dz)
                if neighbour in remaining:
                    frontier.append(neighbour)
        if len(component) > max_component_cells:
            continue
        touches_deck = any(
            (x + dx, z + dz) in floors
            and abs(floors[(x + dx, z + dz)] - candidates[(x, z)]) <= 2
            for x, z in component
            for dx, dz in directions
        )
        if touches_deck:
            result.update({point: candidates[point] for point in component})
    return result


def fill_narrow_floor_gaps(
    floors: dict[tuple[int, int], int],
    *,
    close_radius_cells: int = 12,
) -> dict[tuple[int, int], int]:
    """Fill furniture-sized slots without flattening a room to its convex hull.

    KOTOR walkmeshes route around consoles, bridge stations, and other placed
    collision. Some of those omissions reach the room boundary through a thin
    aisle, so an ordinary enclosed-hole flood correctly classifies them as
    exterior and the shell builder incorrectly raises walls around them. Close
    only openings narrower than a three metre diamond kernel. Real portals and
    broad concave corridor exteriors remain open.
    """

    if not floors or close_radius_cells <= 0:
        return {}
    directions = ((-1, 0), (0, -1), (0, 1), (1, 0))
    occupied = set(floors)
    closed = set(occupied)
    for _ in range(close_radius_cells):
        closed |= {
            (x + dx, z + dz)
            for x, z in closed
            for dx, dz in directions
        }
    for _ in range(close_radius_cells):
        closed = {
            (x, z)
            for x, z in closed
            if all((x + dx, z + dz) in closed for dx, dz in directions)
        }

    added_points = closed - occupied
    if not added_points:
        return {}
    heights = dict(floors)
    frontier = deque(sorted(occupied))
    while frontier:
        x, z = frontier.popleft()
        for dx, dz in directions:
            neighbour = (x + dx, z + dz)
            if neighbour in closed and neighbour not in heights:
                heights[neighbour] = heights[(x, z)]
                frontier.append(neighbour)
    return {point: heights[point] for point in added_points}


def snap_floor_footprint(
    floors: dict[tuple[int, int], int],
    *,
    block_cells: int = 4,
) -> dict[tuple[int, int], int]:
    """Expand a micro-raster deck to a global half-metre construction grid.

    Exact WOK triangle edges make diagonal room boundaries alternate every
    12.5 cm. Extruding those samples creates a comb of full-height wall fins.
    A ship greybox needs the topology, not collision-triangle aliasing, so each
    occupied global block becomes one complete deck block at its highest local
    floor. The operation only adds deck; it never cuts a narrow corridor.
    """

    if not floors or block_cells <= 1:
        return {}
    blocks: dict[tuple[int, int], int] = {}
    for (x, z), y in floors.items():
        key = (x // block_cells, z // block_cells)
        blocks[key] = max(y, blocks.get(key, y))
    added: dict[tuple[int, int], int] = {}
    for (block_x, block_z), y in blocks.items():
        for x in range(block_x * block_cells, (block_x + 1) * block_cells):
            for z in range(block_z * block_cells, (block_z + 1) * block_cells):
                if (x, z) not in floors:
                    added[(x, z)] = y
    return added


def build_topology_ship_room(
    walkmesh_cells: dict[Cell, str],
    door_anchors: Sequence[dict[str, object]] = (),
    room_floor_owners: Mapping[Cell, Collection[str]] | None = None,
    *,
    room_name: str = "",
    ceiling_clearance_cells: int = SHIP_CEILING_CLEARANCE_CELLS,
    light_period_cells: int = SHIP_PANEL_PERIOD_CELLS,
) -> tuple[dict[Cell, str], dict[str, int]]:
    """Build a minimal sealed ship room from topology, never render geometry.

    The accepted structure-study workflow needs only the traversable deck, its
    real room/door connections, one-height walls and a flat ceiling.  Source MDL
    surfaces are deliberately absent: they contain exterior machinery, tall
    decorative slabs, layered roofs and other detail that has repeatedly leaked
    into the editor world.  This function therefore accepts only WOK-derived
    cells and emits no cell above the authored ceiling.

    Lights use a world-aligned tile cadence.  Each occupied tile receives at
    most one compact ceiling panel. The luminous rectangle is the fixture; it
    stays flush with the ceiling so no decorative bezel casts giant angular
    shadows across otherwise empty corridors.
    Every visible panel remains its own connected emitter. Joining panels with
    hidden emissive voxels makes the whole room one ceiling-sized area light;
    its nearest sample sits directly above vertical walls and therefore cannot
    illuminate them. A full metal cap still seals the hull, but the empty
    one-cell plenum contains no functional or decorative voxels.
    """

    if ceiling_clearance_cells < 16:
        raise ValueError("ceiling clearance must leave at least two metres")
    if light_period_cells < 8:
        raise ValueError("light cadence must be at least one metre")

    floors: dict[tuple[int, int], int] = {}
    for (x, y, z), material in walkmesh_cells.items():
        if material == "Steel":
            floors[(x, z)] = max(y, floors.get((x, z), y))
    if not floors:
        return {}, {
            "floor_cells": 0,
            "floor_infill_cells": 0,
            "wall_cells": 0,
            "ceiling_cells": 0,
            "ceiling_cap_cells": 0,
            "light_cells": 0,
            "light_conduit_cells": 0,
            "light_housing_cells": 0,
            "light_fixtures": 0,
            "intentional_portal_edges": 0,
            "adjacent_room_edges": 0,
            "sealed_boundary_edges": 0,
        }

    # Console/pillar footprints appear as small enclosed holes in a walkmesh.
    # Fill those into the basic deck instead of manufacturing walls or pillars
    # around decorative omissions. Exterior-connected gaps remain untouched.
    narrow_infill = fill_narrow_floor_gaps(floors)
    simplified_floors = dict(floors)
    simplified_floors.update(narrow_infill)
    cavity_infill = enclosed_floor_holes(simplified_floors)
    infill = dict(narrow_infill)
    infill.update(cavity_infill)
    simplified_floors.update(cavity_infill)
    grid_infill = snap_floor_footprint(simplified_floors)
    infill.update(grid_infill)
    interior = dict(floors)
    interior.update(infill)
    ceiling_y = max(interior.values()) + ceiling_clearance_cells

    cells: dict[Cell, str] = {
        (x, floor_y, z): "Steel"
        for (x, z), floor_y in interior.items()
    }
    for x, z in interior:
        cells[(x, ceiling_y, z)] = "MetalCeiling"

    def joins_other_room(x: int, floor_y: int, z: int) -> bool:
        if not room_floor_owners:
            return False
        return any(
            any(
                owner != room_name
                for owner in room_floor_owners.get((x, y, z), ())
            )
            for y in range(floor_y - 2, floor_y + 3)
        )

    def is_door_opening(x: int, floor_y: int, z: int) -> bool:
        for anchor in door_anchors:
            point = anchor.get("cell")
            if not isinstance(point, (list, tuple)) or len(point) != 3:
                continue
            ax, ay, az = (int(value) for value in point)
            if (
                abs(ay - floor_y) <= ceiling_clearance_cells
                and (ax - x) ** 2 + (az - z) ** 2
                <= ROOM_PORTAL_ANCHOR_RADIUS_CELLS ** 2
            ):
                return True
        return False

    directions = ((-1, 0), (0, -1), (0, 1), (1, 0))
    wall_cells: set[Cell] = set()
    portal_edges = 0
    adjacent_edges = 0
    sealed_edges = 0
    for (x, z), floor_y in sorted(interior.items()):
        for dx, dz in directions:
            outside = (x + dx, z + dz)
            if outside in interior:
                continue
            if joins_other_room(outside[0], floor_y, outside[1]):
                adjacent_edges += 1
                continue
            if is_door_opening(x, floor_y, z):
                portal_edges += 1
                continue
            sealed_edges += 1
            for y in range(floor_y, ceiling_y + 1):
                wall_cells.add((outside[0], y, outside[1]))
    for wall in sorted(wall_cells):
        cells.setdefault(wall, "Metal")

    # World-aligned tiles keep fixtures on one cadence across room joins. Pick
    # the floor point nearest each tile centre, then fit the largest compact
    # panel that stays wholly over the room footprint.
    tiles: dict[tuple[int, int], list[tuple[int, int]]] = {}
    for x, z in interior:
        tile = (math.floor(x / light_period_cells), math.floor(z / light_period_cells))
        tiles.setdefault(tile, []).append((x, z))

    xs = [point[0] for point in interior]
    zs = [point[1] for point in interior]
    long_axis_x = max(xs) - min(xs) >= max(zs) - min(zs)
    occupied_panel_cells: set[tuple[int, int]] = set()
    light_cells = 0
    fixtures = 0
    for tile, candidates in sorted(tiles.items()):
        target_x = tile[0] * light_period_cells + light_period_cells // 2
        target_z = tile[1] * light_period_cells + light_period_cells // 2
        ordered = sorted(
            candidates,
            key=lambda point: (
                (point[0] - target_x) ** 2 + (point[1] - target_z) ** 2,
                point,
            ),
        )
        panel_xz: set[tuple[int, int]] | None = None
        for center_x, center_z in ordered:
            for half_long, half_short in ((3, 1), (2, 1), (1, 1), (0, 0)):
                dx_range = range(-half_long, half_long + 1) if long_axis_x else range(-half_short, half_short + 1)
                dz_range = range(-half_short, half_short + 1) if long_axis_x else range(-half_long, half_long + 1)
                candidate_panel = {
                    (center_x + dx, center_z + dz)
                    for dx in dx_range
                    for dz in dz_range
                }
                if (
                    candidate_panel <= interior.keys()
                    and not candidate_panel & occupied_panel_cells
                ):
                    panel_xz = candidate_panel
                    break
            if panel_xz is not None:
                break
        if not panel_xz:
            continue

        fixtures += 1
        occupied_panel_cells.update(panel_xz)
        for x, z in panel_xz:
            cells[(x, ceiling_y, z)] = "glow"
            light_cells += 1

    return cells, {
        "floor_cells": len(floors),
        "floor_infill_cells": len(infill),
        "wall_cells": len(wall_cells),
        "ceiling_cells": len(interior),
        "ceiling_cap_cells": 0,
        "light_cells": light_cells,
        "light_conduit_cells": 0,
        "light_housing_cells": 0,
        "light_fixtures": fixtures,
        "intentional_portal_edges": portal_edges,
        "adjacent_room_edges": adjacent_edges,
        "sealed_boundary_edges": sealed_edges,
    }


def dress_ship_interior(
    cells: dict[Cell, str],
    *,
    style_key: str = "",
    ceiling_clearance_cells: int = SHIP_CEILING_CLEARANCE_CELLS,
    panel_period_cells: int = SHIP_PANEL_PERIOD_CELLS,
    floor_seam_cells: int = SHIP_FLOOR_SEAM_CELLS,
    beam_period_cells: int = SHIP_CEILING_BEAM_PERIOD_CELLS,
    hazard_period_cells: int = SHIP_HAZARD_PERIOD_CELLS,
    alarm_period_cells: int = SHIP_ALARM_PERIOD_CELLS,
    wall_rib_period_cells: int = SHIP_WALL_RIB_PERIOD_CELLS,
    max_light_fixtures: int = 1,
) -> tuple[dict[Cell, str], dict[str, int]]:
    """Add an original industrial treatment above the imported walkmesh.

    KOTOR contributes only the private collision/topology cells.  This pass is
    deliberately Phyxel-authored: one planar ceiling spans each room, evenly
    spaced framed light panels illuminate it, concealed
    emissive conduit joins those panels into one budgeted source, ribs reinforce
    that axis, seams plus sparse brass hazard bands break the
    polished floor into metre-scale plates, and sparse red alarm strips recolor
    existing boundary-wall cells. A room-keyed pass adds wall bays, restrained
    wall damage, and a framed service landmark. It reads no
    textures, render meshes, or source art.

    The ceiling is level at a fixed clearance above the room's highest walkable
    deck, so ramps retain at least that headroom without creating a stepped,
    noisy roof. Thin source-derived non-walkable deck/ledge components also
    support roof, but vertical walls and unconnected fragments do not. High
    source-render overhead fragments are replaced; actor-height walls and floors
    remain authoritative.
    """

    if ceiling_clearance_cells < 16:
        raise ValueError("ceiling clearance must leave at least two metres")
    if (panel_period_cells < 4 or floor_seam_cells < 2 or
            beam_period_cells < 4 or hazard_period_cells < 4 or
            alarm_period_cells < 4 or wall_rib_period_cells < 4):
        raise ValueError("dressing periods are too small")
    if max_light_fixtures < 1:
        raise ValueError("at least one light fixture must be allowed")

    dressed = dict(cells)
    floors: dict[tuple[int, int], int] = {}
    for (x, y, z), material in cells.items():
        if material == "Steel":
            floors[(x, z)] = max(y, floors.get((x, z), y))
    if not floors:
        return dressed, {
            "ceiling_cells": 0,
            "ceiling_infill_cells": 0,
            "ceiling_nonwalkable_surface_cells": 0,
            "ceiling_cleanup_cells": 0,
            "ceiling_source_footprint_cells": 0,
            "light_cells": 0,
            "visible_light_cells": 0,
            "light_conduit_cells": 0,
            "light_conduit_cover_cells": 0,
            "light_housing_cells": 0,
            "light_fixtures": 0,
            "ceiling_beam_cells": 0,
            "floor_trim_cells": 0,
            "hazard_cells": 0,
            "alarm_cells": 0,
            "wall_rib_cells": 0,
            "wall_cap_cells": 0,
            "damage_cells": 0,
            "conduit_cells": 0,
            "landmark_cells": 0,
        }

    xs = [point[0] for point in floors]
    zs = [point[1] for point in floors]
    min_x, max_x = min(xs), max(xs)
    min_z, max_z = min(zs), max(zs)
    long_axis_x = (max_x - min_x) >= (max_z - min_z)
    panel_half = panel_period_cells // 2
    style_number = _stable_style_number(style_key)

    ceiling_cells = 0
    ceiling_infill_cells = 0
    ceiling_nonwalkable_surface_cells = 0
    ceiling_cleanup_cells = 0
    ceiling_source_footprint_cells = 0
    light_cells = 0
    visible_light_cells = 0
    light_conduit_cells = 0
    light_conduit_cover_cells = 0
    light_housing_cells = 0
    light_fixtures = 0
    ceiling_beam_cells = 0
    floor_trim_cells = 0
    hazard_cells = 0
    # One compact fixture per occupied panel-sized X/Z tile. The old single
    # room-centre strip could cross empty space in an irregular or split
    # walkmesh footprint, leaving a large room with only a handful of emitters.
    # Candidates include both ceiling cells created by this dressing pass and
    # existing structural roof metal. A fixture is a deliberate retrofit: it
    # may recolour a roof cell to emissive while preserving that solid cell's
    # geometry and collision. Non-roof materials still win unchanged.
    panel_candidates: dict[tuple[int, int], list[Cell]] = {}

    # Thin, floor-height non-walkable walkmesh faces are still part of an
    # interior room footprint. Roof them without promoting them to navigation
    # floor. This closes concave bay skylights while leaving vertical portals
    # and walls untouched.
    nonwalkable_surfaces = shallow_nonwalkable_roof_supports(cells, floors)
    room_ceiling_y = max(
        [*floors.values(), *nonwalkable_surfaces.values()]
    ) + ceiling_clearance_cells

    # Preserve the horizontal coverage of source overhead geometry, including
    # bridge/control-room bays that have no walkable deck directly below. Its
    # triangulated height/material is discarded, but its footprint remains a
    # useful statement that this part of the room belongs under the ship roof.
    min_floor_y = min(floors.values())
    source_overhead_footprint = {
        (x, z)
        for (x, y, z) in cells
        if min_x <= x <= max_x and min_z <= z <= max_z
        and min_floor_y + SHIP_CEILING_CLEANUP_MIN_RISE_CELLS
            <= y <= room_ceiling_y + 8
    }

    # Source render ceilings are triangulated, stepped, and sometimes layered.
    # Inside a ship they read as random black shards rather than structure.
    # Clear only high overhead cells; the uniform roof below replaces them,
    # while actor-height walls and every floor cell remain untouched.
    cleanup_footprint = set(floors) | source_overhead_footprint
    for x, z in sorted(cleanup_footprint):
        for y in range(
            min_floor_y + SHIP_CEILING_CLEANUP_MIN_RISE_CELLS,
            room_ceiling_y + 9,
        ):
            if dressed.pop((x, y, z), None) is not None:
                ceiling_cleanup_cells += 1

    for x, z in sorted(source_overhead_footprint):
        ceiling = (x, room_ceiling_y, z)
        if ceiling not in dressed:
            dressed[ceiling] = "MetalCeiling"
            ceiling_source_footprint_cells += 1

    for (x, z), floor_y in sorted(nonwalkable_surfaces.items()):
        ceiling = (x, room_ceiling_y, z)
        if ceiling not in dressed:
            dressed[ceiling] = "MetalCeiling"
            ceiling_nonwalkable_surface_cells += 1

    # Roof only remaining interior cavities. Exterior-connected voids include
    # doors and room connectors and are deliberately excluded by
    # enclosed_floor_holes(). Recognized non-walkable surfaces count as room
    # footprint rather than holes. This adds no actor-height collision.
    roof_footprint = dict(floors)
    roof_footprint.update(nonwalkable_surfaces)
    for (x, z), floor_y in sorted(enclosed_floor_holes(roof_footprint).items()):
        ceiling = (x, room_ceiling_y, z)
        if ceiling not in dressed:
            dressed[ceiling] = "MetalCeiling"
            ceiling_infill_cells += 1

    for (x, z), floor_y in sorted(floors.items()):
        along_coordinate = (x - min_x) if long_axis_x else (z - min_z)
        ceiling = (x, room_ceiling_y, z)
        if ceiling not in dressed:
            dressed[ceiling] = "MetalCeiling"
            ceiling_cells += 1
        if dressed.get(ceiling) in {"MetalCeiling", "Metal", "Slate"}:
            tile = (
                (x - min_x) // panel_period_cells,
                (z - min_z) // panel_period_cells,
            )
            panel_candidates.setdefault(tile, []).append(ceiling)

        # Original structural ribs hang 0.25 m below the ceiling. They follow
        # the walkable footprint but never consume an actor-height cell.
        beam_phase = along_coordinate % beam_period_cells
        if beam_phase in (beam_period_cells // 2 - 1, beam_period_cells // 2):
            for drop in (1, 2):
                beam = (x, room_ceiling_y - drop, z)
                if beam not in dressed:
                    dressed[beam] = "Steel"
                    ceiling_beam_cells += 1

        # Recolour only the exposed walkable layer. This preserves geometry and
        # collision while replacing the featureless bright sheet with original
        # metre-scale deck plating.
        floor = (x, floor_y, z)
        hazard_phase = along_coordinate % hazard_period_cells
        if hazard_phase in (hazard_period_cells // 2 - 1,
                            hazard_period_cells // 2):
            dressed[floor] = "vox_18"
            hazard_cells += 1
        elif ((x - min_x) % floor_seam_cells == 0 or
                (z - min_z) % floor_seam_cells == 0):
            dressed[floor] = "Metal"
            floor_trim_cells += 1

    # Choose the traversable ceiling cell nearest each tile centre. Candidate
    # panels are retained until the connected ceiling footprints have been
    # ranked: an imported room owns one fixture by default, so a fragmented
    # walkmesh cannot silently consume the global runtime light budget. Callers
    # may opt into more independently owned bands for deliberately split rooms.
    # Shared-face geometry still expresses ownership to the engine's area-light
    # grouping; a selected footprint costs one bounded source, not one point
    # light per panel or parent cube.
    panel_anchors: list[Cell] = []
    panel_cells_by_anchor: dict[Cell, list[Cell]] = {}
    ceiling_by_xz: dict[tuple[int, int], Cell] = {}
    for candidates in panel_candidates.values():
        for ceiling in candidates:
            ceiling_by_xz[(ceiling[0], ceiling[2])] = ceiling
    for (tile_x, tile_z), candidates in sorted(panel_candidates.items()):
        target_x = min_x + tile_x * panel_period_cells + panel_half - 0.5
        target_z = min_z + tile_z * panel_period_cells + panel_half - 0.5
        anchor = min(
            candidates,
            key=lambda c: (
                (c[0] - target_x) ** 2 + (c[2] - target_z) ** 2,
                c[1], c[0], c[2],
            ),
        )
        panel_anchors.append(anchor)
        neighbours = sorted(
            (
                c for c in candidates
                if c[1] == anchor[1]
                and abs(c[0] - anchor[0]) <= 1
                and abs(c[2] - anchor[2]) <= 1
            ),
            key=lambda c: (
                (c[0] - anchor[0]) ** 2 + (c[2] - anchor[2]) ** 2,
                c[0], c[2],
            ),
        )
        # A 3x3 fine-cell panel is about 0.375 m square. This remains readable
        # inside its steel bezel without the much larger light radius/cost of
        # the rejected 0.875 m tuning pass. Narrow/irregular roof tiles clip it.
        panel_cells_by_anchor[anchor] = neighbours

    # Join every tile panel to the nearest already-owned part of its connected
    # ceiling footprint. Ownership conduit lives one fine cell ABOVE the roof,
    # so the room sees regularly spaced fixtures rather than one implausible
    # continuous glowing rail. It still touches each visible panel through the
    # ceiling and therefore remains one face-connected area-light source. Ramps
    # may change ceiling Y between adjacent X/Z columns; a short hidden vertical
    # riser preserves that ownership without entering actor-height clearance.
    remaining = set(ceiling_by_xz)
    components: list[set[tuple[int, int]]] = []
    while remaining:
        seed = min(remaining)
        component: set[tuple[int, int]] = set()
        frontier = deque([seed])
        while frontier:
            point = frontier.popleft()
            if point not in remaining:
                continue
            remaining.remove(point)
            component.add(point)
            x, z = point
            for neighbour in ((x - 1, z), (x + 1, z), (x, z - 1), (x, z + 1)):
                if neighbour in remaining:
                    frontier.append(neighbour)
        components.append(component)

    anchor_by_xz = {(x, z): (x, y, z) for x, y, z in panel_anchors}
    components.sort(
        key=lambda component: (
            -sum(point in anchor_by_xz for point in component),
            -len(component),
            min(component),
        )
    )
    for component in components[:max_light_fixtures]:
        anchors = sorted(point for point in anchor_by_xz if point in component)
        if not anchors:
            continue
        light_fixtures += 1
        for anchor_xz in anchors:
            panels = panel_cells_by_anchor[anchor_by_xz[anchor_xz]]
            for panel in panels:
                if dressed.get(panel) in {"MetalCeiling", "Metal", "Slate"}:
                    dressed[panel] = "glow"
                    light_cells += 1
                    visible_light_cells += 1

            # A shallow steel bezel makes the emitting panel legible as a
            # fixture. It hangs just one fine cell (12.5 cm) below the roof and
            # is outside actor clearance. Never replace source collision, beams,
            # or another authored dressing cell.
            panel_xz = {(x, z) for x, _, z in panels}
            bezel_xz = {
                (x + dx, z + dz)
                for x, z in panel_xz
                for dx, dz in ((-1, 0), (1, 0), (0, -1), (0, 1))
                if (x + dx, z + dz) not in panel_xz
                and (x + dx, z + dz) in floors
            }
            # A larger 1.125 m square ceiling cassette makes the fixture
            # unmistakable from a third-person camera without enlarging the
            # emissive patch (and therefore without increasing light radius).
            anchor_x, anchor_y, anchor_z = anchor_by_xz[anchor_xz]
            bezel_xz.update({
                (anchor_x + dx, anchor_z + dz)
                for dx in range(-4, 5)
                for dz in range(-4, 5)
                if max(abs(dx), abs(dz)) in (3, 4)
                and (anchor_x + dx, anchor_z + dz) in floors
            })
            for x, z in sorted(bezel_xz):
                bezel = (x, anchor_y - 1, z)
                if bezel not in dressed:
                    dressed[bezel] = "Steel"
                    light_housing_cells += 1
        connected = {anchors[0]}
        for anchor_xz in anchors[1:]:
            frontier = deque([anchor_xz])
            parent: dict[tuple[int, int], tuple[int, int] | None] = {anchor_xz: None}
            goal: tuple[int, int] | None = None
            while frontier and goal is None:
                point = frontier.popleft()
                if point in connected:
                    goal = point
                    break
                x, z = point
                for neighbour in ((x - 1, z), (x + 1, z), (x, z - 1), (x, z + 1)):
                    if neighbour in component and neighbour not in parent:
                        parent[neighbour] = point
                        frontier.append(neighbour)
            if goal is None:
                continue
            path: list[tuple[int, int]] = []
            point: tuple[int, int] | None = goal
            while point is not None:
                path.append(point)
                point = parent[point]
            path.reverse()
            previous: Cell | None = None
            for xz in path:
                ceiling = ceiling_by_xz[xz]
                conduit = (ceiling[0], ceiling[1] + 1, ceiling[2])
                if dressed.get(conduit) != "glow":
                    dressed[conduit] = "glow"
                    light_cells += 1
                    light_conduit_cells += 1
                if previous is not None and previous[1] != conduit[1]:
                    for y in range(min(previous[1], conduit[1]), max(previous[1], conduit[1]) + 1):
                        riser = (conduit[0], y, conduit[2])
                        if dressed.get(riser) != "glow":
                            dressed[riser] = "glow"
                            light_cells += 1
                            light_conduit_cells += 1
                previous = conduit
            connected.update(path)

    # Give each room a stable visual identity without reading source render art.
    # The room name only seeds placement; every shape and material is authored
    # here. All new geometry remains at least 2.25 m above the local floor, and
    # wall treatments only recolor source-derived cells, so navigation is unchanged.
    floor_items = sorted(floors.items())
    damage_cells: set[Cell] = set()
    conduit_cells: set[Cell] = set()
    landmark_cells: set[Cell] = set()
    wall_rib_cells: set[Cell] = set()

    # Battle damage stays on wall surfaces. Random ceiling scars and the extra
    # brass overhead conduit were removed: together with source roof fragments
    # they made the ceiling noisy and obscured which shapes were light fixtures.

    # Collect source-derived boundary-wall cells. Structural bays, damage, and
    # the service landmark below are material treatments only: no new wall or
    # collision cell is introduced.
    wall_candidates: dict[Cell, tuple[int, int]] = {}
    structural_wall_columns: dict[tuple[int, int, int], int] = {}
    max_wall_rise = min(ceiling_clearance_cells - 4, 18)
    for (x, z), floor_y in floor_items:
        for side_x, side_z in ((-1, 0), (1, 0), (0, -1), (0, 1)):
            outside = (x + side_x, z + side_z)
            if outside in floors:
                continue
            for wall_x, wall_z in ((x, z), outside):
                source_wall_ys: list[int] = []
                for rise in range(3, ceiling_clearance_cells):
                    wall = (wall_x, floor_y + rise, wall_z)
                    if cells.get(wall) == "Metal":
                        source_wall_ys.append(wall[1])
                        if rise <= max_wall_rise:
                            wall_candidates.setdefault(wall, (side_x, side_z))
                # A real wall already blocks this X/Z column through torso
                # height. Remember only its highest source cell; a low rail or
                # isolated debris cell must remain open above.
                if (len(source_wall_ys) >= 4 and
                        max(source_wall_ys) - floor_y >= SHIP_WALL_CAP_MIN_RISE_CELLS):
                    key = (wall_x, wall_z, floor_y)
                    structural_wall_columns[key] = max(
                        max(source_wall_ys), structural_wall_columns.get(key, -10**9)
                    )

    # Thin/triangulated source walls often stop in a jagged line below the
    # topology-derived ceiling, exposing the empty world as a black band in a
    # trailing camera. Extend only those already-structural wall columns upward
    # and add their roof-edge cell. This cannot close a doorway: a column with
    # no source wall (or only a low rail) never enters this set.
    wall_cap_cells: set[Cell] = set()
    for (wall_x, wall_z, floor_y), source_top_y in sorted(
            structural_wall_columns.items()):
        ceiling_y = room_ceiling_y
        for y in range(source_top_y + 1, ceiling_y + 1):
            cap = (wall_x, y, wall_z)
            if cap not in dressed:
                dressed[cap] = "Metal"
                wall_cap_cells.add(cap)

    rib_phase = style_number % wall_rib_period_cells
    for wall in sorted(wall_candidates):
        x, _, z = wall
        along = (x - min_x) if long_axis_x else (z - min_z)
        if (along + rib_phase) % wall_rib_period_cells in (0, 1):
            dressed[wall] = "Steel"
            wall_rib_cells.add(wall)

    candidate_items = sorted(wall_candidates.items())
    if candidate_items:
        # A compact irregular scorch patch complements the ceiling scar. Slate
        # wins over generic ribs but never creates a new wall surface.
        damage_wall, damage_side = candidate_items[
            (style_number // 23) % len(candidate_items)
        ]
        wx0, wy0, wz0 = damage_wall
        for wall, side in candidate_items:
            wx, wy, wz = wall
            if side != damage_side:
                continue
            plane_distance = abs(wx - wx0) + abs(wz - wz0)
            if plane_distance <= 4 and abs(wy - wy0) <= 4 and (
                    wx * 13 + wy * 7 + wz * 19 + style_number) % 4 != 0:
                dressed[wall] = "Slate"
                damage_cells.add(wall)

        # A framed blue service-status panel is a repeatable room landmark. The
        # frame is brass and the saturated inset remains visibly source-like,
        # but the ceiling rail owns illumination for the room.
        landmark_wall, landmark_side = candidate_items[
            (style_number // 47 + len(candidate_items) // 2) % len(candidate_items)
        ]
        lx0, ly0, lz0 = landmark_wall
        for wall, side in candidate_items:
            lx, ly, lz = wall
            if side != landmark_side:
                continue
            plane_distance = abs(lx - lx0) + abs(lz - lz0)
            vertical_distance = abs(ly - ly0)
            if plane_distance > 3 or vertical_distance > 3:
                continue
            if plane_distance == 0 and vertical_distance <= 1:
                material = "vox_21"
            elif plane_distance >= 3 or vertical_distance >= 3:
                material = "vox_18"
            else:
                material = "Steel"
            dressed[wall] = material
            landmark_cells.add(wall)

    # Emergency strips are a render-material treatment on source-derived wall
    # cells, never new collision. At sparse positions along the room's dominant
    # axis, look from a boundary deck column into the non-walkable side and
    # recolor up to three existing Metal cells around chest height. Including
    # the boundary column itself handles walkmeshes whose vertical face shares
    # the floor edge rather than occupying the outside neighbour.
    alarm_positions: set[Cell] = set()
    for (x, z), floor_y in sorted(floors.items()):
        along_coordinate = (x - min_x) if long_axis_x else (z - min_z)
        alarm_phase = along_coordinate % alarm_period_cells
        if alarm_phase != alarm_period_cells // 2:
            continue
        for dx, dz in ((-1, 0), (1, 0), (0, -1), (0, 1)):
            outside = (x + dx, z + dz)
            if outside in floors:
                continue
            for wx, wz in ((x, z), outside):
                for rise in (9, 10):
                    wall = (wx, floor_y + rise, wz)
                    if cells.get(wall) == "Metal":
                        alarm_positions.add(wall)
    for wall in alarm_positions:
        dressed[wall] = "vox_18"

    return dressed, {
        "ceiling_cells": ceiling_cells,
        "ceiling_infill_cells": ceiling_infill_cells,
        "ceiling_nonwalkable_surface_cells": ceiling_nonwalkable_surface_cells,
        "ceiling_cleanup_cells": ceiling_cleanup_cells,
        "ceiling_source_footprint_cells": ceiling_source_footprint_cells,
        "light_cells": light_cells,
        "visible_light_cells": visible_light_cells,
        "light_conduit_cells": light_conduit_cells,
        "light_conduit_cover_cells": light_conduit_cover_cells,
        "light_housing_cells": light_housing_cells,
        "light_fixtures": light_fixtures,
        "ceiling_beam_cells": ceiling_beam_cells,
        "floor_trim_cells": floor_trim_cells,
        "hazard_cells": hazard_cells,
        "alarm_cells": len(alarm_positions),
        "wall_rib_cells": len(wall_rib_cells),
        "wall_cap_cells": len(wall_cap_cells),
        "damage_cells": len(damage_cells),
        "conduit_cells": len(conduit_cells),
        "landmark_cells": len(landmark_cells),
    }


def greedy_boxes(cells: dict[Cell, str]) -> list[tuple[int, int, int, int, int, int, str]]:
    """Cover same-material cells with deterministic axis-aligned boxes."""

    left = dict(cells)
    boxes: list[tuple[int, int, int, int, int, int, str]] = []
    for x, y, z in sorted(cells, key=lambda p: (p[1], p[0], p[2])):
        key = (x, y, z)
        if key not in left:
            continue
        material = left[key]
        size_z = 1
        while left.get((x, y, z + size_z)) == material:
            size_z += 1

        def row_free(xx: int, yy: int) -> bool:
            return all(left.get((xx, yy, z + dz)) == material for dz in range(size_z))

        size_y = 1
        while row_free(x, y + size_y):
            size_y += 1

        def slab_free(xx: int) -> bool:
            return all(row_free(xx, y + dy) for dy in range(size_y))

        size_x = 1
        while slab_free(x + size_x):
            size_x += 1
        for dx in range(size_x):
            for dy in range(size_y):
                for dz in range(size_z):
                    del left[(x + dx, y + dy, z + dz)]
        boxes.append((x, y, z, size_x, size_y, size_z, material))
    return boxes


def render_grid8_template(
    cells: dict[Cell, str], *, source_name: str, source_sha256: str
) -> tuple[str, Cell, Cell, int]:
    """Render cells as a rebased Phyxel grid-8 template."""

    if not cells:
        raise ValueError("cannot render an empty room template")
    origin = tuple(min(cell[axis] for cell in cells) for axis in range(3))
    rebased = {
        (x - origin[0], y - origin[1], z - origin[2]): material
        for (x, y, z), material in cells.items()
    }
    bounds = tuple(max(cell[axis] for cell in rebased) + 1 for axis in range(3))
    boxes = greedy_boxes(rebased)
    lines = [
        "# grid: 8",
        "# local-only derivative; do not redistribute",
        f"# source_room: {source_name}",
        f"# source_sha256: {source_sha256}",
        "# coordinate_map: kotor(x,y,z) -> phyxel(x,z,y)",
        f"# world_origin_cells: {origin[0]} {origin[1]} {origin[2]}",
        f"# bounds_cells: {bounds[0]} {bounds[1]} {bounds[2]}",
        "",
    ]
    for x, y, z, sx, sy, sz, material in boxes:
        if sx == sy == sz == 1:
            lines.append(f"V {x} {y} {z} {material}")
        else:
            lines.append(f"B {x} {y} {z} {sx} {sy} {sz} {material}")
    return "\n".join(lines) + "\n", origin, bounds, len(boxes)


def _sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _file_sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def _xyz(value: object) -> list[float]:
    return [float(getattr(value, axis)) for axis in ("x", "y", "z")]


def _resref(value: object) -> str:
    text = str(value)
    # PyKotor's ResRef.__str__ is the raw value; this fallback keeps the
    # manifest readable if that implementation changes.
    return text.removeprefix("ResRef(").removesuffix(")")


def _instance_record(instance: object) -> dict[str, object]:
    record: dict[str, object] = {}
    for name in ("resref", "tag", "bearing", "linked_to", "linked_to_module"):
        if not hasattr(instance, name):
            continue
        value = getattr(instance, name)
        if name in ("resref", "linked_to_module"):
            value = _resref(value)
        elif hasattr(value, "value") and not isinstance(value, (str, bytes)):
            value = value.value
        record[name] = value
    if hasattr(instance, "position"):
        record["position_kotor"] = _xyz(instance.position)
        record["position_phyxel"] = list(kotor_to_phyxel(_xyz(instance.position)))
    if hasattr(instance, "geometry"):
        points = [list(kotor_to_phyxel(_xyz(point))) for point in instance.geometry]
        record["geometry_phyxel_local"] = points
    return record


def _door_blueprint_record(blueprint: object, source_data: bytes) -> dict[str, object]:
    """Serialize gameplay-relevant UTD metadata without extracting the asset."""

    def value(name: str, default: object = None) -> object:
        result = getattr(blueprint, name, default)
        if hasattr(result, "value") and not isinstance(result, (str, bytes)):
            result = result.value
        return result

    scripts = {}
    for name in ("on_click", "on_closed", "on_lock", "on_open", "on_open_failed", "on_unlock"):
        script = _resref(value(name, ""))
        if script:
            scripts[name] = script

    return {
        "sha256": _sha256(source_data),
        "locked": bool(value("locked", False)),
        "lockable": bool(value("lockable", False)),
        "key_required": bool(value("key_required", False)),
        "key_name": _resref(value("key_name", "")),
        "auto_remove_key": bool(value("auto_remove_key", False)),
        "open_state": int(value("open_state", 0)),
        "plot": bool(value("plot", False)),
        "scripts": scripts,
    }


def _resource_or_raise(installation: object, resref: str, restype: object) -> object:
    result = installation.resource(resref, restype)
    if result is None:
        raise FileNotFoundError(f"KOTOR resource not found: {resref}.{restype.extension}")
    return result


def _load_pykotor() -> dict[str, object]:
    try:
        from pykotor.extract.installation import Installation
        from pykotor.resource.formats.bwm import read_bwm
        from pykotor.resource.formats.lyt import read_lyt
        from pykotor.resource.formats.mdl import read_mdl
        from pykotor.resource.generics.git import read_git
        from pykotor.resource.generics.ifo import read_ifo
        from pykotor.resource.generics.utd import read_utd
        from pykotor.resource.type import ResourceType
    except ImportError as exc:
        raise RuntimeError(
            "PyKotor is required. Run with: uv run --with-requirements "
            "tools/kotor/kotor_requirements.txt python tools/kotor/kotor_import.py ..."
        ) from exc
    return {
        "Installation": Installation,
        "ResourceType": ResourceType,
        "read_bwm": read_bwm,
        "read_git": read_git,
        "read_ifo": read_ifo,
        "read_lyt": read_lyt,
        "read_mdl": read_mdl,
        "read_utd": read_utd,
    }


def _module_resref(module_name: str) -> str:
    return module_name[4:] if module_name.lower().startswith("end_") else module_name


def _room_triangles(bwm: object) -> list[SurfaceTriangle]:
    triangles: list[SurfaceTriangle] = []
    for face in bwm.faces:
        material = "Steel" if face.material.walkable() else "Metal"
        triangles.append(
            SurfaceTriangle(
                kotor_to_phyxel(_xyz(face.v1)),
                kotor_to_phyxel(_xyz(face.v2)),
                kotor_to_phyxel(_xyz(face.v3)),
                material,
            )
        )
    return triangles


def _quaternion_rotate(point: Vec3, quaternion: Sequence[float]) -> Vec3:
    """Rotate a point by a normalized (x, y, z, w) quaternion."""

    qx, qy, qz, qw = (float(value) for value in quaternion)
    magnitude = math.sqrt(qx * qx + qy * qy + qz * qz + qw * qw)
    if magnitude <= 1e-12:
        return point
    qx, qy, qz, qw = (
        qx / magnitude,
        qy / magnitude,
        qz / magnitude,
        qw / magnitude,
    )
    px, py, pz = point
    tx = 2.0 * (qy * pz - qz * py)
    ty = 2.0 * (qz * px - qx * pz)
    tz = 2.0 * (qx * py - qy * px)
    return (
        px + qw * tx + (qy * tz - qz * ty),
        py + qw * ty + (qz * tx - qx * tz),
        pz + qw * tz + (qx * ty - qy * tx),
    )


def _transform_mdl_point(
    point: Vec3, node: object, parent_by_id: dict[int, object]
) -> Vec3:
    """Apply a room MDL node's local-to-root transform chain to one point."""

    transformed = point
    current: object | None = node
    visited: set[int] = set()
    while current is not None:
        identity = id(current)
        if identity in visited:
            raise ValueError("MDL node hierarchy contains a cycle")
        visited.add(identity)
        orientation = getattr(current, "orientation", None)
        if orientation is not None:
            transformed = _quaternion_rotate(
                transformed,
                (
                    float(orientation.x),
                    float(orientation.y),
                    float(orientation.z),
                    float(orientation.w),
                ),
            )
        position = getattr(current, "position", None)
        if position is not None:
            px, py, pz = _xyz(position)
            transformed = (
                transformed[0] + px,
                transformed[1] + py,
                transformed[2] + pz,
            )
        current = parent_by_id.get(identity)
    return transformed


def _render_shell_material(texture_name: str) -> str:
    """Map source texture semantics to a small original Phyxel material set."""

    name = texture_name.lower()
    if "lit" in name:
        return "vox_21"  # non-emissive status-panel blue
    if "red" in name or "trim" in name:
        return "vox_18"  # warm structural/hazard accent
    if "dust" in name or "blst" in name or "damage" in name:
        return "Slate"
    if "flr" in name:
        return "Steel"
    return "Metal"


def _triangle_candidate_cell_count(points: Sequence[Vec3]) -> int:
    epsilon = 1e-6
    counts = []
    for axis in range(3):
        low = math.floor(
            (min(point[axis] for point in points) - epsilon) / VOXEL_SIZE_METRES
        )
        high = math.floor(
            (max(point[axis] for point in points) + epsilon) / VOXEL_SIZE_METRES
        )
        counts.append(high - low + 1)
    return counts[0] * counts[1] * counts[2]


def _room_render_shell_triangles(
    mdl: object, layout_position_kotor: Vec3
) -> tuple[list[SurfaceTriangle], dict[str, int]]:
    """Extract collision-safe vertical room surfaces from a private render MDL.

    The local output keeps geometry only; no source textures, UVs, lightmaps, or
    material files are copied. Background geometry, NULL helper meshes, floors,
    and ceilings are excluded. The existing topology-derived ceiling and floor
    therefore remain authoritative while real wall silhouettes close and detail
    the black walkmesh boundary gaps.
    """

    nodes = list(mdl.all_nodes())
    parent_by_id = {
        id(child): node
        for node in nodes
        for child in getattr(node, "children", [])
    }
    triangles: list[SurfaceTriangle] = []
    stats = {
        "meshes_seen": 0,
        "meshes_emitted": 0,
        "meshes_background_skipped": 0,
        "meshes_null_skipped": 0,
        "triangles_seen": 0,
        "triangles_horizontal_skipped": 0,
        "triangles_oversized_skipped": 0,
        "triangles_emitted": 0,
    }
    base = layout_position_kotor
    for node in nodes:
        mesh = getattr(node, "mesh", None)
        if mesh is None or not getattr(mesh, "render", False):
            continue
        stats["meshes_seen"] += 1
        if getattr(mesh, "background_geometry", False):
            stats["meshes_background_skipped"] += 1
            continue
        texture_name = str(getattr(mesh, "texture_1", ""))
        if not texture_name or texture_name.upper() == "NULL":
            stats["meshes_null_skipped"] += 1
            continue
        vertices = getattr(mesh, "vertex_positions", [])
        faces = getattr(mesh, "faces", [])
        if not vertices or not faces:
            continue
        stats["meshes_emitted"] += 1
        transformed_vertices = []
        for vertex in vertices:
            local = _transform_mdl_point(_xyz(vertex), node, parent_by_id)
            transformed_vertices.append(
                kotor_to_phyxel(
                    (local[0] + base[0], local[1] + base[1], local[2] + base[2])
                )
            )
        material = _render_shell_material(texture_name)
        for face in faces:
            stats["triangles_seen"] += 1
            points = (
                transformed_vertices[int(face.v1)],
                transformed_vertices[int(face.v2)],
                transformed_vertices[int(face.v3)],
            )
            ab = tuple(points[1][axis] - points[0][axis] for axis in range(3))
            ac = tuple(points[2][axis] - points[0][axis] for axis in range(3))
            normal = (
                ab[1] * ac[2] - ab[2] * ac[1],
                ab[2] * ac[0] - ab[0] * ac[2],
                ab[0] * ac[1] - ab[1] * ac[0],
            )
            normal_length = math.sqrt(sum(value * value for value in normal))
            if normal_length <= 1e-10:
                continue
            if abs(normal[1] / normal_length) > RENDER_SHELL_HORIZONTAL_NORMAL_CUTOFF:
                stats["triangles_horizontal_skipped"] += 1
                continue
            if (
                _triangle_candidate_cell_count(points)
                > RENDER_SHELL_MAX_TRIANGLE_CANDIDATE_CELLS
            ):
                stats["triangles_oversized_skipped"] += 1
                continue
            triangles.append(SurfaceTriangle(*points, material))
            if len(triangles) > RENDER_SHELL_MAX_TRIANGLES_PER_ROOM:
                raise ValueError("room render shell exceeds the hard triangle limit")
    stats["triangles_emitted"] = len(triangles)
    return triangles, stats


def plan_original_ship_props(
    manifest: dict[str, object], *, vertical_offset_metres: float
) -> list[dict[str, object]]:
    """Promote safe source anchors into original Phyxel physical storytelling.

    Only position, bearing, and broad placement category are used. The visible
    templates are checked-in original assets; source model/texture resources are
    neither opened nor copied. Counts are capped so malformed or modded inputs
    cannot flood the level with collision geometry.
    """

    structures: list[dict[str, object]] = []
    counts = {template: 0 for template, _, _ in ORIGINAL_PROP_RULES}
    for module in manifest.get("modules", []):
        if not isinstance(module, dict):
            continue
        instances = module.get("instances", {})
        if not isinstance(instances, dict):
            continue
        placeables = instances.get("placeables", [])
        if not isinstance(placeables, list):
            continue
        for record in placeables:
            if not isinstance(record, dict):
                continue
            resref = str(record.get("resref", "")).lower()
            selected = next(
                (
                    (template, limit)
                    for template, resrefs, limit in ORIGINAL_PROP_RULES
                    if resref in resrefs and counts[template] < limit
                ),
                None,
            )
            position = record.get("position_phyxel")
            if selected is None or not isinstance(position, list) or len(position) != 3:
                continue
            template, _ = selected
            if not all(isinstance(value, (int, float)) and math.isfinite(value)
                       for value in position):
                continue
            bearing = float(record.get("bearing", 0.0))
            if not math.isfinite(bearing):
                bearing = 0.0
            rotation = int(round(math.degrees(bearing) / 90.0) * 90) % 360
            # Align the authored grid-8 prop to the same global lattice as the
            # imported room templates while moving it by at most 6.25 cm.
            snapped = [
                round(float(position[0]) * VOXELS_PER_METRE) / VOXELS_PER_METRE,
                round((float(position[1]) + vertical_offset_metres) * VOXELS_PER_METRE)
                / VOXELS_PER_METRE,
                round(float(position[2]) * VOXELS_PER_METRE) / VOXELS_PER_METRE,
            ]
            counts[template] += 1
            structures.append(
                {
                    "type": "template",
                    "id": f"original_ship_prop_{len(structures) + 1:02d}",
                    "template": template,
                    "position": {"x": snapped[0], "y": snapped[1], "z": snapped[2]},
                    "rotation": rotation,
                    "snap": False,
                }
            )
    return structures


def plan_opening_footlocker(
    manifest: dict[str, object], *, vertical_offset_metres: float
) -> list[dict[str, object]]:
    """Promote the source opening-footlocker anchor into original gameplay.

    Only its transform and broad container meaning are retained. Contents,
    labels, events, and the visible grid-8 crate are original Phyxel authoring.
    """

    for module in manifest.get("modules", []):
        if not isinstance(module, dict):
            continue
        instances = module.get("instances", {})
        if not isinstance(instances, dict):
            continue
        for record in instances.get("placeables", []):
            if not isinstance(record, dict) or str(record.get("resref", "")).lower() != "footlker001":
                continue
            source = record.get("position_phyxel")
            if not isinstance(source, list) or len(source) != 3:
                continue
            if not all(isinstance(v, (int, float)) and math.isfinite(v) for v in source):
                continue
            bearing = float(record.get("bearing", 0.0))
            if not math.isfinite(bearing):
                bearing = 0.0
            rotation = int(round(math.degrees(bearing) / 90.0) * 90) % 360
            anchor = [
                round(float(source[0]) * VOXELS_PER_METRE) / VOXELS_PER_METRE,
                round((float(source[1]) + vertical_offset_metres) * VOXELS_PER_METRE)
                / VOXELS_PER_METRE,
                round(float(source[2]) * VOXELS_PER_METRE) / VOXELS_PER_METRE,
            ]
            # The original crate is centred on its anchor, 0.75 m high/deep,
            # with its latch on local +Z. Put the interaction point just outside
            # that face so the static crate does not occlude its own F15 ray.
            radians = math.radians(rotation)
            front_x = 0.55 * math.sin(radians)
            front_z = 0.55 * math.cos(radians)
            return [{
                "id": "opening_footlocker",
                "name": "Crew Footlocker",
                "position": {
                    "x": anchor[0] + front_x,
                    "y": anchor[1] + 0.45,
                    "z": anchor[2] + front_z,
                },
                "rotation": rotation,
                "capacity": 9,
                "interaction_radius": 2.5,
                "view_angle_half": 100.0,
                "contents": [
                    {"item": "short_sword", "count": 1},
                    {"item": "health_potion", "count": 2},
                ],
                "open_event": "opening_footlocker_opened",
                "empty_event": "opening_footlocker_emptied",
            }]
    return []


def plan_original_door_frames(
    manifest: dict[str, object], *, vertical_offset_metres: float
) -> list[dict[str, object]]:
    """Frame validated private door anchors with original Phyxel art.

    Door records contribute only position, bearing, and the broad fact that the
    opening is a portal.  The visible grid-8 frame is an original checked-in
    asset with a full three-metre clear route; this pass intentionally does not
    infer a lock, leaf, script, or source-model dimensions.  Nearly coincident
    same-axis records at a module seam collapse to one frame.
    """

    candidates: list[tuple[list[float], int]] = []
    for module in manifest.get("modules", []):
        if not isinstance(module, dict):
            continue
        instances = module.get("instances", {})
        if not isinstance(instances, dict):
            continue
        doors = instances.get("doors", [])
        if not isinstance(doors, list):
            continue
        for record in doors:
            if not isinstance(record, dict):
                continue
            position = record.get("position_phyxel")
            if not isinstance(position, list) or len(position) != 3:
                continue
            if not all(
                isinstance(value, (int, float)) and math.isfinite(value)
                for value in position
            ):
                continue
            bearing = record.get("bearing", 0.0)
            if not isinstance(bearing, (int, float)) or not math.isfinite(bearing):
                bearing = 0.0
            rotation = int(round(math.degrees(float(bearing)) / 90.0) * 90) % 360
            snapped = [
                round(float(position[0]) * VOXELS_PER_METRE) / VOXELS_PER_METRE,
                round((float(position[1]) + vertical_offset_metres) * VOXELS_PER_METRE)
                / VOXELS_PER_METRE,
                round(float(position[2]) * VOXELS_PER_METRE) / VOXELS_PER_METRE,
            ]
            candidates.append((snapped, rotation))

    unique: list[tuple[list[float], int]] = []
    for position, rotation in candidates[:64]:
        duplicate = any(
            existing_rotation % 180 == rotation % 180
            and abs(existing[1] - position[1]) <= 0.5
            and math.hypot(existing[0] - position[0], existing[2] - position[2]) <= 0.5
            for existing, existing_rotation in unique
        )
        if not duplicate:
            unique.append((position, rotation))

    return [
        {
            "type": "template",
            "id": f"original_ship_door_frame_{index:02d}",
            "template": "ship_bulkhead_frame",
            "position": {"x": position[0], "y": position[1], "z": position[2]},
            "rotation": rotation,
            "snap": False,
        }
        for index, (position, rotation) in enumerate(unique, start=1)
    ]


def build_game_definition(
    manifest: dict[str, object], *, vertical_offset_metres: float,
    basic_structure_only: bool = False,
) -> dict[str, object]:
    """Create a playable greybox definition from an import manifest."""

    modules = manifest["modules"]
    rooms = [room for module in modules for room in module["rooms"]]
    structural_rooms = [room for room in rooms if room.get("template", {}).get("relative_path")]
    if not structural_rooms:
        raise ValueError("manifest has no structural room templates")

    structures = []
    for room in structural_rooms:
        spawn = list(room["template"]["spawn_metres"])
        spawn[1] += vertical_offset_metres
        room_bounds = room["bounds_phyxel_metres"]
        ceiling_min_y = max(
            room_bounds["min"][1] + vertical_offset_metres,
            room_bounds["max"][1] + vertical_offset_metres - 1.0,
        )
        structure = {
            "type": "template",
            "template": room["name"],
            "path": room["template"]["relative_path"],
            "position": {"x": spawn[0], "y": spawn[1], "z": spawn[2]},
            "rotation": 0,
            "snap": False,
        }
        if not basic_structure_only:
            # Keep the top shell collidable while preventing its decorative,
            # unreachable cap from manufacturing navigation surfaces.
            structure["navigation"] = {
                "surface": "exclude",
                "bounds": {
                    "min": {
                        "x": room_bounds["min"][0],
                        "y": ceiling_min_y,
                        "z": room_bounds["min"][2],
                    },
                    "max": {
                        "x": room_bounds["max"][0],
                        "y": room_bounds["max"][1] + vertical_offset_metres,
                        "z": room_bounds["max"][2],
                    },
                },
            }
        structures.append(structure)

    if not basic_structure_only:
        structures.extend(
            plan_original_ship_props(
                manifest, vertical_offset_metres=vertical_offset_metres,
            )
        )
        structures.extend(
            plan_original_door_frames(
                manifest, vertical_offset_metres=vertical_offset_metres,
            )
        )
        containers = plan_opening_footlocker(
            manifest, vertical_offset_metres=vertical_offset_metres,
        )
    else:
        containers = []

    mins = [
        min(room["bounds_phyxel_metres"]["min"][axis] for room in structural_rooms)
        for axis in range(3)
    ]
    maxs = [
        max(room["bounds_phyxel_metres"]["max"][axis] for room in structural_rooms)
        for axis in range(3)
    ]
    mins[1] += vertical_offset_metres
    maxs[1] += vertical_offset_metres
    chunk_min = [math.floor(value / 32.0) for value in mins]
    chunk_max = [math.floor(value / 32.0) for value in maxs]

    entry = modules[0]["entry"]
    player = list(entry["position_phyxel"])
    player[1] += vertical_offset_metres + 0.25
    yaw_degrees = math.degrees(float(entry["direction_radians"]))

    if basic_structure_only:
        # The topology study is intentionally an empty editor scene: no props,
        # actors, furniture, doors or story systems can obscure shell review.
        # Include an extra vertical margin because generated ceilings sit above
        # the source walkmesh bounds used for the X/Z extents.
        chunk_max[1] = math.floor((maxs[1] + 4.0) / 32.0)
        return {
            "name": "Endar Spire Topology Study",
            "description": (
                "Minimal walkmesh-derived ship structure; no source render geometry."
            ),
            "version": "0.1.0-topology-only",
            "world": {
                "type": "Empty",
                "seed": 3956,
                "streaming": False,
                "flora": False,
                "from": {"x": chunk_min[0], "y": chunk_min[1], "z": chunk_min[2]},
                "to": {"x": chunk_max[0], "y": chunk_max[1], "z": chunk_max[2]},
            },
            "navigation": {
                "materials": {
                    "Steel": "include",
                    "Metal": "include",
                    "MetalCeiling": "exclude",
                },
            },
            "structures": structures,
            "camera": {
                "mode": "free",
                "position": {
                    "x": player[0],
                    "y": player[1] + 1.5,
                    "z": player[2],
                },
                "yaw": yaw_degrees,
                "pitch": -5.0,
            },
            "dayNight": {"enabled": False, "timeOfDay": 12.0},
        }

    def first_instance(collection: str, resref: str) -> dict[str, object] | None:
        for module in modules:
            instances = module.get("instances", {})
            if not isinstance(instances, dict):
                continue
            records = instances.get(collection, [])
            if not isinstance(records, list):
                continue
            for record in records:
                if isinstance(record, dict) and record.get("resref") == resref:
                    return record
        return None

    def matching_instances(collection: str, resref: str) -> list[dict[str, object]]:
        matches: list[dict[str, object]] = []
        for module in modules:
            instances = module.get("instances", {})
            if not isinstance(instances, dict):
                continue
            records = instances.get(collection, [])
            if not isinstance(records, list):
                continue
            matches.extend(
                record
                for record in records
                if isinstance(record, dict) and record.get("resref") == resref
            )
        return matches

    def module_instances(
        module_name: str, collection: str, resref: str
    ) -> list[dict[str, object]]:
        for module in modules:
            if module.get("name") != module_name:
                continue
            instances = module.get("instances", {})
            if not isinstance(instances, dict):
                return []
            records = instances.get(collection, [])
            if not isinstance(records, list):
                return []
            return [
                record
                for record in records
                if isinstance(record, dict) and record.get("resref") == resref
            ]
        return []

    def offset_position(record: dict[str, object], lift: float = 0.0) -> dict[str, float]:
        position = record["position_phyxel"]
        return {
            "x": float(position[0]),
            "y": float(position[1]) + vertical_offset_metres + lift,
            "z": float(position[2]),
        }

    # Door instance positions are model centres. The original Phyxel bulkhead
    # template is three metres wide with its hinge at local X=0, so convert the
    # source bearing into the equivalent hinge transform. Only the two opening
    # route doors are promoted in this vertical slice; the manifest retains all
    # placements for later expansion.
    doors: list[dict[str, object]] = []
    for source_id in ("end_door02", "end_door05"):
        source = first_instance("doors", source_id)
        if source is None:
            continue
        center = offset_position(source)
        bearing = float(source.get("bearing", 0.0))
        rotation = int(round(math.degrees(bearing) / 90.0) * 90) % 360
        half_width = 1.5
        doors.append(
            {
                "id": f"opening_{source_id}",
                "template": "door_ship_bulkhead",
                "position": {
                    "x": center["x"] - math.cos(bearing) * half_width,
                    "y": center["y"],
                    "z": center["z"] + math.sin(bearing) * half_width,
                },
                "rotation": rotation,
                "openAngle": 90.0,
                "swingSpeed": 120.0,
                "thickness": 2,
                # end_door02 is story-locked in the source UTD and its on-open
                # script controls the opening beat. Recreate that gate with a
                # data-driven dialogue action below. end_door05 stays unlocked
                # for now because its source record requires story scripting
                # but declares no inventory key name.
                "locked": source_id == "end_door02",
                "sourceBlueprint": source.get("blueprint", {}),
            }
        )

    # This is intentionally a newly authored approximation of the opening beat,
    # not extracted dialogue or script data.  The source installation supplies
    # only placement metadata; the generated derivative remains private.
    npcs: list[dict[str, object]] = []
    objectives: list[dict[str, object]] = []
    triggers: list[dict[str, object]] = []
    shipmate = first_instance("creatures", "end_trask")
    if shipmate is not None:
        npcs.append(
            {
                "name": "Trask",
                # Reusable generated-game contract: this follower participates
                # in direct player selection/action queues and companion AI
                # policy instead of remaining a presentation-only NPC.
                "controllable": True,
                "aiPolicy": "manual",
                "position": offset_position(shipmate, lift=0.25),
                # The opening companion is a real NavGraph-following party guide,
                # not a dialogue prop. Follow mode routes around the imported
                # geometry and honors runtime door blockers.
                "behavior": "follow",
                # KOTOR's centred camera needs a readable party formation rather
                # than two bodies stacked on the same view axis. The shared
                # follow behavior rotates this local slot with the player and
                # falls back to the centreline when a narrow corridor cannot
                # support it.
                "follow": {
                    "target": "player",
                    "distance": 0.75,
                    "repathDistance": 1.0,
                    "teleportDistance": 40.0,
                    "lateralOffset": 1.25,
                    "trailingOffset": 2.5,
                },
                "appearance": ship_crew_appearance(companion=True),
                "invulnerable": True,
                "torch": "never",
                "dialogue": {
                    "id": "opening_briefing",
                    "startNodeId": "wake",
                    "nodes": [
                        {
                            "id": "wake",
                            "speaker": "Trask",
                            "text": (
                                "You're awake. The ship is under attack, and the command deck "
                                "needs every available hand."
                            ),
                            "choices": [
                                {"text": "I'm ready. Lead the way.", "targetNodeId": "move"},
                                {"text": "What happened?", "targetNodeId": "explain"},
                            ],
                        },
                        {
                            "id": "explain",
                            "speaker": "Trask",
                            "text": (
                                "An enemy boarding party hit us without warning. We need to move "
                                "before they cut off the corridor."
                            ),
                            "nextNodeId": "move",
                        },
                        {
                            "id": "move",
                            "speaker": "Trask",
                            "text": "Stay close and make for the command deck.",
                            "actions": [
                                {"type": "unlock_door", "id": "opening_end_door02"},
                                {"type": "complete_objective", "id": "meet_shipmate"},
                                {"type": "reveal_objective", "id": "leave_quarters"},
                            ],
                        },
                    ],
                },
            }
        )
        objectives.extend(
            [
                {
                    "id": "meet_shipmate",
                    "title": "Speak with your shipmate",
                    "description": "Find out why the ship is on alert.",
                    "category": "main",
                    "priority": 100,
                },
                {
                    "id": "leave_quarters",
                    "title": "Leave the crew quarters",
                    "description": "Enter the corridor and head toward the command deck.",
                    "category": "main",
                    "priority": 90,
                    "hidden": True,
                },
                {
                    "id": "reach_command",
                    "title": "Reach the command deck",
                    "description": "Cross the damaged ship and find the surviving crew.",
                    "category": "main",
                    "priority": 80,
                    "hidden": True,
                },
            ]
        )

    # The first source-aligned boarding pair supplies placement only. Their
    # names, stats, objective text, trigger semantics, and combat tuning are
    # newly authored for this private voxel study.
    first_boarders = matching_instances("creatures", "n_sithsoldier004")[:2]
    boarder_ids: list[str] = []
    for index, boarder in enumerate(first_boarders):
        name = f"Boarder {'Alpha' if index == 0 else 'Beta'}"
        entity_id = f"npc_{name}"
        boarder_ids.append(entity_id)
        npcs.append(
            {
                "name": name,
                "position": offset_position(boarder, lift=0.25),
                "behavior": "ranged",
                "weapon": "energy_pistol",
                # The authored group trigger extends ten metres beyond the
                # source placements. Keep autonomous sight inside that volume
                # so ranged AI cannot start an unscoped encounter first.
                "aggro_range": 8.0,
                "preferred_range": 8.0,
                "fire_cooldown": 1.15,
                "hostile": True,
                "faction": "boarders",
                "appearance": boarder_appearance(),
                "maxHealth": 10,
                "torch": "never",
            }
        )

    # The second module ends at the escape-pod room. Five source-placed troops
    # form its final squad; all names, stats, quest text, and encounter semantics
    # below are newly authored. The source contributes positions only.
    escape_pod = first_instance("placeables", "end_pod")
    escape_troops = (
        module_instances("end_m01ab", "creatures", "g_sithtroop002")
        + module_instances("end_m01ab", "creatures", "g_sithtroop004")
    )[:5]
    has_escape_sequence = escape_pod is not None and len(escape_troops) == 5
    escape_guard_ids: list[str] = []
    if has_escape_sequence:
        for index, guard in enumerate(escape_troops, start=1):
            name = f"Escape Guard {index}"
            entity_id = f"npc_{name}"
            escape_guard_ids.append(entity_id)
            npcs.append(
                {
                    "name": name,
                    "position": offset_position(guard, lift=0.25),
                    "behavior": "idle",
                    "hostile": True,
                    "faction": "boarders",
                    "appearance": boarder_appearance(),
                    "maxHealth": 10,
                    "torch": "never",
                }
            )

        objectives.extend(
            [
                {
                    "id": "reach_escape_pods",
                    "title": "Reach the escape deck",
                    "description": "Leave the command deck and find a surviving escape pod.",
                    "category": "main",
                    "priority": 70,
                    "hidden": True,
                },
                {
                    "id": "clear_escape_pods",
                    "title": "Secure the escape-pod room",
                    "description": "Defeat the boarding squad guarding the last usable pod.",
                    "category": "main",
                    "priority": 65,
                    "hidden": True,
                },
                {
                    "id": "launch_escape_pod",
                    "title": "Launch the escape pod",
                    "description": "Use the pod controls to abandon the stricken ship.",
                    "category": "main",
                    "priority": 60,
                    "hidden": True,
                },
            ]
        )

    if len(boarder_ids) == 2:
        reach_command_index = next(
            (
                index
                for index, objective in enumerate(objectives)
                if objective.get("id") == "reach_command"
            ),
            len(objectives),
        )
        objectives.insert(
            reach_command_index,
            {
                "id": "repel_boarders",
                "title": "Repel the boarding party",
                "description": "Clear the first occupied corridor before continuing.",
                "category": "main",
                "priority": 85,
                "hidden": True,
            },
        )

    quarters_exit = first_instance("triggers", "end_trig02")
    if quarters_exit is not None and shipmate is not None:
        base = offset_position(quarters_exit)
        geometry = quarters_exit.get("geometry_phyxel_local", [])
        if isinstance(geometry, list) and geometry:
            xs = [base["x"] + float(point[0]) for point in geometry]
            zs = [base["z"] + float(point[2]) for point in geometry]
            triggers.append(
                {
                    "id": "leave_quarters",
                    "when": {
                        "event": "entity_reached_region",
                        "entity": "player",
                        "region": {
                            "from": {
                                "x": min(xs),
                                "y": base["y"] - 1.0,
                                "z": min(zs),
                            },
                            "to": {
                                "x": max(xs),
                                "y": base["y"] + 3.0,
                                "z": max(zs),
                            },
                        },
                    },
                    "then": [
                        {"type": "complete_objective", "id": "leave_quarters"},
                    {
                        "type": "reveal_objective",
                        "id": "repel_boarders" if len(boarder_ids) == 2 else "reach_command",
                    },
                    ],
                    "once": True,
                }
            )

    if len(boarder_ids) == 2:
        boarder_positions = [offset_position(record) for record in first_boarders]
        # Generated games give authored enemy participants an 8 m sight aggro
        # radius. Arm the group encounter before that radius so a near member
        # cannot start a one-enemy fight and emit combat_victory while its mate
        # is still alive.
        margin = ENCOUNTER_ACTIVATION_MARGIN_METRES
        encounter_from = {
            "x": min(position["x"] for position in boarder_positions) - margin,
            "y": min(position["y"] for position in boarder_positions) - 1.0,
            "z": min(position["z"] for position in boarder_positions) - margin,
        }
        encounter_to = {
            "x": max(position["x"] for position in boarder_positions) + margin,
            "y": max(position["y"] for position in boarder_positions) + 3.0,
            "z": max(position["z"] for position in boarder_positions) + margin,
        }
        triggers.extend(
            [
                {
                    "id": "first_boarding_party",
                    "when": {
                        "event": "entity_reached_region",
                        "entity": "player",
                        "region": {"from": encounter_from, "to": encounter_to},
                    },
                    "then": [
                        {
                            "type": "start_combat",
                            "encounter_id": "first_boarding_party",
                            "participants": [
                                {"entity_id": "player", "player_side": True},
                                *(
                                    {"entity_id": entity_id, "initiative_bonus": 1}
                                    for entity_id in boarder_ids
                                ),
                            ],
                        }
                    ],
                    "once": True,
                },
                {
                    "id": "first_boarding_party_defeated",
                    "when": {
                        "event": "combat_victory",
                        "encounter_id": "first_boarding_party",
                    },
                    "then": [
                        {"type": "complete_objective", "id": "repel_boarders"},
                        {"type": "reveal_objective", "id": "reach_command"},
                    ],
                    "once": True,
                },
            ]
        )

    command_survivor = first_instance("creatures", "p_carth001")
    if command_survivor is not None and shipmate is not None:
        command = offset_position(command_survivor)
        # The source creature placement identifies the command-deck survivor,
        # but the presentation and dialogue below are newly authored for this
        # private study.  Requiring this conversation avoids silently turning a
        # major story hand-off into a region-triggered quest update.
        command_survivor_definition = {
                "name": "Carth",
                "position": offset_position(command_survivor, lift=0.25),
                "appearance": ship_crew_appearance(companion=True),
                "invulnerable": True,
                "torch": "never",
                "dialogue": {
                    "id": "command_deck_report",
                    "startNodeId": "report",
                    "nodes": [
                        {
                            "id": "report",
                            "speaker": "Carth",
                            "text": (
                                "The bridge is lost. Our priority passenger escaped, but this "
                                "ship will not survive much longer."
                            ),
                            "choices": [
                                {
                                    "text": "Where do we go?",
                                    "targetNodeId": "orders",
                                },
                                {
                                    "text": "What happened on the bridge?",
                                    "targetNodeId": "situation",
                                },
                            ],
                        },
                        {
                            "id": "situation",
                            "speaker": "Carth",
                            "text": (
                                "The boarding force overwhelmed the command crew. There is no "
                                "time to retake it."
                            ),
                            "nextNodeId": "orders",
                        },
                        {
                            "id": "orders",
                            "speaker": "Carth",
                            "text": "Head for the escape deck. I will follow if I can.",
                            "actions": [
                                {"type": "give_item", "id": "energy_pistol", "count": 1},
                                {"type": "equip_item", "id": "energy_pistol"},
                                {
                                    "type": "complete_objective",
                                    "id": "receive_escape_orders",
                                },
                                *(
                                    [
                                        {
                                            "type": "reveal_objective",
                                            "id": "reach_escape_pods",
                                        }
                                    ]
                                    if has_escape_sequence
                                    else [{"type": "show_victory"}]
                                ),
                            ],
                        },
                    ],
                },
            }
        escape_guard_index = next(
            (
                index for index, npc in enumerate(npcs)
                if str(npc.get("name", "")).startswith("Escape Guard ")
            ),
            len(npcs),
        )
        npcs.insert(escape_guard_index, command_survivor_definition)
        command_objective = {
            "id": "receive_escape_orders",
            "title": "Report to the bridge survivor",
            "description": "Find out how to abandon the stricken ship.",
            "category": "main",
            "priority": 75,
            "hidden": True,
        }
        escape_objective_index = next(
            (
                index for index, objective in enumerate(objectives)
                if objective.get("id") == "reach_escape_pods"
            ),
            len(objectives),
        )
        objectives.insert(escape_objective_index, command_objective)
        triggers.append(
            {
                "id": "reach_command",
                "when": {
                    "event": "entity_reached_region",
                    "entity": "player",
                    "region": {
                        "from": {
                            "x": command["x"] - 3.0,
                            "y": command["y"] - 1.0,
                            "z": command["z"] - 3.0,
                        },
                        "to": {
                            "x": command["x"] + 3.0,
                            "y": command["y"] + 3.0,
                            "z": command["z"] + 3.0,
                        },
                    },
                },
                "then": [
                    {"type": "complete_objective", "id": "reach_command"},
                    {"type": "reveal_objective", "id": "receive_escape_orders"},
                ],
                "once": True,
            }
        )

    if has_escape_sequence:
        escape_positions = [offset_position(record) for record in escape_troops]
        margin = ENCOUNTER_ACTIVATION_MARGIN_METRES
        triggers.extend(
            [
                {
                    "id": "escape_pod_boarding_party",
                    "when": {
                        "event": "entity_reached_region",
                        "entity": "player",
                        "region": {
                            "from": {
                                "x": min(p["x"] for p in escape_positions) - margin,
                                "y": min(p["y"] for p in escape_positions) - 1.0,
                                "z": min(p["z"] for p in escape_positions) - margin,
                            },
                            "to": {
                                "x": max(p["x"] for p in escape_positions) + margin,
                                "y": max(p["y"] for p in escape_positions) + 3.0,
                                "z": max(p["z"] for p in escape_positions) + margin,
                            },
                        },
                    },
                    "then": [
                        {"type": "complete_objective", "id": "reach_escape_pods"},
                        {"type": "reveal_objective", "id": "clear_escape_pods"},
                        {
                            "type": "start_combat",
                            "encounter_id": "escape_pod_boarding_party",
                            "participants": [
                                {"entity_id": "player", "player_side": True},
                                *(
                                    {"entity_id": entity_id, "initiative_bonus": 1}
                                    for entity_id in escape_guard_ids
                                ),
                            ],
                        },
                    ],
                    "once": True,
                },
                {
                    "id": "escape_pod_boarding_party_defeated",
                    "when": {
                        "event": "combat_victory",
                        "encounter_id": "escape_pod_boarding_party",
                    },
                    "then": [
                        {"type": "complete_objective", "id": "clear_escape_pods"},
                        {"type": "reveal_objective", "id": "launch_escape_pod"},
                    ],
                    "once": True,
                },
            ]
        )

        pod_console, pod_interaction_region = plan_escape_console(
            escape_pod, vertical_offset_metres=vertical_offset_metres
        )
        pod_shell = plan_escape_pod_shell(
            escape_pod, vertical_offset_metres=vertical_offset_metres
        )
        pod_hatch = plan_escape_pod_hatch(
            escape_pod, vertical_offset_metres=vertical_offset_metres
        )
        pod_interior_position = escape_pod_interior_position(pod_shell)
        pod_launch_camera = escape_pod_launch_camera(pod_shell)
        pod_sound_position = {
            axis: (
                pod_interaction_region["from"][axis]
                + pod_interaction_region["to"][axis]
            ) / 2.0
            for axis in ("x", "y", "z")
        }
        structures.append(pod_shell)
        structures.append(pod_console)
        doors.append(pod_hatch)
        triggers.append(
            {
                "id": "launch_escape_pod",
                "when": {
                    "event": "entity_reached_region",
                    "entity": "player",
                    "interact": True,
                    "region": pod_interaction_region,
                },
                "then": [
                    {
                        "type": "play_sound",
                        "event": "furniture.activate",
                        "volume": 0.85,
                        "position": pod_sound_position,
                    },
                    {
                        "type": "set_world_overlays_visible",
                        "visible": False,
                    },
                    {
                        **pod_launch_camera,
                    },
                    {
                        "type": "seat_player",
                        "position": pod_interior_position,
                        "floor_y": float(pod_shell["position"]["y"]),
                        # The shell template faces local +Z at rotation zero.
                        # Do not inherit the player's arbitrary console-approach
                        # heading for a seated cinematic pose.
                        "yaw": float(pod_shell["rotation"]),
                    },
                    {
                        "type": "close_door",
                        "id": "escape_pod_hatch",
                        # Hold the open-front composition long enough for the
                        # seated player to read before the hatch wipes the shot.
                        "delay": 1.25,
                    },
                    {
                        "type": "play_sound",
                        "event": "amb.wind.gust",
                        "volume": 0.65,
                        "position": pod_sound_position,
                        "delay": 0.35,
                    },
                    {
                        "type": "complete_objective",
                        "id": "launch_escape_pod",
                        "delay": 2.2,
                    },
                    {
                        "type": "show_narrative",
                        "title": "ESCAPE POD AWAY",
                        "text": [
                            "The launch clamps release with a hard metallic snap.",
                            "Behind you, the stricken cruiser burns as the pod clears the battle.",
                        ],
                        "button": "Continue",
                        "after": "victory",
                        "delay": 2.5,
                    },
                ],
                "once": True,
            }
        )

        trask_anchors = matching_instances("waypoints", "end_wp_traskdie")
        trask_exit = trask_anchors[0] if trask_anchors else None
        if trask_exit is not None and shipmate is not None:
            exit_position = offset_position(trask_exit)
            departure_actions: list[dict[str, object]] = [
                {
                    "type": "play_npc_animation",
                    "name": "Trask",
                    "clip": "point",
                    "suspend_behavior": True,
                },
                {
                    "type": "play_sound",
                    "event": "combat.impact.metal",
                    "volume": 0.7,
                    "position": exit_position,
                    "delay": 1.1,
                },
                {"type": "remove_npc", "name": "Trask", "delay": 1.5},
            ]
            observer_position = exit_position
            duelist_source = first_instance("creatures", "g_bandon001")
            if duelist_source is not None and len(trask_anchors) >= 2:
                other_anchor = offset_position(trask_anchors[1])
                axis_x = exit_position["x"] - other_anchor["x"]
                axis_z = exit_position["z"] - other_anchor["z"]
                axis_length = math.hypot(axis_x, axis_z)
                if axis_length > 1e-4:
                    # The paired source waypoints define the confrontation axis.
                    # Stage the runtime-only antagonist just beyond the player's
                    # trigger side so the attached trailing camera can see the
                    # beat; do not expose or reproduce the source character mesh.
                    stage_position = {
                        "x": exit_position["x"] + axis_x / axis_length
                        * CONFRONTATION_STRIKE_DISTANCE_METRES,
                        "y": exit_position["y"],
                        "z": exit_position["z"] + axis_z / axis_length
                        * CONFRONTATION_STRIKE_DISTANCE_METRES,
                    }
                    stage_yaw = math.degrees(math.atan2(
                        exit_position["x"] - stage_position["x"],
                        exit_position["z"] - stage_position["z"],
                    ))
                    trask_yaw = math.degrees(math.atan2(
                        stage_position["x"] - exit_position["x"],
                        stage_position["z"] - exit_position["z"],
                    ))
                    departure_actions = [{
                        "type": "start_cinematic",
                        "timeline": {
                            "id": "companion_last_stand",
                            "owner": "story_camera",
                            "steps": [
                                {
                                    "id": "stage",
                                    "actions": [
                                        {"type": "set_world_overlays_visible", "visible": False},
                                        {
                                            "type": "set_npc_position", "name": "Trask",
                                            "position": exit_position, "yaw": trask_yaw,
                                            "suspend_behavior": True,
                                        },
                                        {
                                            "type": "spawn_npc", "name": "Darth Bandon",
                                            "anim_file": "humanoid.anim", "position": stage_position,
                                            "yaw": stage_yaw, "appearance": dark_duelist_appearance(),
                                        },
                                        {"type": "equip_npc_item", "name": "Trask", "item": "energy_blade_blue"},
                                        {"type": "equip_npc_item", "name": "Darth Bandon", "item": "energy_blade_red"},
                                        confrontation_camera_pose(exit_position, stage_position),
                                        {"type": "play_semantic_pose", "actor": "npc_Trask", "semantic": "point"},
                                        {"type": "play_semantic_pose", "actor": "npc_Darth Bandon", "semantic": "weapon_ready"},
                                    ],
                                    "wait": {"type": "seconds", "seconds": CONFRONTATION_ATTACK_DELAY_SECONDS},
                                },
                                {
                                    "id": "strike",
                                    "action": {"type": "play_semantic_pose", "actor": "npc_Darth Bandon",
                                               "semantic": "duelist_strike"},
                                    "wait": {"type": "seconds", "seconds":
                                             CONFRONTATION_ATTACK_DURATION_SECONDS * CONFRONTATION_ATTACK_HIT_FRACTION},
                                },
                                {
                                    "id": "impact",
                                    "actions": [
                                        {"type": "play_sound", "event": "combat.impact.metal",
                                         "volume": 0.8, "position": stage_position},
                                        {"type": "exit_semantic_pose", "actor": "npc_Trask"},
                                        {"type": "set_npc_dead", "name": "Trask", "backward": True},
                                    ],
                                    "wait": {"type": "seconds", "seconds":
                                             CONFRONTATION_ATTACK_DURATION_SECONDS
                                             * (1.0 - CONFRONTATION_ATTACK_HIT_FRACTION) + 0.1},
                                },
                                {
                                    "id": "recover",
                                    "action": {"type": "exit_semantic_pose", "actor": "npc_Darth Bandon"},
                                    "wait": {"type": "animation_complete", "actor": "npc_Trask"},
                                    "timeout": CONFRONTATION_DEATH_CLIP_SECONDS + 1.0,
                                    "on_timeout": "continue",
                                },
                                {"id": "hold_death", "wait": {"type": "seconds", "seconds": CONFRONTATION_DEATH_HOLD_SECONDS}},
                                {"id": "remove_companion", "action": {"type": "remove_npc", "name": "Trask"},
                                 "wait": {"type": "seconds", "seconds": 0.3}},
                                {"id": "remove_antagonist", "action": {"type": "remove_npc", "name": "Darth Bandon"},
                                 "wait": {"type": "seconds", "seconds": 0.1}},
                            ],
                            "on_complete": [
                                {"type": "release_camera"},
                                {"type": "set_world_overlays_visible", "visible": True},
                            ],
                            "on_cancel": [
                                {"type": "exit_semantic_pose", "actor": "npc_Trask", "restore_previous": True},
                                {"type": "exit_semantic_pose", "actor": "npc_Darth Bandon", "restore_previous": True},
                                {"type": "release_camera"},
                                {"type": "set_world_overlays_visible", "visible": True},
                            ],
                        },
                    }]
                    # Trigger on the route just before Trask rather than in a
                    # five-metre square centred on his feet. The latter let a
                    # player (and the deterministic probe) occupy his exact
                    # source waypoint, producing two overlapping silhouettes in
                    # the otherwise readable side-on confrontation.
                    observer_position = confrontation_observer_position(
                        exit_position, stage_position,
                    )
            triggers.append(
                {
                    "id": "companion_holds_the_line",
                    "when": {
                        "event": "entity_reached_region",
                        "entity": "player",
                        "region": {
                            "from": {
                                "x": observer_position["x"] - 0.8,
                                "y": observer_position["y"] - 1.0,
                                "z": observer_position["z"] - 0.8,
                            },
                            "to": {
                                "x": observer_position["x"] + 0.8,
                                "y": observer_position["y"] + 3.0,
                                "z": observer_position["z"] + 0.8,
                            },
                        },
                    },
                    "then": departure_actions,
                    "once": True,
                }
            )

    definition = {
        "name": "Endar Spire Voxel Study",
        "description": "Private structural recreation generated from a locally owned KOTOR installation.",
        "version": "0.65.0-real-time-player-combat",
        "animationSemantics": {
            "duelist_strike": {
                "state": "preview",
                "clips": ["sword1h_light1", "melee_attack_horizontal", "attack"],
                "loop": False,
                "exit_state": "idle",
            },
        },
        "world": {
            "type": "Empty",
            "seed": 3956,
            "streaming": False,
            "flora": False,
            "from": {"x": chunk_min[0], "y": chunk_min[1], "z": chunk_min[2]},
            "to": {"x": chunk_max[0], "y": chunk_max[1], "z": chunk_max[2]},
        },
        # WOK-derived Steel is intended floor support. Conservative render-shell
        # Metal remains collision but cannot seed disconnected graph topology.
        "navigation": {
            "materials": {
                "Steel": "include",
                "Metal": "include",
                "MetalCeiling": "exclude",
            },
        },
        "playBounds": {
            "min": {"x": mins[0] - 2.0, "z": mins[2] - 2.0},
            "max": {"x": maxs[0] + 2.0, "z": maxs[2] + 2.0},
        },
        "structures": structures,
        "player": {
            "type": "animated",
            "id": "player",
            "animFile": "humanoid.anim",
            # Original fine-grid Phyxel asset, used as a vibroblade analogue.
            # This is not an extracted KOTOR model.
            "weapon": "short_sword",
            "appearance": ship_crew_appearance(),
            "position": {"x": player[0], "y": player[1], "z": player[2]},
            "yaw": yaw_degrees,
        },
        "combat": {
            "mode": "real_time",
            # Deterministic study tuning: the acceptance probe proves the real
            # input/action queue and damage path rather than losing evidence to
            # a random natural-one miss.
            "player_attack_bonus": 20,
            "player_damage": "1d6+4",
            "player_reach_feet": 5.0,
            "max_player_queue": 4,
            "decision_log": True,
        },
        "camera": {
            "mode": "third_person",
            "controlScheme": "wow",
            # KOTOR uses a close trailing view. Phyxel's MMO rig defaults to an
            # 8 m open-world boom, which can rise outside these ship corridors.
            # KOTOR's exploration view is a trailing full-body composition, not
            # a distant open-world camera or close shoulder view. Keep the avatar
            # large enough to read as the controlled character while preserving
            # useful corridor context; MmoRig still shortens against walls and
            # restores automatically in open space.
            "distance": SHIP_EXPLORATION_CAMERA_DISTANCE_METRES,
            "fov": SHIP_EXPLORATION_CAMERA_FOV_DEGREES,
            # Track around the waist rather than the upper torso. The higher
            # target pushed the player's feet below a 16:9 frame and raised the
            # physical camera to within roughly half a metre of this study's
            # three-metre ceilings, exaggerating every roof seam.
            "eyeHeight": SHIP_EXPLORATION_CAMERA_EYE_HEIGHT_METRES,
            # KOTOR's exploration composition is a centred trailing view: the
            # player, facing, and corridor axis share the same visual line. An
            # earlier MMO-style shoulder offset made the mechanically correct
            # camera look like a different genre. Keep collision shortening and
            # owner fade, but do not introduce a lateral shoulder bias.
            "shoulderOffset": SHIP_EXPLORATION_CAMERA_LATERAL_OFFSET_METRES,
            "adaptiveShoulder": False,
            # Newly encountered geometry still compresses the boom immediately;
            # only the return to the full room-scale composition is eased.
            "collisionRecoverySpeed": (
                SHIP_EXPLORATION_CAMERA_RECOVERY_METRES_PER_SECOND
            ),
            "compositionVolumes": [
                {
                    "id": "endar_spire_interior",
                    "min": {
                        "x": mins[0] - 1.0,
                        "y": player[1] - 4.0,
                        "z": mins[2] - 1.0,
                    },
                    "max": {
                        "x": maxs[0] + 1.0,
                        "y": player[1] + 12.0,
                        "z": maxs[2] + 1.0,
                    },
                    "distance": 4.25,
                    "pitch": -12.0,
                    "safeHeading": yaw_degrees,
                    # Keep manual orbit dominant; this is a gentle corridor-axis
                    # preference rather than a fixed-camera takeover.
                    "headingInfluence": 0.08,
                    "blendDistance": 1.5,
                    "priority": 1,
                },
            ],
            "position": {"x": player[0] - 4.0, "y": player[1] + 3.0, "z": player[2] - 4.0},
            "yaw": yaw_degrees,
            "pitch": -12.0,
        },
        "hud": compact_kotor_hud(),
        # A paused midday clock supplies readable neutral ambient light for the
        # windowless study.  Midnight made imported interiors nearly black.
        "dayNight": {"enabled": False, "timeOfDay": 12.0},
    }
    if doors:
        definition["doors"] = doors
    if containers:
        definition["containers"] = containers
        # KES-F16: the starting blade is no longer granted at spawn; the player
        # must transfer and equip it from the visible opening footlocker.
        definition["player"].pop("weapon", None)
    if npcs:
        definition["npcs"] = npcs
        definition["npcDefaults"] = {"torch": "never"}
        definition["objectives"] = objectives
        definition["triggers"] = triggers
        hostile_ids = [*boarder_ids, *escape_guard_ids]
        if hostile_ids:
            definition["combat_ai"] = {
                entity_id: {
                    "target_priority": "nearest",
                    "weapon": "shortsword",
                    "damage_dice": "1d4",
                    "attack_bonus": 2,
                }
                for entity_id in hostile_ids
            }
    definition["contentProvenance"] = {
        "policy": "original_distributable_outputs_only",
        "privateReferenceBeatMap": {
            "runtimeDependency": False,
            "packaged": False,
            "schema": "phyxel.private-reference-beat-map.v1",
        },
    }
    return definition


def build_private_reference_beat_map(
    manifest: dict[str, object], definition: dict[str, object]
) -> dict[str, object]:
    """Bind private spatial intent to original outputs without source dialogue/art.

    This artifact stays beside the private import manifest and is deliberately
    never referenced as a runtime asset. It records identifiers and geometry,
    not extracted scripts, dialogue strings, models, textures, or audio.
    """

    source_beats = []
    source_actors = []
    for module in manifest.get("modules", []):
        if not isinstance(module, dict):
            continue
        module_name = str(module.get("name", ""))
        entry = module.get("entry", {})
        if isinstance(entry, dict) and isinstance(entry.get("position_phyxel"), list):
            source_beats.append({
                "id": f"{module_name}:entry",
                "intent": "module_arrival_anchor",
                "spatial_anchor_phyxel": entry["position_phyxel"],
            })
        instances = module.get("instances", {})
        if not isinstance(instances, dict):
            continue
        for index, record in enumerate(instances.get("creatures", []), start=1):
            if not isinstance(record, dict):
                continue
            source_actors.append({
                "id": f"{module_name}:actor:{index:03d}",
                "source_ref": str(record.get("resref") or record.get("tag") or "actor"),
                "spatial_anchor_phyxel": record.get("position_phyxel"),
            })
        for collection, intent in (
            ("triggers", "spatial_trigger_anchor"),
            ("doors", "portal_gate_anchor"),
            ("placeables", "interaction_prop_anchor"),
        ):
            for index, record in enumerate(instances.get(collection, []), start=1):
                if not isinstance(record, dict):
                    continue
                source_beats.append({
                    "id": f"{module_name}:{collection}:{index:03d}",
                    "intent": intent,
                    "source_ref": str(record.get("resref") or record.get("tag") or collection),
                    "spatial_anchor_phyxel": record.get("position_phyxel"),
                    "region_phyxel_local": record.get("geometry_phyxel_local"),
                })

    original_beats = []
    for trigger in definition.get("triggers", []):
        if not isinstance(trigger, dict):
            continue
        actions = trigger.get("then", [])
        action_types = sorted({
            str(action.get("type"))
            for action in actions
            if isinstance(action, dict) and action.get("type")
        })
        objective_ids = sorted({
            str(action.get("id"))
            for action in actions
            if isinstance(action, dict)
            and action.get("type") in {"reveal_objective", "complete_objective"}
            and action.get("id")
        })
        original_beats.append({
            "id": str(trigger.get("id", "")),
            "authorship": "original_phyxel_output",
            "action_semantics": action_types,
            "objective_ids": objective_ids,
            "acceptance_evidence": [
                "runtime_trigger_fired",
                *("objective_state_transition" for _ in objective_ids[:1]),
                *("actor_state_or_animation" for action in action_types if action in {
                    "start_combat", "play_animation", "start_cinematic"
                }),
            ],
        })

    dialogue_contracts = []
    for npc in definition.get("npcs", []):
        if not isinstance(npc, dict) or not isinstance(npc.get("dialogue"), dict):
            continue
        nodes = npc["dialogue"].get("nodes", [])
        digest = hashlib.sha256()
        for node in nodes:
            if isinstance(node, dict):
                digest.update(str(node.get("text", "")).encode("utf-8"))
        dialogue_contracts.append({
            "actor": str(npc.get("id", "")),
            "authorship": "original_phyxel_output",
            "node_count": len(nodes),
            "text_sha256": digest.hexdigest(),
            "acceptance_evidence": "dialogue_branch_completed",
        })

    return {
        "schema": "phyxel.private-reference-beat-map.v1",
        "local_only": True,
        "runtime_dependency": False,
        "content_firewall": {
            "allowed_private_evidence": [
                "resource identifiers", "actor anchors", "trigger regions", "portal anchors"
            ],
            "forbidden_distributable_payloads": [
                "source dialogue", "source scripts", "source models", "source textures", "source audio"
            ],
            "distributable_policy": "original_text_art_audio_only",
        },
        "source_intent": {
            "beats": sorted(source_beats, key=lambda item: item["id"]),
            "actors": sorted(source_actors, key=lambda item: item["id"]),
        },
        "original_outputs": {
            "definition_sha256": hashlib.sha256(
                json.dumps(definition, sort_keys=True, separators=(",", ":")).encode("utf-8")
            ).hexdigest(),
            "beats": sorted(original_beats, key=lambda item: item["id"]),
            "dialogues": sorted(dialogue_contracts, key=lambda item: item["actor"]),
        },
    }


def analyze_installation(
    game_root: Path,
    output_dir: Path,
    modules: Sequence[str],
    *,
    emit_templates: bool,
    vertical_offset_metres: float = DEFAULT_VERTICAL_OFFSET_METRES,
    topology_only: bool = False,
) -> dict[str, object]:
    """Analyze selected modules and optionally emit local grid-8 templates."""

    api = _load_pykotor()
    Installation = api["Installation"]
    ResourceType = api["ResourceType"]
    installation = Installation(game_root)
    output_dir.mkdir(parents=True, exist_ok=True)
    template_dir = output_dir / "templates_g8" / "kotor_rooms"
    if emit_templates:
        template_dir.mkdir(parents=True, exist_ok=True)

    # Reuse unchanged derivative templates from a compatible conversion pass.
    # Source hashes and layout position all participate; conversion changes must
    # bump TEMPLATE_CACHE_VERSION without coupling story/definition releases to
    # an expensive room-shell rebuild.
    previous_rooms: dict[tuple[str, str], dict[str, object]] = {}
    previous_manifest_path = output_dir / "manifest.json"
    if emit_templates and previous_manifest_path.is_file():
        try:
            previous_manifest = json.loads(
                previous_manifest_path.read_text(encoding="utf-8")
            )
            previous_mode = previous_manifest.get("geometry_mode", "render_shell")
            requested_mode = "topology_only" if topology_only else "render_shell"
            if (
                template_cache_version(previous_manifest) == TEMPLATE_CACHE_VERSION
                and previous_mode == requested_mode
            ):
                for previous_module in previous_manifest.get("modules", []):
                    module_key = str(previous_module.get("name", ""))
                    for previous_room in previous_module.get("rooms", []):
                        if isinstance(previous_room, dict):
                            previous_rooms[(
                                module_key,
                                str(previous_room.get("name", "")),
                            )] = previous_room
        except (OSError, UnicodeError, json.JSONDecodeError, AttributeError):
            previous_rooms = {}

    manifest: dict[str, object] = {
        "schema": "phyxel.kotor.private-import.v1",
        "tool_version": TOOL_VERSION,
        "template_cache_version": TEMPLATE_CACHE_VERSION,
        "geometry_mode": "topology_only" if topology_only else "render_shell",
        "copyright_notice": "Local-only derivative data; do not redistribute.",
        "coordinate_map": "kotor(x,y,z) -> phyxel(x,z,y)",
        "voxels_per_metre": VOXELS_PER_METRE,
        "modules": [],
    }
    key_path = game_root / "chitin.key"
    if key_path.is_file():
        manifest["installation_fingerprint"] = {"chitin_key_sha256": _file_sha256(key_path)}

    for module_name in modules:
        module_resref = _module_resref(module_name)
        archive_records = []
        for suffix in (".rim", "_s.rim"):
            archive = game_root / "modules" / f"{module_name}{suffix}"
            if not archive.is_file():
                raise FileNotFoundError(f"module archive not found: {archive}")
            archive_records.append(
                {"name": archive.name, "bytes": archive.stat().st_size, "sha256": _file_sha256(archive)}
            )

        lyt_resource = _resource_or_raise(installation, module_resref, ResourceType.LYT)
        git_resource = _resource_or_raise(installation, module_resref, ResourceType.GIT)
        ifo_resource = installation.resource(
            "module", ResourceType.IFO, module_root=module_name
        )
        if ifo_resource is None:
            raise FileNotFoundError(f"KOTOR resource not found: {module_name}/module.ifo")
        layout = api["read_lyt"](lyt_resource.data)
        git = api["read_git"](git_resource.data)
        module_info = api["read_ifo"](ifo_resource.data)
        module_record: dict[str, object] = {
            "name": module_name,
            "resref": module_resref,
            "archives": archive_records,
            "lyt_sha256": _sha256(lyt_resource.data),
            "git_sha256": _sha256(git_resource.data),
            "ifo_sha256": _sha256(ifo_resource.data),
            "entry": {
                "position_kotor": _xyz(module_info.entry_position),
                "position_phyxel": list(kotor_to_phyxel(_xyz(module_info.entry_position))),
                "direction_radians": float(module_info.entry_direction),
            },
            "rooms": [],
            "instances": {},
        }

        for collection_name in (
            "cameras",
            "creatures",
            "doors",
            "encounters",
            "placeables",
            "sounds",
            "stores",
            "triggers",
            "waypoints",
        ):
            collection = getattr(git, collection_name)
            records = []
            for instance in collection:
                record = _instance_record(instance)
                if collection_name == "doors" and record.get("resref"):
                    blueprint_resource = installation.resource(
                        str(record["resref"]), ResourceType.UTD, module_root=module_name
                    ) or installation.resource(str(record["resref"]), ResourceType.UTD)
                    if blueprint_resource is not None:
                        blueprint = api["read_utd"](blueprint_resource.data)
                        record["blueprint"] = _door_blueprint_record(
                            blueprint, blueprint_resource.data
                        )
                records.append(record)
            module_record["instances"][collection_name] = records

        door_anchors = []
        for index, record in enumerate(module_record["instances"].get("doors", []), start=1):
            position = record.get("position_phyxel") if isinstance(record, dict) else None
            if not isinstance(position, list) or len(position) != 3:
                continue
            if not all(isinstance(value, (int, float)) and math.isfinite(value) for value in position):
                continue
            stable = str(record.get("tag") or record.get("resref") or f"door_{index:03d}")
            door_anchors.append({
                "id": f"{module_name}:{stable}:{index:03d}",
                "cell": [round(float(value) * VOXELS_PER_METRE) for value in position],
            })

        # Voxelize module walkmeshes once up front. A room edge is not an
        # exterior shell defect when the neighbouring room owns traversable
        # floor immediately across it. The old room-at-a-time pass could not
        # see that fact and sealed valid seamless joins with false bulkheads.
        room_sources: dict[str, dict[str, object]] = {}
        room_floor_owners: dict[Cell, set[str]] = {}
        for layout_room in layout.rooms:
            source_name = str(layout_room.model).lower()
            source_wok = _resource_or_raise(
                installation, source_name, ResourceType.WOK
            )
            source_walkmesh = api["read_bwm"](source_wok.data)
            source_triangles = _room_triangles(source_walkmesh)
            source_cells = (
                voxelize_triangles(source_triangles) if source_triangles else {}
            )
            room_sources[source_name] = {
                "resource": source_wok,
                "walkmesh": source_walkmesh,
                "triangles": source_triangles,
                "cells": source_cells,
            }
            for cell, material in source_cells.items():
                if material == "Steel":
                    room_floor_owners.setdefault(cell, set()).add(source_name)
        room_boundary_reports = []

        for room in layout.rooms:
            room_name = str(room.model).lower()
            source = room_sources[room_name]
            wok_resource = source["resource"]
            walkmesh = source["walkmesh"]
            triangles = source["triangles"]
            points = [point for face in triangles for point in (face.a, face.b, face.c)]
            room_record: dict[str, object] = {
                "name": room_name,
                "layout_position_kotor": _xyz(room.position),
                "layout_position_phyxel": list(kotor_to_phyxel(_xyz(room.position))),
                "walkmesh_sha256": _sha256(wok_resource.data),
                "faces": len(triangles),
                "walkable_faces": sum(1 for face in walkmesh.faces if face.material.walkable()),
                "bounds_phyxel_metres": None,
            }
            if points:
                room_record["bounds_phyxel_metres"] = {
                    "min": [min(point[axis] for point in points) for axis in range(3)],
                    "max": [max(point[axis] for point in points) for axis in range(3)],
                }
            if emit_templates and triangles:
                template_path = template_dir / f"{room_name}.voxel"
                mdl_resource = _resource_or_raise(
                    installation, room_name, ResourceType.MDL
                )
                mdx_resource = _resource_or_raise(
                    installation, room_name, ResourceType.MDX
                )
                mdl_sha256 = _sha256(mdl_resource.data)
                mdx_sha256 = _sha256(mdx_resource.data)
                previous_room = previous_rooms.get((module_name, room_name))
                previous_template = (
                    previous_room.get("template", {})
                    if isinstance(previous_room, dict)
                    else {}
                )
                previous_shell = (
                    previous_room.get("render_shell", {})
                    if isinstance(previous_room, dict)
                    else {}
                )
                relative_path = str(previous_template.get("relative_path", ""))
                cached_path = output_dir / relative_path if relative_path else None
                cache_hit = bool(
                    previous_room
                    and previous_room.get("walkmesh_sha256")
                    == room_record["walkmesh_sha256"]
                    and previous_room.get("layout_position_kotor")
                    == room_record["layout_position_kotor"]
                    and previous_shell.get("mdl_sha256") == mdl_sha256
                    and previous_shell.get("mdx_sha256") == mdx_sha256
                    and cached_path is not None
                    and cached_path.resolve().is_relative_to(output_dir.resolve())
                    and cached_path.is_file()
                )
                if cache_hit:
                    room_record["render_shell"] = previous_shell
                    room_record["template"] = previous_template
                    previous_boundary = previous_room.get("boundary_report")
                    if isinstance(previous_boundary, dict):
                        room_record["boundary_report"] = previous_boundary
                        room_boundary_reports.append(previous_boundary)
                else:
                    walkmesh_cells = source["cells"]
                    if topology_only:
                        render_cells: dict[Cell, str] = {}
                        shell_stats: dict[str, int] = {}
                    else:
                        mdl = api["read_mdl"](
                            mdl_resource.data, source_ext=mdx_resource.data
                        )
                        render_triangles, shell_stats = _room_render_shell_triangles(
                            mdl, _xyz(room.position)
                        )
                        render_cells = voxelize_triangles(render_triangles)
                    boundary_report = classify_room_boundaries(
                        room_name, walkmesh_cells, render_cells, door_anchors,
                        room_floor_owners,
                    )
                    if topology_only:
                        cells, dressing = build_topology_ship_room(
                            walkmesh_cells,
                            door_anchors,
                            room_floor_owners,
                            room_name=room_name,
                        )
                        boundary_seal = {
                            "sealed_boundary_edges": dressing["sealed_boundary_edges"],
                            "intentional_portal_edges": dressing["intentional_portal_edges"],
                            "adjacent_room_edges": dressing["adjacent_room_edges"],
                            "sealed_boundary_cells": dressing["wall_cells"],
                        }
                        clearance_cells_removed = 0
                    else:
                        boundary_proxy, boundary_seal = seal_unclassified_room_boundaries(
                            walkmesh_cells, render_cells, door_anchors,
                            room_floor_owners, room_name=room_name,
                        )
                        render_cells, clearance_cells_removed = (
                            clear_render_shell_walkable_volume(
                                render_cells, walkmesh_cells
                            )
                        )
                        # Clearance removes source overlap around the actor. Apply
                        # the classified proxy afterwards so non-portal seams stay
                        # sealed without narrowing an intentional doorway.
                        render_cells.update(boundary_proxy)
                        # Walkmesh topology is authoritative where both sources touch;
                        # the render mesh contributes enclosure/detail around it.
                        cells = dict(render_cells)
                        cells.update(walkmesh_cells)
                        cells, dressing = dress_ship_interior(
                            cells, style_key=room_name
                        )
                    boundary_report["interior_proxy"] = boundary_seal
                    room_record["boundary_report"] = boundary_report
                    room_boundary_reports.append(boundary_report)
                    combined_hash = hashlib.sha256()
                    source_payloads = (
                        (wok_resource.data, b"topology_only_v1")
                        if topology_only
                        else (wok_resource.data, mdl_resource.data, mdx_resource.data)
                    )
                    for source_data in source_payloads:
                        combined_hash.update(source_data)
                    rendered, origin, bounds, box_count = render_grid8_template(
                        cells,
                        source_name=room_name,
                        source_sha256=combined_hash.hexdigest(),
                    )
                    template_path.write_text(
                        rendered, encoding="utf-8", newline="\n"
                    )
                    room_record["render_shell"] = {
                        "mdl_sha256": mdl_sha256,
                        "mdx_sha256": mdx_sha256,
                        "mode": "omitted" if topology_only else "included",
                        "cells": len(render_cells),
                        "walkable_clearance_cells_removed": (
                            clearance_cells_removed
                        ),
                        **shell_stats,
                    }
                    room_record["template"] = {
                        "relative_path": template_path.relative_to(output_dir).as_posix(),
                        "cells": len(cells),
                        "boxes": box_count,
                        "origin_cells": list(origin),
                        "bounds_cells": list(bounds),
                        "spawn_metres": [
                            origin[axis] / VOXELS_PER_METRE for axis in range(3)
                        ],
                        "snap": False,
                        "dressing": dressing,
                    }
            elif emit_templates:
                # Some layouts contain a visibility/connection room with an
                # intentionally empty WOK. It remains in the manifest but has
                # no collision surface to voxelize.
                room_record["template"] = {"skipped": "empty_walkmesh"}
            module_record["rooms"].append(room_record)
        module_record["room_connectivity"] = build_room_connectivity_report(
            room_boundary_reports
        )
        manifest["modules"].append(module_record)

    if emit_templates:
        game_definition = build_game_definition(
            manifest,
            vertical_offset_metres=vertical_offset_metres,
            basic_structure_only=topology_only,
        )
        (output_dir / "game.json").write_text(
            json.dumps(game_definition, indent=2, sort_keys=True) + "\n",
            encoding="utf-8",
            newline="\n",
        )
        private_reference_dir = output_dir / "private_reference"
        private_reference_dir.mkdir(exist_ok=True)
        beat_map = build_private_reference_beat_map(manifest, game_definition)
        beat_map_path = private_reference_dir / "beat_map.json"
        beat_map_path.write_text(
            json.dumps(beat_map, indent=2, sort_keys=True) + "\n",
            encoding="utf-8",
            newline="\n",
        )
        manifest["game_definition"] = {
            "relative_path": "game.json",
            "vertical_offset_metres": vertical_offset_metres,
        }
        manifest["private_reference_beat_map"] = {
            "relative_path": "private_reference/beat_map.json",
            "runtime_dependency": False,
            "package_policy": "exclude",
        }

    manifest_path = output_dir / "manifest.json"
    manifest_path.write_text(
        json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8", newline="\n"
    )
    return manifest


def ensure_private_output(output_dir: Path, repo_root: Path, allow_worktree: bool) -> None:
    """Refuse derived-data output within the repository unless explicitly allowed."""

    output = output_dir.resolve()
    root = repo_root.resolve()
    try:
        output.relative_to(root)
    except ValueError:
        return
    if not allow_worktree:
        raise ValueError(
            f"refusing to write KOTOR-derived data inside the repository: {output}. "
            "Choose a private output directory or pass --allow-worktree-output."
        )


def parse_args(argv: Sequence[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game_root", type=Path, help="Local KOTOR installation root")
    parser.add_argument("--output", required=True, type=Path, help="Private analysis output directory")
    parser.add_argument(
        "--module",
        action="append",
        dest="modules",
        help="Module archive stem; repeat as needed (default: Endar Spire m01aa + m01ab)",
    )
    parser.add_argument(
        "--manifest-only",
        action="store_true",
        help="Write analysis metadata without voxel room templates",
    )
    parser.add_argument(
        "--allow-worktree-output",
        action="store_true",
        help="Allow copyrighted derivative data inside this checkout (not recommended)",
    )
    parser.add_argument(
        "--vertical-offset",
        type=float,
        default=DEFAULT_VERTICAL_OFFSET_METRES,
        help="Metres added to KOTOR height for the generated greybox (default: 32)",
    )
    parser.add_argument(
        "--topology-only",
        action="store_true",
        help=(
            "Build minimal walkmesh-derived floors, walls, ceilings and regular lights; "
            "omit all source render-mesh geometry, props, actors and story content"
        ),
    )
    return parser.parse_args(argv)


def main(argv: Sequence[str] | None = None) -> int:
    args = parse_args(argv)
    game_root = args.game_root.resolve()
    if not (game_root / "chitin.key").is_file():
        print(f"error: not a KOTOR installation (missing chitin.key): {game_root}", file=sys.stderr)
        return 2
    repo_root = Path(__file__).resolve().parents[2]
    try:
        ensure_private_output(args.output, repo_root, args.allow_worktree_output)
        manifest = analyze_installation(
            game_root,
            args.output.resolve(),
            tuple(args.modules or DEFAULT_MODULES),
            emit_templates=not args.manifest_only,
            vertical_offset_metres=args.vertical_offset,
            topology_only=args.topology_only,
        )
    except (FileNotFoundError, RuntimeError, ValueError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2
    rooms = sum(len(module["rooms"]) for module in manifest["modules"])
    print(f"Analyzed {len(manifest['modules'])} module(s), {rooms} room(s).")
    print(f"Private output: {args.output.resolve()}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
