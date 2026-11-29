#!/usr/bin/env bash
# L4 run 33 (pm_chain776.txt): the far-chunk tier's level cap and refinement, on the saved lab world, as shipped.
set -u
PORT=8612; API="http://localhost:$PORT"; ROOT="C:/Users/bpete/Documents/GitHub/phyxel"
PROJ="C:/Users/bpete/AppData/Local/Temp/claude/74b20db4d358e746/f3c1eb44-5225-42be-9ba1-295ea5d465cb/scratchpad/LazyLab"
EV="$ROOT/docs/evidence/worldforge_v2/citylab_l4"; LOG="$TEMP/lazylab_run33_engine.log"; EXE="$ROOT/build/editor/Release/phyxel.exe"
tasklist //FI "IMAGENAME eq phyxel.exe" | grep -q phyxel.exe && { echo "an engine is already running"; exit 1; }
stop_engine() { powershell.exe -NoProfile -Command "Get-CimInstance Win32_Process -Filter \"Name='phyxel.exe'\" | Where-Object { \$_.CommandLine -match 'LazyLab' } | ForEach-Object { Stop-Process -Id \$_.ProcessId -Force }" >/dev/null 2>&1; }
shot() { local P; P=$(curl -s -m 30 "$API/api/screenshot" | python -I -c "import json,sys;print(json.load(sys.stdin).get('path',''))" | tr -d '\r'); [ -n "$P" ] && cp "$ROOT/$P" "$EV/lazylab_run33_$1.png" && echo "shot $1"; }
far() { curl -s -m 30 -X POST "$API/api/debug/far_lod" -H 'Content-Type: application/json' -d '{}' | head -c 200; echo; }
: > "$LOG"; echo "START $(date '+%F %T') exe $(ls -l --time-style=+%F_%T "$EXE" | awk '{print $6}')"
"$EXE" --project "$PROJ" --port "$PORT" >> "$LOG" 2>&1 &
for i in $(seq 1 100); do curl -s -m 3 "$API/api/status" >/dev/null 2>&1 && break; sleep 3; done
sleep 30
curl -s -m 10 -X POST "$API/api/camera" -H 'Content-Type: application/json' -d '{"mode":"free","position":{"x":-2950,"y":536,"z":-1040},"yaw":0,"pitch":-16}' >/dev/null
sleep 60; echo "1750 u: $(far)"; shot a_1750u_as_shipped
curl -s -m 10 -X POST "$API/api/camera" -H 'Content-Type: application/json' -d '{"mode":"free","position":{"x":-1500,"y":186,"z":-1040},"yaw":0,"pitch":-26}' >/dev/null
sleep 60; echo "300 u (after coming from 1750 u): $(far)"; shot b_300u_as_shipped
echo "memory $(tasklist //FI "IMAGENAME eq phyxel.exe" | grep phyxel.exe | awk '{print $5}') K"; stop_engine; echo "END $(date '+%T')"
