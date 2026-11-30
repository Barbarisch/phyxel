#!/usr/bin/env bash
set -u
PORT=8713; API="http://localhost:$PORT"; ROOT="C:/Users/bpete/Documents/GitHub/phyxel"
GAME="C:/Users/bpete/AppData/Local/Temp/claude/74b20db4d358e746/f3c1eb44-5225-42be-9ba1-295ea5d465cb/scratchpad/LazyLabGame_dist"
EV="$ROOT/docs/evidence/worldforge_v2/citylab_l4"; LOG="$TEMP/lazylabgame_run70.log"
tasklist | grep -qiE "phyxel.exe|LazyLabGame.exe" && { echo "an engine or the game is already running"; exit 1; }
stop_game() { powershell.exe -NoProfile -Command "Get-Process LazyLabGame -ErrorAction SilentlyContinue | Stop-Process -Force" >/dev/null 2>&1; }
post() { curl -s -m 30 -X POST "$API$1" -H 'Content-Type: application/json' -d "$2"; }
pos() { curl -s -m 10 "$API/api/state" | python -I -c "import json,sys
try:
    d=json.load(sys.stdin); e=[x for x in d.get('entities',[]) if x.get('id')=='player'][0]['position']; print('%.2f %.2f %.2f' % (e['x'],e['y'],e['z']))
except Exception as ex: print('? ? ?')" | tr -d '\r'; }
cd "$GAME" || exit 1
rm -f worlds/default.db worlds/default.db-wal worlds/default.db-shm 2>/dev/null
echo "START $(date '+%F %T') exe $(ls -l --time-style=+%F_%T LazyLabGame.exe | awk '{print $6}'); game.json player $(python -I -c "import json;print(json.load(open('game.json'))['player']['position'])")"
./LazyLabGame.exe --test $PORT > "$LOG" 2>&1 &
for i in $(seq 1 80); do curl -s -m 3 "$API/api/status" >/dev/null 2>&1 && break; sleep 3; done
sleep 30
post /api/ui/click '{"x":640,"y":464}' >/dev/null; sleep 5; post /api/ui/click '{"x":640,"y":354}' >/dev/null; sleep 8
P0=$(pos); echo "player in play at ($P0)"
echo "WALK AT ONCE (control: before navigation can have followed far): $(post /api/rpg/walk_to "$(python -I -c "x,y,z=map(float,'$P0'.split());print('{\"x\":%.2f,\"y\":%.2f,\"z\":%.2f}'%(x+15,y,z))")" | head -c 120)"
sleep 20
sed 's/\x1b\[[0-9;]*m//g' "$LOG" | grep -aE "Built NavGrid|Refreshed nav region|nav focus|NavGrid" | tail -5 | cut -c1-200
P1=$(pos); echo "player after 20 s at ($P1)"
G=$(python -I -c "x,y,z=map(float,'$P1'.split());print('{\"x\":%.2f,\"y\":%.2f,\"z\":%.2f}'%(x+15,y,z))")
echo "WALK east 15 u, goal $G: $(post /api/rpg/walk_to "$G" | head -c 160)"
: > "$EV/lazylabgame_run70_body.txt"
for i in $(seq 1 40); do sleep 0.4; echo "$(pos)" >> "$EV/lazylabgame_run70_body.txt"; [ $((i % 4)) -eq 0 ] && post /api/rpg/walk_status '{}' | grep -q '"active":false' && break; done
echo "walk status: $(post /api/rpg/walk_status '{}' | python -I -c "import json,sys
d=json.load(sys.stdin); print('result', d.get('result'), '| walked %.1f' % float(d.get('walked',0)), '| waypoints', len(d.get('waypoints',[])))" | tr -d '\r'); the player at ($(pos))"
sed 's/\x1b\[[0-9;]*m//g' "$LOG" | grep -aE "ClickToMove" | tail -3 | cut -c1-160
echo "memory $(tasklist //FI "IMAGENAME eq LazyLabGame.exe" | grep LazyLabGame | awk '{print $5" K"}' | head -1)"; stop_game; echo "END $(date '+%F %T')"
