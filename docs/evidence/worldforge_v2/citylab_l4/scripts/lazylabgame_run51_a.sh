#!/usr/bin/env bash
set -u
PORT=8713; API="http://localhost:$PORT"; ROOT="C:/Users/bpete/Documents/GitHub/phyxel"
GAME="C:/Users/bpete/AppData/Local/Temp/claude/74b20db4d358e746/f3c1eb44-5225-42be-9ba1-295ea5d465cb/scratchpad/LazyLabGame_dist"
EV="$ROOT/docs/evidence/worldforge_v2/citylab_l4"; LOG="$TEMP/lazylabgame_run51.log"
tasklist | grep -qiE "phyxel.exe|LazyLabGame.exe" && { echo "an engine or the game is already running"; exit 1; }
stop_game() { powershell.exe -NoProfile -Command "Get-Process LazyLabGame -ErrorAction SilentlyContinue | Stop-Process -Force" >/dev/null 2>&1; }
mem() { tasklist //FI "IMAGENAME eq LazyLabGame.exe" | grep LazyLabGame | awk '{print $5" K"}' | head -1; }
shot() { local P; P=$(curl -s -m 30 "$API/api/screenshot" | python -I -c "import json,sys;print(json.load(sys.stdin).get('path',''))" 2>/dev/null | tr -d '\r'); [ -n "$P" ] && { cp "$GAME/$P" "$EV/lazylabgame_run51_$1.png" 2>/dev/null || cp "$P" "$EV/lazylabgame_run51_$1.png" 2>/dev/null; } && echo "shot $1"; }
cd "$GAME" || exit 1
echo "START $(date '+%F %T') exe $(ls -l --time-style=+%F_%T LazyLabGame.exe | awk '{print $6}'); database kept: $(ls -l worlds/default.db | awk '{print $5}') bytes"
./LazyLabGame.exe --test $PORT > "$LOG" 2>&1 &
for i in $(seq 1 80); do curl -s -m 3 "$API/api/status" >/dev/null 2>&1 && break; sleep 3; done
sleep 30
echo "click Continue: $(curl -s -m 10 -X POST "$API/api/ui/click" -H 'Content-Type: application/json' -d '{"x":640,"y":464}' | head -c 100)"; sleep 5; echo "click New Game: $(curl -s -m 10 -X POST "$API/api/ui/click" -H 'Content-Type: application/json' -d '{"x":640,"y":354}' | head -c 100)"
sleep 6; shot after_new_game
echo "state: $(curl -s -m 10 "$API/api/state" | head -c 300)"
echo "lazy ON: $(curl -s -m 10 -X POST "$API/api/worldforge/lazy" -H 'Content-Type: application/json' -d '{"enabled":true}' | head -c 200)"
for X in -1500 -1440 -1380 -1320 -1260 -1200; do curl -s -m 30 -X POST "$API/api/worldforge/focus" -H 'Content-Type: application/json' -d "{\"x\":$X,\"z\":-1040}" | head -c 60; echo " focus x=$X memory $(mem)"; sleep 5; done
sleep 40
echo "lazy status: $(curl -s -m 10 -X POST "$API/api/worldforge/lazy" -H 'Content-Type: application/json' -d '{}' | head -c 300)"
echo "objects on return: $(curl -s -m 30 "$API/api/placed_objects" | python -I -c "import json,sys
d=json.load(sys.stdin); o=d.get('objects', d if isinstance(d,list) else []); print(len(o), 'registered; uuids distinct', len(set(x.get('uuid','') for x in o)))" | tr -d '\r')"
echo "camera: $(curl -s -m 10 -X POST "$API/api/camera" -H 'Content-Type: application/json' -d '{"x":-1200,"y":81,"z":-1006,"yaw":-90,"pitch":-50}' | head -c 120)"
sleep 20; shot hamlet_down_20s
echo "render stats: $(curl -s -m 10 "$API/api/render/stats" | head -c 400)"
echo "state: $(curl -s -m 10 "$API/api/state" | head -c 260)"
sleep 40; shot hamlet_down_60s
echo "camera level: $(curl -s -m 10 -X POST "$API/api/camera" -H 'Content-Type: application/json' -d '{"x":-1200,"y":60,"z":-990,"yaw":-90,"pitch":-15}' | head -c 80)"; sleep 15; shot hamlet_level
echo "camera GET: $(curl -s -m 10 "$API/api/camera" | head -c 300)"
sed 's/\x1b\[[0-9;]*m//g' "$LOG" | grep -aE "lazy:|BUILT|restore|Structure lights|\[ERROR\]" | grep -v ScriptingSystem | tail -8 | cut -c1-220
echo "memory at the end $(mem)"; stop_game; echo "END $(date '+%F %T')"
