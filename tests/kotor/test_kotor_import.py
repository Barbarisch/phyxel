"""Hermetic contracts for the private KOTOR-to-Phyxel geometry stage."""

import json
import math
import sys
from types import SimpleNamespace
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools" / "kotor"))

import kotor_import  # noqa: E402


def test_template_cache_version_migrates_v84_and_decouples_story_releases():
    assert kotor_import.template_cache_version({"tool_version": 68}) == 68
    assert kotor_import.template_cache_version({
        "tool_version": 69,
        "template_cache_version": 68,
    }) == 68
    assert kotor_import.TEMPLATE_CACHE_VERSION == 89
    assert kotor_import.TOOL_VERSION > kotor_import.TEMPLATE_CACHE_VERSION


def _vector3(x, y, z):
    return SimpleNamespace(x=x, y=y, z=z)


def _identity_node(name, *, mesh=None, position=(0.0, 0.0, 0.0), children=None):
    return SimpleNamespace(
        name=name,
        mesh=mesh,
        position=_vector3(*position),
        orientation=SimpleNamespace(x=0.0, y=0.0, z=0.0, w=1.0),
        children=list(children or []),
    )


def _mesh(texture, vertices, faces, *, background=False):
    return SimpleNamespace(
        render=True,
        background_geometry=background,
        texture_1=texture,
        vertex_positions=[_vector3(*vertex) for vertex in vertices],
        faces=[SimpleNamespace(v1=a, v2=b, v3=c) for a, b, c in faces],
    )


def test_render_shell_keeps_vertical_geometry_and_rejects_non_room_surfaces():
    vertical = _identity_node(
        "wall",
        position=(1.0, 2.0, 3.0),
        mesh=_mesh(
            "LHR_wall01",
            [
                (0.0, 0.0, 0.0),
                (1.0, 0.0, 0.0),
                (0.0, 0.0, 1.0),
                (1000.0, 0.0, 0.0),
                (0.0, 0.0, 100.0),
            ],
            [(0, 1, 2), (0, 3, 4)],
        ),
    )
    horizontal = _identity_node(
        "floor",
        mesh=_mesh(
            "LHR_flr01",
            [(0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 1.0, 0.0)],
            [(0, 1, 2)],
        ),
    )
    background = _identity_node(
        "stars",
        mesh=_mesh(
            "LSP_stars02",
            [(0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 0.0, 1.0)],
            [(0, 1, 2)],
            background=True,
        ),
    )
    null_helper = _identity_node(
        "helper",
        mesh=_mesh(
            "NULL",
            [(0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 0.0, 1.0)],
            [(0, 1, 2)],
        ),
    )
    mdl = SimpleNamespace(all_nodes=lambda: [vertical, horizontal, background, null_helper])

    triangles, stats = kotor_import._room_render_shell_triangles(
        mdl, (10.0, 20.0, 0.0)
    )

    assert len(triangles) == 1
    assert triangles[0].a == pytest.approx((11.0, 3.0, 22.0))
    assert triangles[0].material == "Metal"
    assert stats["triangles_seen"] == 3
    assert stats["triangles_emitted"] == 1
    assert stats["triangles_horizontal_skipped"] == 1
    assert stats["triangles_oversized_skipped"] == 1
    assert stats["meshes_background_skipped"] == 1
    assert stats["meshes_null_skipped"] == 1


def test_render_shell_transform_supports_quaternion_rotation_and_parent_translation():
    child = _identity_node("child", position=(1.0, 0.0, 0.0))
    angle = math.radians(90.0) / 2.0
    parent = _identity_node("parent", position=(0.0, 2.0, 0.0), children=[child])
    parent.orientation = SimpleNamespace(
        x=0.0, y=0.0, z=math.sin(angle), w=math.cos(angle)
    )

    transformed = kotor_import._transform_mdl_point(
        (1.0, 0.0, 0.0), child, {id(child): parent}
    )

    # Child translation produces (2,0,0); the parent rotates it to +Y, then
    # adds its own +2 Y translation.
    assert transformed == pytest.approx((0.0, 4.0, 0.0), abs=1e-6)


def test_render_shell_clearance_preserves_walkable_actor_volume_and_overhead():
    render = {
        (10, 4, 10): "Metal",   # coplanar source remains for walkmesh overwrite
        (10, 5, 10): "Metal",   # directly above walkable deck
        (11, 12, 11): "vox_21", # inside the one-cell raster/capsule halo
        (10, 21, 10): "Metal",  # top of the 17-cell actor clearance
        (10, 22, 10): "Metal",  # overhead enclosure remains
        (12, 8, 10): "Metal",   # over a connected thin interior ledge
        (20, 8, 20): "Metal",   # over an isolated exterior fragment
    }
    walkmesh = {
        (10, 3, 10): "Steel",
        (10, 4, 10): "Steel",  # highest walkable surface owns the column
        (11, 4, 10): "Metal",
        (12, 4, 10): "Metal",  # thin component connected to the deck
        (20, 4, 20): "Metal",  # non-walkable geometry creates no clearance
    }

    cleared, removed = kotor_import.clear_render_shell_walkable_volume(
        render, walkmesh
    )

    assert removed == 4
    assert (10, 4, 10) in cleared
    assert (10, 5, 10) not in cleared
    assert (11, 12, 11) not in cleared
    assert (10, 21, 10) not in cleared
    assert (10, 22, 10) in cleared
    assert (12, 8, 10) not in cleared
    assert (20, 8, 20) in cleared


@pytest.mark.parametrize(
    ("clearance", "radius"),
    [(0, 1), (1, -1)],
)
def test_render_shell_clearance_rejects_invalid_bounds(clearance, radius):
    with pytest.raises(ValueError):
        kotor_import.clear_render_shell_walkable_volume(
            {}, {}, clearance_cells=clearance, radius_cells=radius
        )


def _boundary_fixture(gap=True):
    walkmesh = {(x, 0, z): "Steel" for x in range(5) for z in range(5)}
    shell = {}
    for x in range(5):
        for y in range(1, 5):
            if not gap or x not in (1, 2, 3):
                shell[(x, y, -1)] = "Metal"
            shell[(x, y, 5)] = "Metal"
    for z in range(5):
        for y in range(1, 5):
            shell[(-1, y, z)] = "Metal"
            shell[(5, y, z)] = "Metal"
    return walkmesh, shell


def test_room_boundary_report_distinguishes_door_portal_from_missing_shell():
    walkmesh, shell = _boundary_fixture()
    portal = kotor_import.classify_room_boundaries(
        "room_a",
        walkmesh,
        shell,
        [{"id": "door_a", "cell": [2, 0, -1]}],
        opening_height_cells=4,
        anchor_radius_cells=2,
    )
    missing = kotor_import.classify_room_boundaries(
        "room_a", walkmesh, shell, opening_height_cells=4, anchor_radius_cells=2
    )

    assert portal["intentional_openings"] == 1
    assert portal["missing_shell_components"] == 0
    assert portal["components"][0]["portal_anchor"] == "door_a"
    assert portal["components"][0]["sample_count"] == 3
    assert missing["intentional_openings"] == 0
    assert missing["missing_shell_components"] == 1
    assert missing["components"][0]["evidence"] == "unmatched_open_walkmesh_edge"


def test_room_boundary_proxy_seals_only_unclassified_openings():
    walkmesh, shell = _boundary_fixture()
    portal_proxy, portal_stats = kotor_import.seal_unclassified_room_boundaries(
        walkmesh,
        shell,
        [{"id": "door_a", "cell": [2, 0, -1]}],
        opening_height_cells=4,
        anchor_radius_cells=2,
    )
    sealed_proxy, sealed_stats = kotor_import.seal_unclassified_room_boundaries(
        walkmesh, shell, opening_height_cells=4, anchor_radius_cells=2
    )

    assert portal_proxy == {}
    assert portal_stats["intentional_portal_edges"] == 3
    assert sealed_stats["sealed_boundary_edges"] == 3
    assert sealed_stats["sealed_boundary_cells"] == 15
    assert all((x, y, -1) in sealed_proxy for x in (1, 2, 3) for y in range(5))


def test_room_boundary_keeps_a_seamless_adjacent_room_join_open():
    walkmesh, shell = _boundary_fixture()
    owners = {
        (x, 0, z): {"room_a"}
        for x in range(5)
        for z in range(5)
    }
    # The neighbouring room continues through the three-cell gap along -Z.
    for x in (1, 2, 3):
        owners[(x, 0, -1)] = {"room_b"}

    report = kotor_import.classify_room_boundaries(
        "room_a", walkmesh, shell, room_floor_owners=owners,
        opening_height_cells=4, anchor_radius_cells=2,
    )
    proxy, stats = kotor_import.seal_unclassified_room_boundaries(
        walkmesh, shell, room_floor_owners=owners, room_name="room_a",
        opening_height_cells=4, anchor_radius_cells=2,
    )

    assert report["intentional_openings"] == 1
    assert report["missing_shell_components"] == 0
    assert report["components"][0]["evidence"] == "adjacent_room_floor"
    assert report["components"][0]["portal_anchor"] == "room_join:room_a:room_b"
    assert proxy == {}
    assert stats["adjacent_room_edges"] == 3
    assert stats["sealed_boundary_cells"] == 0


