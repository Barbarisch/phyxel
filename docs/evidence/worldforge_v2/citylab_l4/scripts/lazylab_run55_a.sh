#!/usr/bin/env bash
set -u
PORT=8612; API="http://localhost:$PORT"; ROOT="C:/Users/bpete/Documents/GitHub/phyxel"
PROJ="C:/Users/bpete/AppData/Local/Temp/claude/74b20db4d358e746/f3c1eb44-5225-42be-9ba1-295ea5d465cb/scratchpad/LazyLab"
EV="$ROOT/docs/evidence/worldforge_v2/citylab_l4"; LOG="$TEMP/lazylab_run55_engine.log"; EXE="$ROOT/build/editor/Release/phyxel.exe"
tasklist | grep -qiE "phyxel.exe|LazyLabGame.exe" && { echo "an engine is already running"; exit 1; }
stop_engine() { powershell.exe -NoProfile -Command "Get-CimInstance Win32_Process -Filter \"Name='phyxel.exe'\" | Where-Object { \$_.CommandLine -match 'LazyLab' } | ForEach-Object { Stop-Process -Id \$_.ProcessId -Force }" >/dev/null 2>&1; }
mem() { tasklist //FI "IMAGENAME eq phyxel.exe" | grep phyxel.exe | awk '{print $5" K"}' | head -1; }
post() { curl -s -m 60 -X POST "$API$1" -H 'Content-Type: application/json' -d "$2"; }
: > "$LOG"; echo "START $(date '+%F %T') exe $(ls -l --time-style=+%F_%T "$EXE" | awk '{print $6}')"
"$EXE" --project "$PROJ" --port "$PORT" >> "$LOG" 2>&1 &
for i in $(seq 1 100); do curl -s -m 3 "$API/api/status" >/dev/null 2>&1 && break; sleep 3; done
sleep 30
echo "water stats at boot: $(post /api/debug/water_stats '{}' | head -c 300)"
echo "table level at the lake before any walk: $(post /api/debug/water_table_level '{"x":-2740,"z":-2352}' | head -c 240)"
X=-1530; Z=-1040; N=0
while [ "$X" -gt -2740 ] || [ "$Z" -gt -2352 ]; do
  [ "$X" -gt -2740 ] && X=$(( X - 60 )); [ "$X" -lt -2740 ] && X=-2740
  [ "$Z" -gt -2352 ] && Z=$(( Z - 60 )); [ "$Z" -lt -2352 ] && Z=-2352
  F=$(post /api/worldforge/focus "{\"x\":$X,\"z\":$Z}" | head -c 60); N=$((N+1))
  [ $(( N % 4 )) -eq 0 ] && echo "  focus ($X,$Z) $(echo "$F" | grep -o '"focused":[a-z]*') memory $(mem)"
  tasklist | grep -qi phyxel.exe || { echo "THE ENGINE DIED"; exit 1; }
  sleep 4
done
echo "at the lake after $N steps; settling 60 s; memory $(mem)"; sleep 60
: > "$EV/lazylab_run55_columns.txt"
for X in $(seq -2752 2 -2720); do for Z in $(seq -2368 2 -2336); do
  T=$(post /api/debug/water_table_level "{\"x\":$X,\"z\":$Z}"); H=$(curl -s -m 20 "$API/api/world/terrain_height?x=$X&z=$Z")
  echo "$X $Z $T $H" >> "$EV/lazylab_run55_columns.txt"
done; done
echo "columns read: $(wc -l < "$EV/lazylab_run55_columns.txt")"
echo "memory at the end $(mem)"; stop_engine; echo "END $(date '+%F %T')"
