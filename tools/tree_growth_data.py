#!/usr/bin/env python3
"""tree_growth_data -- phase 0 of docs/TreeSystemPlan.md (§5): grounded growth data for the flora generator.

Input : tools/tree_growth_sources.json  (every number with its source id and quote; research records in
        docs/evidence/flora/research/)
        resources/templates_g8/nature    (the forge look, measured by tools/flora_g8_measure.py)
Output: resources/tree_growth.json       (deterministic; tools/test_tree_growth_data.py pins it)

Every number in the output is an object {"value", "flag", "sources"?, "note"?} with flag
  GROUNDED       -- read on a cited source, or fitted only to cited points (a fit records method, n and rmse);
  UNGROUNDED     -- no source found; a proposed value is given for the owner to accept or reject (§5: "every value
                    still UNGROUNDED is dropped or explicitly accepted by the owner");
  ART-DIRECTION  -- a look choice (trunk stylization s, lifespan jitter, kill fraction, glow, the forge proportions).

Height and DBH curves: Chapman-Richards  y(t) = A (1 - exp(-k t))^p , least squares (scipy), fitted only where >= 2
cited points exist (with A fixed from a cited maximum when the points alone cannot fix it). The rmse is recomputed from
the ROUNDED parameters written to the file, so the file reproduces its own residuals.

Run: python tools/tree_growth_data.py [--out PATH]
"""

import argparse
import json
import math
import os
import sys

import numpy as np
from scipy.optimize import curve_fit

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
SRC = os.path.join(HERE, "tree_growth_sources.json")
OUT = os.path.join(REPO, "resources", "tree_growth.json")
sys.path.insert(0, HERE)
from flora_g8_measure import measure  # noqa: E402

VERSION = 1
MARGIN_CAP_M = 32.0       # §3.7 hard cap on a species' stem-to-crown-edge reach (the planning window)


def r6(x):
    return float(f"{x:.6g}")


def cr(t, a, k, p):
    return a * (1.0 - np.exp(-k * np.asarray(t, dtype=float))) ** p


def grounded(value, sources, note=None, quote=None):
    o = {"value": value, "flag": "GROUNDED", "sources": list(sources)}
    if note:
        o["note"] = note
    if quote:
        o["quote"] = quote
    return o


def ungrounded(value, note):
    return {"value": value, "flag": "UNGROUNDED", "note": note}


def art(value, note):
    return {"value": value, "flag": "ART-DIRECTION", "note": note}


def fact(s, key):
    """A {value, sources, quote, note} fact from the sources file -> a flagged value (None if absent)."""
    f = s.get(key)
    if not f:
        return None
    if f.get("value") is None and "proposal" in f:
        return ungrounded(f["proposal"], f.get("note", "not found"))
    if f.get("value") is None or not f.get("sources"):
        return None
    return grounded(f["value"], f["sources"], f.get("note"), f.get("quote"))


def fit_curve(points, a_fixed=None, a_floor=None):
    """Chapman-Richards fit. Returns dict(hmax, k, p, rmse) with rounded params, or None."""
    t = np.array([p[0] for p in points], float)
    y = np.array([p[1] for p in points], float)
    if a_fixed is not None:
        f = lambda tt, k, p: cr(tt, a_fixed, k, p)  # noqa: E731
        popt, _ = curve_fit(f, t, y, p0=[0.02, 1.5], bounds=([1e-5, 0.2], [3.0, 12.0]), maxfev=200000)
        a, k, p = a_fixed, popt[0], popt[1]
    else:
        lo = max(y.max(), a_floor or 0.0) * 1.0001
        popt, _ = curve_fit(cr, t, y, p0=[max(lo * 1.3, lo + 1e-3), 0.02, 1.5],
                            bounds=([lo, 1e-5, 0.2], [max(lo * 6, lo + 1.0), 3.0, 12.0]), maxfev=200000)
        a, k, p = popt
    a, k, p = r6(a), r6(k), r6(p)
    rmse = math.sqrt(float(np.mean((cr(t, a, k, p) - y) ** 2)))
    return {"hmax": a, "k": k, "p": p, "rmse": r6(rmse)}


