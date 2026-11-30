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
x=-1530 if side=='west' else -870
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
PX=$([ "$SIDE" = "west" ] && echo -1530 || echo -870); STEP=$([ "$SIDE" = "west" ] && echo 30 || echo -30)
echo "WALK from x=$PX toward the site at x=$SX in steps of $STEP u every 4 s (the streaming focus moved a step at a time - no jump onto the site)"
X=$PX
while :; do
  X=$(( X + STEP )); if [ "$SIDE" = "west" ]; then [ "$X" -gt "$SX" ] && X=$SX; else [ "$X" -lt "$SX" ] && X=$SX; fi
  F=$(curl -s -m 30 -X POST "$API/api/worldforge/focus" -H 'Content-Type: application/json' -d "{\"x\":$X,\"z\":$SZ}" | head -c 120)
  L=$(lazy '{}' | head -c 160)
  echo "  step x=$X ($(( X > SX ? X - SX : SX - X )) u from the centre): focus $(echo "$F" | grep -o '"focused":[a-z]*') lazy $(echo "$L" | grep -o '"started":\[[^]]*\]') memory $(mem)"
  [ "$X" = "$SX" ] && break
  sleep 4
done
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
sed 's/\x1b\[[0-9;]*m//g' "$LOG" | grep -aE "lazy:|walkability gate|residents|REFUSED|BUILT|terrac|site map:|generator has no map|stored|\[ERROR\]" | grep -v "ScriptingSystem" | tail -30 | cut -c1-260 > "$EV/lazylab_${TAG}_log.txt"; cat "$EV/lazylab_${TAG}_log.txt"
curl -s -m 30 "$API/api/placed_objects" > "$EV/lazylab_${TAG}_objects.json" 2>/dev/null
echo "objects: $(cat "$EV/lazylab_${TAG}_objects.json" | python -I -c "import json,sys
try:
    d=json.load(sys.stdin); o=d.get('objects', d if isinstance(d,list) else []); print(len(o), 'registered; uuids distinct', len(set(x.get('uuid','') for x in o)))
except Exception as e: print('unreadable', e)" | tr -d '\r')"
curl -s -m 10 -X POST "$API/api/camera" -H 'Content-Type: application/json' -d "{\"mode\":\"free\",\"position\":{\"x\":$SX,\"y\":$(( SY + 45 )),\"z\":$(( SZ + 34 ))},\"yaw\":-90,\"pitch\":-50}" >/dev/null
sleep 8
P=$(curl -s -m 30 "$API/api/screenshot" | python -I -c "import json,sys;print(json.load(sys.stdin).get('path',''))" | tr -d '')
[ -n "$P" ] && cp "$ROOT/$P" "$EV/lazylab_${TAG}_hamlet_down.png" && echo "shot: pose ($SX,$(( SY + 45 )),$(( SZ + 34 ))) yaw -90 pitch -50 -> lazylab_${TAG}_hamlet_down.png"
sleep 10
echo "VOXEL SUM over the hold box: $(curl -s -m 90 -X POST "$API/api/worldforge/voxel_sum" -H 'Content-Type: application/json' -d '{"min":[-1244,11,-1080],"max":[-1156,101,-1000]}' | head -c 300)"
echo "VOXEL SUM over the four houses' block only (-1222,36,-1062 .. -1180,52,-1018): $(curl -s -m 90 -X POST "$API/api/worldforge/voxel_sum" -H 'Content-Type: application/json' -d '{"min":[-1222,36,-1062],"max":[-1180,52,-1018]}' | head -c 300)"
curl -s -m 30 "$API/api/lights" > "$EV/lazylab_${TAG}_lights.json"; echo "LIGHTS: $(head -c 300 "$EV/lazylab_${TAG}_lights.json")"
curl -s -m 30 "$API/api/jobs" > "$EV/lazylab_${TAG}_jobs.json"; echo "JOBS bytes: $(wc -c < "$EV/lazylab_${TAG}_jobs.json")"
pq() { curl -s -m 30 "$API/api/navgraph/path?x1=$1&y1=$2&z1=$3&x2=$4&y2=$5&z2=$6" | python -I -c "import json,sys
try:
    d=json.load(sys.stdin); print('found', d.get('found'), '| waypoints', len(d.get('waypoints', d.get('path', [])) or []), '|', str({k:v for k,v in d.items() if k not in ('waypoints','path','nodes')})[:160])
except Exception as e: print('unreadable', e)" | tr -d ''; }
echo "ROUTE longhouse -> croft 1: $(pq -1210.5 38.2 -1044.5 -1202.5 35.9 -1038.5)"
echo "ROUTE croft 1 -> longhouse: $(pq -1202.5 35.9 -1038.5 -1210.5 38.2 -1044.5)"
echo "ROUTE longhouse -> croft 2: $(pq -1210.5 38.2 -1044.5 -1190.5 38.2 -1038.5)"
echo "ROUTE croft 2 -> longhouse: $(pq -1190.5 38.2 -1038.5 -1210.5 38.2 -1044.5)"
echo "ROUTE longhouse -> croft 3: $(pq -1210.5 38.2 -1044.5 -1188.5 38.2 -1047.5)"
echo "ROUTE croft 3 -> longhouse: $(pq -1188.5 38.2 -1047.5 -1210.5 38.2 -1044.5)"
echo "CONTROL longhouse -> mid-air (-1200, 80, -1040): $(pq -1210.5 38.2 -1044.5 -1200.5 80.0 -1040.5)"
curl -s -m 10 -X POST "$API/api/camera" -H 'Content-Type: application/json' -d '{"mode":"free","position":{"x":-1206,"y":52,"z":-1030},"yaw":-90,"pitch":-55}' >/dev/null; sleep 10
P=$(curl -s -m 30 "$API/api/screenshot" | python -I -c "import json,sys;print(json.load(sys.stdin).get('path',''))" | tr -d ''); [ -n "$P" ] && cp "$ROOT/$P" "$EV/lazylab_${TAG}_ford.png" && echo "shot ford"
echo "--- stopping the engine; memory at the end $(mem)"; stop_engine
echo "END $(date '+%F %T')"
