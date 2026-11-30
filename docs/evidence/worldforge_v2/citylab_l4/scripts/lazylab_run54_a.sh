#!/usr/bin/env bash
set -u
PORT=8612; API="http://localhost:$PORT"; ROOT="C:/Users/bpete/Documents/GitHub/phyxel"
PROJ="C:/Users/bpete/AppData/Local/Temp/claude/74b20db4d358e746/f3c1eb44-5225-42be-9ba1-295ea5d465cb/scratchpad/LazyLab"
EV="$ROOT/docs/evidence/worldforge_v2/citylab_l4"; LOG="$TEMP/lazylab_run54_engine.log"; EXE="$ROOT/build/editor/Release/phyxel.exe"
tasklist | grep -qiE "phyxel.exe|LazyLabGame.exe" && { echo "an engine is already running"; exit 1; }
stop_engine() { powershell.exe -NoProfile -Command "Get-CimInstance Win32_Process -Filter \"Name='phyxel.exe'\" | Where-Object { \$_.CommandLine -match 'LazyLab' } | ForEach-Object { Stop-Process -Id \$_.ProcessId -Force }" >/dev/null 2>&1; }
: > "$LOG"; echo "START $(date '+%F %T') exe $(ls -l --time-style=+%F_%T "$EXE" | awk '{print $6}')"
"$EXE" --project "$PROJ" --port "$PORT" >> "$LOG" 2>&1 &
for i in $(seq 1 100); do curl -s -m 3 "$API/api/status" >/dev/null 2>&1 && break; sleep 3; done
sleep 30
sed 's/\x1b\[[0-9;]*m//g' "$LOG" | grep -aE "Selected GPU|Using GPU|physical device" | head -2 | cut -c1-160
curl -s -m 10 -X POST "$API/api/camera" -H 'Content-Type: application/json' -d '{"mode":"free","position":{"x":-1500,"y":186,"z":-1040},"yaw":0,"pitch":-26}' >/dev/null
sleep 90
: > "$EV/lazylab_run54_blocks.jsonl"
for B in A1 B1 A2 B2 A3 B3; do
  case $B in A*) ON=true;; *) ON=false;; esac
  S=$(curl -s -m 40 -X POST "$API/api/debug/far_lod" -H 'Content-Type: application/json' -d "{\"enabled\":$ON}")
  sleep 14
  S2=$(curl -s -m 40 -X POST "$API/api/debug/far_lod" -H 'Content-Type: application/json' -d '{}')
  T=$(curl -s -m 30 "$API/api/debug/gpu_timing?frames=120")
  R=$(curl -s -m 20 "$API/api/render/stats")
  echo "{\"block\":\"$B\",\"far_lod\":$ON,\"switch\":$S2,\"timing\":$T,\"stats\":$R}" >> "$EV/lazylab_run54_blocks.jsonl"
  echo "block $B far_lod=$ON: $(echo "$S2" | head -c 150)"
done
curl -s -m 40 -X POST "$API/api/debug/far_lod" -H 'Content-Type: application/json' -d '{"enabled":true}' >/dev/null
echo "memory $(tasklist //FI "IMAGENAME eq phyxel.exe" | grep phyxel.exe | awk '{print $5}') K"; stop_engine; echo "END $(date '+%F %T')"
