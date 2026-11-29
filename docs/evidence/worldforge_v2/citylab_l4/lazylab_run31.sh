#!/usr/bin/env bash
# L4 run 31 (pm_chain774.txt): the saved lab world after the boot-backlog fix.
set -u
PORT=8612; API="http://localhost:$PORT"; ROOT="C:/Users/bpete/Documents/GitHub/phyxel"
PROJ="C:/Users/bpete/AppData/Local/Temp/claude/74b20db4d358e746/f3c1eb44-5225-42be-9ba1-295ea5d465cb/scratchpad/LazyLab"
EV="$ROOT/docs/evidence/worldforge_v2/citylab_l4"; LOG="$TEMP/lazylab_run31_engine.log"; EXE="$ROOT/build/editor/Release/phyxel.exe"
tasklist //FI "IMAGENAME eq phyxel.exe" | grep -q phyxel.exe && { echo "an engine is already running"; exit 1; }
stop_engine() { powershell.exe -NoProfile -Command "Get-CimInstance Win32_Process -Filter \"Name='phyxel.exe'\" | Where-Object { \$_.CommandLine -match 'LazyLab' } | ForEach-Object { Stop-Process -Id \$_.ProcessId -Force }" >/dev/null 2>&1; }
dbg() { curl -s -m 40 -X POST "$API/api/debug/far_terrain" -H 'Content-Type: application/json' -d "$1" | head -c 50; echo; }
tri() { curl -s -m 20 "$API/api/render/stats" | python -I -c "import json,sys
try: print(json.load(sys.stdin).get('far_triangles',-1))
except Exception: print(-1)" | tr -d '\r'; }
settle() { local a=-2 b=-3 n=0; while [ $n -lt 30 ]; do a=$(tri); sleep 6; b=$(tri); [ "$a" = "$b" ] && [ "$a" != "-1" ] && break; n=$((n+1)); done; echo "$b"; }
shot() { local P; P=$(curl -s -m 30 "$API/api/screenshot" | python -I -c "import json,sys;print(json.load(sys.stdin).get('path',''))" | tr -d '\r'); [ -n "$P" ] && cp "$ROOT/$P" "$EV/lazylab_run31_$1.png" && echo "shot $1 (far_triangles $2)"; }
: > "$LOG"; echo "START $(date '+%F %T') exe $(ls -l --time-style=+%F_%T "$EXE" | awk '{print $6}')"
"$EXE" --project "$PROJ" --port "$PORT" >> "$LOG" 2>&1 &
for i in $(seq 1 100); do curl -s -m 3 "$API/api/status" >/dev/null 2>&1 && break; sleep 3; done
sleep 30
sed 's/\x1b\[[0-9;]*m//g' "$LOG" | grep -aE "Stream-in boot|boot backlog dropped|Massing boxes set" | cut -c1-200
curl -s -m 10 -X POST "$API/api/camera" -H 'Content-Type: application/json' -d '{"mode":"free","position":{"x":-1500,"y":186,"z":-1040},"yaw":0,"pitch":-26}' >/dev/null
sleep 45
T=$(settle); shot a_as_shipped "$T"
dbg '{"structures":false,"massing_from":0}'; sleep 8; T=$(settle); shot b_proxies_off_boxes_near "$T"
dbg '{"massing":false}'; sleep 8; T=$(settle); shot c_proxies_off_boxes_off "$T"
dbg '{"enabled":false}'; sleep 10; shot d_far_terrain_off "-"
dbg '{"enabled":true,"structures":true,"massing_from":1600}'
echo "--- the return visit: the focus on the hamlet"
curl -s -m 30 -X POST "$API/api/worldforge/focus" -H 'Content-Type: application/json' -d '{"x":-1200,"z":-1040}' | head -c 100; echo
sleep 60
curl -s -m 10 -X POST "$API/api/camera" -H 'Content-Type: application/json' -d '{"mode":"free","position":{"x":-1200,"y":81,"z":-1006},"yaw":-90,"pitch":-50}' >/dev/null
sleep 25; shot e_return_hamlet_down "-"
echo "objects: $(curl -s -m 30 "$API/api/placed_objects" | python -I -c "import json,sys
try:
    d=json.load(sys.stdin); o=d.get('objects', d if isinstance(d,list) else []); print(len(o))
except Exception: print('unreadable')" | tr -d '\r')"
echo "memory $(tasklist //FI "IMAGENAME eq phyxel.exe" | grep phyxel.exe | awk '{print $5}') K"; stop_engine; echo "END $(date '+%T')"