def curve_obj(spec, key, max_fact, unit):
    hp = spec.get(key)
    if not hp or len(hp.get("points", [])) < 2:
        return None
    pts = hp["points"]
    if hp.get("model") == "piecewise_linear":
        return {"model": "piecewise_linear", "unit": unit, "n": len(pts), "points": [list(p) for p in pts],
                "flag": "GROUNDED", "sources": sorted({p[2] for p in pts}), "note": hp.get("note", ""),
                "method": "linear interpolation between the cited points; extrapolated past the last point at the "
                          "last segment's slope, clamped to max_height_m"}
    a_fixed = hp.get("hmax_fixed")
    fit = fit_curve(pts, a_fixed=a_fixed)
    srcs = sorted({p[2] for p in pts} | set(hp.get("hmax_sources", [])))
    note = hp.get("note", "")
    if a_fixed is not None:
        note += f" A fixed at {a_fixed} {unit} from a cited maximum."
    if len(pts) <= (2 if a_fixed is not None else 3):
        note += " As many points as free parameters: an exact fit, the residual is not evidence of fit quality."
    o = {"model": "chapman_richards", "unit": unit, **fit, "n": len(pts), "points": [list(p) for p in pts],
         "flag": "GROUNDED", "sources": srcs, "note": note.strip(),
         "method": "least squares on the cited points (scipy.optimize.curve_fit); rmse from the rounded parameters"}
    return o


def h_at(curve, t, hmax=None):
    if curve["model"] == "piecewise_linear":
        pts = [(0.0, 0.0)] + [(p[0], p[1]) for p in curve["points"]]
        if t >= pts[-1][0]:
            (a0, h0), (a1, h1) = pts[-2], pts[-1]
            h = h1 + (t - a1) * (h1 - h0) / (a1 - a0)
            return min(h, hmax) if hmax else h
        return float(np.interp(t, [p[0] for p in pts], [p[1] for p in pts]))
    return float(cr(t, curve["hmax"], curve["k"], curve["p"]))


def look_of(spec):
    """Forge proportions measured on the g8 templates (ART-DIRECTION: the look to keep)."""
    ts = spec.get("look_templates") or []
    if not ts:
        return None
    ms = [measure(t) for t in ts]
    reach = sum(m["reach"] / m["H"] for m in ms) / len(ms)
    bases = [m["leaf_base"] / m["H"] for m in ms if m["leaf_base"] is not None]
    lib = {e["name"]: e for e in json.load(open(os.path.join(HERE, "forge_library.json"), encoding="utf-8"))}
    ratio = sum(m["H"] / lib[t]["height"] for t, m in zip(ts, ms)) / len(ms)
    return {
        "forge_height_over_param": art(r6(ratio), "measured template height / the forge's height parameter "
                                       "(tools/forge_library.json): maps a true height H(t) to the forge parameter h(t)"),
        "forge_height_params": art(sorted(lib[t]["height"] for t in ts),
                                   "the forge library height parameters of the look templates"),
        "templates": ts,
        "reach_over_height": art(r6(reach), "mean crown reach / height over the forge g8 templates "
                                 "(tools/flora_g8_measure.py); the generator keeps these proportions"),
        "crown_base_over_height_mature": art(r6(sum(bases) / len(bases)) if bases else 0.0,
                                             "mean lowest-leaf height / height over the same templates (§2.1: the "
                                             "mature crown base is matched to the forge)"),
        "measured": {t: m for t, m in zip(ts, ms)},
    }


# Look reach for forms without a forge template: half the grounded width where one exists, else ART-DIRECTION.
def small_form_reach(sid, s):
    for key, half in (("width_m", 0.5), ("spread_m", 0.5), ("crown_spread_m", 0.5), ("diameter_m", 0.5),
                      ("pad_diameter_m", 0.5)):
        f = s.get(key)
        if f and f.get("value"):
            return grounded(r6(f["value"] * half), f["sources"], f"half of {key}")
    defaults = {
        "bracken": (0.75, "half the mature frond height: arching fronds"),
        "male_fern": (0.6, "half the frond length plus the crown"),
        "fly_agaric": (0.1, "cap radius plus the cluster"),
        "common_reed": (0.5, "one clump; the bed is many plants"),
        "cattail": (0.5, "one clump"),
        "pondweed": (0.5, "upright submerged fronds"),
        "giant_kelp": (1.5, "upright submerged fronds; real fronds float out along the surface for tens of metres"),
        "saguaro": (1.6, "arm offset ~1 m + the stem radius"),
        "prickly_pear": (1.5, "a pad chain spreads about as wide as half its height"),
    }
    v, why = defaults.get(sid, (1.0, "small form"))
    return art(v, why)


