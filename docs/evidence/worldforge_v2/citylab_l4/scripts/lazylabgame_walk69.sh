#!/usr/bin/env bash
# usage: lazylabgame_walk.sh <tag>   (the game's player spawned at croft 2's approach; two walks; waypoints saved)
set -u
TAG=$1; PORT=8713; API="http://localhost:$PORT"; ROOT="C:/Users/bpete/Documents/GitHub/phyxel"
GAME="C:/Users/bpete/AppData/Local/Temp/claude/74b20db4d358e746/f3c1eb44-5225-42be-9ba1-295ea5d465cb/scratchpad/LazyLabGame_dist"
EV="$ROOT/docs/evidence/worldforge_v2/citylab_l4"; LOG="$TEMP/lazylabgame_${TAG}.log"
tasklist | grep -qiE "phyxel.exe|LazyLabGame.exe" && { echo "an engine or the game is already running"; exit 1; }
stop_game() { powershell.exe -NoProfile -Command "Get-Process LazyLabGame -ErrorAction SilentlyContinue | Stop-Process -Force" >/dev/null 2>&1; }
post() { curl -s -m 30 -X POST "$API$1" -H 'Content-Type: application/json' -d "$2"; }
pos() { curl -s -m 10 "$API/api/state" | python -I -c "import json,sys
try:
    d=json.load(sys.stdin); e=[x for x in d.get('entities',[]) if x.get('id')=='player'][0]['position']; print('%.1f %.1f %.1f' % (e['x'],e['y'],e['z']))
except Exception as ex: print('? ? ?')" | tr -d '\r'; }
walk() { # n label x y z seconds
  echo "WALK $1 ($2): request -> $(post /api/rpg/walk_to "{\"x\":$3,\"y\":$4,\"z\":$5}" | head -c 200)"
  post /api/rpg/walk_status '{}' > "$EV/lazylabgame_${TAG}_walk$1.json"
  local t=0
  : > "$EV/lazylabgame_${TAG}_body$1.txt"
  while [ $t -lt $(( $6 * 3 )) ]; do
    sleep 0.3; t=$((t+1))
    echo "$(pos)" >> "$EV/lazylabgame_${TAG}_body$1.txt"
    [ $(( t % 4 )) -eq 0 ] && post /api/rpg/walk_status '{}' | grep -q '"active":false' && break
  done
  t=$(( t * 3 / 10 ))
  echo "WALK $1: after $t s $(post /api/rpg/walk_status '{}' | python -I -c "import json,sys
d=json.load(sys.stdin); print('result', d.get('result'), '| walked %.1f' % float(d.get('walked',0)))" | tr -d '\r') | the player at ($(pos)); the goal ($3 $4 $5)"
}
cd "$GAME" || exit 1
python -I -c "
import json
g=json.load(open('game.json',encoding='utf-8')); json.dump(g,open('game.json.walk_original','w',encoding='utf-8'),indent=2)
g['player']['position']={'x':-1190.5,'y':40,'z':-1038.5}
if 'camera' in g and 'position' in g['camera']: g['camera']['position']={'x':-1190.5,'y':60,'z':-1020}
json.dump(g,open('game.json','w',encoding='utf-8'),indent=2)"
rm -f worlds/default.db worlds/default.db-wal worlds/default.db-shm 2>/dev/null
echo "START $(date '+%F %T') exe $(ls -l --time-style=+%F_%T LazyLabGame.exe | awk '{print $6}')"
./LazyLabGame.exe --test $PORT > "$LOG" 2>&1 &
for i in $(seq 1 80); do curl -s -m 3 "$API/api/status" >/dev/null 2>&1 && break; sleep 3; done
sleep 30
post /api/ui/click '{"x":640,"y":464}' >/dev/null; sleep 5; post /api/ui/click '{"x":640,"y":354}' >/dev/null; sleep 8
echo "player in play at ($(pos))"
post /api/worldforge/lazy '{"enabled":true}' >/dev/null; post /api/worldforge/focus '{"x":-1200,"z":-1040}' >/dev/null
for i in $(seq 1 90); do L=$(post /api/worldforge/lazy '{}'); echo "$L" | grep -q '"outcomes":\[{' && break; tasklist | grep -qi LazyLabGame.exe || { echo "THE GAME DIED"; break; }; sleep 4; done
sleep 4
sed 's/\x1b\[[0-9;]*m//g' "$LOG" | grep -aE "BUILT|REFUSED|Refreshed nav region" | tail -3 | cut -c1-200
echo "refresh lines in the game's log: $(sed 's/\x1b\[[0-9;]*m//g' "$LOG" | grep -ac 'Refreshed nav region')"
walk 1 "croft 2 -> the longhouse" -1210.5 38.2 -1044.5 60
walk 2 "the longhouse -> croft 2" -1190.5 38.2 -1038.5 60
sed 's/\x1b\[[0-9;]*m//g' "$LOG" | grep -aE "ClickToMove" | tail -3 | cut -c1-160
stop_game; cp game.json.walk_original game.json; echo "game.json put back; END $(date '+%F %T')"
