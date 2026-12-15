# Phase 0 research — conifers and redwood (2026-11-30)

Produced by a research subagent. Yield-table values were decoded directly from the ForestElementsR 3.0.0 CRAN tarball
(`data/*.rda`, Python `rdata`): Biber et al., ForestElementsR 3.0.0, https://cran.r-project.org/package=ForestElementsR ;
site-index definitions in its vignette https://cran.uni-muenster.de/web/packages/ForestElementsR/vignettes/yield_tables.html
(data from the Bavarian State Forest Administration "Hilfstafeln" + Schober 1975). Silvics read at
research.fs.usda.gov/silvics/... (srs.fs.usda.gov did not resolve).

Caveats: Wiedemann (pine) and Hausser (silver fir) give quadratic MEAN height h_q (roughly 2–3 m below dominant h100);
Assmann-Franz (spruce) gives dominant h100, base age 100. Tables start at age 20–30. DBH = stand quadratic mean,
managed thinned stands, not free-grown. No young-vs-mature crown ratio for any species; no redwood crown width.

## Scots pine — Wiedemann 1943 moderate thinning (`fe_ytable_pine_wiedemann_moderate_1943`)
- h_q site 1.0: [25,10.3],[30,12.2],[40,15.7],[50,18.9],[60,21.6],[80,25.4],[100,28.0],[120,30.0],[140,31.5]
  (row 100: "si_1 28.0 | si_2 24.1 | si_3 20.3 | si_4 16.3 | si_5 12.5 | si_6 8.3")
- h_q site 3.0: [25,6.5],[30,8.0],[40,10.7],[50,13.0],[60,15.0],[80,18.1],[100,20.3],[120,22.0],[140,23.1]
- d_q site 1.0 (cm): [25,9.3],[30,11.8],[40,16.0],[50,20.2],[60,23.8],[80,29.8],[100,35.3],[120,39.9],[140,43.0]
- d_q site 3.0: [25,6.5],[40,11.2],[60,16.7],[80,21.8],[100,26.5],[120,30.6],[140,34.4]
- JRC Atlas, Houston Durrant et al. 2016, https://forest.jrc.ec.europa.eu/media/atlas/Pinus_sylvestris.pdf : "It reaches
  23-27 m in height on average but can attain over 40 m and live for 400 years or more: one tree in Lapland is reported
  to be over 750 years old."
- Gymnosperm DB https://www.conifers.org/pi/Pinus_sylvestris.php : "The tallest specimens, up to 45–50 m high"; record
  "169 cm dbh, at Belladrum"; "764 years old when sampled in 2007"; crown "open ovoid-conic ... dense, broadly domed or
  even flat-topped".
- Buchacher & Ledermann 2020, Forests 11(1):114, https://doi.org/10.3390/f11010114 , Table 2: "Pinus sylvestris 612 |
  10.6/33.6/68.5 | 6.0/23.6/38.6 | 1.3/5.4/10.9" (n | DBH cm min/mean/max | H m | crown DIAMETER m).

## Norway spruce — Assmann-Franz 1963 mean yield level (dominant h100, base age 100)
- SI40: [20,9.6],[30,16.0],[40,21.6],[50,26.3],[60,30.3],[80,36.2],[100,40.0],[120,42.5]
- SI32: [20,6.5],[30,11.5],[40,16.1],[50,20.0],[60,23.4],[80,28.6],[100,32.0],[120,34.3]
- SI24: [20,3.9],[30,7.3],[40,10.7],[50,13.7],[60,16.5],[80,20.9],[100,24.0],[120,26.3]
- d_q (cm) SI40: [20,8.6],[30,13.4],[40,18.0],[50,22.5],[60,26.7],[80,34.9],[100,42.7],[120,50.3];
  SI32: [20,6.5],[30,10.2],[40,13.9],[50,17.5],[60,21.0],[80,27.8],[100,34.4],[120,40.9]
- JRC Atlas, Caudullo et al. 2016, https://forest.jrc.ec.europa.eu/media/atlas/Picea_abies.pdf : "can grow up to 50-60 m
  and with a trunk of up to 150 cm in diameter, normally reaching an age of 200-300 years"; "fast growing after 5-10 years"
- Gymnosperm DB https://www.conifers.org/pi/Picea_abies.php : "Trees to 40–50 m tall and 100–150 cm dbh; crown conic."
  oldest 534 yr (tree-ring); tallest 62.7 m.
- Buchacher & Ledermann 2020 Table 2: "Picea abies 5436 | 10.5/34.8/115.3 | 4.8/24.5/53.3 | 1.2/5.6/16.4"

## Silver fir — Hausser 1956 moderate thinning (h_q)
- site 1: [30,7.7],[40,11.7],[50,15.5],[60,19.0],[80,25.1],[100,29.9],[120,33.5],[150,37.2]
- site 3: [40,6.4],[50,9.3],[60,12.2],[80,17.4],[100,21.8],[120,25.2],[150,28.8]
- d_q site 1 (cm): [30,8.0],[40,12.1],[50,16.4],[60,20.8],[80,29.6],[100,38.4],[120,46.9],[150,58.5]
- JRC Atlas, Mauri et al. 2016, https://forest.jrc.ec.europa.eu/media/atlas/Abies_alba.pdf : "can live up to 500-600
  years and reach heights above 60 m"; flowers after 30–40 yr.
- Gymnosperm DB https://www.conifers.org/pi/Abies_alba.php : "a pyramidal crown that becomes flat-topped with age";
  crossdated 475 yr.
- Buchacher & Ledermann 2020 Table 2: "Abies alba 272 | 10.7/40.5/89.0 | 7.3/27.5/43.0 | 2.6/6.9/13.9"

## Balsam fir — Silvics (https://research.fs.usda.gov/silvics/balsam-fir)
- site index base age 50 at breast height ("total tree age is estimated to be 65 years at that time")
- "Vigorous trees with room to grow attain a d.b.h. of at least 25 cm (10 in) in about 50 years."
- "some trees can reach 27 m (90 ft) in height and 75 cm. (30 in) in d.b.h."; typical 12–18 m; max age ~200 yr;
  "Rot can begin in balsam fir as early as 40 years"
- Gymnosperm DB https://www.conifers.org/pi/Abies_balsamea.php : oldest 280 yr (crossdated, Quebec); "a spire-like crown"

## Coast redwood — Silvics (https://research.fs.usda.gov/silvics/redwood)
- "Dominant young-growth trees on good sites are 30.5 to 45.7 m (100 to 150 ft) tall at 50 years" and 50.3–67.1 m at 100
- "trees 4 to 10 years old sometimes grow 0.6 to 2.0 m (2 to 6.5 ft) in a year."; height growth fastest to ~35 yr
- "One redwood growing with little competition was 213 cm (84 in) in d.b.h. when 108 years old."
- "The tallest measured redwood was 112.1 m (367.8 ft) in 1964"; oldest ~2,200 yr
- "Although live crowns may be limited to the upper third of the trunk, dead limbs are persistent."
- Gymnosperm DB https://www.conifers.org/cu/Sequoia.php : "Tree to 60–100(–110) m tall and 300–460(–900) cm dbh.";
  "The oldest tree on record is about 2510 years (Sillett et al. 2015)."
