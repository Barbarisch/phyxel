"""MCP mesh import / Meshy tools (feedback 2026-12-18, skytest): project-local grid-8 templates, refusals before
any credits are spent, reuse of a paid model, the budget warning. No network: the paid path is stubbed."""
import json
import sys
from pathlib import Path

import pytest

trimesh = pytest.importorskip("trimesh")
np = pytest.importorskip("numpy")

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts" / "mcp"))
import meshy_mcp  # noqa: E402

mi = meshy_mcp.mi


def _crate_glb(path: Path):
    m = trimesh.creation.box(extents=[1.0, 0.5, 0.75])
    m.visual.face_colors = np.tile([150, 100, 60, 255], (len(m.faces), 1))
    m.export(str(path))
    return path


def test_local_import_writes_a_project_grid8_template(tmp_path):
    proj = tmp_path / "Game"
    proj.mkdir()
    src = _crate_glb(tmp_path / "crate.glb")
    out = meshy_mcp.import_local(str(proj), {"path": str(src), "name": "crate", "size": 0.5, "size_axis": "y",
                                             "preview": False}, log=lambda *_: None)
    assert out["ok"] and out["tier"] == "g8" and out["grid"] == 8
    tpl = Path(out["template_path"])
    assert tpl == proj / "resources" / "templates_g8" / "imported" / (out["template"] + ".voxel")
    assert tpl.read_text().splitlines()[0].startswith("#") and "\n# grid: 8\n" in tpl.read_text()
    # 1.0 x 0.5 x 0.75 m at 1/8 m: 8 x 4 x 6 cells, solid (a prop) = 192 cells
    assert out["bounds_m"] == [1.0, 0.5, 0.75], out["bounds_m"]
    assert out["cells"] == 8 * 4 * 6
    assert len(out["materials"]) == 1
    # the engine's resources were not touched
    assert not (Path(mi.TEMPLATES) / "imported" / tpl.name).exists()
    assert Path(out["work_dir"]).is_dir()


@pytest.mark.parametrize("args,needle", [
    ({"path": "missing.glb", "size": 1}, "not found"),
    ({"path": "x.fbx", "size": 1}, "not found"),
    ({"size": 0}, "size must be > 0"),
    ({"kind": "vehicle", "size": 1}, "kind 'vehicle' unknown"),
    ({"tier": "fine", "kind": "building", "size": 1}, "cannot use tier"),
    ({"size_axis": "w", "size": 1}, "size_axis"),
])
def test_bad_requests_are_refused(tmp_path, args, needle):
    src = _crate_glb(tmp_path / "c.glb")
    a = {"path": str(src), **args}
    with pytest.raises(mi.ImportError_) as e:
        meshy_mcp.import_local(str(tmp_path), a, log=lambda *_: None)
    assert needle in str(e.value)


def test_generate_refuses_before_spending(tmp_path, monkeypatch):
    calls = []
    monkeypatch.setattr(mi, "meshy_balance", lambda: calls.append("balance") or 1000)
    monkeypatch.setattr(mi, "generate_and_import", lambda *a, **k: calls.append("paid"))
    for a, needle in (({"name": "x", "size": 1}, "exactly one of"),
                      ({"name": "x", "size": 1, "prompt": "a", "image": "b.png"}, "exactly one of"),
                      ({"prompt": "a barrel", "size": 1}, "name is required"),
                      ({"name": "x", "prompt": "a barrel"}, "size")):
        with pytest.raises(mi.ImportError_) as e:
            meshy_mcp.generate(str(tmp_path), a, log=lambda *_: None)
        assert needle in str(e.value)
    assert calls == [], "nothing reached Meshy"


def test_a_name_generated_before_reuses_the_paid_model(tmp_path, monkeypatch):
    monkeypatch.setenv("MESHY_API_KEY", "test-key-not-real")
    paid = []
    monkeypatch.setattr(mi, "generate_and_import", lambda *a, **k: paid.append(a))
    proj = tmp_path / "Game"
    work = proj / "resources" / "meshy" / "barrel"
    work.mkdir(parents=True)
    _crate_glb(work / "barrel.meshy.glb")
    out = meshy_mcp.generate(str(proj), {"name": "barrel", "prompt": "a barrel", "size": 0.5, "preview": False},
                             log=lambda *_: None)
    assert paid == [], "the saved model was re-imported, nothing paid"
    assert out["reused_model"].endswith("barrel.meshy.glb") and out["cells"] > 0


def test_balance_warns_below_the_floor(monkeypatch):
    monkeypatch.setenv("MESHY_API_KEY", "test-key-not-real")
    monkeypatch.setattr(mi, "meshy_balance", lambda: mi.DEFAULT_BUDGET_FLOOR + 10)
    assert "warning" not in meshy_mcp.balance()
    monkeypatch.setattr(mi, "meshy_balance", lambda: mi.DEFAULT_BUDGET_FLOOR - 1)
    assert "below the budget floor" in meshy_mcp.balance()["warning"]


def test_the_key_is_never_in_a_result(tmp_path, monkeypatch):
    monkeypatch.setenv("MESHY_API_KEY", "SECRET-abc123")
    monkeypatch.setattr(mi, "meshy_balance", lambda: 5000)
    assert "SECRET" not in json.dumps(meshy_mcp.balance())