def test_room_connectivity_is_deterministic_for_shared_portal_anchor():
    def report(room):
        return {
            "room": room,
            "components": [{
                "id": f"{room}_boundary_001",
                "classification": "intentional_opening",
                "portal_anchor": "door_shared",
            }],
        }

    result = kotor_import.build_room_connectivity_report(
        [report("room_b"), report("room_a")]
    )

    assert result["portals"] == [{
        "id": "door_shared",
        "rooms": ["room_a", "room_b"],
        "classification": "room_portal",
    }]
    assert result["room_edges"] == [{
        "portal": "door_shared", "from": "room_a", "to": "room_b"
    }]


def test_original_character_treatments_author_declarative_equipment():
    crew = kotor_import.ship_crew_appearance()
    assert [detail["label"] for detail in crew["attachments"]] == [
        "crew_tunic_shell",
        "crew_uniform_chest",
        "crew_uniform_back",
        "crew_collar",
        "crew_head_shell",
        "crew_hair_crown",
        "crew_hair_sweep",
        "crew_left_harness",
        "crew_right_harness",
        "crew_utility_belt",
        "crew_tunic_hem",
        "crew_left_upper_sleeve",
        "crew_right_upper_sleeve",
        "crew_left_lower_sleeve",
        "crew_right_lower_sleeve",
        "crew_left_trouser",
        "crew_right_trouser",
        "crew_left_boot",
        "crew_right_boot",
        "crew_left_cuff",
        "crew_right_cuff",
        "crew_left_boot_top",
        "crew_right_boot_top",
        "player_back_identifier",
        "crew_face",
    ]
    assert all(
        detail["bone"] in {
            "Spine2", "Neck", "Head", "Hips",
            "LeftArm", "RightArm", "LeftForeArm", "RightForeArm",
            "LeftUpLeg", "RightUpLeg", "LeftLeg", "RightLeg",
        }
        for detail in crew["attachments"]
    )
    assert crew["bulkScale"] == 0.90
    assert crew["headScale"] == 0.78
    assert crew["armLengthScale"] == 0.99
    assert crew["legLengthScale"] == 1.04
    assert crew["torsoLengthScale"] == 0.96
    assert crew["shoulderWidthScale"] == 0.97
    assert crew["bellyScale"] == 0.92
    assert crew["roughness"] == 0.78
    assert crew["metallic"] == 0.0
    assert crew["partRefs"] == [{
        "id": "humanoid_soft_boots",
        "material": {
            "color": {"r": 0.055, "g": 0.075, "b": 0.1, "a": 1.0},
            "roughness": 0.66,
            "metallic": 0.04,
        },
    }]
    assert any(detail.get("rotation") for detail in crew["attachments"])
    assert next(
        detail for detail in crew["attachments"]
        if detail["label"] == "crew_tunic_shell"
    )["shape"] == "faceted"
    assert next(
        detail for detail in crew["attachments"]
        if detail["label"] == "crew_head_shell"
    )["shape"] == "rounded"
    collar = next(
        detail for detail in crew["attachments"]
        if detail["label"] == "crew_collar"
    )
    assert collar["size"] == [0.21, 0.045, 0.145]
    chest = next(
        detail for detail in crew["attachments"]
        if detail["label"] == "crew_uniform_chest"
    )
    chest_yoke = next(
        part for part in chest["parts"]
        if part["label"] == "crew_chest_yoke"
    )
    assert chest_yoke["size"] == [0.27, 0.04, 0.04]
    assert chest_yoke["roughness"] == 0.34
    assert chest_yoke["metallic"] == 0.58
    assert next(
        detail for detail in crew["attachments"]
        if detail["label"] == "crew_hair_crown"
    )["shape"] == "tapered"
    limb_labels = {
        "crew_left_upper_sleeve", "crew_right_upper_sleeve",
        "crew_left_lower_sleeve", "crew_right_lower_sleeve",
        "crew_left_trouser", "crew_right_trouser",
        "crew_left_boot", "crew_right_boot",
    }
    limb_shells = [
        detail for detail in crew["attachments"]
        if detail["label"] in limb_labels
    ]
    assert len(limb_shells) == 8
    assert all(detail["shape"] == "capsule" for detail in limb_shells)
    companion = kotor_import.ship_crew_appearance(companion=True)
    assert all(
        detail["label"] != "player_back_identifier"
        for detail in companion["attachments"]
    )
    assert crew["torsoColor"] != companion["torsoColor"]
    player_identity = next(
        detail for detail in crew["attachments"]
        if detail["label"] == "player_back_identifier"
    )
    assert player_identity["bone"] == "Spine2"
    assert player_identity["shape"] == "cluster"
    assert {part["label"] for part in player_identity["parts"]} == {
        "player_back_yoke", "player_back_spine", "player_back_rank_tab",
    }
    assert all(part["offset"][2] < -0.12 for part in player_identity["parts"])
    player_belt = next(
        detail for detail in crew["attachments"]
        if detail["label"] == "crew_utility_belt"
    )
    companion_belt = next(
        detail for detail in companion["attachments"]
        if detail["label"] == "crew_utility_belt"
    )
    player_pouch = next(
        part for part in player_belt["parts"]
        if part["label"] == "crew_utility_pouch"
    )
    companion_pouch = next(
        part for part in companion_belt["parts"]
        if part["label"] == "crew_utility_pouch"
    )
    assert player_pouch["offset"][0] == -companion_pouch["offset"][0]
    assert player_belt["shape"] == "cluster"
    assert len(player_belt["parts"]) == 4
    face = next(
        detail for detail in crew["attachments"]
        if detail["label"] == "crew_face"
    )
    assert face["shape"] == "cluster"
    assert face["roughness"] == 0.68
    assert face["metallic"] == 0.0
    assert {part["label"] for part in face["parts"]} >= {
        "crew_left_eye", "crew_right_eye", "crew_nose", "crew_mouth",
    }
    assert all(
        part["offset"][2] > 0.0
        for part in face["parts"]
    ), "humanoid model-space face is +Z"
    back = next(
        detail for detail in crew["attachments"]
        if detail["label"] == "crew_uniform_back"
    )
    assert all(part["offset"][2] < 0.0 for part in back["parts"])

    boarder = kotor_import.boarder_appearance()
    assert boarder["roughness"] == 0.38
    assert boarder["metallic"] == 0.58
    assert [detail["label"] for detail in boarder["attachments"]] == [
        "boarder_helmet",
        "boarder_helmet_face",
        "boarder_chest_plate",
        "boarder_chest_facets",
        "boarder_abdomen_shell",
        "boarder_left_pauldron",
        "boarder_right_pauldron",
        "boarder_pack",
        "boarder_left_harness",
        "boarder_right_harness",
        "boarder_hip_guard",
        "boarder_holster",
    ]
    assert boarder["attachments"][0]["shape"] == "faceted"
    assert boarder["attachments"][-1]["rotation"] == [0.0, 0.0, -9.0]
    helmet_face = next(
        detail for detail in boarder["attachments"]
        if detail["label"] == "boarder_helmet_face"
    )
    assert helmet_face["shape"] == "cluster"
    assert len(helmet_face["parts"]) == 5
    assert {part["label"] for part in helmet_face["parts"]} >= {
        "boarder_visor", "boarder_left_cheek", "boarder_right_cheek",
        "boarder_chin_guard",
    }
    assert all(
        part["offset"][2] > 0.0 for part in helmet_face["parts"]
    ), "humanoid model-space face is +Z"
    chest_facets = next(
        detail for detail in boarder["attachments"]
        if detail["label"] == "boarder_chest_facets"
    )
    assert chest_facets["shape"] == "cluster"
    assert len(chest_facets["parts"]) == 4
    assert all(part["offset"][2] > 0.0 for part in chest_facets["parts"])
    chest_plate = next(
        detail for detail in boarder["attachments"]
        if detail["label"] == "boarder_chest_plate"
    )
    assert chest_plate["shape"] == "faceted"
    abdomen = next(
        detail for detail in boarder["attachments"]
        if detail["label"] == "boarder_abdomen_shell"
    )
    assert abdomen["bone"] == "Spine1"
    assert abdomen["shape"] == "faceted"
    assert abdomen["metallic"] == 0.54
    front_labels = {
        "boarder_chest_plate", "boarder_left_pauldron",
        "boarder_right_pauldron", "boarder_left_harness",
        "boarder_right_harness", "boarder_hip_guard", "boarder_holster",
    }
    assert all(
        detail["offset"][2] > 0.0
        for detail in boarder["attachments"]
        if detail["label"] in front_labels
    )
    assert next(
        detail for detail in boarder["attachments"]
        if detail["label"] == "boarder_pack"
    )["offset"][2] < 0.0

    duelist = kotor_import.dark_duelist_appearance()
    assert duelist["bulkScale"] > boarder["bulkScale"]
    assert duelist["shoulderWidthScale"] > boarder["shoulderWidthScale"]
    assert duelist["attachments"][-1]["label"] == "duelist_back_drape"
    assert duelist["attachments"][-1]["shape"] == "tapered"
    duelist_face = next(
        detail for detail in duelist["attachments"]
        if detail["label"] == "boarder_helmet_face"
    )
    duelist_visor = next(
        part for part in duelist_face["parts"]
        if part["label"] == "boarder_visor"
    )
    assert duelist_visor["color"]["r"] > duelist["torsoColor"]["r"]


