#!/usr/bin/env bash
# L4 run 35 (pm_chain780.txt): a massing change rebuilds only the tiles it touches.
set -u
PORT=8612; API="http://localhost:$PORT"; ROOT="C:/Users/bpete/Documents/GitHub/phyxel"
PROJ="C:/Users/bpete/AppData/Local/Temp/claude/74b20db4d358e746/f3c1eb44-5225-42be-9ba1-295ea5d465cb/scratchpad/LazyLab"
EV="$ROOT/docs/evidence/worldforge_v2/citylab_l4"; LOG="$TEMP/lazylab_run36_engine.log"; EXE="$ROOT/build/editor/Release/phyxel.exe"
tasklist //FI "IMAGENAME eq phyxel.exe" | grep -q phyxel.exe && { echo "an engine is already running"; exit 1; }
stop_engine() { powershell.exe -NoProfile -Command "Get-CimInstance Win32_Process -Filter \"Name='phyxel.exe'\" | Where-Object { \$_.CommandLine -match 'LazyLab' } | ForEach-Object { Stop-Process -Id \$_.ProcessId -Force }" >/dev/null 2>&1; }
dbg() { curl -s -m 40 -X POST "$API/api/debug/far_terrain" -H 'Content-Type: application/json' -d "$1" | python -I -c "import json,sys
try: print('resident_tiles', json.load(sys.stdin).get('resident_tiles'))
except Exception: print('unreadable')" | tr -d '\r'; }
st() { curl -s -m 20 "$API/api/render/stats" | python -I -c "import json,sys
try:
    d=json.load(sys.stdin); print('far_triangles',d.get('far_triangles'),'far_tiles_drawn',d.get('far_tiles_drawn'),'far_tiles_resident',d.get('far_tiles_resident'))
except Exception: print('unreadable')" | tr -d '\r'; }
settle() { local a=x b=y n=0; while [ $n -lt 30 ]; do a=$(st); sleep 6; b=$(st); [ "$a" = "$b" ] && break; n=$((n+1)); done; echo "$b"; }
shot() { local P; P=$(curl -s -m 30 "$API/api/screenshot" | python -I -c "import json,sys;print(json.load(sys.stdin).get('path',''))" | tr -d '\r'); [ -n "$P" ] && cp "$ROOT/$P" "$EV/lazylab_run36_$1.png" && echo "shot $1"; }
: > "$LOG"; echo "START $(date '+%F %T') exe $(ls -l --time-style=+%F_%T "$EXE" | awk '{print $6}')"
"$EXE" --project "$PROJ" --port "$PORT" >> "$LOG" 2>&1 &
for i in $(seq 1 100); do curl -s -m 3 "$API/api/status" >/dev/null 2>&1 && break; sleep 3; done
sleep 30
curl -s -m 10 -X POST "$API/api/camera" -H 'Content-Type: application/json' -d '{"mode":"free","position":{"x":-1500,"y":186,"z":-1040},"yaw":0,"pitch":-26}' >/dev/null
sleep 50
echo "far_lod off (so the boxes can be seen): $(curl -s -m 30 -X POST "$API/api/debug/far_lod" -H 'Content-Type: application/json' -d '{"enabled":false}' | head -c 60)"
echo "proxies off, boxes from 0: $(dbg '{"structures":false,"massing_from":0}')"
sleep 8; echo "BEFORE (boxes on):  $(settle)"; shot a_boxes_on
echo "massing off: $(dbg '{"massing":false}')"
sleep 8; echo "AFTER  (boxes off): $(settle)"; shot b_boxes_off
sed 's/\x1b\[[0-9;]*m//g' "$LOG" | grep -a "Massing boxes set" | cut -c1-200
echo "memory $(tasklist //FI "IMAGENAME eq phyxel.exe" | grep phyxel.exe | awk '{print $5}') K"; stop_engine; echo "END $(date '+%T')"
