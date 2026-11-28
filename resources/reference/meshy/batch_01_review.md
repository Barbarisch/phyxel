# Meshy reference models — review of what came back (2026-11-28)

Reviewed by eye from the tool's own preview silhouettes (front / side / top) of all 44 models: the 42 of batch 01 and
the two first tests. These are my readings of small previews, not measurements; the owner's eyes decide the look.
Nothing here has been spawned in the engine. Every model is a REFERENCE for the structure generator's rules, never a
placed building. Sizes are NOMINAL unless the provenance file says otherwise (5 of 42 are sourced), so the massing
numbers are proportions.

Spent: 1,320 credits for 44 generations (30 each). Balance 6,270 after the batch; the stop line is 591.

## Usable massing — the form reads as the building type (38)

| Era | Models |
|---|---|
| Medieval (14) | `barn_great_coxwell_a` (aisled barn with porches), `cottage_stang_end_a` (long low cruck cottage), `guildhall_lavenham_a` (jettied, gabled ranges), `hall_house_bayleaf_a` (Wealden: hipped roof, jettied ends, recessed hall), `inn_george_norton_st_philip_a` (three storeys, galleried front), `longhouse_cilewent_a`, `longhouse_hendre_r_ywydd_uchaf_a` (a bush beside it survived as a second piece), `manor_hall_stokesay_a` (hall range + tower), `market_cross_malmesbury_a` (octagonal, pinnacled), `market_hall_titchfield_a` (open ground storey), `peasant_house_cosmeston_a`, `rental_row_abbey_cottages_tewkesbury_a` (long jettied row), `smithy_llawr_y_glyn_a`, `well_head_winkhurst_a` |
| Roman (8) | `fort_gate_arbeia_a` (twin-towered gate), `horreum_saalburg_a`, `house_lucius_carnuntum_a` (two trees came with it), `town_house_oelhaendler_carnuntum_a` (portico front), `temple_tawern_a` (cella with ambulatory), `temple_vienne_a` (podium temple; subcube tier only), `craftsmen_houses_xanten_a` (a group, not one building), `street_fountain_pompeii_a` (too small to show detail at this tier) |
| Adobe (4) | `chapel_san_miguel_santa_fe_a`, `church_las_trampas_a` (twin belfries), `church_ranchos_de_taos_a` (buttressed apse), `pueblo_taos_north_house_a` (stepped room block) |
| Norse (6) | `farmhouse_ribe_a`, `hall_fyrkat_a` (bowed long walls, raking posts), `smithy_lofotr_a` (small and rough), `stave_church_borgund_a` (tiered roofs), `town_house_hedeby_a`, `turf_longhouse_stong_a` |
| Edo (6) | `gassho_emukai_house_a` (steep A-frame thatch), `minka_kitamura_house_a`, `minka_sakuda_house_a`, `nagayamon_kaibara_a` (gatehouse range), `torii_iki_shrine_a`, `waki_honjin_ota_a` |

## Facade only — a head-on photo gave an elevation with little depth (3)

- `gatehouse_micklegate_bar_york_a`: 8.1 m wide and 3.1 m deep. The arch, turrets and battlements read well; the depth is not real.
- `horreum_epagathiana_front_a`: the surviving street front of a ruin.
- `insula_ostia_a`: a ruin standing to the first floor. Useful as a plan and ground-storey reference only; it is NOT a model of a standing insula.

## Poor (3)

- `domus_model_besancon_a`: a photo of a museum model in its case came back as a solid 46 x 46 x 32 m block. Not usable.
- `tower_cow_tower_norwich_a`: the cylinder's proportions are right, but there is no detail.
- `roman_strip_building_a`: the text-only test. Meshy returned a two-storey half-timbered house, not a Roman strip building. Kept as the record of why text prompts are not used.
- `smithy_lofotr_a` is borderline (listed above as usable): small and blobby.

## What this taught

- One clear three-quarter photo of a single building is enough for believable massing. Head-on photos give elevations.
- People, vehicles and museum cases come through as geometry. The curation rule (no people, no clutter) matters more than image resolution.
- Photos of ruins give ruins. For the Roman insula there is still no reference of a standing building.
- The tool's storey guess is unreliable (the three-storey George Inn reads 2; several timber-framed fronts read 1 or 2).
- Materials are approximate: there is no plaster or limewash material in `materials.json`, so whitewashed walls map to stone.

## Gaps — no acceptable photo found

Medieval shop, bakery, galleried inn, town-wall stretch; Roman shop row (taberna), bath, mansio; adobe hacienda and
kiva; Norse boathouse and pit house; Edo town house (machiya), storehouse (kura), row house (nagaya).
