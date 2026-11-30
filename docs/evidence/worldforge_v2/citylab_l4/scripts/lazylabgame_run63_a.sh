#!/usr/bin/env bash
set -u
PORT=8713; API="http://localhost:$PORT"; ROOT="C:/Users/bpete/Documents/GitHub/phyxel"
GAME="C:/Users/bpete/AppData/Local/Temp/claude/74b20db4d358e746/f3c1eb44-5225-42be-9ba1-295ea5d465cb/scratchpad/LazyLabGame_dist"
EV="$ROOT/docs/evidence/worldforge_v2/citylab_l4"; LOG="$TEMP/lazylabgame_run63.log"
tasklist | grep -qiE "phyxel.exe|LazyLabGame.exe" && { echo "an engine or the game is already running"; exit 1; }
stop_game() { powershell.exe -NoProfile -Command "Get-Process LazyLabGame -ErrorAction SilentlyContinue | Stop-Process -Force" >/dev/null 2>&1; }
post() { curl -s -m 30 -X POST "$API$1" -H 'Content-Type: application/json' -d "$2"; }
pos() { curl -s -m 10 "$API/api/state" | python -I -c "import json,sys
try:
    d=json.load(sys.stdin); e=[x for x in d.get('entities',[]) if x.get('id')=='player'][0]['position']; print('%.1f %.1f %.1f' % (e['x'],e['y'],e['z']))
except Exception as ex: print('? ? ?')" | tr -d '\r'; }
shot() { local P; P=$(curl -s -m 30 "$API/api/screenshot" | python -I -c "import json,sys;print(json.load(sys.stdin).get('path',''))" 2>/dev/null | tr -d '\r'); [ -n "$P" ] && { cp "$GAME/$P" "$EV/lazylabgame_run63_$1.png" 2>/dev/null || cp "$P" "$EV/lazylabgame_run63_$1.png" 2>/dev/null; } && echo "shot $1"; }
walk() { # label x y z seconds
  echo "WALK $1: request -> $(post /api/rpg/walk_to "{\"x\":$2,\"y\":$3,\"z\":$4}" | head -c 200)"
  local t=0
  while [ $t -lt $5 ]; do
    sleep 5; t=$((t+5))
    local S; S=$(post /api/rpg/walk_status '{}' | python -I -c "import json,sys
try:
    d=json.load(sys.stdin); print('active', d.get('active'), 'result', d.get('result'), 'walked %.1f' % float(d.get('walked',0)), 'waypoints', len(d.get('waypoints',[])), 'next', d.get('next'))
except Exception as ex: print('unreadable')" | tr -d '\r')
    [ $((t % 20)) -eq 0 ] && echo "  t+$t s: player at ($(pos)) | $S"
    echo "$S" | grep -q "active False" && { echo "  ended at t+$t s: player at ($(pos)) | $S"; break; }
  done
  echo "WALK $1: after $t s the player is at ($(pos)); the goal was ($2 $3 $4)"
}
cd "$GAME" || exit 1
rm -f worlds/default.db worlds/default.db-wal worlds/default.db-shm 2>/dev/null; echo "(database removed)"
echo "START $(date '+%F %T') exe $(ls -l --time-style=+%F_%T LazyLabGame.exe | awk '{print $6}')"
./LazyLabGame.exe --test $PORT > "$LOG" 2>&1 &
for i in $(seq 1 80); do curl -s -m 3 "$API/api/status" >/dev/null 2>&1 && break; sleep 3; done
sleep 30
echo "click Continue: $(post /api/ui/click '{"x":640,"y":464}' | head -c 80)"; sleep 5
echo "click New Game: $(post /api/ui/click '{"x":640,"y":354}' | head -c 80)"; sleep 8
echo "player in play at ($(pos))"
echo "lazy ON: $(post /api/worldforge/lazy '{"enabled":true}' | head -c 120)"
X=-1530
while :; do X=$(( X + 30 )); [ "$X" -gt -1200 ] && X=-1200; post /api/worldforge/focus "{\"x\":$X,\"z\":-1040}" >/dev/null; [ "$X" = "-1200" ] && break; sleep 4; done
for i in $(seq 1 90); do L=$(post /api/worldforge/lazy '{}'); echo "$L" | grep -q '"outcomes":\[{' && break; tasklist | grep -qi LazyLabGame.exe || { echo "THE GAME DIED"; break; }; sleep 4; done
echo "lazy status: $(post /api/worldforge/lazy '{}' | head -c 260)"
sed 's/\x1b\[[0-9;]*m//g' "$LOG" | grep -aE "residents' graph|BUILT|REFUSED|Built NavGrid|Refreshed nav region|NavGrid region clamped" | tail -6 | cut -c1-220
echo "player after the build at ($(pos))"
walk "1 spawn -> the longhouse's approach" -1210.5 38.2 -1044.5 240
shot at_longhouse
walk "2 the longhouse -> croft 2, across the ford" -1190.5 38.2 -1038.5 90
shot at_croft
echo "memory at the end $(tasklist //FI "IMAGENAME eq LazyLabGame.exe" | grep LazyLabGame | awk '{print $5" K"}' | head -1)"; stop_game; echo "END $(date '+%F %T')"
