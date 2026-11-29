#!/usr/bin/env bash
# L4 run 18 (pm_chain723.txt): an ARRIVAL on a gated world - one hamlet, lazy realization, no build command.
set -u
TAG=$1; SIDE=$2
PORT=8612; API="http://localhost:$PORT"
ROOT="C:/Users/bpete/Documents/GitHub/phyxel"
PROJ="C:/Users/bpete/AppData/Local/Temp/claude/74b20db4d358e746/f3c1eb44-5225-42be-9ba1-295ea5d465cb/scratchpad/LazyLab"
EV="$ROOT/docs/evidence/worldforge_v2/citylab_l4"; LOG="$TEMP/lazylab_${TAG}_engine.log"
EXE="$ROOT/build/editor/Release/phyxel.exe"
tasklist //FI "IMAGENAME eq phyxel.exe" | grep -q phyxel.exe && { echo "an engine is already running - not touching it"; exit 1; }
stop_engine() { powershell.exe -NoProfile -Command "Get-CimInstance Win32_Process -Filter \"Name='phyxel.exe'\" | Where-Object { \$_.CommandLine -match 'LazyLab' } | ForEach-Object { Stop-Process -Id \$_.ProcessId -Force }"; }
lazy() { curl -s -m 10 -X POST "$API/api/worldforge/lazy" -H 'Content-Type: application/json' -d "$1" 2>/dev/null; }
mem() { tasklist //FI "IMAGENAME eq phyxel.exe" | grep phyxel.exe | awk '{print $5" K"}' | head -1; }
: > "$LOG"
python -I -c "
import json,sys
p=sys.argv[1]; side=sys.argv[2]
g=json.load(open(p,encoding='utf-8'))
x=-1900 if side=='west' else -500
g['player']['position']={'x':x,'y':60,'z':-1040}; g['camera']['position']={'x':x,'y':110,'z':-1000}
json.dump(g,open(p,'w',encoding='utf-8'),indent=2); print('player spawned', side, 'at x', x)
" "$PROJ/game.json" "$SIDE" | tr -d ''
rm -f "$PROJ/worlds/default.db" "$PROJ/worlds/default.db-wal" "$PROJ/worlds/default.db-shm" 2>/dev/null
echo "START $(date '+%F %T') exe $(ls -l --time-style=+%F_%T "$EXE" | awk '{print $6}') commit $(git -C "$ROOT" log -1 --format=%h)"
"$EXE" --project "$PROJ" --port "$PORT" >> "$LOG" 2>&1 &
for i in $(seq 1 100); do curl -s -m 3 "$API/api/status" >/dev/null 2>&1 && break; sleep 3; done
sleep 30
for i in $(seq 1 30); do curl -s -m 10 "$API/api/worldforge/status" > "$EV/lazylab_${TAG}_status0.json" 2>/dev/null && grep -q '"site_list"' "$EV/lazylab_${TAG}_status0.json" && break; sleep 5; done
python -I -c "
import json,sys
d=json.load(open(sys.argv[1])); p=d.get('params',{})
print('params echo (BEFORE the build): siteFloraGate', p.get('siteFloraGate'), 'siteGroundGate', p.get('siteGroundGate'), '| planHash', d.get('planHash', d.get('plan_hash')))
for s in d.get('site_list',[]): print('  site', s['id'], s.get('tier'), 'at', s['x'], s['z'], s['width'], 'x', s['depth'], 'surfaceY', round(s.get('surfaceY',0),1))
" "$EV/lazylab_${TAG}_status0.json" | tr -d '\r'
read -r SID SX SZ SY <<< "$(python -I -c "
import json,sys
d=json.load(open(sys.argv[1])); c=d.get('site_list',[])
print(c[0]['id'], c[0]['x'], c[0]['z'], int(c[0]['surfaceY'])) if c else print(-1,0,0,0)
" "$EV/lazylab_${TAG}_status0.json" | tr -d '\r')"
[ "$SID" = "-1" ] && { echo "NO site in the plan - stopping"; stop_engine; exit 1; }
echo "--- site $SID at ($SX, $SZ); engine memory $(mem)"
echo "lazy ON: $(lazy '{"enabled":true}' | head -c 260)"
sleep 30
echo "CONTROL after 30 s with the focus at the player (700 u away): $(lazy '{}' | head -c 260)"
echo "focus on the site (streams ground toward it; not a build command): $(curl -s -m 30 -X POST "$API/api/worldforge/focus" -H 'Content-Type: application/json' -d "{\"x\":$SX,\"z\":$SZ}" | head -c 200)"
T0=$(date +%s); STARTED=""; MAXHOLD=0
for i in $(seq 1 120); do
  L=$(lazy '{}'); [ -n "$L" ] && echo "$L" > "$EV/lazylab_${TAG}_lazy.json"
  read -r ACT NST NOUT HOLD <<< "$(echo "$L" | python -I -c "import json,sys
try:
    d=json.load(sys.stdin)
    if 'started' not in d: raise ValueError
    print(d.get('active_site',-1), len(d.get('started',[])), len(d.get('outcomes',[])), d.get('holds',0))
except Exception: print(-9,-9,-9,-9)" | tr -d '\r')"
  if [ "$NST" != "-9" ]; then
    [ "$HOLD" -gt "$MAXHOLD" ] 2>/dev/null && MAXHOLD=$HOLD
    if [ -z "$STARTED" ] && [ "$NST" -ge 1 ] 2>/dev/null; then STARTED=$(( $(date +%s) - T0 )); echo "  STARTED BY ITSELF after ${STARTED} s of the focus: $(echo "$L" | head -c 200)"; fi
    [ "$NOUT" -ge 1 ] 2>/dev/null && break
  fi
  [ $(( i % 6 )) -eq 0 ] && echo "  t+$(( $(date +%s) - T0 )) s: active $ACT started $NST outcomes $NOUT holds $HOLD (a -9 = the poll got no answer: the main thread was in a unit); memory $(mem)"
  tasklist //FI "IMAGENAME eq phyxel.exe" | grep -q phyxel.exe || { echo "THE ENGINE DIED"; break; }
  sleep 4
done
echo "--- after $(( $(date +%s) - T0 )) s: started after '${STARTED}' s; max holds seen $MAXHOLD; memory $(mem)"
echo "lazy status: $(cat "$EV/lazylab_${TAG}_lazy.json" 2>/dev/null | head -c 600)"
curl -s -m 30 "$API/api/worldforge/status" > "$EV/lazylab_${TAG}_status.json"
python -I -c "
import json,sys
d=json.load(open(sys.argv[1]))
for e in d.get('ledger',{}).get('sites',[]):
    lots=e.get('lots') or []
    print('LEDGER: site', e.get('id'), 'status', e.get('status'), 'buildings', e.get('buildings'), 'lot rows', len(lots), 'realized', sum(1 for r in lots if r.get('status')=='realized'), 'stages', e.get('stages'), 'error', (e.get('error') or '')[:120])
if not d.get('ledger',{}).get('sites'): print('LEDGER: no site entry')
" "$EV/lazylab_${TAG}_status.json" | tr -d '\r'
sed 's/\x1b\[[0-9;]*m//g' "$LOG" | grep -aE "lazy:|walkability gate: [0-9]|REFUSED|BUILT|terrac|site map:|generator has no map|stored|\[ERROR\]" | grep -v "ScriptingSystem" | tail -30 | cut -c1-260 > "$EV/lazylab_${TAG}_log.txt"; cat "$EV/lazylab_${TAG}_log.txt"
curl -s -m 30 "$API/api/placed_objects" > "$EV/lazylab_${TAG}_objects.json" 2>/dev/null
echo "objects: $(cat "$EV/lazylab_${TAG}_objects.json" | python -I -c "import json,sys
try:
    d=json.load(sys.stdin); o=d.get('objects', d if isinstance(d,list) else []); print(len(o), 'registered; uuids distinct', len(set(x.get('uuid','') for x in o)))
except Exception as e: print('unreadable', e)" | tr -d '\r')"
echo "--- PHASE A done: save the world, stop the engine"
curl -s -m 30 -X POST "$API/api/worldforge/focus" -H 'Content-Type: application/json' -d '{}' | head -c 120; echo
echo "save: $(curl -s -m 180 -X POST "$API/api/world/save" -H 'Content-Type: application/json' -d '{}' | head -c 300)"
sleep 5; stop_engine; sleep 8
tasklist //FI "IMAGENAME eq phyxel.exe" | grep -q phyxel.exe && { echo "the engine did not stop"; exit 1; }
echo "--- PHASE B: the engine again on the SAVED database (not deleted), the player 700 u from the site, nothing visits it"
LOG="$TEMP/lazylab_${TAG}_engine_b.log"; : > "$LOG"
"$EXE" --project "$PROJ" --port "$PORT" >> "$LOG" 2>&1 &
for i in $(seq 1 100); do curl -s -m 3 "$API/api/status" >/dev/null 2>&1 && break; sleep 3; done
sleep 40
echo "ledger after the restart: $(curl -s -m 30 "$API/api/worldforge/status" | python -I -c "import json,sys
try:
    d=json.load(sys.stdin); print([(e.get('id'),e.get('status'),len(e.get('lots') or [])) for e in d.get('ledger',{}).get('sites',[])])
except Exception as e: print('unreadable',e)" | tr -d '')"
echo "--- camera 1750 u west of the hamlet, 500 above its ground, looking east and down"
CX=$(( SX - 1750 )); CY=$(( SY + 500 ))
curl -s -m 10 -X POST "$API/api/camera" -H 'Content-Type: application/json' -d "{\"mode\":\"free\",\"position\":{\"x\":$CX,\"y\":$CY,\"z\":$SZ},\"yaw\":0,\"pitch\":-16}" >/dev/null
sleep 75
echo "camera: $(curl -s -m 10 "$API/api/camera" | head -c 260)"
tri() { curl -s -m 20 "$API/api/render/stats" | python -I -c "import json,sys
try: print(json.load(sys.stdin).get('far_triangles',-1))
except Exception: print(-1)" | tr -d ''; }
settle() { local a=-2 b=-3 n=0; while [ $n -lt 40 ]; do a=$(tri); sleep 6; b=$(tri); [ "$a" = "$b" ] && [ "$a" != "-1" ] && break; n=$((n+1)); done; echo "$b"; }
shot() { local P; P=$(curl -s -m 30 "$API/api/screenshot" | python -I -c "import json,sys;print(json.load(sys.stdin).get('path',''))" | tr -d ''); [ -n "$P" ] && cp "$ROOT/$P" "$EV/lazylab_${TAG}_$1.png" && echo "shot $1: pose ($CX,$CY,$SZ) yaw 0 pitch -16; far_triangles $2"; }
sed 's/\[[0-9;]*m//g' "$LOG" | grep -a "Massing boxes set" | cut -c1-120
echo "chunk at the site: $(curl -s -m 10 "$API/api/world/chunk_info?x=$SX&y=$SY&z=$SZ" | head -c 200)"
echo "debug route as shipped: $(curl -s -m 40 -X POST "$API/api/debug/far_terrain" -H 'Content-Type: application/json' -d '{}' | head -c 900)"
T=$(settle); shot 1_as_shipped "$T"
echo "structures off: $(curl -s -m 40 -X POST "$API/api/debug/far_terrain" -H 'Content-Type: application/json' -d '{"structures":false}' | head -c 120)"
sleep 6; T=$(settle); shot 2_proxies_off_boxes_on "$T"
echo "massing off: $(curl -s -m 40 -X POST "$API/api/debug/far_terrain" -H 'Content-Type: application/json' -d '{"massing":false}' | head -c 120)"
sleep 6; T=$(settle); shot 3_proxies_off_boxes_off "$T"
sleep 12; T=$(tri); shot 4_the_same_again "$T"
echo "--- stopping the engine; memory at the end $(mem)"; stop_engine
echo "END $(date '+%F %T')"
