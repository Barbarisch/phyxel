#!/usr/bin/env python3
"""Tests for tools/tree_growth_data.py -> resources/tree_growth.json (docs/TreeSystemPlan.md §5, phase 0).

What "works" means for phase 0:
  1. every species the plan's §1.3 table names has an entry, with its growth form;
  2. every number carries a flag (GROUNDED / UNGROUNDED / ART-DIRECTION), and every GROUNDED number cites at
     least one source id that exists in the file's source list, with a quote;
  3. every fitted curve records its method, n and residuals, and reproduces its own input points within the
     recorded RMSE (a fit that cannot reproduce its points is not a fit);
  4. the output is deterministic: running the tool twice gives byte-identical JSON;
  5. the margin input (§3.7): max crown reach at maxLifespan is present per species, and no species exceeds the
     32 m cap without being flagged.

Run: python tools/test_tree_growth_data.py
"""

import json
import math
import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
OUT = os.path.join(REPO, "resources", "tree_growth.json")
TOOL = os.path.join(HERE, "tree_growth_data.py")

FLAGS = {"GROUNDED", "UNGROUNDED", "ART-DIRECTION"}
FORMS = {"tree", "palm", "shrub", "herb", "fungus", "succulent", "aquatic"}
# §1.3: the plants the system covers, by growth form (species ids chosen in phase 0, recorded in the plan).
REQUIRED = {
    "tree": {"oak", "maple", "birch", "kapok", "scots_pine", "spruce", "fir", "acacia", "willow", "alder",
             "redwood", "apple", "elder_oak", "enchanted_oak"},
    "palm": {"coconut_palm"},
    "shrub": {"hazel", "glow_bush"},
    "herb": {"bracken", "male_fern", "foxglove"},
    "fungus": {"fly_agaric"},
    "succulent": {"saguaro", "prickly_pear", "barrel_cactus"},
    "aquatic": {"common_reed", "cattail", "water_lily", "pondweed", "giant_kelp"},
}


def chapman_richards(t, hmax, k, p):
    return hmax * (1.0 - math.exp(-k * t)) ** p


def walk_values(node, path=""):
    """Yields (path, dict) for every flagged value object {"value"|..., "flag": ...}."""
    if isinstance(node, dict):
        if "flag" in node:
            yield path, node
        for k, v in node.items():
            yield from walk_values(v, f"{path}.{k}" if path else k)
    elif isinstance(node, list):
        for i, v in enumerate(node):
            yield from walk_values(v, f"{path}[{i}]")


class TreeGrowthData(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not os.path.exists(TOOL):
            raise unittest.SkipTest("tools/tree_growth_data.py does not exist")  # reported as a failure below
        with open(OUT, encoding="utf-8") as f:
            cls.data = json.load(f)

    def test_00_tool_exists(self):
        self.assertTrue(os.path.exists(TOOL), "tools/tree_growth_data.py missing")

    def test_species_cover_the_plan(self):
        sp = self.data["species"]
        for form, ids in REQUIRED.items():
            for i in ids:
                self.assertIn(i, sp, f"species {i} missing")
                self.assertEqual(sp[i]["form"], form, f"{i} form")
        for i, s in sp.items():
            self.assertIn(s["form"], FORMS, i)

    def test_every_value_flagged_and_grounded_values_sourced(self):
        sources = self.data["sources"]
        n = 0
        for path, v in walk_values(self.data["species"]):
            n += 1
            self.assertIn(v["flag"], FLAGS, path)
            if v["flag"] == "GROUNDED":
                self.assertTrue(v.get("sources"), f"{path}: GROUNDED without sources")
                for s in v["sources"]:
                    self.assertIn(s, sources, f"{path}: unknown source {s}")
            if v["flag"] in ("UNGROUNDED", "ART-DIRECTION"):
                self.assertTrue(v.get("note"), f"{path}: {v['flag']} without a note saying why")
        self.assertGreater(n, 50)
        for sid, s in sources.items():
            self.assertTrue(s.get("citation") and s.get("url"), sid)

    def test_points_are_quoted(self):
        for i, s in self.data["species"].items():
            for curve in ("height", "dbh"):
                c = s.get(curve)
                if not c or c.get("model") != "chapman_richards":
                    continue
                for pt in c["points"]:
                    self.assertEqual(len(pt), 3, f"{i}.{curve}: point must be [age, value, source]")
                    self.assertIn(pt[2], self.data["sources"], f"{i}.{curve}: point source {pt[2]}")

    def test_fits_reproduce_their_points(self):
        for i, s in self.data["species"].items():
            for curve in ("height", "dbh"):
                c = s.get(curve)
                if not c or c.get("model") != "chapman_richards":
                    continue
                self.assertEqual(c["n"], len(c["points"]), f"{i}.{curve}.n")
                sq = 0.0
                for a, v, _ in c["points"]:
                    sq += (chapman_richards(a, c["hmax"], c["k"], c["p"]) - v) ** 2
                rmse = math.sqrt(sq / len(c["points"]))
                self.assertAlmostEqual(rmse, c["rmse"], delta=1e-3 + 1e-3 * c["rmse"], msg=f"{i}.{curve}")
                # monotone, starts at 0
                self.assertEqual(chapman_richards(0.0, c["hmax"], c["k"], c["p"]), 0.0)
                self.assertGreater(c["k"], 0.0)
                self.assertGreater(c["p"], 0.0)

    def test_margin_inputs(self):
        for i, s in self.data["species"].items():
            m = s["crown_reach_at_max_m"]
            self.assertIn(m["flag"], FLAGS, i)
            self.assertGreater(m["value"], 0.0, i)
            if m["value"] > 32.0:
                self.assertTrue(s.get("refused_over_margin_cap"), f"{i}: over the 32 m cap and not refused")
        self.assertIn("margin_m", self.data)

    def test_deterministic(self):
        with tempfile.TemporaryDirectory() as d:
            a = os.path.join(d, "a.json")
            b = os.path.join(d, "b.json")
            subprocess.run([sys.executable, TOOL, "--out", a], check=True, capture_output=True)
            subprocess.run([sys.executable, TOOL, "--out", b], check=True, capture_output=True)
            with open(a, "rb") as fa, open(b, "rb") as fb, open(OUT, "rb") as fc:
                ba, bb, bc = fa.read(), fb.read(), fc.read()
            self.assertEqual(ba, bb)
            self.assertEqual(ba, bc, "resources/tree_growth.json is stale: re-run tools/tree_growth_data.py")


if __name__ == "__main__":
    if not os.path.exists(TOOL):
        print("FAIL: tools/tree_growth_data.py does not exist (red)")
        sys.exit(1)
    unittest.main()