def build():
    with open(SRC, encoding="utf-8") as f:
        src = json.load(f)
    sources = src["sources"]
    sp_in = src["species"]
    out_species = {}

    for sid in sorted(sp_in):
        s = sp_in[sid]
        base = sp_in[s["growth_from"]] if s.get("growth_from") else s
        o = {"form": s["form"], "botanical": s["botanical"], "forge_preset": s.get("forge_preset")}
        if s.get("subform"):
            o["subform"] = s["subform"]
        if s.get("growth_from"):
            o["growth_from"] = art(s["growth_from"], s.get("art_note", "fantasy/ancient variant of a grounded species"))
        elif s.get("art_note"):
            o["look_note"] = art(s.get("forge_preset"), s["art_note"])

        # ---- height
        hc = curve_obj(base, "height_points", None, "m")
        maxh = fact(base, "max_height_m") or fact(base, "mature_height_m")
        if not maxh and s["form"] in ("fungus", "aquatic", "herb"):
            # the size that plays the role of height: a mushroom's stem, a kelp frond, a pondweed stem, a lily pad
            for key in ("stem_height_m", "max_frond_length_m", "stem_length_m", "pad_diameter_m"):
                maxh = fact(base, key)
                if maxh:
                    maxh = dict(maxh, note=(maxh.get("note", "") + f" (mature size = {key})").strip())
                    break
        bw = base.get("height_points", {}).get("borrow")
        if hc:
            o["height"] = hc
        elif bw:
            donor = curve_obj(sp_in[bw["from"]], "height_points", None, "m")
            o["height"] = {"model": "chapman_richards_borrowed", "unit": "m", "hmax": r6(bw["A"]), "k": donor["k"],
                           "p": donor["p"], "from": bw["from"], "flag": "UNGROUNDED",
                           "points": [list(p) for p in base["height_points"].get("points", [])],
                           "note": f"no height-at-age curve found; the {bw['from']} curve shape (k, p) with A = "
                                   f"{bw['A']} m. Proposal ACCEPTED by the owner 2026-11-30."}
        elif s["form"] in ("tree", "palm", "shrub", "succulent"):
            pts = base.get("height_points", {}).get("points", [])
            o["height"] = {"model": "none", "flag": "UNGROUNDED", "unit": "m",
                           "points": [list(p) for p in pts],
                           "note": (base.get("height_points", {}).get("note", "") + ". PROPOSAL for the owner: "
                                    "Chapman-Richards with A = the grounded maximum height and the k, p of the "
                                    "nearest grounded species of the same habit (fast riparian -> alder; slow "
                                    "dryland -> saguaro shape; otherwise oak).").strip()}
        else:
            o["height"] = {"model": "mature_size", "unit": "m",
                           "mature": maxh or ungrounded(None, "no mature size found"),
                           "flag": maxh["flag"] if maxh else "UNGROUNDED",
                           "note": "herb/fungus/aquatic: reaches its mature size at mature_age and holds it"}
            if not maxh:
                o["height"]["note"] += "; mature size not found"
            if maxh and maxh.get("sources"):
                o["height"]["sources"] = maxh["sources"]
        if maxh:
            o["max_height_m"] = maxh

        # ---- trunk diameter
        dc = curve_obj(base, "dbh_points", None, "cm")
        if dc:
            o["dbh"] = dc
        else:
            da = base.get("dbh_anchor")
            if da:
                o["dbh_anchor_cm"] = grounded(da["value_cm"], da["sources"],
                                              (f"at age {da['age']} yr; " if da.get("age") else "") + da.get("note", ""),
                                              da.get("quote"))
            for key in ("trunk_diameter_m", "stem_diameter_m", "diameter_m"):
                v = fact(base, key)
                if v:
                    o[key] = v
            if s["form"] == "tree" and not da:
                o["dbh"] = {"model": "none", "flag": "UNGROUNDED", "unit": "cm",
                            "note": "no DBH data; PROPOSAL: R(a) from H(a) through the height-DBH ratio of the "
                                    "nearest grounded species"}

        # ---- crown
        cdv = base.get("crown_diam_vs_dbh")
        if cdv:
            xs = np.array([p[0] for p in cdv["points"]], float)
            ys = np.array([p[1] for p in cdv["points"]], float)
            slope, icpt = np.polyfit(xs, ys, 1)
            o["crown_diameter_vs_dbh"] = {"model": "linear", "slope_m_per_cm": r6(slope), "intercept_m": r6(icpt),
                                          "n": len(xs), "flag": "GROUNDED", "sources": cdv["sources"],
                                          "note": cdv.get("note", "") + "; open-grown, reference for the look"}
        if base.get("crown_diam_sample"):
            c = base["crown_diam_sample"]
            o["crown_diameter_sample_m"] = grounded({"min": c["min"], "mean": c["mean"], "max": c["max"], "n": c["n"]},
                                                    c["sources"], c.get("note"))
        for key in ("crown_diam_m", "crown_spread_m", "crown_spread_record_m", "frond_length_m", "frond_count",
                    "arm_onset_height_m", "arm_below_apex_m", "arm_count_adult", "pad_length_m", "pad_width_m",
                    "width_m", "rosette_leaf_m", "cap_diameter_m", "stem_height_m", "pad_diameter_m", "spread_m",
                    "stem_length_m", "max_frond_length_m", "growth_m_per_day", "frond_lifespan_yr"):
            v = fact(base, key)
            if v:
                o[key] = v
        if base.get("stems"):
            st = base["stems"]
            o["stems"] = grounded({"mean": st["mean"], "min": st["min"], "max": st["max"]}, st["sources"],
                                  quote=st.get("quote"))
        if s.get("crown_base_old_fraction") or base.get("crown_base_old_fraction"):
            o["crown_base_old_fraction"] = fact(base, "crown_base_old_fraction")

        look = look_of(s)
        if look:
            o["look"] = look
            o["crown_base"] = {
                "young": art(0.0, "a sapling carries limbs to the ground (§2.1); no young crown ratio was found "
                                  "for any species (research records)"),
                "mature": look["crown_base_over_height_mature"],
                "mature_at_fraction_of_hmax": art(0.6, "the crown base reaches its mature fraction when the tree "
                                                       "reaches 60% of its maximum height; no source found"),
                "about": "B(t) rises from young to mature; the mature value is the forge's"}
            if o.get("crown_base_old_fraction"):
                o["crown_base"]["conflict"] = (
                    f"the grounded old-tree crown base ({o['crown_base_old_fraction']['value']} of height) differs "
                    f"from the forge look ({look['crown_base_over_height_mature']['value']}): owner decides")

        # ---- life
        ml = fact(base, "max_lifespan_yr")
        if ml and ml["value"] is not None:
            o["max_lifespan_yr"] = ml
        else:
            prop = (base.get("max_lifespan_yr") or {}).get("proposal") or {
                "kapok": 200, "prickly_pear": 50, "male_fern": 30, "fly_agaric": 0.03, "water_lily": 50,
                "pondweed": 5}.get(sid, 50)
            o["max_lifespan_yr"] = ungrounded(prop, (base.get("max_lifespan_yr") or {}).get("note", "not found") +
                                              ("" if "PROPOSAL" in (base.get("max_lifespan_yr") or {}).get("note", "")
                                               else f"; PROPOSAL {prop} yr"))
        for key in ("senescence_onset_yr", "fruiting_age_yr", "mature_age_yr"):
            v = fact(base, key)
            if v:
                o[key] = v
            elif (base.get(key) or {}).get("note"):
                o[key] = ungrounded(None, base[key]["note"])
        o["lifespan_jitter"] = art([0.6, 1.0], "individual lifespan = maxLifespan x a hashed factor in this range "
                                              "(§2.5); not grounded")
        if base.get("resprouts"):
            o["resprouts"] = grounded(True, ["jrc_salix"] if sid == "willow" else ["harmer2004"],
                                      "coppice / pollard regrowth from the stump")

        # ---- water and placement
        for key in ("depth_min_m", "depth_max_m"):
            v = fact(base, key)
            if v:
                o[key] = v
            elif base.get(key):
                o[key] = ungrounded(None, base[key].get("note", "not found"))
        if base.get("flow"):
            if base.get("flow_sources"):
                o["flow"] = grounded(base["flow"], base["flow_sources"], quote=base.get("flow_quote"))
            elif base["flow"] == "any":
                o["flow"] = art("any", "no flow preference found; placed in still or flowing water")
        if base.get("water"):
            w = base["water"]
            o["water_relation"] = grounded(w["relation"], w["sources"], quote=w.get("quote"))
            o["max_distance_to_water_m"] = ungrounded(8.0, w.get("distance_note", "") +
                                                      "; PROPOSAL 8 m from the planned water's edge")

        # ---- the stylization and other look values
        if s["form"] in ("tree", "palm", "shrub"):
            o["trunk_stylization_s"] = art(None, "R(a) = s x R_grounded(a) (§2.2); set at the phase-1b owner stop by "
                                                 "matching today's forge trunks")
        if s["form"] in ("tree", "shrub", "palm", "succulent"):
            o["notch_kill_fraction"] = art(0.5, "a notch deeper than this fraction of the cross-section kills (§3.2); "
                                                "a full ring (girdling) always kills")
        if s.get("glow"):
            g = s["glow"]
            o["glow"] = {k: art(v, "glow is ART-DIRECTION (§3.12)") for k, v in g.items()}

        # ---- decay
        fam = src["snag_families"].get(s.get("snag_family", ""), {})
        if fam.get("half_fall_large_yr"):
            o["snag_half_fall_yr"] = grounded({"large": fam["half_fall_large_yr"], "medium": fam["half_fall_medium_yr"]},
                                              fam["sources"], f"family {s['snag_family']}; {fam.get('note', '')}",
                                              fam.get("quote"))
        elif fam.get("max_fallen_large_yr"):
            o["snag_max_fallen_yr"] = grounded({"large": fam["max_fallen_large_yr"],
                                                "medium": fam["max_fallen_medium_yr"]}, fam["sources"],
                                               f"family {s['snag_family']}; {fam.get('note', '')}",
                                               fam.get("quote"))
        elif s["form"] in ("tree", "palm", "succulent", "shrub"):
            o["snag_half_fall_yr"] = ungrounded({"large": 30, "medium": 15},
                                                f"family {s.get('snag_family')}: {fam.get('note', 'not found')}; "
                                                "PROPOSAL 30 / 15 yr")
        o["decay_stage_split"] = art(
            [0.02, 0.05, 0.15, 0.3, 0.5, 0.7, 1.0],
            "cumulative fraction of the snag's standing time at which stages 1->2 ... 7->gone begin; the order follows "
            "the USFS 5-class sequence (harmon2011), the split is not grounded")

        # ---- the margin input: stem-to-crown-edge reach at maxLifespan (§3.7)
        life = o["max_lifespan_yr"]["value"] or 0
        if look and o["height"].get("model") in ("chapman_richards", "chapman_richards_borrowed", "piecewise_linear"):
            hm = h_at(o["height"], life, maxh["value"] if maxh else None)
            reach = hm * look["reach_over_height"]["value"]
            o["crown_reach_at_max_m"] = art(r6(reach), f"H(maxLifespan) = {hm:.2f} m (fit) x forge reach/height "
                                                        f"{look['reach_over_height']['value']}")
        elif look and maxh:
            reach = maxh["value"] * look["reach_over_height"]["value"]
            o["crown_reach_at_max_m"] = art(r6(reach), f"grounded max height {maxh['value']} m x forge reach/height")
        else:
            o["crown_reach_at_max_m"] = small_form_reach(sid, base)
        if o["crown_reach_at_max_m"]["value"] > MARGIN_CAP_M:
            o["refused_over_margin_cap"] = True
        out_species[sid] = o

    margin = max(v["crown_reach_at_max_m"]["value"] for v in out_species.values()
                 if not v.get("refused_over_margin_cap"))
    used = sorted({sid for v in out_species.values() for _, x in _walk(v) for sid in x.get("sources", [])} |
                  {p[2] for v in out_species.values() for c in ("height", "dbh") if v.get(c, {}).get("points")
                   for p in v[c]["points"] if len(p) == 3})
    data = {
        "version": VERSION,
        "generated_by": "tools/tree_growth_data.py from tools/tree_growth_sources.json",
        "flags": {"GROUNDED": "read on a cited source, or fitted only to cited points",
                  "UNGROUNDED": "no source found: a proposal for the owner to accept or reject",
                  "ART-DIRECTION": "a look choice, owner-approved"},
        "margin_m": art(r6(min(MARGIN_CAP_M, math.ceil(margin))),
                        f"max crown_reach_at_max_m over the species = {margin:.2f} m, rounded up; hard cap "
                        f"{MARGIN_CAP_M} m (§3.7)"),
        "owner_review": src.get("owner_review"),
        "species": out_species,
        "decay_classes": src["decay_classes"],
        "stump_decay": src["stump_decay"],
        "girdling": src["girdling"],
        "sources": {k: sources[k] for k in sorted(sources) if k in used or k in ("harmon2011", "janisch2005",
                                                                                  "fajstavr2017")},
    }
    return data


def _walk(node):
    if isinstance(node, dict):
        if "flag" in node:
            yield None, node
        for v in node.values():
            yield from _walk(v)
    elif isinstance(node, list):
        for v in node:
            yield from _walk(v)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--out", default=OUT)
    a = ap.parse_args(argv)
    data = build()
    txt = json.dumps(data, indent=1, sort_keys=True, ensure_ascii=False) + "\n"
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        f.write(txt)
    n = {"GROUNDED": 0, "UNGROUNDED": 0, "ART-DIRECTION": 0}
    for _, v in _walk(data["species"]):
        n[v["flag"]] += 1
    print(f"wrote {a.out}: {len(data['species'])} species, flags {n}, margin {data['margin_m']['value']} m")
    return 0


if __name__ == "__main__":
    sys.exit(main())