def test_coordinate_map_changes_z_up_to_y_up():
    assert kotor_import.kotor_to_phyxel((2, 3, 5)) == (2.0, 5.0, 3.0)


def test_source_placeable_anchors_promote_only_original_checked_in_props():
    manifest = {
        "modules": [
            {
                "instances": {
                    "placeables": [
                        {
                            "resref": "footlker001",
                            "position_phyxel": [1.03, -1.27, 2.06],
                            "bearing": math.pi / 2.0,
                        },
                        {
                            "resref": "plc_brokndrd",
                            "position_phyxel": [4.0, 0.0, 5.0],
                            "bearing": -math.pi / 2.0,
                        },
                        {
                            "resref": "rsldcrps001",
                            "position_phyxel": [7.0, 0.0, 8.0],
                            "bearing": 0.0,
                        },
                        {
                            "resref": "plc_pwrcond",
                            "position_phyxel": [12.02, -1.26, 13.04],
                            "bearing": math.pi,
                        },
                        {
                            "resref": "end_explosion",
                            "position_phyxel": [15.0, -1.125, 16.0],
                            "bearing": 0.0,
                        },
                        {
                            "resref": "plc_ends",
                            "position_phyxel": [18.01, 0.0, 19.04],
                            "bearing": math.pi / 2.0,
                        },
                        {
                            "resref": "unmapped_source_model",
                            "position_phyxel": [10.0, 0.0, 11.0],
                        },
                    ]
                }
            }
        ]
    }

    props = kotor_import.plan_original_ship_props(
        manifest, vertical_offset_metres=32.0,
    )
    assert [prop["template"] for prop in props] == [
        "ship_supply_crate",
        "ship_broken_bulkhead_debris",
        "ship_scorch_plate",
        "ship_power_conduit",
        "ship_breach_frame",
        "ship_command_station",
    ]
    assert [prop["id"] for prop in props] == [
        "original_ship_prop_01",
        "original_ship_prop_02",
        "original_ship_prop_03",
        "original_ship_prop_04",
        "original_ship_prop_05",
        "original_ship_prop_06",
    ]
    assert props[0]["position"] == {"x": 1.0, "y": 30.75, "z": 2.0}
    assert props[0]["rotation"] == 90
    assert props[1]["rotation"] == 270
    assert props[3]["position"] == {"x": 12.0, "y": 30.75, "z": 13.0}
    assert props[3]["rotation"] == 180
    assert props[4]["position"] == {"x": 15.0, "y": 30.875, "z": 16.0}
    assert props[5]["position"] == {"x": 18.0, "y": 32.0, "z": 19.0}
    assert props[5]["rotation"] == 90
    assert all(prop["snap"] is False for prop in props)
    assert all("source" not in prop for prop in props)


def test_source_door_anchors_place_original_clear_frames_and_deduplicate_seams():
    manifest = {
        "modules": [
            {
                "instances": {
                    "doors": [
                        {
                            "resref": "private_a",
                            "position_phyxel": [1.03, -1.27, 2.06],
                            "bearing": math.pi / 2.0,
                        },
                        {
                            "resref": "invalid",
                            "position_phyxel": [float("nan"), 0.0, 0.0],
                            "bearing": 0.0,
                        },
                    ]
                }
            },
            {
                "instances": {
                    "doors": [
                        # Same physical seam and axis as private_a: one frame.
                        {
                            "resref": "private_a_other_module",
                            "position_phyxel": [1.18, -1.26, 2.12],
                            "bearing": -math.pi / 2.0,
                        },
                        # A perpendicular portal at the same junction is distinct.
                        {
                            "resref": "private_crossing",
                            "position_phyxel": [1.18, -1.26, 2.12],
                            "bearing": 0.0,
                        },
                        {
                            "resref": "private_b",
                            "position_phyxel": [5.02, 0.01, 6.04],
                            "bearing": math.pi,
                        },
                    ]
                }
            },
        ]
    }

    frames = kotor_import.plan_original_door_frames(
        manifest, vertical_offset_metres=32.0,
    )
    assert [frame["id"] for frame in frames] == [
        "original_ship_door_frame_01",
        "original_ship_door_frame_02",
        "original_ship_door_frame_03",
    ]
    assert all(frame["template"] == "ship_bulkhead_frame" for frame in frames)
    assert frames[0]["position"] == {"x": 1.0, "y": 30.75, "z": 2.0}
    assert frames[0]["rotation"] == 90
    assert frames[1]["rotation"] == 0
    assert frames[2]["position"] == {"x": 5.0, "y": 32.0, "z": 6.0}
    assert frames[2]["rotation"] == 180
    assert all(frame["snap"] is False for frame in frames)
    assert all("source" not in frame for frame in frames)


def test_triangle_box_overlap_rejects_separated_box():
    triangle = ((0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 0.0, 1.0))
    assert kotor_import.triangle_intersects_box(triangle, (0.25, 0.0, 0.25), 0.1)
    assert not kotor_import.triangle_intersects_box(triangle, (0.25, 1.0, 0.25), 0.1)


def test_voxelizer_is_deterministic_and_preserves_floor_material():
    wall = kotor_import.SurfaceTriangle(
        (0.0, 0.0, 0.0), (0.25, 0.0, 0.0), (0.0, 0.0, 0.25), "Metal"
    )
    floor = kotor_import.SurfaceTriangle(
        (0.0, 0.0, 0.0), (0.0, 0.0, 0.25), (0.25, 0.0, 0.0), "Steel"
    )
    first = kotor_import.voxelize_triangles([wall, floor])
    second = kotor_import.voxelize_triangles([wall, floor])
    assert first == second
    assert first
    assert set(first.values()) == {"Steel"}


def test_topology_ship_room_omits_render_clutter_and_builds_regular_shell():
    walkmesh = {
        (x, 0, z): "Steel"
        for x in range(4)
        for z in range(40)
    }
    # Non-walkable/source-like fragments in the WOK input are not copied into
    # the topology shell, regardless of their height or material.
    walkmesh[(2, 80, 2)] = "Metal"
    walkmesh[(3, 70, 3)] = "vox_18"

    room, stats = kotor_import.build_topology_ship_room(
        walkmesh,
        room_name="corridor",
        ceiling_clearance_cells=24,
        light_period_cells=32,
    )

    assert stats["floor_cells"] == 160
    assert stats["floor_infill_cells"] == 0
    assert stats["light_fixtures"] == 2
    assert stats["light_cells"] > 0
    assert stats["light_housing_cells"] == 0
    assert max(y for _x, y, _z in room) == 24
    assert (2, 80, 2) not in room
    assert (3, 70, 3) not in room
    assert all(room[(x, 0, z)] == "Steel" for x in range(4) for z in range(40))
    assert all(
        room[(x, 24, z)] in {"MetalCeiling", "glow"}
        for x in range(4)
        for z in range(40)
    )
    assert stats["ceiling_cap_cells"] == 0
    assert stats["light_conduit_cells"] == 0
    assert stats["light_housing_cells"] == 0
    assert not any(y == 25 and material == "glow" for (_, y, _), material in room.items())
    assert any(material == "glow" for material in room.values())
    assert room[(-1, 12, 10)] == "Metal"
    assert room[(4, 12, 10)] == "Metal"


def test_narrow_floor_gap_cleanup_fills_bounded_slots_not_concave_exterior():
    deck = {(x, z): 0 for x in range(20) for z in range(20)}
    for x in range(8, 12):
        for z in range(8, 12):
            deck.pop((x, z))
    concave_u = {
        (x, z): 0
        for x in range(20)
        for z in range(20)
        if x == 0 or z in {0, 19}
    }

    added = kotor_import.fill_narrow_floor_gaps(deck, close_radius_cells=3)
    u_added = kotor_import.fill_narrow_floor_gaps(concave_u, close_radius_cells=3)

    assert (9, 9) in added
    assert (10, 10) not in u_added


