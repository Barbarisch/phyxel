#!/usr/bin/env bash
# L4 run 45 (pm_chain785.txt): the STANDALONE game realizes the hamlet lazily; compared with the editor's run 20.
set -u
PORT=8713; API="http://localhost:$PORT"; ROOT="C:/Users/bpete/Documents/GitHub/phyxel"
GAME="C:/Users/bpete/AppData/Local/Temp/claude/74b20db4d358e746/f3c1eb44-5225-42be-9ba1-295ea5d465cb/scratchpad/LazyLabGame_dist"
EV="$ROOT/docs/evidence/worldforge_v2/citylab_l4"; LOG="$TEMP/lazylabgame_run62.log"
tasklist | grep -qiE "phyxel.exe|LazyLabGame.exe" && { echo "an engine or the game is already running"; exit 1; }
stop_game() { powershell.exe -NoProfile -Command "Get-Process LazyLabGame -ErrorAction SilentlyContinue | Stop-Process -Force" >/dev/null 2>&1; }
lazy() { curl -s -m 10 -X POST "$API/api/worldforge/lazy" -H 'Content-Type: application/json' -d "$1" 2>/dev/null; }
mem() { tasklist //FI "IMAGENAME eq LazyLabGame.exe" | grep LazyLabGame | awk '{print $5" K"}' | head -1; }
cd "$GAME" || exit 1
ls worlds 2>/dev/null | tr '\n' ' '; rm -f worlds/default.db worlds/default.db-wal worlds/default.db-shm 2>/dev/null; echo "(database removed)"
echo "START $(date '+%F %T') exe $(ls -l --time-style=+%F_%T LazyLabGame.exe | awk '{print $6}') commit $(git -C "$ROOT" log -1 --format=%h)"
./LazyLabGame.exe --test $PORT > "$LOG" 2>&1 &
for i in $(seq 1 80); do curl -s -m 3 "$API/api/status" >/dev/null 2>&1 && break; sleep 3; done
sleep 40
curl -s -m 30 "$API/api/worldforge/status" > "$EV/lazylabgame_run62_status0.json"
python -I -c "
import json,sys
d=json.load(open(sys.argv[1])); print('plan_hash', d.get('plan_hash'), '| params', {k:v for k,v in d.get('params',{}).items() if 'site' in k.lower() and 'Gate' in k})
for s in d.get('site_list',[])[:1]: print('  site', s['id'], s.get('tier'), 'at', s['x'], s['z'])
" "$EV/lazylabgame_run62_status0.json" | tr -d '\r'
SX=-1200; SZ=-1040
echo "lazy ON: $(lazy '{"enabled":true}' | head -c 200)"
sleep 20; echo "CONTROL after 20 s at the spawn (330 u away): $(lazy '{}' | head -c 160)"
X=-1530
while :; do
  X=$(( X + 30 )); [ "$X" -gt "$SX" ] && X=$SX
  F=$(curl -s -m 30 -X POST "$API/api/worldforge/focus" -H 'Content-Type: application/json' -d "{\"x\":$X,\"z\":$SZ}" | head -c 120)
  L=$(lazy '{}' | head -c 200)
  echo "  step x=$X ($(( SX - X )) u from the centre): $(echo "$F" | grep -o '"focused":[a-z]*') lazy $(echo "$L" | grep -o '"started":\[[^]]*\]') memory $(mem)"
  [ "$X" = "$SX" ] && break
  sleep 4
done
for i in $(seq 1 90); do
  L=$(lazy '{}'); echo "$L" | grep -q '"outcomes":\[{' && break
  tasklist | grep -qi LazyLabGame.exe || { echo "THE GAME DIED"; break; }
  sleep 4
done
echo "lazy status: $(lazy '{}' | head -c 500)"
curl -s -m 30 "$API/api/worldforge/status" > "$EV/lazylabgame_run62_status.json"
curl -s -m 30 "$API/api/placed_objects" > "$EV/lazylabgame_run62_objects.json"
sed 's/\x1b\[[0-9;]*m//g' "$LOG" | grep -aE "lazy:|walkability gate: [0-9]|REFUSED|BUILT|terrace|channel cell|\[ERROR\]" | grep -v ScriptingSystem | tail -14 | cut -c1-230
sleep 10
echo "VOXEL SUM over the hold box: $(curl -s -m 90 -X POST "$API/api/worldforge/voxel_sum" -H 'Content-Type: application/json' -d '{"min":[-1244,11,-1080],"max":[-1156,101,-1000]}' | head -c 300)"
echo "VOXEL SUM over the four houses' block only (-1222,36,-1062 .. -1180,52,-1018): $(curl -s -m 90 -X POST "$API/api/worldforge/voxel_sum" -H 'Content-Type: application/json' -d '{"min":[-1222,36,-1062],"max":[-1180,52,-1018]}' | head -c 300)"
curl -s -m 30 "$API/api/lights" > "$EV/lazylabgame_run62_lights.json"; echo "LIGHTS: $(python -I -c "
import json,sys
try:
    d=json.load(open(sys.argv[1])); L=d.get('lights', d.get('point_lights', d)) if isinstance(d,dict) else d
    print('keys', list(d.keys())[:8] if isinstance(d,dict) else type(d).__name__, '| count', len(L) if hasattr(L,'__len__') else L)
except Exception as e: print('unreadable', e, open(sys.argv[1],errors='replace').read()[:160])
" "$EV/lazylabgame_run62_lights.json" | tr -d '')"
echo "screen before the click: $(curl -s -m 10 "$API/api/screen" | head -c 200)"
echo "click Continue: $(curl -s -m 10 -X POST "$API/api/ui/click" -H 'Content-Type: application/json' -d '{"x":640,"y":464}' | head -c 160)"
sleep 4
echo "screen after: $(curl -s -m 10 "$API/api/screen" | head -c 200)"
curl -s -m 10 -X POST "$API/api/camera" -H 'Content-Type: application/json' -d '{"mode":"free","position":{"x":-1200,"y":81,"z":-1006},"yaw":-90,"pitch":-50}' | head -c 100; echo
sleep 12
P=$(curl -s -m 30 "$API/api/screenshot" | python -I -c "import json,sys;print(json.load(sys.stdin).get('path',''))" 2>/dev/null | tr -d '\r'); echo "screenshot route: '${P}'"
[ -n "$P" ] && { cp "$GAME/$P" "$EV/lazylabgame_run62_game.png" 2>/dev/null || cp "$P" "$EV/lazylabgame_run62_game.png" 2>/dev/null; }
echo "memory at the end $(mem)"; stop_game; echo "END $(date '+%F %T')"
