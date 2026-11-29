#!/usr/bin/env bash
# L4 run 25 (pm_chain771.txt): the SAVED lab world (the hamlet built in run 24), never visited; boxes near, by a debug override.
set -u
TAG=$1
PORT=8612; API="http://localhost:$PORT"
ROOT="C:/Users/bpete/Documents/GitHub/phyxel"
PROJ="C:/Users/bpete/AppData/Local/Temp/claude/74b20db4d358e746/f3c1eb44-5225-42be-9ba1-295ea5d465cb/scratchpad/LazyLab"
EV="$ROOT/docs/evidence/worldforge_v2/citylab_l4"; LOG="$TEMP/lazylab_${TAG}_engine.log"
EXE="$ROOT/build/editor/Release/phyxel.exe"
tasklist //FI "IMAGENAME eq phyxel.exe" | grep -q phyxel.exe && { echo "an engine is already running - not touching it"; exit 1; }
stop_engine() { powershell.exe -NoProfile -Command "Get-CimInstance Win32_Process -Filter \"Name='phyxel.exe'\" | Where-Object { \$_.CommandLine -match 'LazyLab' } | ForEach-Object { Stop-Process -Id \$_.ProcessId -Force }" >/dev/null 2>&1; }
dbg() { curl -s -m 40 -X POST "$API/api/debug/far_terrain" -H 'Content-Type: application/json' -d "$1" | head -c 90; }
tri() { curl -s -m 20 "$API/api/render/stats" | python -I -c "import json,sys
try: print(json.load(sys.stdin).get('far_triangles',-1))
except Exception: print(-1)" | tr -d '\r'; }
settle() { local a=-2 b=-3 n=0; while [ $n -lt 40 ]; do a=$(tri); sleep 6; b=$(tri); [ "$a" = "$b" ] && [ "$a" != "-1" ] && break; n=$((n+1)); done; echo "$b"; }
shot() { local P; P=$(curl -s -m 30 "$API/api/screenshot" | python -I -c "import json,sys;print(json.load(sys.stdin).get('path',''))" | tr -d '\r'); [ -n "$P" ] && cp "$ROOT/$P" "$EV/lazylab_${TAG}_$1.png" && echo "shot $1: far_triangles $2"; }
ls -l --time-style=+%F_%T "$PROJ/worlds/default.db" | awk '{print "database (kept):",$5,"bytes",$6}'
: > "$LOG"
echo "START $(date '+%F %T') exe $(ls -l --time-style=+%F_%T "$EXE" | awk '{print $6}') commit $(git -C "$ROOT" log -1 --format=%h)"
"$EXE" --project "$PROJ" --port "$PORT" >> "$LOG" 2>&1 &
for i in $(seq 1 100); do curl -s -m 3 "$API/api/status" >/dev/null 2>&1 && break; sleep 3; done
sleep 40
SX=-1200; SZ=-1040; SY=36
echo "ledger: $(curl -s -m 30 "$API/api/worldforge/status" | python -I -c "import json,sys
try:
    d=json.load(sys.stdin); print([(e.get('id'),e.get('status'),len(e.get('lots') or [])) for e in d.get('ledger',{}).get('sites',[])])
except Exception as e: print('unreadable',e)" | tr -d '\r')"
sed 's/\x1b\[[0-9;]*m//g' "$LOG" | grep -a "Massing boxes set" | cut -c1-120
CX=$(( SX - 300 )); CY=$(( SY + 150 ))
curl -s -m 10 -X POST "$API/api/camera" -H 'Content-Type: application/json' -d "{\"mode\":\"free\",\"position\":{\"x\":$CX,\"y\":$CY,\"z\":$SZ},\"yaw\":0,\"pitch\":-26}" >/dev/null
sleep 30
echo "pose ($CX,$CY,$SZ) yaw 0 pitch -26 - 300 u west of the hamlet, the player still 700 u away"
echo "player: $(curl -s -m 10 "$API/api/state" | python -I -c "import json,sys
try:
    d=json.load(sys.stdin); print(d.get('player',{}).get('position', d.get('playerPosition')))
except Exception as e: print('unreadable')" | tr -d '\r')"
T=$(settle); shot 1_as_shipped "$T"
echo "proxies off, boxes from 0: $(dbg '{"structures":false,"massing_from":0}')"
sleep 8; T=$(settle); shot 2_proxies_off_boxes_near "$T"
echo "boxes off: $(dbg '{"massing":false}')"
sleep 8; T=$(settle); shot 3_proxies_off_boxes_off "$T"
echo "--- stopping the engine"; stop_engine
echo "END $(date '+%F %T')"