def test_floor_footprint_snaps_to_global_half_metre_blocks_without_cutting():
    floors = {(3, 3): 0, (4, 4): 2}

    added = kotor_import.snap_floor_footprint(floors, block_cells=4)

    assert len(added) == 30
    assert added[(0, 0)] == 0
    assert added[(7, 7)] == 2
    assert (3, 3) not in added
    assert (4, 4) not in added


def test_topology_ship_room_keeps_door_and_adjacent_room_edges_open():
    walkmesh = {(x, 0, z): "Steel" for x in range(20) for z in range(4)}
    owners = {(20, 0, z): {"next_room"} for z in range(2, 4)}
    doors = [{"id": "door", "cell": [-1, 0, 1]}]

    room, stats = kotor_import.build_topology_ship_room(
        walkmesh,
        doors,
        owners,
        room_name="room",
        ceiling_clearance_cells=24,
        light_period_cells=32,
    )

    assert stats["intentional_portal_edges"] > 0
    assert stats["adjacent_room_edges"] == 2
    assert (-1, 12, 1) not in room
    assert (20, 12, 2) not in room
    assert (20, 12, 3) not in room
    assert (20, 12, 0) in room


def test_original_ship_dressing_adds_ceiling_lights_and_floor_panels():
    cells = {
        (x, 0, z): "Steel"
        for x in range(16)
        for z in range(6)
    }
    # Existing collision at a would-be ceiling location must win.
    cells[(3, 18, 2)] = "Basalt"
    # Source-derived boundary wall: alarm dressing may recolor it but must not
    # create any new wall geometry.
    for x in range(16):
        for y in (9, 10):
            cells[(x, y, -1)] = "Metal"
    dressed, stats = kotor_import.dress_ship_interior(
        cells,
        ceiling_clearance_cells=20,
        panel_period_cells=8,
        floor_seam_cells=4,
        beam_period_cells=8,
        hazard_period_cells=8,
        alarm_period_cells=8,
    )

    assert dressed[(3, 18, 2)] == "Basalt"
    assert (
        stats["ceiling_cells"] + stats["ceiling_source_footprint_cells"]
    ) == 96
    assert stats["light_cells"] > 0
    assert stats["visible_light_cells"] > 0
    assert stats["light_conduit_cells"] > 0
    assert stats["light_conduit_cover_cells"] == 0
    assert stats["light_housing_cells"] > 0
    assert stats["ceiling_beam_cells"] > 0
    assert stats["floor_trim_cells"] > 0
    assert stats["hazard_cells"] > 0
    assert stats["alarm_cells"] > 0
    assert any(material == "glow" for material in dressed.values())
    assert any(material == "MetalCeiling" for material in dressed.values())
    assert dressed[(0, 0, 1)] == "Metal"
    assert any(material == "vox_18" for material in dressed.values())
    assert not any(material == "glow_red" for material in dressed.values())
    # Actor-height clearance remains untouched below the overhead ribs.
    assert all((1, y, 1) not in dressed for y in range(1, 18))


def test_ceiling_fixture_budget_can_cover_each_occupied_tile_of_a_split_floor():
    # Two narrow deck bands with empty space across the room centre reproduce
    # the private rooms where the former centreline pattern placed no lamps.
    cells = {
        (x, 0, z): "Steel"
        for x in range(40)
        for z in (*range(3), *range(12, 15))
    }
    # Source roof detail one cell above the nominal ceiling must not cut the
    # concealed ownership conduit into dozens of runtime light sources.
    cells.update({
        (x, 21, z): "Metal"
        for x in range(40)
        for z in (*range(3), *range(12, 15))
    })
    dressed, stats = kotor_import.dress_ship_interior(
        cells,
        ceiling_clearance_cells=20,
        panel_period_cells=8,
        floor_seam_cells=4,
        beam_period_cells=8,
        hazard_period_cells=8,
        alarm_period_cells=8,
        wall_rib_period_cells=8,
        max_light_fixtures=2,
    )

    occupied_tiles = {
        (x // 8, z // 8)
        for x, _, z in cells
    }
    lit_tiles = {
        (x // 8, z // 8)
        for (x, _, z), material in dressed.items()
        if material == "glow"
    }
    assert lit_tiles == occupied_tiles
    assert stats["light_cells"] >= len(occupied_tiles)
    assert stats["light_fixtures"] == 2

    glow = {cell for cell, material in dressed.items() if material == "glow"}
    components = 0
    while glow:
        components += 1
        frontier = [glow.pop()]
        while frontier:
            x, y, z = frontier.pop()
            for neighbour in (
                (x - 1, y, z), (x + 1, y, z),
                (x, y - 1, z), (x, y + 1, z),
                (x, y, z - 1), (x, y, z + 1),
            ):
                if neighbour in glow:
                    glow.remove(neighbour)
                    frontier.append(neighbour)
    assert components == stats["light_fixtures"]

    # The ownership path is concealed above the roof. At the room-facing roof
    # plane the fixtures remain separate panels, one per occupied 1 m tile,
    # instead of reading as a continuous glowing rail.
    visible_glow = {
        cell for cell, material in dressed.items()
        if material == "glow" and cell[1] == 20
    }
    visible_components = 0
    while visible_glow:
        visible_components += 1
        frontier = [visible_glow.pop()]
        while frontier:
            x, y, z = frontier.pop()
            for neighbour in (
                (x - 1, y, z), (x + 1, y, z),
                (x, y, z - 1), (x, y, z + 1),
            ):
                if neighbour in visible_glow:
                    visible_glow.remove(neighbour)
                    frontier.append(neighbour)
    assert visible_components == len(occupied_tiles)
    assert stats["visible_light_cells"] < stats["light_cells"]
    assert stats["light_conduit_cells"] > 0


def test_ceiling_fixture_budget_defaults_to_one_owned_source_per_room():
    cells = {
        (x, 0, z): "Steel"
        for x in range(40)
        for z in (*range(3), *range(12, 15))
    }
    dressed, stats = kotor_import.dress_ship_interior(
        cells,
        ceiling_clearance_cells=20,
        panel_period_cells=8,
        floor_seam_cells=4,
        beam_period_cells=8,
        hazard_period_cells=8,
        alarm_period_cells=8,
        wall_rib_period_cells=8,
    )

    glow = {cell for cell, material in dressed.items() if material == "glow"}
    assert glow
    assert stats["light_fixtures"] == 1
    frontier = [glow.pop()]
    while frontier:
        x, y, z = frontier.pop()
        for neighbour in (
            (x - 1, y, z), (x + 1, y, z),
            (x, y - 1, z), (x, y + 1, z),
            (x, y, z - 1), (x, y, z + 1),
        ):
            if neighbour in glow:
                glow.remove(neighbour)
                frontier.append(neighbour)
    assert not glow


def test_ceiling_infill_roofs_only_floor_holes_disconnected_from_exterior():
    closed_ring = {
        (x, 0, z): "Steel"
        for x in range(9)
        for z in range(9)
        if x in (0, 8) or z in (0, 8)
    }
    closed, closed_stats = kotor_import.dress_ship_interior(
        closed_ring,
        ceiling_clearance_cells=20,
        panel_period_cells=8,
        floor_seam_cells=4,
        beam_period_cells=8,
        hazard_period_cells=8,
        alarm_period_cells=8,
        wall_rib_period_cells=8,
    )
    assert closed_stats["ceiling_infill_cells"] == 49
    assert all((x, 20, z) in closed for x in range(1, 8) for z in range(1, 8))

    # Removing one perimeter deck cell connects the same void to the padded
    # exterior, making it a portal/concavity rather than a roofable cavity.
    open_ring = dict(closed_ring)
    del open_ring[(4, 0, 0)]
    opened, open_stats = kotor_import.dress_ship_interior(
        open_ring,
        ceiling_clearance_cells=20,
        panel_period_cells=8,
        floor_seam_cells=4,
        beam_period_cells=8,
        hazard_period_cells=8,
        alarm_period_cells=8,
        wall_rib_period_cells=8,
    )
    assert open_stats["ceiling_infill_cells"] == 0
    assert (4, 20, 4) not in opened


def test_ship_ceiling_is_planar_and_replaces_high_source_fragments():
    cells = {}
    for x in range(16):
        floor_y = 0 if x < 8 else 2
        for z in range(4):
            cells[(x, floor_y, z)] = "Steel"
            cells[(x, floor_y + 20, z)] = "Metal"

    dressed, stats = kotor_import.dress_ship_interior(
        cells,
        ceiling_clearance_cells=20,
        panel_period_cells=8,
        floor_seam_cells=4,
        beam_period_cells=8,
        hazard_period_cells=8,
        alarm_period_cells=8,
        wall_rib_period_cells=8,
    )

    # Highest deck is y=2, so one level y=22 roof spans both deck levels.
    assert all((x, 22, z) in dressed for x in range(16) for z in range(4))
    assert (0, 20, 0) not in dressed
    assert stats["ceiling_cleanup_cells"] == 64


def test_shallow_nonwalkable_surfaces_support_roof_without_promoting_walls():
    cells = {(0, 0, 0): "Steel"}
    # A flat non-walkable ledge connects to the deck and should remain roofed.
    for x in (1, 2):
        cells[(x, -1, 0)] = "Metal"
        cells[(x, 0, 0)] = "Metal"
    # A full-height wall is collision, not a roof-support surface.
    for y in range(9):
        cells[(3, y, 0)] = "Metal"
    # A shallow but isolated high fragment is not part of the room footprint.
    cells[(10, 12, 0)] = "Metal"

    supports = kotor_import.shallow_nonwalkable_roof_supports(
        cells, {(0, 0): 0},
    )
    assert supports == {(1, 0): 0, (2, 0): 0}

    dressed, stats = kotor_import.dress_ship_interior(
        cells,
        ceiling_clearance_cells=20,
        panel_period_cells=8,
        floor_seam_cells=4,
        beam_period_cells=8,
        hazard_period_cells=8,
        alarm_period_cells=8,
        wall_rib_period_cells=8,
    )
    assert dressed[(1, 20, 0)] == "MetalCeiling"
    assert dressed[(2, 20, 0)] == "MetalCeiling"
    assert (3, 20, 0) not in dressed
    assert (10, 32, 0) not in dressed
    assert stats["ceiling_nonwalkable_surface_cells"] == 2


def test_wall_caps_close_only_existing_structural_columns():
    cells = {(x, 0, z): "Steel" for x in range(8) for z in range(4)}
    # Four tall source-wall columns should meet the generated ceiling.
    for x in range(4):
        for y in range(1, 15):
            cells[(x, y, -1)] = "Metal"
    # Low rails are intentional open silhouettes and must not be extended.
    for x in range(4, 8):
        for y in range(1, 9):
            cells[(x, y, -1)] = "Metal"

    dressed, stats = kotor_import.dress_ship_interior(
        cells,
        ceiling_clearance_cells=20,
        panel_period_cells=8,
        floor_seam_cells=4,
        beam_period_cells=8,
        hazard_period_cells=8,
        alarm_period_cells=8,
        wall_rib_period_cells=8,
    )

    for x in range(4):
        assert all(dressed[(x, y, -1)] == "Metal" for y in range(15, 21))
    assert all((x, 9, -1) not in dressed for x in range(4, 8))
    assert stats["wall_cap_cells"] == 24


def test_room_specific_dressing_is_deterministic_varied_and_actor_clear():
    cells = {(x, 0, z): "Steel" for x in range(20) for z in range(8)}
    for x in range(20):
        for y in range(1, 21):
            cells[(x, y, -1)] = "Metal"

    kwargs = {
        "ceiling_clearance_cells": 20,
        "panel_period_cells": 8,
        "floor_seam_cells": 4,
        "beam_period_cells": 8,
        "hazard_period_cells": 8,
        "alarm_period_cells": 8,
        "wall_rib_period_cells": 8,
    }
    room_a, stats_a = kotor_import.dress_ship_interior(
        cells, style_key="room-a", **kwargs,
    )
    room_a_again, stats_a_again = kotor_import.dress_ship_interior(
        cells, style_key="room-a", **kwargs,
    )
    room_b, _ = kotor_import.dress_ship_interior(
        cells, style_key="room-b", **kwargs,
    )

    assert room_a == room_a_again
    assert stats_a == stats_a_again
    assert room_a != room_b
    assert stats_a["wall_rib_cells"] > 0
    assert stats_a["damage_cells"] > 0
    assert stats_a["conduit_cells"] == 0
    assert stats_a["landmark_cells"] > 0
    assert any(material == "Slate" for material in room_a.values())
    assert any(material == "vox_21" for material in room_a.values())
    assert not any(material == "glow_blue" for material in room_a.values())

    # New collision exists only at the ceiling/rib band. Wall details are
    # recolors of source cells, and the actor-height volume remains untouched.
    added = set(room_a) - set(cells)
    assert added
    assert min(y for _, y, _ in added) >= 18


def test_ship_dressing_rejects_headroom_that_cannot_fit_a_player():
    with pytest.raises(ValueError, match="two metres"):
        kotor_import.dress_ship_interior(
            {(0, 0, 0): "Steel"}, ceiling_clearance_cells=15
        )


def test_escape_console_faces_the_room_and_keeps_interaction_target_clear():
    structure, region = kotor_import.plan_escape_console(
        {
            "position_phyxel": [85.0, -0.2, 41.0],
            "bearing": -math.pi / 2.0,
        },
        vertical_offset_metres=32.0,
    )

    assert structure == {
        "type": "template",
        "id": "escape_pod_console",
        "template": "ship_escape_console",
        "position": {"x": 80.75, "y": 31.875, "z": 40.625},
        "rotation": 0,
        "snap": False,
    }
    assert region == {
        "from": {"x": 81.25, "y": 31.625, "z": 41.75},
        "to": {"x": 82.75, "y": 32.875, "z": 43.25},
    }
    assert (region["from"]["y"] + region["to"]["y"]) / 2.0 == 32.25
    assert 32.25 < structure["position"]["y"] + 1.75


def test_escape_pod_shell_aligns_with_side_console_without_covering_interaction_point():
    source = {
        "position_phyxel": [85.0, -0.2, 41.0],
        "bearing": -math.pi / 2.0,
    }
    console, region = kotor_import.plan_escape_console(
        source, vertical_offset_metres=32.0,
    )
    shell = kotor_import.plan_escape_pod_shell(
        source, vertical_offset_metres=32.0,
    )

    assert shell == {
        "type": "template",
        "id": "escape_pod_shell",
        "template": "ship_escape_pod_shell",
        "position": {"x": 85.0, "y": 31.875, "z": 41.0},
        "rotation": 0,
        "snap": False,
    }
    assert shell["rotation"] == console["rotation"]
    assert console["position"]["x"] + kotor_import.SHIP_ESCAPE_CONSOLE_WIDTH_METRES == pytest.approx(
        shell["position"]["x"] - 1.75
    )
    assert region["from"]["z"] > shell["position"]["z"]


def test_escape_pod_hatch_is_open_and_hinged_across_the_shell_front():
    source = {
        "position_phyxel": [85.0, -0.2, 41.0],
        "bearing": -math.pi / 2.0,
    }

    hatch = kotor_import.plan_escape_pod_hatch(
        source, vertical_offset_metres=32.0,
    )

    assert hatch == {
        "id": "escape_pod_hatch",
        "template": "door_escape_pod_hatch",
        "position": {"x": 83.5, "y": 31.875, "z": 41.25},
        "rotation": 0,
        "openAngle": 100.0,
        "swingSpeed": 90.0,
        "thickness": 2,
        "open": True,
        "locked": False,
    }

    assert kotor_import.escape_pod_interior_position(
        kotor_import.plan_escape_pod_shell(
            source, vertical_offset_metres=32.0,
        )
    ) == {"x": 85.0, "y": 32.75, "z": 38.75}
    launch_camera = kotor_import.escape_pod_launch_camera(
        kotor_import.plan_escape_pod_shell(
            source, vertical_offset_metres=32.0,
        )
    )
    assert launch_camera["type"] == "set_camera_pose"
    assert launch_camera["position"] == pytest.approx(
        {"x": 85.25, "y": 33.825, "z": 43.2}
    )
    assert launch_camera["target"] == pytest.approx(
        {"x": 85.0, "y": 33.85, "z": 38.75}
    )
    assert launch_camera["yaw"] == pytest.approx(-93.215484, abs=1e-5)
    assert launch_camera["pitch"] == pytest.approx(0.321376, abs=1e-5)
    assert launch_camera["projection"] == "perspective"
    assert launch_camera["fov"] == 50.0


def test_confrontation_camera_frames_the_actor_axis_from_its_left_side():
    trask = {"x": 43.0, "y": 32.0, "z": 118.0}
    antagonist = {"x": 43.3, "y": 32.0, "z": 121.5}

    pose = kotor_import.confrontation_camera_pose(trask, antagonist)
    midpoint = {
        "x": (trask["x"] + antagonist["x"]) * 0.5,
        "z": (trask["z"] + antagonist["z"]) * 0.5,
    }

    assert pose["type"] == "set_camera_pose"
    assert pose["position"]["x"] < midpoint["x"] - 4.0
    assert math.hypot(
        pose["position"]["x"] - midpoint["x"],
        pose["position"]["z"] - midpoint["z"],
    ) == pytest.approx(math.hypot(4.5, 0.35))
    assert pose["position"]["y"] == pytest.approx(33.6)
    assert pose["pitch"] < 0.0
    assert pose["projection"] == "perspective"
    assert pose["fov"] == 50.0

    with pytest.raises(ValueError, match="distinct positions"):
        kotor_import.confrontation_camera_pose(trask, dict(trask))


def test_confrontation_observer_stands_before_trask_on_the_actor_axis():
    trask = {"x": 43.0, "y": 32.0, "z": 118.0}
    antagonist = {"x": 43.3, "y": 32.0, "z": 121.5}

    observer = kotor_import.confrontation_observer_position(trask, antagonist)

    assert observer["y"] == 32.0
    assert math.hypot(
        observer["x"] - trask["x"],
        observer["z"] - trask["z"],
    ) == pytest.approx(1.8)
    assert (
        (observer["x"] - trask["x"]) * (antagonist["x"] - trask["x"])
        + (observer["z"] - trask["z"]) * (antagonist["z"] - trask["z"])
    ) < 0.0
    with pytest.raises(ValueError, match="distinct positions"):
        kotor_import.confrontation_observer_position(trask, dict(trask))
    with pytest.raises(ValueError, match="positive"):
        kotor_import.confrontation_observer_position(trask, antagonist, 0.0)


def test_grid8_template_round_trips_cell_count_and_records_origin():
    cells = {
        (-2, 4, 7): "Metal",
        (-1, 4, 7): "Metal",
        (-2, 5, 7): "Steel",
    }
    text, origin, bounds, boxes = kotor_import.render_grid8_template(
        cells, source_name="synthetic_room", source_sha256="0" * 64
    )
    assert text.startswith("# grid: 8\n")
    assert "# world_origin_cells: -2 4 7" in text
    assert origin == (-2, 4, 7)
    assert bounds == (2, 2, 1)
    assert boxes == 2


def test_empty_room_template_is_rejected_explicitly():
    with pytest.raises(ValueError, match="empty room"):
        kotor_import.render_grid8_template(
            {}, source_name="visibility_only", source_sha256="0" * 64
        )


def test_door_blueprint_record_keeps_lock_and_script_semantics_without_asset_data():
    blueprint = SimpleNamespace(
        locked=True,
        lockable=False,
        key_required=True,
        key_name="bridge_key",
        auto_remove_key=False,
        open_state=0,
        plot=True,
        on_click="",
        on_closed="close_bridge",
        on_lock="",
        on_open="open_bridge",
        on_open_failed="door_denied",
        on_unlock="unlock_bridge",
    )
    record = kotor_import._door_blueprint_record(blueprint, b"private-utd-bytes")
    assert record["locked"] is True
    assert record["key_required"] is True
    assert record["key_name"] == "bridge_key"
    assert record["auto_remove_key"] is False
    assert record["scripts"] == {
        "on_closed": "close_bridge",
        "on_open": "open_bridge",
        "on_open_failed": "door_denied",
        "on_unlock": "unlock_bridge",
    }
    assert record["sha256"] == kotor_import._sha256(b"private-utd-bytes")
    assert "private-utd-bytes" not in str(record)


def test_game_definition_uses_exact_room_origins_and_authored_entry():
    room = {
        "name": "room_a",
        "bounds_phyxel_metres": {"min": [10.0, -1.25, 20.0], "max": [20.0, 2.0, 30.0]},
        "template": {
            "relative_path": "templates_g8/kotor_rooms/room_a.voxel",
            "spawn_metres": [10.0, -1.25, 20.0],
        },
    }
    manifest = {
        "modules": [
            {
                "entry": {
                    "position_phyxel": [15.0, -1.25, 22.0],
                    "direction_radians": 1.5707963267948966,
                },
                "rooms": [room],
            }
        ]
    }
    definition = kotor_import.build_game_definition(manifest, vertical_offset_metres=32.0)
    assert definition["world"]["type"] == "Empty"
    assert definition["structures"][0]["path"] == "templates_g8/kotor_rooms/room_a.voxel"
    assert definition["structures"][0]["position"] == {"x": 10.0, "y": 30.75, "z": 20.0}
    assert definition["structures"][0]["snap"] is False
    assert definition["navigation"] == {"materials": {
        "Steel": "include",
        "Metal": "include",
        "MetalCeiling": "exclude",
    }}
    assert definition["structures"][0]["navigation"] == {
        "surface": "exclude",
        "bounds": {
            "min": {"x": 10.0, "y": 33.0, "z": 20.0},
            "max": {"x": 20.0, "y": 34.0, "z": 30.0},
        },
    }
    assert definition["player"]["position"] == {"x": 15.0, "y": 31.0, "z": 22.0}
    assert definition["player"]["yaw"] == pytest.approx(90.0)
    assert definition["player"]["appearance"] == kotor_import.ship_crew_appearance()
    assert definition["player"]["weapon"] == "short_sword"
    assert definition["combat"] == {
        "mode": "real_time",
        "player_attack_bonus": 20,
        "player_damage": "1d6+4",
        "player_reach_feet": 5.0,
        "max_player_queue": 4,
        "decision_log": True,
    }
    assert definition["camera"]["mode"] == "third_person"
    assert definition["camera"]["controlScheme"] == "wow"
    assert definition["camera"]["distance"] == 4.75
    assert definition["camera"]["fov"] == 50.0
    assert definition["camera"]["eyeHeight"] == 0.95
    assert definition["camera"]["shoulderOffset"] == 0.0
    assert definition["camera"]["adaptiveShoulder"] is False
    assert definition["camera"]["collisionRecoverySpeed"] == 8.0
    assert definition["camera"]["pitch"] == -12.0
    volumes = definition["camera"]["compositionVolumes"]
    assert len(volumes) == 1
    assert volumes[0]["id"] == "endar_spire_interior"
    assert volumes[0]["distance"] == 4.25
    assert volumes[0]["pitch"] == -12.0
    assert volumes[0]["headingInfluence"] == 0.08
    assert definition["dayNight"] == {"enabled": False, "timeOfDay": 12.0}
    hud = {panel["id"]: panel for panel in definition["hud"]}
    assert hud["hud_objectives"]["visibleWhen"] == "objectives.activeAny"
    objective_list = next(
        child for child in hud["hud_objectives"]["children"]
        if child["id"] == "obj_list"
    )
    assert objective_list["bind"] == "objectives.active"
    assert hud["hud_health"]["children"][0]["size"] == [240, 24]
    assert all(
        child.get("id") != "gold_text"
        for child in hud["hud_health"]["children"]
    )


def test_private_reference_beat_map_binds_intent_without_runtime_dependency():
    manifest = {"modules": [{
        "name": "private_module",
        "entry": {"position_phyxel": [1.0, 2.0, 3.0]},
        "instances": {
            "creatures": [{"resref": "source_actor", "position_phyxel": [2.0, 2.0, 3.0]}],
            "triggers": [{
                "resref": "source_trigger",
                "position_phyxel": [4.0, 2.0, 3.0],
                "geometry_phyxel_local": [[-1.0, 0.0, -1.0], [1.0, 0.0, 1.0]],
            }],
            "doors": [],
            "placeables": [],
        },
    }]}
    definition = {
        "triggers": [{
            "id": "original_escape_beat",
            "then": [
                {"type": "start_combat", "group": "boarders"},
                {"type": "complete_objective", "id": "repel_boarders"},
            ],
        }],
        "npcs": [{
            "id": "shipmate",
            "dialogue": {"nodes": [{"text": "Fresh original line."}]},
        }],
    }

    beat_map = kotor_import.build_private_reference_beat_map(manifest, definition)

    assert beat_map["local_only"] is True
    assert beat_map["runtime_dependency"] is False
    assert beat_map["content_firewall"]["distributable_policy"] == "original_text_art_audio_only"
    assert beat_map["source_intent"]["beats"][1]["intent"] == "spatial_trigger_anchor"
    output = beat_map["original_outputs"]["beats"][0]
    assert output["id"] == "original_escape_beat"
    assert output["objective_ids"] == ["repel_boarders"]
    assert "runtime_trigger_fired" in output["acceptance_evidence"]
    assert beat_map["original_outputs"]["dialogues"][0]["node_count"] == 1
    assert "Fresh original line." not in json.dumps(beat_map)


def test_opening_slice_maps_private_instance_metadata_to_gameplay():
    room = {
        "name": "room_a",
        "bounds_phyxel_metres": {"min": [10.0, -1.25, 20.0], "max": [40.0, 2.0, 50.0]},
        "template": {
            "relative_path": "templates_g8/kotor_rooms/room_a.voxel",
            "spawn_metres": [10.0, -1.25, 20.0],
        },
    }
    manifest = {
        "modules": [
            {
                "entry": {
                    "position_phyxel": [15.0, -1.25, 22.0],
                    "direction_radians": 0.0,
                },
                "rooms": [room],
                "instances": {
                    "placeables": [
                        {
                            "resref": "footlker001",
                            "position_phyxel": [10.75, -1.125, 21.875],
                            "bearing": math.pi,
                        }
                    ],
                    "creatures": [
                        {"resref": "end_trask", "position_phyxel": [22.0, -1.25, 21.0]},
                        {"resref": "p_carth001", "position_phyxel": [35.0, 0.0, 45.0]},
                        {"resref": "n_sithsoldier004", "position_phyxel": [44.0, -1.25, 63.0]},
                        {"resref": "n_sithsoldier004", "position_phyxel": [47.5, -1.25, 60.5]},
                    ],
                    "triggers": [
                        {
                            "resref": "end_trig02",
                            "position_phyxel": [24.0, -1.0, 23.0],
                            "geometry_phyxel_local": [
                                [0.0, 0.0, 0.0],
                                [3.0, 0.0, 0.0],
                                [3.0, 0.0, 2.0],
                                [0.0, 0.0, 2.0],
                            ],
                        }
                    ],
                    "doors": [
                        {
                            "resref": "end_door02",
                            "bearing": math.pi / 2.0,
                            "position_phyxel": [40.0, -1.25, 20.0],
                            "blueprint": {"locked": True, "key_required": False},
                        },
                        {
                            "resref": "end_door05",
                            "bearing": 0.0,
                            "position_phyxel": [46.5, -1.25, 50.0],
                        },
                    ],
                },
            }
        ]
    }

    definition = kotor_import.build_game_definition(manifest, vertical_offset_metres=32.0)

    assert "weapon" not in definition["player"]
    assert definition["containers"] == [{
        "id": "opening_footlocker",
        "name": "Crew Footlocker",
        "position": {"x": pytest.approx(10.75), "y": 31.325, "z": pytest.approx(21.325)},
        "rotation": 180,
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

    assert definition["npcs"][0]["name"] == "Trask"
    assert definition["npcs"][0]["position"] == {"x": 22.0, "y": 31.0, "z": 21.0}
    assert definition["npcs"][0]["behavior"] == "follow"
    assert definition["npcs"][0]["follow"] == {
        "target": "player",
        "distance": 0.75,
        "repathDistance": 1.0,
        "teleportDistance": 40.0,
        "lateralOffset": 1.25,
        "trailingOffset": 2.5,
    }
    assert definition["npcs"][0]["appearance"] == kotor_import.ship_crew_appearance(
        companion=True
    )
    assert [objective["id"] for objective in definition["objectives"]] == [
        "meet_shipmate",
        "leave_quarters",
        "repel_boarders",
        "reach_command",
        "receive_escape_orders",
    ]
    assert definition["triggers"][0]["when"]["region"]["from"] == {
        "x": 24.0,
        "y": 30.0,
        "z": 23.0,
    }
    assert definition["triggers"][1]["then"][0]["type"] == "start_combat"
    assert definition["triggers"][1]["when"]["region"]["from"] == {
        "x": 34.0,
        "y": 29.75,
        "z": 50.5,
    }
    assert definition["triggers"][2]["when"] == {
        "event": "combat_victory",
        "encounter_id": "first_boarding_party",
    }
    assert definition["triggers"][3]["then"][-1] == {
        "type": "reveal_objective",
        "id": "receive_escape_orders",
    }
    assert [npc["name"] for npc in definition["npcs"]] == [
        "Trask",
        "Boarder Alpha",
        "Boarder Beta",
        "Carth",
    ]
    assert all(
        npc["appearance"] == kotor_import.boarder_appearance()
        for npc in definition["npcs"][1:3]
    )
    for boarder in definition["npcs"][1:3]:
        assert boarder["behavior"] == "ranged"
        assert boarder["weapon"] == "energy_pistol"
        assert boarder["aggro_range"] == pytest.approx(8.0)
        assert boarder["preferred_range"] == pytest.approx(8.0)
    carth = definition["npcs"][3]
    assert carth["position"] == {"x": 35.0, "y": 32.25, "z": 45.0}
    assert carth["appearance"] == kotor_import.ship_crew_appearance(companion=True)
    assert carth["dialogue"]["nodes"][-1]["actions"] == [
        {"type": "give_item", "id": "energy_pistol", "count": 1},
        {"type": "equip_item", "id": "energy_pistol"},
        {"type": "complete_objective", "id": "receive_escape_orders"},
        {"type": "show_victory"},
    ]
    assert definition["combat_ai"]["npc_Boarder Alpha"]["weapon"] == "shortsword"
    assert [door["id"] for door in definition["doors"]] == [
        "opening_end_door02",
        "opening_end_door05",
    ]
    assert definition["doors"][0]["position"] == pytest.approx(
        {"x": 40.0, "y": 30.75, "z": 21.5}
    )
    assert definition["doors"][0]["rotation"] == 90
    assert definition["doors"][0]["locked"] is True
    assert definition["doors"][0]["sourceBlueprint"]["locked"] is True
    assert definition["npcs"][0]["dialogue"]["nodes"][2]["actions"][0] == {
        "type": "unlock_door",
        "id": "opening_end_door02",
    }
    assert definition["doors"][1]["position"] == pytest.approx(
        {"x": 45.0, "y": 30.75, "z": 50.0}
    )


def test_full_private_sequence_extends_bridge_to_interactive_escape_pod():
    def room(name, x0, z0, x1, z1):
        return {
            "name": name,
            "bounds_phyxel_metres": {
                "min": [x0, -1.25, z0],
                "max": [x1, 2.0, z1],
            },
            "template": {
                "relative_path": f"templates_g8/kotor_rooms/{name}.voxel",
                "spawn_metres": [x0, -1.25, z0],
            },
        }

    modules = [
        {
            "name": "end_m01aa",
            "entry": {
                "position_phyxel": [15.0, -1.25, 22.0],
                "direction_radians": 0.0,
            },
            "rooms": [room("room_a", 10, 20, 55, 165)],
            "instances": {
                "creatures": [
                    {"resref": "end_trask", "position_phyxel": [22, -1.25, 21]},
                    {"resref": "p_carth001", "position_phyxel": [35, 0, 161]},
                    {"resref": "g_bandon001", "position_phyxel": [42, 0, 100]},
                    {"resref": "n_sithsoldier004", "position_phyxel": [44, -1.25, 63]},
                    {"resref": "n_sithsoldier004", "position_phyxel": [47.5, -1.25, 60.5]},
                ],
                "waypoints": [
                    {"resref": "end_wp_traskdie", "position_phyxel": [43, 0, 118]},
                    {"resref": "end_wp_traskdie", "position_phyxel": [42.5, 0, 110]},
                ],
                "triggers": [],
                "doors": [],
                "placeables": [],
            },
        },
        {
            "name": "end_m01ab",
            "entry": {
                "position_phyxel": [50, 0, 120],
                "direction_radians": 0.0,
            },
            "rooms": [room("room_b", 45, 38, 90, 125)],
            "instances": {
                "creatures": [
                    {
                        "resref": "g_sithtroop002",
                        "position_phyxel": [78 + i, 0, 50 + i],
                    }
                    for i in range(5)
                ],
                "placeables": [
                    {
                        "resref": "end_pod",
                        "position_phyxel": [85, -0.2, 41],
                        "bearing": -math.pi / 2.0,
                    }
                ],
                "triggers": [],
                "doors": [],
                "waypoints": [],
            },
        },
    ]
    definition = kotor_import.build_game_definition(
        {"modules": modules}, vertical_offset_metres=32.0
    )

    objective_ids = [objective["id"] for objective in definition["objectives"]]
    assert objective_ids[-4:] == [
        "receive_escape_orders",
        "reach_escape_pods",
        "clear_escape_pods",
        "launch_escape_pod",
    ]
    assert [npc["name"] for npc in definition["npcs"]][-5:] == [
        "Escape Guard 1",
        "Escape Guard 2",
        "Escape Guard 3",
        "Escape Guard 4",
        "Escape Guard 5",
    ]
    assert all(
        npc["appearance"] == kotor_import.boarder_appearance()
        for npc in definition["npcs"][-5:]
    )
    triggers = {trigger["id"]: trigger for trigger in definition["triggers"]}
    assert triggers["reach_command"]["then"][-1] == {
        "type": "reveal_objective",
        "id": "receive_escape_orders",
    }
    carth = next(npc for npc in definition["npcs"] if npc["name"] == "Carth")
    assert carth["dialogue"]["nodes"][-1]["actions"][-1] == {
        "type": "reveal_objective",
        "id": "reach_escape_pods",
    }
    assert triggers["escape_pod_boarding_party_defeated"]["when"] == {
        "event": "combat_victory",
        "encounter_id": "escape_pod_boarding_party",
    }
    assert triggers["launch_escape_pod"]["when"]["interact"] is True
    assert triggers["launch_escape_pod"]["when"]["region"] == {
        "from": {"x": 81.25, "y": 31.625, "z": 41.75},
        "to": {"x": 82.75, "y": 32.875, "z": 43.25},
    }
    assert triggers["launch_escape_pod"]["then"][-1] == {
        "type": "show_narrative",
        "title": "ESCAPE POD AWAY",
        "text": [
            "The launch clamps release with a hard metallic snap.",
            "Behind you, the stricken cruiser burns as the pod clears the battle.",
        ],
        "button": "Continue",
        "after": "victory",
        "delay": 2.5,
    }
    assert triggers["launch_escape_pod"]["then"][0] == {
        "type": "play_sound",
        "event": "furniture.activate",
        "volume": 0.85,
        "position": {"x": 82.0, "y": 32.25, "z": 42.5},
    }
    assert triggers["launch_escape_pod"]["then"][1] == {
        "type": "set_world_overlays_visible",
        "visible": False,
    }
    assert triggers["launch_escape_pod"]["then"][2] == {
        "type": "set_camera_pose",
        "position": {"x": 85.25, "y": 33.825, "z": 43.2},
        "target": {"x": 85.0, "y": 33.85, "z": 38.75},
        "yaw": pytest.approx(-93.215484, abs=1e-5),
        "pitch": pytest.approx(0.321376, abs=1e-5),
        "projection": "perspective",
        "fov": 50.0,
        "validation": {
            "solve": True,
            "required": True,
            "max_adjustment": 1.5,
            "max_fov": 65.0,
        },
    }
    assert triggers["launch_escape_pod"]["then"][3] == {
        "type": "seat_player",
        "position": {"x": 85.0, "y": 32.75, "z": 38.75},
        "floor_y": 31.875,
        "yaw": 0.0,
    }
    assert triggers["launch_escape_pod"]["then"][4] == {
        "type": "close_door",
        "id": "escape_pod_hatch",
        "delay": 1.25,
    }
    assert triggers["launch_escape_pod"]["then"][5] == {
        "type": "play_sound",
        "event": "amb.wind.gust",
        "volume": 0.65,
        "position": {"x": 82.0, "y": 32.25, "z": 42.5},
        "delay": 0.35,
    }
    assert triggers["launch_escape_pod"]["then"][6] == {
        "type": "complete_objective",
        "id": "launch_escape_pod",
        "delay": 2.2,
    }
    assert definition["structures"][-2] == {
        "type": "template",
        "id": "escape_pod_shell",
        "template": "ship_escape_pod_shell",
        "position": {"x": 85.0, "y": 31.875, "z": 41.0},
        "rotation": 0,
        "snap": False,
    }
    assert definition["structures"][-1] == {
        "type": "template",
        "id": "escape_pod_console",
        "template": "ship_escape_console",
        "position": {"x": 80.75, "y": 31.875, "z": 40.625},
        "rotation": 0,
        "snap": False,
    }
    assert definition["doors"][-1] == {
        "id": "escape_pod_hatch",
        "template": "door_escape_pod_hatch",
        "position": {"x": 83.5, "y": 31.875, "z": 41.25},
        "rotation": 0,
        "openAngle": 100.0,
        "swingSpeed": 90.0,
        "thickness": 2,
        "open": True,
        "locked": False,
    }
    confrontation = triggers["companion_holds_the_line"]["then"]
    assert [action["type"] for action in confrontation] == ["start_cinematic"]
    timeline = confrontation[0]["timeline"]
    assert timeline["id"] == "companion_last_stand"
    assert timeline["owner"] == "story_camera"
    steps = timeline["steps"]
    assert [step["id"] for step in steps] == [
        "stage", "strike", "impact", "recover", "hold_death",
        "remove_companion", "remove_antagonist",
    ]
    stage = steps[0]["actions"]
    assert [action["type"] for action in stage] == [
        "set_world_overlays_visible", "set_npc_position", "spawn_npc",
        "equip_npc_item", "equip_npc_item", "set_camera_pose",
        "play_semantic_pose", "play_semantic_pose",
    ]
    confrontation_camera = stage[5]
    assert confrontation_camera["actors"] == ["npc_Trask", "npc_Darth Bandon"]
    assert confrontation_camera["validation"] == {
        "solve": True,
        "required": True,
        "framing_padding": 0.06,
        "max_adjustment": 2.0,
        "max_fov": 65.0,
    }
    assert stage[0] == {"type": "set_world_overlays_visible", "visible": False}
    camera = stage[5]
    assert camera["position"] == pytest.approx(
        kotor_import.confrontation_camera_pose(
            stage[1]["position"], stage[2]["position"],
        )["position"]
    )
    spawn = stage[2]
    assert stage[1] == {
        "type": "set_npc_position",
        "name": "Trask",
        "position": {"x": 43.0, "y": 32.0, "z": 118.0},
        "yaw": pytest.approx(math.degrees(math.atan2(
            spawn["position"]["x"] - 43.0,
            spawn["position"]["z"] - 118.0,
        ))),
        "suspend_behavior": True,
    }
    assert spawn["name"] == "Darth Bandon"
    assert spawn["appearance"] == kotor_import.dark_duelist_appearance()
    assert math.hypot(
        spawn["position"]["x"] - 43.0,
        spawn["position"]["z"] - 118.0,
    ) == pytest.approx(kotor_import.CONFRONTATION_STRIKE_DISTANCE_METRES)
    assert kotor_import.CONFRONTATION_STRIKE_DISTANCE_METRES >= 0.65
    assert stage[3] == {
        "type": "equip_npc_item", "name": "Trask", "item": "energy_blade_blue",
    }
    assert stage[4] == {
        "type": "equip_npc_item", "name": "Darth Bandon", "item": "energy_blade_red",
    }
    assert stage[6]["semantic"] == "point"
    assert stage[7]["semantic"] == "weapon_ready"
    assert steps[0]["wait"]["seconds"] == pytest.approx(
        kotor_import.CONFRONTATION_ATTACK_DELAY_SECONDS
    )
    assert steps[1]["action"]["semantic"] == "duelist_strike"
    assert steps[1]["wait"]["seconds"] == pytest.approx(
        kotor_import.CONFRONTATION_ATTACK_DURATION_SECONDS
        * kotor_import.CONFRONTATION_ATTACK_HIT_FRACTION
    )
    impact = steps[2]["actions"]
    assert [action["type"] for action in impact] == [
        "play_sound", "exit_semantic_pose", "set_npc_dead",
    ]
    assert impact[-1]["name"] == "Trask"
    assert impact[-1]["backward"] is True
    assert steps[3]["wait"] == {
        "type": "animation_complete", "actor": "npc_Trask",
    }
    assert steps[3]["timeout"] == pytest.approx(
        kotor_import.CONFRONTATION_DEATH_CLIP_SECONDS + 1.0
    )
    assert steps[4]["wait"]["seconds"] == pytest.approx(
        kotor_import.CONFRONTATION_DEATH_HOLD_SECONDS
    )
    assert kotor_import.CONFRONTATION_DEATH_HOLD_SECONDS >= 1.0
    assert steps[5]["action"] == {"type": "remove_npc", "name": "Trask"}
    assert steps[6]["action"] == {"type": "remove_npc", "name": "Darth Bandon"}
    assert [action["type"] for action in timeline["on_complete"]] == [
        "release_camera", "set_world_overlays_visible",
    ]
    assert definition["animationSemantics"]["duelist_strike"]["clips"][0] == "sword1h_light1"
    region = triggers["companion_holds_the_line"]["when"]["region"]
    observer = kotor_import.confrontation_observer_position(
        stage[1]["position"], stage[2]["position"],
    )
    region_center = {
        axis: (region["from"][axis] + region["to"][axis]) * 0.5
        for axis in ("x", "y", "z")
    }
    assert region_center["x"] == pytest.approx(observer["x"])
    assert region_center["z"] == pytest.approx(observer["z"])
    # Trigger volumes span above the walk surface, so their Y midpoint is one
    # metre above the player/NPC foot position.
    assert region_center["y"] == pytest.approx(observer["y"] + 1.0)
    assert region["to"]["x"] - region["from"]["x"] == pytest.approx(1.6)
    assert region["to"]["z"] - region["from"]["z"] == pytest.approx(1.6)
    assert math.hypot(
        observer["x"] - stage[1]["position"]["x"],
        observer["z"] - stage[1]["position"]["z"],
    ) == pytest.approx(1.8)
    assert set(definition["combat_ai"]) >= {
        "npc_Boarder Alpha",
        "npc_Escape Guard 1",
        "npc_Escape Guard 5",
    }


def test_private_output_guard_refuses_worktree(tmp_path):
    repo = tmp_path / "repo"
    inside = repo / "derived"
    repo.mkdir()
    with pytest.raises(ValueError, match="inside the repository"):
        kotor_import.ensure_private_output(inside, repo, False)
    kotor_import.ensure_private_output(inside, repo, True)
    kotor_import.ensure_private_output(tmp_path / "elsewhere", repo, False)
